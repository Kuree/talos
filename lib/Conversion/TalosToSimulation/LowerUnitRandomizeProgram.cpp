//===- LowerUnitRandomizeProgram.cpp - randomize() program encoding -------===//
//
// The constraint program the solver executes: its native candidates,
// instructions and expression dependencies, the values of constraint
// templates, the arithmetic graph, and the encoding of constraint expressions,
// dist bounds and weights into program nodes.
//
//===----------------------------------------------------------------------===//

#include "PrepareRandomIteration.h"
#include "RandomizeLowering.h"

#include "LowerUnit.h"
#include "PrepareRandomFunctions.h"
#include "RandomArithmetic.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/IRMapping.h"

#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <limits>
#include <numeric>
#include <optional>

using namespace mlir;

namespace talos::simlowering {
FailureOr<SmallVector<Value>>
RandomizeLowering::materializeCandidates(Value assignment,
                                         bool preserveSymbols) {
  SmallVector<Value> candidates;
  unsigned offset = 0;
  for (const Property &property : planned) {
    Value bits = assignment;
    if (offset != 0)
      bits = arith::ShRUIOp::create(builder, location, bits,
                                    constantAssignment64(offset));
    Type integerType = IntegerType::get(function.getContext(), property.width);
    if (property.width != assignmentWidth)
      bits = arith::TruncIOp::create(builder, location, integerType, bits);
    FailureOr<Value> converted = [&]() -> FailureOr<Value> {
      if (getRandomRealElementType(property.type)) {
        std::function<Value(Type, Value, unsigned)> decode =
            [&](Type type, Value rank, unsigned offset) -> Value {
          if (isa<FloatType>(type)) {
            const RealPropertyLeaf &leaf =
                realPropertyLeaves[realPropertyOffsets.lookup(offset)];
            Value value = sim::SimRandomRealFromRankOp::create(
                builder, location, type, rank);
            return arith::SelectOp::create(builder, location, leaf.enabled,
                                           value, leaf.current);
          }
          auto array = cast<sim::UnpackedArrayType>(type);
          unsigned count = sim::getAggregateNumElements(array);
          unsigned width = *getRandomPropertyWidth(type);
          unsigned elementWidth =
              *getRandomPropertyWidth(array.getElementType());
          SmallVector<Value> elements;
          for (unsigned ordinal = 0; ordinal != count; ++ordinal) {
            unsigned low = (count - ordinal - 1) * elementWidth;
            Value element = rank;
            if (low)
              element = arith::ShRUIOp::create(
                  builder, location, element,
                  arith::ConstantOp::create(
                      builder, location, rank.getType(),
                      builder.getIntegerAttr(rank.getType(), low)));
            if (width != elementWidth)
              element = arith::TruncIOp::create(
                  builder, location, builder.getIntegerType(elementWidth),
                  element);
            elements.push_back(
                decode(array.getElementType(), element, offset + low));
          }
          return sim::SimAggregateConstructOp::create(builder, location, type,
                                                      elements);
        };
        return decode(property.type, bits, offset);
      }
      return isa<sim::UnpackedArrayType>(property.type)
                 ? unit.convertFixedBitstreamTarget(bits, property.type,
                                                    location)
                 : unit.convert(bits, property.type, false, location,
                                property.isSigned);
    }();
    if (failed(converted))
      return failure();
    // A native actual may include frozen X/Z symbols beside sampled bits.
    // Merge with the original snapshot before passing the scalar by value
    // or through a const-ref temporary; bit coordinates alone cannot carry
    // those symbols.
    if (preserveSymbols && property.originalScalar &&
        isa<sim::LogicType>(property.originalScalar.getType())) {
      auto scalar = toRandomScalar(*converted, location);
      if (failed(scalar))
        return failure();
      Value enabled = propertyMutableMasks[candidates.size()];
      if (offset)
        enabled = arith::ShRUIOp::create(builder, location, enabled,
                                         constantAssignment64(offset));
      if (property.width != assignmentWidth)
        enabled =
            arith::TruncIOp::create(builder, location, integerType, enabled);
      Value condition = sim::SimLogicFromBitsOp::create(
          builder, location, property.originalScalar.getType(), enabled);
      Value merged = sim::SimLogicBitwiseMuxOp::create(
          builder, location, condition, *scalar, property.originalScalar);
      converted = isa<sim::UnpackedArrayType>(property.type)
                      ? unit.convertFixedBitstreamTarget(merged, property.type,
                                                         location)
                      : FailureOr<Value>(merged);
      if (failed(converted))
        return failure();
    }
    candidates.push_back(*converted);
    offset += property.width;
  }
  return candidates;
}

void RandomizeLowering::instruction(uint8_t opcode, unsigned width,
                                    bool isSigned, uint32_t operand,
                                    uint64_t immediate) {
  programInstructions.push_back(
      {opcode, static_cast<uint32_t>(width),
       static_cast<uint8_t>(isSigned ? TALOS_RT_RANDOM_INSTRUCTION_SIGNED : 0),
       operand, immediate, std::nullopt});
}

void RandomizeLowering::literalInstruction(unsigned width, bool isSigned,
                                           const APInt &value) {
  programInstructions.push_back(
      {TALOS_RT_RANDOM_PUSH_LITERAL_V1, static_cast<uint32_t>(width),
       static_cast<uint8_t>(isSigned ? TALOS_RT_RANDOM_INSTRUCTION_SIGNED : 0),
       0, 0, value.zextOrTrunc(width)});
}

FailureOr<unsigned> RandomizeLowering::expressionWidth(Operation *expression) {
  FailureOr<Type> type = queryNormalizedSemanticType(expression);
  std::optional<unsigned> width;
  if (succeeded(type)) {
    if (auto floating = dyn_cast<FloatType>(*type)) {
      width = floating.getWidth();
      hasRealProgram = true;
    } else
      width = getIntegralRandomWidth(*type);
  }
  if (!width || *width == 0) {
    if (succeeded(type) && isa<sim::UnpackedArrayType>(*type) &&
        getRandomRealElementType(*type)) {
      emitError(getSemanticLocation(expression))
          << "whole real array constraint values require elementwise IEEE "
             "lowering";
      return failure();
    }
    emitError(getSemanticLocation(expression))
        << "random constraint values must have fixed integral bitstreams "
           "or IEEE real types";
    return failure();
  }
  return *width;
}

RandomizeLowering::ExpressionDependencies
RandomizeLowering::dependenciesForExpression(Operation *expression) {
  SmallVector<std::pair<Operation *, bool>> worklist{{expression, false}};
  while (!worklist.empty()) {
    auto [node, ready] = worklist.pop_back_val();
    if (expressionDependencies.contains(node))
      continue;
    if (sim::has<sim::metadata::RandomNativeFunction>(node)) {
      expressionDependencies[node] = {false, true};
      continue;
    }
    if (!ready) {
      worklist.emplace_back(node, true);
      if (arithmeticGraph && arithmeticGraph->isNode(node)) {
        for (Operation *child : arithmeticGraph->operands(node))
          if (!expressionDependencies.contains(child))
            worklist.emplace_back(child, false);
      } else {
        for (Region &region : node->getRegions())
          for (Block &block : region)
            for (Operation &child : block)
              if (!expressionDependencies.contains(&child))
                worklist.emplace_back(&child, false);
      }
      continue;
    }
    ExpressionDependencies dependencies{
        sim::has<sim::metadata::RandomVariable>(node),
        !getConstantSpelling(node) &&
            !sim::has<sim::metadata::RandomVariable>(node) &&
            !sim::has<sim::metadata::RandomVariableBitOffset>(node) &&
            isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp,
                semantic::SVMemberAccessExpressionOp,
                semantic::SVCallExpressionOp>(node)};
    auto addChild = [&](Operation *child) {
      auto nested = expressionDependencies.find(child);
      assert(nested != expressionDependencies.end());
      dependencies.candidate |= nested->second.candidate;
      dependencies.runtimeInput |= nested->second.runtimeInput;
    };
    if (arithmeticGraph && arithmeticGraph->isNode(node)) {
      for (Operation *child : arithmeticGraph->operands(node))
        addChild(child);
    } else {
      for (Region &region : node->getRegions())
        for (Block &block : region)
          for (Operation &child : block)
            addChild(&child);
    }
    expressionDependencies[node] = dependencies;
  }
  return expressionDependencies.lookup(expression);
}

bool RandomizeLowering::dependsOnCandidate(Operation *expression) {
  return dependenciesForExpression(expression).candidate;
}

bool RandomizeLowering::hasExpressionWeight(size_t capture) {
  return (capture < expressionWeightSources.size() &&
          expressionWeightSources[capture]) ||
         expressionMasses.contains(capture);
}

void RandomizeLowering::emitLiteral(bool value) {
  instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, 1, false, 0, value);
}

FailureOr<Value>
RandomizeLowering::sliceTemplateValue(Value value, uint64_t low, uint64_t width,
                                      Location captureLocation) {
  FailureOr<Value> scalar = unit.toPackedScalar(value, captureLocation);
  auto scalarType = succeeded(scalar)
                        ? dyn_cast<IntegerType>((*scalar).getType())
                        : IntegerType{};
  if (!scalarType || width == 0 || low > scalarType.getWidth() ||
      width > scalarType.getWidth() - low) {
    emitError(captureLocation)
        << "random constraint template capture has an invalid packed slice";
    return failure();
  }
  Value sliced = *scalar;
  if (low != 0) {
    Type type = scalarType;
    Value amount = arith::ConstantOp::create(
        builder, captureLocation, type,
        builder.getIntegerAttr(type, APInt(scalarType.getWidth(), low)));
    sliced = arith::ShRUIOp::create(builder, captureLocation, sliced, amount);
  }
  if (width != scalarType.getWidth()) {
    Type type = IntegerType::get(function.getContext(), width);
    sliced = arith::TruncIOp::create(builder, captureLocation, type, sliced);
  }
  return sliced;
}

FailureOr<uint32_t> RandomizeLowering::appendTemplateCapture(
    Value value, uint64_t low, uint64_t width, Location captureLocation) {
  FailureOr<Value> sliced =
      sliceTemplateValue(value, low, width, captureLocation);
  if (failed(sliced))
    return failure();
  Type captureType = width <= 64
                         ? Type(i64)
                         : Type(IntegerType::get(function.getContext(), width));
  FailureOr<Value> captured =
      unit.convert(*sliced, captureType, false, captureLocation, false);
  if (failed(captured))
    return failure();
  uint32_t index = static_cast<uint32_t>(programCaptures.size());
  programCaptures.push_back(*captured);
  return index;
}

FailureOr<sim::RandomValueReferenceAttr>
RandomizeLowering::lookupTemplateReference(
    sim::SimRandomConstraintValueOp valueOp) {
  ArrayAttr references =
      constraintTemplate ? constraintTemplate.getReferencesAttr() : ArrayAttr{};
  uint64_t index = valueOp.getIndex();
  if (!references || index >= references.size()) {
    emitError(valueOp.getLoc())
        << "random constraint template reference is outside its inventory";
    return failure();
  }
  return cast<sim::RandomValueReferenceAttr>(references[index]);
}

FailureOr<std::optional<uint32_t>> RandomizeLowering::templateVariableOffset(
    sim::RandomValueReferenceAttr reference, Location referenceLocation) {
  if (reference.getKind() != sim::RandomValueReferenceKind::ObjectField)
    return std::optional<uint32_t>{};
  if (!reference.getPath().empty()) {
    emitError(referenceLocation)
        << "nested object paths are not composed by scalar random plans";
    return failure();
  }
  uint32_t offset = 0;
  for (const Property &property : planned) {
    if (property.field == reference.getTarget()) {
      if (reference.getLow() > property.width ||
          reference.getWidth() > property.width - reference.getLow()) {
        emitError(referenceLocation)
            << "random constraint template variable slice is invalid";
        return failure();
      }
      return std::optional<uint32_t>(offset +
                                     static_cast<uint32_t>(reference.getLow()));
    }
    offset += property.width;
  }
  return std::optional<uint32_t>{};
}

FailureOr<Value> RandomizeLowering::materializeTemplateReference(
    sim::SimRandomConstraintValueOp valueOp,
    sim::RandomValueReferenceAttr reference) {
  switch (reference.getKind()) {
  case sim::RandomValueReferenceKind::ObjectField: {
    FailureOr<std::optional<uint32_t>> variable =
        templateVariableOffset(reference, valueOp.getLoc());
    if (failed(variable))
      return failure();
    if (variable->has_value()) {
      emitError(valueOp.getLoc())
          << "active random variable cannot be materialized as state";
      return failure();
    }
    auto field = unit.lookupNearestSymbolFrom<sim::SimClassFieldDeclOp>(
        function, reference.getTarget());
    if (!field || field.getIsStatic()) {
      emitError(valueOp.getLoc())
          << "random constraint template state field does not resolve";
      return failure();
    }
    Type referenceType = sim::ManagedRefType::get(
        function.getContext(), field.getType(), objectType.getClassName());
    Value fieldReference = sim::SimClassFieldRefOp::create(
        builder, valueOp.getLoc(), referenceType, receiver,
        reference.getTarget());
    FailureOr<Value> loaded =
        unit.loadReference(fieldReference, valueOp.getLoc());
    if (failed(loaded))
      return failure();
    return sliceTemplateValue(*loaded, reference.getLow(), reference.getWidth(),
                              valueOp.getLoc());
  }
  case sim::RandomValueReferenceKind::Storage: {
    uint64_t storageID = reference.getStorage().getValue().getZExtValue();
    Type storageType = unit.snapshot.storageTypes.lookup(storageID);
    if (!storageType) {
      emitError(valueOp.getLoc())
          << "random constraint template storage does not resolve";
      return failure();
    }
    Type referenceType = sim::RefType::get(function.getContext(), storageType);
    // A wait whose condition makes this call depends on what the constraint
    // reads (IEEE 1800-2023 9.4.3), so the handle has to be available where the
    // process suspends.
    Value storageReference = unit.getVirtualInterfaceHandle(
        storageID, referenceType, valueOp.getLoc());
    FailureOr<Value> loaded =
        unit.loadReference(storageReference, valueOp.getLoc());
    if (failed(loaded))
      return failure();
    return sliceTemplateValue(*loaded, reference.getLow(), reference.getWidth(),
                              valueOp.getLoc());
  }
  }
  llvm_unreachable("unknown random-value reference kind");
}

FailureOr<bool> RandomizeLowering::templateDependsOnVariable(Value value) {
  if (auto found = templateVariableDependencies.find(value);
      found != templateVariableDependencies.end())
    return found->second;
  Operation *operation = value.getDefiningOp();
  if (!operation) {
    emitError(value.getLoc())
        << "random constraint template value has no defining operation";
    return failure();
  }
  bool dependent = false;
  if (auto valueOp = dyn_cast<sim::SimRandomConstraintValueOp>(operation)) {
    FailureOr<sim::RandomValueReferenceAttr> reference =
        lookupTemplateReference(valueOp);
    if (failed(reference))
      return failure();
    FailureOr<std::optional<uint32_t>> variable =
        templateVariableOffset(*reference, valueOp.getLoc());
    if (failed(variable))
      return failure();
    dependent = variable->has_value();
  } else {
    for (Value operand : operation->getOperands()) {
      FailureOr<bool> operandDependent = templateDependsOnVariable(operand);
      if (failed(operandDependent))
        return failure();
      dependent |= *operandDependent;
    }
  }
  templateVariableDependencies[value] = dependent;
  return dependent;
}

FailureOr<Value> RandomizeLowering::materializeTemplateValue(Value value) {
  if (Value materialized = materializedTemplateValues.lookup(value))
    return materialized;
  Operation *operation = value.getDefiningOp();
  auto result = dyn_cast<OpResult>(value);
  if (!operation || !result) {
    emitError(value.getLoc()) << "random constraint template state value is "
                                 "not an operation result";
    return failure();
  }
  if (auto valueOp = dyn_cast<sim::SimRandomConstraintValueOp>(operation)) {
    FailureOr<sim::RandomValueReferenceAttr> reference =
        lookupTemplateReference(valueOp);
    if (failed(reference))
      return failure();
    FailureOr<Value> materialized =
        materializeTemplateReference(valueOp, *reference);
    if (failed(materialized))
      return failure();
    materializedTemplateValues[value] = *materialized;
    return *materialized;
  }

  IRMapping mapping;
  for (Value operand : operation->getOperands()) {
    FailureOr<Value> materialized = materializeTemplateValue(operand);
    if (failed(materialized))
      return failure();
    mapping.map(operand, *materialized);
  }
  Operation *cloned = builder.clone(*operation, mapping);
  for (auto [original, replacement] :
       llvm::zip_equal(operation->getResults(), cloned->getResults()))
    materializedTemplateValues[original] = replacement;
  return materializedTemplateValues.lookup(value);
}

LogicalResult RandomizeLowering::emitTemplateReference(
    sim::SimRandomConstraintValueOp valueOp) {
  FailureOr<sim::RandomValueReferenceAttr> reference =
      lookupTemplateReference(valueOp);
  if (failed(reference))
    return failure();
  FailureOr<std::optional<uint32_t>> variable =
      templateVariableOffset(*reference, valueOp.getLoc());
  if (failed(variable))
    return failure();
  if (!variable->has_value()) {
    emitError(valueOp.getLoc())
        << "random constraint template state escaped materialization";
    return failure();
  }
  instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, reference->getWidth(), false,
              **variable);
  return success();
}

LogicalResult RandomizeLowering::emitTemplateNode(Value value) {
  Operation *operation = value.getDefiningOp();
  auto resultType = dyn_cast<IntegerType>(value.getType());
  if (!operation || !resultType) {
    emitError(value.getLoc())
        << "random constraint template value is not an integer dataflow node";
    return failure();
  }
  unsigned width = resultType.getWidth();
  if (auto constant = dyn_cast<arith::ConstantOp>(operation)) {
    auto integer = dyn_cast<IntegerAttr>(constant.getValue());
    if (!integer) {
      emitError(operation->getLoc())
          << "random constraint template constant is not integral";
      return failure();
    }
    literalInstruction(width, false, integer.getValue());
    return success();
  }
  FailureOr<bool> dependsOnVariable = templateDependsOnVariable(value);
  if (failed(dependsOnVariable))
    return failure();
  if (!*dependsOnVariable) {
    // A capture is an unconstrained input to the compile-time proof. Fold
    // constants before creating it, and keep predicates over state in the
    // formula so two comparisons see the same state (18.6.1, 18.9).
    FailureOr<Value> materialized = materializeTemplateValue(value);
    if (failed(materialized))
      return failure();
    if (width == 1)
      if (auto constant =
              dyn_cast_or_null<IntegerAttr>(foldConstantValue(*materialized))) {
        literalInstruction(width, false, constant.getValue());
        return success();
      }
    if (width != 1 || isa<sim::SimRandomConstraintValueOp>(operation)) {
      auto [entry, inserted] = materializedTemplateCaptures.try_emplace(value);
      if (inserted) {
        auto index =
            appendTemplateCapture(*materialized, 0, width, operation->getLoc());
        if (failed(index))
          return failure();
        entry->second = *index;
      }
      instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, width, false, entry->second);
      return success();
    }
  }
  if (auto reference = dyn_cast<sim::SimRandomConstraintValueOp>(operation))
    return emitTemplateReference(reference);
  if (isa<arith::TruncIOp, arith::ExtUIOp, arith::ExtSIOp>(operation)) {
    if (operation->getNumOperands() != 1 ||
        failed(emitTemplateValue(operation->getOperand(0))))
      return failure();
    instruction(TALOS_RT_RANDOM_CAST_V1, width, isa<arith::ExtSIOp>(operation));
    return success();
  }
  if (auto compare = dyn_cast<arith::CmpIOp>(operation)) {
    if (failed(emitTemplateValue(compare.getLhs())) ||
        failed(emitTemplateValue(compare.getRhs())))
      return failure();
    uint8_t opcode = 0;
    bool signedComparison = false;
    switch (compare.getPredicate()) {
    case arith::CmpIPredicate::eq:
      opcode = TALOS_RT_RANDOM_EQ_V1;
      break;
    case arith::CmpIPredicate::ne:
      opcode = TALOS_RT_RANDOM_NE_V1;
      break;
    case arith::CmpIPredicate::slt:
      opcode = TALOS_RT_RANDOM_LT_V1;
      signedComparison = true;
      break;
    case arith::CmpIPredicate::sle:
      opcode = TALOS_RT_RANDOM_LE_V1;
      signedComparison = true;
      break;
    case arith::CmpIPredicate::sgt:
      opcode = TALOS_RT_RANDOM_GT_V1;
      signedComparison = true;
      break;
    case arith::CmpIPredicate::sge:
      opcode = TALOS_RT_RANDOM_GE_V1;
      signedComparison = true;
      break;
    case arith::CmpIPredicate::ult:
      opcode = TALOS_RT_RANDOM_LT_V1;
      break;
    case arith::CmpIPredicate::ule:
      opcode = TALOS_RT_RANDOM_LE_V1;
      break;
    case arith::CmpIPredicate::ugt:
      opcode = TALOS_RT_RANDOM_GT_V1;
      break;
    case arith::CmpIPredicate::uge:
      opcode = TALOS_RT_RANDOM_GE_V1;
      break;
    }
    instruction(opcode, width, signedComparison);
    return success();
  }
  if (auto select = dyn_cast<arith::SelectOp>(operation)) {
    if (failed(emitTemplateValue(select.getCondition())) ||
        failed(emitTemplateValue(select.getTrueValue())) ||
        failed(emitTemplateValue(select.getFalseValue())))
      return failure();
    instruction(TALOS_RT_RANDOM_SELECT_V1, width);
    return success();
  }
  if (operation->getNumOperands() != 2 ||
      failed(emitTemplateValue(operation->getOperand(0))) ||
      failed(emitTemplateValue(operation->getOperand(1)))) {
    emitError(operation->getLoc())
        << "random constraint template operation is not encodable: "
        << operation->getName();
    return failure();
  }
  uint8_t opcode = 0;
  bool signedOperation = false;
  if (isa<arith::AddIOp>(operation))
    opcode = TALOS_RT_RANDOM_ADD_V1;
  else if (isa<arith::SubIOp>(operation))
    opcode = TALOS_RT_RANDOM_SUB_V1;
  else if (isa<arith::MulIOp>(operation))
    opcode = TALOS_RT_RANDOM_MUL_V1;
  else if (isa<arith::DivUIOp>(operation))
    opcode = TALOS_RT_RANDOM_DIV_V1;
  else if (isa<arith::DivSIOp>(operation)) {
    opcode = TALOS_RT_RANDOM_DIV_V1;
    signedOperation = true;
  } else if (isa<arith::RemUIOp>(operation))
    opcode = TALOS_RT_RANDOM_MOD_V1;
  else if (isa<arith::RemSIOp>(operation)) {
    opcode = TALOS_RT_RANDOM_MOD_V1;
    signedOperation = true;
  } else if (isa<arith::AndIOp>(operation))
    opcode = TALOS_RT_RANDOM_BIT_AND_V1;
  else if (isa<arith::OrIOp>(operation))
    opcode = TALOS_RT_RANDOM_BIT_OR_V1;
  else if (isa<arith::XOrIOp>(operation))
    opcode = TALOS_RT_RANDOM_BIT_XOR_V1;
  else if (isa<arith::ShLIOp>(operation))
    opcode = TALOS_RT_RANDOM_SHIFT_LEFT_V1;
  else if (isa<arith::ShRUIOp>(operation))
    opcode = TALOS_RT_RANDOM_SHIFT_RIGHT_V1;
  else if (isa<arith::ShRSIOp>(operation)) {
    opcode = TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1;
    signedOperation = true;
  } else {
    emitError(operation->getLoc())
        << "random constraint template operation is not encodable: "
        << operation->getName();
    return failure();
  }
  instruction(opcode, width, signedOperation);
  return success();
}

LogicalResult RandomizeLowering::emitTemplateValue(Value value) {
  if (auto found = emittedTemplateValues.find(value);
      found != emittedTemplateValues.end()) {
    instruction(TALOS_RT_RANDOM_LOAD_VALUE_V1,
                cast<IntegerType>(value.getType()).getWidth(), false,
                found->second);
    return success();
  }
  if (failed(emitTemplateNode(value)))
    return failure();
  // Template nodes are pure. Emit every shared candidate computation once.
  // Variable and capture leaves use fixed-size instructions; shared wide
  // literals also need a slot to avoid copying their word pool at each use.
  // The postfix program now grows with graph nodes and uses, instead of
  // recursively expanding a shared graph into an exponential tree.
  unsigned width = cast<IntegerType>(value.getType()).getWidth();
  bool computed = (templateVariableDependencies.lookup(value) || width == 1) &&
                  !isa<sim::SimRandomConstraintValueOp, arith::ConstantOp>(
                      value.getDefiningOp());
  bool wideLiteral =
      width > 64 && isa<arith::ConstantOp>(value.getDefiningOp());
  if (!value.hasOneUse() && (computed || wideLiteral)) {
    if (programTemporaryCount >= UINT32_MAX) {
      emitError(value.getLoc()) << "random constraint temporary limit exceeded";
      return failure();
    }
    uint32_t slot = static_cast<uint32_t>(programTemporaryCount++);
    emittedTemplateValues[value] = slot;
    instruction(TALOS_RT_RANDOM_STORE_VALUE_V1, width, false, slot);
  }
  return success();
}

FailureOr<std::optional<unsigned>>
RandomizeLowering::arithmeticBinding(Operation *expression) {
  auto path = getRandomConstraintPath(
      expression, arithmeticPropertyWidths,
      [&](Operation *source) -> std::optional<unsigned> {
        auto index = sim::get<sim::metadata::RandomVariable>(source);
        if (!index || index.getValue().isNegative() ||
            index.getValue().getActiveBits() > 64 ||
            index.getValue().getZExtValue() >= planned.size())
          return std::nullopt;
        return index.getValue().getZExtValue();
      });
  if (failed(path))
    return failure();
  if (!*path || !(**path).precise || (**path).isState)
    return std::optional<unsigned>{};
  return std::optional<unsigned>(propertyOffsets[(**path).property] +
                                 (**path).offset);
}

Operation *RandomizeLowering::arithmeticValidity(Operation *expression) {
  if (isa<semantic::SVDistExpressionOp>(expression))
    return nullptr;
  auto known = arithmetic->valid(expression);
  if (failed(known)) {
    arithmeticFailure = true;
    return nullptr;
  }
  return *known;
}

LogicalResult RandomizeLowering::emitProgramExpression(Operation *expression) {
  if (arithmeticFailure)
    return failure();
  if (auto found = emittedArithmeticValues.find(expression);
      found != emittedArithmeticValues.end()) {
    auto width = expressionWidth(expression);
    if (failed(width))
      return failure();
    instruction(TALOS_RT_RANDOM_LOAD_VALUE_V1, *width, false, found->second);
    return success();
  }
  if (failed(emitProgramNode(expression)))
    return failure();
  if (!definesState && !programInstructions.empty()) {
    const EncodedInstruction &last = programInstructions.back();
    if (last.opcode == TALOS_RT_RANDOM_PUSH_CAPTURE_V1 && last.width == 1 &&
        isStatePredicate(expression) &&
        failed(defineStatePredicate(expression, last.operand)))
      return failure();
  }
  if (arithmetic->isNode(expression) && arithmetic->isShared(expression) &&
      !sim::has<sim::metadata::RandomArithmeticPlane>(expression)) {
    auto width = expressionWidth(expression);
    if (failed(width))
      return failure();
    if (programTemporaryCount >= UINT32_MAX) {
      emitError(getSemanticLocation(expression))
          << "random constraint temporary limit exceeded";
      return failure();
    }
    uint32_t slot = static_cast<uint32_t>(programTemporaryCount++);
    emittedArithmeticValues[expression] = slot;
    instruction(TALOS_RT_RANDOM_STORE_VALUE_V1, *width, false, slot);
  }
  return success();
}

bool RandomizeLowering::isStatePredicate(Operation *expression) {
  // A row loop captures one value per row and predicate.
  if (activeRowLoop || dependsOnCandidate(expression) ||
      !dependenciesForExpression(expression).runtimeInput)
    return false;
  // x and z are data in a function and in a conversion to two states. There
  // the planes of the operands decide.
  using Binary = semantic::SVBinaryOperator;
  Operation *user = expression->getParentOp();
  while (user) {
    auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(user);
    auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(user);
    bool joins =
        (unary &&
         unary.getOperatorKind() == semantic::SVUnaryOperator::LogicalNot) ||
        (binary && llvm::is_contained({Binary::LogicalAnd, Binary::LogicalOr,
                                       Binary::LogicalImplication,
                                       Binary::LogicalEquivalence},
                                      binary.getOperatorKind()));
    if (!joins)
      break;
    user = user->getParentOp();
  }
  if (!isa_and_nonnull<semantic::SVExpressionConstraintOp,
                       semantic::SVImplicationConstraintOp,
                       semantic::SVConditionalConstraintOp>(user))
    return false;
  auto isIntegral = [](Operation *operand) {
    auto type = queryNormalizedSemanticType(operand);
    return succeeded(type) && sim::getPackedWidth(*type).has_value();
  };
  SmallVector<Operation *> nested = arithmetic->operands(expression);
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression))
    return unary.getOperatorKind() == semantic::SVUnaryOperator::LogicalNot &&
           llvm::all_of(nested, isIntegral);
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression)) {
    switch (binary.getOperatorKind()) {
    case Binary::Equality:
    case Binary::Inequality:
    case Binary::GreaterThanEqual:
    case Binary::GreaterThan:
    case Binary::LessThanEqual:
    case Binary::LessThan:
    case Binary::LogicalAnd:
    case Binary::LogicalOr:
    case Binary::LogicalImplication:
    case Binary::LogicalEquivalence:
      return llvm::all_of(nested, isIntegral);
    default:
      return false;
    }
  }
  if (!isa<semantic::SVInsideExpressionOp>(expression) ||
      sim::has<sim::metadata::RandomSequenceMatch>(expression))
    return false;
  return llvm::all_of(nested, [&](Operation *item) {
    auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(item);
    if (!range)
      return isIntegral(item);
    return range.getRangeKind() == semantic::SVValueRangeKind::Simple &&
           llvm::all_of(getChildren(range), [&](Operation *endpoint) {
             return isUnboundedEndpoint(endpoint) || isIntegral(endpoint);
           });
  });
}

LogicalResult RandomizeLowering::defineStatePredicate(Operation *expression,
                                                      uint32_t capture) {
  if (!stateDefinitions.captures.insert(capture).second)
    return success();
  auto exchange = [&] {
    std::swap(programInstructions, stateDefinitions.instructions);
    std::swap(emittedArithmeticValues, stateDefinitions.temporaries);
    std::swap(programTemporaryCount, stateDefinitions.temporaryCount);
  };
  exchange();
  llvm::scope_exit restore(exchange);
  llvm::SaveAndRestore defining(definesState, true);
  instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false, capture);
  if (failed(emitProgramNode(expression)))
    return failure();
  instruction(TALOS_RT_RANDOM_LOGICAL_EQUIV_V1, 1);
  instruction(TALOS_RT_RANDOM_END_HARD_V1, 1, false,
              TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1);
  return success();
}

LogicalResult RandomizeLowering::emitProgramNode(Operation *expression) {
  if (arithmeticFailure)
    return failure();
  auto realSelection = arithmetic->realExpression(expression);
  if (failed(realSelection))
    return failure();
  if (*realSelection)
    return emitProgramExpression(*realSelection);
  // A definition is about known values: x and z in a state predicate are an
  // error, which the check before the solve finds.
  if (!isa<semantic::SVDistExpressionOp>(expression) &&
      arithmetic->needed(expression) &&
      !(definesState && isStatePredicate(expression))) {
    auto planes = arithmetic->get(expression);
    if (failed(planes))
      return failure();
    return emitProgramExpression(planes->value);
  }
  if (auto inputs =
          sim::get<sim::metadata::RandomEvaluationInputs>(expression)) {
    auto nested = getChildren(expression);
    if (inputs.getValue().isNegative() ||
        inputs.getValue().getActiveBits() > 64 ||
        inputs.getValue().getZExtValue() + 1 != nested.size())
      return failure();
    FailureOr<unsigned> width = expressionWidth(expression);
    if (failed(width) || failed(emitProgramExpression(nested.back())))
      return failure();
    instruction(TALOS_RT_RANDOM_CAST_V1, *width,
                UnitLowering::isSignedNode(nested.back()));
    return success();
  }
  if (auto dist = dyn_cast<semantic::SVDistExpressionOp>(expression)) {
    if (llvm::is_contained(
            llvm::map_range(distPlans,
                            [](const DistPlan &plan) { return plan.source; }),
            expression)) {
      emitError(getSemanticLocation(expression))
          << "distribution expression was encoded more than once";
      return failure();
    }
    SmallVector<Operation *> nested = getChildren(expression);
    auto itemCountAttr = expression->getAttrOfType<IntegerAttr>("item_count");
    auto itemHasWeight =
        expression->getAttrOfType<DenseI64ArrayAttr>("item_has_weight");
    auto itemWeightKinds =
        expression->getAttrOfType<DenseI64ArrayAttr>("item_weight_kinds");
    auto hasDefaultWeight =
        expression->getAttrOfType<BoolAttr>("has_default_weight");
    auto defaultWeightKind =
        expression->getAttrOfType<IntegerAttr>("default_weight_kind");
    if (!itemCountAttr || itemCountAttr.getValue().isNegative() ||
        itemCountAttr.getValue().getActiveBits() > 64 || !itemHasWeight ||
        !itemWeightKinds || !hasDefaultWeight || !defaultWeightKind) {
      emitError(getSemanticLocation(expression))
          << "distribution expression has malformed metadata";
      return failure();
    }
    uint64_t itemCount = itemCountAttr.getValue().getZExtValue();
    if ((itemCount == 0 && !hasDefaultWeight.getValue()) ||
        itemCount > static_cast<uint64_t>(INT64_MAX) ||
        itemHasWeight.size() != static_cast<int64_t>(itemCount) ||
        itemWeightKinds.size() != static_cast<int64_t>(itemCount) ||
        nested.empty() ||
        (defaultWeightKind.getInt() != 0 && defaultWeightKind.getInt() != 1)) {
      emitError(getSemanticLocation(expression))
          << "distribution expression has inconsistent metadata";
      return failure();
    }

    Operation *target = nested.front();
    while (isa<semantic::SVConversionExpressionOp>(target)) {
      SmallVector<Operation *> converted = getChildren(target);
      if (converted.size() != 1)
        break;
      target = converted.front();
    }
    // A selection or expression target is described by a synthetic
    // property: its value domain is the full range of its own type.
    Property selection{};
    DistTarget distTarget;
    distTarget.value = target;
    auto variable = sim::get<sim::metadata::RandomVariable>(target);
    bool wholeProperty = variable && !variable.getValue().isNegative() &&
                         variable.getValue().getActiveBits() <= 64 &&
                         variable.getValue().getZExtValue() < planned.size();
    if (wholeProperty) {
      distTarget.property =
          static_cast<unsigned>(variable.getValue().getZExtValue());
      distTarget.offset = propertyOffsets[*distTarget.property];
    } else if (!rawDistWeights) {
      // The bounded traversal's materialized proposals sample one complete
      // property per distribution.
      emitError(getSemanticLocation(expression))
          << "dist on anything other than a complete rand property "
             "requires compiler Z3 sampling plans";
      return failure();
    } else {
      FailureOr<unsigned> width = expressionWidth(target);
      if (failed(width))
        return failure();
      selection.width = *width;
      selection.isSigned = UnitLowering::isSignedNode(target);
      if (auto offset =
              sim::get<sim::metadata::RandomVariableBitOffset>(target)) {
        distTarget.offset =
            static_cast<uint32_t>(offset.getValue().getZExtValue());
        APInt field = APInt::getBitsSet(assignmentWidth, distTarget.offset,
                                        distTarget.offset + *width);
        for (auto [index, property] : llvm::enumerate(planned))
          selection.isRandC |=
              property.isRandC && !(field & propertyMasks[index]).isZero();
      } else if (!dependsOnCandidate(target)) {
        emitError(getSemanticLocation(expression))
            << "dist requires its expression to contain a rand variable";
        return failure();
      } else {
        distTarget.exported = true;
      }
    }
    const Property &property =
        distTarget.property ? planned[*distTarget.property] : selection;
    distTarget.width = property.width;
    // Distribution intervals and their sampling ordinals use the common
    // comparison type (18.5.3, 11.8.2). An unsigned item makes a signed
    // variable's bit patterns compare in unsigned order, even on widening.
    distTarget.isSigned = UnitLowering::isSignedNode(nested.front());
    FailureOr<unsigned> comparisonWidth = expressionWidth(nested.front());
    if (auto type = queryNormalizedSemanticType(nested.front());
        succeeded(type) && isa<FloatType>(*type)) {
      emitError(getSemanticLocation(expression))
          << "dist on a real value is not supported yet";
      return failure();
    }
    if (property.width > 64) {
      emitError(getSemanticLocation(expression))
          << "dist on a value wider than 64 bits is not executable yet";
      return failure();
    }
    if (property.isRandC) {
      emitError(getSemanticLocation(expression))
          << "dist cannot weight a randc property";
      return failure();
    }
    if (failed(comparisonWidth) || *comparisonWidth < property.width ||
        (distTarget.isSigned && !property.isSigned)) {
      emitError(getSemanticLocation(expression))
          << "dist requires a non-narrowing conversion to an unsigned "
             "type or a signed widening";
      return failure();
    }

    struct RawDistItem {
      Operation *value;
      Operation *weight;
      bool perRange;
    };
    SmallVector<RawDistItem> rawItems;
    size_t childIndex = 1;
    for (uint64_t index = 0; index != itemCount; ++index) {
      if (childIndex >= nested.size() ||
          (itemHasWeight[index] != 0 && itemHasWeight[index] != 1) ||
          (itemWeightKinds[index] != 0 && itemWeightKinds[index] != 1)) {
        emitError(getSemanticLocation(expression))
            << "distribution item metadata is malformed";
        return failure();
      }
      Operation *value = nested[childIndex++];
      Operation *weight = nullptr;
      if (itemHasWeight[index] != 0) {
        if (childIndex >= nested.size())
          return failure();
        weight = nested[childIndex++];
      }
      rawItems.push_back({value, weight, itemWeightKinds[index] != 0});
    }
    Operation *defaultWeight = nullptr;
    if (hasDefaultWeight.getValue()) {
      if (childIndex >= nested.size()) {
        emitError(getSemanticLocation(expression))
            << "distribution default weight is missing";
        return failure();
      }
      defaultWeight = nested[childIndex++];
    }
    if (childIndex != nested.size()) {
      emitError(getSemanticLocation(expression))
          << "distribution expression has an unexpected child inventory";
      return failure();
    }

    std::function<FailureOr<ParsedConstant>(Operation *)> constantValue;
    constantValue = [&](Operation *constant) -> FailureOr<ParsedConstant> {
      if (isa<semantic::SVConversionExpressionOp>(constant)) {
        SmallVector<Operation *> converted = getChildren(constant);
        if (converted.size() != 1)
          return failure();
        FailureOr<ParsedConstant> value = constantValue(converted.front());
        FailureOr<unsigned> width = expressionWidth(constant);
        if (failed(value) || failed(width))
          return failure();
        bool sign = extendsSign(constant);
        value->value = sign ? value->value.sextOrTrunc(*width)
                            : value->value.zextOrTrunc(*width);
        value->unknown = sign ? value->unknown.sextOrTrunc(*width)
                              : value->unknown.zextOrTrunc(*width);
        return *value;
      }
      if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(constant)) {
        SmallVector<Operation *> operand = getChildren(unary);
        if (operand.size() != 1)
          return failure();
        FailureOr<ParsedConstant> value = constantValue(operand.front());
        FailureOr<unsigned> width = expressionWidth(constant);
        if (failed(value) || failed(width))
          return failure();
        bool sign = UnitLowering::isSignedNode(operand.front());
        value->value = sign ? value->value.sextOrTrunc(*width)
                            : value->value.zextOrTrunc(*width);
        value->unknown = sign ? value->unknown.sextOrTrunc(*width)
                              : value->unknown.zextOrTrunc(*width);
        switch (unary.getOperatorKind()) {
        case semantic::SVUnaryOperator::Plus:
          return *value;
        case semantic::SVUnaryOperator::Minus:
          value->value = -value->value;
          return *value;
        case semantic::SVUnaryOperator::BitwiseNot:
          value->value = ~value->value;
          return *value;
        default:
          return failure();
        }
      }
      std::optional<StringRef> spelling = getConstantSpelling(constant);
      if (!spelling)
        return failure();
      FailureOr<unsigned> width = expressionWidth(constant);
      if (failed(width))
        return failure();
      return parseSVInteger(*spelling, *width, getSemanticLocation(constant));
    };
    auto contextualConstant =
        [&](Operation *endpoint) -> FailureOr<ParsedConstant> {
      FailureOr<ParsedConstant> value = constantValue(endpoint);
      if (failed(value))
        return failure();
      bool sign = UnitLowering::isSignedNode(endpoint);
      value->value = sign ? value->value.sextOrTrunc(*comparisonWidth)
                          : value->value.zextOrTrunc(*comparisonWidth);
      value->unknown = sign ? value->unknown.sextOrTrunc(*comparisonWidth)
                            : value->unknown.zextOrTrunc(*comparisonWidth);
      return *value;
    };
    llvm::DenseMap<Operation *, std::pair<uint32_t, Value>> weights;
    std::optional<std::pair<uint32_t, Value>> implicitWeight;
    auto materializeWeight =
        [&](Operation *weight,
            bool &isSigned) -> FailureOr<std::pair<uint32_t, Value>> {
      if (weight) {
        if (auto found = weights.find(weight); found != weights.end()) {
          isSigned = false;
          return found->second;
        }
        if (dependsOnCandidate(weight)) {
          auto width = expressionWidth(weight);
          auto type = getNormalizedSemanticType(weight);
          if (!rawDistWeights || failed(width) || failed(type) ||
              !getIntegralRandomWidth(*type)) {
            emitError(getSemanticLocation(weight))
                << "candidate dist weights require integral compiler Z3 "
                   "sampling plans";
            return failure();
          }
          Type weightType =
              builder.getIntegerType(std::max<unsigned>(64, *width));
          Value placeholder =
              arith::ConstantOp::create(builder, location, weightType,
                                        builder.getIntegerAttr(weightType, 0));
          uint32_t capture = static_cast<uint32_t>(programCaptures.size());
          programCaptures.push_back(placeholder);
          expressionWeightSources.resize(capture + 1, nullptr);
          expressionWeightSlots.resize(capture + 1);
          expressionWeightScales.resize(capture + 1);
          expressionWeightSources[capture] = weight;
          auto result = std::make_pair(capture, placeholder);
          weights[weight] = result;
          isSigned = false;
          return result;
        }
        FailureOr<SafeConstraintValue> safe = safeConstraintValue(weight);
        FailureOr<Value> lowered = succeeded(safe)
                                       ? FailureOr<Value>(safe->value)
                                       : FailureOr<Value>(failure());
        FailureOr<Value> scalar =
            succeeded(lowered)
                ? unit.toPackedScalar(*lowered, getSemanticLocation(weight))
                : FailureOr<Value>(failure());
        // The call fails before the solver runs if a weight is x or z.
        if (succeeded(scalar))
          if (auto logic = dyn_cast<sim::LogicType>((*scalar).getType()))
            scalar = sim::SimLogicToBitsOp::create(
                         builder, location,
                         builder.getIntegerType(logic.getWidth()), *scalar)
                         .getResult();
        if (failed(scalar) || !isa<IntegerType>((*scalar).getType())) {
          emitError(getSemanticLocation(weight))
              << "dist weights must be packed integral values";
          return failure();
        }
        // IEEE 1800-2023 18.5.3 interprets the self-determined weight
        // expression as unsigned, including signed negative bit patterns.
        if (!rawDistWeights &&
            cast<IntegerType>((*scalar).getType()).getWidth() > 64) {
          emitError(getSemanticLocation(weight))
              << "dist weights wider than 64 bits are not executable yet";
          return failure();
        }
        isSigned = false;
        Type weightType =
            rawDistWeights
                ? builder.getIntegerType(std::max<unsigned>(
                      64, cast<IntegerType>((*scalar).getType()).getWidth()))
                : i64;
        FailureOr<Value> extended = unit.convert(
            *scalar, weightType, isSigned, getSemanticLocation(weight), false);
        if (failed(extended))
          return failure();
        uint32_t capture = static_cast<uint32_t>(programCaptures.size());
        programCaptures.push_back(*extended);
        auto result = std::make_pair(capture, *extended);
        weights[weight] = result;
        return result;
      }
      isSigned = false;
      if (!implicitWeight) {
        uint32_t capture = static_cast<uint32_t>(programCaptures.size());
        Value one = constant64(1);
        programCaptures.push_back(one);
        implicitWeight = std::make_pair(capture, one);
      }
      return *implicitWeight;
    };

    // Runtime endpoints retain their self-determined range size before
    // intersection with the rand property's domain or other constraints.
    // The footer carries clipped ordinal bounds and the exact original mass.
    auto staticEndpointInDomain = [&](Operation *endpoint) {
      FailureOr<ParsedConstant> parsed = contextualConstant(endpoint);
      if (failed(parsed))
        return false;
      if (!parsed->unknown.isZero())
        return true; // The constant path diagnoses unknown bits below.
      if (distTarget.isSigned)
        return parsed->value.sge(APInt::getSignedMinValue(property.width)
                                     .sext(*comparisonWidth)) &&
               parsed->value.sle(APInt::getSignedMaxValue(property.width)
                                     .sext(*comparisonWidth));
      return parsed->value.ule(
          APInt::getLowBitsSet(*comparisonWidth, property.width));
    };
    // An inverted range has no members and contributes no mass (11.4.13
    // and 18.5.3, lrm-2023.txt:18630–18635,34757–34761).
    llvm::erase_if(rawItems, [&](const RawDistItem &item) {
      if (!isa<semantic::SVValueRangeExpressionOp>(item.value))
        return false;
      auto endpoints = getChildren(item.value);
      if (endpoints.size() != 2 ||
          llvm::any_of(endpoints, [this](Operation *expression) {
            return dependsOnCandidate(expression);
          }))
        return false;
      auto left = contextualConstant(endpoints[0]);
      auto right = contextualConstant(endpoints[1]);
      if (failed(left) || failed(right) || !left->unknown.isZero() ||
          !right->unknown.isZero())
        return false;
      return distTarget.isSigned ? left->value.sgt(right->value)
                                 : left->value.ugt(right->value);
    });
    if (rawItems.empty() && !defaultWeight) {
      emptyDistributions.insert(expression);
      emitLiteral(false);
      return success();
    }
    bool capturedIntervals = rawItems.empty() && defaultWeight;
    for (const RawDistItem &item : rawItems) {
      auto endpoints = isa<semantic::SVValueRangeExpressionOp>(item.value)
                           ? getChildren(item.value)
                           : SmallVector<Operation *>{item.value};
      if (endpoints.empty() || endpoints.size() > 2)
        return failure();
      for (Operation *endpoint : endpoints)
        capturedIntervals |= !staticEndpointInDomain(endpoint);
    }
    if (capturedIntervals) {
      if (!rawDistWeights) {
        emitError(getSemanticLocation(expression))
            << "dynamic or clipped dist intervals require compiler Z3 "
               "sampling plans";
        return failure();
      }
      if (defaultWeight && defaultWeightKind.getInt() == 0) {
        emitError(getSemanticLocation(defaultWeight))
            << "a default dist specification must use the :/ operator";
        return failure();
      }
      auto orderedType = builder.getIntegerType(*comparisonWidth + 1);
      auto orderedConstant = [&](const APInt &bits) -> Value {
        return arith::ConstantOp::create(
            builder, location, orderedType,
            builder.getIntegerAttr(orderedType, bits));
      };
      APInt minimum = distTarget.isSigned
                          ? APInt::getSignedMinValue(property.width)
                                .sext(orderedType.getWidth())
                          : APInt(orderedType.getWidth(), 0);
      APInt maximum =
          distTarget.isSigned
              ? APInt::getSignedMaxValue(property.width)
                    .sext(orderedType.getWidth())
              : APInt::getLowBitsSet(orderedType.getWidth(), property.width);
      Value domainMinimum = orderedConstant(minimum);
      Value domainMaximum = orderedConstant(maximum);
      Value one = orderedConstant(APInt(orderedType.getWidth(), 1));
      auto endpointValue = [&](Operation *endpoint) -> FailureOr<Value> {
        if (dependsOnCandidate(endpoint)) {
          emitError(getSemanticLocation(endpoint))
              << "dist endpoints that depend on randomized properties are "
                 "not executable yet";
          return failure();
        }
        FailureOr<SafeConstraintValue> safe = safeConstraintValue(endpoint);
        FailureOr<Value> scalar =
            succeeded(safe)
                ? toRandomScalar(safe->value, getSemanticLocation(endpoint))
                : FailureOr<Value>(failure());
        if (failed(scalar) || !isa<IntegerType>((*scalar).getType())) {
          emitError(getSemanticLocation(endpoint))
              << "dynamic dist endpoints must be two-state integral values";
          return failure();
        }
        FailureOr<Value> contextual =
            unit.convert(*scalar, builder.getIntegerType(*comparisonWidth),
                         UnitLowering::isSignedNode(endpoint),
                         getSemanticLocation(endpoint), false);
        return succeeded(contextual)
                   ? unit.convert(*contextual, orderedType, distTarget.isSigned,
                                  getSemanticLocation(endpoint), false)
                   : FailureOr<Value>(failure());
      };
      auto capture = [&](Value value) {
        uint32_t index = static_cast<uint32_t>(programCaptures.size());
        programCaptures.push_back(value);
        return index;
      };
      DistPlan plan{expression,
                    distTarget,
                    activeProgramConstraintBlock,
                    {},
                    activeSoftDistSource};
      SmallVector<std::pair<uint32_t, Value>> rawWeights;
      for (auto [identity, item] : llvm::enumerate(rawItems)) {
        auto endpoints = isa<semantic::SVValueRangeExpressionOp>(item.value)
                             ? getChildren(item.value)
                             : SmallVector<Operation *>{item.value};
        if (endpoints.size() !=
            (isa<semantic::SVValueRangeExpressionOp>(item.value) ? 2u : 1u))
          return failure();
        if (llvm::any_of(endpoints, [this](Operation *expression) {
              return dependsOnCandidate(expression);
            })) {
          // Export candidate-dependent bounds with the other distribution
          // inputs. Their clipped values become captures after the
          // companion variables are sampled (18.5.3,
          // lrm-2023.txt:34794–34809).
          DistIntervalExpression interval{endpoints.front(), endpoints.back(),
                                          *comparisonWidth, property.width,
                                          distTarget.isSigned};
          uint32_t lowerCapture = capture(constant64(0));
          uint32_t upperCapture = capture(constant64(0));
          expressionBounds[lowerCapture] = {interval, /*upper=*/false};
          expressionBounds[upperCapture] = {interval, /*upper=*/true};
          bool weightSigned = false;
          auto weight = materializeWeight(item.weight, weightSigned);
          if (failed(weight))
            return failure();
          rawWeights.push_back(*weight);
          Value mass = weight->second;
          uint32_t massCapture = weight->first;
          if (!item.perRange) {
            Type massType = builder.getIntegerType(
                cast<IntegerType>(mass.getType()).getWidth() +
                orderedType.getWidth());
            mass =
                arith::ConstantOp::create(builder, location, massType,
                                          builder.getIntegerAttr(massType, 0));
            massCapture = capture(mass);
            expressionMasses[massCapture] = {interval, weight->first};
          }
          plan.ranges.push_back({lowerCapture, upperCapture, 1, 1, massCapture,
                                 false, mass, identity, true,
                                 TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL});
          continue;
        }
        FailureOr<Value> first = endpointValue(endpoints.front());
        FailureOr<Value> second =
            endpoints.size() == 2 ? endpointValue(endpoints.back()) : first;
        if (failed(first) || failed(second))
          return failure();
        Value ascending = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, *first, *second);
        Value lower = *first;
        Value upper = *second;
        Value distance = arith::SubIOp::create(builder, location, upper, lower);
        Value extent = arith::AddIOp::create(builder, location, distance, one);
        Value zero = orderedConstant(APInt(orderedType.getWidth(), 0));
        Value cardinality =
            arith::SelectOp::create(builder, location, ascending, extent, zero);
        Value aboveMinimum = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sge, lower, domainMinimum);
        Value belowMaximum = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, upper, domainMaximum);
        Value clippedLower = arith::SelectOp::create(
            builder, location, aboveMinimum, lower, domainMinimum);
        Value clippedUpper = arith::SelectOp::create(
            builder, location, belowMaximum, upper, domainMaximum);
        Value nonempty =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sle,
                                  clippedLower, clippedUpper);
        Value biasedLower = arith::SubIOp::create(builder, location,
                                                  clippedLower, domainMinimum);
        Value biasedUpper = arith::SubIOp::create(builder, location,
                                                  clippedUpper, domainMinimum);
        biasedLower = arith::SelectOp::create(builder, location, nonempty,
                                              biasedLower, one);
        biasedUpper = arith::SelectOp::create(
            builder, location, nonempty, biasedUpper,
            orderedConstant(APInt(orderedType.getWidth(), 0)));
        FailureOr<Value> lower64 =
            unit.convert(biasedLower, i64, false, location, false);
        FailureOr<Value> upper64 =
            unit.convert(biasedUpper, i64, false, location, false);
        if (failed(lower64) || failed(upper64))
          return failure();
        uint32_t lowerCapture = capture(*lower64);
        uint32_t upperCapture = capture(*upper64);
        bool weightSigned = false;
        FailureOr<std::pair<uint32_t, Value>> weight =
            materializeWeight(item.weight, weightSigned);
        if (failed(weight))
          return failure();
        rawWeights.push_back(*weight);
        uint32_t massCapture = weight->first;
        Value mass = weight->second;
        if (!item.perRange) {
          auto massType = builder.getIntegerType(
              cast<IntegerType>(mass.getType()).getWidth() +
              orderedType.getWidth());
          FailureOr<Value> extendedWeight =
              unit.convert(mass, massType, false, location, false);
          FailureOr<Value> extendedCardinality =
              unit.convert(cardinality, massType, false, location, false);
          if (failed(extendedWeight) || failed(extendedCardinality))
            return failure();
          mass = arith::MulIOp::create(builder, location, *extendedWeight,
                                       *extendedCardinality);
          massCapture = capture(mass);
          if (weight->first < expressionWeightSources.size() &&
              expressionWeightSources[weight->first]) {
            uint32_t scale = capture(cardinality);
            expressionWeightSources.resize(massCapture + 1, nullptr);
            expressionWeightSlots.resize(massCapture + 1);
            expressionWeightScales.resize(massCapture + 1);
            expressionWeightSources[massCapture] = item.weight;
            expressionWeightScales[massCapture] = scale;
          }
        }
        plan.ranges.push_back({lowerCapture, upperCapture, 1, 1, massCapture,
                               false, mass, identity, true,
                               TALOS_RT_RANDOM_DIST_CAPTURED_INTERVAL, *lower64,
                               *upper64});
      }
      if (defaultWeight) {
        bool weightSigned = false;
        FailureOr<std::pair<uint32_t, Value>> weight =
            materializeWeight(defaultWeight, weightSigned);
        if (failed(weight))
          return failure();
        uint64_t cardinality =
            property.width == 64 ? 0 : uint64_t{1} << property.width;
        plan.ranges.push_back({0,
                               cardinality,
                               1,
                               1,
                               weight->first,
                               false,
                               weight->second,
                               rawItems.size(),
                               true,
                               TALOS_RT_RANDOM_DIST_DEFAULT_COMPLEMENT,
                               {},
                               {}});
      }
      auto emitMatch = [&](const DistRangePlan &range) -> LogicalResult {
        auto emitOrdinal = [&]() -> LogicalResult {
          if (failed(emitProgramExpression(nested.front())))
            return failure();
          instruction(TALOS_RT_RANDOM_CAST_V1, property.width);
          instruction(TALOS_RT_RANDOM_CAST_V1, 64);
          if (distTarget.isSigned) {
            instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, false, 0,
                        uint64_t{1} << (property.width - 1));
            instruction(TALOS_RT_RANDOM_BIT_XOR_V1, 64);
          }
          return success();
        };
        if (failed(emitOrdinal()))
          return failure();
        if (failed(emitBoundValue(range.lower)))
          return failure();
        instruction(TALOS_RT_RANDOM_GE_V1, 1);
        if (failed(emitOrdinal()))
          return failure();
        if (failed(emitBoundValue(range.cardinality)))
          return failure();
        instruction(TALOS_RT_RANDOM_LE_V1, 1);
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        if (auto bound = expressionBounds.find(range.lower);
            bound != expressionBounds.end())
          for (Operation *endpoint :
               {bound->second.interval.first, bound->second.interval.last})
            if (Operation *valid = arithmeticValidity(endpoint)) {
              if (failed(emitProgramExpression(valid)))
                return failure();
              instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
            }
        return success();
      };
      auto emitPositive = [&](uint32_t index, Value weight) -> LogicalResult {
        unsigned width = cast<IntegerType>(weight.getType()).getWidth();
        if (failed(emitWeightValue(index, weight)))
          return failure();
        instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, width, false, 0, 0);
        instruction(TALOS_RT_RANDOM_GT_V1, 1);
        if (index < expressionWeightSources.size() &&
            expressionWeightSources[index])
          if (Operation *valid =
                  arithmeticValidity(expressionWeightSources[index])) {
            if (failed(emitProgramExpression(valid)))
              return failure();
            instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
          }
        return success();
      };
      bool firstSupport = true;
      for (size_t index = 0; index != rawItems.size(); ++index) {
        const DistRangePlan &range = plan.ranges[index];
        if (failed(emitMatch(range)))
          return failure();
        if (failed(emitPositive(range.weightCapture, range.weight)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        // The unscaled weight capture is shared by all its source uses;
        // keeping it in the predicate also records its precise ABI width.
        if (range.weightCapture != rawWeights[index].first) {
          if (failed(emitPositive(rawWeights[index].first,
                                  rawWeights[index].second)))
            return failure();
          instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        }
        if (!firstSupport)
          instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
        firstSupport = false;
      }
      if (defaultWeight) {
        bool firstExplicit = true;
        for (size_t index = 0; index != rawItems.size(); ++index) {
          if (failed(emitMatch(plan.ranges[index])))
            return failure();
          if (!firstExplicit)
            instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
          firstExplicit = false;
        }
        if (firstExplicit)
          emitLiteral(false);
        instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
        if (failed(emitPositive(plan.ranges.back().weightCapture,
                                plan.ranges.back().weight)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        if (!firstSupport)
          instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
        firstSupport = false;
      }
      if (firstSupport)
        emitLiteral(false);
      distPlans.push_back(std::move(plan));
      return success();
    }

    auto constantBits = [&](Operation *value) -> FailureOr<uint64_t> {
      FailureOr<ParsedConstant> parsed = contextualConstant(value);
      if (failed(parsed)) {
        emitError(getSemanticLocation(value))
            << "dist range endpoints must be compile-time integral "
               "constants";
        return failure();
      }
      if (!parsed->unknown.isZero()) {
        emitError(getSemanticLocation(value))
            << "dist range endpoints must be two-state constants";
        return failure();
      }
      APInt bits = parsed->value;
      if (distTarget.isSigned) {
        APInt minimum =
            APInt::getSignedMinValue(property.width).sext(*comparisonWidth);
        APInt maximum =
            APInt::getSignedMaxValue(property.width).sext(*comparisonWidth);
        if (bits.slt(minimum) || bits.sgt(maximum)) {
          emitError(getSemanticLocation(value))
              << "dist endpoint is outside the rand property domain";
          return failure();
        }
      } else {
        APInt maximum = APInt::getLowBitsSet(*comparisonWidth, property.width);
        if (bits.ugt(maximum)) {
          emitError(getSemanticLocation(value))
              << "dist endpoint is outside the rand property domain";
          return failure();
        }
      }
      uint64_t propertyBits = bits.trunc(property.width).getZExtValue();
      if (distTarget.isSigned)
        propertyBits ^= uint64_t{1} << (property.width - 1);
      return propertyBits;
    };

    struct PendingRange {
      uint64_t lower;
      uint64_t cardinality;
      Operation *weight;
      bool perRange;
      uint64_t denominator;
      uint64_t selectionCardinality;
      bool isDefault;
      uint64_t identity;
    };
    SmallVector<PendingRange> pending;
    SmallVector<std::pair<uint64_t, uint64_t>> explicitIntervals;
    auto appendItemRange = [&](const RawDistItem &item) -> LogicalResult {
      uint64_t lower = 0;
      uint64_t upper = 0;
      if (auto range =
              dyn_cast<semantic::SVValueRangeExpressionOp>(item.value)) {
        SmallVector<Operation *> endpoints = getChildren(range);
        if (endpoints.size() != 2) {
          emitError(getSemanticLocation(item.value))
              << "dist range has malformed endpoints";
          return failure();
        }
        FailureOr<uint64_t> first = constantBits(endpoints[0]);
        FailureOr<uint64_t> second = constantBits(endpoints[1]);
        if (failed(first) || failed(second))
          return failure();
        lower = *first;
        upper = *second;
      } else {
        FailureOr<uint64_t> singleton = constantBits(item.value);
        if (failed(singleton))
          return failure();
        lower = upper = *singleton;
      }
      uint64_t cardinality = upper - lower + 1;
      if (!rawDistWeights && cardinality == 0 && item.perRange &&
          property.domains.empty()) {
        emitError(getSemanticLocation(item.value))
            << "a per-range dist weight cannot span the complete 64-bit "
               "domain";
        return failure();
      }
      pending.push_back({lower, cardinality, item.weight, item.perRange,
                         cardinality, cardinality, false, pending.size()});
      explicitIntervals.emplace_back(lower, upper);
      return success();
    };
    for (const RawDistItem &item : rawItems)
      if (failed(appendItemRange(item)))
        return failure();

    if (defaultWeight) {
      llvm::sort(explicitIntervals);
      SmallVector<std::pair<uint64_t, uint64_t>> merged;
      for (auto interval : explicitIntervals) {
        if (merged.empty() || (merged.back().second != UINT64_MAX &&
                               interval.first > merged.back().second + 1)) {
          merged.push_back(interval);
        } else {
          merged.back().second =
              std::max(merged.back().second, interval.second);
        }
      }
      uint64_t domainMaximum = property.width == 64
                                   ? UINT64_MAX
                                   : (uint64_t{1} << property.width) - 1;
      SmallVector<std::pair<uint64_t, uint64_t>> complement;
      uint64_t next = 0;
      bool exhausted = false;
      for (auto interval : merged) {
        if (next < interval.first)
          complement.emplace_back(next, interval.first - 1);
        if (interval.second == UINT64_MAX) {
          exhausted = true;
          break;
        }
        next = interval.second + 1;
      }
      if (!exhausted && next <= domainMaximum)
        complement.emplace_back(next, domainMaximum);
      uint64_t defaultCardinality = 0;
      for (auto interval : complement) {
        uint64_t cardinality = interval.second - interval.first + 1;
        uint64_t updated = defaultCardinality + cardinality;
        if (updated < defaultCardinality)
          defaultCardinality = 0;
        else
          defaultCardinality = updated;
      }
      bool defaultPerRange = defaultWeightKind.getInt() != 0;
      if (!defaultPerRange) {
        emitError(getSemanticLocation(defaultWeight))
            << "a default dist specification must use the :/ operator";
        return failure();
      }
      if (!rawDistWeights && defaultPerRange && property.domains.empty() &&
          !complement.empty() && defaultCardinality == 0) {
        emitError(getSemanticLocation(defaultWeight))
            << "a per-range default dist weight cannot cover the complete "
               "64-bit domain";
        return failure();
      }
      for (auto interval : complement)
        pending.push_back({interval.first, interval.second - interval.first + 1,
                           defaultWeight, defaultPerRange, defaultCardinality,
                           interval.second - interval.first + 1, true,
                           rawItems.size()});
    }

    if (!rawDistWeights && !property.domains.empty()) {
      constexpr uint64_t maxFiniteDistDomain = uint64_t{1} << 20;
      uint64_t semanticCardinality = propertyDomainCardinality(property);
      if (semanticCardinality == 0 ||
          semanticCardinality > maxFiniteDistDomain) {
        emitError(getSemanticLocation(expression))
            << "dist over a finite semantic domain currently requires at "
               "most 2^20 property values";
        return failure();
      }
      uint64_t defaultCardinality = 0;
      for (PendingRange &range : pending) {
        range.selectionCardinality = 0;
        for (uint64_t index = 0; index != semanticCardinality; ++index) {
          uint64_t candidate =
              materializeConstantPropertyDomainIndex(property, index);
          if (distTarget.isSigned)
            candidate ^= uint64_t{1} << (property.width - 1);
          bool matches = range.cardinality == 0 ||
                         (candidate >= range.lower &&
                          candidate - range.lower < range.cardinality);
          if (matches)
            ++range.selectionCardinality;
        }
        if (range.isDefault)
          defaultCardinality += range.selectionCardinality;
      }
      for (PendingRange &range : pending) {
        if (!range.perRange)
          continue;
        range.denominator =
            range.isDefault ? defaultCardinality : range.selectionCardinality;
      }
      llvm::erase_if(pending, [](const PendingRange &range) {
        return range.selectionCardinality == 0;
      });
    }

    uint64_t normalization = 1;
    for (const PendingRange &range : pending) {
      if (rawDistWeights || !range.perRange)
        continue;
      uint64_t divisor = std::gcd(normalization, range.denominator);
      uint64_t factor = range.denominator / divisor;
      if (normalization > UINT64_MAX / factor) {
        emitError(getSemanticLocation(expression))
            << "dist per-range normalization exceeds 64 bits";
        return failure();
      }
      normalization *= factor;
    }

    DistPlan plan{expression,
                  distTarget,
                  activeProgramConstraintBlock,
                  {},
                  activeSoftDistSource};
    for (const PendingRange &range : pending) {
      bool weightSigned = false;
      FailureOr<std::pair<uint32_t, Value>> weight =
          materializeWeight(range.weight, weightSigned);
      if (failed(weight))
        return failure();
      uint64_t coefficient = rawDistWeights ? 1
                             : range.perRange
                                 ? normalization / range.denominator
                                 : normalization;
      if (!rawDistWeights &&
          (range.selectionCardinality == 0 ||
           coefficient > UINT64_MAX / range.selectionCardinality)) {
        emitError(getSemanticLocation(expression))
            << "dist range selection mass exceeds 64 bits";
        return failure();
      }
      uint64_t selectionCoefficient = coefficient * range.selectionCardinality;
      plan.ranges.push_back({range.lower, range.cardinality, coefficient,
                             selectionCoefficient, weight->first, weightSigned,
                             weight->second, range.identity, range.perRange});
    }
    if (plan.ranges.empty()) {
      emitError(getSemanticLocation(expression))
          << "distribution has no supported values";
      return failure();
    }
    distPlans.push_back(std::move(plan));

    auto emitWeightPositive = [&](Operation *weight) -> LogicalResult {
      bool weightSigned = false;
      FailureOr<std::pair<uint32_t, Value>> materialized =
          materializeWeight(weight, weightSigned);
      if (failed(materialized))
        return failure();
      unsigned width =
          cast<IntegerType>(materialized->second.getType()).getWidth();
      if (failed(emitWeightValue(materialized->first, materialized->second)))
        return failure();
      instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, width, false, 0, 0);
      instruction(TALOS_RT_RANDOM_GT_V1, 1, weightSigned);
      if (materialized->first < expressionWeightSources.size() &&
          expressionWeightSources[materialized->first])
        if (Operation *valid = arithmeticValidity(weight)) {
          if (failed(emitProgramExpression(valid)))
            return failure();
          instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        }
      return success();
    };
    auto emitMatch = [&](Operation *value) -> LogicalResult {
      if (auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(value)) {
        SmallVector<Operation *> endpoints = getChildren(range);
        if (endpoints.size() != 2)
          return failure();
        FailureOr<uint64_t> first = constantBits(endpoints[0]);
        FailureOr<uint64_t> second = constantBits(endpoints[1]);
        if (failed(first) || failed(second))
          return failure();
        if (failed(emitProgramExpression(nested.front())) ||
            failed(emitProgramExpression(endpoints[0])))
          return failure();
        instruction(TALOS_RT_RANDOM_GE_V1, 1,
                    UnitLowering::isSignedNode(nested.front()));
        if (failed(emitProgramExpression(nested.front())) ||
            failed(emitProgramExpression(endpoints[1])))
          return failure();
        instruction(TALOS_RT_RANDOM_LE_V1, 1,
                    UnitLowering::isSignedNode(nested.front()));
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        return success();
      }
      if (failed(emitProgramExpression(nested.front())) ||
          failed(emitProgramExpression(value)))
        return failure();
      instruction(TALOS_RT_RANDOM_EQ_V1, 1,
                  UnitLowering::isSignedNode(nested.front()));
      return success();
    };

    bool firstSupport = true;
    for (const RawDistItem &item : rawItems) {
      if (failed(emitMatch(item.value)) ||
          failed(emitWeightPositive(item.weight)))
        return failure();
      instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      if (!firstSupport)
        instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
      firstSupport = false;
    }
    if (defaultWeight) {
      bool firstExplicit = true;
      for (const RawDistItem &item : rawItems) {
        if (failed(emitMatch(item.value)))
          return failure();
        if (!firstExplicit)
          instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
        firstExplicit = false;
      }
      instruction(TALOS_RT_RANDOM_LOGICAL_NOT_V1, 1);
      if (failed(emitWeightPositive(defaultWeight)))
        return failure();
      instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      if (!firstSupport)
        instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
      firstSupport = false;
    }
    if (firstSupport)
      emitLiteral(false);
    return success();
  }
  FailureOr<unsigned> width = expressionWidth(expression);
  if (failed(width))
    return failure();
  if (sim::has<sim::metadata::RandomEvaluationError>(expression)) {
    // Creation validity carries ERROR separately. The solver must never
    // read an invalid slice, including one eliminated by a state guard.
    literalInstruction(*width, false, APInt::getZero(*width));
    return success();
  }
  auto normalizedType = queryNormalizedSemanticType(expression);
  bool floating = succeeded(normalizedType) && isa<FloatType>(*normalizedType);
  auto emitRealProperty = [&](unsigned index) -> LogicalResult {
    if (index >= realPropertyLeaves.size())
      return failure();
    RealPropertyLeaf leaf = realPropertyLeaves[index];
    if (*width != leaf.type.getWidth())
      return failure();
    auto found = realPropertyCaptures.find(index);
    if (found == realPropertyCaptures.end()) {
      unsigned precision = leaf.type.getWidth();
      Value payload = arith::BitcastOp::create(
          builder, location, builder.getIntegerType(precision), leaf.current);
      if (precision != 64)
        payload = arith::ExtUIOp::create(builder, location, i64, payload);
      uint32_t capture = static_cast<uint32_t>(programCaptures.size());
      programCaptures.push_back(payload);
      programCaptures.push_back(
          arith::ExtUIOp::create(builder, location, i64, leaf.enabled));
      found =
          realPropertyCaptures.insert({index, {capture, capture + 1}}).first;
    }
    // Active candidates decode numeric coordinates. Inactive properties
    // retain their complete original IEEE payload, including NaN/infinity.
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 1, false,
                found->second.second);
    instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, leaf.width, false,
                leaf.offset);
    instruction(*width == 32 ? TALOS_RT_RANDOM_REAL32_FROM_RANK_V1
                             : TALOS_RT_RANDOM_REAL64_FROM_RANK_V1,
                *width);
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, *width, false,
                found->second.first);
    instruction(*width == 32 ? TALOS_RT_RANDOM_REAL32_BITS_V1
                             : TALOS_RT_RANDOM_REAL64_BITS_V1,
                *width);
    instruction(TALOS_RT_RANDOM_SELECT_V1, *width);
    return success();
  };
  if (auto bitOffset =
          sim::get<sim::metadata::RandomVariableBitOffset>(expression)) {
    const APInt &offsetValue = bitOffset.getValue();
    if (offsetValue.isNegative() || offsetValue.getActiveBits() > 64 ||
        offsetValue.getZExtValue() >= totalWidth ||
        *width > totalWidth - offsetValue.getZExtValue()) {
      emitError(getSemanticLocation(expression))
          << "random constraint value-path binding is invalid";
      return failure();
    }
    if (floating) {
      auto found = realPropertyOffsets.find(offsetValue.getZExtValue());
      return found == realPropertyOffsets.end()
                 ? failure()
                 : emitRealProperty(found->second);
    }
    instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, *width,
                UnitLowering::isSignedNode(expression),
                static_cast<uint32_t>(offsetValue.getZExtValue()));
    return success();
  }
  if (auto variable = sim::get<sim::metadata::RandomVariable>(expression)) {
    APInt indexValue = variable.getValue();
    if (indexValue.isNegative() || indexValue.getActiveBits() > 64 ||
        indexValue.getZExtValue() >= planned.size()) {
      emitError(getSemanticLocation(expression))
          << "random constraint variable index is malformed";
      return failure();
    }
    unsigned index = static_cast<unsigned>(indexValue.getZExtValue());
    if (floating) {
      auto found = realPropertyOffsets.find(propertyOffsets[index]);
      return found == realPropertyOffsets.end()
                 ? failure()
                 : emitRealProperty(found->second);
    }
    instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, planned[index].width,
                planned[index].isSigned, propertyOffsets[index]);
    return success();
  }
  auto emitRealConstant = [&](double value) {
    auto payload = builder.getFloatAttr(*normalizedType, value);
    literalInstruction(*width, false, payload.getValue().bitcastToAPInt());
    instruction(*width == 32 ? TALOS_RT_RANDOM_REAL32_BITS_V1
                             : TALOS_RT_RANDOM_REAL64_BITS_V1,
                *width);
  };
  if (std::optional<StringRef> spelling = getConstantSpelling(expression)) {
    if (floating) {
      double value;
      if (spelling->getAsDouble(value)) {
        emitError(getSemanticLocation(expression))
            << "invalid IEEE real literal";
        return failure();
      }
      emitRealConstant(value);
      return success();
    }
    FailureOr<ParsedConstant> parsed =
        parseSVInteger(*spelling, *width, getSemanticLocation(expression));
    if (failed(parsed) || !parsed->unknown.isZero()) {
      emitError(getSemanticLocation(expression))
          << "four-state constants are not executable in the runtime "
             "random solver";
      return failure();
    }
    literalInstruction(*width, UnitLowering::isSignedNode(expression),
                       parsed->value);
    return success();
  }
  // The solver compares a real variable with a constant by its rank, which it
  // can't see behind the gates of a conversion, such as that of r < 5.
  if (floating && isa<semantic::SVConversionExpressionOp>(expression) &&
      !sim::has<sim::metadata::RandomArithmeticNode>(expression))
    if (std::optional<double> value = evaluateRealConstant(
            expression, [](Operation *) { return std::nullopt; })) {
      emitRealConstant(*value);
      return success();
    }
  SmallVector<Operation *> nested = arithmetic->operands(expression);
  if (isa<semantic::SVMinTypMaxExpressionOp>(expression)) {
    auto selected = expression->getAttrOfType<IntegerAttr>("selected_index");
    if (nested.size() != 3 || !selected || selected.getValue().isNegative() ||
        selected.getValue().getActiveBits() > 64 ||
        selected.getValue().getZExtValue() >= nested.size()) {
      emitError(getSemanticLocation(expression))
          << "random min:typ:max expression has no valid selected branch";
      return failure();
    }
    return emitProgramExpression(nested[selected.getValue().getZExtValue()]);
  }
  // A captured IEEE value is its payload.
  auto markReal = [&] {
    if (floating)
      instruction(*width == 32 ? TALOS_RT_RANDOM_REAL32_BITS_V1
                               : TALOS_RT_RANDOM_REAL64_BITS_V1,
                  *width);
  };
  auto captureExpression = [&]() -> LogicalResult {
    // Consult the bank before lowering the source. In particular, a shared
    // frozen-plane projection must not rematerialize its address, snapshot
    // and active-bit mask once for every graph edge that reads the capture.
    Operation *key = activeRowLoop ? arithmetic->canonical(expression)
                                   : arithmetic->stateKey(expression);
    if (activeRowLoop)
      if (auto found = activeRowLoop->captures.find(key);
          found != activeRowLoop->captures.end()) {
        instruction(TALOS_RT_RANDOM_PUSH_ROW_V2, *width,
                    UnitLowering::isSignedNode(expression), found->second);
        markReal();
        return success();
      }
    auto readState = [&] {
      auto state = stateDefinitions.states.try_emplace(
          key, static_cast<uint32_t>(stateDefinitions.states.size()));
      ++stateDefinitions.reads;
      instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, *width,
                  UnitLowering::isSignedNode(expression),
                  StateDefinitions::stateFlag | state.first->second);
      return success();
    };
    if (definesState && dependenciesForExpression(expression).runtimeInput)
      return readState();
    if (auto found = programExpressionCaptures.find(key);
        !definesState && found != programExpressionCaptures.end()) {
      instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, *width,
                  UnitLowering::isSignedNode(expression), found->second);
      markReal();
      return success();
    }
    FailureOr<SafeConstraintValue> safe = safeConstraintValue(expression);
    FailureOr<Value> value = succeeded(safe) ? FailureOr<Value>(safe->value)
                                             : FailureOr<Value>(failure());
    FailureOr<Value> scalar =
        succeeded(value)
            ? (floating
                   ? FailureOr<Value>(
                         arith::BitcastOp::create(
                             builder, getSemanticLocation(expression),
                             builder.getIntegerType(*width), *value)
                             .getResult())
                   : toRandomScalar(*value, getSemanticLocation(expression)))
            : FailureOr<Value>(failure());
    if (succeeded(scalar) && isa<sim::LogicType>((*scalar).getType()) &&
        *width == 1)
      scalar = unit.truthValue(*scalar, getSemanticLocation(expression));
    if (failed(scalar) || !isa<IntegerType>((*scalar).getType())) {
      emitError(getSemanticLocation(expression))
          << "four-state and non-integral runtime constraint captures are "
             "not executable yet";
      return failure();
    }
    // Inline and scope constraints use the same literal encoding as class
    // templates. A folded comparison has no run-time input (18.6.1).
    if ((*width == 1 || definesState ||
         isa_and_nonnull<semantic::SVExpressionConstraintOp>(
             expression->getParentOp())) &&
        !dependenciesForExpression(expression).runtimeInput)
      if (auto constant =
              dyn_cast_or_null<IntegerAttr>(foldConstantValue(*scalar))) {
        literalInstruction(*width, UnitLowering::isSignedNode(expression),
                           constant.getValue().zextOrTrunc(*width));
        markReal();
        return success();
      }
    if (definesState)
      return readState();
    // The capture is a pre-solve parameter, even when a frozen symbol plane
    // originates in an active property. Repeated projections of the same
    // immutable state value must reuse one program input, rather than grow
    // the native capture buffer for every copied expression occurrence.
    // Preserve the scalar runtime ABI for captures that fit in one word.
    // Wider v2 captures retain their source width for compile-time-assisted
    // materialization (and for the wide runtime ABI added separately).
    Type captureType =
        *width <= 64 ? Type(i64)
                     : Type(IntegerType::get(function.getContext(), *width));
    FailureOr<Value> extended = unit.convert(
        *scalar, captureType, false, getSemanticLocation(expression), false);
    if (failed(extended))
      return failure();
    if (activeRowLoop) {
      uint32_t word;
      if (failed(captureRowValue(*extended, *width,
                                 UnitLowering::isSignedNode(expression), word)))
        return failure();
      activeRowLoop->captures[key] = word;
      markReal();
      return success();
    }
    uint32_t capture = static_cast<uint32_t>(programCaptures.size());
    programCaptures.push_back(*extended);
    programExpressionCaptures[key] = capture;
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, *width,
                UnitLowering::isSignedNode(expression), capture);
    markReal();
    return success();
  };
  // Raw value/unknown projections are parameters even when their source
  // property participates in the solve. Frozen unknowns were masked with
  // the live active-bit inventory while materializing this capture.
  if (sim::has<sim::metadata::RandomArithmeticPlane>(expression))
    return captureExpression();
  if (sim::has<sim::metadata::RandomRealFinite>(expression)) {
    if (nested.size() != 1 || failed(emitProgramExpression(nested.front())))
      return failure();
    instruction(TALOS_RT_RANDOM_REAL_IS_FINITE_V1, 1);
    return success();
  }
  if (isa<semantic::SVConversionExpressionOp>(expression)) {
    // Keep constant conversions structural so Z3 can fold them, but evaluate
    // a conversion of runtime state once as a capture. This preserves the
    // conversion's exact signed extension/truncation while exposing a direct
    // capture endpoint to interval planning.
    auto dependencies = dependenciesForExpression(expression);
    if (!dependencies.candidate && dependencies.runtimeInput &&
        (!sim::has<sim::metadata::RandomArithmeticNode>(expression) ||
         sim::has<sim::metadata::RandomArithmeticPlane>(expression)))
      return captureExpression();
    if (nested.size() != 1 || failed(emitProgramExpression(nested.front())))
      return failure();
    auto sourceType = queryNormalizedSemanticType(nested.front());
    if (!floating && succeeded(sourceType) && isa<FloatType>(*sourceType)) {
      instruction(TALOS_RT_RANDOM_REAL_TO_INTEGER_V1, *width);
      return success();
    }
    instruction(floating ? TALOS_RT_RANDOM_REAL_CAST_V1
                         : TALOS_RT_RANDOM_CAST_V1,
                *width, extendsSign(expression));
    return success();
  }
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
      call && call.getHasIteratorExpression() &&
      dependsOnCandidate(expression)) {
    emitError(getSemanticLocation(expression))
        << "array reduction over a container this randomize call does not "
           "write cannot read a random variable in its with clause yet";
    return failure();
  }
  // Compiler arithmetic nodes remain structural even when their operands
  // are constant or state-only. Only the original state leaves and raw
  // unknown-plane projections become parameters of the Z3 plan.
  if (!dependsOnCandidate(expression) &&
      !(definesState && isStatePredicate(expression)) &&
      (!sim::has<sim::metadata::RandomArithmeticNode>(expression) ||
       (floating && isa<semantic::SVElementSelectExpressionOp>(expression))))
    return captureExpression();
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression);
      unary &&
      unary.getOperatorKind() == semantic::SVUnaryOperator::LogicalNot &&
      !dependsOnCandidate(expression) && nested.size() == 1) {
    auto inputType = queryNormalizedSemanticType(nested.front());
    if (succeeded(inputType) && !sim::getPackedWidth(*inputType))
      return captureExpression();
  }

  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
      call && call.getIsSystemCall() &&
      isRealRandomSystemFunction(call.getCalleeName())) {
    if (nested.size() != 1 || failed(emitProgramExpression(nested.front())))
      return failure();
    auto inputType = getNormalizedSemanticType(nested.front());
    if (failed(inputType))
      return failure();
    StringRef name = call.getCalleeName();
    bool realInput = isa<FloatType>(*inputType);
    if (name == "$itor") {
      if (realInput)
        instruction(TALOS_RT_RANDOM_REAL_TO_INTEGER_V1, 32);
      instruction(TALOS_RT_RANDOM_REAL_CAST_V1, 64,
                  realInput || UnitLowering::isSignedNode(nested.front()));
    } else if (name == "$rtoi") {
      if (!realInput)
        instruction(TALOS_RT_RANDOM_REAL_CAST_V1, 64,
                    UnitLowering::isSignedNode(nested.front()));
      instruction(TALOS_RT_RANDOM_REAL_TRUNCATE_INTEGER_V1, *width);
    } else if (name == "$bitstoreal" || name == "$bitstoshortreal") {
      unsigned precision = name == "$bitstoreal" ? 64 : 32;
      if (realInput)
        instruction(TALOS_RT_RANDOM_REAL_TO_INTEGER_V1, precision);
      else
        instruction(TALOS_RT_RANDOM_CAST_V1, precision,
                    UnitLowering::isSignedNode(nested.front()));
      instruction(precision == 64 ? TALOS_RT_RANDOM_REAL64_BITS_V1
                                  : TALOS_RT_RANDOM_REAL32_BITS_V1,
                  precision);
    } else {
      unsigned precision = name == "$realtobits" ? 64 : 32;
      if (!realInput || cast<FloatType>(*inputType).getWidth() != precision)
        instruction(TALOS_RT_RANDOM_REAL_CAST_V1, precision,
                    UnitLowering::isSignedNode(nested.front()));
      instruction(TALOS_RT_RANDOM_REAL_TO_BITS_V1, precision);
      if (*width != precision)
        instruction(TALOS_RT_RANDOM_CAST_V1, *width);
    }
    return success();
  }

  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
      call && call.getIsSystemCall() &&
      isIntegralRandomSystemFunction(call.getCalleeName())) {
    StringRef name = call.getCalleeName();
    if ((name == "$countbits" && nested.size() < 2) ||
        (name != "$countbits" && nested.size() != 1)) {
      emitError(getSemanticLocation(expression))
          << "malformed integral constraint system function arguments";
      return failure();
    }
    FailureOr<unsigned> inputWidth = expressionWidth(nested.front());
    if (failed(inputWidth))
      return failure();
    if (name == "$signed" || name == "$unsigned") {
      if (failed(emitProgramExpression(nested.front())))
        return failure();
      instruction(TALOS_RT_RANDOM_CAST_V1, *width, false);
      return success();
    }
    if (name == "$isunknown") {
      // Random variables contain two-state candidates. State-only calls
      // are captured above; mixed four-state state inputs need their
      // unknown plane rather than silently returning a false result.
      bool unknownState = false;
      nested.front()->walk([&](Operation *node) {
        if (!dependsOnCandidate(node)) {
          auto type = node->getAttrOfType<TypeAttr>("semantic_type");
          FailureOr<Type> normalized = type ? queryNormalizedSemanticType(node)
                                            : FailureOr<Type>(failure());
          unknownState |=
              succeeded(normalized) && isa<sim::LogicType>(*normalized);
        }
      });
      if (unknownState) {
        emitError(getSemanticLocation(expression))
            << "$isunknown with mixed four-state state inputs requires "
               "an unknown-plane constraint capture";
        return failure();
      }
      literalInstruction(*width, false, APInt(*width, 0));
      return success();
    }
    if (name == "$countbits") {
      // Each distinct control state contributes at most once. X and Z
      // controls cannot match a two-state candidate; controls are reduced
      // to their low bit as required by 20.9.
      auto emitControlSet = [&](bool controlBit) -> LogicalResult {
        emitLiteral(false);
        for (Operation *control : ArrayRef(nested).drop_front()) {
          if (auto spelling = getConstantSpelling(control)) {
            FailureOr<ParsedConstant> parsed =
                parseSVInteger(*spelling, 1, getSemanticLocation(control));
            if (failed(parsed))
              return failure();
            emitLiteral(parsed->unknown.isZero() &&
                        parsed->value.getBoolValue() == controlBit);
          } else {
            if (failed(emitProgramExpression(control)))
              return failure();
            instruction(TALOS_RT_RANDOM_CAST_V1, 1, false);
            emitLiteral(controlBit);
            instruction(TALOS_RT_RANDOM_EQ_V1, 1);
          }
          instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
        }
        instruction(TALOS_RT_RANDOM_CAST_V1, *width, false);
        return success();
      };
      if (failed(emitProgramExpression(nested.front())))
        return failure();
      instruction(TALOS_RT_RANDOM_COUNT_ONES_V1, *width);
      if (failed(emitControlSet(true)))
        return failure();
      instruction(TALOS_RT_RANDOM_MUL_V1, *width);
      literalInstruction(*width, false, APInt(*width, *inputWidth));
      if (failed(emitProgramExpression(nested.front())))
        return failure();
      instruction(TALOS_RT_RANDOM_COUNT_ONES_V1, *width);
      instruction(TALOS_RT_RANDOM_SUB_V1, *width);
      if (failed(emitControlSet(false)))
        return failure();
      instruction(TALOS_RT_RANDOM_MUL_V1, *width);
      instruction(TALOS_RT_RANDOM_ADD_V1, *width);
      return success();
    }
    if (failed(emitProgramExpression(nested.front())))
      return failure();
    if (name == "$clog2") {
      instruction(TALOS_RT_RANDOM_CLOG2_V1, *width);
      return success();
    }
    unsigned countWidth = name == "$countones" ? *width : 32;
    instruction(TALOS_RT_RANDOM_COUNT_ONES_V1, countWidth);
    if (name != "$countones") {
      literalInstruction(countWidth, false, APInt(countWidth, 1));
      instruction(name == "$onehot" ? TALOS_RT_RANDOM_EQ_V1
                                    : TALOS_RT_RANDOM_LE_V1,
                  *width);
    }
    return success();
  }

  if (isa<semantic::SVMemberAccessExpressionOp>(expression)) {
    auto offset = expression->getAttrOfType<IntegerAttr>("packed_offset");
    if (nested.size() != 1) {
      emitError(getSemanticLocation(expression))
          << "random packed member has no valid fixed bit range";
      return failure();
    }
    FailureOr<unsigned> baseWidth = expressionWidth(nested.front());
    if (failed(baseWidth))
      return failure();
    if (!offset || offset.getValue().isNegative() ||
        offset.getValue().getActiveBits() > 32 ||
        offset.getValue().getZExtValue() > *baseWidth ||
        *width > *baseWidth - offset.getValue().getZExtValue()) {
      emitError(getSemanticLocation(expression))
          << "random packed member has no valid fixed bit range";
      return failure();
    }
    if (failed(emitProgramExpression(nested.front())))
      return failure();
    literalInstruction(*baseWidth, false,
                       APInt(*baseWidth, offset.getValue().getZExtValue()));
    instruction(TALOS_RT_RANDOM_SHIFT_RIGHT_V1, *baseWidth);
    instruction(TALOS_RT_RANDOM_CAST_V1, *width, false);
    return success();
  }

  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression)) {
    if (nested.size() != 1 || failed(emitProgramExpression(nested.front())))
      return failure();
    uint8_t opcode = 0;
    using Unary = semantic::SVUnaryOperator;
    switch (unary.getOperatorKind()) {
    case Unary::Plus:
      opcode = TALOS_RT_RANDOM_POS_V1;
      break;
    case Unary::Minus:
      opcode = TALOS_RT_RANDOM_NEG_V1;
      break;
    case Unary::BitwiseNot:
      opcode = TALOS_RT_RANDOM_BIT_NOT_V1;
      break;
    case Unary::BitwiseAnd:
      opcode = TALOS_RT_RANDOM_REDUCE_AND_V1;
      break;
    case Unary::BitwiseOr:
      opcode = TALOS_RT_RANDOM_REDUCE_OR_V1;
      break;
    case Unary::BitwiseXor:
      opcode = TALOS_RT_RANDOM_REDUCE_XOR_V1;
      break;
    case Unary::BitwiseNand:
      opcode = TALOS_RT_RANDOM_REDUCE_NAND_V1;
      break;
    case Unary::BitwiseNor:
      opcode = TALOS_RT_RANDOM_REDUCE_NOR_V1;
      break;
    case Unary::BitwiseXnor:
      opcode = TALOS_RT_RANDOM_REDUCE_XNOR_V1;
      break;
    case Unary::LogicalNot:
      opcode = TALOS_RT_RANDOM_LOGICAL_NOT_V1;
      break;
    default:
      return failure();
    }
    instruction(opcode, *width, UnitLowering::isSignedNode(expression));
    return success();
  }
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression)) {
    using Binary = semantic::SVBinaryOperator;
    if (nested.size() != 2)
      return failure();
    bool signedBase = UnitLowering::isSignedNode(nested[0]);
    if (binary.getOperatorKind() == Binary::Divide ||
        binary.getOperatorKind() == Binary::Mod) {
      // Undefined arithmetic was normalized above. Its value plane already
      // has a nonzero divisor; a known nonzero source needs no normalization.
      if (failed(emitProgramExpression(nested[0])) ||
          failed(emitProgramExpression(nested[1])))
        return failure();
      instruction(binary.getOperatorKind() == Binary::Divide
                      ? TALOS_RT_RANDOM_DIV_V1
                      : TALOS_RT_RANDOM_MOD_V1,
                  *width, signedBase);
      return success();
    }
    if (binary.getOperatorKind() == Binary::Power &&
        UnitLowering::isSignedNode(nested[1])) {
      auto exponentWidth = expressionWidth(nested[1]);
      if (failed(exponentWidth))
        return failure();
      auto emitNegative = [&]() -> LogicalResult {
        if (failed(emitProgramExpression(nested[1])))
          return failure();
        literalInstruction(*exponentWidth, true, APInt(*exponentWidth, 0));
        instruction(TALOS_RT_RANDOM_LT_V1, 1, true);
        return success();
      };
      auto emitBaseEquals = [&](const APInt &value) -> LogicalResult {
        if (failed(emitProgramExpression(nested[0])))
          return failure();
        instruction(TALOS_RT_RANDOM_CAST_V1, *width, signedBase);
        literalInstruction(*width, false, value);
        instruction(TALOS_RT_RANDOM_EQ_V1, 1);
        return success();
      };
      if (failed(emitNegative()) || failed(emitBaseEquals(APInt(*width, 1))))
        return failure();
      literalInstruction(*width, false, APInt(*width, 1));
      if (signedBase) {
        if (failed(emitBaseEquals(APInt::getAllOnes(*width))) ||
            failed(emitProgramExpression(nested[1])))
          return failure();
        literalInstruction(*exponentWidth, false, APInt(*exponentWidth, 1));
        instruction(TALOS_RT_RANDOM_BIT_AND_V1, *exponentWidth);
        literalInstruction(*width, false, APInt::getAllOnes(*width));
        literalInstruction(*width, false, APInt(*width, 1));
        instruction(TALOS_RT_RANDOM_SELECT_V1, *width);
        literalInstruction(*width, false, APInt(*width, 0));
        instruction(TALOS_RT_RANDOM_SELECT_V1, *width);
      } else {
        literalInstruction(*width, false, APInt(*width, 0));
      }
      instruction(TALOS_RT_RANDOM_SELECT_V1, *width);
      if (failed(emitProgramExpression(nested[0])) || failed(emitNegative()))
        return failure();
      literalInstruction(*exponentWidth, false, APInt(*exponentWidth, 0));
      if (failed(emitProgramExpression(nested[1])))
        return failure();
      instruction(TALOS_RT_RANDOM_SELECT_V1, *exponentWidth);
      instruction(TALOS_RT_RANDOM_POWER_V1, *width, signedBase);
      instruction(TALOS_RT_RANDOM_SELECT_V1, *width);
      return success();
    }
    if (nested.size() != 2 || failed(emitProgramExpression(nested[0])) ||
        failed(emitProgramExpression(nested[1])))
      return failure();
    uint8_t opcode = 0;
    bool signedOperation = UnitLowering::isSignedNode(nested.front());
    switch (binary.getOperatorKind()) {
    case Binary::Add:
      opcode = TALOS_RT_RANDOM_ADD_V1;
      break;
    case Binary::Subtract:
      opcode = TALOS_RT_RANDOM_SUB_V1;
      break;
    case Binary::Multiply:
      opcode = TALOS_RT_RANDOM_MUL_V1;
      break;
    case Binary::BinaryAnd:
      opcode = TALOS_RT_RANDOM_BIT_AND_V1;
      break;
    case Binary::BinaryOr:
      opcode = TALOS_RT_RANDOM_BIT_OR_V1;
      break;
    case Binary::BinaryXor:
      opcode = TALOS_RT_RANDOM_BIT_XOR_V1;
      break;
    case Binary::BinaryXnor:
      opcode = TALOS_RT_RANDOM_BIT_XNOR_V1;
      break;
    case Binary::Equality:
    case Binary::CaseEquality:
    case Binary::WildcardEquality:
      opcode = TALOS_RT_RANDOM_EQ_V1;
      break;
    case Binary::Inequality:
    case Binary::CaseInequality:
    case Binary::WildcardInequality:
      opcode = TALOS_RT_RANDOM_NE_V1;
      break;
    case Binary::GreaterThanEqual:
      opcode = TALOS_RT_RANDOM_GE_V1;
      break;
    case Binary::GreaterThan:
      opcode = TALOS_RT_RANDOM_GT_V1;
      break;
    case Binary::LessThanEqual:
      opcode = TALOS_RT_RANDOM_LE_V1;
      break;
    case Binary::LessThan:
      opcode = TALOS_RT_RANDOM_LT_V1;
      break;
    case Binary::LogicalAnd:
      opcode = TALOS_RT_RANDOM_LOGICAL_AND_V1;
      break;
    case Binary::LogicalOr:
      opcode = TALOS_RT_RANDOM_LOGICAL_OR_V1;
      break;
    case Binary::LogicalImplication:
      opcode = TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1;
      break;
    case Binary::LogicalEquivalence:
      opcode = TALOS_RT_RANDOM_LOGICAL_EQUIV_V1;
      break;
    case Binary::LogicalShiftLeft:
    case Binary::ArithmeticShiftLeft:
      opcode = TALOS_RT_RANDOM_SHIFT_LEFT_V1;
      break;
    case Binary::LogicalShiftRight:
      opcode = TALOS_RT_RANDOM_SHIFT_RIGHT_V1;
      break;
    case Binary::ArithmeticShiftRight:
      opcode = UnitLowering::isSignedNode(nested[0])
                   ? TALOS_RT_RANDOM_SHIFT_RIGHT_ARITH_V1
                   : TALOS_RT_RANDOM_SHIFT_RIGHT_V1;
      break;
    case Binary::Power:
      opcode = TALOS_RT_RANDOM_POWER_V1;
      break;
    default:
      emitError(getSemanticLocation(expression))
          << "operator is not encoded by the runtime random solver";
      return failure();
    }
    instruction(opcode, *width, signedOperation);
    return success();
  }
  if (isa<semantic::SVConcatenationExpressionOp>(expression)) {
    if (nested.empty()) {
      emitError(getSemanticLocation(expression))
          << "runtime random concatenation cannot be empty";
      return failure();
    }
    SmallVector<unsigned> inputWidths;
    uint64_t combinedWidth = 0;
    for (Operation *input : nested) {
      FailureOr<unsigned> inputWidth = expressionWidth(input);
      if (failed(inputWidth) ||
          combinedWidth > std::numeric_limits<unsigned>::max() - *inputWidth)
        return failure();
      combinedWidth += *inputWidth;
      inputWidths.push_back(*inputWidth);
    }
    if (combinedWidth != *width) {
      emitError(getSemanticLocation(expression))
          << "runtime random concatenation width is inconsistent";
      return failure();
    }
    if (failed(emitProgramExpression(nested.front())))
      return failure();
    unsigned materializedWidth = inputWidths.front();
    for (auto [input, inputWidth] :
         llvm::zip_equal(ArrayRef(nested).drop_front(),
                         ArrayRef(inputWidths).drop_front())) {
      materializedWidth += inputWidth;
      instruction(TALOS_RT_RANDOM_CAST_V1, materializedWidth,
                  /*isSigned=*/false);
      literalInstruction(materializedWidth, /*isSigned=*/false,
                         APInt(materializedWidth, inputWidth));
      instruction(TALOS_RT_RANDOM_SHIFT_LEFT_V1, materializedWidth,
                  /*isSigned=*/false);
      if (failed(emitProgramExpression(input)))
        return failure();
      instruction(TALOS_RT_RANDOM_BIT_OR_V1, materializedWidth,
                  /*isSigned=*/false);
    }
    if (nested.size() == 1)
      instruction(TALOS_RT_RANDOM_CAST_V1, *width,
                  /*isSigned=*/false);
    return success();
  }
  if (isa<semantic::SVReplicationExpressionOp>(expression)) {
    if (nested.size() != 2) {
      emitError(getSemanticLocation(expression))
          << "runtime random replication has malformed operands";
      return failure();
    }
    FailureOr<unsigned> countWidth = expressionWidth(nested[0]);
    FailureOr<unsigned> inputWidth = expressionWidth(nested[1]);
    std::optional<StringRef> spelling = getConstantSpelling(nested[0]);
    FailureOr<ParsedConstant> count =
        succeeded(countWidth) && spelling
            ? parseSVInteger(*spelling, *countWidth,
                             getSemanticLocation(nested[0]))
            : FailureOr<ParsedConstant>(failure());
    if (failed(count) || !count->unknown.isZero() || count->value.isZero() ||
        count->value.isNegative() || failed(inputWidth)) {
      emitError(getSemanticLocation(expression))
          << "runtime random replication requires a known positive count";
      return failure();
    }
    uint64_t repetitions = count->value.getZExtValue();
    if (repetitions > std::numeric_limits<unsigned>::max() / *inputWidth ||
        repetitions * *inputWidth != *width) {
      emitError(getSemanticLocation(expression))
          << "runtime random replication width is inconsistent";
      return failure();
    }
    if (failed(emitProgramExpression(nested[1])))
      return failure();
    APInt multiplier = APInt::getZero(*width);
    for (uint64_t index = 0; index != repetitions; ++index)
      multiplier.setBit(static_cast<unsigned>(index * *inputWidth));
    literalInstruction(*width, /*isSigned=*/false, multiplier);
    instruction(TALOS_RT_RANDOM_MUL_V1, *width, /*isSigned=*/false);
    return success();
  }
  if (auto conditional =
          dyn_cast<semantic::SVConditionalExpressionOp>(expression)) {
    ArrayRef<int64_t> patternFlags = conditional.getConditionPatternFlags();
    uint64_t conditionCount = conditional.getConditionCount();
    if (conditionCount == 0 || patternFlags.size() != conditionCount ||
        llvm::any_of(patternFlags, [](int64_t flag) { return flag != 0; }) ||
        nested.size() != conditionCount + 2) {
      emitError(getSemanticLocation(expression))
          << "runtime random conditional requires one or more "
             "non-pattern conditions";
      return failure();
    }
    if (failed(emitProgramExpression(nested.front())))
      return failure();
    for (Operation *condition : ArrayRef(nested).slice(1, conditionCount - 1)) {
      if (failed(emitProgramExpression(condition)))
        return failure();
      instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
    }
    if (failed(emitProgramExpression(nested[conditionCount])) ||
        failed(emitProgramExpression(nested[conditionCount + 1])))
      return failure();
    instruction(TALOS_RT_RANDOM_SELECT_V1, *width,
                UnitLowering::isSignedNode(expression));
    return success();
  }
  if (isa<semantic::SVInsideExpressionOp>(expression)) {
    if (auto match = sim::get<sim::metadata::RandomSequenceMatch>(expression)) {
      if (nested.size() != 3)
        return failure();
      auto unknown = getConstantSpelling(nested[1]);
      return emitSequenceMatch(nested[0], unknown ? nullptr : nested[1],
                               nested[2], match.getInt() & 1,
                               match.getInt() & 2);
    }
    if (nested.empty())
      return failure();
    if (nested.size() == 1) {
      emitLiteral(false);
      return success();
    }
    bool first = true;
    for (Operation *item : ArrayRef(nested).drop_front()) {
      if (auto range = dyn_cast<semantic::SVValueRangeExpressionOp>(item)) {
        SmallVector<Operation *> endpoints = getChildren(range);
        if (range.getRangeKind() != semantic::SVValueRangeKind::Simple ||
            endpoints.size() != 2)
          return failure();
        bool unboundedLow = isUnboundedEndpoint(endpoints[0]);
        bool unboundedHigh = isUnboundedEndpoint(endpoints[1]);
        if (unboundedLow && unboundedHigh)
          return failure();
        if (!unboundedLow) {
          if (failed(emitProgramExpression(nested.front())) ||
              failed(emitProgramExpression(endpoints[0])))
            return failure();
          instruction(TALOS_RT_RANDOM_GE_V1, 1,
                      UnitLowering::isSignedNode(nested.front()));
        }
        if (!unboundedHigh) {
          if (failed(emitProgramExpression(nested.front())) ||
              failed(emitProgramExpression(endpoints[1])))
            return failure();
          instruction(TALOS_RT_RANDOM_LE_V1, 1,
                      UnitLowering::isSignedNode(nested.front()));
        }
        if (!unboundedLow && !unboundedHigh)
          instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      } else {
        auto itemType = getNormalizedSemanticType(item);
        if (failed(itemType))
          return failure();
        Type element = TypeSwitch<Type, Type>(*itemType)
                           .Case<sim::DynamicArrayType, sim::QueueType,
                                 sim::AssocArrayType>([](auto sequence) {
                             return sequence.getElementType();
                           })
                           .Default(Type{});
        bool associative = isa<sim::AssocArrayType>(*itemType);
        if (element) {
          // This sequence supplies state to a direct scalar membership
          // test (11.4.13, lrm-2023.txt:18602–18625).
          Operation *target = nested.front();
          while (isa<semantic::SVConversionExpressionOp>(target)) {
            auto operands = getChildren(target);
            if (operands.size() != 1)
              break;
            target = operands.front();
          }
          auto variable = sim::get<sim::metadata::RandomVariable>(target);
          std::optional<unsigned> elementWidth = sim::getPackedWidth(element);
          auto comparisonType = queryNormalizedSemanticType(nested.front());
          std::optional<unsigned> comparisonWidth =
              succeeded(comparisonType) ? sim::getPackedWidth(*comparisonType)
                                        : std::nullopt;
          auto sequenceElement = getStateSequenceElement(item);
          if (dependsOnCandidate(item) || !sequenceElement) {
            emitError(getSemanticLocation(item))
                << "state sequence membership requires an array that this "
                   "randomize call does not change, with integral elements";
            return failure();
          }
          // A direct variable outside of a foreach reads the array itself.
          if (!elementWidth || activeRowLoop || !variable || associative ||
              variable.getValue().getActiveBits() > 32 ||
              variable.getValue().getZExtValue() >= planned.size() ||
              comparisonWidth !=
                  planned[variable.getValue().getZExtValue()].width) {
            if (failed(emitSequenceMatch(
                    nested.front(), /*unknown=*/nullptr, item,
                    UnitLowering::isSignedNode(nested.front()) &&
                        sequenceElement->isSigned,
                    /*possible=*/false)))
              return failure();
            if (!first)
              instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
            first = false;
            continue;
          }
          // One that cannot be read, as through a null handle, has no elements
          // here and makes the constraint invalid where a guard selects it
          // (18.5.12).
          FailureOr<SafeConstraintValue> sequence = safeConstraintValue(item);
          if (failed(sequence))
            return failure();
          uint32_t capture = programCaptures.size();
          programCaptures.push_back(sequence->value);
          auto index = variable.getValue().getZExtValue();
          auto sourceType = item->getAttrOfType<TypeAttr>("semantic_type");
          Type semanticElement =
              sourceType
                  ? TypeSwitch<Type, Type>(sourceType.getValue())
                        .Case<semantic::DynArrayType, semantic::QueueType>(
                            [](auto sequence) {
                              return sequence.getElementType();
                            })
                        .Default(Type{})
                  : Type{};
          instruction(TALOS_RT_RANDOM_PUSH_VARIABLE_V1, planned[index].width,
                      false, propertyOffsets[index]);
          instruction(TALOS_RT_RANDOM_INSIDE_SEQUENCE_V2, 1, false, capture,
                      *elementWidth);
          if (isa<sim::LogicType>(sim::getPackedScalarType(element)))
            programInstructions.back().flags |=
                TALOS_RT_RANDOM_SEQUENCE_FOUR_STATE;
          if (UnitLowering::isSignedNode(nested.front()) && semanticElement &&
              isSignedSemanticType(semanticElement))
            programInstructions.back().flags |=
                TALOS_RT_RANDOM_SEQUENCE_SIGN_EXTEND;
          hasSequenceQueries = true;
        } else {
          if (failed(emitProgramExpression(nested.front())) ||
              failed(emitProgramExpression(item)))
            return failure();
          instruction(TALOS_RT_RANDOM_EQ_V1, 1,
                      UnitLowering::isSignedNode(nested.front()));
        }
      }
      if (!first)
        instruction(TALOS_RT_RANDOM_LOGICAL_OR_V1, 1);
      first = false;
    }
    return success();
  }
  emitError(getSemanticLocation(expression))
      << "candidate-dependent expression is not encoded by the runtime "
         "random solver: "
      << expression->getName();
  return failure();
}

LogicalResult
RandomizeLowering::emitOrderedEndpoint(Operation *endpoint,
                                       const DistIntervalExpression &interval) {
  if (failed(emitProgramExpression(endpoint)))
    return failure();
  instruction(TALOS_RT_RANDOM_CAST_V1, interval.comparisonWidth,
              UnitLowering::isSignedNode(endpoint));
  instruction(TALOS_RT_RANDOM_CAST_V1, interval.comparisonWidth + 1,
              interval.isSigned);
  return success();
}

APInt RandomizeLowering::domainBound(const DistIntervalExpression &interval,
                                     bool upper) {
  unsigned width = interval.comparisonWidth + 1;
  if (!interval.isSigned)
    return upper ? APInt::getLowBitsSet(width, interval.targetWidth)
                 : APInt::getZero(width);
  return (upper ? APInt::getSignedMaxValue(interval.targetWidth)
                : APInt::getSignedMinValue(interval.targetWidth))
      .sext(width);
}

LogicalResult
RandomizeLowering::emitClippedBound(const DistIntervalExpression &interval,
                                    bool upper) {
  unsigned width = interval.comparisonWidth + 1;
  APInt limit = domainBound(interval, upper);
  if (failed(emitOrderedEndpoint(upper ? interval.last : interval.first,
                                 interval)))
    return failure();
  literalInstruction(width, false, limit);
  instruction(upper ? TALOS_RT_RANDOM_LE_V1 : TALOS_RT_RANDOM_GE_V1, 1,
              /*isSigned=*/true);
  if (failed(emitOrderedEndpoint(upper ? interval.last : interval.first,
                                 interval)))
    return failure();
  literalInstruction(width, false, limit);
  instruction(TALOS_RT_RANDOM_SELECT_V1, width);
  return success();
}

LogicalResult RandomizeLowering::emitBoundValue(uint32_t capture) {
  auto found = expressionBounds.find(capture);
  if (found == expressionBounds.end()) {
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, 64, false, capture);
    return success();
  }
  const DistBoundExpression &bound = found->second;
  const auto &interval = bound.interval;
  if (failed(emitClippedBound(interval, /*upper=*/false)) ||
      failed(emitClippedBound(interval, /*upper=*/true)))
    return failure();
  instruction(TALOS_RT_RANDOM_LE_V1, 1, /*isSigned=*/true);
  if (failed(emitClippedBound(interval, bound.upper)))
    return failure();
  unsigned width = interval.comparisonWidth + 1;
  literalInstruction(width, false, domainBound(interval, /*upper=*/false));
  instruction(TALOS_RT_RANDOM_SUB_V1, width);
  instruction(TALOS_RT_RANDOM_CAST_V1, 64);
  // An inverted clipped interval denotes no in-domain member.
  instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, 64, false, 0, !bound.upper);
  instruction(TALOS_RT_RANDOM_SELECT_V1, 64);
  return success();
}

LogicalResult RandomizeLowering::emitWeightValue(uint32_t capture,
                                                 Value value) {
  unsigned width = cast<IntegerType>(value.getType()).getWidth();
  if (auto found = expressionMasses.find(capture);
      found != expressionMasses.end()) {
    const DistMassExpression &mass = found->second;
    if (failed(emitWeightValue(mass.weightCapture,
                               programCaptures[mass.weightCapture])))
      return failure();
    instruction(TALOS_RT_RANDOM_CAST_V1, width);
    const auto &interval = mass.interval;
    if (failed(emitOrderedEndpoint(interval.first, interval)) ||
        failed(emitOrderedEndpoint(interval.last, interval)))
      return failure();
    instruction(TALOS_RT_RANDOM_LE_V1, 1, /*isSigned=*/true);
    if (failed(emitOrderedEndpoint(interval.last, interval)) ||
        failed(emitOrderedEndpoint(interval.first, interval)))
      return failure();
    const unsigned boundWidth = interval.comparisonWidth + 1;
    instruction(TALOS_RT_RANDOM_SUB_V1, boundWidth);
    instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, boundWidth, false, 0, 1);
    instruction(TALOS_RT_RANDOM_ADD_V1, boundWidth);
    instruction(TALOS_RT_RANDOM_PUSH_LITERAL_V1, boundWidth, false, 0, 0);
    instruction(TALOS_RT_RANDOM_SELECT_V1, boundWidth);
    instruction(TALOS_RT_RANDOM_CAST_V1, width);
    instruction(TALOS_RT_RANDOM_MUL_V1, width);
    return success();
  }
  if (capture >= expressionWeightSources.size() ||
      !expressionWeightSources[capture]) {
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1, width, false, capture);
    return success();
  }
  if (expressionWeightSlots[capture]) {
    instruction(TALOS_RT_RANDOM_LOAD_VALUE_V1, width, false,
                *expressionWeightSlots[capture]);
    return success();
  }
  if (failed(emitProgramExpression(expressionWeightSources[capture])))
    return failure();
  instruction(TALOS_RT_RANDOM_CAST_V1, width, false);
  if (expressionWeightScales[capture]) {
    uint32_t scale = *expressionWeightScales[capture];
    instruction(TALOS_RT_RANDOM_PUSH_CAPTURE_V1,
                cast<IntegerType>(programCaptures[scale].getType()).getWidth(),
                false, scale);
    instruction(TALOS_RT_RANDOM_CAST_V1, width, false);
    instruction(TALOS_RT_RANDOM_MUL_V1, width, false);
  }
  if (programTemporaryCount >= UINT32_MAX)
    return failure();
  uint32_t slot = static_cast<uint32_t>(programTemporaryCount++);
  expressionWeightSlots[capture] = slot;
  instruction(TALOS_RT_RANDOM_STORE_VALUE_V1, width, false, slot);
  return success();
}

LogicalResult RandomizeLowering::emitProgramConstraint(Operation *constraint,
                                                       Operation *softTarget) {
  if (arithmeticFailure)
    return failure();
  // Only the guards on the way to a nested foreach go in front of its body.
  if (activeRowLoop && !activeRowLoop->inBody &&
      !constraint->isAncestor(activeRowLoop->target)) {
    emitLiteral(true);
    return success();
  }
  SmallVector<Operation *> nested = getChildren(constraint);
  if (isa<semantic::SVConstraintListOp>(constraint)) {
    if (nested.empty()) {
      emitLiteral(true);
      return success();
    }
    if (failed(emitProgramConstraint(nested.front(), softTarget)))
      return failure();
    for (Operation *item : ArrayRef(nested).drop_front()) {
      if (failed(emitProgramConstraint(item, softTarget)))
        return failure();
      instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
    }
    return success();
  }
  if (isa<semantic::SVSolveBeforeConstraintOp,
          semantic::SVDisableSoftConstraintOp>(constraint)) {
    emitLiteral(true);
    return success();
  }
  if (auto expression =
          dyn_cast<semantic::SVExpressionConstraintOp>(constraint)) {
    bool selected = softTarget ? softTarget == constraint
                               : !expression.getIsSoft() &&
                                     (!priorityHardTarget ||
                                      priorityHardTarget == constraint);
    if (nested.size() != 1)
      return failure();
    Operation *valid = arithmeticValidity(nested.front());
    bool safetyOnly = !softTarget && expression.getIsSoft() && valid &&
                      (!priorityHardTarget || priorityHardTarget == constraint);
    if (!selected && !safetyOnly) {
      emitLiteral(true);
      return success();
    }
    if (safetyOnly)
      return emitProgramExpression(valid);
    auto equality = dyn_cast<semantic::SVBinaryExpressionOp>(nested.front());
    if (equality &&
        equality.getOperatorKind() == semantic::SVBinaryOperator::Equality &&
        arithmetic->needed(equality)) {
      // A true equality requires equal canonical value bits and a known
      // result. Keep its direct definition visible to compiler Z3; encoding
      // the three-valued comparison as one masked Boolean hides that shape.
      auto operands = getChildren(equality);
      if (operands.size() != 2)
        return failure();
      auto left = arithmetic->get(operands[0]);
      auto right = arithmetic->get(operands[1]);
      if (failed(left) || failed(right) ||
          failed(emitProgramExpression(left->value)) ||
          failed(emitProgramExpression(right->value)))
        return failure();
      instruction(TALOS_RT_RANDOM_EQ_V1, 1,
                  UnitLowering::isSignedNode(operands[0]));
    } else if (failed(emitProgramExpression(nested.front())))
      return failure();
    if (valid) {
      if (failed(emitProgramExpression(valid)))
        return failure();
      instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
    }
    return success();
  }
  if (isa<semantic::SVImplicationConstraintOp>(constraint)) {
    if (nested.size() != 2 || failed(emitProgramExpression(nested[0])) ||
        failed(emitProgramConstraint(nested[1], softTarget)))
      return failure();
    instruction(TALOS_RT_RANDOM_LOGICAL_IMPLIES_V1, 1);
    if (!softTarget &&
        (!priorityHardTarget || priorityHardTarget == constraint))
      if (Operation *valid = arithmeticValidity(nested.front())) {
        if (failed(emitProgramExpression(valid)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
    return success();
  }
  if (auto conditional =
          dyn_cast<semantic::SVConditionalConstraintOp>(constraint)) {
    if (nested.size() != (conditional.getHasElse() ? 3u : 2u) ||
        failed(emitProgramExpression(nested[0])) ||
        failed(emitProgramConstraint(nested[1], softTarget)))
      return failure();
    if (conditional.getHasElse()) {
      if (failed(emitProgramConstraint(nested[2], softTarget)))
        return failure();
    } else {
      emitLiteral(true);
    }
    instruction(TALOS_RT_RANDOM_SELECT_V1, 1);
    if (!softTarget &&
        (!priorityHardTarget || priorityHardTarget == constraint))
      if (Operation *valid = arithmeticValidity(nested.front())) {
        if (failed(emitProgramExpression(valid)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
    return success();
  }
  if (isa<semantic::SVUniquenessConstraintOp>(constraint)) {
    if (softTarget ||
        (priorityHardTarget && priorityHardTarget != constraint)) {
      emitLiteral(true);
      return success();
    }
    bool first = true;
    for (size_t left = 0; left != nested.size(); ++left)
      for (size_t right = left + 1; right != nested.size(); ++right) {
        if (failed(emitProgramExpression(nested[left])) ||
            failed(emitProgramExpression(nested[right])))
          return failure();
        instruction(TALOS_RT_RANDOM_NE_V1, 1,
                    UnitLowering::isSignedNode(nested[left]));
        if (!first)
          instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
        first = false;
      }
    if (first)
      emitLiteral(true);
    for (Operation *operand : nested)
      if (Operation *valid = arithmeticValidity(operand)) {
        if (failed(emitProgramExpression(valid)))
          return failure();
        instruction(TALOS_RT_RANDOM_LOGICAL_AND_V1, 1);
      }
    return success();
  }
  if (auto loop = dyn_cast<semantic::SVForeachConstraintOp>(constraint))
    return emitForeachConstraint(loop, softTarget);
  emitError(getSemanticLocation(constraint))
      << "constraint is not encoded by the runtime random solver: "
      << constraint->getName();
  return failure();
}

void RandomizeLowering::initializeProgram() {
  hasRealProgram = hasRealProperties;
  activeProgramConstraintBlock = TALOS_RT_RANDOM_UNMASKED_CONSTRAINT_V1;

  // Compiler Z3 receives canonical value bits and independent unknown planes.
  // The target samples Boolean plans; it never reconstructs SV arithmetic.
  for (const Property &property : planned)
    arithmeticPropertyWidths.push_back(property.width);
  arithmetic.emplace(
      builder.getContext(),
      [this](Operation *expression) { return expressionWidth(expression); },
      [this](Operation *expression) { return dependsOnCandidate(expression); },
      [this](Operation *expression) { return arithmeticBinding(expression); },
      /*frozenVariables=*/!scopeRandomize);
  arithmeticGraph = &*arithmetic;
}

} // namespace talos::simlowering
