//===- PrepareRandomizeContract.cpp - The randomize() contracts -----------===//
//
// Freezes each object and scope randomize() call into the compiler-owned
// randomization plan that unit lowering executes.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareDeclarations.h"
#include "PrepareRandomFunctions.h"
#include "PrepareRandomIteration.h"
#include "PrepareTopology.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"

#include <functional>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

/// Whether a virtual interface selects the function that a call runs.
static bool callsThroughVirtualInterface(semantic::SVCallExpressionOp call) {
  SmallVector<Operation *> operands = getChildren(call);
  if (!call.getHasThisClass() || operands.size() != call.getArgumentCount() + 1)
    return false;
  auto type = operands.front()->getAttrOfType<TypeAttr>("semantic_type");
  return type && isa<semantic::VirtualInterfaceType>(type.getValue());
}

// A function in a constraint shall have no side effects (IEEE 1800-2023
// 18.5.11). Foreign code cannot be checked: only `pure` promises it (35.5.2).
static void emitImpureConstraintImport(semantic::SVCallExpressionOp call,
                                       semantic::SVSubroutineSymbolOp import) {
  emitError(getSemanticLocation(call))
      << "constraint calls non-pure DPI function '"
      << import.getName().value_or("")
      << "'; declare the import 'pure' if it has no side effects";
}

/// Constraint branches are evaluated eagerly while building the candidate
/// predicate. Keep that legal by admitting only expression nodes that are
/// intrinsically total and side-effect-free. Admitted constraint functions are
/// expanded before this predicate runs, while assignments remain outside the
/// expression boundary. Partial arithmetic is admitted here only so the
/// encoder can apply its operand-sensitive legality checks; shifts have total
/// lowering that cannot introduce poison during exhaustive search.
static bool isSupportedRandomConstraintExpression(Operation *op) {
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
    return sim::has<sim::metadata::RandomNativeFunction>(call) ||
           (call.getIsSystemCall() &&
            isRandomConstraintSystemFunction(call.getCalleeName()));
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op)) {
    using Unary = semantic::SVUnaryOperator;
    switch (unary.getOperatorKind()) {
    case Unary::Plus:
    case Unary::Minus:
    case Unary::BitwiseNot:
    case Unary::BitwiseAnd:
    case Unary::BitwiseOr:
    case Unary::BitwiseXor:
    case Unary::BitwiseNand:
    case Unary::BitwiseNor:
    case Unary::BitwiseXnor:
    case Unary::LogicalNot:
      return true;
    case Unary::Preincrement:
    case Unary::Predecrement:
    case Unary::Postincrement:
    case Unary::Postdecrement:
      return false;
    }
    llvm_unreachable("unhandled SystemVerilog unary operator");
  }
  if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(op)) {
    using Binary = semantic::SVBinaryOperator;
    switch (binary.getOperatorKind()) {
    case Binary::Add:
    case Binary::Subtract:
    case Binary::Multiply:
    case Binary::BinaryAnd:
    case Binary::BinaryOr:
    case Binary::BinaryXor:
    case Binary::BinaryXnor:
    case Binary::Equality:
    case Binary::Inequality:
    case Binary::CaseEquality:
    case Binary::CaseInequality:
    case Binary::GreaterThanEqual:
    case Binary::GreaterThan:
    case Binary::LessThanEqual:
    case Binary::LessThan:
    case Binary::WildcardEquality:
    case Binary::WildcardInequality:
    case Binary::LogicalAnd:
    case Binary::LogicalOr:
    case Binary::LogicalImplication:
    case Binary::LogicalEquivalence:
    case Binary::Divide:
    case Binary::Mod:
    case Binary::LogicalShiftLeft:
    case Binary::LogicalShiftRight:
    case Binary::ArithmeticShiftLeft:
    case Binary::ArithmeticShiftRight:
    case Binary::Power:
      return true;
    }
    llvm_unreachable("unhandled SystemVerilog binary operator");
  }
  // A string literal is a packed integral value or is converted to a string
  // in a string context, including as an associative key
  // (6.16 and 7.8.2, lrm-2023.txt:6690–6695,10189–10194).
  return isa<
      semantic::SVNamedValueExpressionOp,
      semantic::SVArbitrarySymbolExpressionOp,
      semantic::SVHierarchicalValueExpressionOp, semantic::SVIntegerLiteralOp,
      semantic::SVRealLiteralOp, semantic::SVStringLiteralOp,
      semantic::SVNullLiteralOp, semantic::SVUnbasedUnsizedIntegerLiteralOp,
      semantic::SVUnboundedLiteralOp, semantic::SVConversionExpressionOp,
      semantic::SVConditionalExpressionOp, semantic::SVMinTypMaxExpressionOp,
      semantic::SVConcatenationExpressionOp,
      semantic::SVReplicationExpressionOp,
      semantic::SVElementSelectExpressionOp,
      semantic::SVRangeSelectExpressionOp, semantic::SVMemberAccessExpressionOp,
      semantic::SVSimpleAssignmentPatternExpressionOp,
      semantic::SVInsideExpressionOp, semantic::SVValueRangeExpressionOp,
      semantic::SVDistExpressionOp>(op);
}

} // namespace

bool DesignPreparation::freezeScopeRandomizeContract(
    semantic::SVCallExpressionOp call, SmallVector<Operation *> callChildren) {
  Location location = getSemanticLocation(call);
  uint64_t argumentCount = call.getArgumentCount();
  if (argumentCount > callChildren.size()) {
    emitError(location) << "std::randomize has malformed argument metadata";
    invalid = true;
    return true;
  }
  size_t argumentStart = callChildren.size() - argumentCount;
  ArrayRef<Operation *> argumentNodes =
      ArrayRef(callChildren).drop_front(argumentStart);
  SmallVector<Operation *> constraintRoots(
      callChildren.begin(), callChildren.begin() + argumentStart);
  for (Operation *root : constraintRoots)
    if (failed(bindCallerNames(root, /*randomized=*/{},
                               /*randomizedObject=*/nullptr))) {
      invalid = true;
      return true;
    }
  for (Operation *root : constraintRoots)
    if (failed(resolveConstraintQueries(root, builder))) {
      invalid = true;
      return true;
    }
  if (failed(expandStaticRandomForeachConstraints(constraintRoots, builder)) ||
      failed(expandStaticRandomArrayReductions(constraintRoots, builder)) ||
      failed(
          expandStaticRandomUniquenessConstraints(constraintRoots, builder))) {
    invalid = true;
    return true;
  }

  struct ScopeProperty {
    FlatSymbolRefAttr field;
    StringAttr path;
    SymbolRefAttr symbol;
    Type type;
    uint64_t width;
    bool isSigned;
    SmallVector<RandomSubdomain> domains;
    sim::RandomContainerSizeAttr containerSize;
    sim::RandomContainerElementsAttr containerElements;
  };
  SmallVector<ScopeProperty> properties;
  llvm::DenseMap<Operation *, RandomContainerShadow> containerShadows;
  llvm::DenseMap<unsigned, unsigned> containerElementIndices;
  llvm::DenseSet<SymbolRefAttr> shadowedContainers;
  auto referencedConstant = [&](Operation *value) -> std::optional<StringRef> {
    auto reference = value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (symbol == semanticSymbols.end() ||
        !isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
             semantic::SVSpecparamSymbolOp>(symbol->second))
      return std::nullopt;
    auto constant = symbol->second->getAttrOfType<StringAttr>("constant_value");
    return constant ? std::optional<StringRef>(constant.getValue())
                    : std::nullopt;
  };
  auto evaluateConstant = [&](Operation *expression) {
    return evaluateRandomConstantOperand(expression, referencedConstant);
  };
  llvm::DenseMap<Operation *, unsigned> randomIndices;
  uint64_t totalWidth = 0;
  for (Operation *argument : argumentNodes) {
    auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(argument);
    SmallVector<Operation *> operands =
        assignment ? getChildren(assignment) : SmallVector<Operation *>{};
    Operation *variable = operands.size() == 2 ? operands.front() : nullptr;
    if (!assignment || operands.size() != 2 ||
        !isa<semantic::SVEmptyArgumentExpressionOp>(operands.back()) ||
        !variable ||
        !isa<semantic::SVNamedValueExpressionOp,
             semantic::SVHierarchicalValueExpressionOp>(variable)) {
      emitError(getSemanticLocation(argument))
          << "std::randomize arguments must be variable identifiers";
      invalid = true;
      return true;
    }
    auto reference =
        variable->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto path = variable->getAttrOfType<StringAttr>("referenced_path");
    auto semanticTypeAttr = variable->getAttrOfType<TypeAttr>("semantic_type");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (!reference || !path || !semanticTypeAttr ||
        symbol == semanticSymbols.end()) {
      emitError(getSemanticLocation(variable))
          << "std::randomize variable does not resolve in its call scope";
      invalid = true;
      return true;
    }
    if (randomIndices.contains(symbol->second)) {
      emitError(getSemanticLocation(variable))
          << "std::randomize lists the same variable more than once";
      invalid = true;
      return true;
    }
    // A class instance property is a variable in the method's scope
    // (8.11 and 18.12, lrm-2023.txt:11705–11709,36569–36582).
    FlatSymbolRefAttr field;
    if (auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        property &&
        property.getLifetime() != semantic::SVVariableLifetime::Static) {
      field = classFieldSymbols.lookup(property);
      if (!field) {
        emitError(getSemanticLocation(variable))
            << "std::randomize instance property has no class field";
        invalid = true;
        return true;
      }
    }
    FailureOr<Type> type = queryNormalizedSemanticType(variable);
    if (succeeded(type) && isa<sim::DynamicArrayType, sim::QueueType>(*type)) {
      // Scope variables follow the class rules for sizing and writing their
      // elements (18.4 and 18.12, lrm-2023.txt:34401–34405,36575–36582).
      auto isSizeCall = [&](Operation *expression) {
        auto method =
            dyn_cast_or_null<semantic::SVCallExpressionOp>(expression);
        if (!method || !method.getIsSystemCall() ||
            method.getCalleeName() != "size")
          return false;
        auto inputs = getChildren(method);
        return inputs.size() == 1 &&
               inputs.front()->getAttrOfType<SymbolRefAttr>(
                   "referenced_symbol") == reference;
      };
      SmallVector<Operation *> elementReferences;
      Operation *sizeCall = nullptr;
      for (Operation *root : constraintRoots)
        root->walk([&](semantic::SVNamedValueExpressionOp name) {
          if (name->getAttrOfType<SymbolRefAttr>("referenced_symbol") !=
              reference)
            return;
          Operation *parent = name->getParentOp();
          if (isSizeCall(parent)) {
            if (!sizeCall)
              sizeCall = parent;
            return;
          }
          auto method = dyn_cast<semantic::SVCallExpressionOp>(parent);
          bool reduction =
              method && method.getIsSystemCall() &&
              isRandomArrayReductionMethod(method.getCalleeName()) &&
              getChildren(parent).back() == name.getOperation();
          if (!reduction && !isa<semantic::SVUniquenessConstraintOp>(parent) &&
              (!isa<semantic::SVElementSelectExpressionOp,
                    semantic::SVForeachConstraintOp>(parent) ||
               getChildren(parent).front() != name.getOperation())) {
            emitError(getSemanticLocation(name))
                << "std::randomize dynamic containers require size(), "
                   "element "
                   "selects, foreach, reductions, or unique in constraints";
            invalid = true;
            return;
          }
          elementReferences.push_back(name);
        });
      if (invalid)
        return true;
      auto isSizeOperand = [&](Operation *operand) {
        return isSizeCall(
            peelValuePreservingConversions(operand, /*nonnegative=*/true));
      };
      auto bound = getBoundedRandomSize(constraintRoots, isSizeOperand,
                                        referencedConstant);
      if (!bound || !sizeCall || *bound > maxRandomContainerShadowElements) {
        emitError(getSemanticLocation(variable))
            << "std::randomize dynamic containers require a hard size() "
               "bound "
               "within the executable shadow limit";
        invalid = true;
        return true;
      }
      uint64_t count = bound->isStrictlyPositive() ? bound->getZExtValue() : 1;
      Type element = TypeSwitch<Type, Type>(semanticTypeAttr.getValue())
                         .Case<semantic::DynArrayType, semantic::QueueType>(
                             [](auto array) { return array.getElementType(); })
                         .Default(Type{});
      if (!element) {
        emitError(getSemanticLocation(variable))
            << "std::randomize dynamic container has no semantic element "
               "type";
        invalid = true;
        return true;
      }
      auto shadow = semantic::RangedUnpackedArrayType::get(
          context, element, 0, static_cast<int64_t>(count) - 1);
      auto shadowType = normalizeSemanticType(shadow, location, call);
      auto shadowWidth = succeeded(shadowType)
                             ? getRandomPropertyWidth(*shadowType)
                             : std::nullopt;
      SmallVector<RandomSubdomain> domains;
      unsigned sizeWidth = builder.getI32Type().getWidth();
      if (!shadowWidth ||
          sizeWidth + uint64_t(*shadowWidth) > UINT32_MAX - totalWidth ||
          failed(collectRandomSubdomains(shadow, 0, domains, location))) {
        emitError(getSemanticLocation(variable))
            << "std::randomize dynamic container has no executable element "
               "domain";
        invalid = true;
        return true;
      }
      unsigned sizeIndex = properties.size();
      randomIndices[symbol->second] = sizeIndex;
      containerElementIndices[sizeIndex] = sizeIndex + 1;
      RandomSubdomain nonnegative;
      nonnegative.offset = sizeWidth - 1;
      nonnegative.width = 1;
      nonnegative.patterns.push_back({APInt(1, 1), APInt(1, 0)});
      properties.push_back(
          {field,
           path,
           reference,
           builder.getI32Type(),
           sizeWidth,
           /*isSigned=*/true,
           {std::move(nonnegative)},
           sim::RandomContainerSizeAttr::get(context, *type, 0, true),
           {}});
      properties.push_back(
          {field,
           path,
           reference,
           *shadowType,
           *shadowWidth,
           isSignedSemanticType(shadow),
           std::move(domains),
           {},
           sim::RandomContainerElementsAttr::get(context, *type, sizeIndex)});
      totalWidth += sizeWidth + uint64_t(*shadowWidth);
      for (Operation *referenceNode : elementReferences) {
        referenceNode->setAttr("semantic_type", TypeAttr::get(shadow));
        containerShadows[referenceNode] = {count, sizeCall};
      }
      shadowedContainers.insert(reference);
      continue;
    }
    std::optional<unsigned> width =
        succeeded(type) ? getRandomPropertyWidth(*type) : std::nullopt;
    if (failed(type) || !width || *width == 0) {
      emitError(getSemanticLocation(variable))
          << "std::randomize variables must have fixed integral bitstreams "
             "or IEEE real types";
      invalid = true;
      return true;
    }
    if (*width > UINT32_MAX - totalWidth) {
      emitError(location)
          << "the executable std::randomize plan exceeds its 32-bit bit "
             "offset space";
      invalid = true;
      return true;
    }
    SmallVector<RandomSubdomain> domains;
    if (failed(collectRandomSubdomains(semanticTypeAttr.getValue(), 0, domains,
                                       getSemanticLocation(variable)))) {
      emitError(getSemanticLocation(variable))
          << "std::randomize variable has an unsupported semantic domain";
      invalid = true;
      return true;
    }
    unsigned index = properties.size();
    randomIndices[symbol->second] = index;
    properties.push_back(
        ScopeProperty{field,
                      path,
                      reference,
                      *type,
                      *width,
                      isSignedSemanticType(semanticTypeAttr.getValue()),
                      std::move(domains),
                      {},
                      {}});
    totalWidth += *width;
  }
  if (properties.size() > 64) {
    emitError(location)
        << "the executable std::randomize property boundary is 64";
    invalid = true;
    return true;
  }

  // A reference to the leading elements of a random dynamic array or queue.
  auto isShadowReference = [&](Operation *value) {
    auto reference = value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto type = value->getAttrOfType<TypeAttr>("semantic_type");
    return reference && type &&
           isa<semantic::RangedUnpackedArrayType>(type.getValue()) &&
           shadowedContainers.contains(reference);
  };
  if (!containerShadows.empty()) {
    if (failed(expandRandomContainerShadows(constraintRoots, containerShadows,
                                            builder))) {
      invalid = true;
      return true;
    }
    if (failed(
            expandStaticRandomForeachConstraints(constraintRoots, builder)) ||
        failed(expandStaticRandomArrayReductions(constraintRoots, builder)) ||
        failed(expandStaticRandomUniquenessConstraints(constraintRoots,
                                                       builder))) {
      invalid = true;
      return true;
    }
    replaceInvalidRandomContainerReads(constraintRoots, isShadowReference,
                                       evaluateConstant, builder);
  }

  SmallVector<uint64_t> propertyWidths, propertyOffsets;
  uint64_t propertyOffset = 0;
  for (const ScopeProperty &property : properties) {
    propertyWidths.push_back(property.width);
    propertyOffsets.push_back(propertyOffset);
    propertyOffset += property.width;
  }
  auto propertyForExpression =
      [&](Operation *expression) -> std::optional<unsigned> {
    auto reference =
        expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (symbol == semanticSymbols.end())
      return std::nullopt;
    auto found = randomIndices.find(symbol->second);
    if (found == randomIndices.end())
      return std::nullopt;
    auto elements = containerElementIndices.find(found->second);
    auto parent = dyn_cast_or_null<semantic::SVCallExpressionOp>(
        expression->getParentOp());
    if (elements != containerElementIndices.end() &&
        !(parent && parent.getIsSystemCall() &&
          parent.getCalleeName() == "size"))
      return elements->second;
    return found->second;
  };
  auto getPath = [&](Operation *expression) {
    return getRandomConstraintPath(expression, propertyWidths,
                                   propertyForExpression);
  };
  if (failed(guardRandomArrayIndices(
          constraintRoots, isShadowReference,
          [&](Operation *node) {
            return propertyForExpression(node).has_value();
          },
          builder))) {
    invalid = true;
    return true;
  }
  bool hasPriorityCalls = false;
  for (Operation *root : constraintRoots)
    root->walk([&](semantic::SVCallExpressionOp call) {
      hasPriorityCalls |= !call.getIsSystemCall();
    });
  for (Operation *root : constraintRoots)
    if (failed(freezeRandomConstraintPriorityInputs(
            root, propertyOffsets, totalWidth, builder, getPath,
            [&](Type type, unsigned ordinal) {
              return getRandomStructureField(type, ordinal);
            },
            hasPriorityCalls))) {
      invalid = true;
      return true;
    }
  auto resolveScopeFunction = [&](semantic::SVCallExpressionOp function)
      -> FailureOr<RandomConstraintCallTarget> {
    auto reference =
        function->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto target =
        symbol == semanticSymbols.end()
            ? semantic::SVSubroutineSymbolOp{}
            : dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second);
    if (function.getIsSystemCall() || !target ||
        target.getSubroutineKind() != semantic::SVSubroutineKind::Function ||
        target.getIsConstructor().value_or(false) ||
        target.getIsBuiltin().value_or(false)) {
      emitError(getSemanticLocation(function))
          << "scope constraints require a SystemVerilog function or a pure DPI "
             "function";
      return failure();
    }
    if (target.getIsDpiImport().value_or(false) &&
        !target.getIsPure().value_or(false)) {
      emitImpureConstraintImport(function, target);
      return failure();
    }
    auto operands = getChildren(function);
    if (callsThroughVirtualInterface(function))
      return resolveConstraintHelperReceiver(function, target, operands[0]);
    bool instanceMethod =
        getOwningClass(target) && !target.getIsStatic().value_or(false);
    if (instanceMethod && function.getHasThisClass() &&
        operands.size() == function.getArgumentCount() + 1)
      return resolveConstraintHelperReceiver(function, target, operands[0]);
    if (instanceMethod || function.getHasThisClass() ||
        operands.size() != function.getArgumentCount()) {
      emitError(getSemanticLocation(function))
          << "scope constraint instance functions require a frozen receiver "
             "plan";
      return failure();
    }
    return RandomConstraintCallTarget{target, {}};
  };
  auto isScopeQuery = [&](semantic::SVCallExpressionOp expression) {
    if (!expression.getIsSystemCall())
      return false;
    StringRef name = expression.getCalleeName();
    if (name == "size") {
      auto operands = getChildren(expression);
      auto property = operands.size() == 1
                          ? propertyForExpression(operands.front())
                          : std::nullopt;
      if (property && properties[*property].containerSize)
        return true;
    }
    // Queries of state, including samples in an expanded function, are
    // evaluated before solving (18.5.11, 18.12, 16.9.3). A random argument
    // would instead need a value from the solver.
    if (isContainerQueryMethod(expression) || isSampledValueFunction(name))
      return !expression
                  ->walk([&](Operation *node) {
                    return propertyForExpression(node) ? WalkResult::interrupt()
                                                       : WalkResult::advance();
                  })
                  .wasInterrupted();
    return isRandomArrayReductionMethod(name) || name == "index";
  };
  if (failed(expandRandomConstraintFunctions(
          constraintRoots, semanticSymbols, builder, randomIndices,
          [&](semantic::SVCallExpressionOp expression) {
            return isScopeQuery(expression) ||
                   (expression.getIsSystemCall() &&
                    isRandomConstraintSystemFunction(
                        expression.getCalleeName()));
          },
          resolveScopeFunction, warnedDistributionItems))) {
    invalid = true;
    return true;
  }

  for (Operation *root : constraintRoots) {
    if (!isa<semantic::SVConstraintListOp>(root)) {
      emitError(getSemanticLocation(root))
          << "std::randomize has malformed inline constraint metadata";
      invalid = true;
      return true;
    }
    root->walk([&](Operation *nested) {
      auto function = dyn_cast<semantic::SVCallExpressionOp>(nested);
      if (function && isScopeQuery(function))
        return;
      // The clock and omitted arguments specify the history (16.9.3).
      // They are not expressions to evaluate in the constraint program.
      if (isa<semantic::SVEmptyArgumentExpressionOp,
              semantic::SVClockingEventExpressionOp,
              semantic::SVSignalEventControlOp>(nested))
        if (auto call = nested->getParentOfType<semantic::SVCallExpressionOp>();
            call && call.getIsSystemCall() &&
            isSampledValueFunction(call.getCalleeName()))
          return;
      if (function &&
          !sim::has<sim::metadata::RandomNativeFunction>(function) &&
          !(function.getIsSystemCall() &&
            isRandomConstraintSystemFunction(function.getCalleeName()))) {
        emitError(getSemanticLocation(nested))
            << "unsupported system function in std::randomize constraint";
        invalid = true;
        return;
      }
      if (isa<semantic::SVExpressionConstraintOp>(nested))
        return;
      if (auto solve = dyn_cast<semantic::SVSolveBeforeConstraintOp>(nested)) {
        auto solveCount = solve->getAttrOfType<IntegerAttr>("solve_count");
        auto afterCount = solve->getAttrOfType<IntegerAttr>("after_count");
        SmallVector<Operation *> operands = getChildren(solve);
        if (!solveCount || !afterCount || solveCount.getValue().isNegative() ||
            afterCount.getValue().isNegative() ||
            solveCount.getValue().getActiveBits() > 64 ||
            afterCount.getValue().getActiveBits() > 64 ||
            solveCount.getValue().getZExtValue() > operands.size() ||
            afterCount.getValue().getZExtValue() !=
                operands.size() - solveCount.getValue().getZExtValue()) {
          emitError(getSemanticLocation(solve))
              << "std::randomize solve-before metadata is malformed";
          invalid = true;
          return;
        }
        return;
      }
      if (isa<semantic::SVConstraintListOp, semantic::SVImplicationConstraintOp,
              semantic::SVConditionalConstraintOp,
              semantic::SVUniquenessConstraintOp,
              semantic::SVDisableSoftConstraintOp,
              semantic::SVForeachConstraintOp>(nested))
        return;
      if (nested->hasTrait<OpTrait::SemanticDeclarativeNode>() &&
          !isa<semantic::SVExpressionConstraintOp>(nested)) {
        emitError(getSemanticLocation(nested))
            << "constraint form is outside the executable hard-expression "
               "boundary: "
            << nested->getName();
        invalid = true;
        return;
      }
      if (nested->hasTrait<OpTrait::SemanticASTNode>() &&
          !isSupportedRandomConstraintExpression(nested)) {
        emitError(getSemanticLocation(nested))
            << "constraint expression is outside the total side-effect-free "
               "executable boundary: "
            << nested->getName();
        invalid = true;
      }
    });
  }
  if (invalid)
    return true;

  for (Operation *root : constraintRoots) {
    root->walk([&](Operation *nested) {
      auto reference =
          nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      if (!reference)
        return;
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      auto random = propertyForExpression(nested);
      if (random && !sim::has<sim::metadata::RandomFunctionState>(nested)) {
        // Bind the scalar size() result. The receiver keeps its container
        // type.
        Operation *target =
            properties[*random].containerSize ? nested->getParentOp() : nested;
        sim::set<sim::metadata::RandomVariable>(
            target, builder.getI32IntegerAttr(*random));
        return;
      }
      if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
              semantic::SVSpecparamSymbolOp>(symbol->second))
        copyConstantSymbolValue(nested, symbol->second);
    });
    root->walk([&](Operation *nested) {
      if (!isa<semantic::SVMemberAccessExpressionOp,
               semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp>(nested))
        return;
      auto path = getPath(nested);
      if (failed(path)) {
        invalid = true;
        return;
      }
      if (*path && (**path).precise && !(**path).isState)
        sim::set<sim::metadata::RandomVariableBitOffset>(
            nested, builder.getI64IntegerAttr(
                        propertyOffsets[(**path).property] + (**path).offset));
    });
  }

  SmallVector<Attribute> propertyAttrs;
  propertyAttrs.reserve(properties.size());
  for (auto [index, property] : llvm::enumerate(properties))
    propertyAttrs.push_back(sim::RandomPropertyAttr::get(
        context, property.field, property.field ? StringAttr{} : property.path,
        property.field ? SymbolRefAttr{} : property.symbol, property.type,
        property.width, index, property.isSigned, /*isRandC=*/false,
        /*modeStorage=*/std::nullopt, property.containerSize, /*nested=*/{},
        /*member=*/{}, /*elementModeField=*/{},
        /*elementModeStorage=*/std::nullopt, /*elementWidth=*/std::nullopt,
        /*cycle=*/{}, randomDomains(property.domains),
        property.containerElements));

  sim::mark<sim::metadata::Randomize>(call);
  sim::mark<sim::metadata::RandomizeScope>(call);
  sim::mark<sim::metadata::RandomizeExplicitProperties>(call);
  if (properties.empty())
    sim::mark<sim::metadata::RandomizeCheckerOnly>(call);
  sim::set<sim::metadata::RandomProperties>(
      call, builder.getArrayAttr(propertyAttrs));
  sim::set<sim::metadata::RandomContainerProperties>(call,
                                                     builder.getArrayAttr({}));
  sim::set<sim::metadata::RandomNestedConstraintModes>(
      call, builder.getArrayAttr({}));
  sim::set<sim::metadata::RandomNestedHooks>(call, builder.getArrayAttr({}));
  sim::set<sim::metadata::RandomRecursiveAliasGuards>(call,
                                                      builder.getArrayAttr({}));
  sim::set<sim::metadata::RandomTotalWidth>(
      call, builder.getI64IntegerAttr(totalWidth));
  sim::set<sim::metadata::RandomConstraintCount>(call,
                                                 builder.getI32IntegerAttr(0));
  sim::set<sim::metadata::ConstraintModeStaticStorages>(
      call, builder.getDenseI64ArrayAttr({}));

  for (Operation *argument : argumentNodes)
    argument->erase();
  call->setAttr("argument_count", builder.getI64IntegerAttr(0));
  call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({}));
  return true;
}

LogicalResult DesignPreparation::countArrayAlternatives(ArrayAttr path,
                                                        uint64_t alternatives,
                                                        Location location) {
  uint64_t total = randomizeAlternativeCount + alternatives - 1;
  bool inArray =
      path && llvm::any_of(path, llvm::IsaPred<sim::RandomArrayElementAttr>);
  if (inArray)
    if (auto element =
            dyn_cast<sim::RandomArrayElementAttr>(path.getValue().back())) {
      // The elements that follow in the array dispatch in the same way.
      uint64_t extent = 1, index = 0;
      Type type = element.getType();
      for (int64_t ordinal : element.getOrdinals().asArrayRef()) {
        uint64_t count = sim::getAggregateNumElements(type);
        index = index * count + ordinal;
        extent *= count;
        type = sim::getAggregateElementType(type, 0);
      }
      total = 1;
      for (; index != extent && total <= maxArrayAlternatives; ++index)
        total *= alternatives;
      total += randomizeAlternativeCount - 1;
    }
  if (inArray && total > maxArrayAlternatives) {
    if (!randomizeAlternativesRefused)
      emitError(location) << "randomize() of an array of random objects needs "
                             "a plan for each combination of the classes of "
                             "its elements, which are more than "
                          << maxArrayAlternatives << " here";
    randomizeAlternativesRefused = true;
    return failure();
  }
  randomizeAlternativeCount += alternatives - 1;
  return success();
}

// Freeze object randomization into each call before its semantic class and
// constraint declarations are erased. The unit-lowering pass is isolated,
// so the cloned constraint expressions and this compact field inventory are
// its complete compiler-owned randomization plan.
bool DesignPreparation::freezeRandomizeContract(
    semantic::SVCallExpressionOp call) {
  if (!call.getIsSystemCall() || call.getCalleeName() != "randomize")
    return false;
  if (sim::has<sim::metadata::Randomize>(call) ||
      sim::has<sim::metadata::RandomizeDispatch>(call) ||
      sim::has<sim::metadata::RandomizeNestedDispatch>(call))
    return true;
  SmallVector<Operation *> callChildren = getChildren(call);
  uint64_t argumentCount = call.getArgumentCount();
  bool hasInlineConstraints = call.getHasInlineConstraints();
  if (argumentCount == 0 && call->hasAttr("talos.implicit_this_randomize")) {
    // randomize() inside a class method is this.randomize(). Make the
    // receiver explicit, as slang does for a written `this`.
    Operation *receiver = createEnclosingThis(call);
    if (!receiver)
      return true;
    call->getRegion(0).front().push_back(receiver);
    call->removeAttr("talos.implicit_this_randomize");
    call->setAttr("argument_count", builder.getI64IntegerAttr(1));
    call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
    callChildren = getChildren(call);
    argumentCount = 1;
  }
  if (argumentCount == 0)
    return freezeScopeRandomizeContract(call, std::move(callChildren));
  if (argumentCount > callChildren.size()) {
    emitError(getSemanticLocation(call))
        << "randomize call has malformed argument metadata";
    invalid = true;
    return true;
  }
  unsigned receiverIndex =
      static_cast<unsigned>(callChildren.size() - argumentCount);
  // Slang represents every std::randomize variable argument as an
  // assignment-expression wrapper, whereas an object method call starts
  // with the synthesized class-handle receiver. Check the syntax shape
  // before the semantic type so std::randomize(class_handle_variable) is
  // never mistaken for class_handle_variable.randomize().
  if (isa<semantic::SVAssignmentExpressionOp>(callChildren[receiverIndex]))
    return freezeScopeRandomizeContract(call, std::move(callChildren));
  bool frozenChecker = sim::has<sim::metadata::RandomizeCheckerOnly>(call);
  bool checkerOnly =
      frozenChecker || (argumentCount == 2 &&
                        isa<semantic::SVNullLiteralOp>(callChildren.back()));
  bool explicitPropertyList = argumentCount > 1 && !checkerOnly;
  llvm::SmallPtrSet<Operation *, 8> explicitProperties;
  SmallVector<Operation *> explicitPropertyArguments;
  SmallVector<semantic::SVClassPropertySymbolOp> explicitPropertySymbols;
  auto receiverTypeAttr =
      callChildren[receiverIndex]->getAttrOfType<TypeAttr>("semantic_type");
  auto receiverType =
      receiverTypeAttr
          ? dyn_cast<semantic::ClassHandleType>(receiverTypeAttr.getValue())
          : semantic::ClassHandleType{};
  if (!receiverType) {
    return freezeScopeRandomizeContract(call, std::move(callChildren));
  }
  if (checkerOnly)
    sim::mark<sim::metadata::RandomizeCheckerOnly>(call);
  if (explicitPropertyList) {
    for (uint64_t index = 1; index != argumentCount; ++index) {
      Operation *argument = callChildren[receiverIndex + index];
      if (!isa<semantic::SVNamedValueExpressionOp>(argument)) {
        emitError(getSemanticLocation(argument))
            << "randomize property argument must be a class property name";
        invalid = true;
        return true;
      }
      auto reference =
          argument->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      auto property =
          symbol != semanticSymbols.end()
              ? dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second)
              : semantic::SVClassPropertySymbolOp{};
      if (!property) {
        emitError(getSemanticLocation(argument))
            << "randomize property argument does not resolve to a class "
               "property";
        invalid = true;
        return true;
      }
      explicitProperties.insert(property);
      explicitPropertyArguments.push_back(argument);
      explicitPropertySymbols.push_back(property);
    }
    sim::mark<sim::metadata::RandomizeExplicitProperties>(call);
  }

  auto foundClass =
      semanticClasses.find(receiverType.getClassName().getLeafReference());
  if (auto plannedClass = sim::get<sim::metadata::RandomizePlanClass>(call)) {
    foundClass = semanticClasses.end();
    for (semantic::SVClassTypeOp candidate : classSources)
      if (classSymbols.lookup(candidate).getValue() ==
          plannedClass.getValue()) {
        foundClass = semanticClasses.find(
            cast<semantic::ClassHandleType>(candidate.getSemanticType())
                .getClassName()
                .getLeafReference());
        break;
      }
  }
  if (foundClass == semanticClasses.end()) {
    emitError(getSemanticLocation(call))
        << "randomize receiver class does not resolve";
    invalid = true;
    return true;
  }
  if (explicitPropertyList) {
    SmallVector<semantic::SVClassTypeOp> receiverHierarchy;
    if (failed(collectClassHierarchy(foundClass->second, receiverHierarchy,
                                     "randomize property selection"))) {
      invalid = true;
      return true;
    }
    llvm::SmallPtrSet<Operation *, 8> receiverClasses;
    for (semantic::SVClassTypeOp classType : receiverHierarchy)
      receiverClasses.insert(classType);
    for (auto [argument, property] :
         llvm::zip_equal(explicitPropertyArguments, explicitPropertySymbols)) {
      auto owner = property->getParentOfType<semantic::SVClassTypeOp>();
      if (!owner || !receiverClasses.contains(owner)) {
        emitError(getSemanticLocation(argument))
            << "randomize property argument does not belong to the "
               "receiver class hierarchy";
        invalid = true;
        return true;
      }
    }
  }

  // A randomize call uses the dynamic object's complete property and
  // constraint set even though randomize itself is a builtin.
  if (!sim::has<sim::metadata::RandomizePlanClass>(call)) {
    FailureOr<SmallVector<CompatibleConcreteClass>> dynamicPlans =
        getCompatibleConcreteClasses(foundClass->second,
                                     "randomization dispatch");
    if (failed(dynamicPlans)) {
      invalid = true;
      return true;
    }
    llvm::sort(*dynamicPlans, [&](const CompatibleConcreteClass &lhs,
                                  const CompatibleConcreteClass &rhs) {
      if (lhs.depth != rhs.depth)
        return lhs.depth > rhs.depth;
      return classSymbols.lookup(lhs.classType).getValue() <
             classSymbols.lookup(rhs.classType).getValue();
    });
    randomizeAlternativeCount = dynamicPlans->size();
    randomizeAlternativesRefused = false;
    {
      SmallVector<semantic::SVCallExpressionOp> alternatives;
      alternatives.reserve(dynamicPlans->size());
      // Clone every raw call before inserting any clone into the source call;
      // otherwise later clones would recursively contain earlier plans.
      for (const CompatibleConcreteClass &plan : *dynamicPlans) {
        auto alternative = cast<semantic::SVCallExpressionOp>(call->clone());
        if (checkerOnly) {
          SmallVector<Operation *> alternativeChildren =
              getChildren(alternative);
          if (!frozenChecker &&
              (alternativeChildren.empty() ||
               !isa<semantic::SVNullLiteralOp>(alternativeChildren.back()))) {
            emitError(getSemanticLocation(call))
                << "randomize(null) has malformed checker metadata";
            invalid = true;
            return true;
          }
          if (!frozenChecker) {
            alternativeChildren.back()->erase();
            alternative->setAttr("argument_count",
                                 builder.getI64IntegerAttr(1));
            alternative->setAttr("defaulted_arguments",
                                 builder.getDenseI64ArrayAttr({0}));
          }
        }
        sim::set<sim::metadata::RandomizePlanClass>(
            alternative,
            FlatSymbolRefAttr::get(
                context, classSymbols.lookup(plan.classType).getValue()));
        alternatives.push_back(alternative);
      }
      OpBuilder alternativeBuilder =
          OpBuilder::atBlockEnd(&call->getRegion(0).front());
      for (semantic::SVCallExpressionOp alternative : alternatives) {
        alternativeBuilder.insert(alternative);
        freezeRandomizeContract(alternative);
      }
      sim::mark<sim::metadata::RandomizeDispatch>(call);
      sim::set<sim::metadata::RandomReceiverIndex>(
          call, builder.getI32IntegerAttr(receiverIndex));
      if (explicitPropertyList) {
        for (Operation *argument : explicitPropertyArguments)
          argument->erase();
        call->setAttr("argument_count", builder.getI64IntegerAttr(1));
        call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
      }
      return true;
    }
  }

  SmallVector<semantic::SVClassTypeOp> hierarchy;
  if (failed(collectClassHierarchy(foundClass->second, hierarchy,
                                   "randomization"))) {
    invalid = true;
    return true;
  }

  struct RandomObjectPathElement {
    RandomObjectSlot slot;
    Type concreteType;
    Type storageType;
    unsigned modeIndex;
    semantic::SVClassPropertySymbolOp source = {};
  };
  struct RandomProperty {
    Operation *source;
    FlatSymbolRefAttr field;
    StringAttr referencePath;
    Type type;
    uint64_t width;
    unsigned modeIndex;
    bool isContainerSize;
    Type containerType;
    uint64_t sizeConstraintMask;
    bool hasUnconditionalSizeConstraint;
    RandomObjectSlot nestedObjectSlot;
    Type nestedObjectType;
    Type nestedObjectStorageType;
    unsigned nestedModeIndex;
    bool isSigned;
    bool isRandC;
    FlatSymbolRefAttr randcKeyField;
    FlatSymbolRefAttr randcPositionField;
    StringAttr randcKeyPath;
    StringAttr randcPositionPath;
    IntegerAttr randomModeStorage;
    SmallVector<RandomSubdomain> domains;
    SmallVector<RandomObjectPathElement> nestedObjectPath{};
    DenseI64ArrayAttr storagePath{};
    Type storageType{};
    uint64_t parentModeMask = 0;
    sim::RandomStructMemberAttr structMember{};
    uint64_t staticModeMask = UINT64_MAX;
    /// The size property whose container's leading elements this is.
    std::optional<unsigned> containerElementsOf{};
  };
  struct ClassElementSource {
    semantic::SVClassPropertySymbolOp source;
    Type type;
    unsigned modeIndex;
    SmallVector<semantic::SVClassTypeOp> lineage;
  };
  struct RandomContainerProperty {
    Operation *source;
    FlatSymbolRefAttr field;
    Type type;
    Type elementType;
    unsigned elementWidth;
    unsigned modeIndex;
    RandomObjectSlot nestedObjectSlot{};
    Type nestedObjectType{};
    Type nestedObjectStorageType{};
    unsigned nestedModeIndex{};
    SmallVector<RandomObjectPathElement> nestedObjectPath{};
    bool inertClassHandles{};
    std::optional<ClassElementSource> classElement;
  };
  struct NestedObjectPlan {
    Operation *source;
    RandomObjectSlot slot;
    Type concreteType;
    Type storageType;
    SmallVector<semantic::SVClassTypeOp> hierarchy;
    SmallVector<EffectiveConstraintGroup> constraintGroups;
    SmallVector<unsigned> globalConstraintIndices;
    unsigned outerModeIndex;
    semantic::SVSubroutineSymbolOp preHook;
    semantic::SVSubroutineSymbolOp postHook;
    SmallVector<RandomObjectPathElement> nestedObjectPath;
    semantic::SVClassPropertySymbolOp rootProperty = {};
  };
  struct RecursiveAliasGuard {
    RandomObjectSlot slot;
    Type concreteType;
    Type storageType;
    unsigned outerModeIndex;
    SmallVector<RandomObjectPathElement> path;
    unsigned aliasDepth;
    /// Whether a constraint reads the variables of the ancestor in place of
    /// those of the object at `path`.
    bool readsAncestor = false;
  };
  auto objectStep = [&](const RandomObjectPathElement &element) {
    return sim::RandomObjectStepAttr::get(
        context, element.slot.field,
        cast<sim::ClassHandleType>(element.storageType),
        cast<sim::ClassHandleType>(element.concreteType), element.modeIndex,
        element.slot.element);
  };
  auto nestedObject = [&](const RandomObjectSlot &slot, Type concreteType,
                          Type storageType, unsigned outerModeIndex,
                          ArrayRef<RandomObjectPathElement> path) {
    ArrayAttr steps;
    if (!path.empty())
      steps = builder.getArrayAttr(llvm::map_to_vector(
          path, [&](const RandomObjectPathElement &element) -> Attribute {
            return objectStep(element);
          }));
    return sim::RandomNestedObjectAttr::get(
        context, slot.field, cast<sim::ClassHandleType>(concreteType),
        cast<sim::ClassHandleType>(storageType), outerModeIndex, steps,
        slot.element);
  };
  // IEEE 1800-2023 18.4: every element of a rand dynamic array, queue, or
  // associative array is randomized; an associative array keeps its keys.
  auto randomContainerElementType = [](Type type) -> Type {
    return TypeSwitch<Type, Type>(type)
        .Case<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
            [](auto container) { return container.getElementType(); })
        .Default(Type{});
  };
  SmallVector<RandomProperty, 0> properties;
  SmallVector<RandomContainerProperty> containerProperties;
  SmallVector<NestedObjectPlan, 0> nestedObjectPlans;
  SmallVector<RecursiveAliasGuard, 0> recursiveAliasGuards;
  llvm::SmallPtrSet<Operation *, 4> objectArrays;
  SmallVector<Operation *> constraintRoots;
  SmallVector<EffectiveConstraintGroup> constraintGroups;
  semantic::SVSubroutineSymbolOp preRandomizeHook;
  semantic::SVSubroutineSymbolOp postRandomizeHook;
  auto hasConcreteClassCandidate =
      [&](semantic::ClassHandleType handleType) -> FailureOr<bool> {
    auto declaredClass =
        semanticClasses.find(handleType.getClassName().getLeafReference());
    if (declaredClass == semanticClasses.end())
      return failure();
    FailureOr<SmallVector<CompatibleConcreteClass>> candidates =
        getCompatibleConcreteClasses(declaredClass->second,
                                     "class-handle container analysis");
    if (failed(candidates))
      return failure();
    return !candidates->empty();
  };
  auto isInertClassHandleContainer =
      [&](Type semanticContainerType,
          Type loweredElementType) -> FailureOr<bool> {
    if (!isa<sim::ClassHandleType>(loweredElementType))
      return false;
    Type semanticElementType;
    if (auto array = dyn_cast<semantic::DynArrayType>(semanticContainerType))
      semanticElementType = array.getElementType();
    else if (auto queue = dyn_cast<semantic::QueueType>(semanticContainerType))
      semanticElementType = queue.getElementType();
    else if (auto associative =
                 dyn_cast<semantic::AssocArrayType>(semanticContainerType))
      semanticElementType = associative.getElementType();
    auto elementHandle =
        dyn_cast_or_null<semantic::ClassHandleType>(semanticElementType);
    if (!elementHandle)
      return failure();
    FailureOr<bool> hasCandidate = hasConcreteClassCandidate(elementHandle);
    if (failed(hasCandidate))
      return failure();
    return !*hasCandidate;
  };
  auto getClassElementSource =
      [&](Type type) -> std::optional<ClassElementSource> {
    auto handle = dyn_cast<sim::ClassHandleType>(type);
    if (!handle)
      return std::nullopt;
    semantic::SVClassTypeOp declared;
    for (auto candidate : classes.sources)
      if (classes.symbols.lookup(candidate) ==
          handle.getClassName().getLeafReference()) {
        declared = candidate;
        break;
      }
    if (!declared)
      return std::nullopt;
    auto concrete =
        getCompatibleConcreteClasses(declared, "class element planning");
    if (failed(concrete) || concrete->size() != 1 ||
        concrete->front().classType != declared)
      return std::nullopt;
    SmallVector<semantic::SVClassTypeOp> lineage;
    if (failed(
            collectClassHierarchy(declared, lineage, "class element planning")))
      return std::nullopt;
    std::optional<ClassElementSource> result;
    for (auto owner : lineage)
      for (Operation *member : getChildren(owner)) {
        if (auto method = getClassMethod(member);
            method && method.getIsPrePostRandomize().value_or(false) &&
            !method.getIsBuiltin().value_or(false))
          return std::nullopt;
        auto leaf = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
        if (!leaf || leaf.getRandMode() == semantic::SVRandMode::None)
          continue;
        if (result ||
            leaf.getLifetime() == semantic::SVVariableLifetime::Static ||
            leaf.getRandMode() != semantic::SVRandMode::Rand)
          return std::nullopt;
        auto normalized = queryNormalizedSemanticType(leaf);
        if (failed(normalized) || !sim::getPackedWidth(*normalized) ||
            !classFieldSymbols.contains(leaf))
          return std::nullopt;
        result = ClassElementSource{leaf, *normalized, 0, lineage};
      }
    return result;
  };
  // The class of the handles that a property holds, itself or in an array.
  auto getRandomObjectClass = [](semantic::SVClassPropertySymbolOp property) {
    Type type = property.getSemanticType().value_or(Type{});
    while (type && !isa<semantic::ClassHandleType>(type))
      type = TypeSwitch<Type, Type>(type)
                 .Case<semantic::RangedUnpackedArrayType,
                       semantic::UnpackedArrayType>(
                     [](auto array) { return array.getElementType(); })
                 .Default(Type{});
    return cast_if_present<semantic::ClassHandleType>(type);
  };
  // The objects that a property of type `type` holds. The plan compares each
  // object with every other one, so that arrays of them are bounded.
  uint64_t arrayObjects = 0;
  auto getObjectSlots =
      [&](semantic::SVClassPropertySymbolOp property,
          Type type) -> FailureOr<SmallVector<RandomObjectSlot>> {
    constexpr uint64_t maxArrayObjects = 64;
    uint64_t count = 1;
    Type element = type;
    while (auto array = dyn_cast<sim::UnpackedArrayType>(element)) {
      count = llvm::SaturatingMultiply<uint64_t>(
          count, sim::getAggregateNumElements(array));
      element = array.getElementType();
    }
    if (element != type && isa<sim::ClassHandleType>(element)) {
      arrayObjects = llvm::SaturatingAdd(arrayObjects, count);
      if (arrayObjects > maxArrayObjects) {
        emitError(getSemanticLocation(property))
            << "randomize() supports at most " << maxArrayObjects
            << " random objects in arrays, but this array makes them "
            << arrayObjects;
        return failure();
      }
    }
    return getRandomObjectSlots(classFieldSymbols.lookup(property), type);
  };
  // What an enclosing dispatch selected for the object at `path`, or for the
  // one in the receiver's `field` without a path.
  auto findNestedSelection =
      [&](FlatSymbolRefAttr field,
          ArrayAttr path) -> sim::RandomNestedSelectionAttr {
    if (auto plans = sim::get<sim::metadata::RandomizeNestedPlans>(call))
      for (auto selected : plans.getAsRange<sim::RandomNestedSelectionAttr>())
        if (selected.getPath() == path &&
            (path || selected.getField() == field))
          return selected;
    return {};
  };
  auto dispatchStep = [&](const RandomObjectSlot &slot, Type storage,
                          Type concrete) -> Attribute {
    return sim::RandomObjectStepAttr::get(
        context, slot.field, cast<sim::ClassHandleType>(storage),
        cast_if_present<sim::ClassHandleType>(concrete), std::nullopt,
        slot.element);
  };
  // Dispatch on the dynamic class of one contained object: one alternative of
  // the call per class in `candidates`, and one for null and every other class.
  auto dispatchNestedObject =
      [&](FlatSymbolRefAttr field, Type storageType, ArrayAttr selectionPath,
          ArrayAttr dispatchPath,
          SmallVector<semantic::SVClassTypeOp> candidates,
          Location objectLocation) -> LogicalResult {
    if (failed(countArrayAlternatives(selectionPath, candidates.size() + 1,
                                      objectLocation)))
      return failure();
    llvm::DenseMap<Operation *, size_t> depths;
    for (semantic::SVClassTypeOp candidate : candidates) {
      SmallVector<semantic::SVClassTypeOp> candidateHierarchy;
      if (failed(collectClassHierarchy(candidate, candidateHierarchy,
                                       "nested object randomization "
                                       "dispatch")))
        return failure();
      depths[candidate] = candidateHierarchy.size();
    }
    llvm::sort(candidates,
               [&](semantic::SVClassTypeOp lhs, semantic::SVClassTypeOp rhs) {
                 if (depths.at(lhs) != depths.at(rhs))
                   return depths.at(lhs) > depths.at(rhs);
                 return classSymbols.lookup(lhs).getValue() <
                        classSymbols.lookup(rhs).getValue();
               });
    SmallVector<semantic::SVCallExpressionOp> alternatives;
    SmallVector<Attribute> others;
    auto addAlternative = [&](FlatSymbolRefAttr dynamicClass) {
      auto alternative = cast<semantic::SVCallExpressionOp>(call->clone());
      SmallVector<Attribute> selections;
      if (auto existing =
              sim::get<sim::metadata::RandomizeNestedPlans>(alternative))
        llvm::append_range(selections, existing);
      selections.push_back(sim::RandomNestedSelectionAttr::get(
          context, field, selectionPath, dynamicClass,
          others.empty() ? ArrayAttr{} : builder.getArrayAttr(others),
          dispatchPath));
      sim::set<sim::metadata::RandomizeNestedPlans>(
          alternative, builder.getArrayAttr(selections));
      alternatives.push_back(alternative);
    };
    for (semantic::SVClassTypeOp candidate : candidates) {
      auto dynamicClass = FlatSymbolRefAttr::get(
          context, classSymbols.lookup(candidate).getValue());
      addAlternative(dynamicClass);
      others.push_back(dynamicClass);
    }
    addAlternative({});
    OpBuilder alternativeBuilder =
        OpBuilder::atBlockEnd(&call->getRegion(0).front());
    for (semantic::SVCallExpressionOp alternative : alternatives) {
      alternativeBuilder.insert(alternative);
      freezeRandomizeContract(alternative);
    }
    // pre_randomize() of the receiver may assign the handles, so it runs before
    // the first dispatch looks at their classes (18.6.2).
    if (!sim::has<sim::metadata::RandomizeNestedPlans>(call))
      for (semantic::SVCallExpressionOp alternative : alternatives)
        for (semantic::SVCallExpressionOp plan : getRandomizePlans(alternative))
          if (auto hook = sim::get<sim::metadata::RandomPreHook>(plan)) {
            sim::set<sim::metadata::RandomPreHook>(call, hook);
            sim::remove<sim::metadata::RandomPreHook>(plan);
          }
    sim::mark<sim::metadata::RandomizeNestedDispatch>(call);
    sim::set<sim::metadata::RandomizeNestedDispatchField>(call, field);
    sim::set<sim::metadata::RandomizeNestedDispatchStorageType>(
        call, TypeAttr::get(storageType));
    if (selectionPath) {
      sim::set<sim::metadata::RandomizeNestedDispatchPath>(call, dispatchPath);
      sim::set<sim::metadata::RandomizeNestedDispatchSelectionPath>(
          call, selectionPath);
    }
    sim::set<sim::metadata::RandomReceiverIndex>(
        call, builder.getI32IntegerAttr(receiverIndex));
    if (explicitPropertyList) {
      for (Operation *argument : explicitPropertyArguments)
        argument->erase();
      call->setAttr("argument_count", builder.getI64IntegerAttr(1));
      call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
    }
    return success();
  };
  // A name in an inline constraint that is no member of the randomized object,
  // or that local:: qualifies, belongs to the scope of the randomize() call
  // (IEEE 1800-2023 18.7, 18.7.1). A method that such a name selects is one of
  // the object whose method makes the call.
  if (hasInlineConstraints)
    for (auto [index, child] : llvm::enumerate(callChildren))
      if (index != receiverIndex && isa<semantic::SVConstraintListOp>(child) &&
          failed(
              bindCallerNames(child, hierarchy, callChildren[receiverIndex]))) {
        invalid = true;
        return true;
      }
  if (hasInlineConstraints)
    for (auto [index, child] : llvm::enumerate(callChildren))
      if (index != receiverIndex && isa<semantic::SVConstraintListOp>(child))
        constraintRoots.push_back(child);
  unsigned randomPropertyIndex = 0;
  for (semantic::SVClassTypeOp classType : hierarchy) {
    for (Operation *member : getChildren(classType)) {
      if (semantic::SVSubroutineSymbolOp method = getClassMethod(member);
          method && method.getIsPrePostRandomize().value_or(false) &&
          !method.getIsBuiltin().value_or(false)) {
        StringRef name = method.getName().value_or("");
        std::optional<Type> methodType = method.getSemanticType();
        auto subroutineType =
            methodType ? dyn_cast<semantic::SubroutineType>(*methodType)
                       : semantic::SubroutineType{};
        auto signature =
            subroutineType
                ? dyn_cast<FunctionType>(subroutineType.getSignature())
                : FunctionType{};
        if (method.getIsStatic().value_or(false) ||
            method.getSubroutineKind() !=
                semantic::SVSubroutineKind::Function ||
            !signature || signature.getNumInputs() != 0 ||
            signature.getNumResults() != 1 ||
            !isa<semantic::VoidType>(signature.getResult(0))) {
          emitError(getSemanticLocation(method))
              << "randomization hooks must be void instance functions "
                 "without arguments";
          invalid = true;
        } else if (name == "pre_randomize") {
          preRandomizeHook = method;
        } else if (name == "post_randomize") {
          postRandomizeHook = method;
        } else {
          emitError(getSemanticLocation(method))
              << "unknown randomization lifecycle hook " << name;
          invalid = true;
        }
        continue;
      }
      if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member)) {
        unsigned modeIndex = randomPropertyIndex;
        auto structMembers =
            sim::get<sim::metadata::RandomStructMembers>(property);
        if (property.getRandMode() != semantic::SVRandMode::None) {
          ++randomPropertyIndex;
          if (structMembers)
            randomPropertyIndex += structMembers.size();
        }
        bool isStatic =
            property.getLifetime() == semantic::SVVariableLifetime::Static;
        if (explicitPropertyList
                ? !explicitProperties.contains(property)
                : property.getRandMode() == semantic::SVRandMode::None)
          continue;
        FailureOr<Type> type = getNormalizedSemanticType(property);
        if (failed(type)) {
          invalid = true;
          continue;
        }
        FlatSymbolRefAttr field;
        StringAttr referencePath;
        if (isStatic) {
          StringRef path = getHierarchyName(property);
          auto descriptor = descriptors.find(path);
          if (path.empty() || descriptor == descriptors.end() ||
              descriptor->second.kind != DescriptorInfo::Kind::Storage) {
            emitError(getSemanticLocation(property))
                << "static random property has no class-wide storage "
                   "descriptor";
            invalid = true;
            continue;
          }
          referencePath = builder.getStringAttr(path);
        } else {
          field = classFieldSymbols.lookup(property);
        }
        if (structMembers) {
          if (modeIndex >= 64 || structMembers.size() >= 64) {
            emitError(getSemanticLocation(property))
                << "random structure members exceed the 64-bit rand_mode "
                   "inventory";
            invalid = true;
            continue;
          }
          IntegerAttr modeStorage;
          if (isStatic && property.getRandMode() != semantic::SVRandMode::None)
            modeStorage =
                sim::get<sim::metadata::StaticRandomModeStorage>(property);
          for (auto [index, member] : llvm::enumerate(
                   structMembers.getAsRange<sim::RandomStructMemberAttr>())) {
            Type memberType = member.getType();
            Type semanticType = member.getSemanticType();
            Type containerType =
                isa<sim::DynamicArrayType, sim::QueueType>(memberType)
                    ? memberType
                    : Type{};
            bool randc = member.getIsRandC();
            if (containerType && !randc) {
              memberType = builder.getI32Type();
              semanticType =
                  semantic::IntegralType::get(context, 32, true, false, 31, 0,
                                              semantic::SVIntegralFlavor::Int);
            }
            auto width = getRandomPropertyWidth(memberType);
            auto cyclicWidth = sim::getPackedWidth(memberType);
            if (auto layout = getFixedRandomArrayLayout(memberType))
              cyclicWidth = layout->elementWidth;
            unsigned memberMode = member.getModeIndex();
            if (!width || *width == 0 || memberMode >= 64 ||
                (randc && (!cyclicWidth || *cyclicWidth > 32))) {
              emitError(getSemanticLocation(property))
                  << "random structure members currently require fixed "
                     "integral values, IEEE real values or integral "
                     "arrays; randc members require "
                     "integral leaves no wider than 32 bits";
              invalid = true;
              continue;
            }
            SmallVector<RandomSubdomain> domains;
            if (containerType) {
              RandomSubdomain nonnegative;
              nonnegative.offset = 31;
              nonnegative.width = 1;
              nonnegative.patterns.push_back({APInt(1, 1), APInt(1, 0)});
              domains.push_back(std::move(nonnegative));
            } else if (failed(collectRandomSubdomains(
                           semanticType, 0, domains,
                           getSemanticLocation(property)))) {
              invalid = true;
              continue;
            }
            // A member's randc state is class fields for instance properties
            // and storage paths for static ones.
            sim::RandomCycleStateAttr cycle = member.getCycle();
            bool instanceCycle = cycle && cycle.isInstanceState();
            auto key = instanceCycle ? cast<FlatSymbolRefAttr>(cycle.getKey())
                                     : FlatSymbolRefAttr{};
            auto position = instanceCycle
                                ? cast<FlatSymbolRefAttr>(cycle.getPosition())
                                : FlatSymbolRefAttr{};
            auto keyPath = cycle && !instanceCycle
                               ? cast<StringAttr>(cycle.getKey())
                               : StringAttr{};
            auto positionPath = cycle && !instanceCycle
                                    ? cast<StringAttr>(cycle.getPosition())
                                    : StringAttr{};
            properties.push_back(
                {property,
                 field,
                 referencePath,
                 memberType,
                 *width,
                 memberMode,
                 static_cast<bool>(containerType),
                 containerType,
                 0,
                 false,
                 {},
                 {},
                 {},
                 0,
                 isSignedSemanticType(semanticType),
                 randc,
                 key,
                 position,
                 keyPath,
                 positionPath,
                 modeStorage,
                 std::move(domains),
                 {},
                 member.getPath(),
                 *type,
                 isStatic ||
                         property.getRandMode() == semantic::SVRandMode::None
                     ? 0
                     : uint64_t{1} << modeIndex,
                 member,
                 isStatic ? (uint64_t{1} << (index + 1)) | 1 : UINT64_MAX});
          }
          continue;
        }
        if (Type elementType = randomContainerElementType(*type)) {
          if (isStatic) {
            emitError(getSemanticLocation(property))
                << "static random dynamic containers are not executable "
                   "yet";
            invalid = true;
            continue;
          }
          if (property.getRandMode() == semantic::SVRandMode::RandC) {
            emitError(getSemanticLocation(property))
                << "randc dynamic containers require per-element cyclic "
                   "state";
            invalid = true;
            continue;
          }
          if (isa<sim::ClassHandleType>(elementType)) {
            FailureOr<bool> inert = isInertClassHandleContainer(
                property.getSemanticType().value_or(Type{}), elementType);
            if (failed(inert)) {
              emitError(getSemanticLocation(property))
                  << "random class-handle container has no analyzable "
                     "element class";
              invalid = true;
              continue;
            }
            if (*inert) {
              containerProperties.push_back({property,
                                             field,
                                             *type,
                                             elementType,
                                             0,
                                             modeIndex,
                                             {},
                                             {},
                                             {},
                                             0,
                                             {},
                                             true});
              continue;
            }
          }
          if (auto object = getClassElementSource(elementType)) {
            RandomContainerProperty container{
                property,
                field,
                *type,
                elementType,
                *sim::getPackedWidth(object->type),
                modeIndex};
            container.classElement = object;
            containerProperties.push_back(std::move(container));
            continue;
          }
          std::optional<unsigned> elementWidth =
              sim::getPackedWidth(elementType);
          // Integral widths are not limited to one RNG word
          // (18.4, lrm-2023.txt:34395–34405).
          if (!elementWidth || *elementWidth == 0) {
            emitError(getSemanticLocation(property))
                << "random dynamic container elements must be packed "
                   "integral values";
            invalid = true;
            continue;
          }
          containerProperties.push_back(
              {property, field, *type, elementType, *elementWidth, modeIndex});
          continue;
        }
        // Each element of a fixed-size array of class handles is a random
        // object of its own (18.4, 18.5.8).
        auto slots = getObjectSlots(property, *type);
        if (failed(slots)) {
          invalid = true;
          return true;
        }
        if (!slots->empty()) {
          if (isStatic) {
            emitError(getSemanticLocation(property))
                << "static rand object handles are not executable yet";
            invalid = true;
            continue;
          }
          if (property.getRandMode() == semantic::SVRandMode::RandC) {
            emitError(getSemanticLocation(property))
                << "object handles cannot be declared randc";
            invalid = true;
            continue;
          }
        }
        for (const RandomObjectSlot &slot : *slots) {
          if (slot.element)
            objectArrays.insert(property);
          Type objectType = slot.element ? slot.element.getHandleType() : *type;
          auto semanticObjectType = getRandomObjectClass(property);
          auto declaredClass =
              semanticObjectType
                  ? semanticClasses.find(
                        semanticObjectType.getClassName().getLeafReference())
                  : semanticClasses.end();
          SmallVector<semantic::SVClassTypeOp> concreteClasses;
          if (declaredClass != semanticClasses.end()) {
            FailureOr<SmallVector<CompatibleConcreteClass>> candidates =
                getCompatibleConcreteClasses(declaredClass->second,
                                             "nested object randomization");
            if (failed(candidates)) {
              invalid = true;
              return true;
            }
            for (const CompatibleConcreteClass &candidate : *candidates)
              concreteClasses.push_back(candidate.classType);
          }
          size_t unfilteredConcreteClassCount = concreteClasses.size();
          llvm::erase_if(concreteClasses,
                         [&](semantic::SVClassTypeOp candidate) {
                           FailureOr<bool> hasBehavior =
                               hasObservableRandomizationBehavior(candidate);
                           if (failed(hasBehavior)) {
                             invalid = true;
                             return false;
                           }
                           return !*hasBehavior;
                         });
          if (invalid)
            return true;
          bool hasBehaviorlessCandidate =
              concreteClasses.size() != unfilteredConcreteClassCount;
          // A non-null object with no rand state, active constraints, or
          // lifecycle hooks contributes exactly the same singleton solution
          // as a null rand handle; only reads of its state differ, which
          // check the handle when they are evaluated. It therefore belongs to
          // the default branch and must not multiply the active-object plan
          // space.
          if (concreteClasses.empty())
            continue;
          // Only an element needs a path to tell it from its siblings.
          ArrayAttr slotPath;
          if (slot.element)
            slotPath = builder.getArrayAttr({slot.field, slot.element});
          sim::RandomNestedSelectionAttr selectedPlan =
              findNestedSelection(slot.field, slotPath);
          bool selectedProperty = static_cast<bool>(selectedPlan);
          if ((concreteClasses.size() != 1 || hasBehaviorlessCandidate) &&
              !selectedProperty) {
            ArrayAttr dispatchPath =
                builder.getArrayAttr({dispatchStep(slot, objectType, {})});
            if (failed(dispatchNestedObject(slot.field, objectType, slotPath,
                                            dispatchPath, concreteClasses,
                                            getSemanticLocation(property))))
              invalid = true;
            return true;
          }
          if (selectedProperty && !selectedPlan.getTarget())
            continue;
          if (selectedProperty) {
            FlatSymbolRefAttr selectedClass = selectedPlan.getTarget();
            auto selected = llvm::find_if(
                concreteClasses, [&](semantic::SVClassTypeOp candidate) {
                  return selectedClass &&
                         classSymbols.lookup(candidate).getValue() ==
                             selectedClass.getValue();
                });
            if (selected == concreteClasses.end()) {
              emitError(getSemanticLocation(property))
                  << "nested randomization alternative has an invalid "
                     "dynamic class";
              invalid = true;
              continue;
            }
            concreteClasses.assign(1, *selected);
          }
          if (concreteClasses.empty()) {
            emitError(getSemanticLocation(property))
                << "rand object handle has no concrete dynamic class in "
                   "the closed-world hierarchy";
            invalid = true;
            continue;
          }
          SmallVector<semantic::SVClassTypeOp> nestedHierarchy;
          if (failed(collectClassHierarchy(concreteClasses.front(),
                                           nestedHierarchy,
                                           "nested object randomization"))) {
            invalid = true;
            continue;
          }
          bool unsupportedNestedSemantics = false;
          SmallVector<EffectiveConstraintGroup> nestedEffectiveConstraints;
          collectEffectiveConstraints(nestedHierarchy,
                                      nestedEffectiveConstraints);
          unsigned nestedModeIndex = 0;
          semantic::SVSubroutineSymbolOp nestedPreHook;
          semantic::SVSubroutineSymbolOp nestedPostHook;
          Type rootNestedConcreteType = sim::ClassHandleType::get(
              context,
              FlatSymbolRefAttr::get(
                  context,
                  classSymbols.lookup(concreteClasses.front()).getValue()));
          bool recursiveDispatchCreated = false;
          // IEEE 1800 active random objects are solved as one object graph;
          // recursively flatten eligible descendant leaves into this plan
          // instead of emitting sequential child randomize calls. Dynamic
          // dispatch and runtime object identity keep distinct paths to an
          // aliased object coherent. A recursive type cycle still needs a
          // runtime graph walk because static path expansion cannot know
          // whether the next edge is an alias or a fresh object.
          std::function<LogicalResult(semantic::SVClassPropertySymbolOp,
                                      RandomObjectSlot, Type, unsigned,
                                      SmallVector<RandomObjectPathElement>,
                                      llvm::SmallPtrSet<Operation *, 8>)>
              collectRecursiveObject;
          collectRecursiveObject =
              [&](semantic::SVClassPropertySymbolOp edgeProperty,
                  RandomObjectSlot edgeSlot, Type edgeStorageType,
                  unsigned edgeModeIndex,
                  SmallVector<RandomObjectPathElement> path,
                  llvm::SmallPtrSet<Operation *, 8> ancestors)
              -> LogicalResult {
            if (edgeSlot.element)
              objectArrays.insert(edgeProperty);
            auto semanticObjectType = getRandomObjectClass(edgeProperty);
            auto declaredClass =
                semanticObjectType
                    ? semanticClasses.find(
                          semanticObjectType.getClassName().getLeafReference())
                    : semanticClasses.end();
            SmallVector<semantic::SVClassTypeOp> candidates;
            if (declaredClass != semanticClasses.end()) {
              FailureOr<SmallVector<CompatibleConcreteClass>> compatible =
                  getCompatibleConcreteClasses(
                      declaredClass->second,
                      "recursive nested object randomization");
              if (failed(compatible))
                return failure();
              for (const CompatibleConcreteClass &candidate : *compatible)
                candidates.push_back(candidate.classType);
            }
            SmallVector<Attribute> selectionPath;
            slot.appendTo(selectionPath);
            for (const RandomObjectPathElement &element : path)
              element.slot.appendTo(selectionPath);
            edgeSlot.appendTo(selectionPath);
            ArrayAttr selectionPathAttr = builder.getArrayAttr(selectionPath);
            sim::RandomNestedSelectionAttr selectedPlan =
                findNestedSelection(slot.field, selectionPathAttr);
            if (candidates.empty() && !selectedPlan) {
              emitError(getSemanticLocation(edgeProperty))
                  << "recursive rand object handle has no concrete "
                     "closed-world dynamic class";
              return failure();
            }
            if (candidates.size() != 1 && !selectedPlan) {
              // Null and a concrete object with no rand state, constraints,
              // or lifecycle hooks have identical recursive randomization
              // behavior: they contribute no variables or predicates and
              // invoke no callbacks. Share one default dispatch alternative
              // for every such concrete class.
              SmallVector<semantic::SVClassTypeOp> behavioral;
              for (semantic::SVClassTypeOp candidate : candidates) {
                FailureOr<bool> hasBehavior =
                    hasObservableRandomizationBehavior(candidate);
                if (failed(hasBehavior))
                  return failure();
                if (*hasBehavior)
                  behavioral.push_back(candidate);
              }
              // The dispatched object's path: intermediate steps name their
              // concrete class, the final field only its declared type.
              SmallVector<Attribute> dispatchPath{
                  dispatchStep(slot, objectType, rootNestedConcreteType)};
              for (const RandomObjectPathElement &element : path)
                dispatchPath.push_back(dispatchStep(
                    element.slot, element.storageType, element.concreteType));
              dispatchPath.push_back(
                  dispatchStep(edgeSlot, edgeStorageType, {}));
              recursiveDispatchCreated = succeeded(dispatchNestedObject(
                  slot.field, objectType, selectionPathAttr,
                  builder.getArrayAttr(dispatchPath), behavioral,
                  getSemanticLocation(edgeProperty)));
              return failure();
            }
            if (selectedPlan && !selectedPlan.getTarget())
              return success();
            if (selectedPlan) {
              FlatSymbolRefAttr selectedClass = selectedPlan.getTarget();
              auto selected = llvm::find_if(
                  candidates, [&](semantic::SVClassTypeOp candidate) {
                    return selectedClass &&
                           classSymbols.lookup(candidate).getValue() ==
                               selectedClass.getValue();
                  });
              if (selected == candidates.end()) {
                emitError(getSemanticLocation(edgeProperty))
                    << "recursive nested randomization alternative has an "
                       "invalid dynamic class";
                return failure();
              }
              candidates.assign(1, *selected);
            }
            if (candidates.empty()) {
              emitError(getSemanticLocation(edgeProperty))
                  << "recursive rand object handle has no concrete "
                     "closed-world dynamic class";
              return failure();
            }
            semantic::SVClassTypeOp concreteClass = candidates.front();
            Type concreteType = sim::ClassHandleType::get(
                context,
                FlatSymbolRefAttr::get(
                    context, classSymbols.lookup(concreteClass).getValue()));
            if (!ancestors.insert(concreteClass).second) {
              // IEEE 1800-2017 18.5.9 defines the active random objects as
              // a set. A recursive edge that is null contributes nothing;
              // one that closes onto an already planned ancestor must not
              // duplicate that object's variables, constraints, or hooks.
              // Freeze a runtime identity guard instead of recursively
              // expanding the class type forever. A distinct object at the
              // repeated type is diagnosed at runtime until the fully
              // dynamic graph planner can instantiate another plan node.
              unsigned aliasDepth = 0;
              if (concreteType != rootNestedConcreteType) {
                auto alias = llvm::find_if(
                    path, [&](const RandomObjectPathElement &element) {
                      return element.concreteType == concreteType;
                    });
                if (alias == path.end()) {
                  emitError(getSemanticLocation(edgeProperty))
                      << "recursive rand object cycle has no matching "
                         "ancestor plan";
                  return failure();
                }
                aliasDepth =
                    static_cast<unsigned>(std::distance(path.begin(), alias)) +
                    1;
              }
              path.push_back({edgeSlot, concreteType, edgeStorageType,
                              edgeModeIndex, edgeProperty});
              recursiveAliasGuards.push_back({slot, rootNestedConcreteType,
                                              objectType, modeIndex,
                                              std::move(path), aliasDepth});
              return success();
            }
            SmallVector<semantic::SVClassTypeOp> recursiveHierarchy;
            if (failed(collectClassHierarchy(
                    concreteClass, recursiveHierarchy,
                    "recursive nested object randomization")))
              return failure();
            SmallVector<EffectiveConstraintGroup> recursiveConstraints;
            collectEffectiveConstraints(recursiveHierarchy,
                                        recursiveConstraints);
            semantic::SVSubroutineSymbolOp recursivePreHook;
            semantic::SVSubroutineSymbolOp recursivePostHook;
            for (semantic::SVClassTypeOp recursiveClass : recursiveHierarchy)
              for (Operation *member : getChildren(recursiveClass))
                if (auto method = getClassMethod(member);
                    method && method.getIsPrePostRandomize().value_or(false) &&
                    !method.getIsBuiltin().value_or(false)) {
                  StringRef name = method.getName().value_or("");
                  std::optional<Type> methodType = method.getSemanticType();
                  auto subroutineType =
                      methodType
                          ? dyn_cast<semantic::SubroutineType>(*methodType)
                          : semantic::SubroutineType{};
                  auto signature = subroutineType
                                       ? dyn_cast<FunctionType>(
                                             subroutineType.getSignature())
                                       : FunctionType{};
                  if (method.getIsStatic().value_or(false) ||
                      method.getSubroutineKind() !=
                          semantic::SVSubroutineKind::Function ||
                      !signature || signature.getNumInputs() != 0 ||
                      signature.getNumResults() != 1 ||
                      !isa<semantic::VoidType>(signature.getResult(0))) {
                    emitError(getSemanticLocation(method))
                        << "recursive randomization hooks must be void "
                           "instance functions without arguments";
                    return failure();
                  }
                  if (name == "pre_randomize")
                    recursivePreHook = method;
                  else if (name == "post_randomize")
                    recursivePostHook = method;
                  else {
                    emitError(getSemanticLocation(method))
                        << "unknown recursive randomization lifecycle hook "
                        << name;
                    return failure();
                  }
                }
            path.push_back({edgeSlot, concreteType, edgeStorageType,
                            edgeModeIndex, edgeProperty});
            // Every active nested random object belongs to the object set
            // even without its own constraints or hooks (IEEE 1800-2023
            // 18.4, 18.5.8).
            NestedObjectPlan recursivePlan{edgeProperty,
                                           slot,
                                           rootNestedConcreteType,
                                           objectType,
                                           recursiveHierarchy,
                                           std::move(recursiveConstraints),
                                           {},
                                           modeIndex,
                                           recursivePreHook,
                                           recursivePostHook,
                                           path,
                                           property};
            nestedObjectPlans.push_back(std::move(recursivePlan));
            unsigned recursiveModeIndex = 0;
            for (semantic::SVClassTypeOp recursiveClass : recursiveHierarchy) {
              for (Operation *member : getChildren(recursiveClass)) {
                auto recursiveProperty =
                    dyn_cast<semantic::SVClassPropertySymbolOp>(member);
                if (!recursiveProperty || recursiveProperty.getRandMode() ==
                                              semantic::SVRandMode::None)
                  continue;
                unsigned leafModeIndex = recursiveModeIndex++;
                if (leafModeIndex >= 64) {
                  emitError(getSemanticLocation(recursiveProperty))
                      << "recursive rand object exceeds the 64-property "
                         "rand_mode boundary";
                  return failure();
                }
                FailureOr<Type> recursiveType =
                    getNormalizedSemanticType(recursiveProperty);
                std::optional<Type> semanticRecursiveType =
                    recursiveProperty.getSemanticType();
                if (failed(recursiveType) || !semanticRecursiveType ||
                    recursiveProperty.getRandMode() ==
                        semantic::SVRandMode::RandC ||
                    recursiveProperty.getLifetime() ==
                        semantic::SVVariableLifetime::Static) {
                  emitError(getSemanticLocation(recursiveProperty))
                      << "recursive rand object properties must be "
                         "non-static rand values";
                  return failure();
                }
                if (Type elementType =
                        randomContainerElementType(*recursiveType)) {
                  FailureOr<bool> inert = isInertClassHandleContainer(
                      *semanticRecursiveType, elementType);
                  if (failed(inert)) {
                    emitError(getSemanticLocation(recursiveProperty))
                        << "recursive random class-handle container has no "
                           "analyzable element class";
                    return failure();
                  }
                  if (*inert) {
                    containerProperties.push_back(
                        {recursiveProperty,
                         classFieldSymbols.lookup(recursiveProperty),
                         *recursiveType, elementType, 0, modeIndex, slot,
                         rootNestedConcreteType, objectType, leafModeIndex,
                         path, true});
                    continue;
                  }
                  std::optional<unsigned> elementWidth =
                      sim::getPackedWidth(elementType);
                  if (!elementWidth || *elementWidth == 0) {
                    emitError(getSemanticLocation(recursiveProperty))
                        << "recursive random dynamic containers require "
                           "packed integral elements";
                    return failure();
                  }
                  containerProperties.push_back(
                      {recursiveProperty,
                       classFieldSymbols.lookup(recursiveProperty),
                       *recursiveType, elementType, *elementWidth, modeIndex,
                       slot, rootNestedConcreteType, objectType, leafModeIndex,
                       path});
                  continue;
                }
                auto childSlots =
                    getObjectSlots(recursiveProperty, *recursiveType);
                if (failed(childSlots))
                  return failure();
                for (const RandomObjectSlot &childSlot : *childSlots)
                  if (failed(collectRecursiveObject(
                          recursiveProperty, childSlot,
                          childSlot.element ? childSlot.element.getHandleType()
                                            : *recursiveType,
                          leafModeIndex, path, ancestors)))
                    return failure();
                if (!childSlots->empty())
                  continue;
                std::optional<unsigned> width =
                    getRandomPropertyWidth(*recursiveType);
                if (!width || *width == 0) {
                  emitError(getSemanticLocation(recursiveProperty))
                      << "recursive rand object leaves must have a fixed "
                         "integral or IEEE real bitstream";
                  return failure();
                }
                SmallVector<RandomSubdomain> domains;
                if (failed(collectRandomSubdomains(
                        *semanticRecursiveType, 0, domains,
                        getSemanticLocation(recursiveProperty))))
                  return failure();
                properties.push_back(
                    {recursiveProperty,
                     classFieldSymbols.lookup(recursiveProperty),
                     {},
                     *recursiveType,
                     *width,
                     modeIndex,
                     false,
                     {},
                     0,
                     false,
                     slot,
                     rootNestedConcreteType,
                     objectType,
                     leafModeIndex,
                     isSignedSemanticType(*semanticRecursiveType),
                     false,
                     {},
                     {},
                     {},
                     {},
                     {},
                     std::move(domains),
                     path});
              }
            }
            return success();
          };
          llvm::SmallPtrSet<Operation *, 8> nestedAncestors;
          nestedAncestors.insert(concreteClasses.front());
          for (semantic::SVClassTypeOp nestedClass : nestedHierarchy) {
            for (Operation *nestedMember : getChildren(nestedClass)) {
              if (isa<semantic::SVConstraintBlockSymbolOp>(nestedMember)) {
                continue;
              }
              if (auto method = getClassMethod(nestedMember);
                  method && method.getIsPrePostRandomize().value_or(false) &&
                  !method.getIsBuiltin().value_or(false)) {
                StringRef name = method.getName().value_or("");
                std::optional<Type> methodType = method.getSemanticType();
                auto subroutineType =
                    methodType ? dyn_cast<semantic::SubroutineType>(*methodType)
                               : semantic::SubroutineType{};
                auto signature =
                    subroutineType
                        ? dyn_cast<FunctionType>(subroutineType.getSignature())
                        : FunctionType{};
                if (method.getIsStatic().value_or(false) ||
                    method.getSubroutineKind() !=
                        semantic::SVSubroutineKind::Function ||
                    !signature || signature.getNumInputs() != 0 ||
                    signature.getNumResults() != 1 ||
                    !isa<semantic::VoidType>(signature.getResult(0))) {
                  emitError(getSemanticLocation(method))
                      << "nested randomization hooks must be void instance "
                         "functions without arguments";
                  unsupportedNestedSemantics = true;
                } else if (name == "pre_randomize") {
                  nestedPreHook = method;
                } else if (name == "post_randomize") {
                  nestedPostHook = method;
                } else {
                  emitError(getSemanticLocation(method))
                      << "unknown nested randomization lifecycle hook " << name;
                  unsupportedNestedSemantics = true;
                }
                continue;
              }
              auto nestedProperty =
                  dyn_cast<semantic::SVClassPropertySymbolOp>(nestedMember);
              if (!nestedProperty ||
                  nestedProperty.getRandMode() == semantic::SVRandMode::None)
                continue;
              unsigned childModeIndex = nestedModeIndex++;
              if (childModeIndex >= 64) {
                emitError(getSemanticLocation(nestedProperty))
                    << "nested rand object exceeds the 64-property "
                       "rand_mode boundary";
                unsupportedNestedSemantics = true;
                continue;
              }
              FailureOr<Type> nestedType =
                  queryNormalizedSemanticType(nestedProperty);
              std::optional<Type> semanticNestedType =
                  nestedProperty.getSemanticType();
              Type elementType = succeeded(nestedType)
                                     ? randomContainerElementType(*nestedType)
                                     : Type{};
              if (semanticNestedType && elementType) {
                FailureOr<bool> inert = isInertClassHandleContainer(
                    *semanticNestedType, elementType);
                if (failed(inert)) {
                  emitError(getSemanticLocation(nestedProperty))
                      << "nested random class-handle container has no "
                         "analyzable element class";
                  unsupportedNestedSemantics = true;
                  continue;
                }
                if (*inert &&
                    nestedProperty.getRandMode() !=
                        semantic::SVRandMode::RandC &&
                    nestedProperty.getLifetime() !=
                        semantic::SVVariableLifetime::Static) {
                  containerProperties.push_back(
                      {nestedProperty,
                       classFieldSymbols.lookup(nestedProperty),
                       *nestedType,
                       elementType,
                       0,
                       modeIndex,
                       slot,
                       sim::ClassHandleType::get(
                           context,
                           FlatSymbolRefAttr::get(
                               context,
                               classSymbols.lookup(concreteClasses.front())
                                   .getValue())),
                       objectType,
                       childModeIndex,
                       {},
                       true});
                  continue;
                }
                std::optional<unsigned> elementWidth =
                    sim::getPackedWidth(elementType);
                if (nestedProperty.getRandMode() ==
                        semantic::SVRandMode::RandC ||
                    nestedProperty.getLifetime() ==
                        semantic::SVVariableLifetime::Static ||
                    !elementWidth || *elementWidth == 0) {
                  emitError(getSemanticLocation(nestedProperty))
                      << "nested random dynamic containers must be "
                         "non-static rand containers of packed integral "
                         "values";
                  unsupportedNestedSemantics = true;
                  continue;
                }
                containerProperties.push_back(
                    {nestedProperty, classFieldSymbols.lookup(nestedProperty),
                     *nestedType, elementType, *elementWidth, modeIndex, slot,
                     sim::ClassHandleType::get(
                         context,
                         FlatSymbolRefAttr::get(
                             context,
                             classSymbols.lookup(concreteClasses.front())
                                 .getValue())),
                     objectType, childModeIndex});
                continue;
              }
              SmallVector<RandomObjectSlot> nestedSlots;
              if (succeeded(nestedType) && semanticNestedType) {
                auto slots = getObjectSlots(nestedProperty, *nestedType);
                if (failed(slots)) {
                  unsupportedNestedSemantics = true;
                  continue;
                }
                nestedSlots = std::move(*slots);
              }
              if (!nestedSlots.empty()) {
                if (nestedProperty.getRandMode() ==
                        semantic::SVRandMode::RandC ||
                    nestedProperty.getLifetime() ==
                        semantic::SVVariableLifetime::Static) {
                  emitError(getSemanticLocation(nestedProperty))
                      << "recursive rand object handles must be non-static "
                         "rand values";
                  unsupportedNestedSemantics = true;
                  continue;
                }
                for (const RandomObjectSlot &nestedSlot : nestedSlots)
                  if (failed(collectRecursiveObject(
                          nestedProperty, nestedSlot,
                          nestedSlot.element
                              ? nestedSlot.element.getHandleType()
                              : *nestedType,
                          childModeIndex, {}, nestedAncestors))) {
                    if (recursiveDispatchCreated)
                      return true;
                    unsupportedNestedSemantics = true;
                    break;
                  }
                continue;
              }
              // Fixed arrays remain rand inside a rand object handle
              // (18.4, lrm-2023.txt:34395–34400,34427–34430).
              std::optional<unsigned> nestedWidth =
                  succeeded(nestedType) ? getRandomPropertyWidth(*nestedType)
                                        : std::nullopt;
              if (failed(nestedType) || !semanticNestedType || !nestedWidth ||
                  *nestedWidth == 0 ||
                  nestedProperty.getRandMode() == semantic::SVRandMode::RandC ||
                  nestedProperty.getLifetime() ==
                      semantic::SVVariableLifetime::Static) {
                emitError(getSemanticLocation(nestedProperty))
                    << "nested rand object properties must be non-static "
                       "rand values with fixed integral or IEEE real "
                       "bitstreams";
                unsupportedNestedSemantics = true;
                continue;
              }
              SmallVector<RandomSubdomain> nestedDomains;
              if (failed(collectRandomSubdomains(
                      *semanticNestedType, 0, nestedDomains,
                      getSemanticLocation(nestedProperty)))) {
                emitError(getSemanticLocation(nestedProperty))
                    << "nested rand object property has an unsupported "
                       "finite domain";
                unsupportedNestedSemantics = true;
                continue;
              }
              properties.push_back(
                  {nestedProperty,
                   classFieldSymbols.lookup(nestedProperty),
                   {},
                   *nestedType,
                   *nestedWidth,
                   modeIndex,
                   false,
                   {},
                   0,
                   false,
                   slot,
                   sim::ClassHandleType::get(
                       context,
                       FlatSymbolRefAttr::get(
                           context, classSymbols.lookup(concreteClasses.front())
                                        .getValue())),
                   objectType,
                   childModeIndex,
                   isSignedSemanticType(*semanticNestedType),
                   false,
                   {},
                   {},
                   {},
                   {},
                   {},
                   std::move(nestedDomains)});
            }
          }
          NestedObjectPlan nestedPlan{
              property,
              slot,
              sim::ClassHandleType::get(
                  context,
                  FlatSymbolRefAttr::get(
                      context,
                      classSymbols.lookup(concreteClasses.front()).getValue())),
              objectType,
              nestedHierarchy,
              {},
              {},
              modeIndex,
              nestedPreHook,
              nestedPostHook,
              {},
              property};
          nestedPlan.constraintGroups = std::move(nestedEffectiveConstraints);
          nestedObjectPlans.push_back(std::move(nestedPlan));
          if (unsupportedNestedSemantics)
            invalid = true;
        }
        if (!slots->empty())
          continue;
        std::optional<unsigned> width = getRandomPropertyWidth(*type);
        if (!width || *width == 0 || (!field && !referencePath)) {
          emitError(getSemanticLocation(property))
              << "random properties must have fixed integral bitstreams "
                 "or IEEE real types";
          invalid = true;
          continue;
        }
        bool isRandC = property.getRandMode() == semantic::SVRandMode::RandC;
        FlatSymbolRefAttr randcKeyField = randcKeyFieldSymbols.lookup(property);
        FlatSymbolRefAttr randcPositionField =
            randcPositionFieldSymbols.lookup(property);
        StringAttr randcKeyPath;
        StringAttr randcPositionPath;
        IntegerAttr randomModeStorage;
        if (isStatic && property.getRandMode() != semantic::SVRandMode::None) {
          randomModeStorage =
              sim::get<sim::metadata::StaticRandomModeStorage>(property);
          if (!randomModeStorage || randomModeStorage.getValue().isNegative() ||
              randomModeStorage.getValue().getActiveBits() > 63) {
            emitError(getSemanticLocation(property))
                << "static random property has no valid shared rand_mode "
                   "storage";
            invalid = true;
            continue;
          }
        }
        if (isRandC && isStatic) {
          auto state = staticRandCStatePaths.find(property);
          if (state != staticRandCStatePaths.end()) {
            randcKeyPath = builder.getStringAttr(state->second.key);
            randcPositionPath = builder.getStringAttr(state->second.position);
          }
        }
        auto cyclicWidth = sim::getPackedWidth(*type);
        if (auto layout = getFixedRandomArrayLayout(*type))
          cyclicWidth = layout->elementWidth;
        if (isRandC && ((!cyclicWidth || *cyclicWidth > 32) ||
                        ((!randcKeyField || !randcPositionField) &&
                         (!randcKeyPath || !randcPositionPath)))) {
          emitError(getSemanticLocation(property))
              << (isa<sim::UnpackedArrayType>(*type)
                      ? "randc array leaves must be integral values no wider "
                        "than 32 bits"
                      : "randc properties must be packed integral values no "
                        "wider than 32 bits");
          invalid = true;
          continue;
        }
        std::optional<Type> semanticPropertyType = property.getSemanticType();
        SmallVector<RandomSubdomain> domains;
        if (!semanticPropertyType ||
            failed(collectRandomSubdomains(*semanticPropertyType, 0, domains,
                                           getSemanticLocation(property)))) {
          emitError(getSemanticLocation(property))
              << "random property has a finite domain that cannot be "
                 "represented by the executable randomization plan";
          invalid = true;
          continue;
        }
        properties.push_back({property,
                              field,
                              referencePath,
                              *type,
                              *width,
                              modeIndex,
                              false,
                              {},
                              0,
                              false,
                              {},
                              {},
                              {},
                              0,
                              isSignedSemanticType(*semanticPropertyType),
                              isRandC,
                              randcKeyField,
                              randcPositionField,
                              randcKeyPath,
                              randcPositionPath,
                              randomModeStorage,
                              std::move(domains)});
        continue;
      }
    }
  }
  if (randomPropertyIndex > 64) {
    emitError(getSemanticLocation(call))
        << "the executable rand_mode boundary is 64 effective random "
           "properties";
    invalid = true;
    return true;
  }
  auto freezeHook = [&](semantic::SVSubroutineSymbolOp hook)
      -> FailureOr<sim::RandomizeHookAttr> {
    if (!hook)
      return sim::RandomizeHookAttr{};
    auto callee = directCalleeNames.find(hook);
    semantic::SVClassTypeOp owner = getOwningClass(hook);
    StringAttr ownerSymbol = owner ? classSymbols.lookup(owner) : StringAttr{};
    if (callee == directCalleeNames.end() || !ownerSymbol) {
      emitError(getSemanticLocation(hook))
          << "randomization hook has no executable class method";
      return failure();
    }
    return sim::RandomizeHookAttr::get(
        context, FlatSymbolRefAttr::get(context, callee->second),
        FlatSymbolRefAttr::get(context, ownerSymbol.getValue()),
        FlatSymbolRefAttr::get(context, hook.getSymName()), ArrayAttr{},
        ArrayAttr{});
  };
  FailureOr<sim::RandomizeHookAttr> preHook = freezeHook(preRandomizeHook);
  FailureOr<sim::RandomizeHookAttr> postHook = freezeHook(postRandomizeHook);
  if (failed(preHook) || failed(postHook))
    invalid = true;
  if (succeeded(preHook) && *preHook)
    sim::set<sim::metadata::RandomPreHook>(call, *preHook);
  if (succeeded(postHook) && *postHook)
    sim::set<sim::metadata::RandomPostHook>(call, *postHook);
  collectEffectiveConstraints(hierarchy, constraintGroups);
  unsigned containerGroupCount = constraintGroups.size();
  for (NestedObjectPlan &plan : nestedObjectPlans) {
    for (const EffectiveConstraintGroup &group : plan.constraintGroups) {
      plan.globalConstraintIndices.push_back(constraintGroups.size());
      constraintGroups.push_back(group);
    }
  }
  // IEEE 1800-2023 18.5.13.1: constraints in contained objects have lower
  // priority than all constraints of their container, and objects whose
  // handles are declared later have higher priority. Order executable
  // bodies, which assign soft priorities, by a post-order walk of the
  // contained-object handle paths, then the container's own blocks. Plans
  // are collected with sibling handles in declaration order.
  using BlockList =
      SmallVector<std::pair<unsigned, semantic::SVConstraintBlockSymbolOp>>;
  BlockList executableBlocks;
  auto appendObjectBlocks = [&](BlockList &blocks,
                                ArrayRef<EffectiveConstraintGroup> groups,
                                auto &&groupIndices) {
    // A block that overrides another one keeps its mode bit, but is declared
    // later.
    size_t first = blocks.size();
    for (unsigned groupIndex : groupIndices)
      for (semantic::SVConstraintBlockSymbolOp block : groups[groupIndex])
        blocks.push_back({groupIndex, block});
    llvm::stable_sort(MutableArrayRef(blocks).drop_front(first),
                      [&](const auto &left, const auto &right) {
                        return constraintDeclarationOrder.lookup(left.second) <
                               constraintDeclarationOrder.lookup(right.second);
                      });
  };
  {
    struct PathNode {
      llvm::SmallDenseMap<Attribute, unsigned, 4> children;
      SmallVector<unsigned> childOrder;
      SmallVector<unsigned> plans;
    };
    SmallVector<PathNode> nodes(1);
    for (auto [planIndex, plan] : llvm::enumerate(nestedObjectPlans)) {
      SmallVector<Attribute> path;
      plan.slot.appendTo(path);
      for (const RandomObjectPathElement &element : plan.nestedObjectPath)
        element.slot.appendTo(path);
      unsigned node = 0;
      for (Attribute step : path) {
        auto [found, inserted] =
            nodes[node].children.try_emplace(step, nodes.size());
        unsigned child = found->second;
        if (inserted) {
          nodes[node].childOrder.push_back(child);
          nodes.emplace_back();
        }
        node = child;
      }
      nodes[node].plans.push_back(planIndex);
    }
    SmallVector<std::pair<unsigned, bool>> pending{{0, false}};
    while (!pending.empty()) {
      auto [node, visited] = pending.pop_back_val();
      if (!visited) {
        pending.push_back({node, true});
        for (unsigned child : llvm::reverse(nodes[node].childOrder))
          pending.push_back({child, false});
        continue;
      }
      for (unsigned planIndex : nodes[node].plans)
        appendObjectBlocks(
            executableBlocks, constraintGroups,
            nestedObjectPlans[planIndex].globalConstraintIndices);
    }
    appendObjectBlocks(executableBlocks, constraintGroups,
                       llvm::seq(0u, containerGroupCount));
  }
  if (constraintGroups.size() > 64) {
    emitError(getSemanticLocation(call))
        << "the executable constraint_mode boundary is 64 effective "
           "constraint blocks";
    invalid = true;
    return true;
  }
  FailureOr<SmallVector<int64_t>> staticConstraintStorages =
      collectStaticConstraintStorages(constraintGroups,
                                      getSemanticLocation(call));
  if (failed(staticConstraintStorages)) {
    invalid = true;
    return true;
  }
  llvm::DenseMap<Operation *, SmallVector<unsigned>> constraintRootIndices;
  // Stable mode-bit order follows the first base declaration of each named
  // block. Executable body and soft-priority order instead follow active
  // source declaration order, with every derived declaration after all base
  // declarations and contained objects before their container. Keep those
  // two orderings deliberately separate.
  for (auto [groupIndex, constraint] : executableBlocks) {
    if (constraint.getIsPure().value_or(false)) {
      emitError(getSemanticLocation(constraint))
          << "effective pure constraint block has no concrete "
             "implementation";
      invalid = true;
      continue;
    }
    bool foundBody = false;
    for (Operation *child : getChildren(constraint))
      if (isa<semantic::SVConstraintListOp>(child)) {
        foundBody = true;
        constraintRoots.push_back(child);
        constraintRootIndices[child].push_back(groupIndex);
      }
    // IEEE 1800-2023 18.5.1: bound external bodies behave like ordinary
    // bodies. An undefined implicit prototype is an empty constraint;
    // an explicit extern prototype must have a resolved body.
    if (!foundBody && constraint.getIsExplicitExtern().value_or(false)) {
      emitError(getSemanticLocation(constraint))
          << "explicit extern constraint block has no resolved body";
      invalid = true;
    }
  }
  auto referencedConstant = [&](Operation *value) -> std::optional<StringRef> {
    auto reference = value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (symbol == semanticSymbols.end() ||
        !isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
             semantic::SVSpecparamSymbolOp>(symbol->second))
      return std::nullopt;
    auto constant = symbol->second->getAttrOfType<StringAttr>("constant_value");
    return constant ? std::optional<StringRef>(constant.getValue())
                    : std::nullopt;
  };
  auto evaluateConstant = [&](Operation *expression) {
    return evaluateRandomConstantOperand(expression, referencedConstant);
  };
  NestedObjectPlan *randomValueOwner = nullptr;
  auto getObjectFieldPath = [&](const RandomObjectSlot &slot,
                                ArrayRef<RandomObjectPathElement> path) {
    SmallVector<Attribute> fields;
    if (slot)
      slot.appendTo(fields);
    for (const RandomObjectPathElement &element : path)
      element.slot.appendTo(fields);
    return builder.getArrayAttr(fields);
  };
  ArrayAttr rootObjectPath = builder.getArrayAttr({});
  llvm::DenseMap<NestedObjectPlan *, ArrayAttr> randomOwnerPaths;
  for (NestedObjectPlan &plan : nestedObjectPlans)
    randomOwnerPaths[&plan] =
        getObjectFieldPath(plan.slot, plan.nestedObjectPath);
  // A global member reference selects a leaf by its receiver path, not by
  // the shared declaration of that leaf. Runtime object-identity equations
  // still unify aliases. Keep the receiver expression intact so creation
  // validity evaluates each null dereference under the normal guard algebra.
  auto getMemberSourceAndOwner = [&](Operation *expression)
      -> std::optional<std::pair<Operation *, ArrayAttr>> {
    if (!isa<semantic::SVMemberAccessExpressionOp>(expression))
      return std::nullopt;
    auto operands = getChildren(expression);
    auto receiverType =
        operands.size() == 1
            ? operands.front()->getAttrOfType<TypeAttr>("semantic_type")
            : TypeAttr{};
    if (!receiverType ||
        !isa<semantic::ClassHandleType>(receiverType.getValue()))
      return std::nullopt;
    auto leafReference =
        expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto leaf = leafReference
                    ? semanticSymbols.find(leafReference.getLeafReference())
                    : semanticSymbols.end();
    if (leaf == semanticSymbols.end())
      return std::nullopt;
    if (Attribute compared = expression->getAttr(comparedObjectAttrName)) {
      if (auto path = dyn_cast<ArrayAttr>(compared))
        return std::make_pair(leaf->second, path);
      return std::nullopt;
    }
    SmallVector<Attribute> reversedFields;
    Operation *address = operands.front();
    Operation *rootSource = nullptr;
    bool rootReceiver = false;
    while (address) {
      SmallVector<int64_t> indices;
      while (isa<semantic::SVElementSelectExpressionOp>(address)) {
        auto parts = getChildren(address);
        std::optional<llvm::APSInt> index =
            parts.size() == 2 ? evaluateConstant(parts.back()) : std::nullopt;
        if (!index || !index->isSignedIntN(64))
          return std::nullopt;
        indices.insert(indices.begin(), index->getSExtValue());
        address = parts.front();
      }
      auto reference =
          address->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto symbol = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (symbol == semanticSymbols.end())
        return std::nullopt;
      // Inline constraints can name the randomized object, by this or by the
      // variable that randomize() is called through. It is the root occurrence
      // even though the declaration of the name is outside its class hierarchy.
      if (address->hasAttr(randomizedObjectAttrName) && !randomValueOwner) {
        rootReceiver = true;
        break;
      }
      // The object whose method calls randomize() is another one.
      if (address->hasAttr(localScopeAttrName))
        return std::nullopt;
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if (!property) {
        auto name = symbol->second->getAttrOfType<StringAttr>("name");
        if (!name || name.getValue() != "this" ||
            !isa<semantic::SVVariableSymbolOp>(symbol->second))
          return std::nullopt;
        rootSource = symbol->second;
        break;
      }
      if (property.getLifetime() == semantic::SVVariableLifetime::Static)
        return std::nullopt;
      FlatSymbolRefAttr field = classFieldSymbols.lookup(property);
      if (!field)
        return std::nullopt;
      if (!indices.empty()) {
        FailureOr<Type> type = queryNormalizedSemanticType(property);
        auto element = succeeded(type) ? getRandomArrayElement(*type, indices)
                                       : sim::RandomArrayElementAttr{};
        if (!element)
          return std::nullopt;
        reversedFields.push_back(element);
      }
      reversedFields.push_back(field);
      rootSource = property;
      if (!isa<semantic::SVMemberAccessExpressionOp>(address))
        break;
      auto parents = getChildren(address);
      if (parents.size() != 1)
        return std::nullopt;
      address = parents.front();
    }
    SmallVector<Attribute> fields;
    if (!rootReceiver && randomValueOwner &&
        llvm::is_contained(randomValueOwner->hierarchy,
                           getOwningClass(rootSource)))
      llvm::append_range(fields, randomOwnerPaths.lookup(randomValueOwner));
    else if (!rootReceiver &&
             !llvm::is_contained(hierarchy, getOwningClass(rootSource)))
      return std::nullopt;
    llvm::append_range(fields, llvm::reverse(reversedFields));
    return std::make_pair(leaf->second, builder.getArrayAttr(fields));
  };
  // The constraints that each object with a random container has on it. Two
  // objects of one class share the declarations of the container and of its
  // constraint blocks, so the object at the end of a reference tells them apart
  // (IEEE 1800-2023 18.4 keeps the size of a container without a constraint).
  struct ContainerConstraints {
    bool referenced = false;
    bool unconditional = false;
    uint64_t mask = 0;
  };
  SmallVector<ContainerConstraints> containerConstraints(
      containerProperties.size());
  llvm::DenseMap<Operation *, unsigned> rootOccurrences;
  for (Operation *root : constraintRoots) {
    std::optional<unsigned> block;
    if (auto indices = constraintRootIndices.find(root);
        indices != constraintRootIndices.end())
      block = indices->second[rootOccurrences[root]++];
    auto owner = llvm::find_if(nestedObjectPlans, [&](NestedObjectPlan &plan) {
      return block && llvm::is_contained(plan.globalConstraintIndices, *block);
    });
    randomValueOwner = owner == nestedObjectPlans.end() ? nullptr : &*owner;
    root->walk([&](Operation *nested) {
      auto reference =
          nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      if (!reference)
        return;
      SmallVector<unsigned> declared;
      for (auto [index, property] : llvm::enumerate(containerProperties))
        if (reference.getLeafReference() ==
            property.source->getAttrOfType<StringAttr>(
                SymbolTable::getSymbolAttrName())) {
          // Object fields have their own element plan. Only size() belongs
          // to the enclosing solve (18.4, 18.5.7.1).
          if (property.classElement) {
            auto size =
                dyn_cast<semantic::SVCallExpressionOp>(nested->getParentOp());
            if (!size || !size.getIsSystemCall() ||
                size.getCalleeName() != "size")
              continue;
          }
          declared.push_back(index);
        }
      if (declared.empty())
        return;
      ArrayAttr object;
      if (isa<semantic::SVMemberAccessExpressionOp>(nested)) {
        if (auto member = getMemberSourceAndOwner(nested))
          object = member->second;
      } else {
        object = randomValueOwner ? randomOwnerPaths.lookup(randomValueOwner)
                                  : rootObjectPath;
      }
      auto isObject = [&](unsigned index) {
        const RandomContainerProperty &property = containerProperties[index];
        return getObjectFieldPath(property.nestedObjectSlot,
                                  property.nestedObjectPath) == object;
      };
      // A receiver that is only known at run time can be any of the objects.
      bool known = llvm::any_of(declared, isObject);
      for (unsigned index : declared) {
        if (known && !isObject(index))
          continue;
        ContainerConstraints &constraints = containerConstraints[index];
        constraints.referenced = true;
        if (block)
          constraints.mask |= uint64_t{1} << *block;
        else
          constraints.unconditional = true;
      }
    });
  }
  randomValueOwner = nullptr;
  for (auto [property, constraints] :
       llvm::zip_equal(containerProperties, containerConstraints)) {
    if (isa<sim::AssocArrayType>(property.type))
      continue;
    if (constraints.referenced) {
      uint64_t constraintMask = constraints.mask;
      bool unconditionalConstraint = constraints.unconditional;
      RandomSubdomain sizes;
      auto queue = dyn_cast<sim::QueueType>(property.type);
      if (property.classElement && queue && queue.getBound() &&
          queue.getBound() < INT32_MAX - 1) {
        // A queue [$:N] can retain at most N+1 handles (7.10.5). Solve
        // within that limit so truncation cannot violate a size constraint.
        // Partition [0, N+2) into disjoint aligned powers of two.
        sizes.offset = 0;
        sizes.width = 32;
        for (uint64_t end = uint64_t(queue.getBound()) + 2; end;) {
          uint64_t start = end & (end - 1);
          APInt mask = ~APInt(32, end - start - 1);
          sizes.patterns.push_back({mask, APInt(32, start)});
          end = start;
        }
      } else {
        sizes.offset = 31;
        sizes.width = 1;
        sizes.patterns.push_back({APInt(1, 1), APInt(1, 0)});
      }
      properties.push_back({property.source,
                            property.field,
                            {},
                            builder.getI32Type(),
                            32,
                            property.modeIndex,
                            true,
                            property.type,
                            constraintMask,
                            unconditionalConstraint,
                            property.nestedObjectSlot,
                            property.nestedObjectType,
                            property.nestedObjectStorageType,
                            property.nestedModeIndex,
                            true,
                            false,
                            {},
                            {},
                            {},
                            {},
                            {},
                            {std::move(sizes)},
                            property.nestedObjectPath});
    }
  }
  llvm::DenseMap<Operation *, unsigned> randomIndices;
  for (auto [index, property] : llvm::enumerate(properties))
    if (!property.storagePath)
      randomIndices[property.source] = index;

  // A declaration template is an exact replacement for the class-owned
  // constraint roots only when this invocation's active object graph is the
  // exact receiver. Inline constraints and recursively randomized members
  // still require call-local composition, while active static rand properties
  // need a storage-to-variable binding that the current scalar plan does not
  // carry. Keep every such case on the complete legacy path.
  sim::SimClassDeclOp exactDeclaration =
      classes.declarations.lookup(foundClass->second);
  FlatSymbolRefAttr constraintTemplate =
      exactDeclaration ? exactDeclaration.getRandomConstraintTemplateAttr()
                       : FlatSymbolRefAttr{};
  bool templateEligible =
      constraintTemplate && !hasInlineConstraints &&
      nestedObjectPlans.empty() && containerProperties.empty() &&
      recursiveAliasGuards.empty() &&
      llvm::all_of(properties, [](const RandomProperty &property) {
        return property.field && !property.referencePath &&
               !property.isContainerSize && !property.nestedObjectSlot &&
               !property.storagePath &&
               !getRandomRealElementType(property.type);
      });
  if (templateEligible) {
    sim::set<sim::metadata::RandomizeConstraintTemplate>(call,
                                                         constraintTemplate);
    // The template contains the complete effective class constraint set.
    // Clearing the borrowed declaration roots prevents the clone/expand and
    // annotation stages below from manufacturing a call-local copy.
    constraintRoots.clear();
  }

  // Clone declaration-owned constraints into the call before expanding
  // function calls. A dynamic randomize dispatch has one frozen call per
  // concrete class, so mutating the shared class declaration would leak one
  // plan's virtual resolution and state annotations into every other plan.
  OpBuilder constraintBuilder =
      OpBuilder::atBlockEnd(&call->getRegion(0).front());
  llvm::DenseMap<Operation *, unsigned> nextConstraintRootIndex;
  for (Operation *&root : constraintRoots) {
    if (root->getParentOfType<semantic::SVCallExpressionOp>() == call)
      continue;
    Operation *source = root;
    Operation *cloned = constraintBuilder.clone(*source);
    auto indices = constraintRootIndices.find(source);
    if (indices != constraintRootIndices.end()) {
      unsigned &next = nextConstraintRootIndex[source];
      if (next >= indices->second.size()) {
        emitError(getSemanticLocation(source))
            << "constraint root has inconsistent per-instance identity";
        invalid = true;
        return true;
      }
      sim::set<sim::metadata::RandomConstraintBlock>(
          cloned, builder.getI32IntegerAttr(indices->second[next++]));
    }
    root = cloned;
  }
  for (Operation *root : constraintRoots)
    if (failed(resolveConstraintQueries(root, builder))) {
      invalid = true;
      return true;
    }

  auto getNestedConstraintOwner = [&](Operation *root) -> NestedObjectPlan * {
    auto index = sim::get<sim::metadata::RandomConstraintBlock>(root);
    if (!index || index.getValue().isNegative() ||
        index.getValue().getActiveBits() > 32)
      return nullptr;
    unsigned value = index.getValue().getZExtValue();
    for (NestedObjectPlan &plan : nestedObjectPlans)
      if (llvm::is_contained(plan.globalConstraintIndices, value))
        return &plan;
    return nullptr;
  };
  // Let `expression` be, or read from, the object of `plan`.
  auto nameRandomObject = [&](Operation *expression,
                              const NestedObjectPlan &plan) {
    sim::set<sim::metadata::RandomNestedStateField>(expression,
                                                    plan.slot.field);
    if (auto element = plan.slot.element)
      sim::set<sim::metadata::RandomNestedStateElement>(expression, element);
    sim::set<sim::metadata::RandomNestedStateConcreteType>(
        expression, TypeAttr::get(plan.concreteType));
    sim::set<sim::metadata::RandomNestedStateStorageType>(
        expression, TypeAttr::get(plan.storageType));
    if (plan.nestedObjectPath.empty())
      return;
    SmallVector<Attribute> path;
    for (const RandomObjectPathElement &element : plan.nestedObjectPath)
      path.push_back(sim::RandomObjectStepAttr::get(
          context, element.slot.field,
          cast<sim::ClassHandleType>(element.storageType),
          cast<sim::ClassHandleType>(element.concreteType), std::nullopt,
          element.slot.element));
    sim::set<sim::metadata::RandomNestedStatePath>(expression,
                                                   builder.getArrayAttr(path));
  };
  auto objectPathsEqual = [](ArrayRef<RandomObjectPathElement> lhs,
                             ArrayRef<RandomObjectPathElement> rhs) {
    return lhs.size() == rhs.size() &&
           llvm::equal(lhs, rhs,
                       [](const RandomObjectPathElement &left,
                          const RandomObjectPathElement &right) {
                         return left.slot == right.slot &&
                                left.concreteType == right.concreteType &&
                                left.storageType == right.storageType;
                       });
  };

  // IEEE 1800-2023 18.5.7.1 solves the size of a random dynamic array or
  // queue before the constraints on its elements. Those constraints
  // instead read a fixed shadow of its leading elements, solved after the
  // size and sized by the constant bound of an always-active hard size
  // constraint, so the solver keeps a fixed set of variables.
  llvm::DenseMap<unsigned, unsigned> containerElementIndices;
  llvm::DenseSet<unsigned> diagnosedContainers;
  llvm::DenseSet<StringAttr> shadowedContainers;
  llvm::DenseMap<Operation *, RandomContainerShadow> containerShadows;
  std::function<Operation *(Operation *, SmallVectorImpl<int64_t> &,
                            Operation *&)>
      getStructureStoragePath = [&](Operation *expression,
                                    SmallVectorImpl<int64_t> &path,
                                    Operation *&container) -> Operation * {
    if (isa<semantic::SVMemberAccessExpressionOp>(expression)) {
      auto operands = getChildren(expression);
      auto sourceType =
          operands.size() == 1
              ? operands.front()->getAttrOfType<TypeAttr>("semantic_type")
              : TypeAttr{};
      auto structure =
          sourceType
              ? dyn_cast<semantic::SourceAggregateType>(sourceType.getValue())
              : semantic::SourceAggregateType{};
      if (structure && !structure.getIsPacked() && !structure.getIsUnion()) {
        auto ordinal = expression->getAttrOfType<IntegerAttr>("field_ordinal");
        if (!ordinal || ordinal.getValue().isNegative() ||
            ordinal.getValue().getActiveBits() > 31)
          return nullptr;
        Operation *source =
            getStructureStoragePath(operands.front(), path, container);
        if (!source)
          return nullptr;
        path.push_back(ordinal.getInt());
        return source;
      }
    }
    auto reference =
        expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    if (symbol == semanticSymbols.end() ||
        !isa<semantic::SVClassPropertySymbolOp>(symbol->second))
      return nullptr;
    container = expression;
    return symbol->second;
  };
  llvm::DenseMap<Type, unsigned> classContainersByElementType;
  // Kept for the constraints of the object: a container with a plan of its own
  // leaves the other list.
  struct ClassElementContainer {
    Operation *source;
    ClassElementSource element;
    Attribute reference;
  };
  SmallVector<ClassElementContainer> classElementContainers;
  for (const auto &container : containerProperties)
    if (container.classElement) {
      ++classContainersByElementType[container.elementType];
      classElementContainers.push_back(
          {container.source, *container.classElement,
           sim::RandomClassElementPlanAttr::get(
               context, container.field, container.type, container.modeIndex,
               classFieldSymbols.lookup(container.classElement->source),
               container.classElement->type, container.classElement->modeIndex,
               false)});
    }
  auto extractRuntimeElementPlan =
      [&](SmallVector<RandomContainerProperty>::iterator container,
          ArrayRef<Operation *> references,
          std::optional<unsigned> sizeProperty = std::nullopt) -> bool {
    // A dynamic array without a size constraint and an associative array
    // both keep their current indices. When each body reads only its own
    // candidate, the per-element solution sets are independent.
    // 18.4 and 18.5.8 (lrm-2023.txt:34423–34426,35141–35157).
    if (container->inertClassHandles || container->nestedObjectSlot ||
        !container->field)
      return false;
    Operation *source = container->source;
    auto sourceType = source->getAttrOfType<TypeAttr>("semantic_type");
    Type element = sourceType
                       ? TypeSwitch<Type, Type>(sourceType.getValue())
                             .Case<semantic::DynArrayType, semantic::QueueType,
                                   semantic::AssocArrayType>([](auto array) {
                               return array.getElementType();
                             })
                             .Default(Type{})
                       : Type{};
    auto classElement = container->classElement;
    SmallVector<EffectiveConstraintGroup> elementGroups;
    if (classElement) {
      // Containers share the staged value for each object identity (18.4,
      // 18.5.8). A separate object path or an index-dependent definition
      // across containers would require a joint plan.
      if (!nestedObjectPlans.empty() ||
          (!references.empty() &&
           classContainersByElementType.lookup(container->elementType) > 1))
        return false;
      collectEffectiveConstraints(classElement->lineage, elementGroups);
      if (elementGroups.size() > 64 ||
          (!elementGroups.empty() && !references.empty()))
        return false;
      element = classElement->source.getSemanticType().value_or(Type{});
    }
    if (!element)
      return false;
    auto lookupSymbol = [&](Operation *node) -> Operation * {
      auto symbol = node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      return symbol ? semanticSymbols.lookup(symbol.getLeafReference())
                    : nullptr;
    };
    llvm::SetVector<Operation *> loops;
    for (Operation *reference : references) {
      auto loop = reference->getParentOfType<semantic::SVForeachConstraintOp>();
      if (!loop || !llvm::is_contained(constraintRoots, loop->getParentOp()))
        return false;
      loops.insert(loop);
    }
    struct ElementConstraint {
      Operation *loop;
      Operation *body;
      DictionaryAttr dimension;
      SmallVector<Operation *> elementReads;
    };
    SmallVector<ElementConstraint> constraints;
    bool hasDefinition = false;
    for (Operation *operation : loops) {
      auto loop = cast<semantic::SVForeachConstraintOp>(operation);
      auto dimensions = loop.getLoopDimensions();
      auto parts = getChildren(loop);
      if (parts.size() != 2 || lookupSymbol(parts.front()) != source ||
          dimensions.size() != 1)
        return false;
      auto dimension = dyn_cast<DictionaryAttr>(dimensions[0]);
      auto iterator =
          dimension
              ? dimension.getAs<SymbolRefAttr>(foreach_metadata::iteratorSymbol)
              : SymbolRefAttr{};
      if (!iterator ||
          !dimension.getAs<StringAttr>(foreach_metadata::iteratorPath) ||
          !dimension.getAs<TypeAttr>(foreach_metadata::iteratorType))
        return false;
      ElementConstraint constraint{loop, parts.back(), dimension, {}};
      auto proveIndependence = [&](Operation *node) -> WalkResult {
        if (isa<semantic::SVForeachConstraintOp,
                semantic::SVDisableSoftConstraintOp,
                semantic::SVSolveBeforeConstraintOp>(node))
          return WalkResult::interrupt();
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(node);
            call && !call.getIsSystemCall())
          return WalkResult::interrupt();
        Operation *referenced = lookupSymbol(node);
        if (!referenced)
          return WalkResult::advance();
        if (referenced != source) {
          if (classElement && referenced == classElement->source &&
              llvm::is_contained(constraint.elementReads, node))
            return WalkResult::advance();
          auto property =
              dyn_cast<semantic::SVClassPropertySymbolOp>(referenced);
          return randomIndices.contains(referenced) ||
                         (property &&
                          property.getRandMode() != semantic::SVRandMode::None)
                     ? WalkResult::interrupt()
                     : WalkResult::advance();
        }
        Operation *select = node->getParentOp();
        if (!isa<semantic::SVElementSelectExpressionOp>(select))
          return WalkResult::interrupt();
        auto operands = getChildren(select);
        if (operands.size() != 2 || operands.front() != node ||
            peelValuePreservingConversions(operands.back())
                    ->getAttrOfType<SymbolRefAttr>("referenced_symbol") !=
                iterator)
          return WalkResult::interrupt();
        if (classElement) {
          Operation *member = select->getParentOp();
          auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(member);
          if (!access || lookupSymbol(access) != classElement->source ||
              getChildren(access).front() != select)
            return WalkResult::interrupt();
          constraint.elementReads.push_back(member);
        } else {
          constraint.elementReads.push_back(select);
        }
        return WalkResult::advance();
      };
      if (constraint.body->walk(proveIndependence).wasInterrupted())
        return false;
      if (classElement) {
        auto block =
            sim::get<sim::metadata::RandomConstraintBlock>(loop->getParentOp());
        bool active =
            !block || isConstraintModeFixed(constraintGroups[block.getInt()]);
        SmallVector<Operation *> items =
            isa<semantic::SVConstraintListOp>(constraint.body)
                ? getChildren(constraint.body)
                : SmallVector<Operation *>{constraint.body};
        for (Operation *item : items) {
          auto expression = dyn_cast<semantic::SVExpressionConstraintOp>(item);
          auto children = getChildren(item);
          auto equal =
              expression && !expression.getIsSoft() && children.size() == 1
                  ? dyn_cast<semantic::SVBinaryExpressionOp>(children.front())
                  : semantic::SVBinaryExpressionOp{};
          if (!active || !equal ||
              equal.getOperatorKind() != semantic::SVBinaryOperator::Equality)
            continue;
          auto operands = getChildren(equal);
          if (operands.size() != 2)
            continue;
          for (unsigned side : {0u, 1u}) {
            Operation *field = peelValuePreservingConversions(operands[side]);
            Operation *state = operands[1 - side];
            if (llvm::is_contained(constraint.elementReads, field) &&
                llvm::none_of(constraint.elementReads, [&](Operation *read) {
                  return state->isAncestor(read);
                }))
              hasDefinition = true;
          }
        }
      }
      constraints.push_back(std::move(constraint));
    }
    // Repeated handles are one random object (18.4 and 18.5.8,
    // lrm-2023.txt:34411–34429,35257–35261). If the parent's foreach
    // mentions such a field, its value must have one unconditional
    // definition per index. Conflicting definitions can then be rejected
    // before any alias is published, without selecting a candidate that
    // might have another value in their intersection.
    if (classElement && !constraints.empty() && !hasDefinition)
      return false;

    SmallVector<RandomSubdomain> domains;
    Location location = getSemanticLocation(source);
    if (failed(collectRandomSubdomains(element, 0, domains, location)))
      return false;
    Type valueType = classElement ? classElement->type : container->elementType;
    auto width = getRandomPropertyWidth(valueType);
    if (!width)
      return false;
    Operation *plan = call->cloneWithoutRegions();
    // This scope randomization has no receiver. Its parent calls the
    // receiver's hooks once around the entire solve (18.6.2).
    sim::remove<sim::metadata::RandomPreHook>(plan);
    sim::remove<sim::metadata::RandomPostHook>(plan);
    auto &body = plan->getRegion(0).emplaceBlock();
    SmallVector<Attribute> dimensions;
    // A retained object's own blocks refer to its field, state, and mode
    // bits. Keep their declarations intact for other randomize calls.
    if (!elementGroups.empty()) {
      auto storages = collectStaticConstraintStorages(elementGroups, location);
      if (failed(storages)) {
        plan->destroy();
        return false;
      }
      sim::set<sim::metadata::ConstraintModeStaticStorages>(
          plan, builder.getDenseI64ArrayAttr(*storages));
      auto bind = [&](Operation *node) -> WalkResult {
        if (isa<semantic::SVConstraintListOp,
                semantic::SVExpressionConstraintOp,
                semantic::SVImplicationConstraintOp,
                semantic::SVConditionalConstraintOp>(node))
          return WalkResult::advance();
        if (!isSupportedRandomConstraintExpression(node))
          return WalkResult::interrupt();
        Operation *symbol = lookupSymbol(node);
        auto field =
            dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(symbol);
        if (field) {
          // A member of a different object could alias another row.
          if (isa<semantic::SVMemberAccessExpressionOp>(node)) {
            auto base = getChildren(node);
            auto owner = base.size() == 1
                             ? dyn_cast_or_null<semantic::SVVariableSymbolOp>(
                                   lookupSymbol(base.front()))
                             : semantic::SVVariableSymbolOp{};
            if (!owner || owner.getName().value_or("") != "this")
              return WalkResult::interrupt();
          } else if (!isa<semantic::SVNamedValueExpressionOp>(node))
            return WalkResult::interrupt();
          if (field == classElement->source)
            sim::set<sim::metadata::RandomVariable>(
                node, builder.getI32IntegerAttr(0));
          else if (auto name = classFieldSymbols.lookup(field))
            sim::set<sim::metadata::ClassField>(node, name);
        } else if (isa_and_nonnull<semantic::SVParameterSymbolOp,
                                   semantic::SVEnumValueSymbolOp,
                                   semantic::SVSpecparamSymbolOp>(symbol))
          copyConstantSymbolValue(node, symbol);
        return WalkResult::advance();
      };
      BlockList blocks;
      appendObjectBlocks(blocks, elementGroups,
                         llvm::seq<unsigned>(0, elementGroups.size()));
      for (auto [index, block] : blocks)
        for (Operation *child : getChildren(block)) {
          if (!isa<semantic::SVConstraintListOp>(child))
            continue;
          Operation *root = child->clone();
          body.push_back(root);
          sim::set<sim::metadata::RandomConstraintBlock>(
              root, builder.getI32IntegerAttr(index));
          if (failed(resolveConstraintQueries(root, builder)) ||
              root->walk(bind).wasInterrupted()) {
            plan->destroy();
            return false;
          }
        }
    }
    for (const ElementConstraint &constraint : constraints) {
      Operation *root = constraint.loop->getParentOp();
      Operation *rowRoot = root->cloneWithoutRegions();
      auto &row = rowRoot->getRegion(0).emplaceBlock();
      rowRoot->setAttr("item_count", builder.getI64IntegerAttr(1));
      for (Operation *select : constraint.elementReads) {
        OperationState state(
            select->getLoc(),
            semantic::SVNamedValueExpressionOp::getOperationName());
        state.addAttribute("node_id", select->getAttr("node_id"));
        state.addAttribute("semantic_type", select->getAttr("semantic_type"));
        Operation *reference =
            classElement ? select : getChildren(select).front();
        state.addAttribute("referenced_symbol",
                           reference->getAttr("referenced_symbol"));
        state.addAttribute("referenced_path",
                           builder.getStringAttr(getHierarchyName(source)));
        state.addAttribute("is_signed",
                           builder.getBoolAttr(isSignedSemanticType(element)));
        state.addRegion()->emplaceBlock();
        Operation *candidate = OpBuilder(select).create(state);
        sim::set<sim::metadata::RandomVariable>(candidate,
                                                builder.getI32IntegerAttr(0));
        select->erase();
      }
      constraint.body->walk([&](Operation *node) {
        Operation *referenced = lookupSymbol(node);
        if (isa_and_nonnull<semantic::SVParameterSymbolOp,
                            semantic::SVEnumValueSymbolOp,
                            semantic::SVSpecparamSymbolOp>(referenced))
          copyConstantSymbolValue(node, referenced);
        auto property =
            dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(referenced);
        if (property &&
            property.getLifetime() != semantic::SVVariableLifetime::Static)
          if (auto field = classFieldSymbols.lookup(referenced))
            sim::set<sim::metadata::ClassField>(node, field);
      });
      constraint.body->moveBefore(&row, row.end());
      body.push_back(rowRoot);
      dimensions.push_back(constraint.dimension);
      constraint.loop->erase();
      root->setAttr("item_count",
                    builder.getI64IntegerAttr(getChildren(root).size()));
    }
    plan->setAttr("argument_count", builder.getI64IntegerAttr(0));
    plan->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({}));
    plan->setAttr("has_this_class", builder.getBoolAttr(false));
    plan->setAttr("has_inline_constraints", builder.getBoolAttr(!body.empty()));
    sim::mark<sim::metadata::Randomize>(plan);
    sim::mark<sim::metadata::RandomizeScope>(plan);
    if (classElement)
      sim::set<sim::metadata::RandomClassElementPlan>(
          plan,
          sim::RandomClassElementPlanAttr::get(
              context, container->field, container->type, container->modeIndex,
              classFieldSymbols.lookup(classElement->source), valueType,
              classElement->modeIndex, hasDefinition));
    else
      sim::set<sim::metadata::RandomElementPlanContainer>(
          plan, sim::RandomContainerAttr::get(
                    context, container->field, container->type,
                    container->elementType, container->elementWidth,
                    container->modeIndex, false, {}));
    sim::set<sim::metadata::RandomElementPlanDimensions>(
        plan, builder.getArrayAttr(dimensions));
    if (sizeProperty)
      sim::set<sim::metadata::RandomElementPlanSize>(
          plan, builder.getI32IntegerAttr(*sizeProperty));
    auto target = sim::RandomPropertyAttr::get(
        context, {}, builder.getStringAttr(getHierarchyName(source)), {},
        valueType, *width, 0, isSignedSemanticType(element), false,
        std::nullopt, {}, {}, {}, {}, std::nullopt, std::nullopt, {},
        randomDomains(domains), {});
    auto empty = builder.getArrayAttr({});
    sim::set<sim::metadata::RandomProperties>(plan,
                                              builder.getArrayAttr({target}));
    sim::set<sim::metadata::RandomContainerProperties>(plan, empty);
    sim::set<sim::metadata::RandomNestedConstraintModes>(plan, empty);
    sim::set<sim::metadata::RandomNestedHooks>(plan, empty);
    sim::set<sim::metadata::RandomRecursiveAliasGuards>(plan, empty);
    sim::set<sim::metadata::RandomTotalWidth>(
        plan, builder.getI64IntegerAttr(*width));
    sim::set<sim::metadata::RandomConstraintCount>(
        plan, builder.getI32IntegerAttr(classElement && !hasDefinition
                                            ? elementGroups.size()
                                            : constraintGroups.size()));
    call->getRegion(0).front().push_back(plan);
    containerProperties.erase(container);
    return true;
  };
  for (unsigned sizeIndex = 0, sizeCount = properties.size();
       sizeIndex != sizeCount; ++sizeIndex) {
    if (!properties[sizeIndex].isContainerSize ||
        !isa<sim::DynamicArrayType, sim::QueueType>(
            properties[sizeIndex].containerType))
      continue;
    RandomProperty size = properties[sizeIndex];
    auto symbol = size.source->getAttrOfType<StringAttr>(
        SymbolTable::getSymbolAttrName());
    auto ownsRoot = [&](Operation *root) {
      NestedObjectPlan *owner = getNestedConstraintOwner(root);
      return owner ? owner->slot == size.nestedObjectSlot &&
                         objectPathsEqual(owner->nestedObjectPath,
                                          size.nestedObjectPath)
                   : !size.nestedObjectSlot;
    };
    auto matchesContainerReference = [&](Operation *operand) {
      if (size.storagePath) {
        SmallVector<int64_t> path;
        Operation *base = nullptr;
        return getStructureStoragePath(operand, path, base) == size.source &&
               llvm::equal(path, size.storagePath.asArrayRef());
      }
      auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(operand);
      auto reference =
          named ? named->getAttrOfType<SymbolRefAttr>("referenced_symbol")
                : SymbolRefAttr{};
      return reference && reference.getLeafReference() == symbol;
    };
    auto isSizeCall = [&](Operation *expression) {
      auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(expression);
      if (!call || !call.getIsSystemCall() || call.getCalleeName() != "size")
        return false;
      auto operands = getChildren(call);
      return operands.size() == 1 &&
             matchesContainerReference(operands.front());
    };
    SmallVector<Operation *> elementReferences;
    SmallVector<Operation *> activeRoots;
    Operation *sizeCall = nullptr;
    bool softSize = false;
    bool unsupported = false;
    for (Operation *root : constraintRoots) {
      if (!ownsRoot(root))
        continue;
      root->walk([&](Operation *reference) {
        if (!matchesContainerReference(reference))
          return;
        Operation *parent = reference->getParentOp();
        if (isSizeCall(parent)) {
          if (!sizeCall)
            sizeCall = parent;
          if (auto expression =
                  parent->getParentOfType<semantic::SVExpressionConstraintOp>())
            softSize |= expression.getIsSoft();
          if (size.storagePath) {
            auto block = sim::get<sim::metadata::RandomConstraintBlock>(root);
            if (block && block.getValue().getActiveBits() <= 6)
              size.sizeConstraintMask |= uint64_t{1}
                                         << block.getValue().getZExtValue();
            else if (!block)
              size.hasUnconditionalSizeConstraint = true;
          }
          return;
        }
        auto reduction = dyn_cast<semantic::SVCallExpressionOp>(parent);
        bool isReduction =
            reduction && reduction.getIsSystemCall() &&
            isRandomArrayReductionMethod(reduction.getCalleeName()) &&
            getChildren(parent).back() == reference;
        if (!isReduction && !isa<semantic::SVUniquenessConstraintOp>(parent) &&
            (!isa<semantic::SVElementSelectExpressionOp,
                  semantic::SVForeachConstraintOp>(parent) ||
             getChildren(parent).front() != reference)) {
          emitError(getSemanticLocation(reference))
              << "constraints read a random dynamic array or queue only "
                 "through size(), element selects, foreach, array reduction "
                 "methods, and unique";
          unsupported = true;
          return;
        }
        elementReferences.push_back(reference);
      });
      auto block = sim::get<sim::metadata::RandomConstraintBlock>(root);
      if (!block ||
          (block.getValue().getActiveBits() <= 32 &&
           block.getValue().getZExtValue() < constraintGroups.size() &&
           isConstraintModeFixed(
               constraintGroups[block.getValue().getZExtValue()])))
        activeRoots.push_back(root);
    }
    if (unsupported) {
      diagnosedContainers.insert(sizeIndex);
      invalid = true;
      continue;
    }
    // The size of a handle container needs no integral element shadow.
    // Its element plan visits the prefix retained by the chosen size.
    if (isa<sim::ClassHandleType>(
            randomContainerElementType(size.containerType))) {
      auto container =
          llvm::find_if(containerProperties, [&](const auto &entry) {
            return entry.source == size.source && entry.classElement;
          });
      if (container != containerProperties.end()) {
        if (elementReferences.empty() &&
            extractRuntimeElementPlan(container, {}, sizeIndex))
          continue;
        emitError(getSemanticLocation(size.source))
            << "constraint on the size and on element fields of an array of "
               "objects is not supported";
        invalid = true;
        return true;
      }
    }
    // A member without size or element constraints keeps its existing
    // extent. Lowering randomizes those elements through its member path.
    if (elementReferences.empty() && (!size.storagePath || !sizeCall))
      continue;
    if (!sizeCall && !size.storagePath && !size.nestedObjectSlot) {
      auto container =
          llvm::find_if(containerProperties, [&](const auto &entry) {
            return entry.source == size.source && !entry.nestedObjectSlot;
          });
      if (container != containerProperties.end() &&
          extractRuntimeElementPlan(container, elementReferences)) {
        properties[sizeIndex].sizeConstraintMask = 0;
        properties[sizeIndex].hasUnconditionalSizeConstraint = false;
        continue;
      }
    }
    Location location = getSemanticLocation(
        elementReferences.empty() ? size.source : elementReferences.front());
    // size() is never negative, so it keeps its value through any
    // conversion at least as wide.
    auto isSizeOperand = [&](Operation *operand) {
      return isSizeCall(
          peelValuePreservingConversions(operand, /*nonnegative=*/true));
    };
    auto bound =
        getBoundedRandomSize(activeRoots, isSizeOperand, referencedConstant);
    if (!bound && sizeCall && softSize && !size.storagePath &&
        !size.nestedObjectSlot) {
      auto container =
          llvm::find_if(containerProperties, [&](const auto &entry) {
            return entry.source == size.source && !entry.nestedObjectSlot &&
                   !entry.classElement;
          });
      if (container != containerProperties.end() &&
          extractRuntimeElementPlan(container, elementReferences, sizeIndex))
        continue;
    }
    if (!bound || !sizeCall) {
      emitError(location)
          << "constraints on the elements of a random dynamic array or "
             "queue require an always-active hard constraint that bounds "
             "its size() by a constant";
      diagnosedContainers.insert(sizeIndex);
      invalid = true;
      continue;
    }
    if (*bound > maxRandomContainerShadowElements) {
      emitError(location)
          << "the size() bound " << llvm::toString(*bound, 10)
          << " of a random dynamic array or queue with constrained "
             "elements exceeds the "
          << maxRandomContainerShadowElements
          << " elements an executable randomization plan supports";
      diagnosedContainers.insert(sizeIndex);
      invalid = true;
      continue;
    }
    // A container that cannot hold an element still needs a nonempty
    // shadow; every read of it is invalid.
    uint64_t count =
        bound->isStrictlyPositive() ? bound->getZExtValue() : uint64_t{1};
    TypeAttr referenceType =
        elementReferences.empty()
            ? TypeAttr{}
            : elementReferences.front()->getAttrOfType<TypeAttr>(
                  "semantic_type");
    Type semanticContainer = size.storagePath
                                 ? size.structMember.getSemanticType()
                             : referenceType ? referenceType.getValue()
                                             : Type{};
    Type semanticElement =
        semanticContainer
            ? TypeSwitch<Type, Type>(semanticContainer)
                  .Case<semantic::DynArrayType, semantic::QueueType>(
                      [](auto container) { return container.getElementType(); })
                  .Default(Type{})
            : Type{};
    if (!semanticElement) {
      emitError(location) << "random container reference has no element type";
      diagnosedContainers.insert(sizeIndex);
      invalid = true;
      continue;
    }
    auto shadowType = TypeAttr::get(semantic::RangedUnpackedArrayType::get(
        context, semanticElement, 0, static_cast<int64_t>(count) - 1));
    for (Operation *reference : elementReferences) {
      reference->setAttr("semantic_type", shadowType);
      containerShadows[reference] = {count, sizeCall};
      if (auto referenced =
              reference->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
        shadowedContainers.insert(referenced.getLeafReference());
    }
    shadowedContainers.insert(symbol);
    FailureOr<Type> type =
        elementReferences.empty()
            ? normalizeSemanticType(shadowType.getValue(), location,
                                    size.source)
            : queryNormalizedSemanticType(elementReferences.front());
    auto array = succeeded(type) ? dyn_cast<sim::UnpackedArrayType>(*type)
                                 : sim::UnpackedArrayType{};
    std::optional<unsigned> width =
        array ? getRandomPropertyWidth(array) : std::nullopt;
    SmallVector<RandomSubdomain> domains;
    if (!array || !width ||
        array.getElementType() !=
            randomContainerElementType(size.containerType) ||
        failed(collectRandomSubdomains(shadowType.getValue(), 0, domains,
                                       location))) {
      emitError(location)
          << "the elements of a random dynamic array or queue have no "
             "fixed integral representation";
      diagnosedContainers.insert(sizeIndex);
      invalid = true;
      continue;
    }
    properties[sizeIndex].sizeConstraintMask = size.sizeConstraintMask;
    properties[sizeIndex].hasUnconditionalSizeConstraint =
        size.hasUnconditionalSizeConstraint;
    RandomProperty elements = std::move(size);
    elements.type = array;
    elements.width = *width;
    elements.isContainerSize = false;
    elements.sizeConstraintMask = 0;
    elements.hasUnconditionalSizeConstraint = false;
    elements.isSigned = isSignedSemanticType(shadowType.getValue());
    elements.domains = std::move(domains);
    elements.containerElementsOf = sizeIndex;
    containerElementIndices[sizeIndex] = properties.size();
    // The shadow writes every element the size keeps.
    llvm::erase_if(
        containerProperties, [&](const RandomContainerProperty &container) {
          return container.source == elements.source &&
                 container.nestedObjectSlot == elements.nestedObjectSlot &&
                 objectPathsEqual(container.nestedObjectPath,
                                  elements.nestedObjectPath);
        });
    properties.push_back(std::move(elements));
  }
  for (size_t index = 0; index < containerProperties.size();) {
    auto container = containerProperties.begin() + index;
    if (isa<sim::AssocArrayType>(container->type) || container->classElement) {
      StringAttr symbol = SymbolTable::getSymbolName(container->source);
      SmallVector<Operation *> references;
      for (Operation *root : constraintRoots)
        root->walk([&](Operation *node) {
          auto reference =
              node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
          if (reference && reference.getLeafReference() == symbol)
            references.push_back(node);
        });
      if (!references.empty() || container->classElement) {
        if (extractRuntimeElementPlan(container, references))
          continue;
        if (container->classElement)
          emitError(getSemanticLocation(container->source))
              << "class container constraints require independent primitive "
                 "fields with unconditional foreach definitions";
        else
          emitError(getSemanticLocation(container->source))
              << "constraints over a random associative array are not "
                 "executable yet outside independent foreach bodies";
        invalid = true;
      }
    }
    ++index;
  }
  if (!containerShadows.empty()) {
    if (failed(expandRandomContainerShadows(constraintRoots, containerShadows,
                                            builder))) {
      invalid = true;
      return true;
    }
  }
  // A reference to a container with a shadow reads the shadow, except as
  // the operand of size().
  auto resolveContainerElements =
      [&](Operation *reference,
          std::optional<unsigned> index) -> std::optional<unsigned> {
    if (!index)
      return index;
    auto elements = containerElementIndices.find(*index);
    auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(
        reference->getParentOp());
    if (elements == containerElementIndices.end() ||
        (call && call.getIsSystemCall() && call.getCalleeName() == "size"))
      return index;
    return elements->second;
  };

  if (failed(expandStaticRandomForeachConstraints(constraintRoots, builder)) ||
      failed(expandStaticRandomArrayReductions(constraintRoots, builder)) ||
      failed(
          expandStaticRandomUniquenessConstraints(constraintRoots, builder))) {
    invalid = true;
    return true;
  }
  // A reference to the leading elements of a random dynamic array or queue.
  auto isShadowReference = [&](Operation *reference) {
    auto referenced =
        reference->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto type = reference->getAttrOfType<TypeAttr>("semantic_type");
    return isa<semantic::SVNamedValueExpressionOp,
               semantic::SVMemberAccessExpressionOp>(reference) &&
           referenced && type &&
           isa<semantic::RangedUnpackedArrayType>(type.getValue()) &&
           shadowedContainers.contains(referenced.getLeafReference());
  };
  if (!containerShadows.empty())
    replaceInvalidRandomContainerReads(constraintRoots, isShadowReference,
                                       evaluateConstant, builder);
  llvm::DenseMap<std::pair<Operation *, ArrayAttr>, unsigned>
      randomValueIndices;
  llvm::SmallPtrSet<Operation *, 16> nestedRandomSources;
  for (auto [index, property] : llvm::enumerate(properties)) {
    if (!property.storagePath && !property.containerElementsOf)
      randomValueIndices[{property.source,
                          getObjectFieldPath(property.nestedObjectSlot,
                                             property.nestedObjectPath)}] =
          index;
    if (property.nestedObjectSlot)
      nestedRandomSources.insert(property.source);
  }
  auto getRandomPropertyIndex =
      [&](Operation *source) -> std::optional<unsigned> {
    auto found = randomValueIndices.find(
        {source, randomValueOwner ? randomOwnerPaths.lookup(randomValueOwner)
                                  : rootObjectPath});
    return found != randomValueIndices.end()
               ? std::optional<unsigned>(found->second)
               : std::nullopt;
  };
  auto getNestedMemberIndex =
      [&](Operation *expression) -> std::optional<unsigned> {
    auto member = getMemberSourceAndOwner(expression);
    if (!member)
      return std::nullopt;
    auto [leaf, owner] = *member;
    SmallVector<RecursiveAliasGuard *> replaced;
    for (;;) {
      if (auto found = randomValueIndices.find({leaf, owner});
          found != randomValueIndices.end()) {
        for (RecursiveAliasGuard *guard : replaced)
          guard->readsAncestor = true;
        return found->second;
      }
      // A path that repeats a class has no variables of its own from there on.
      // Its object is the ancestor that the guard compares it with.
      RecursiveAliasGuard *guard = nullptr;
      for (RecursiveAliasGuard &candidate : recursiveAliasGuards) {
        ArrayRef<Attribute> repeated =
            getObjectFieldPath(candidate.slot, candidate.path).getValue();
        if (owner.getValue().take_front(repeated.size()) != repeated)
          continue;
        guard = &candidate;
        SmallVector<Attribute> fields(
            getObjectFieldPath(
                candidate.slot,
                ArrayRef(candidate.path).take_front(candidate.aliasDepth))
                .getValue());
        llvm::append_range(fields,
                           owner.getValue().drop_front(repeated.size()));
        owner = builder.getArrayAttr(fields);
        break;
      }
      if (!guard)
        return std::nullopt;
      replaced.push_back(guard);
    }
  };

  // Whether the plan that a dispatch chooses for null is also the one for some
  // objects: those of a class that randomize() has nothing to do for.
  auto mayBeObject = [&](sim::RandomNestedSelectionAttr plan) {
    auto target = cast<sim::RandomObjectStepAttr>(
        plan.getSteps()[plan.getSteps().size() - 1]);
    auto declared =
        llvm::find_if(classSources, [&](semantic::SVClassTypeOp candidate) {
          return classSymbols.lookup(candidate) ==
                 target.getStorage().getClassName().getLeafReference();
        });
    if (declared == classSources.end())
      return true;
    auto compatible =
        getCompatibleConcreteClasses(*declared, "nested object randomization");
    return failed(compatible) ||
           llvm::any_of(*compatible, [&](const CompatibleConcreteClass &entry) {
             auto hasBehavior =
                 hasObservableRandomizationBehavior(entry.classType);
             return failed(hasBehavior) || !*hasBehavior;
           });
  };
  // Whether a member access reads through an object that the enclosing
  // dispatch found to be null, or an element that an array does not have.
  // Such a read is an evaluation error like that of a null state handle.
  auto readsNoObject = [&](Operation *expression) {
    auto member = getMemberSourceAndOwner(expression);
    auto plans = sim::get<sim::metadata::RandomizeNestedPlans>(call);
    if (member && plans)
      return llvm::any_of(
          plans.getAsRange<sim::RandomNestedSelectionAttr>(),
          [&](sim::RandomNestedSelectionAttr plan) {
            ArrayRef<Attribute> path = member->second.getValue();
            Attribute field = plan.getField();
            ArrayRef<Attribute> selected = plan.getPath()
                                               ? plan.getPath().getValue()
                                               : ArrayRef<Attribute>(field);
            return !plan.getTarget() && path.size() >= selected.size() &&
                   path.take_front(selected.size()) == selected &&
                   !mayBeObject(plan);
          });
    return !member && selectsMissingElement(expression, evaluateConstant);
  };

  SmallVector<uint64_t> randomPropertyWidths;
  for (const RandomProperty &property : properties)
    randomPropertyWidths.push_back(property.width);
  // An unpacked structure contributes the leaves explicitly declared rand
  // or randc, rather than one packed solver variable for the entire value.
  // Ordinary members, including nonintegral members, remain state values.
  llvm::DenseMap<std::tuple<Operation *, ArrayAttr, Attribute>, unsigned>
      structureValueIndices;
  llvm::DenseMap<std::pair<Operation *, Attribute>, unsigned>
      staticStructureValueIndices;
  for (auto [index, property] : llvm::enumerate(properties))
    if (property.storagePath && !property.containerElementsOf) {
      structureValueIndices[{property.source,
                             getObjectFieldPath(property.nestedObjectSlot,
                                                property.nestedObjectPath),
                             property.storagePath}] = index;
      if (auto source =
              dyn_cast<semantic::SVClassPropertySymbolOp>(property.source);
          source &&
          source.getLifetime() == semantic::SVVariableLifetime::Static)
        staticStructureValueIndices.try_emplace(
            std::make_pair(property.source, Attribute(property.storagePath)),
            index);
    }
  auto getStructureMemberIndex =
      [&](Operation *expression) -> std::optional<unsigned> {
    SmallVector<int64_t> path;
    Operation *container = nullptr;
    Operation *source = getStructureStoragePath(expression, path, container);
    if (!source || path.empty())
      return std::nullopt;
    Attribute storage = builder.getDenseI64ArrayAttr(path);
    if (auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(source);
        property &&
        property.getLifetime() == semantic::SVVariableLifetime::Static) {
      auto found = staticStructureValueIndices.find({source, storage});
      return found != staticStructureValueIndices.end()
                 ? resolveContainerElements(expression, found->second)
                 : std::nullopt;
    }
    ArrayAttr owner = randomValueOwner
                          ? randomOwnerPaths.lookup(randomValueOwner)
                          : rootObjectPath;
    if (isa<semantic::SVMemberAccessExpressionOp>(container)) {
      auto member = getMemberSourceAndOwner(container);
      if (!member || member->first != source)
        return std::nullopt;
      owner = member->second;
    }
    auto found = structureValueIndices.find({source, owner, storage});
    return found != structureValueIndices.end()
               ? resolveContainerElements(expression, found->second)
               : std::nullopt;
  };
  auto getRandomValuePath = [&](Operation *expression)
      -> FailureOr<std::optional<RandomConstraintPath>> {
    return talos::simlowering::getRandomConstraintPath(
        expression, randomPropertyWidths,
        [&](Operation *value) -> std::optional<unsigned> {
          if (auto index = getNestedMemberIndex(value))
            return index;
          if (auto index = getStructureMemberIndex(value))
            return index;
          auto reference =
              value->getAttrOfType<SymbolRefAttr>("referenced_symbol");
          auto symbol = reference
                            ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
          if (symbol != semanticSymbols.end() &&
              isa<semantic::SVMemberAccessExpressionOp>(value) &&
              isa<semantic::SVClassPropertySymbolOp>(symbol->second))
            return std::nullopt;
          return symbol == semanticSymbols.end()
                     ? std::nullopt
                     : resolveContainerElements(
                           value, getRandomPropertyIndex(symbol->second));
        });
  };

  if (!objectArrays.empty()) {
    auto symbolOf = [&](Operation *node) -> Operation * {
      auto symbol = node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      return symbol ? semanticSymbols.lookup(symbol.getLeafReference())
                    : nullptr;
    };
    for (Operation *root : constraintRoots) {
      randomValueOwner = getNestedConstraintOwner(root);
      if (failed(expandRandomObjectSelections(
              root,
              [&](Operation *node) {
                return objectArrays.contains(symbolOf(node));
              },
              [&](Operation *node) {
                return nestedRandomSources.contains(symbolOf(node));
              },
              [&](Operation *node) {
                Operation *symbol = symbolOf(node);
                return symbol &&
                       (getNestedMemberIndex(node) ||
                        getStructureMemberIndex(node) ||
                        (!isa<semantic::SVMemberAccessExpressionOp>(node) &&
                         getRandomPropertyIndex(symbol)));
              },
              evaluateConstant, builder))) {
        invalid = true;
        return true;
      }
    }
  }
  // A handle that is not random can name an object of this call as well. The
  // variables of that object are random whatever handle names it (18.5.8).
  llvm::DenseSet<std::pair<Operation *, ArrayAttr>> randomObjectVariables;
  for (const RandomProperty &property : properties)
    if (!property.containerElementsOf)
      randomObjectVariables.insert(
          {property.source, getObjectFieldPath(property.nestedObjectSlot,
                                               property.nestedObjectPath)});
  // Whether random handles alone lead to an object, which may repeat a class.
  auto namesPlannedObject = [&](ArrayAttr path) {
    return path == rootObjectPath ||
           llvm::any_of(
               randomOwnerPaths,
               [&](const auto &entry) { return entry.second == path; }) ||
           llvm::any_of(
               recursiveAliasGuards, [&](const RecursiveAliasGuard &guard) {
                 ArrayRef<Attribute> repeated =
                     getObjectFieldPath(guard.slot, guard.path).getValue();
                 return path.getValue().take_front(repeated.size()) == repeated;
               });
  };
  auto symbolOfMember = [&](Operation *member) -> Operation * {
    auto reference = member->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    return reference ? semanticSymbols.lookup(reference.getLeafReference())
                     : nullptr;
  };
  // An expression for the object of `plan`, or for the randomized object.
  auto createRandomObject = [&](Operation *user, TypeAttr type,
                                const NestedObjectPlan *plan) {
    OperationState state(
        user->getLoc(), semantic::SVNamedValueExpressionOp::getOperationName());
    state.addAttribute("node_id", user->getAttr("node_id"));
    state.addAttribute("is_signed", builder.getBoolAttr(false));
    state.addAttribute(
        "referenced_symbol",
        cast<semantic::ClassHandleType>(type.getValue()).getClassName());
    state.addAttribute("referenced_path", builder.getStringAttr(""));
    state.addAttribute("semantic_type", type);
    state.addRegion()->push_back(new Block());
    Operation *object = Operation::create(state);
    if (plan)
      nameRandomObject(object, *plan);
    else
      object->setAttr(randomizedObjectAttrName, builder.getUnitAttr());
    return object;
  };
  // The variables that the argument list of randomize() leaves out are state
  // variables (18.11), but a listed handle can lead back to the same object.
  // Name them through the randomized object, to compare it as well.
  if (explicitPropertyList)
    for (Operation *root : constraintRoots) {
      if (getNestedConstraintOwner(root))
        continue;
      SmallVector<Operation *> names;
      root->walk([&](semantic::SVNamedValueExpressionOp name) {
        auto property = dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(
            symbolOfMember(name));
        if (property && nestedRandomSources.contains(property) &&
            property.getLifetime() != semantic::SVVariableLifetime::Static &&
            llvm::is_contained(hierarchy, getOwningClass(property)) &&
            !randomObjectVariables.contains({property, rootObjectPath}))
          names.push_back(name);
      });
      for (Operation *name : names) {
        auto property =
            cast<semantic::SVClassPropertySymbolOp>(symbolOfMember(name));
        auto type = TypeAttr::get(semantic::ClassHandleType::get(
            context, FlatSymbolRefAttr::get(SymbolTable::getSymbolName(
                         getOwningClass(property)))));
        OperationState state(
            name->getLoc(),
            semantic::SVMemberAccessExpressionOp::getOperationName());
        state.addAttributes(name->getAttrs());
        state.addAttribute("member_name", property->getAttr("name"));
        state.addRegion()->push_back(new Block());
        Operation *member = Operation::create(state);
        member->getRegion(0).front().push_back(
            createRandomObject(name, type, nullptr));
        name->getBlock()->getOperations().insert(name->getIterator(), member);
        name->erase();
      }
    }
  for (Operation *root : constraintRoots) {
    randomValueOwner = getNestedConstraintOwner(root);
    SmallVector<std::pair<Operation *, Operation *>> reads;
    root->walk([&](semantic::SVMemberAccessExpressionOp member) {
      auto property = dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(
          symbolOfMember(member));
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      if (auto source = getMemberSourceAndOwner(member);
          source &&
          (readsNoObject(member) ||
           (namesPlannedObject(source->second) &&
            !(explicitPropertyList && source->second == rootObjectPath &&
              !randomObjectVariables.contains({property, rootObjectPath})))))
        return;
      // Take the selections inside the variable along, and size().
      Operation *read = member;
      while (isa<semantic::SVMemberAccessExpressionOp,
                 semantic::SVElementSelectExpressionOp,
                 semantic::SVRangeSelectExpressionOp>(read->getParentOp()) &&
             getChildren(read->getParentOp()).front() == read)
        read = read->getParentOp();
      if (auto call =
              dyn_cast<semantic::SVCallExpressionOp>(read->getParentOp());
          call && call.getIsSystemCall() && call.getCalleeName() == "size")
        read = call;
      auto type = read->getAttrOfType<TypeAttr>("semantic_type");
      if (!type ||
          !(getSemanticPackedWidth(type.getValue()) ||
            isa<semantic::RealType, semantic::ShortRealType,
                semantic::RealtimeType>(type.getValue())) ||
          isa<semantic::SVSolveBeforeConstraintOp,
              semantic::SVDisableSoftConstraintOp>(read->getParentOp()))
        return;
      reads.push_back({read, member});
    });
    // An inner read comes after the one that contains it.
    for (auto [read, member] : llvm::reverse(reads)) {
      Operation *source = symbolOfMember(member);
      Operation *receiver = getChildren(member).front();
      auto receiverType = receiver->getAttrOfType<TypeAttr>("semantic_type");
      auto handle =
          receiverType
              ? dyn_cast<semantic::ClassHandleType>(receiverType.getValue())
              : semantic::ClassHandleType{};
      auto receiverClass =
          handle
              ? semanticClasses.find(handle.getClassName().getLeafReference())
              : semanticClasses.end();
      if (receiverClass == semanticClasses.end())
        continue;
      // The objects in a random dynamic container are solved one by one, after
      // the constraints of this object.
      Operation *container = receiver;
      while (isa<semantic::SVElementSelectExpressionOp>(container))
        container = getChildren(container).front();
      SmallVector<semantic::SVClassTypeOp> receiverHierarchy;
      if (failed(collectClassHierarchy(receiverClass->second, receiverHierarchy,
                                       "randomization"))) {
        invalid = true;
        return true;
      }
      // One object can have both classes only if one of them extends the other.
      SmallVector<Attribute> excluded;
      for (const ClassElementContainer &candidate : classElementContainers)
        if (candidate.element.source == source &&
            candidate.source != symbolOfMember(container) &&
            (llvm::is_contained(candidate.element.lineage,
                                receiverClass->second) ||
             llvm::is_contained(receiverHierarchy,
                                candidate.element.lineage.back())))
          excluded.push_back(candidate.reference);
      if (!excluded.empty())
        sim::set<sim::metadata::RandomExcludedContainers>(
            member, builder.getArrayAttr(excluded));
      SmallVector<ArrayAttr> paths;
      SmallVector<NestedObjectPlan *> objects;
      auto addObject = [&](ArrayRef<semantic::SVClassTypeOp> classes,
                           ArrayAttr path, NestedObjectPlan *plan) {
        if (!llvm::is_contained(classes, receiverClass->second) ||
            !randomObjectVariables.contains({source, path}))
          return;
        paths.push_back(path);
        objects.push_back(plan);
      };
      addObject(hierarchy, rootObjectPath, nullptr);
      for (NestedObjectPlan &plan : nestedObjectPlans)
        addObject(plan.hierarchy, randomOwnerPaths.lookup(&plan), &plan);
      if (paths.empty()) {
        // No random object has the class of the handle.
        if (nestedRandomSources.contains(source))
          member->setAttr(comparedObjectAttrName, builder.getUnitAttr());
        continue;
      }
      auto createObject = [&](size_t index) {
        return createRandomObject(read, receiverType, objects[index]);
      };
      selectRandomObject(read, member, paths, createObject, builder);
    }
  }
  // A constraint may read a variable through a handle that repeats a class, as
  // in next.v > v. Plan that variable for the object at the handle too, so that
  // the comparison of the identities of objects decides which one it is: the
  // variable of an active object, or the value of an object whose handle
  // rand_mode() disables.
  if (!recursiveAliasGuards.empty())
    for (Operation *root : constraintRoots) {
      randomValueOwner = getNestedConstraintOwner(root);
      root->walk([&](Operation *expression) {
        auto member = getMemberSourceAndOwner(expression);
        if (!member || randomValueIndices.contains(*member))
          return;
        auto guard = llvm::find_if(
            recursiveAliasGuards, [&](const RecursiveAliasGuard &candidate) {
              return getObjectFieldPath(candidate.slot, candidate.path) ==
                     member->second;
            });
        if (guard == recursiveAliasGuards.end())
          return;
        auto ancestor = randomValueIndices.find(
            {member->first,
             getObjectFieldPath(
                 guard->slot,
                 ArrayRef(guard->path).take_front(guard->aliasDepth))});
        if (ancestor == randomValueIndices.end() ||
            properties[ancestor->second].isContainerSize)
          return;
        RandomProperty property = properties[ancestor->second];
        property.nestedObjectPath = guard->path;
        randomValueIndices[*member] = properties.size();
        randomPropertyWidths.push_back(property.width);
        properties.push_back(std::move(property));
      });
    }
  // An object that is not there has no variables to order, to distribute or to
  // discard soft constraints of.
  for (Operation *root : constraintRoots) {
    randomValueOwner = getNestedConstraintOwner(root);
    root->walk([&](semantic::SVSolveBeforeConstraintOp solve) {
      int64_t beforeCount = solve.getSolveCount();
      int64_t afterCount = solve.getAfterCount();
      for (auto [index, operand] : llvm::enumerate(getChildren(solve)))
        if (readsNoObject(operand)) {
          --(static_cast<int64_t>(index) < solve.getSolveCount() ? beforeCount
                                                                 : afterCount);
          operand->erase();
        }
      solve.setSolveCount(beforeCount);
      solve.setAfterCount(afterCount);
    });
    replaceInvalidVariableUses(root, readsNoObject, builder);
  }
  for (Operation *root : constraintRoots) {
    randomValueOwner = getNestedConstraintOwner(root);
    if (randomValueOwner)
      continue;
    root->walk([&](Operation *expression) {
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto source = reference
                        ? semanticSymbols.find(reference.getLeafReference())
                        : semanticSymbols.end();
      if (source == semanticSymbols.end() ||
          !nestedRandomSources.contains(source->second) ||
          getNestedMemberIndex(expression) || readsNoObject(expression) ||
          expression->hasAttr(comparedObjectAttrName) ||
          (!isa<semantic::SVMemberAccessExpressionOp>(expression) &&
           getRandomPropertyIndex(source->second)))
        return;
      emitError(getSemanticLocation(expression))
          << "global random object constraint requires a statically "
             "resolved active-object path";
      invalid = true;
    });
  }
  for (Operation *&root : constraintRoots) {
    randomValueOwner = getNestedConstraintOwner(root);
    auto isRandomRead = [&](Operation *node) {
      auto path = getRandomValuePath(node);
      return succeeded(path) && *path;
    };
    if (failed(guardRandomArrayIndices(root, isShadowReference, isRandomRead,
                                       builder))) {
      invalid = true;
      return true;
    }
  }
  randomValueOwner = nullptr;

  SmallVector<uint64_t> randomPropertyOffsets;
  uint64_t randomPropertyOffset = 0;
  for (const RandomProperty &property : properties) {
    randomPropertyOffsets.push_back(randomPropertyOffset);
    randomPropertyOffset += property.width;
  }
  bool hasPriorityCalls = false;
  for (Operation *root : constraintRoots)
    root->walk([&](semantic::SVCallExpressionOp call) {
      hasPriorityCalls |= !call.getIsSystemCall();
    });
  for (Operation *root : constraintRoots) {
    randomValueOwner = getNestedConstraintOwner(root);
    if (failed(freezeRandomConstraintPriorityInputs(
            root, randomPropertyOffsets, randomPropertyOffset, builder,
            getRandomValuePath,
            [&](Type type, unsigned ordinal) {
              return getRandomStructureField(type, ordinal);
            },
            hasPriorityCalls))) {
      invalid = true;
      return true;
    }
  }
  randomValueOwner = nullptr;

  // The classes of the object whose constraint is being expanded: the one
  // randomize() was called on, or a random object that it contains.
  auto constraintHierarchy = [&]() -> ArrayRef<semantic::SVClassTypeOp> {
    if (randomValueOwner)
      return randomValueOwner->hierarchy;
    return hierarchy;
  };
  auto resolveConstraintFunction = [&](semantic::SVCallExpressionOp function)
      -> FailureOr<RandomConstraintCallTarget> {
    if (function.getIsSystemCall()) {
      emitError(getSemanticLocation(function))
          << "system function calls in constraints are not executable yet";
      return failure();
    }
    auto reference =
        function->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto target =
        symbol == semanticSymbols.end()
            ? semantic::SVSubroutineSymbolOp{}
            : dyn_cast<semantic::SVSubroutineSymbolOp>(symbol->second);
    if (!target) {
      emitError(getSemanticLocation(function))
          << "constraint function does not resolve to a subroutine";
      return failure();
    }
    if (target.getSubroutineKind() != semantic::SVSubroutineKind::Function ||
        target.getIsConstructor().value_or(false) ||
        target.getIsBuiltin().value_or(false)) {
      emitError(getSemanticLocation(function))
          << "constraint calls require a SystemVerilog function or a pure DPI "
             "function";
      return failure();
    }
    if (target.getIsDpiImport().value_or(false) &&
        !target.getIsPure().value_or(false)) {
      emitImpureConstraintImport(function, target);
      return failure();
    }

    SmallVector<Operation *> callChildren = getChildren(function);
    if (callsThroughVirtualInterface(function))
      return resolveConstraintHelperReceiver(function, target,
                                             callChildren.front());
    semantic::SVClassTypeOp owner = getOwningClass(target);
    bool instanceMethod = owner && !target.getIsStatic().value_or(false);
    uint64_t argumentCount = function.getArgumentCount();
    if (argumentCount > callChildren.size()) {
      emitError(getSemanticLocation(function))
          << "constraint function has malformed argument metadata";
      return failure();
    }
    ArrayRef<Operation *> receiverChildren =
        ArrayRef(callChildren).drop_back(argumentCount);
    if (instanceMethod) {
      if (function.getHasThisClass()) {
        if (receiverChildren.size() != 1) {
          emitError(getSemanticLocation(function))
              << "constraint instance function has malformed receiver "
                 "metadata";
          return failure();
        }
        auto receiverRef =
            receiverChildren.front()->getAttrOfType<SymbolRefAttr>(
                "referenced_symbol");
        auto receiver =
            receiverRef ? semanticSymbols.find(receiverRef.getLeafReference())
                        : semanticSymbols.end();
        auto variable =
            receiver == semanticSymbols.end()
                ? semantic::SVVariableSymbolOp{}
                : dyn_cast<semantic::SVVariableSymbolOp>(receiver->second);
        // The `this` of the method that calls randomize() is a state handle.
        if (!variable || variable.getName().value_or("") != "this" ||
            !variable.getIsCompilerGenerated().value_or(false) ||
            receiverChildren.front()->hasAttr(localScopeAttrName))
          return resolveConstraintHelperReceiver(function, target,
                                                 receiverChildren.front());
      } else if (!receiverChildren.empty()) {
        emitError(getSemanticLocation(function))
            << "constraint instance function has unexpected receiver "
               "metadata";
        return failure();
      }
      if (!llvm::is_contained(constraintHierarchy(), owner)) {
        emitError(getSemanticLocation(function))
            << "constraint instance function has no compatible this";
        return failure();
      }
    } else if (!receiverChildren.empty() &&
               !(owner && function.getHasThisClass() &&
                 receiverChildren.size() == 1)) {
      // The object that qualifies a static method is not an argument of it.
      emitError(getSemanticLocation(function))
          << "constraint non-instance function has unexpected receiver "
             "metadata";
      return failure();
    }

    if (instanceMethod && target.getIsVirtual().value_or(false) &&
        !function.getIsSuperClass()) {
      auto slot = virtualMethodSlots.find(target);
      if (slot == virtualMethodSlots.end() || slot->second == UINT32_MAX) {
        emitError(getSemanticLocation(function))
            << "constraint virtual function has no executable dispatch "
               "slot";
        return failure();
      }
      for (semantic::SVClassTypeOp classType :
           llvm::reverse(constraintHierarchy())) {
        bool found = false;
        for (Operation *member : getChildren(classType)) {
          semantic::SVSubroutineSymbolOp candidate = getClassMethod(member);
          auto candidateSlot = virtualMethodSlots.find(candidate);
          if (candidate && candidateSlot != virtualMethodSlots.end() &&
              candidateSlot->second == slot->second) {
            target = candidate;
            found = true;
            break;
          }
        }
        if (found)
          break;
      }
    }
    return RandomConstraintCallTarget{target, {}};
  };

  auto isRandomContainerSizeCall = [&](semantic::SVCallExpressionOp call) {
    if (!call.getIsSystemCall() || call.getCalleeName() != "size")
      return false;
    SmallVector<Operation *> operands = getChildren(call);
    if (operands.size() != 1)
      return false;
    if (auto member = getStructureMemberIndex(operands.front()))
      return properties[*member].isContainerSize;
    auto reference =
        operands.front()->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    auto symbol = reference ? semanticSymbols.find(reference.getLeafReference())
                            : semanticSymbols.end();
    auto index = symbol == semanticSymbols.end()
                     ? randomIndices.end()
                     : randomIndices.find(symbol->second);
    return index != randomIndices.end() &&
           properties[index->second].isContainerSize;
  };
  // Whether `node` reads a property that this call does not change because its
  // argument list leaves out that property of the randomized object, or the
  // handle through which the object of the property is reached. Both are state
  // variables even when they are declared rand (IEEE 1800-2023 18.11, 18.11.1).
  auto isUnlistedProperty = [&](Operation *node) {
    if (!explicitPropertyList && !checkerOnly)
      return false;
    // The constraints of a random object that this one contains name its own
    // properties.
    bool ofRandomizedObject = false;
    for (Operation *current = node; current; current = current->getParentOp())
      if (llvm::is_contained(constraintRoots, current)) {
        ofRandomizedObject = !getNestedConstraintOwner(current);
        break;
      }
    if (!ofRandomizedObject)
      return false;
    auto symbolOf = [&](Operation *expression) -> Operation * {
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      return reference ? semanticSymbols.lookup(reference.getLeafReference())
                       : nullptr;
    };
    // Follow the handles to the one that the randomized object has.
    while (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(node)) {
      SmallVector<Operation *> parents = getChildren(member);
      if (parents.size() != 1)
        return false;
      Operation *base = parents.front();
      while (isa<semantic::SVElementSelectExpressionOp>(base))
        base = getChildren(base).front();
      auto variable =
          dyn_cast_or_null<semantic::SVVariableSymbolOp>(symbolOf(base));
      if (base->hasAttr(randomizedObjectAttrName) ||
          (variable && variable.getIsCompilerGenerated().value_or(false) &&
           variable.getName().value_or("") == "this" &&
           !base->hasAttr(localScopeAttrName)))
        break;
      node = base;
    }
    auto property =
        dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(symbolOf(node));
    return property && !explicitProperties.contains(property) &&
           isa<semantic::SVNamedValueExpressionOp,
               semantic::SVMemberAccessExpressionOp>(node);
  };
  // Whether `call` asks for the size, a key or the length of an array or string
  // that randomize() does not change, with arguments that it does not either.
  auto isStateQueryCall = [&](semantic::SVCallExpressionOp call) {
    if (!isContainerQueryMethod(call) || isRandomContainerSizeCall(call))
      return false;
    return !call->walk([&](Operation *node) {
                  auto reference =
                      node->getAttrOfType<SymbolRefAttr>("referenced_symbol");
                  Operation *source =
                      reference
                          ? semanticSymbols.lookup(reference.getLeafReference())
                          : nullptr;
                  auto property =
                      dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(
                          source);
                  bool random =
                      (property &&
                       property.getRandMode() != semantic::SVRandMode::None &&
                       !isUnlistedProperty(node)) ||
                      (source && randomIndices.contains(source)) ||
                      getStructureMemberIndex(node);
                  return random ? WalkResult::interrupt()
                                : WalkResult::advance();
                })
                .wasInterrupted();
  };
  if (failed(expandRandomConstraintFunctions(
          constraintRoots, semanticSymbols, builder, randomIndices,
          [&](semantic::SVCallExpressionOp expression) {
            // A reduction left unexpanded is over state the randomize call
            // does not write, which the plan captures as a value, along with
            // its with clause's item.index.
            return isRandomContainerSizeCall(expression) ||
                   isStateQueryCall(expression) ||
                   (expression.getIsSystemCall() &&
                    (isRandomConstraintSystemFunction(
                         expression.getCalleeName()) ||
                     isRandomArrayReductionMethod(expression.getCalleeName()) ||
                     expression.getCalleeName() == "index"));
          },
          resolveConstraintFunction, warnedDistributionItems,
          [&](Operation *root) {
            randomValueOwner = getNestedConstraintOwner(root);
          }))) {
    invalid = true;
    return true;
  }
  randomValueOwner = nullptr;

  uint64_t totalWidth = 0;
  for (const RandomProperty &property : properties) {
    if (property.width > UINT32_MAX - totalWidth) {
      emitError(getSemanticLocation(call))
          << "the executable randomization plan exceeds its 32-bit bit "
             "offset space";
      invalid = true;
      return true;
    }
    totalWidth += property.width;
  }

  for (Operation *root : constraintRoots) {
    root->walk([&](Operation *nested) {
      if (isa<semantic::SVExpressionConstraintOp>(nested))
        return;
      if (auto solve = dyn_cast<semantic::SVSolveBeforeConstraintOp>(nested)) {
        auto solveCount = solve->getAttrOfType<IntegerAttr>("solve_count");
        auto afterCount = solve->getAttrOfType<IntegerAttr>("after_count");
        SmallVector<Operation *> operands = getChildren(solve);
        if (solveCount && afterCount && !solveCount.getValue().isNegative() &&
            !afterCount.getValue().isNegative() &&
            solveCount.getValue().getActiveBits() <= 64 &&
            afterCount.getValue().getActiveBits() <= 64) {
          uint64_t beforeSize = solveCount.getValue().getZExtValue();
          uint64_t afterSize = afterCount.getValue().getZExtValue();
          if (beforeSize <= operands.size() &&
              afterSize == operands.size() - beforeSize) {
            for (Operation *before : ArrayRef(operands).take_front(beforeSize))
              for (Operation *after :
                   ArrayRef(operands).drop_front(beforeSize)) {
                auto beforeSymbol =
                    before->getAttrOfType<SymbolRefAttr>("referenced_symbol");
                auto afterSymbol =
                    after->getAttrOfType<SymbolRefAttr>("referenced_symbol");
                // Members of two objects have one symbol. Lowering compares
                // the variables that they are.
                if (beforeSymbol && beforeSymbol == afterSymbol &&
                    !isa<semantic::SVMemberAccessExpressionOp>(before) &&
                    !isa<semantic::SVMemberAccessExpressionOp>(after)) {
                  emitError(getSemanticLocation(solve))
                      << "solve before cannot order a property before itself";
                  invalid = true;
                  return;
                }
              }
          }
        }
        return;
      }
      if (isa<semantic::SVConstraintListOp, semantic::SVImplicationConstraintOp,
              semantic::SVConditionalConstraintOp,
              semantic::SVUniquenessConstraintOp,
              semantic::SVDisableSoftConstraintOp,
              semantic::SVForeachConstraintOp>(nested))
        return;
      if (nested->hasTrait<OpTrait::SemanticDeclarativeNode>() &&
          !isa<semantic::SVExpressionConstraintOp>(nested)) {
        emitError(getSemanticLocation(nested))
            << "constraint form is outside the executable hard-expression "
               "boundary: "
            << nested->getName();
        invalid = true;
        return;
      }
      auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
      if (nested->hasTrait<OpTrait::SemanticASTNode>() &&
          !isSupportedRandomConstraintExpression(nested) &&
          !(call && isRandomContainerSizeCall(call)) &&
          !(call && isStateQueryCall(call)) &&
          !(call && call.getIsSystemCall() &&
            (isRandomArrayReductionMethod(call.getCalleeName()) ||
             call.getCalleeName() == "index"))) {
        emitError(getSemanticLocation(nested))
            << "constraint expression is outside the total side-effect-free "
               "executable boundary: "
            << nested->getName();
        invalid = true;
      }
    });
  }

  SmallVector<Attribute> propertyAttrs;
  for (const RandomProperty &property : properties) {
    sim::RandomContainerSizeAttr containerSize;
    if (property.isContainerSize)
      containerSize = sim::RandomContainerSizeAttr::get(
          context, property.containerType, property.sizeConstraintMask,
          property.hasUnconditionalSizeConstraint);
    sim::RandomNestedObjectAttr nested;
    if (property.nestedObjectSlot)
      nested =
          nestedObject(property.nestedObjectSlot, property.nestedObjectType,
                       property.nestedObjectStorageType,
                       property.nestedModeIndex, property.nestedObjectPath);
    sim::RandomMemberStorageAttr member;
    FlatSymbolRefAttr elementModeField;
    std::optional<uint64_t> elementModeStorage;
    if (property.storagePath) {
      member = sim::RandomMemberStorageAttr::get(
          context, property.storagePath, property.storageType,
          property.parentModeMask, property.staticModeMask);
      elementModeField = property.structMember.getElementModeField();
      elementModeStorage = property.structMember.getElementModeStorage();
    }
    if (getFixedRandomArrayLayout(property.type)) {
      if (auto bitmap =
              sim::get<sim::metadata::RandomArrayModeField>(property.source))
        elementModeField = bitmap;
      if (auto storage = sim::get<sim::metadata::StaticRandomArrayModeStorage>(
              property.source))
        elementModeStorage = storage.getValue().getZExtValue();
    }
    std::optional<uint32_t> elementWidth;
    if (elementModeField || elementModeStorage)
      elementWidth = getFixedRandomArrayLayout(property.type)->elementWidth;
    sim::RandomCycleStateAttr cycle;
    if (property.isRandC) {
      Attribute key, position, domain;
      if (property.randcKeyField) {
        key = property.randcKeyField;
        position = property.randcPositionField;
        domain = property.structMember
                     ? property.structMember.getCycle().getDomain()
                     : randcDomainFieldSymbols.lookup(property.source);
      } else {
        key = property.randcKeyPath;
        position = property.randcPositionPath;
        domain =
            property.structMember
                ? property.structMember.getCycle().getDomain()
                : builder.getStringAttr(
                      staticRandCStatePaths.lookup(property.source).domain);
      }
      if (!key || !position || !domain) {
        emitError(getSemanticLocation(property.source))
            << "randc property has incomplete cyclic state";
        invalid = true;
        continue;
      }
      cycle = sim::RandomCycleStateAttr::get(context, key, position, domain);
    }
    std::optional<uint64_t> modeStorage;
    if (property.randomModeStorage)
      modeStorage = property.randomModeStorage.getValue().getZExtValue();
    sim::RandomContainerElementsAttr containerElements;
    if (property.containerElementsOf)
      containerElements = sim::RandomContainerElementsAttr::get(
          context, property.containerType, *property.containerElementsOf);
    propertyAttrs.push_back(sim::RandomPropertyAttr::get(
        context, property.field,
        property.field ? StringAttr{} : property.referencePath,
        /*symbol=*/{}, property.type, property.width, property.modeIndex,
        property.isSigned, property.isRandC, modeStorage, containerSize, nested,
        member, elementModeField, elementModeStorage, elementWidth, cycle,
        randomDomains(property.domains), containerElements));
  }
  sim::mark<sim::metadata::Randomize>(call);
  sim::set<sim::metadata::RandomReceiverIndex>(
      call, builder.getI32IntegerAttr(receiverIndex));
  sim::set<sim::metadata::RandomProperties>(
      call, builder.getArrayAttr(propertyAttrs));
  SmallVector<Attribute> containerPropertyAttrs;
  for (const RandomContainerProperty &property : containerProperties) {
    sim::RandomNestedObjectAttr nested;
    if (property.nestedObjectSlot)
      nested =
          nestedObject(property.nestedObjectSlot, property.nestedObjectType,
                       property.nestedObjectStorageType,
                       property.nestedModeIndex, property.nestedObjectPath);
    containerPropertyAttrs.push_back(sim::RandomContainerAttr::get(
        context, property.field, property.type, property.elementType,
        property.elementWidth, property.modeIndex, property.inertClassHandles,
        nested));
  }
  sim::set<sim::metadata::RandomContainerProperties>(
      call, builder.getArrayAttr(containerPropertyAttrs));
  SmallVector<Attribute> nestedConstraintModeAttrs;
  for (const NestedObjectPlan &plan : nestedObjectPlans) {
    if (plan.globalConstraintIndices.empty())
      continue;
    SmallVector<int64_t> indices(plan.globalConstraintIndices.begin(),
                                 plan.globalConstraintIndices.end());
    nestedConstraintModeAttrs.push_back(sim::RandomNestedConstraintsAttr::get(
        context,
        nestedObject(plan.slot, plan.concreteType, plan.storageType,
                     plan.outerModeIndex, plan.nestedObjectPath),
        builder.getDenseI64ArrayAttr(indices)));
  }
  sim::set<sim::metadata::RandomNestedConstraintModes>(
      call, builder.getArrayAttr(nestedConstraintModeAttrs));
  SmallVector<Attribute> nestedHookAttrs;
  SmallVector<const NestedObjectPlan *> hookPlans;
  for (const NestedObjectPlan &plan : nestedObjectPlans)
    if (plan.preHook || plan.postHook)
      hookPlans.push_back(&plan);
  llvm::stable_sort(hookPlans, [](const NestedObjectPlan *left,
                                  const NestedObjectPlan *right) {
    return left->nestedObjectPath.size() < right->nestedObjectPath.size();
  });
  for (const NestedObjectPlan *planPointer : hookPlans) {
    const NestedObjectPlan &plan = *planPointer;
    auto hookAttr =
        [&](semantic::SVSubroutineSymbolOp hook) -> sim::RandomizeHookAttr {
      FailureOr<sim::RandomizeHookAttr> frozen = freezeHook(hook);
      if (failed(frozen)) {
        invalid = true;
        return {};
      }
      return *frozen;
    };
    nestedHookAttrs.push_back(sim::RandomNestedHooksAttr::get(
        context,
        nestedObject(plan.slot, plan.concreteType, plan.storageType,
                     plan.outerModeIndex, plan.nestedObjectPath),
        hookAttr(plan.preHook), hookAttr(plan.postHook)));
  }
  sim::set<sim::metadata::RandomNestedHooks>(
      call, builder.getArrayAttr(nestedHookAttrs));
  SmallVector<Attribute> recursiveAliasGuardAttrs;
  for (const RecursiveAliasGuard &guard : recursiveAliasGuards)
    recursiveAliasGuardAttrs.push_back(sim::RandomAliasGuardAttr::get(
        context,
        nestedObject(guard.slot, guard.concreteType, guard.storageType,
                     guard.outerModeIndex, guard.path),
        guard.aliasDepth,
        guard.readsAncestor ? builder.getUnitAttr() : UnitAttr{}));
  sim::set<sim::metadata::RandomRecursiveAliasGuards>(
      call, builder.getArrayAttr(recursiveAliasGuardAttrs));
  sim::set<sim::metadata::RandomTotalWidth>(
      call, builder.getI64IntegerAttr(totalWidth));
  sim::set<sim::metadata::RandomConstraintCount>(
      call, builder.getI32IntegerAttr(constraintGroups.size()));
  auto isNestedPlanRandModeFixed = [&](const NestedObjectPlan &plan) {
    if (!isRandModeFixed(plan.rootProperty))
      return false;
    return llvm::all_of(plan.nestedObjectPath,
                        [&](const RandomObjectPathElement &element) {
                          return isRandModeFixed(element.source);
                        });
  };
  uint64_t fixedConstraintModes = 0;
  for (auto [index, group] : llvm::enumerate(constraintGroups))
    if (isConstraintModeFixed(group))
      fixedConstraintModes |= uint64_t{1} << index;
  // IEEE 1800-2023 18.8: disabling a rand object handle disables every
  // constraint block owned by that nested object and its descendants.
  for (const NestedObjectPlan &plan : nestedObjectPlans) {
    if (isNestedPlanRandModeFixed(plan))
      continue;
    for (unsigned globalIndex : plan.globalConstraintIndices)
      fixedConstraintModes &= ~(uint64_t{1} << globalIndex);
  }
  sim::set<sim::metadata::RandomFixedConstraintModes>(
      call, builder.getI64IntegerAttr(fixedConstraintModes));
  SmallVector<bool> fixedPropertyModes;
  fixedPropertyModes.reserve(properties.size());
  for (const RandomProperty &property : properties) {
    bool fixed = false;
    if (!checkerOnly) {
      if (explicitPropertyList) {
        fixed = true;
      } else if (auto sym = dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(
                     property.source)) {
        fixed = isRandModeFixed(sym);
        if (fixed && property.nestedObjectSlot) {
          auto ownerPlan = llvm::find_if(
              nestedObjectPlans, [&](const NestedObjectPlan &plan) {
                return plan.slot == property.nestedObjectSlot &&
                       objectPathsEqual(plan.nestedObjectPath,
                                        property.nestedObjectPath);
              });
          fixed = ownerPlan != nestedObjectPlans.end() &&
                  isNestedPlanRandModeFixed(*ownerPlan);
        }
      }
    }
    fixedPropertyModes.push_back(fixed);
  }
  sim::set<sim::metadata::RandomFixedPropertyModes>(
      call, builder.getDenseBoolArrayAttr(fixedPropertyModes));
  sim::set<sim::metadata::ConstraintModeStaticStorages>(
      call, builder.getDenseI64ArrayAttr(*staticConstraintStorages));

  // Property arguments name object fields; they are compile-time controls,
  // not expressions evaluated by the randomize call. Once their exact set
  // has been frozen, remove them so capture analysis does not mistake the
  // names for ordinary unit-local reads.
  if (explicitPropertyList) {
    for (Operation *argument : explicitPropertyArguments)
      argument->erase();
    call->setAttr("argument_count", builder.getI64IntegerAttr(1));
    call->setAttr("defaulted_arguments", builder.getDenseI64ArrayAttr({0}));
  }

  // Whether an expression is `this`, or calls a method on it implicitly.
  auto namesConstraintObject = [&](Operation *expression, Operation *symbol) {
    if (auto variable = dyn_cast<semantic::SVVariableSymbolOp>(symbol))
      return variable.getIsCompilerGenerated().value_or(false) &&
             variable.getName().value_or("") == "this";
    auto function = dyn_cast<semantic::SVSubroutineSymbolOp>(symbol);
    auto call = dyn_cast<semantic::SVCallExpressionOp>(expression);
    return function && call && !call.getHasThisClass() &&
           getOwningClass(function) && !function.getIsStatic().value_or(false);
  };
  auto annotateConstraint = [&](Operation *constraint) {
    NestedObjectPlan *frozenNestedOwner = getNestedConstraintOwner(constraint);
    randomValueOwner = frozenNestedOwner;
    constraint->walk([&](Operation *nested) {
      auto reference =
          nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      if (!reference)
        return;
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if ((!property ||
           property.getLifetime() != semantic::SVVariableLifetime::Static))
        if (auto field = classFieldSymbols.find(symbol->second);
            field != classFieldSymbols.end()) {
          sim::set<sim::metadata::ClassField>(nested, field->second);
          if (Type storageType =
                  classes.covergroupFieldStorageTypes.lookup(symbol->second))
            cov::set<cov::FieldStorageType>(nested, TypeAttr::get(storageType));
        }
      std::optional<unsigned> index =
          isa<semantic::SVMemberAccessExpressionOp>(nested)
              ? getNestedMemberIndex(nested)
              : resolveContainerElements(
                    nested, getRandomPropertyIndex(symbol->second));
      if (index && !sim::has<sim::metadata::RandomFunctionState>(nested)) {
        if (properties[*index].isContainerSize) {
          auto sizeCall = dyn_cast_or_null<semantic::SVCallExpressionOp>(
              nested->getParentOp());
          if (!sizeCall || sizeCall.getCalleeName() != "size") {
            // Shadow planning diagnosed the element reads it saw; a
            // member-access path to a container has no shadow.
            if (!diagnosedContainers.contains(*index))
              emitError(getSemanticLocation(nested))
                  << "constraints read the elements of a random dynamic "
                     "array or queue only through its own name";
            invalid = true;
          } else {
            sim::set<sim::metadata::RandomVariable>(
                sizeCall, builder.getI32IntegerAttr(*index));
          }
        } else {
          sim::set<sim::metadata::RandomVariable>(
              nested, builder.getI32IntegerAttr(*index));
        }
      } else if (frozenNestedOwner &&
                 (namesConstraintObject(nested, symbol->second) ||
                  (property &&
                   property.getLifetime() !=
                       semantic::SVVariableLifetime::Static &&
                   llvm::is_contained(frozenNestedOwner->hierarchy,
                                      getOwningClass(property))))) {
        nameRandomObject(nested, *frozenNestedOwner);
      }
      if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
              semantic::SVSpecparamSymbolOp>(symbol->second))
        copyConstantSymbolValue(nested, symbol->second);
    });
    constraint->walk([&](Operation *nested) {
      if (!sim::has<sim::metadata::RandomFunctionState>(nested)) {
        if (auto index = getStructureMemberIndex(nested)) {
          Operation *target = properties[*index].isContainerSize
                                  ? nested->getParentOp()
                                  : nested;
          sim::set<sim::metadata::RandomVariable>(
              target, builder.getI32IntegerAttr(*index));
          if (target != nested)
            return;
        }
      }
      if (sim::has<sim::metadata::RandomVariable>(nested))
        return;
      if (!isa<semantic::SVMemberAccessExpressionOp,
               semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp>(nested))
        return;
      FailureOr<std::optional<RandomConstraintPath>> path =
          getRandomValuePath(nested);
      if (failed(path)) {
        invalid = true;
        return;
      }
      if (!*path || !(**path).precise || (**path).isState)
        return;
      uint64_t globalOffset =
          randomPropertyOffsets[(**path).property] + (**path).offset;
      if (globalOffset > UINT32_MAX ||
          (**path).width > UINT32_MAX - globalOffset) {
        invalid = true;
        return;
      }
      sim::set<sim::metadata::RandomVariableBitOffset>(
          nested, builder.getI64IntegerAttr(globalOffset));
    });
    randomValueOwner = nullptr;
  };
  for (Operation *root : constraintRoots)
    annotateConstraint(root);
  return true;
}

} // namespace talos::simlowering
