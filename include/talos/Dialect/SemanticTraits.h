//===- SemanticTraits.h - Shared semantic IR invariants ----------*- C++
//-*-===//

#ifndef TALOS_DIALECT_SEMANTICTRAITS_H
#define TALOS_DIALECT_SEMANTICTRAITS_H

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/OpDefinition.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringRef.h"

#include <cstddef>
#include <cstdint>
#include <tuple>

namespace talos::ir::OpTrait {

/// Marks an elaborated SystemVerilog AST node: an attribute-and-region tree
/// node imported from the frontend. The `talos` dialect also owns lowered
/// value operations, so dialect membership alone does not identify the AST.
template <typename ConcreteType>
class SemanticASTNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, SemanticASTNode> {};

/// Marks a declarative semantic node family: constraints, assertion and
/// sequence expressions, coverage bins and covergroups, randsequence
/// productions, and class members. These describe properties to be solved,
/// checked, or sampled rather than a procedural statement and expression tree,
/// so a consumer that only executes procedural code must reject them
/// explicitly instead of silently ignoring them. The trait rides on the
/// generated category base classes, so nodes added by a later slang release
/// inherit it without updating any consumer.
template <typename ConcreteType>
class SemanticDeclarativeNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, SemanticDeclarativeNode> {
};

template <typename ConcreteType>
class SemanticExpressionNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, SemanticExpressionNode> {
};

template <typename ConcreteType>
class SemanticTimingNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, SemanticTimingNode> {};

template <typename ConcreteType>
class SemanticReferenceRootNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        SemanticReferenceRootNode> {};

template <typename ConcreteType>
class PatternVariableNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, PatternVariableNode> {};

template <typename ConcreteType>
class TaggedPatternNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, TaggedPatternNode> {};

template <typename ConcreteType>
class PatternBindingNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, PatternBindingNode> {};

template <typename ConcreteType>
class AggregateFieldNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, AggregateFieldNode> {};

template <typename ConcreteType>
class FormalArgumentNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, FormalArgumentNode> {};

template <typename ConcreteType>
class CoverageGroupNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoverageGroupNode> {};

template <typename ConcreteType>
class CoveragePointNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoveragePointNode> {};

template <typename ConcreteType>
class CoverageCrossNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoverageCrossNode> {};

template <typename ConcreteType>
class CoverageBinNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoverageBinNode> {};

template <typename ConcreteType>
class CoverageBlockEventNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoverageBlockEventNode> {
};

template <typename ConcreteType>
class CoverageClockingEventNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        CoverageClockingEventNode> {};

template <typename ConcreteType>
class CoverageOptionNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoverageOptionNode> {};

template <typename ConcreteType>
class CoverageSelectorNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType, CoverageSelectorNode> {};

template <typename ConcreteType>
class LexicalAssertionBody
    : public ::mlir::OpTrait::TraitBase<ConcreteType, LexicalAssertionBody> {};

/// Marks an upstream error-recovery sentinel that is inventoried for exhaustive
/// dispatch coverage but can never be persisted as valid semantic IR.
template <typename ConcreteType>
class RejectInvalidSemanticNode
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        RejectInvalidSemanticNode> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    return op->emitOpError(
        "represents an invalid semantic sentinel and cannot appear in IR");
  }
};

namespace detail {

size_t getSemanticChildCount(::mlir::Operation *op);
bool isSemanticExpression(::mlir::Operation &op);
std::tuple<size_t, bool, bool> getDirectCoverageTiming(::mlir::Operation *op);
::mlir::LogicalResult verifyCoverageOptionCount(::mlir::Operation *op,
                                                uint64_t expected);
::mlir::LogicalResult
verifyCoverageExpressionPrefix(::mlir::Operation *op, ::mlir::ArrayAttr roles,
                               ::llvm::ArrayRef<int64_t> expected);
::mlir::LogicalResult verifyCoverageBinMetadata(
    ::mlir::Operation *op, ::llvm::ArrayRef<int64_t> roles,
    ::llvm::ArrayRef<int64_t> setRanges, ::llvm::ArrayRef<int64_t> rangeItems,
    ::llvm::ArrayRef<int64_t> repeatKinds,
    ::llvm::ArrayRef<int64_t> hasRepeatFrom,
    ::llvm::ArrayRef<int64_t> hasRepeatTo, bool hasIff, bool hasNumberOfBins,
    bool hasSetCoverage, bool hasWith);
::mlir::LogicalResult verifySelectorChild(::mlir::Operation *op, size_t index,
                                          bool selector);
::mlir::LogicalResult verifySemanticReferenceGraph(::mlir::Operation *root);
::mlir::LogicalResult verifyLexicalAssertionBounds(::mlir::Operation *op,
                                                   ::mlir::Attribute bounds);
::mlir::LogicalResult verifySequenceRange(::mlir::Operation *op,
                                          ::llvm::StringRef label, bool present,
                                          bool unbounded, bool hasMinimum,
                                          bool hasMaximum,
                                          bool hasRequiredMetadata);

} // namespace detail

template <typename ConcreteType>
class VerifyCovergroupTypeMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCovergroupTypeMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    if (concrete.getConstructorFormals().size() !=
        concrete.getConstructorArgumentCount())
      return op->emitOpError(
          "constructor_formals must match constructor_argument_count");
    if (concrete.getSampleFormals().size() != concrete.getSampleFormalCount())
      return op->emitOpError("sample_formals must match sample_formal_count");
    // Inherited groups keep their base reference authoritative and do not
    // clone the base's timing subtree.
    int eventKind = static_cast<int>(concrete.getCoverageEventKind());
    auto [timingCount, isBlockEvent, isClockingEvent] =
        detail::getDirectCoverageTiming(op);
    bool hasTimingEvent = timingCount != 0;
    if (timingCount > 1)
      return op->emitOpError(
          "covergroup must contain at most one direct sampling timing child");
    if (eventKind != 4 && hasTimingEvent != concrete.getHasCoverageEvent())
      return op->emitOpError(
          "has_coverage_event must match the direct sampling timing child");
    if ((eventKind == 0 || eventKind == 2) && hasTimingEvent)
      return op->emitOpError(
          "none and custom-sample forms cannot contain a timing child");
    if (eventKind == 1 && (!hasTimingEvent || !isClockingEvent))
      return op->emitOpError(
          "clocking-event form requires one legal clocking-event timing child");
    if (eventKind == 3 && (!hasTimingEvent || !isBlockEvent))
      return op->emitOpError(
          "block-event form requires one block-event timing child");
    if (eventKind == 4 && hasTimingEvent)
      return op->emitOpError(
          "inherited sampling form cannot duplicate its base timing child");
    if (eventKind == 4 && !concrete.getBaseGroup())
      return op->emitOpError(
          "an inherited sampling form requires a base_group");
    if (eventKind != 4 && concrete.getBaseGroup())
      return op->emitOpError("base_group requires the inherited sampling form");
    return ::mlir::success();
  }
};

template <typename ConcreteType>
class VerifyCoverageOptionContainerMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageOptionContainerMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    return detail::verifyCoverageOptionCount(op, concrete.getOptionCount());
  }
};

template <typename ConcreteType>
class VerifyCoverpointMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverpointMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    ::llvm::SmallVector<int64_t, 2> roles{0};
    if (concrete.getHasIff())
      roles.push_back(1);
    if (::mlir::failed(detail::verifyCoverageExpressionPrefix(
            op, concrete.getExpressionRoles(), roles)))
      return ::mlir::failure();
    return detail::verifyCoverageOptionCount(op, concrete.getOptionCount());
  }
};

template <typename ConcreteType>
class VerifyCoverCrossMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverCrossMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    if (concrete.getTargetCount() < 2)
      return op->emitOpError("a cross requires at least two targets");
    if (concrete.getTargetSymbols().size() != concrete.getTargetCount())
      return op->emitOpError("target_symbols must match target_count");
    ::llvm::SmallVector<int64_t, 1> roles;
    if (concrete.getHasIff())
      roles.push_back(1);
    if (::mlir::failed(detail::verifyCoverageExpressionPrefix(
            op, concrete.getExpressionRoles(), roles)))
      return ::mlir::failure();
    return detail::verifyCoverageOptionCount(op, concrete.getOptionCount());
  }
};

template <typename ConcreteType>
class VerifyCoverageOptionMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageOptionMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    if (detail::getSemanticChildCount(op) != 1)
      return op->emitOpError(
          "must contain exactly one option value expression");
    if (!detail::isSemanticExpression(op->getRegion(0).front().front()))
      return op->emitOpError("option value child must be an expression");
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    int owner = static_cast<int>(concrete.getOwnerKind());
    int scope = static_cast<int>(concrete.getScopeKind());
    int option = static_cast<int>(concrete.getOptionKind());
    bool allowed = false;
    if (owner == 0)
      allowed = scope == 0 ? option >= 0 && option <= 10
                           : option == 1 || option == 2 || option == 3 ||
                                 (option >= 11 && option <= 14);
    else if (owner == 1)
      allowed = scope == 0
                    ? (option >= 1 && option <= 5) || option == 8
                    : option == 1 || option == 2 || option == 3 || option == 14;
    else if (owner == 2)
      allowed = scope == 0
                    ? (option >= 1 && option <= 4) || option == 6 || option == 7
                    : option == 1 || option == 2 || option == 3;
    if (!allowed)
      return op->emitOpError(
          "option is not legal for this coverage owner and option scope");
    return ::mlir::success();
  }
};

template <typename ConcreteType>
class VerifyCoverageBinMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageBinMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    return detail::verifyCoverageBinMetadata(
        op, concrete.getChildRoles(), concrete.getTransitionSetRangeCounts(),
        concrete.getTransitionRangeItemCounts(),
        concrete.getTransitionRangeRepeatKinds(),
        concrete.getTransitionRangeHasRepeatFrom(),
        concrete.getTransitionRangeHasRepeatTo(), concrete.getHasIff(),
        concrete.getHasNumberOfBins(), concrete.getHasSetCoverage(),
        concrete.getHasWith());
  }
};

template <typename ConcreteType>
class VerifyCoverageBlockEventMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageBlockEventMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    if (concrete.getEventKinds().size() != detail::getSemanticChildCount(op))
      return op->emitOpError(
          "event_kinds must have one entry per block event target");
    return ::mlir::success();
  }
};

template <typename ConcreteType>
class VerifyCoverageConditionSelectorMetadata
    : public ::mlir::OpTrait::TraitBase<
          ConcreteType, VerifyCoverageConditionSelectorMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    if (detail::getSemanticChildCount(op) != concrete.getIntersectCount())
      return op->emitOpError(
          "intersect_count must match intersect expression children");
    for (size_t i = 0; i < detail::getSemanticChildCount(op); ++i)
      if (::mlir::failed(detail::verifySelectorChild(op, i, false)))
        return ::mlir::failure();
    return ::mlir::success();
  }
};

template <typename ConcreteType>
class VerifyCoverageUnarySelectorMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageUnarySelectorMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    if (detail::getSemanticChildCount(op) != 1)
      return op->emitOpError("unary selector requires one selector child");
    return detail::verifySelectorChild(op, 0, true);
  }
};

template <typename ConcreteType>
class VerifyCoverageBinarySelectorMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageBinarySelectorMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    if (detail::getSemanticChildCount(op) != 2)
      return op->emitOpError("binary selector requires two selector children");
    return ::mlir::success(
        ::mlir::succeeded(detail::verifySelectorChild(op, 0, true)) &&
        ::mlir::succeeded(detail::verifySelectorChild(op, 1, true)));
  }
};

template <typename ConcreteType>
class VerifyCoverageSetSelectorMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageSetSelectorMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    size_t expected = 1 + concrete.getHasMatches();
    if (detail::getSemanticChildCount(op) != expected)
      return op->emitOpError(
          "set selector requires a set expression and optional matches child");
    for (size_t i = 0; i < expected; ++i)
      if (::mlir::failed(detail::verifySelectorChild(op, i, false)))
        return ::mlir::failure();
    return ::mlir::success();
  }
};

template <typename ConcreteType>
class VerifyCoverageWithSelectorMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageWithSelectorMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    size_t expected = 2 + concrete.getHasMatches();
    if (detail::getSemanticChildCount(op) != expected)
      return op->emitOpError(
          "with selector requires selector and filter children plus optional "
          "matches child");
    if (::mlir::failed(detail::verifySelectorChild(op, 0, true)))
      return ::mlir::failure();
    for (size_t i = 1; i < expected; ++i)
      if (::mlir::failed(detail::verifySelectorChild(op, i, false)))
        return ::mlir::failure();
    return ::mlir::success();
  }
};

template <typename ConcreteType>
class VerifyCoverageCrossIdSelectorMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCoverageCrossIdSelectorMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    if (detail::getSemanticChildCount(op) != 0)
      return op->emitOpError("cross identifier selector has no children");
    return ::mlir::success();
  }
};

/// Verifies the complete semantic reference graph once at its root. Coverage
/// relationships are deliberately resolved within that root, while generic
/// semantic references may fall back to the enclosing module. This keeps
/// independent semantic roots isolated without rejecting references to
/// module-sibling declarations.
template <typename ConcreteType>
class VerifySemanticReferenceGraph
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifySemanticReferenceGraph> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *root) {
    return detail::verifySemanticReferenceGraph(root);
  }
};

template <typename ConcreteType>
class VerifyLexicalSequenceDelays
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyLexicalSequenceDelays> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    for (::mlir::Attribute value : ::llvm::cast<ConcreteType>(op).getDelays()) {
      auto delay = ::llvm::cast<::mlir::DictionaryAttr>(value);
      if (auto bounds = delay.get("lexical_bounds")) {
        if (delay.contains("min") || delay.contains("max") ||
            delay.contains("is_unbounded"))
          return op->emitOpError("symbolic delay also has a numeric range");
        if (::mlir::failed(detail::verifyLexicalAssertionBounds(op, bounds)))
          return ::mlir::failure();
      }
    }
    return ::mlir::success();
  }
};

/// Checks the correlated optional fields used for assertion repetitions.
template <typename ConcreteType>
class VerifyRepetitionMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyRepetitionMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    if (auto bounds = concrete.getLexicalBoundsAttr()) {
      if (!concrete.getHasRepetition() || !concrete.getRepetitionKind() ||
          concrete.getRepetitionMin() || concrete.getRepetitionMax() ||
          concrete.getRepetitionIsUnbounded())
        return op->emitOpError("invalid symbolic repetition metadata");
      return detail::verifyLexicalAssertionBounds(op, bounds);
    }
    return detail::verifySequenceRange(
        op, "repetition", concrete.getHasRepetition(),
        concrete.getRepetitionIsUnbounded(),
        concrete.getRepetitionMin().has_value(),
        concrete.getRepetitionMax().has_value(),
        concrete.getRepetitionKind().has_value());
  }
};

/// Checks the correlated optional fields used for assertion sequence ranges.
template <typename ConcreteType>
class VerifySequenceRangeMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifySequenceRangeMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    if (auto bounds = concrete.getLexicalBoundsAttr()) {
      if (!concrete.getHasRange() || concrete.getRangeMin() ||
          concrete.getRangeMax() || concrete.getRangeIsUnbounded())
        return op->emitOpError("invalid symbolic property range metadata");
      return detail::verifyLexicalAssertionBounds(op, bounds);
    }
    return detail::verifySequenceRange(
        op, "range", concrete.getHasRange(), concrete.getRangeIsUnbounded(),
        concrete.getRangeMin().has_value(), concrete.getRangeMax().has_value(),
        /*hasRequiredMetadata=*/concrete.getHasRange());
  }
};

/// Checks the parallel arrays that describe a sequence or property signature.
template <typename ConcreteType>
class VerifyAssertionDeclarationMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyAssertionDeclarationMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    size_t count = concrete.getPortCount();
    if (concrete.getPortSymbols().size() != count ||
        concrete.getPortPaths().size() != count)
      return op->emitOpError()
             << "requires port metadata arrays to match port_count";
    return ::mlir::success();
  }
};

/// Checks the parallel arrays that describe an expanded assertion invocation.
template <typename ConcreteType>
class VerifyAssertionInvocationMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyAssertionInvocationMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    size_t argumentCount = concrete.getArgumentCount();
    if (concrete.getArgumentFormalSymbols().size() != argumentCount ||
        concrete.getArgumentFormalPaths().size() != argumentCount ||
        concrete.getArgumentKinds().size() != argumentCount)
      return op->emitOpError()
             << "requires argument metadata arrays to match argument_count";

    size_t localCount = concrete.getLocalVariableCount();
    if (concrete.getLocalVariableSymbols().size() != localCount ||
        concrete.getLocalVariablePaths().size() != localCount ||
        concrete.getLocalVariableHasInitializer().size() != localCount)
      return op->emitOpError()
             << "requires local variable metadata arrays to match "
                "local_variable_count";

    for (int64_t kind : concrete.getArgumentKinds())
      if (kind < 0 || kind > 2)
        return op->emitOpError()
               << "has invalid assertion actual argument kind " << kind;
    size_t initializedLocals = 0;
    for (int64_t hasInitializer : concrete.getLocalVariableHasInitializer()) {
      if (hasInitializer != 0 && hasInitializer != 1)
        return op->emitOpError()
               << "has invalid local variable initializer flag "
               << hasInitializer;
      initializedLocals += hasInitializer != 0;
    }
    if (concrete.getIsRecursiveProperty() && concrete.getHasExpandedBody())
      return op->emitOpError()
             << "cannot expand the body of a recursive property placeholder";

    // Slang emits a substituted assertion body first, followed by one child
    // for every actual (including a selected default), then the initializers
    // of local assertion variables. Keep that contract explicit: bounded AOT
    // consumers execute only the already-substituted first child and must not
    // accidentally evaluate the metadata copies of actuals a second time.
    size_t expectedChildren =
        argumentCount + initializedLocals +
        static_cast<size_t>(concrete.getHasExpandedBody());
    size_t actualChildren = detail::getSemanticChildCount(op);
    if (actualChildren != expectedChildren)
      return op->emitOpError()
             << "assertion invocation inventory describes " << expectedChildren
             << " children but body contains " << actualChildren;
    return ::mlir::success();
  }
};

/// Checks the resolved formal / actual metadata on an elaborated checker
/// instance. Actual kind uses the same expression / assertion / timing
/// encoding as sequence and property invocations.
template <typename ConcreteType>
class VerifyCheckerInstanceMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyCheckerInstanceMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    size_t count = concrete.getConnectionCount();
    if (concrete.getConnectionFormalSymbols().size() != count ||
        concrete.getConnectionFormalPaths().size() != count ||
        concrete.getConnectionActualKinds().size() != count ||
        concrete.getConnectionHasActual().size() != count ||
        concrete.getConnectionHasOutputInitial().size() != count ||
        concrete.getConnectionAttributeCounts().size() != count)
      return op->emitOpError()
             << "requires connection metadata arrays to match "
                "connection_count";

    for (int64_t kind : concrete.getConnectionActualKinds())
      if (kind < 0 || kind > 2)
        return op->emitOpError()
               << "has invalid checker actual argument kind " << kind;
    for (int64_t present : concrete.getConnectionHasActual())
      if (present < 0 || present > 1)
        return op->emitOpError()
               << "requires connection_has_actual entries to be boolean";
    for (int64_t present : concrete.getConnectionHasOutputInitial())
      if (present < 0 || present > 1)
        return op->emitOpError()
               << "requires connection_has_output_initial entries to be "
                  "boolean";
    for (int64_t attributeCount : concrete.getConnectionAttributeCounts())
      if (attributeCount < 0)
        return op->emitOpError()
               << "requires nonnegative connection attribute counts";
    return ::mlir::success();
  }
};

/// Checks the identities attached to a procedural checker instantiation
/// statement. The elaborated checker symbols themselves remain ordinary
/// symbol-table children of the surrounding procedural scope.
template <typename ConcreteType>
class VerifyProceduralCheckerMetadata
    : public ::mlir::OpTrait::TraitBase<ConcreteType,
                                        VerifyProceduralCheckerMetadata> {
public:
  static ::mlir::LogicalResult verifyTrait(::mlir::Operation *op) {
    ConcreteType concrete = ::llvm::cast<ConcreteType>(op);
    size_t count = concrete.getInstanceCount();
    if (concrete.getInstanceSymbols().size() != count ||
        concrete.getInstancePaths().size() != count)
      return op->emitOpError()
             << "requires instance metadata arrays to match instance_count";
    return ::mlir::success();
  }
};

} // namespace talos::ir::OpTrait

#endif // TALOS_DIALECT_SEMANTICTRAITS_H
