//===- LowerUnitRandomize.cpp - Lower randomize() calls -------------------===//
//
// Lowering of SystemVerilog randomize() calls: the constraint program the
// solver executes, its proposal tables and finite domains, and the inline
// sampling fast paths emitted when a class needs no solver call.
//
// This file holds lowerRandomize, which lowers each call with a
// RandomizeLowering (RandomizeLowering.h), run(), which calls its phases in
// order, and the first phases: the call's element plans and metadata, and the
// dispatch of calls on nested random objects and on the receiver's class. The
// later phases live in the other LowerUnitRandomize*.cpp files.
//
//===----------------------------------------------------------------------===//

#include "LowerUnit.h"
#include "RandomizeLowering.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetOperations.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/SaveAndRestore.h"

#include <limits>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {
FailureOr<Value> UnitLowering::lowerRandomize(semantic::SVCallExpressionOp op,
                                              Value receiverOverride) {
  return lowerRandomize(op, receiverOverride, nullptr);
}

bool RandomizeLowering::isReceiverChild(size_t index) {
  return !scopeRandomize && index == receiverIndex;
}

LogicalResult RandomizeLowering::prepareCall() {
  children = getChildren(op);
  llvm::erase_if(children, [&](Operation *child) {
    if (!sim::has<sim::metadata::RandomElementPlanContainer>(child) &&
        !sim::has<sim::metadata::RandomClassElementPlan>(child))
      return false;
    elementPlans.push_back(cast<semantic::SVCallExpressionOp>(child));
    return true;
  });
  if (!receiverOverride &&
      sim::has<sim::metadata::RandomizeHelperReceiver>(op)) {
    Block &entry = function.getBody().front();
    if (entry.getNumArguments() < 2 ||
        !isa<sim::ClassHandleType>(entry.getArgument(1).getType())) {
      emitError(location)
          << "shared randomize helper has no class receiver argument";
      return failure();
    }
    receiverOverride = entry.getArgument(1);
  }
  return success();
}

FailureOr<Value>
RandomizeLowering::lowerSharedHelper(semantic::SVCallExpressionOp alternative,
                                     Value loweredReceiver, Type resultType) {
  auto helper = sim::get<sim::metadata::RandomizeHelper>(alternative);
  auto planClass = sim::get<sim::metadata::RandomizePlanClass>(alternative);
  if (!helper || !planClass)
    return failure();
  unit.recordRandomizeHookWrites(alternative);
  llvm::StringSet<> readCaptures;
  if (auto reads =
          sim::get<sim::metadata::RandomizeHelperReadCaptures>(alternative);
      reads && unit.methodBodyReadsAreSensitive())
    for (Attribute read : reads)
      readCaptures.insert(cast<StringAttr>(read).getValue());
  for (const auto &read : readCaptures) {
    Value capture = values.lookup(read.getKey());
    if (!capture)
      capture = lvalues.lookup(read.getKey());
    if (capture)
      unit.recordSensitivity(capture);
  }
  SmallVector<Value> arguments;
  if (auto captures =
          sim::get<sim::metadata::RandomizeHelperCaptures>(alternative))
    for (Attribute captureAttr : captures) {
      StringRef path = cast<StringAttr>(captureAttr).getValue();
      Value capture = values.lookup(path);
      if (!capture) {
        emitError(location)
            << "shared randomize helper capture has no local binding: " << path;
        return failure();
      }
      arguments.push_back(capture);
    }
  Type receiverType =
      sim::ClassHandleType::get(function.getContext(), planClass);
  if (loweredReceiver.getType() != receiverType)
    loweredReceiver = sim::SimClassCastOp::create(
        builder, location, receiverType, loweredReceiver);
  auto invocation = sim::SimClassDirectCallOp::create(
      builder, location, TypeRange{resultType}, helper, loweredReceiver,
      arguments);
  if (failed(unit.emitTerminationPoll(location)))
    return failure();
  return invocation.getResult(0);
}

FailureOr<Value>
RandomizeLowering::lowerAlternative(semantic::SVCallExpressionOp alternative,
                                    Value loweredReceiver, Type resultType) {
  // A watch must stay in the function that supplies its operands.
  bool watchesReads = unit.observedDependencies ||
                      function.getEntryKind() == sim::EntryKind::Observer;
  // An always_comb procedure and @* do not watch what the constraints of the
  // class read (IEEE 1800-2023 9.2.2.2.1, 9.4.2.2), but a wait does (9.4.3).
  if (sim::has<sim::metadata::RandomizeHelper>(alternative) &&
      !(watchesReads && unit.methodBodyReadsAreSensitive()))
    return lowerSharedHelper(alternative, loweredReceiver, resultType);
  // IEEE 1800-2023 18.4, 18.5.8: each choice of dynamic classes
  // selects one complete solve. Scalar fields and array elements both
  // multiply the alternatives. Keep the dispatch in the caller and give
  // each leaf plan a function, so analyses of its control flow and live
  // values do not also have to track every other plan.
  auto plans = sim::get<sim::metadata::RandomizeNestedPlans>(alternative);
  if (!plans || !sim::has<sim::metadata::Randomize>(alternative))
    return unit.lowerRandomize(alternative, loweredReceiver);
  // One scalar selection, however deep, does not form a product of
  // choices. Keep it local to avoid an extra call on every randomization.
  // Array elements retain their existing per-plan functions.
  if (plans.size() == 1) {
    auto path = cast<sim::RandomNestedSelectionAttr>(plans[0]).getPath();
    if (!path ||
        llvm::none_of(path, llvm::IsaPred<sim::RandomArrayElementAttr>))
      return unit.lowerRandomize(alternative, loweredReceiver);
  }

  // A plain method call contributes only its receiver at an implicit
  // event or in always_comb (9.2.2.2.1, 9.4.2.2). Dispatch has already
  // evaluated that expression in the caller. An inline constraint or an
  // explicit argument can add watches of its own.
  bool plainImplicitCall =
      unit.observesImplicitSensitivity() &&
      !unit.methodBodyReadsAreSensitive() &&
      !alternative.getHasInlineConstraints() &&
      alternative.getArgumentCount() == 1 &&
      !sim::has<sim::metadata::RandomizeExplicitProperties>(alternative);
  if (watchesReads && !plainImplicitCall)
    return unit.lowerRandomize(alternative, loweredReceiver);
  Block *caller = current;
  Block *plan = unit.addBlock();
  unit.setCurrent(plan);
  FailureOr<Value> result = failure();
  {
    llvm::SaveAndRestore<Type> outlined(unit.randomPlanResult, resultType);
    // Keep hook writes in the caller's write set. Reads internal to the
    // method need no watch, including reads of a contained handle.
    if (plainImplicitCall)
      unit.recordRandomizeHookWrites(alternative);
    llvm::SaveAndRestore excluded(unit.sensitivityExcluded,
                                  unit.sensitivityExcluded ||
                                      plainImplicitCall);
    result = unit.lowerRandomize(alternative, loweredReceiver);
  }
  if (failed(result))
    return failure();
  return outlinePlan(caller, plan, *result);
}

FailureOr<Value> RandomizeLowering::outlinePlan(Block *caller, Block *plan,
                                                Value result) {
  Block *last = current;
  Region &body = function.getBody();
  llvm::SmallPtrSet<Block *, 16> inside;
  for (Block &block : llvm::make_range(plan->getIterator(), body.end()))
    inside.insert(&block);
  // A constant is repeated, and any other value from outside an argument.
  auto isRepeated = [](Value value) {
    Operation *definition = value.getDefiningOp();
    return definition && definition->getNumOperands() == 0 &&
           definition->hasTrait<OpTrait::ConstantLike>();
  };
  auto isArgumentType = [](Type type) {
    return isa<sim::RefType, sim::ArgumentRefType, sim::NetType,
               sim::DriverType, sim::EventType, sim::ProcessType,
               sim::ManagedRefType, IntegerType, sim::LogicType, sim::TimeType,
               sim::VirtualInterfaceType, sim::ChandleType, FloatType>(type) ||
           sim::isManagedHandleType(type) || sim::isAggregateType(type);
  };
  Value context = body.front().getArgument(0);
  llvm::SetVector<Value> captures;
  SmallVector<sim::SimReturnOp> exits;
  bool closed = true;
  for (Block &block : llvm::make_range(plan->getIterator(), body.end())) {
    auto isInsideBlock = [&](Block *other) { return inside.contains(other); };
    closed &= llvm::all_of(block.getPredecessors(), isInsideBlock) &&
              llvm::all_of(block.getSuccessors(), isInsideBlock);
    block.walk([&](Operation *op) {
      if (auto exit = dyn_cast<sim::SimReturnOp>(op))
        exits.push_back(exit);
      for (Value operand : op->getOperands()) {
        if (operand == context ||
            inside.contains(
                body.findAncestorBlockInRegion(*operand.getParentBlock())))
          continue;
        closed &= isRepeated(operand) || isArgumentType(operand.getType());
        captures.insert(operand);
      }
    });
  }
  if (!closed) {
    // The plan stays in this function, whose exits are its own.
    unit.setCurrent(caller);
    cf::BranchOp::create(builder, location, plan);
    for (sim::SimReturnOp exit : exits) {
      unit.setCurrent(exit->getBlock());
      Location exitLocation = exit.getLoc();
      exit.erase();
      if (failed(unit.emitFunctionReturn(exitLocation, std::nullopt, false,
                                         /*emitBlockEventEnd=*/false)))
        return failure();
    }
    unit.setCurrent(last);
    return result;
  }

  MLIRContext *mlirContext = function.getContext();
  std::string suffix =
      (Twine(".$randomize.") + Twine(unit.nextRandomPlanOrdinal++)).str();
  auto [scopeID, parentHierarchy] = unit.getCodeUnit();
  std::string symbol = (Twine(function.getSymName()) + suffix).str();
  std::string hierarchy = (Twine(parentHierarchy) + suffix).str();
  uint64_t codeUnitID = stableCodeUnitID(symbol);
  OpBuilder outlineBuilder = unit.getOutlineBuilder();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, location, codeUnitID, scopeID, sim::EntryKind::Function,
      outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr("object randomization plan"), UnitAttr{});
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr(
          "home_region",
          sim::EventRegionAttr::get(mlirContext, sim::EventRegion::Active)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        mlirContext, sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy))};
  for (StringRef name : {sim::metadata::DelayScale::getNameStr(),
                         sim::metadata::DelayQuantum::getNameStr()})
    if (Attribute attribute = function->getAttr(name))
      attributes.push_back(outlineBuilder.getNamedAttr(name, attribute));
  SmallVector<Value> arguments{context};
  SmallVector<DictionaryAttr> argumentAttrs{
      captureMetadata(outlineBuilder, sim::CaptureKind::Context)};
  for (Value capture : captures) {
    if (isRepeated(capture))
      continue;
    auto argument = dyn_cast<BlockArgument>(capture);
    arguments.push_back(capture);
    argumentAttrs.push_back(
        argument && argument.getOwner() == &body.front()
            ? function.getArgAttrDict(argument.getArgNumber())
            : captureMetadata(outlineBuilder, sim::CaptureKind::Formal));
  }
  auto outlined = sim::SimFuncOp::create(
      outlineBuilder, location, symbol,
      FunctionType::get(mlirContext, ValueRange(arguments).getTypes(),
                        {result.getType()}),
      sim::EntryKind::Function, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(outlined, SymbolTable::Visibility::Private);
  sim::mark<sim::metadata::Lowered>(outlined);

  sim::SimReturnOp::create(builder, location, result);
  Block &entry = outlined.getBody().front();
  outlined.getBody().getBlocks().splice(outlined.getBody().end(),
                                        body.getBlocks(), plan->getIterator(),
                                        body.end());
  auto isInside = [&](OpOperand &use) {
    return outlined->isAncestor(use.getOwner());
  };
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  for (Value capture : captures)
    if (isRepeated(capture)) {
      Operation *repeated = entryBuilder.clone(*capture.getDefiningOp());
      capture.replaceUsesWithIf(
          repeated->getResult(cast<OpResult>(capture).getResultNumber()),
          isInside);
    }
  for (auto [argument, parameter] :
       llvm::zip_equal(arguments, entry.getArguments()))
    argument.replaceUsesWithIf(parameter, isInside);
  cf::BranchOp::create(entryBuilder, location, plan);

  unit.setCurrent(caller);
  auto invocation =
      sim::SimCallOp::create(builder, location, TypeRange{result.getType()},
                             FlatSymbolRefAttr::get(outlined.getSymNameAttr()),
                             arguments, ArrayAttr{}, ArrayAttr{});
  if (failed(unit.emitTerminationPoll(location)))
    return failure();
  return invocation.getResult(0);
}

FailureOr<Value> RandomizeLowering::lowerNestedDispatch() {
  auto receiverIndexAttr = sim::get<sim::metadata::RandomReceiverIndex>(op);
  auto field = sim::get<sim::metadata::RandomizeNestedDispatchField>(op);
  auto storageTypeAttr =
      sim::get<sim::metadata::RandomizeNestedDispatchStorageType>(op);
  auto dispatchPath = sim::get<sim::metadata::RandomizeNestedDispatchPath>(op);
  auto dispatchSelectionPath =
      sim::get<sim::metadata::RandomizeNestedDispatchSelectionPath>(op);
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (!receiverIndexAttr || !field || !storageTypeAttr || failed(resultType) ||
      receiverIndexAttr.getValue().isNegative() ||
      receiverIndexAttr.getValue().getActiveBits() > 64 ||
      receiverIndexAttr.getValue().getZExtValue() >= children.size() ||
      !isa<sim::ClassHandleType>(storageTypeAttr.getValue()) ||
      (static_cast<bool>(dispatchPath) !=
       static_cast<bool>(dispatchSelectionPath)) ||
      (dispatchPath &&
       (dispatchPath.empty() || dispatchSelectionPath.empty()))) {
    emitError(location) << "nested randomize dispatch has malformed metadata";
    return failure();
  }
  unsigned dispatchReceiverIndex =
      static_cast<unsigned>(receiverIndexAttr.getValue().getZExtValue());
  FailureOr<Value> loweredReceiver =
      receiverOverride ? FailureOr<Value>(receiverOverride)
                       : unit.lowerExpression(children[dispatchReceiverIndex]);
  if (failed(loweredReceiver) ||
      !isa<sim::ClassHandleType>((*loweredReceiver).getType())) {
    emitError(location)
        << "nested randomize dispatch receiver is not a class object";
    return failure();
  }
  if (auto planClass = sim::get<sim::metadata::RandomizePlanClass>(op)) {
    Type targetType =
        sim::ClassHandleType::get(function.getContext(), planClass);
    if ((*loweredReceiver).getType() != targetType)
      loweredReceiver = sim::SimClassCastOp::create(
                            builder, location, targetType, *loweredReceiver)
                            .getResult();
  }
  auto receiverType =
      dyn_cast<sim::ClassHandleType>((*loweredReceiver).getType());
  if (!receiverType)
    return failure();

  if (failed(callHook(sim::get<sim::metadata::RandomPreHook>(op),
                      *loweredReceiver)))
    return failure();

  SmallVector<semantic::SVCallExpressionOp> alternatives;
  semantic::SVCallExpressionOp nullAlternative;
  auto getSelectedPlan = [&](semantic::SVCallExpressionOp alternative) {
    if (auto selectedPlans =
            sim::get<sim::metadata::RandomizeNestedPlans>(alternative))
      for (auto selected :
           selectedPlans.getAsRange<sim::RandomNestedSelectionAttr>()) {
        if (dispatchSelectionPath) {
          if (selected.getPath() == dispatchSelectionPath)
            return selected;
        } else if (!selected.getPath() && selected.getField() == field) {
          return selected;
        }
      }
    return sim::RandomNestedSelectionAttr{};
  };
  for (Operation *child : children) {
    auto alternative = dyn_cast<semantic::SVCallExpressionOp>(child);
    if (!alternative ||
        (!sim::has<sim::metadata::Randomize>(alternative) &&
         !sim::has<sim::metadata::RandomizeNestedDispatch>(alternative)))
      continue;
    sim::RandomNestedSelectionAttr selectedPlan = getSelectedPlan(alternative);
    if (!selectedPlan)
      continue;
    if (!selectedPlan.getTarget())
      nullAlternative = alternative;
    else
      alternatives.push_back(alternative);
  }
  if (!nullAlternative) {
    emitError(location) << "nested randomize dispatch has no null alternative";
    return failure();
  }
  Block *done = unit.addBlock();
  Value dispatchResult = done->addArgument(*resultType, location);
  Block *nullBlock = unit.addBlock();
  Block *nonNullBlock = unit.addBlock();
  Value object;
  if (dispatchPath) {
    Value owner = *loweredReceiver;
    auto ownerType = receiverType;
    for (auto [index, step] : llvm::enumerate(
             dispatchPath.getAsRange<sim::RandomObjectStepAttr>())) {
      FlatSymbolRefAttr pathField = step.getField();
      sim::ClassHandleType pathConcreteType = step.getConcrete();
      bool isTarget = index + 1 == dispatchPath.size();
      if (static_cast<bool>(pathConcreteType) == isTarget ||
          (index == 0 && (pathField != field ||
                          step.getStorage() != storageTypeAttr.getValue()))) {
        emitError(location) << "nested randomize dispatch path is malformed";
        return failure();
      }
      FailureOr<Value> loaded = unit.loadRandomObject(
          owner, RandomObjectSlot(step), step.getStorage(), location);
      if (failed(loaded))
        return failure();
      if (isTarget) {
        object = *loaded;
        break;
      }
      Value ancestorNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *loaded);
      Block *pathBlock = unit.addBlock();
      cf::CondBranchOp::create(builder, location, ancestorNull, nullBlock,
                               ValueRange{}, pathBlock, ValueRange{});
      unit.setCurrent(pathBlock);
      owner = *loaded;
      if (owner.getType() != pathConcreteType)
        owner = sim::SimClassCastOp::create(builder, location, pathConcreteType,
                                            owner);
      ownerType = pathConcreteType;
    }
  } else {
    Type referenceType = sim::ManagedRefType::get(function.getContext(),
                                                  storageTypeAttr.getValue(),
                                                  receiverType.getClassName());
    Value reference = sim::SimClassFieldRefOp::create(
        builder, location, referenceType, *loweredReceiver, field);
    FailureOr<Value> loaded = unit.loadReference(reference, location);
    if (failed(loaded))
      return failure();
    object = *loaded;
  }
  if (!object) {
    emitError(location) << "nested randomize dispatch path has no target";
    return failure();
  }
  Value isNull = sim::SimManagedIsNullOp::create(builder, location,
                                                 builder.getI1Type(), object);
  cf::CondBranchOp::create(builder, location, isNull, nullBlock, ValueRange{},
                           nonNullBlock, ValueRange{});
  std::optional<std::string> *parentUnsat = unit.randomUnsatBackend;
  bool allUnsat = true;
  std::string unsatBackend;
  unit.setCurrent(nullBlock);
  FailureOr<Value> nullResult = failure();
  {
    std::optional<std::string> nullUnsat;
    llvm::SaveAndRestore<std::optional<std::string> *> capture(
        unit.randomUnsatBackend, &nullUnsat);
    nullResult =
        lowerAlternative(nullAlternative, *loweredReceiver, *resultType);
    if (!nullUnsat)
      allUnsat = false;
    else
      unsatBackend = *nullUnsat;
  }
  if (failed(nullResult))
    return failure();
  cf::BranchOp::create(builder, location, done, ValueRange{*nullResult});
  unit.setCurrent(nonNullBlock);
  for (semantic::SVCallExpressionOp alternative : alternatives) {
    sim::RandomNestedSelectionAttr selectedPlan = getSelectedPlan(alternative);
    FlatSymbolRefAttr planClass =
        selectedPlan ? selectedPlan.getTarget() : FlatSymbolRefAttr{};
    if (!planClass) {
      emitError(location) << "nested randomize alternative has no target class";
      return failure();
    }
    Value matches =
        sim::SimClassIsInstanceOp::create(builder, location, object, planClass);
    Block *selected = unit.addBlock();
    Block *next = unit.addBlock();
    cf::CondBranchOp::create(builder, location, matches, selected, ValueRange{},
                             next, ValueRange{});
    unit.setCurrent(selected);
    FailureOr<Value> result = failure();
    {
      std::optional<std::string> altUnsat;
      llvm::SaveAndRestore<std::optional<std::string> *> capture(
          unit.randomUnsatBackend, &altUnsat);
      result = lowerAlternative(alternative, *loweredReceiver, *resultType);
      if (!altUnsat)
        allUnsat = false;
      else if (unsatBackend.empty())
        unsatBackend = *altUnsat;
    }
    if (failed(result))
      return failure();
    cf::BranchOp::create(builder, location, done, ValueRange{*result});
    unit.setCurrent(next);
  }
  // An object of any other class has nothing to randomize, like null.
  cf::BranchOp::create(builder, location, nullBlock);
  unit.setCurrent(done);
  if (allUnsat && !unsatBackend.empty() &&
      !sim::has<sim::metadata::RandomizeHelperReceiver>(op)) {
    if (parentUnsat)
      *parentUnsat = unsatBackend;
    else
      emitWarning(location)
          << "randomize hard constraints are statically unsatisfiable ("
          << unsatBackend << ")";
  }
  return dispatchResult;
}

FailureOr<Value> RandomizeLowering::lowerDispatch() {
  auto receiverIndexAttr = sim::get<sim::metadata::RandomReceiverIndex>(op);
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (!receiverIndexAttr || failed(resultType) ||
      receiverIndexAttr.getValue().isNegative() ||
      receiverIndexAttr.getValue().getActiveBits() > 64 ||
      receiverIndexAttr.getValue().getZExtValue() >= children.size()) {
    emitError(location) << "randomize dispatch has malformed metadata";
    return failure();
  }
  unsigned dispatchReceiverIndex =
      static_cast<unsigned>(receiverIndexAttr.getValue().getZExtValue());
  FailureOr<Value> loweredReceiver =
      receiverOverride ? FailureOr<Value>(receiverOverride)
                       : unit.lowerExpression(children[dispatchReceiverIndex]);
  if (failed(loweredReceiver) ||
      !isa<sim::ClassHandleType>((*loweredReceiver).getType())) {
    emitError(location) << "randomize dispatch receiver is not a class object";
    return failure();
  }

  SmallVector<semantic::SVCallExpressionOp> alternatives;
  for (Operation *child : children)
    if (auto alternative = dyn_cast<semantic::SVCallExpressionOp>(child);
        alternative &&
        sim::has<sim::metadata::RandomizePlanClass>(alternative) &&
        (sim::has<sim::metadata::Randomize>(alternative) ||
         sim::has<sim::metadata::RandomizeNestedDispatch>(alternative)))
      alternatives.push_back(alternative);

  std::optional<std::string> *parentUnsat = unit.randomUnsatBackend;
  bool allUnsat = !alternatives.empty();
  std::string unsatBackend;
  Block *done = unit.addBlock();
  Value dispatchResult = done->addArgument(*resultType, location);
  for (semantic::SVCallExpressionOp alternative : alternatives) {
    auto planClass = sim::get<sim::metadata::RandomizePlanClass>(alternative);
    if (!planClass) {
      emitError(location) << "randomize alternative has no target class";
      return failure();
    }
    Value matches = sim::SimClassIsInstanceOp::create(
        builder, location, *loweredReceiver, planClass);
    Block *selected = unit.addBlock();
    Block *next = unit.addBlock();
    cf::CondBranchOp::create(builder, location, matches, selected, ValueRange{},
                             next, ValueRange{});
    unit.setCurrent(selected);
    FailureOr<Value> result = failure();
    {
      std::optional<std::string> altUnsat;
      llvm::SaveAndRestore<std::optional<std::string> *> capture(
          unit.randomUnsatBackend, &altUnsat);
      result = lowerAlternative(alternative, *loweredReceiver, *resultType);
      if (!altUnsat)
        allUnsat = false;
      else if (unsatBackend.empty())
        unsatBackend = *altUnsat;
    }
    if (failed(result))
      return failure();
    cf::BranchOp::create(builder, location, done, ValueRange{*result});
    unit.setCurrent(next);
  }
  FailureOr<Value> noObject = unit.convert(
      arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                builder.getBoolAttr(false)),
      *resultType, false, location);
  if (failed(noObject))
    return failure();
  cf::BranchOp::create(builder, location, done, ValueRange{*noObject});
  unit.setCurrent(done);
  if (allUnsat && !unsatBackend.empty() &&
      !sim::has<sim::metadata::RandomizeHelperReceiver>(op)) {
    if (parentUnsat)
      *parentUnsat = unsatBackend;
    else
      emitWarning(location)
          << "randomize hard constraints are statically unsatisfiable ("
          << unsatBackend << ")";
  }
  return dispatchResult;
}

LogicalResult RandomizeLowering::readCallMetadata() {
  properties = sim::get<sim::metadata::RandomProperties>(op);
  containerProperties = sim::get<sim::metadata::RandomContainerProperties>(op);
  nestedConstraintModes =
      sim::get<sim::metadata::RandomNestedConstraintModes>(op);
  nestedHooks = sim::get<sim::metadata::RandomNestedHooks>(op);
  recursiveAliasGuards =
      sim::get<sim::metadata::RandomRecursiveAliasGuards>(op);
  auto totalWidthAttr = sim::get<sim::metadata::RandomTotalWidth>(op);
  auto receiverIndexAttr = sim::get<sim::metadata::RandomReceiverIndex>(op);
  auto constraintCountAttr = sim::get<sim::metadata::RandomConstraintCount>(op);
  staticConstraintStorages =
      sim::get<sim::metadata::ConstraintModeStaticStorages>(op);
  auto constraintTemplateAttr =
      sim::get<sim::metadata::RandomizeConstraintTemplate>(op);
  scopeRandomize = sim::has<sim::metadata::RandomizeScope>(op);
  if ((!scopeRandomize && children.empty()) || !properties ||
      !containerProperties || !nestedConstraintModes || !nestedHooks ||
      !recursiveAliasGuards || !totalWidthAttr ||
      (!scopeRandomize && !receiverIndexAttr) || !constraintCountAttr) {
    emitError(location) << "randomize call has no frozen constraint plan";
    return failure();
  }
  APInt totalWidthValue = totalWidthAttr.getValue();
  APInt constraintCountValue = constraintCountAttr.getValue();
  if (totalWidthValue.isNegative() || totalWidthValue.getActiveBits() > 64 ||
      constraintCountValue.isNegative() ||
      constraintCountValue.getActiveBits() > 64) {
    emitError(location) << "randomize call has malformed constraint metadata";
    return failure();
  }
  receiverIndex = std::numeric_limits<unsigned>::max();
  if (!scopeRandomize) {
    APInt receiverIndexValue = receiverIndexAttr.getValue();
    if (receiverIndexValue.isNegative() ||
        receiverIndexValue.getActiveBits() > 64 ||
        receiverIndexValue.getZExtValue() >= children.size()) {
      emitError(location) << "randomize call has malformed receiver metadata";
      return failure();
    }
    receiverIndex = static_cast<unsigned>(receiverIndexValue.getZExtValue());
  }
  totalWidth = totalWidthValue.getZExtValue();
  constraintCount = constraintCountValue.getZExtValue();
  checkerOnly = sim::has<sim::metadata::RandomizeCheckerOnly>(op);
  if (totalWidth > UINT32_MAX || constraintCount > 64 ||
      (staticConstraintStorages &&
       static_cast<uint64_t>(staticConstraintStorages.size()) !=
           constraintCount) ||
      (staticConstraintStorages &&
       llvm::any_of(staticConstraintStorages.asArrayRef(),
                    [](int64_t storage) { return storage < -1; }))) {
    emitError(location)
        << "randomize plan exceeds its bit-offset or constraint-mode boundary";
    return failure();
  }

  if (scopeRandomize) {
    if (receiverOverride || constraintTemplateAttr) {
      emitError(location)
          << "std::randomize cannot carry an object receiver or class "
             "constraint template";
      return failure();
    }
  } else {
    FailureOr<Value> loweredReceiver =
        receiverOverride ? FailureOr<Value>(receiverOverride)
                         : unit.lowerExpression(children[receiverIndex]);
    if (receiverOverride) {
      auto planClass = sim::get<sim::metadata::RandomizePlanClass>(op);
      if (!planClass) {
        emitError(location)
            << "randomize receiver override has no target class";
        return failure();
      }
      Type targetType =
          sim::ClassHandleType::get(function.getContext(), planClass);
      if ((*loweredReceiver).getType() != targetType)
        loweredReceiver = sim::SimClassCastOp::create(
                              builder, location, targetType, *loweredReceiver)
                              .getResult();
    }
    objectType =
        succeeded(loweredReceiver)
            ? dyn_cast<sim::ClassHandleType>((*loweredReceiver).getType())
            : sim::ClassHandleType{};
    if (failed(loweredReceiver) || !objectType)
      return failure();
    receiver = *loweredReceiver;
  }

  if (constraintTemplateAttr) {
    constraintTemplate =
        unit.lookupNearestSymbolFrom<sim::SimRandomConstraintTemplateOp>(
            function, constraintTemplateAttr);
    auto planClass = sim::get<sim::metadata::RandomizePlanClass>(op);
    if (!constraintTemplate || !planClass ||
        constraintTemplate.getOwnerAttr() != planClass ||
        !staticConstraintStorages) {
      emitError(location)
          << "randomize constraint-template metadata is inconsistent";
      return failure();
    }
    ArrayAttr blocks = constraintTemplate.getConstraintBlocks();
    if (blocks.size() != constraintCount) {
      emitError(location)
          << "randomize constraint template has a different block inventory";
      return failure();
    }
    for (auto [index, blockAttr] : llvm::enumerate(blocks)) {
      auto block = cast<sim::RandomConstraintBlockReferenceAttr>(blockAttr);
      int64_t expectedStorage = staticConstraintStorages[index];
      switch (block.getKind()) {
      case sim::RandomConstraintBlockReferenceKind::ObjectBlock:
        if (block.getIndex().getValue().getZExtValue() != index ||
            expectedStorage != -1) {
          emitError(location)
              << "randomize constraint template object block is inconsistent";
          return failure();
        }
        break;
      case sim::RandomConstraintBlockReferenceKind::Storage:
        if (expectedStorage < 0 ||
            block.getStorage().getValue().getZExtValue() !=
                static_cast<uint64_t>(expectedStorage)) {
          emitError(location)
              << "randomize constraint template static block is inconsistent";
          return failure();
        }
        break;
      }
    }
  }
  return success();
}

FailureOr<Value> RandomizeLowering::run() {
  if (failed(prepareCall()))
    return failure();
  if (sim::has<sim::metadata::RandomizeNestedDispatch>(op))
    return lowerNestedDispatch();
  if (sim::has<sim::metadata::RandomizeDispatch>(op))
    return lowerDispatch();
  if (failed(readCallMetadata()))
    return failure();
  if (failed(planProperties()))
    return failure();
  if (failed(planNestedObjects()))
    return failure();
  if (failed(planElements()))
    return failure();
  if (failed(planPropertyDomains()))
    return failure();
  if (failed(planOrdering()))
    return failure();
  initializeProgram();

  // Encode and analyze the fallback program before synthesizing the tier-0
  // CFG. Candidate-independent captures are materialized once in the dispatch
  // block and shared with the runtime fallback. Keeping the analysis here also
  // lets the generated proposal consume conservative compiler-side domains.
  programSavedThis = thisObject;
  Value programSavedEnclosingThis = enclosingThisObject;
  SmallVector<Value> programSavedCandidates =
      std::move(randomizeCandidateValues);
  llvm::scope_exit restoreProgramBindings([&] {
    thisObject = programSavedThis;
    enclosingThisObject = programSavedEnclosingThis;
    randomizeCandidateValues = std::move(programSavedCandidates);
  });
  if (failed(prepareGuards()))
    return failure();
  if (failed(emitConstraintProgram()))
    return failure();
  thisObject = programSavedThis;
  randomizeCandidateValues = std::move(programSavedCandidates);
  restoreProgramBindings.release();

  if (failed(serializeProgram()))
    return failure();
  if (failed(planProposals()))
    return failure();
  emitSampler();
  return emitStagesAndWriteback();
}

void UnitLowering::recordRandomizeHookWrites(semantic::SVCallExpressionOp op) {
  if (!calleeBodyReadsAreSensitive(/*task=*/false))
    return;
  Location location = getSemanticLocation(op);
  // pre_randomize and post_randomize are methods of the object that a class
  // may override, and so are those of the objects it contains (IEEE 1800-2023
  // 18.6.2). The call writes only what the hooks of every class write.
  if (!isRandomizeAlternative(op)) {
    SmallVector<semantic::SVCallExpressionOp> plans = getRandomizePlans(op);
    // The calls that dispatch to a plan have hooks of their own.
    auto getCalls = [&](semantic::SVCallExpressionOp plan) {
      SmallVector<semantic::SVCallExpressionOp> calls{plan};
      while (calls.back() != op)
        calls.push_back(
            calls.back()->getParentOfType<semantic::SVCallExpressionOp>());
      return calls;
    };
    auto getWholeWrites = [&](semantic::SVCallExpressionOp plan) {
      llvm::DenseSet<Attribute> keys;
      for (semantic::SVCallExpressionOp call : getCalls(plan))
        for (ArrayAttr whole :
             {sim::get<sim::metadata::CalleeWholeWrittenCaptures>(call),
              sim::get<sim::metadata::CalleeVirtualInterfaceWholeWrites>(call)})
          if (whole)
            keys.insert(whole.begin(), whole.end());
      return keys;
    };
    llvm::DenseSet<Attribute> certain = getWholeWrites(plans.front());
    for (semantic::SVCallExpressionOp plan : ArrayRef(plans).drop_front())
      llvm::set_intersect(certain, getWholeWrites(plan));
    if (!certain.empty())
      for (semantic::SVCallExpressionOp call : getCalls(plans.front()))
        recordCalleeWrites(call, CalleeKind::Method, location, &certain);
  }
  recordCalleeWrites(op, CalleeKind::ConditionalMethod, location);
}

namespace {
/// What randomize() with an inline constraint reads in the scope of the call,
/// which is what its implicit sensitivity gets: the constraints of the class
/// are its own, and a method call of an object adds nothing but what the
/// arguments read (IEEE 1800-2023 9.2.2.2.1, 18.7).
struct InlineRandomizeReads {
  llvm::SmallPtrSet<Value, 8> captures;
  llvm::SmallPtrSet<Value, 2> receiver;
  bool properties = false;
  bool virtualInterfaces = false;

  /// Whether the call reads `read`: a variable, or a net or watch.
  bool contains(Value read) const;
};
} // namespace

bool InlineRandomizeReads::contains(Value read) const {
  if (isa<sim::RefType>(read.getType()))
    return captures.contains(read) || receiver.contains(read);
  // A net view, or a watch of a container or a property, belongs to the
  // variable that it was reached from.
  SmallVector<Value> pending{read};
  llvm::SmallPtrSet<Value, 8> visited;
  while (!pending.empty()) {
    Value value = pending.pop_back_val();
    if (!visited.insert(value).second)
      continue;
    if (captures.contains(value) || (properties && receiver.contains(value)))
      return true;
    if (Operation *definition = value.getDefiningOp())
      llvm::append_range(pending, definition->getOperands());
  }
  return false;
}

/// Visits the variables that a call of a function in an inline constraint
/// reads. One through a virtual interface runs a function of any instance
/// (25.9).
static void forEachCalleeRead(Operation *call,
                              function_ref<void(StringRef path)> visit) {
  if (auto reads = sim::get<sim::metadata::CalleeReadCaptures>(call))
    for (Attribute path : reads)
      visit(cast<StringAttr>(path).getValue());
  if (auto callees = sim::get<sim::metadata::VirtualInterfaceCallees>(call))
    for (auto callee : callees.getAsRange<sim::VirtualInterfaceCalleeAttr>())
      for (Attribute path : callee.getReads())
        visit(cast<StringAttr>(path).getValue());
}

static InlineRandomizeReads
collectInlineRandomizeReads(semantic::SVCallExpressionOp op,
                            const llvm::StringMap<Value> &values,
                            const llvm::StringMap<Value> &lvalues) {
  InlineRandomizeReads reads;
  auto add = [&](StringRef path, llvm::SmallPtrSetImpl<Value> &set) {
    if (Value value = values.lookup(path))
      set.insert(value);
    if (Value value = lvalues.lookup(path))
      set.insert(value);
  };
  SmallVector<Operation *> children = getChildren(op);
  auto receiverIndex = sim::get<sim::metadata::RandomReceiverIndex>(op);
  Operation *receiver =
      receiverIndex && receiverIndex.getValue().ult(children.size())
          ? children[receiverIndex.getValue().getZExtValue()]
          : nullptr;
  op->walk<WalkOrder::PreOrder>([&](Operation *nested) {
    if (nested != op && sim::has<sim::metadata::RandomConstraintBlock>(nested))
      return WalkResult::skip();
    bool inReceiver = receiver && receiver->isAncestor(nested);
    llvm::SmallPtrSetImpl<Value> *set = &reads.captures;
    if (inReceiver)
      set = &reads.receiver;
    if (auto path = nested->getAttrOfType<StringAttr>("referenced_path")) {
      add(path.getValue(), *set);
      // A clocking input is read through the storage of its sample.
      add(getClockingSamplePath(path.getValue()), *set);
    }
    forEachCalleeRead(nested, [&](StringRef path) { add(path, *set); });
    auto type = nested->getAttrOfType<TypeAttr>("semantic_type");
    reads.virtualInterfaces |=
        type && isa<semantic::VirtualInterfaceType>(type.getValue());
    reads.properties |= !inReceiver &&
                        sim::has<sim::metadata::ClassField>(nested) &&
                        !sim::has<sim::metadata::RandomVariable>(nested);
    return WalkResult::advance();
  });
  return reads;
}

FailureOr<Value>
UnitLowering::lowerRandomize(semantic::SVCallExpressionOp op,
                             Value receiverOverride,
                             const RandomElementBindings *elementBindings) {
  recordRandomizeHookWrites(op);
  auto run = [&] {
    llvm::SaveAndRestore<std::optional<std::string> *> suppressElementUnsat(
        randomUnsatBackend, elementBindings ? nullptr : randomUnsatBackend);
    return RandomizeLowering(*this, op, receiverOverride, elementBindings)
        .run();
  };
  if (sensitivityExcluded || methodBodyReadsAreSensitive())
    return run();
  // The class constraints are lowered together with the inline ones, which may
  // share a value they read. Drop afterwards what only the class reads.
  // std::randomize() has no class (18.12).
  bool hasClass = !sim::has<sim::metadata::RandomizeScope>(op);
  llvm::SetVector<Value> savedSensitivity = sensitivity;
  llvm::SetVector<Value> savedInterfaceReads = virtualInterfaceReadSensitivity;
  auto savedWindows = sensitivityReadWindows;
  llvm::SetVector<Value> savedDependencies;
  if (observedDependencies)
    savedDependencies = *observedDependencies;
  FailureOr<Value> result = run();
  if (failed(result))
    return failure();
  InlineRandomizeReads reads = collectInlineRandomizeReads(op, values, lvalues);
  auto isInput = [&](Value read) {
    if (!hasClass)
      return true;
    if (virtualInterfaceReadSensitivity.contains(read))
      return reads.virtualInterfaces;
    return reads.contains(isa<sim::RefType>(read.getType())
                              ? getReferenceWindow(read).root
                              : read);
  };
  auto dropped = [&](const llvm::SetVector<Value> &saved) {
    return [&](Value read) { return !saved.contains(read) && !isInput(read); };
  };
  sensitivity.remove_if(dropped(savedSensitivity));
  if (observedDependencies)
    observedDependencies->remove_if(dropped(savedDependencies));
  // The constraints read their state values whole. The call reads the longest
  // static prefix of each select in the inline ones (11.5.3).
  llvm::DenseMap<Value, SensitivityReads> inlineWindows;
  op->walk<WalkOrder::PreOrder>([&](Operation *nested) {
    if (nested != op.getOperation() &&
        sim::has<sim::metadata::RandomConstraintBlock>(nested))
      return WalkResult::skip();
    auto calleeWindows = sim::get<sim::metadata::CalleeReadWindows>(nested);
    forEachCalleeRead(nested, [&](StringRef path) {
      Value value = values.lookup(path);
      if (!value)
        return;
      auto parts = calleeWindows ? calleeWindows.getAs<DenseI64ArrayAttr>(path)
                                 : DenseI64ArrayAttr{};
      if (!parts) {
        inlineWindows[value].push_back({0, UINT64_MAX});
        return;
      }
      for (int64_t part = 0; part + 1 < parts.size(); part += 2)
        inlineWindows[value].push_back(
            SensitivityRead::decode(parts[part], parts[part + 1]));
    });
    if (std::optional<StaticReadWindow> window = getStaticReadWindow(nested);
        window && window->reference) {
      inlineWindows[window->reference].push_back(
          {window->offset, window->width, window->toBits});
      return WalkResult::skip();
    }
    if (auto path = nested->getAttrOfType<StringAttr>("referenced_path"))
      if (Value value = values.lookup(path.getValue()))
        inlineWindows[value].push_back({0, UINT64_MAX});
    return WalkResult::advance();
  });
  for (auto &[read, windows] : sensitivityReadWindows)
    if (isInput(read)) {
      auto found = inlineWindows.find(read);
      if (found != inlineWindows.end()) {
        for (SensitivityRead window : found->second)
          savedWindows[read].record(window);
      } else {
        savedWindows[read] = windows;
      }
    }
  sensitivityReadWindows = std::move(savedWindows);
  virtualInterfaceReadSensitivity.remove_if(dropped(savedInterfaceReads));
  return result;
}

} // namespace talos::simlowering
