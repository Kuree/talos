//===- LowerUnitSystemCalls.cpp - Lower system-call semantics ----------===//

#include "LowerUnit.h"
#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/ClockedSample.h"
#include "talos/Dialect/UPF/UPFAttrs.h"
#include "talos/Dialect/UPF/UPFOps.h"

#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSwitch.h"
#include "llvm/Support/SaveAndRestore.h"

#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {
namespace {
std::optional<StringRef> getStaticNamedPath(Operation *op) {
  if (auto named = dyn_cast_or_null<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto hier =
          dyn_cast_or_null<semantic::SVHierarchicalValueExpressionOp>(op))
    return hier.getReferencedPath();
  return std::nullopt;
}

bool isRealConversion(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$itor", "$rtoi", "$bitstoreal", "$realtobits",
              "$bitstoshortreal", "$shortrealtobits"},
             true)
      .Default(false);
}

bool isRealMath(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$ceil",  "$floor", "$sqrt",  "$exp",  "$ln",   "$log10",
              "$pow",   "$atan2", "$hypot", "$sin",  "$cos",  "$tan",
              "$asin",  "$acos",  "$atan",  "$sinh", "$cosh", "$tanh",
              "$asinh", "$acosh", "$atanh"},
             true)
      .Default(false);
}

bool isEnumIterationMethod(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"first", "last", "next", "prev", "num"}, true)
      .Default(false);
}

bool needsExpressionHistoryDefault(Operation *expression) {
  return !getStaticNamedPath(expression).has_value() ||
         getConstantSpelling(expression).has_value() ||
         sim::has<sim::metadata::SampleDefaultConstant>(expression) ||
         sim::has<sim::metadata::SampleDefaultSnapshot>(expression) ||
         sim::has<sim::metadata::SampleDefaultDynamic>(expression) ||
         sim::has<sim::metadata::SampleDefaultCurrent>(expression);
}

enum class ConstantTruth { Unknown, False, True, Ambiguous };
enum class ConstantMatch { Unknown, NoMatch, Match };

std::optional<ParsedConstant> parseConstantPacked(Operation *expression,
                                                  unsigned width) {
  if (!expression || width == 0)
    return std::nullopt;
  if (FailureOr<std::optional<TwoStatePattern>> pattern =
          getTwoStatePattern(expression, width);
      succeeded(pattern) && *pattern)
    return ParsedConstant{(*pattern)->value, (*pattern)->unknown};
  std::optional<StringRef> spelling = getConstantSpelling(expression);
  if (!spelling)
    return std::nullopt;
  FailureOr<ParsedConstant> parsed =
      parseSVInteger(*spelling, width, getSemanticLocation(expression));
  if (failed(parsed))
    return std::nullopt;
  return *parsed;
}

ConstantTruth evaluateConstantCondition(Operation *expression) {
  if (!expression)
    return ConstantTruth::Unknown;
  auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
  if (!semanticType)
    return ConstantTruth::Unknown;
  if (std::optional<uint64_t> width =
          getSemanticPackedWidth(semanticType.getValue())) {
    if (*width == 0 || *width > std::numeric_limits<unsigned>::max())
      return ConstantTruth::Unknown;
    std::optional<ParsedConstant> parsed =
        parseConstantPacked(expression, static_cast<unsigned>(*width));
    if (!parsed)
      return ConstantTruth::Unknown;
    if (!(parsed->value & ~parsed->unknown).isZero())
      return ConstantTruth::True;
    return parsed->unknown.isZero() ? ConstantTruth::False
                                    : ConstantTruth::Ambiguous;
  }
  if (isa<semantic::RealType, semantic::ShortRealType, semantic::RealtimeType>(
          semanticType.getValue())) {
    std::optional<StringRef> spelling = getConstantSpelling(expression);
    if (!spelling)
      return ConstantTruth::Unknown;
    double value = 0.0;
    if (spelling->getAsDouble(value))
      return ConstantTruth::Unknown;
    return value != 0.0 ? ConstantTruth::True : ConstantTruth::False;
  }
  return ConstantTruth::Unknown;
}

bool isConstantExactOne(Operation *expression) {
  if (!expression)
    return false;
  auto semanticType = expression->getAttrOfType<TypeAttr>("semantic_type");
  std::optional<uint64_t> width =
      semanticType ? getSemanticPackedWidth(semanticType.getValue())
                   : std::nullopt;
  if (!width || *width == 0 || *width > std::numeric_limits<unsigned>::max())
    return false;
  std::optional<ParsedConstant> parsed =
      parseConstantPacked(expression, static_cast<unsigned>(*width));
  if (!parsed || !parsed->unknown.isZero())
    return false;
  if (isSignedExpression(expression) && parsed->value.isNegative())
    return false;
  return parsed->value.isOne();
}

ConstantMatch evaluateConstantCaseMatch(Operation *selector, Operation *label,
                                        semantic::SVCaseCondition kind) {
  if (kind == semantic::SVCaseCondition::Inside)
    return ConstantMatch::Unknown;
  if (std::optional<int64_t> selType = getTypeReferenceIdentity(selector)) {
    std::optional<int64_t> lblType = getTypeReferenceIdentity(label);
    if (!lblType)
      return ConstantMatch::Unknown;
    return *selType == *lblType ? ConstantMatch::Match : ConstantMatch::NoMatch;
  }
  auto selSemType = selector
                        ? selector->getAttrOfType<TypeAttr>("semantic_type")
                        : TypeAttr{};
  auto lblSemType =
      label ? label->getAttrOfType<TypeAttr>("semantic_type") : TypeAttr{};
  std::optional<uint64_t> selWidth =
      selSemType ? getSemanticPackedWidth(selSemType.getValue()) : std::nullopt;
  std::optional<uint64_t> lblWidth =
      lblSemType ? getSemanticPackedWidth(lblSemType.getValue()) : std::nullopt;
  if (!selWidth || !lblWidth || *selWidth == 0 || *selWidth != *lblWidth ||
      *selWidth > std::numeric_limits<unsigned>::max())
    return ConstantMatch::Unknown;
  unsigned width = static_cast<unsigned>(*selWidth);
  std::optional<ParsedConstant> sel = parseConstantPacked(selector, width);
  std::optional<ParsedConstant> lbl = parseConstantPacked(label, width);
  if (!sel || !lbl)
    return ConstantMatch::Unknown;
  APInt wildcard(width, 0);
  if (kind == semantic::SVCaseCondition::WildcardJustZ)
    wildcard = (sel->value & sel->unknown) | (lbl->value & lbl->unknown);
  else if (kind == semantic::SVCaseCondition::WildcardXOrZ)
    wildcard = sel->unknown | lbl->unknown;
  APInt care = ~wildcard;
  bool matched = ((sel->value ^ lbl->value) & care).isZero() &&
                 ((sel->unknown ^ lbl->unknown) & care).isZero();
  return matched ? ConstantMatch::Match : ConstantMatch::NoMatch;
}

/// Whether `cur` is guaranteed to be evaluated exactly once whenever `parent`
/// executes (IEEE 1800-2023 11.3.5, 12.4, 12.5, 12.7, 16.9.3).
bool isChildEvaluatedOnce(Operation *parent, Operation *cur,
                          Operation *clockControl) {
  if (isa<semantic::SVSubroutineSymbolOp, semantic::SVWhileLoopStatementOp,
          semantic::SVForeverLoopStatementOp,
          semantic::SVForeachLoopStatementOp, semantic::SVWaitStatementOp,
          semantic::SVWaitOrderStatementOp,
          semantic::SVRandSequenceStatementOp>(parent))
    return false;
  if (isa<semantic::SVDoWhileLoopStatementOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(parent);
    if (parts.size() != 2 || cur != parts[1])
      return false;
    ConstantTruth truth = evaluateConstantCondition(parts[0]);
    return truth == ConstantTruth::False || truth == ConstantTruth::Ambiguous;
  }
  if (isa<semantic::SVRepeatLoopStatementOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(parent);
    if (parts.size() != 2)
      return false;
    if (cur == parts[0])
      return true;
    return cur == parts[1] && isConstantExactOne(parts[0]);
  }
  if (auto forLoop = dyn_cast<semantic::SVForLoopStatementOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(forLoop);
    uint64_t initCount = forLoop.getInitializerCount();
    return initCount <= parts.size() &&
           llvm::is_contained(
               ArrayRef<Operation *>(parts).take_front(initCount), cur);
  }
  if (auto cond = dyn_cast<semantic::SVConditionalStatementOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(cond);
    ArrayRef<int64_t> patternFlags = cond.getConditionPatternFlags();
    size_t condCount = cond.getConditionCount();
    if (condCount == 0 || patternFlags.size() != condCount)
      return false;
    size_t conditionChildren = condCount;
    for (int64_t flag : patternFlags)
      conditionChildren += static_cast<size_t>(flag);
    size_t statementCount = 1 + static_cast<size_t>(cond.getHasElse());
    if (parts.size() != conditionChildren + statementCount)
      return false;
    bool allTrue = true;
    bool knownFalse = false;
    size_t childIndex = 0;
    for (size_t i = 0; i < condCount; ++i) {
      Operation *expr = parts[childIndex++];
      Operation *pattern = patternFlags[i] ? parts[childIndex++] : nullptr;
      if (cur == expr)
        return allTrue;
      if (cur == pattern)
        return false;
      if (pattern) {
        allTrue = false;
        break;
      }
      ConstantTruth truth = evaluateConstantCondition(expr);
      if (truth == ConstantTruth::True)
        continue;
      allTrue = false;
      if (truth == ConstantTruth::False || truth == ConstantTruth::Ambiguous)
        knownFalse = true;
      break;
    }
    if (cur == parts[conditionChildren])
      return allTrue;
    if (cond.getHasElse() && cur == parts[conditionChildren + 1])
      return knownFalse;
    return false;
  }
  if (auto caseStmt = dyn_cast<semantic::SVCaseStatementOp>(parent)) {
    auto layout = caseStmt.getLayout();
    if (!layout)
      return false;
    Operation *selector = layout->selector();
    if (cur == selector)
      return true;
    size_t itemCount = caseStmt.getItemCount();
    ArrayRef<Operation *> statements = layout->statements();
    for (size_t item = 0; item < itemCount; ++item) {
      for (Operation *label : layout->labels(item)) {
        if (cur == label)
          return true;
        ConstantMatch match = evaluateConstantCaseMatch(
            selector, label, caseStmt.getConditionKind());
        if (match == ConstantMatch::Match)
          return cur == statements[item];
        if (match == ConstantMatch::Unknown)
          return false;
      }
    }
    return caseStmt.getHasDefault() && cur == statements.back();
  }
  if (auto patternCase = dyn_cast<semantic::SVPatternCaseStatementOp>(parent)) {
    auto layout = patternCase.getLayout();
    if (!layout)
      return false;
    if (cur == layout->selector())
      return true;
    return patternCase.getItemCount() == 0 && patternCase.getHasDefault() &&
           cur == layout->statements().back();
  }
  if (auto randCase = dyn_cast<semantic::SVRandCaseStatementOp>(parent)) {
    auto layout = randCase.getLayout();
    if (!layout)
      return false;
    return llvm::is_contained(layout->weights(), cur);
  }
  if (auto immAssert =
          dyn_cast<semantic::SVImmediateAssertionStatementOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(immAssert);
    if (parts.empty())
      return false;
    if (cur == parts.front())
      return true;
    ConstantTruth truth = evaluateConstantCondition(parts.front());
    size_t index = 1;
    if (immAssert.getHasPassAction()) {
      if (index < parts.size() && cur == parts[index])
        return truth == ConstantTruth::True;
      ++index;
    }
    if (immAssert.getHasFailAction() && index < parts.size() &&
        cur == parts[index])
      return truth == ConstantTruth::False || truth == ConstantTruth::Ambiguous;
    return false;
  }
  if (auto tern = dyn_cast<semantic::SVConditionalExpressionOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(tern);
    ArrayRef<int64_t> patternFlags = tern.getConditionPatternFlags();
    size_t condCount = tern.getConditionCount();
    if (condCount == 0 || patternFlags.size() != condCount)
      return false;
    size_t conditionChildren = condCount;
    for (int64_t flag : patternFlags)
      conditionChildren += static_cast<size_t>(flag);
    if (parts.size() != conditionChildren + 2)
      return false;
    bool allTrue = true;
    bool knownFalse = false;
    size_t childIndex = 0;
    for (size_t i = 0; i < condCount; ++i) {
      Operation *expr = parts[childIndex++];
      Operation *pattern = patternFlags[i] ? parts[childIndex++] : nullptr;
      if (cur == expr)
        return allTrue;
      if (cur == pattern)
        return false;
      if (pattern) {
        allTrue = false;
        break;
      }
      ConstantTruth truth = evaluateConstantCondition(expr);
      if (truth == ConstantTruth::True)
        continue;
      allTrue = false;
      if (truth == ConstantTruth::False)
        knownFalse = true;
      break;
    }
    if (cur == parts[conditionChildren])
      return allTrue;
    if (cur == parts[conditionChildren + 1])
      return knownFalse;
    return false;
  }
  if (auto bin = dyn_cast<semantic::SVBinaryExpressionOp>(parent)) {
    using Bin = semantic::SVBinaryOperator;
    Bin kind = bin.getOperatorKind();
    if (kind == Bin::LogicalAnd || kind == Bin::LogicalOr ||
        kind == Bin::LogicalImplication) {
      SmallVector<Operation *> parts = getChildren(bin);
      if (parts.size() >= 2 && parts[1] == cur) {
        ConstantTruth truth = evaluateConstantCondition(parts[0]);
        return kind == Bin::LogicalOr ? truth == ConstantTruth::False
                                      : truth == ConstantTruth::True;
      }
    }
    return true;
  }
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(parent)) {
    if (call.getHasIteratorExpression()) {
      SmallVector<Operation *> parts = getChildren(call);
      if (!parts.empty() && parts.front() == cur)
        return false;
    }
    return true;
  }
  if (auto timed = dyn_cast<semantic::SVTimedStatementOp>(parent)) {
    SmallVector<Operation *> parts = getChildren(timed);
    return clockControl && parts.size() == 2 && parts[0] == clockControl &&
           parts[1] == cur;
  }
  return true;
}

bool isConditionallyEvaluatedInProcedure(Operation *op,
                                         Operation *clockControl) {
  Operation *cur = op;
  for (Operation *parent = op ? op->getParentOp() : nullptr; parent;
       cur = parent, parent = parent->getParentOp()) {
    if (isa<semantic::SVProceduralBlockSymbolOp,
            semantic::SVContinuousAssignSymbolOp>(parent))
      return false;
    if (!isChildEvaluatedOnce(parent, cur, clockControl))
      return true;
  }
  return false;
}

uint64_t historyValidityID(uint64_t siteID) {
  return stableCodeUnitID((Twine(siteID) + ".$history_valid").str());
}

// For history, the block event and the clock that triggers it occur in
// the same time step (14.10, 16.9.3). Use the frozen edge or the event of
// the block's monitor, just as for a global clock.
Operation *resolveHistoryClock(Operation *clock) {
  auto event = dyn_cast_or_null<semantic::SVSignalEventControlOp>(clock);
  if (!event || event.getHasIff())
    return clock;
  auto children = getChildren(event);
  if (children.size() == 1 && denotesClockingEvent(children.front()) &&
      children.front()->hasAttr(clockingEventPathAttrName))
    return children.front();
  return clock;
}

/// Effective gate for comparing two history calls: a provably always-true gate
/// counts the same ticks as an ungated call (IEEE 1800-2023 16.9.3).
Operation *normalizeHistoryGate(Operation *gate) {
  if (!gate || sim::has<sim::metadata::AlwaysTrueGate>(gate))
    return nullptr;
  return gate;
}

// The source location, node number and evaluator of each occurrence differ.
// Compare the actual operations, their types, operators and symbol identities.
// A call that can change state can give two answers even on the same tick.
static bool sameGateExpression(Operation *lhs, Operation *rhs) {
  for (Operation *op : {lhs, rhs})
    if (sim::has<sim::metadata::ClassField>(op) ||
        op->hasAttr(clockingAccessDirectionAttrName) ||
        op->hasAttr("talos.current_sampled_value"))
      return false;
  // Compare the denotation before the syntax. A hierarchical name can
  // denote the very same declaration as an unqualified name.
  if (auto path = getStaticNamedPath(lhs)) {
    if (!getStaticNamedPath(rhs))
      return false;
    if (auto id = sim::get<sim::metadata::DescriptorId>(lhs))
      return id == sim::get<sim::metadata::DescriptorId>(rhs) &&
             lhs->getAttr("semantic_type") == rhs->getAttr("semantic_type");
    return path == getStaticNamedPath(rhs);
  }
  if (lhs->getName() != rhs->getName())
    return false;
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(lhs))
    if (!sim::has<sim::metadata::RepeatableCall>(call) ||
        !sim::has<sim::metadata::RepeatableCall>(rhs))
      return false;
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(lhs))
    if (isIncrementOrDecrement(unary.getOperatorKind()))
      return false;
  if (isa<semantic::SVAssignmentExpressionOp>(lhs))
    return false;
  auto semanticAttribute = [](NamedAttribute attr) {
    StringRef name = attr.getName().getValue();
    return name != "node_id" && !name.starts_with("source_") &&
           name != "original_source_range" && !name.starts_with("simulation.");
  };
  if (!llvm::equal(llvm::make_filter_range(lhs->getAttrs(), semanticAttribute),
                   llvm::make_filter_range(rhs->getAttrs(), semanticAttribute)))
    return false;
  auto left = getChildren(lhs);
  auto right = getChildren(rhs);
  return left.size() == right.size() &&
         std::equal(left.begin(), left.end(), right.begin(),
                    sameGateExpression);
}

bool isSameHistoryGate(Operation *lhs, Operation *rhs) {
  lhs = normalizeHistoryGate(lhs);
  rhs = normalizeHistoryGate(rhs);
  return lhs == rhs || (lhs && rhs && sameGateExpression(lhs, rhs));
}

/// Whether two clocks are the same edge of the same static signal, or the same
/// clocking block / global clock event descriptor.
bool isSameSignalEdge(Operation *lhs, Operation *rhs) {
  if (lhs == rhs)
    return lhs;
  if (!lhs || !rhs)
    return false;
  if (auto lhsPath = lhs->getAttrOfType<StringAttr>(clockingEventPathAttrName),
      rhsPath = rhs->getAttrOfType<StringAttr>(clockingEventPathAttrName);
      lhsPath && rhsPath) {
    if (lhsPath != rhsPath)
      return false;
    auto lhsEdge =
        lhs->getAttrOfType<semantic::EdgeKindAttr>(clockingEventEdgeAttrName);
    auto rhsEdge =
        rhs->getAttrOfType<semantic::EdgeKindAttr>(clockingEventEdgeAttrName);
    return lhsEdge == rhsEdge &&
           lhs->hasAttr(clockingEventHasIffAttrName) ==
               rhs->hasAttr(clockingEventHasIffAttrName);
  }
  auto first = dyn_cast<semantic::SVSignalEventControlOp>(lhs);
  auto second = dyn_cast<semantic::SVSignalEventControlOp>(rhs);
  if (!first || !second || first.getEdgeKind() != second.getEdgeKind())
    return false;
  SmallVector<Operation *> firstChildren = getChildren(first);
  SmallVector<Operation *> secondChildren = getChildren(second);
  if (firstChildren.empty() || secondChildren.empty())
    return false;
  // Compare a clock expression the same way as an iff condition. In
  // particular, both occurrences may select the same net bit (16.9.3).
  if (!sameGateExpression(firstChildren.front(), secondChildren.front()))
    return false;
  if (first.getHasIff() != second.getHasIff())
    return false;
  if (!first.getHasIff())
    return true;
  if (firstChildren.size() != 2 || secondChildren.size() != 2)
    return false;
  return isSameHistoryGate(firstChildren[1], secondChildren[1]);
}

/// Whether the sampler of a history evaluates `expression` at each tick of the
/// clock (IEEE 1800-2023 16.9.3), instead of keeping its operands.
bool isEvaluatedAtTicks(Operation *expression) {
  return sim::has<sim::metadata::SampledObserver>(expression) &&
         sim::has<sim::metadata::Observer>(expression);
}

bool hasHistoryClockDescriptor(Operation *clock) {
  auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(clock);
  return clock && (denotesClockingEvent(clock) ||
                   (call && isGlobalSampledFunction(call.getCalleeName())));
}

bool hasComputedOperand(semantic::SVSignalEventControlOp event) {
  return event && llvm::any_of(getChildren(event), [](Operation *operand) {
           return !getStaticNamedPath(operand).has_value() ||
                  operand->hasAttr(clockingAccessDirectionAttrName) ||
                  sim::has<sim::metadata::ClassField>(operand);
         });
}
bool needsSampleClockObserver(semantic::SVSignalEventControlOp event) {
  return hasComputedOperand(event) ||
         (event && llvm::any_of(getChildren(event), [](Operation *operand) {
            // As in UnitLowering::hasConditionHandle.
            FailureOr<Type> type = getNormalizedSemanticType(operand);
            return succeeded(type) && isa<FloatType>(*type);
          }));
}
} // namespace

static DictionaryAttr getSampleCapture(sim::SimFuncOp function, Value value,
                                       bool allowEvent) {
  if (auto storage = value.getDefiningOp<sim::SimContextStorageOp>()) {
    OpBuilder builder(function.getContext());
    return captureMetadata(builder, sim::CaptureKind::Storage,
                           storage.getIdAttr().getValue().getZExtValue());
  }
  if (auto net = value.getDefiningOp<sim::SimContextNetOp>()) {
    OpBuilder builder(function.getContext());
    return captureMetadata(builder, sim::CaptureKind::Net,
                           net.getIdAttr().getValue().getZExtValue());
  }
  if (allowEvent)
    if (auto event = value.getDefiningOp<sim::SimContextEventOp>()) {
      OpBuilder builder(function.getContext());
      return captureMetadata(builder, sim::CaptureKind::Event,
                             event.getIdAttr().getValue().getZExtValue());
    }
  auto argument = dyn_cast<BlockArgument>(value);
  if (!argument || argument.getOwner() != &function.getBody().front())
    return {};
  DictionaryAttr attrs = function.getArgAttrDict(argument.getArgNumber());
  auto kind = attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(
                          attrs.get(sim::metadata::CaptureKind::getNameStr()))
                    : sim::CaptureKindAttr{};
  IntegerAttr descriptor =
      attrs
          ? attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr())
          : IntegerAttr{};
  if (!kind || !descriptor ||
      (kind.getValue() != sim::CaptureKind::Storage &&
       kind.getValue() != sim::CaptureKind::Net &&
       !(allowEvent && kind.getValue() == sim::CaptureKind::Event)))
    return {};
  return attrs;
}

DictionaryAttr UnitLowering::getSignalCapture(Value value) {
  return getSampleCapture(function, value, /*allowEvent=*/false);
}

std::optional<UnitLowering::StaticClockedSubelement>
UnitLowering::extractStaticClockedSubelement(Operation *expression) {
  if (!isa_and_nonnull<semantic::SVElementSelectExpressionOp,
                       semantic::SVMemberAccessExpressionOp>(expression))
    return std::nullopt;
  FailureOr<Type> leafType = queryNormalizedSemanticType(expression);
  if (failed(leafType) || !isClockedSampleLeafType(*leafType))
    return std::nullopt;
  SmallVector<int64_t, 4> reversedOrdinals;
  Operation *cursor = expression;
  Type expectedType = *leafType;
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVMemberAccessExpressionOp>(cursor)) {
    SmallVector<Operation *> children = getChildren(cursor);
    if (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(cursor)) {
      if (children.size() != 1 || getConstantSpelling(member) ||
          sim::has<sim::metadata::StaticClassProperty>(member) ||
          sim::has<sim::metadata::ClassField>(member) ||
          member->hasAttr("virtual_interface_clocking") ||
          member->hasAttr("virtual_interface_clocking_block_event"))
        return std::nullopt;
      FailureOr<Type> baseType = queryNormalizedSemanticType(children.front());
      if (failed(baseType) ||
          !isa<sim::UnpackedStructType, sim::PackedStructType>(*baseType))
        return std::nullopt;
      auto ordinalAttr = member->getAttrOfType<IntegerAttr>("field_ordinal");
      if (!ordinalAttr || ordinalAttr.getValue().isNegative() ||
          ordinalAttr.getValue().getActiveBits() > 32)
        return std::nullopt;
      unsigned ordinal = ordinalAttr.getValue().getZExtValue();
      if (ordinal >= sim::getAggregateNumElements(*baseType) ||
          sim::getAggregateElementType(*baseType, ordinal) != expectedType)
        return std::nullopt;
      reversedOrdinals.push_back(static_cast<int64_t>(ordinal));
      expectedType = *baseType;
      cursor = children.front();
      continue;
    }
    if (children.size() != 2)
      return std::nullopt;
    FailureOr<Type> baseType = queryNormalizedSemanticType(children.front());
    // A constant element of a packed array has its own static prefix
    // too. Keep that element through sampling so other bits do not wake
    // the history's readers (9.2.2.2.1, 11.5.3, 16.9.3).
    if (failed(baseType) ||
        !isa<sim::UnpackedArrayType, sim::PackedArrayType>(*baseType))
      return std::nullopt;
    std::optional<int64_t> constantIndex;
    if (std::optional<StringRef> spelling = getConstantSpelling(children[1])) {
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(*spelling, 64, getSemanticLocation(children[1]));
      if (failed(parsed) || !parsed->unknown.isZero())
        return std::nullopt;
      constantIndex = isSignedNode(children[1])
                          ? parsed->value.getSExtValue()
                          : static_cast<int64_t>(parsed->value.getZExtValue());
    } else if (auto idxNamed =
                   dyn_cast<semantic::SVNamedValueExpressionOp>(children[1]);
               idxNamed &&
               automaticLocals.contains(idxNamed.getReferencedPath())) {
      // A local automatic variable initialized to a constant and never written
      // in its declaring block always selects the same static element
      // (IEEE 1800-2023 16.5.1, 16.9.3).
      StringRef idxPath = idxNamed.getReferencedPath();
      Value localRef = lvalues.lookup(idxPath);
      auto alloc = localRef ? localRef.getDefiningOp<sim::SimRefAllocOp>()
                            : sim::SimRefAllocOp{};
      std::optional<int64_t> initVal;
      if (alloc) {
        if (auto c = alloc.getInitialValue().getDefiningOp<arith::ConstantOp>())
          if (auto intAttr = dyn_cast<IntegerAttr>(c.getValue()))
            initVal =
                isSignedNode(idxNamed)
                    ? intAttr.getValue().sextOrTrunc(64).getSExtValue()
                    : static_cast<int64_t>(
                          intAttr.getValue().zextOrTrunc(64).getZExtValue());
      }
      if (initVal) {
        Operation *declScope = nullptr;
        for (Operation *parent = idxNamed->getParentOp(); parent && !declScope;
             parent = parent->getParentOp()) {
          if (isa<semantic::SVBlockStatementOp>(parent)) {
            parent->walk([&](semantic::SVVariableDeclStatementOp decl) {
              if (decl.getReferencedPath() == idxPath)
                declScope = parent;
            });
          }
        }
        bool mutated = !declScope;
        if (declScope) {
          declScope->walk([&](Operation *nested) {
            if (mutated)
              return;
            auto mentionsIdx = [&](Operation *subtree) {
              bool found = false;
              subtree->walk([&](semantic::SVNamedValueExpressionOp ref) {
                if (ref.getReferencedPath() == idxPath)
                  found = true;
              });
              return found;
            };
            auto writesIdx = [&](auto &self, Operation *lhs) -> bool {
              if (auto ref = dyn_cast<semantic::SVNamedValueExpressionOp>(lhs))
                return ref.getReferencedPath() == idxPath;
              if (isa<semantic::SVElementSelectExpressionOp,
                      semantic::SVRangeSelectExpressionOp,
                      semantic::SVMemberAccessExpressionOp>(lhs)) {
                SmallVector<Operation *> parts = getChildren(lhs);
                return !parts.empty() && self(self, parts.front());
              }
              if (isa<semantic::SVConcatenationExpressionOp,
                      semantic::SVStreamingConcatenationExpressionOp>(lhs)) {
                return llvm::any_of(getChildren(lhs), [&](Operation *part) {
                  return self(self, part);
                });
              }
              return mentionsIdx(lhs);
            };
            if (auto assign =
                    dyn_cast<semantic::SVAssignmentExpressionOp>(nested)) {
              SmallVector<Operation *> parts = getChildren(assign);
              if (!parts.empty() && writesIdx(writesIdx, parts.front()))
                mutated = true;
            } else if (auto unary =
                           dyn_cast<semantic::SVUnaryExpressionOp>(nested)) {
              using Unary = semantic::SVUnaryOperator;
              Unary kind = unary.getOperatorKind();
              if ((kind == Unary::Preincrement || kind == Unary::Predecrement ||
                   kind == Unary::Postincrement ||
                   kind == Unary::Postdecrement) &&
                  mentionsIdx(unary))
                mutated = true;
            } else if (auto call =
                           dyn_cast<semantic::SVCallExpressionOp>(nested)) {
              if (call.getHasOutputArguments() && mentionsIdx(call))
                mutated = true;
            }
          });
        }
        if (!mutated)
          constantIndex = *initVal;
      }
    }
    if (!constantIndex)
      return std::nullopt;
    auto ordinal = sim::getArrayElementOrdinal(*baseType, *constantIndex);
    if (!ordinal ||
        sim::getAggregateElementType(*baseType, *ordinal) != expectedType)
      return std::nullopt;
    reversedOrdinals.push_back(*ordinal);
    expectedType = *baseType;
    cursor = children.front();
  }
  std::optional<StringRef> rootPath = getStaticNamedPath(cursor);
  if (!rootPath || reversedOrdinals.empty() ||
      sim::has<sim::metadata::ClassField>(cursor) ||
      cursor->hasAttr(clockingAccessDirectionAttrName) ||
      cursor->hasAttr("talos.current_sampled_value") ||
      coverageInputs.lookup(*rootPath).formal)
    return std::nullopt;
  Value bound;
  if (auto node = cursor->getAttrOfType<IntegerAttr>("node_id"))
    bound = nodeLvalues.lookup(node.getValue().getZExtValue());
  if (!bound)
    bound = lvalues.lookup(*rootPath);
  if (!bound)
    bound = values.lookup(*rootPath);
  if (!bound || !getSignalCapture(bound) ||
      currentValueReferences.contains(bound))
    return std::nullopt;
  SmallVector<int64_t, 4> ordinals(reversedOrdinals.rbegin(),
                                   reversedOrdinals.rend());
  return StaticClockedSubelement{cursor, std::move(ordinals), *leafType};
}

bool UnitLowering::canBindStaticObserver(Operation *operand) {
  if (!operand || !sim::has<sim::metadata::Observer>(operand))
    return false;
  auto capturePaths = sim::get<sim::metadata::ObserverCaptures>(operand);
  auto dependencyPaths = sim::get<sim::metadata::ObserverDependencies>(operand);
  if (!capturePaths || !dependencyPaths)
    return false;
  auto isStaticBinding = [&](Attribute attr) {
    auto path = dyn_cast<StringAttr>(attr);
    if (!path)
      return false;
    Value value = values.lookup(path.getValue());
    if (!value)
      value = lvalues.lookup(path.getValue());
    return value && getSampleCapture(function, value, /*allowEvent=*/true);
  };
  // The sampler evaluates such an expression at each tick and waits for none of
  // its variables.
  return llvm::all_of(capturePaths, isStaticBinding) &&
         (isEvaluatedAtTicks(operand) ||
          llvm::all_of(dependencyPaths, isStaticBinding));
}

FailureOr<sim::SimObserverBindOp>
UnitLowering::combineConditionObservers(sim::SimObserverBindOp first,
                                        sim::SimObserverBindOp second,
                                        Location location) {
  SmallVector<Value> combinedCaptures;
  SmallVector<unsigned> firstIndices;
  SmallVector<unsigned> secondIndices;
  auto addCapture = [&](Value capture) -> unsigned {
    for (auto [idx, existing] : llvm::enumerate(combinedCaptures))
      if (existing == capture)
        return idx;
    combinedCaptures.push_back(capture);
    return combinedCaptures.size() - 1;
  };
  for (Value capture : first.getCaptures())
    firstIndices.push_back(addCapture(capture));
  for (Value capture : second.getCaptures())
    secondIndices.push_back(addCapture(capture));

  SmallVector<Value> combinedValues(combinedCaptures.begin(),
                                    combinedCaptures.end());
  auto addDep = [&](Value dep) {
    if (!llvm::is_contained(combinedValues, dep))
      combinedValues.push_back(dep);
  };
  for (Value dep : first.getDependencies())
    addDep(dep);
  for (Value dep : second.getDependencies())
    addDep(dep);

  SmallVector<Type> captureTypes;
  captureTypes.reserve(combinedCaptures.size());
  for (Value capture : combinedCaptures)
    captureTypes.push_back(capture.getType());

  std::string key =
      (Twine(first.getEvaluator()) + "|" + Twine(second.getEvaluator())).str();
  for (unsigned idx : firstIndices)
    key += (Twine("|f:") + Twine(idx)).str();
  for (unsigned idx : secondIndices)
    key += (Twine("|s:") + Twine(idx)).str();
  uint64_t hash = stableCodeUnitID((Twine("$clocked_cond|") + key).str());
  std::string identity =
      (function.getSymName() + ".$clocked_cond." + Twine(hash)).str();

  sim::SimFuncOp evaluator =
      outlineObserver(identity, "sampled clock condition", captureTypes,
                      builder.getI1Type(), ObserverResult::Truth, location);
  Block &entry = evaluator.getBody().front();
  Block *checkSecond = new Block();
  Block *done = new Block();
  done->addArgument(builder.getI1Type(), location);
  evaluator.getBody().push_back(checkSecond);
  evaluator.getBody().push_back(done);

  OpBuilder evalBuilder = OpBuilder::atBlockEnd(&entry);
  SmallVector<Value> firstArgs{entry.getArgument(0)};
  for (unsigned idx : firstIndices)
    firstArgs.push_back(entry.getArgument(idx + 1));
  Value firstResult =
      sim::SimCallOp::create(
          evalBuilder, location, TypeRange{builder.getI1Type()},
          first.getEvaluatorAttr(), firstArgs, ArrayAttr{}, ArrayAttr{})
          .getResult(0);
  cf::CondBranchOp::create(evalBuilder, location, firstResult, checkSecond,
                           ValueRange{}, done, ValueRange{firstResult});

  evalBuilder.setInsertionPointToEnd(checkSecond);
  SmallVector<Value> secondArgs{entry.getArgument(0)};
  for (unsigned idx : secondIndices)
    secondArgs.push_back(entry.getArgument(idx + 1));
  Value secondResult =
      sim::SimCallOp::create(
          evalBuilder, location, TypeRange{builder.getI1Type()},
          second.getEvaluatorAttr(), secondArgs, ArrayAttr{}, ArrayAttr{})
          .getResult(0);
  cf::BranchOp::create(evalBuilder, location, done, ValueRange{secondResult});

  evalBuilder.setInsertionPointToEnd(done);
  sim::SimReturnOp::create(evalBuilder, location,
                           ValueRange{done->getArgument(0)});
  sim::mark<sim::metadata::Lowered>(evaluator);

  Type observerType =
      sim::ObserverType::get(function.getContext(), builder.getI1Type());
  return sim::SimObserverBindOp::create(
      builder, location, observerType,
      FlatSymbolRefAttr::get(evaluator.getSymNameAttr()), combinedValues,
      builder.getI32IntegerAttr(combinedCaptures.size()));
}

static Type externalRootType(DictionaryAttr read) {
  if (auto type = read.getAs<TypeAttr>("root_type"))
    return type.getValue();
  return read.getAs<TypeAttr>("type").getValue();
}

// Selections use declaration ordinals. A net view must name one complete
// element of its parent, including at each level of a nested array.
static Value selectSamplePart(OpBuilder &builder, Location loc, Value root,
                              ArrayRef<int64_t> indices, Type type) {
  if (indices.empty())
    return root;
  auto *context = builder.getContext();
  if (isa<sim::RefType>(root.getType()))
    return sim::SimRefSubelementOp::create(
        builder, loc, sim::RefType::get(context, type), root,
        builder.getDenseI64ArrayAttr(indices));
  Type parent = cast<sim::NetType>(root.getType()).getElementType();
  for (int64_t index : indices) {
    auto part = sim::getAggregateProvenanceSubelement(parent, index);
    if (!part)
      return {};
    parent = sim::getAggregateElementType(parent, index);
    root = sim::SimNetExtractOp::create(
        builder, loc, sim::NetType::get(context, parent), root,
        builder.getI64IntegerAttr(part->first));
  }
  return root;
}

FailureOr<Value> UnitLowering::emitSampleExternalDefault(
    OpBuilder &targetBuilder, Value context, DictionaryAttr read,
    Location location) {
  Type type = cast<TypeAttr>(read.get("type")).getValue();
  if (auto snapshotID = read.getAs<IntegerAttr>("default_snapshot")) {
    Value snapshot = sim::SimContextStorageOp::create(
        targetBuilder, location,
        sim::RefType::get(targetBuilder.getContext(), externalRootType(read)),
        context, snapshotID);
    if (auto indices = read.getAs<DenseI64ArrayAttr>("indices"))
      snapshot = selectSamplePart(targetBuilder, location, snapshot,
                                  indices.asArrayRef(), type);
    return sim::SimRefLoadOp::create(targetBuilder, location, type, snapshot)
        .getResult();
  }
  if (read.contains("default_dynamic"))
    return emitError(location)
               << "cannot sample the initial value of '"
               << read.getAs<StringAttr>("name").getValue() << "'",
           failure();
  auto spelling = read.getAs<StringAttr>("default_constant");
  if (!spelling)
    return createDefaultValue(targetBuilder, location, type);
  Type scalarType = sim::getPackedScalarType(type);
  auto width = sim::getPackedWidth(type);
  if (!scalarType || !width)
    return emitError(location)
               << "cannot sample the initial value of '"
               << read.getAs<StringAttr>("name").getValue() << "'",
           failure();
  auto parsed = parseSVInteger(spelling.getValue(), *width, location);
  if (failed(parsed))
    return failure();
  Value value;
  if (auto integer = dyn_cast<IntegerType>(scalarType))
    value = arith::ConstantOp::create(
        targetBuilder, location, integer,
        targetBuilder.getIntegerAttr(integer, parsed->value & ~parsed->unknown));
  else {
    auto planeType = targetBuilder.getIntegerType(*width);
    value = sim::SimLogicConstantOp::create(
        targetBuilder, location, scalarType,
        targetBuilder.getIntegerAttr(planeType, parsed->value),
        targetBuilder.getIntegerAttr(planeType, parsed->unknown));
  }
  if (value.getType() == type)
    return value;
  return sim::SimPackedUnflattenOp::create(targetBuilder, location, type, value)
      .getResult();
}

FailureOr<UnitLowering::PreparedClockedSample>
UnitLowering::prepareAlternateClockSample(
    Operation *expression, DictionaryAttr externalDescriptor,
    const ChainedClockedSource *chainedSource, Operation *gateExpression,
    Operation *clock, uint64_t depth, Location location) {
  llvm::SaveAndRestore sampling(samplingFunctionOperand, true);
  gateExpression = normalizeHistoryGate(gateExpression);
  clock = resolveHistoryClock(clock);
  auto event = dyn_cast<semantic::SVSignalEventControlOp>(clock);
  bool descriptorClock = hasHistoryClockDescriptor(clock);
  if (!event && !descriptorClock)
    return emitError(location) << "sampled value has no static clock",
           failure();

  SmallVector<Operation *> clockChildren;
  Operation *clockExpression = nullptr;
  Operation *clockCondition = nullptr;
  semantic::EdgeKind edge = semantic::EdgeKind::Change;
  StringAttr clockPath;
  bool usesClockingEvent = false;
  if (event) {
    clockChildren = getChildren(event);
    size_t expectedClockChildren = event.getHasIff() ? 2 : 1;
    if (clockChildren.size() != expectedClockChildren)
      return emitError(location) << "sampled value has a malformed clock",
             failure();
    clockExpression = clockChildren.front();
    clockCondition = event.getHasIff() ? clockChildren[1] : nullptr;
    edge = event.getEdgeKind();
  } else {
    clockPath = clock->getAttrOfType<StringAttr>(clockingEventPathAttrName);
    auto frozenEdge =
        clock->getAttrOfType<semantic::EdgeKindAttr>(clockingEventEdgeAttrName);
    usesClockingEvent = clock->hasAttr(clockingEventMonitorRequiredAttrName) ||
                        clock->hasAttr(clockingEventListAttrName);
    if (!clock->hasAttr(clockingBlockEventAttrName) || !clockPath ||
        !frozenEdge ||
        (!usesClockingEvent && clock->hasAttr(clockingEventHasIffAttrName)))
      return emitError(location)
                 << "global sampled values currently require one direct "
                    "global clock signal without iff",
             failure();
    edge = frozenEdge.getValue();
  }
  auto isPackedCondition = [](Type type) {
    return type && isa<sim::LogicType, IntegerType>(type);
  };
  bool barePackedGate = false;
  if (gateExpression && getStaticNamedPath(gateExpression)) {
    FailureOr<Type> gateSemType = queryNormalizedSemanticType(gateExpression);
    barePackedGate =
        succeeded(gateSemType) && isPackedCondition(*gateSemType) &&
        !gateExpression->hasAttr(clockingAccessDirectionAttrName) &&
        !sim::has<sim::metadata::ClassField>(gateExpression) &&
        !gateExpression->hasAttr("talos.current_sampled_value");
  }
  bool isEventClock = usesClockingEvent;
  if (event) {
    SmallVector<Operation *> evChildren = getChildren(event);
    if (!evChildren.empty()) {
      FailureOr<Type> evType = queryNormalizedSemanticType(evChildren.front());
      isEventClock = succeeded(evType) && isa<sim::EventType>(*evType);
    }
  }
  // IEEE 1800-2023 16.9.3: when both a clock iff and a $past gate are present,
  // evaluate both at the clock edge via a combined observer rather than reading
  // the gate in Preponed.
  const bool usesGateObserver =
      gateExpression &&
      (!barePackedGate || isEventClock || clockCondition != nullptr ||
       needsSampleClockObserver(event));
  const bool needsObserver = needsSampleClockObserver(event) ||
                             usesGateObserver ||
                             (isEventClock && clockCondition != nullptr);

  sim::SimObserverBindOp sourceBinding;
  if (!chainedSource && !externalDescriptor && isEvaluatedAtTicks(expression)) {
    llvm::SaveAndRestore<bool> current(sampleAssertionValues, false);
    llvm::SaveAndRestore<bool> excluded(sensitivityExcluded, true);
    FailureOr<Value> observer =
        bindObserver(expression, /*dynamicDependencies=*/{},
                     /*includeStaticDependencies=*/false);
    if (failed(observer))
      return failure();
    sourceBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
    if (!sourceBinding)
      return emitError(location) << "can't sample this expression",
             failure();
  }
  // Only the sampler needs the evaluator.
  llvm::scope_exit eraseBinding([&] {
    if (sourceBinding)
      sourceBinding.erase();
  });
  std::optional<StaticClockedSubelement> subelement =
      (chainedSource || externalDescriptor || sourceBinding)
          ? std::nullopt
          : extractStaticClockedSubelement(expression);
  bool isSampledDynamic = !chainedSource && !externalDescriptor &&
                          !sourceBinding && !subelement &&
                          sim::get<sim::metadata::Observer>(expression) &&
                          readsDynamicContainerValue(expression) &&
                          canBindStaticObserver(expression);
  std::optional<SampledDynamicSource> dynamicSource;
  if (isSampledDynamic) {
    FailureOr<SampledDynamicSource> prepared =
        prepareSampledDynamicSampler(expression);
    if (failed(prepared))
      return failure();
    dynamicSource = std::move(*prepared);
  }
  Operation *sourceTarget = subelement ? subelement->root : expression;
  // The sampler reads a signal of the snapshot itself.
  bool readsSignal = !chainedSource && !isSampledDynamic && !sourceBinding;
  if (readsSignal && !externalDescriptor && !subelement &&
      !isAddressableExpression(expression)) {
    emitError(location)
        << "can't sample this expression; use a static variable or a net";
    return failure();
  }

  Operation *temporaryHandle = nullptr;
  llvm::scope_exit eraseTemporaryHandle([&] {
    if (temporaryHandle && temporaryHandle->use_empty())
      temporaryHandle->erase();
  });
  FailureOr<Value> source = FailureOr<Value>(Value{});
  if (readsSignal) {
    if (externalDescriptor) {
      Value processContext = function.getBody().front().getArgument(0);
      auto id = externalDescriptor.getAs<IntegerAttr>("id");
      bool isNet = externalDescriptor.getAs<BoolAttr>("is_net").getValue();
      Type elemType = externalRootType(externalDescriptor);
      if (auto indices = externalDescriptor.getAs<DenseI64ArrayAttr>("indices"))
        subelement = StaticClockedSubelement{
            nullptr, SmallVector<int64_t, 4>(indices.asArrayRef()),
            externalDescriptor.getAs<TypeAttr>("type").getValue()};
      if (isNet) {
        auto net = sim::SimContextNetOp::create(
            builder, location, sim::NetType::get(builder.getContext(), elemType),
            processContext, id);
        temporaryHandle = net.getOperation();
        source = net.getResult();
      } else {
        auto ref = sim::SimContextStorageOp::create(
            builder, location, sim::RefType::get(builder.getContext(), elemType),
            processContext, id);
        temporaryHandle = ref.getOperation();
        source = ref.getResult();
      }
    } else {
      source = lowerExpression(sourceTarget, true);
    }
  }
  FailureOr<Value> watched = failure();
  if (!needsObserver)
    watched = descriptorClock
                  ? lowerReferencedValue(clock, clockPath.getValue(), true)
                  : lowerExpression(clockExpression, true);
  FailureOr<Value> gate = failure();
  FailureOr<Value> clockQualifier = failure();
  if (gateExpression && !needsObserver)
    gate = lowerExpression(gateExpression, true);
  if (clockCondition && !needsObserver)
    clockQualifier = lowerExpression(clockCondition, true);
  if ((readsSignal && failed(source)) || (!needsObserver && failed(watched)) ||
      (gateExpression && !needsObserver && failed(gate)) ||
      (clockCondition && !needsObserver && failed(clockQualifier)))
    return failure();

  auto elementType = [&](Value reference) -> Type {
    if (auto net = dyn_cast<sim::NetType>(reference.getType()))
      return net.getElementType();
    return getReferenceElementType(reference);
  };
  Type sourceType =
      chainedSource ? chainedSource->type
      : sourceBinding
          ? cast<sim::ObserverType>(sourceBinding.getType()).getResultType()
      : isSampledDynamic
          ? dynamicSource->type
          : (subelement ? subelement->leafType : elementType(*source));
  Type gateType =
      gateExpression && !needsObserver ? elementType(*gate) : Type{};
  Type clockConditionType =
      clockCondition && !needsObserver ? elementType(*clockQualifier) : Type{};
  bool managedHistory = sim::isManagedHistoryType(sourceType);
  bool hasManaged = false;
  unsigned remaining = 1024;
  bool supported =
      sourceType && sim::countClockedSampleLeaves(
                        sourceType, remaining,
                        readsSignal || chainedSource ? &hasManaged : nullptr);
  if (hasManaged && depth > 1024)
    return emitError(location) << "$past of a string or container can go back "
                                  "at most 1024 ticks",
           failure();
  if (!supported ||
      (gateExpression && !needsObserver && !isPackedCondition(gateType)) ||
      (clockCondition && !needsObserver &&
       !isPackedCondition(clockConditionType))) {
    emitError(location)
        << "unsupported type of the sampled expression, gate or clock condition";
    return failure();
  }

  if (usesClockingEvent && !isa<sim::EventType>((*watched).getType()))
    return emitError(location) << "qualified global clock requires a resolved "
                                 "clocking event descriptor",
           failure();
  DictionaryAttr sourceAttrs =
      readsSignal ? getSignalCapture(*source) : DictionaryAttr{};
  DictionaryAttr clockAttrs =
      needsObserver
          ? DictionaryAttr{}
          : getSampleCapture(function, *watched,
                             usesClockingEvent ||
                                 isa<sim::EventType>((*watched).getType()));
  DictionaryAttr gateAttrs = gateExpression && !needsObserver
                                 ? getSignalCapture(*gate)
                                 : DictionaryAttr{};
  DictionaryAttr clockConditionAttrs =
      clockCondition && !needsObserver ? getSignalCapture(*clockQualifier)
                                       : DictionaryAttr{};
  if ((readsSignal && !sourceAttrs) || (!needsObserver && !clockAttrs) ||
      (gateExpression && !needsObserver && !gateAttrs) ||
      (clockCondition && !needsObserver && !clockConditionAttrs)) {
    emitError(location)
        << "clocked sampled values require statically descriptor-"
           "bound source, gate, clock-iff condition, and clock signals";
    return failure();
  }

  auto bindClock =
      [&](Operation *operand) -> FailureOr<sim::SimObserverBindOp> {
    FailureOr<Value> value = bindObserver(operand);
    if (failed(value))
      return failure();
    auto binding = value->getDefiningOp<sim::SimObserverBindOp>();
    if (!binding || llvm::any_of(binding.getValues(), [&](Value capture) {
          return !getSampleCapture(function, capture, /*allowEvent=*/true);
        }))
      return emitError(getSemanticLocation(operand))
                 << "sampled clock observer requires statically bound captures",
             failure();
    return binding;
  };
  sim::SimObserverBindOp primaryBinding, conditionBinding, gateBinding;
  if (needsObserver) {
    FailureOr<sim::SimObserverBindOp> primary = failure();
    if (event) {
      primary = bindClock(clockExpression);
    } else {
      // The event of a clocking block has no expression to evaluate.
      FailureOr<Value> handle =
          lowerReferencedValue(clock, clockPath.getValue(), true);
      if (failed(handle))
        return failure();
      FailureOr<std::pair<Value, Value>> bound =
          bindClockPrimary(*handle, clock);
      if (failed(bound))
        return failure();
      primary = bound->first.getDefiningOp<sim::SimObserverBindOp>();
    }
    if (failed(primary))
      return failure();
    primaryBinding = *primary;
    if (clockCondition) {
      FailureOr<sim::SimObserverBindOp> condition = bindClock(clockCondition);
      if (failed(condition))
        return failure();
      conditionBinding = *condition;
    }
    if (gateExpression) {
      FailureOr<sim::SimObserverBindOp> gateObs = bindClock(gateExpression);
      if (failed(gateObs))
        return failure();
      gateBinding = *gateObs;
    }
  }

  auto captureKey = [&](DictionaryAttr attrs) {
    auto kind = cast<sim::CaptureKindAttr>(
        attrs.get(sim::metadata::CaptureKind::getNameStr()));
    auto descriptor =
        attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr());
    return (Twine(static_cast<uint32_t>(kind.getValue())) + ":" +
            Twine(descriptor.getValue().getZExtValue()))
        .str();
  };
  // Descriptor IDs identify the actual elaborated objects. Source spelling is
  // insufficient here: two instances can both name a local signal `data`,
  // while separate assertion code units referring to the same object should
  // intentionally share one sampler. A gate-only plan and an iff-only plan
  // using the same condition also share: both lower to one edge-iff suspend
  // and an unconditional update.
  DictionaryAttr suspendConditionAttrs =
      !needsObserver
          ? (clockCondition ? clockConditionAttrs
                            : (gateExpression ? gateAttrs : DictionaryAttr{}))
          : DictionaryAttr{};
  DictionaryAttr updateGateAttrs =
      !needsObserver && clockCondition && gateExpression ? gateAttrs
                                                         : DictionaryAttr{};
  std::string sourceKey;
  if (chainedSource) {
    sourceKey = ("chain:" + Twine(chainedSource->key) + "@" +
                 Twine(chainedSource->age))
                    .str();
  } else if (sourceBinding) {
    // Instances of a module can share an evaluator.
    sourceKey = ("eval:" + sourceBinding.getEvaluator()).str();
    for (Value capture : sourceBinding.getCaptures())
      sourceKey += "," + captureKey(getSampleCapture(function, capture,
                                                     /*allowEvent=*/true));
  } else {
    sourceKey = isSampledDynamic ? "dyn:" + dynamicSource->key
                                 : captureKey(sourceAttrs);
  }
  if (subelement) {
    sourceKey += "|sub:";
    for (auto [idx, ord] : llvm::enumerate(subelement->ordinals)) {
      if (idx)
        sourceKey += ",";
      sourceKey += Twine(ord).str();
    }
  }
  std::string clockKey;
  if (needsObserver) {
    clockKey =
        (Twine(primaryBinding.getEvaluator()) + "|" +
         (conditionBinding ? Twine(conditionBinding.getEvaluator())
                           : Twine("true")) +
         "|gate:" +
         (gateBinding ? Twine(gateBinding.getEvaluator()) : Twine("true")))
            .str();
  } else {
    clockKey = captureKey(clockAttrs);
  }
  std::string key =
      (Twine(sourceKey) + "|" + Twine(static_cast<uint32_t>(edge)) + "|" +
       clockKey + "|condition:" +
       (suspendConditionAttrs ? Twine(captureKey(suspendConditionAttrs))
                              : Twine("true")) +
       "|gate:" +
       (updateGateAttrs ? Twine(captureKey(updateGateAttrs)) : Twine("true")) +
       "|" + Twine(depth))
          .str();
  const bool needsDefault =
      !managedHistory &&
      (chainedSource ? chainedSource->needsDefault
       : externalDescriptor
           ? (externalDescriptor.contains("default_snapshot") ||
              externalDescriptor.contains("default_constant") ||
              externalDescriptor.contains("default_dynamic"))
           : needsExpressionHistoryDefault(subelement ? subelement->root
                                                      : expression));
  auto existing = alternateClockSamplePlans.find(key);
  uint64_t siteID = 0;
  if (existing != alternateClockSamplePlans.end()) {
    if (existing->second.type != sourceType || existing->second.depth != depth)
      return emitError(location)
                 << "inconsistent clocked sample plan for " << key,
             failure();
    siteID = existing->second.id;
  } else {
    siteID = stableCodeUnitID((Twine("$clocked_sample|") + key).str());
    alternateClockSamplePlans[key] = {siteID, depth, sourceType};

    sim::SimObserverBindOp effectiveConditionBinding;
    if (needsObserver) {
      if (conditionBinding && gateBinding) {
        FailureOr<sim::SimObserverBindOp> combined =
            combineConditionObservers(conditionBinding, gateBinding, location);
        if (failed(combined))
          return failure();
        effectiveConditionBinding = *combined;
      } else if (conditionBinding) {
        effectiveConditionBinding = conditionBinding;
      } else if (gateBinding) {
        effectiveConditionBinding = gateBinding;
      }
    }

    MLIRContext *context = function.getContext();
    Value processContext = function.getBody().front().getArgument(0);
    SmallVector<Type> inputs{processContext.getType()};
    SmallVector<DictionaryAttr> argumentAttrs{
        captureMetadata(builder, sim::CaptureKind::Context)};
    std::optional<unsigned> sourceArgument;
    if (sourceBinding) {
      sourceArgument = inputs.size();
      for (Value capture : sourceBinding.getCaptures()) {
        inputs.push_back(capture.getType());
        argumentAttrs.push_back(
            getSampleCapture(function, capture, /*allowEvent=*/true));
      }
    } else if (readsSignal) {
      sourceArgument = inputs.size();
      inputs.push_back((*source).getType());
      argumentAttrs.push_back(sourceAttrs);
    }
    auto addObserverInputs = [&](sim::SimObserverBindOp binding) {
      unsigned start = inputs.size();
      for (Value capture : binding.getValues()) {
        inputs.push_back(capture.getType());
        argumentAttrs.push_back(
            getSampleCapture(function, capture, /*allowEvent=*/true));
      }
      return start;
    };
    unsigned primaryStart = 0, conditionStart = 0;
    std::optional<unsigned> watchedArgument;
    if (needsObserver) {
      primaryStart = addObserverInputs(primaryBinding);
      if (effectiveConditionBinding)
        conditionStart = addObserverInputs(effectiveConditionBinding);
    } else {
      watchedArgument = inputs.size();
      inputs.push_back((*watched).getType());
      argumentAttrs.push_back(clockAttrs);
    }
    std::optional<unsigned> clockConditionArgument;
    std::optional<unsigned> gateArgument;
    if (clockCondition && !needsObserver) {
      clockConditionArgument = inputs.size();
      inputs.push_back((*clockQualifier).getType());
      argumentAttrs.push_back(clockConditionAttrs);
    }
    if (gateExpression && !needsObserver) {
      gateArgument = inputs.size();
      inputs.push_back((*gate).getType());
      argumentAttrs.push_back(gateAttrs);
    }
    std::string symbol =
        (function.getSymName() + ".$clocked_sample." + Twine(siteID)).str();
    auto parentHierarchy = sim::get<sim::metadata::HierarchicalName>(function);
    StringRef parentName =
        parentHierarchy ? parentHierarchy.getValue() : function.getSymName();
    std::string hierarchy =
        (Twine(parentName) + ".$clocked_sample." + Twine(siteID)).str();
    OpBuilder outlineBuilder = getOutlineBuilder();
    SmallVector<NamedAttribute> attributes{
        outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
        outlineBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        outlineBuilder.getNamedAttr("domain",
                                    sim::ExecutionDomainAttr::get(
                                        context, sim::ExecutionDomain::Design)),
        ::talos::schedule::named<::talos::schedule::Field::ClockedSamplePlan>(
            schedule::ClockedSamplePlanAttr::get(
                outlineBuilder.getContext(), outlineBuilder.getStringAttr(key),
                outlineBuilder.getI64IntegerAttr(siteID),
                outlineBuilder.getStringAttr(hierarchy))),
        sim::named<sim::metadata::HierarchicalName>(
            outlineBuilder.getStringAttr(hierarchy)),
    };
    sim::SimFuncOp sampler = sim::SimFuncOp::create(
        outlineBuilder, location, symbol,
        FunctionType::get(context, inputs, TypeRange{}), sim::EntryKind::Always,
        attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(sampler, SymbolTable::Visibility::Private);
    Block &entry = sampler.getBody().front();
    Block *wait = new Block();
    Block *sample = new Block();
    sampler.getBody().push_back(wait);
    sampler.getBody().push_back(sample);
    OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
    cf::BranchOp::create(entryBuilder, location, wait);
    OpBuilder waitBuilder = OpBuilder::atBlockEnd(wait);
    Operation *suspend = nullptr;
    std::optional<unsigned> suspendConditionArgument =
        clockConditionArgument ? clockConditionArgument : gateArgument;
    if (needsObserver) {
      // IEEE 1800-2023 9.4.2 and 16.9.3: evaluate both the event primary and
      // any iff/gate qualification at the clock edge, and update history once
      // per time slot in Postponed.
      auto rebind = [&](sim::SimObserverBindOp binding, unsigned start) {
        auto values =
            entry.getArguments().slice(start, binding.getNumOperands());
        auto rebound = sim::SimObserverBindOp::create(
            waitBuilder, location, binding.getResult().getType(),
            binding.getEvaluatorAttr(), values, binding.getCaptureCountAttr());
        if (::talos::schedule::has<observerEventPrimaryAttrName>(binding))
          ::talos::schedule::set<observerEventPrimaryAttrName>(
              rebound, waitBuilder.getUnitAttr());
        return rebound;
      };
      auto primary = rebind(primaryBinding, primaryStart);
      Value initial;
      if (::talos::schedule::has<observerEventPrimaryAttrName>(
              primaryBinding)) {
        initial = arith::ConstantOp::create(waitBuilder, location,
                                            waitBuilder.getI1Type(),
                                            waitBuilder.getBoolAttr(false));
      } else {
        SmallVector<Value> resultInputs{entry.getArgument(0)};
        llvm::append_range(resultInputs, primary.getCaptures());
        Type watchedType =
            cast<sim::ObserverType>(primary.getResult().getType())
                .getResultType();
        initial = sim::SimCallOp::create(waitBuilder, location,
                                         TypeRange{watchedType},
                                         primary.getEvaluatorAttr(),
                                         resultInputs, ArrayAttr{}, ArrayAttr{})
                      .getResult(0);
      }
      SmallVector<Value> observers{primary.getResult(), initial};
      if (effectiveConditionBinding)
        observers.push_back(
            rebind(effectiveConditionBinding, conditionStart).getResult());
      suspend =
          sim::SimSuspendObserveOp::create(
              waitBuilder, location, observers,
              effectiveConditionBinding ? 1 : 0,
              ArrayRef<int32_t>{static_cast<int32_t>(edge)},
              ArrayRef<int32_t>{effectiveConditionBinding ? 0 : -1},
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, sample)
              .getOperation();
    } else if (usesClockingEvent ||
               isa<sim::EventType>(
                   entry.getArgument(*watchedArgument).getType())) {
      // The clocking actor already evaluated the event and its iff.
      // Follow the resolved occurrences (14.10, 16.9.3).
      suspend = sim::SimSuspendEventOp::create(
                    waitBuilder, location, entry.getArgument(*watchedArgument),
                    ValueRange{}, schedule::ContinuationSiteAttr{},
                    sim::EventRegionAttr{}, sample)
                    .getOperation();
    } else if (suspendConditionArgument)
      suspend =
          sim::SimSuspendEdgeIffOp::create(
              waitBuilder, location, static_cast<sim::EdgeKind>(edge),
              entry.getArgument(*watchedArgument),
              entry.getArgument(*suspendConditionArgument), ValueRange{},
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, sample)
              .getOperation();
    else
      suspend =
          sim::SimSuspendEdgeOp::create(
              waitBuilder, location, static_cast<sim::EdgeKind>(edge),
              entry.getArgument(*watchedArgument), ValueRange{},
              schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, sample)
              .getOperation();
    // IEEE 1800-2023 16.9.3 selects samples from strictly prior time steps.
    // Updating in Postponed leaves an occurrence in the caller's current slot
    // invisible during concurrent assertion evaluation in Observed and across
    // repeated edges in the same slot, while the sampled read below still
    // observes this slot's Preponed snapshot.
    // Managed registers take all their inputs from the Preponed snapshot,
    // including the previous register contents (16.5.1).
    if (!hasManaged)
      suspend->setAttr(
          "resume_region",
          sim::EventRegionAttr::get(context, sim::EventRegion::Postponed));
    OpBuilder sampleBuilder = OpBuilder::atBlockEnd(sample);
    FailureOr<Value> currentSample = failure();
    if (chainedSource) {
      SmallVector<unsigned> chainPath;
      currentSample = emitClockedSampleRead(
          sampleBuilder, location, entry.getArgument(0), sourceType,
          chainedSource->key, chainedSource->siteID, chainedSource->depth,
          chainedSource->age, chainPath, /*strictlyPrior=*/true);
      if (succeeded(currentSample) && !managedHistory &&
          chainedSource->needsDefault) {
        Value valid = sim::SimClockedSampleReadOp::create(
            sampleBuilder, location, sampleBuilder.getI1Type(),
            entry.getArgument(0),
            sampleBuilder.getI64IntegerAttr(
                historyValidityID(chainedSource->siteID)),
            sampleBuilder.getI64IntegerAttr(chainedSource->depth),
            sampleBuilder.getI64IntegerAttr(chainedSource->age),
            sampleBuilder.getUnitAttr());
        Block *innerMissing = new Block();
        Block *innerJoin = new Block();
        innerJoin->addArgument(sourceType, location);
        sampler.getBody().push_back(innerMissing);
        sampler.getBody().push_back(innerJoin);
        cf::CondBranchOp::create(sampleBuilder, location, valid, innerJoin,
                                 ValueRange{*currentSample}, innerMissing,
                                 ValueRange{});
        OpBuilder missingBuilder = OpBuilder::atBlockEnd(innerMissing);
        FailureOr<Value> defVal = failure();
        if (chainedSource->externalDescriptor) {
          defVal = emitSampleExternalDefault(missingBuilder,
                                             entry.getArgument(0),
                                             chainedSource->externalDescriptor,
                                             location);
        } else if (chainedSource->defaultExpression &&
                   sim::get<sim::metadata::SampleDefaultSnapshot>(
                       chainedSource->defaultExpression)) {
          auto snapID = sim::get<sim::metadata::SampleDefaultSnapshot>(
              chainedSource->defaultExpression);
          Value snapRef = sim::SimContextStorageOp::create(
              missingBuilder, location,
              sim::RefType::get(context, sourceType), entry.getArgument(0),
              snapID);
          defVal = sim::SimRefLoadOp::create(missingBuilder, location,
                                             sourceType, snapRef)
                       .getResult();
        } else if (chainedSource->defaultExpression &&
                   sim::get<sim::metadata::SampleDefaultConstant>(
                       chainedSource->defaultExpression)) {
          auto spelling = sim::get<sim::metadata::SampleDefaultConstant>(
              chainedSource->defaultExpression);
          SmallVector<NamedAttribute, 3> defFields;
          defFields.push_back(missingBuilder.getNamedAttr(
              "name", missingBuilder.getStringAttr(
                          getStaticNamedPath(chainedSource->defaultExpression)
                              .value_or(""))));
          defFields.push_back(
              missingBuilder.getNamedAttr("type", TypeAttr::get(sourceType)));
          defFields.push_back(
              missingBuilder.getNamedAttr("default_constant", spelling));
          defVal = emitSampleExternalDefault(
              missingBuilder, entry.getArgument(0),
              DictionaryAttr::get(context, defFields), location);
        } else {
          defVal = createDefaultValue(missingBuilder, location, sourceType);
        }
        if (failed(defVal))
          return failure();
        cf::BranchOp::create(missingBuilder, location, innerJoin,
                             ValueRange{*defVal});
        sampleBuilder.setInsertionPointToEnd(innerJoin);
        currentSample = innerJoin->getArgument(0);
      }
    } else if (sourceBinding) {
      SmallVector<Value> operands{entry.getArgument(0)};
      llvm::append_range(
          operands, entry.getArguments().slice(
                        *sourceArgument, sourceBinding.getCaptures().size()));
      currentSample =
          sim::SimCallOp::create(sampleBuilder, location, TypeRange{sourceType},
                                 sourceBinding.getEvaluatorAttr(), operands,
                                 ArrayAttr{}, ArrayAttr{})
              .getResult(0);
    } else if (isSampledDynamic) {
      SmallVector<unsigned> dynPath;
      currentSample = emitClockedSampleRead(
          sampleBuilder, location, entry.getArgument(0), sourceType,
          dynamicSource->key, dynamicSource->siteID, /*depth=*/1, /*age=*/0,
          dynPath, /*strictlyPrior=*/true);
    } else {
      Value sampleHandle = entry.getArgument(*sourceArgument);
      if (subelement)
        sampleHandle = selectSamplePart(sampleBuilder, location, sampleHandle,
                                        subelement->ordinals, sourceType);
      if (!sampleHandle)
        return emitError(location) << "cannot sample this net element",
               failure();
      currentSample =
          emitPreponedSampleRead(sampleBuilder, location, entry.getArgument(0),
                                 sampleHandle, sourceType);
    }
    if (failed(currentSample))
      return failure();
    Value gateValue = arith::ConstantOp::create(
        sampleBuilder, location, sampleBuilder.getI1Type(),
        sampleBuilder.getBoolAttr(true));
    if (!needsObserver && clockCondition && gateExpression) {
      Value sampledGate = sim::SimSampledReadOp::create(
          sampleBuilder, location, gateType, entry.getArgument(0),
          entry.getArgument(*gateArgument));
      if (isa<sim::LogicType>(gateType)) {
        gateValue = sim::SimLogicIsTrueOp::create(
            sampleBuilder, location, sampleBuilder.getI1Type(), sampledGate);
      } else {
        auto integer = cast<IntegerType>(gateType);
        Value zero =
            arith::ConstantOp::create(sampleBuilder, location, integer,
                                      sampleBuilder.getIntegerAttr(integer, 0));
        gateValue =
            arith::CmpIOp::create(sampleBuilder, location,
                                  arith::CmpIPredicate::ne, sampledGate, zero);
      }
    }
    SmallVector<unsigned> updatePath;
    if (failed(emitClockedSampleUpdate(
            sampleBuilder, location, entry.getArgument(0), *currentSample,
            gateValue, key, siteID, depth, updatePath)))
      return failure();
    if (needsDefault) {
      Value valid = arith::ConstantOp::create(sampleBuilder, location,
                                              sampleBuilder.getI1Type(),
                                              sampleBuilder.getBoolAttr(true));
      sim::SimClockedSampleUpdateOp::create(
          sampleBuilder, location, entry.getArgument(0), valid, gateValue,
          sampleBuilder.getI64IntegerAttr(historyValidityID(siteID)),
          sampleBuilder.getI64IntegerAttr(depth));
    }
    cf::BranchOp::create(sampleBuilder, location, wait);
    sim::mark<sim::metadata::Lowered>(sampler);
  }
  return PreparedClockedSample{siteID, std::move(key), sourceType, needsDefault,
                               managedHistory};
}

FailureOr<Value> UnitLowering::lowerClockedHistoryStages(
    Operation *operand, DictionaryAttr externalDescriptor,
    ArrayRef<ClockedHistoryStage> stages, Location location) {
  assert(!stages.empty());
  PreparedClockedSample currentPlan;
  // Build from innermost stage to outermost stage.
  for (size_t idx = stages.size(); idx-- > 0;) {
    const ClockedHistoryStage &stage = stages[idx];
    ChainedClockedSource chained;
    const ChainedClockedSource *chainedPtr = nullptr;
    if (idx + 1 < stages.size()) {
      const ClockedHistoryStage &inner = stages[idx + 1];
      chained.siteID = currentPlan.siteID;
      chained.key = currentPlan.key;
      chained.depth = inner.depth;
      chained.age = inner.age;
      chained.type = currentPlan.type;
      chained.needsDefault = currentPlan.needsDefault;
      chained.defaultExpression = operand;
      chained.externalDescriptor = externalDescriptor;
      chainedPtr = &chained;
    }
    FailureOr<PreparedClockedSample> prepared = prepareAlternateClockSample(
        chainedPtr ? nullptr : operand,
        chainedPtr ? DictionaryAttr{} : externalDescriptor, chainedPtr,
        stage.gate, stage.clock, stage.depth, location);
    if (failed(prepared))
      return failure();
    currentPlan = std::move(*prepared);
  }

  const ClockedHistoryStage &outer = stages.front();
  Value processContext = function.getBody().front().getArgument(0);
  SmallVector<unsigned> readPath;
  FailureOr<Value> prior = emitClockedSampleRead(
      builder, location, processContext, currentPlan.type, currentPlan.key,
      currentPlan.siteID, outer.depth, outer.age, readPath,
      /*strictlyPrior=*/true);
  if (failed(prior))
    return failure();
  SmallVector<Operation *> created{(*prior).getDefiningOp()};
  while (!created.empty()) {
    Operation *read = created.pop_back_val();
    if (isa<sim::SimClockedSampleReadOp>(read))
      markInsensitive(read);
    else
      for (Value part : read->getOperands())
        if (Operation *definition = part.getDefiningOp())
          created.push_back(definition);
  }
  if (!currentPlan.needsDefault)
    return *prior;
  Value valid = sim::SimClockedSampleReadOp::create(
      builder, location, builder.getI1Type(), processContext,
      builder.getI64IntegerAttr(historyValidityID(currentPlan.siteID)),
      builder.getI64IntegerAttr(outer.depth),
      builder.getI64IntegerAttr(outer.age), builder.getUnitAttr());
  Block *missing = addBlock();
  Block *join = addBlock();
  join->addArgument(currentPlan.type, location);
  cf::CondBranchOp::create(builder, location, valid, join, ValueRange{*prior},
                           missing, ValueRange{});
  setCurrent(missing);
  FailureOr<Value> initial = failure();
  if (externalDescriptor) {
    initial = emitSampleExternalDefault(builder, processContext,
                                        externalDescriptor, location);
  } else {
    bool savedDefaults = sampleAssertionDefaults;
    bool savedSampled = sampleAssertionValues;
    llvm::SaveAndRestore<bool> savedSensitivityExcluded(sensitivityExcluded,
                                                        true);
    sampleAssertionDefaults = true;
    sampleAssertionValues = false;
    initial = lowerExpression(operand);
    sampleAssertionDefaults = savedDefaults;
    sampleAssertionValues = savedSampled;
    if (succeeded(initial))
      initial = convert(*initial, currentPlan.type, isSignedNode(operand),
                        location);
  }
  if (failed(initial))
    return failure();
  cf::BranchOp::create(builder, location, join, ValueRange{*initial});
  setCurrent(join);
  return join->getArgument(0);
}

FailureOr<Value> UnitLowering::lowerAlternateClockSample(
    Operation *expression, Operation *gateExpression, Operation *clock,
    uint64_t depth, uint64_t age, Location location) {
  ClockedHistoryStage stage{clock, gateExpression, depth, age};
  return lowerClockedHistoryStages(expression, DictionaryAttr{}, stage,
                                   location);
}

// A direct operand and a read in a called function use the same three
// sources (16.5.1, 16.9.3). The latter has a frozen description because
// its declaration is outside the caller. Never load live storage here.
FailureOr<Value> UnitLowering::lowerSampledRead(Operation *operand,
                                                Location loc, Value source,
                                                DictionaryAttr read) {
  if (clockedHistoryRead) {
    if (!read && !operand)
      return emitError(loc) << "cannot sample this selection", failure();
    auto saved = std::exchange(clockedHistoryRead, std::nullopt);
    auto past = lowerClockedHistoryStages(operand, read, saved->stages, loc);
    clockedHistoryRead = std::move(saved);
    return past;
  }
  Value context = function.getBody().front().getArgument(0);
  if (sampleAssertionDefaults) {
    if (!read) {
      auto type = getNormalizedSemanticType(operand);
      if (failed(type))
        return failure();
      NamedAttrList fields;
      fields.set("type", TypeAttr::get(*type));
      fields.set("name", builder.getStringAttr(
                             getStaticNamedPath(operand).value_or("")));
      if (auto id = sim::get<sim::metadata::SampleDefaultSnapshot>(operand))
        fields.set("default_snapshot", id);
      else if (auto value =
                   sim::get<sim::metadata::SampleDefaultConstant>(operand))
        fields.set("default_constant", value);
      else if (sim::has<sim::metadata::SampleDefaultDynamic>(operand))
        fields.set("default_dynamic", builder.getUnitAttr());
      read = fields.getDictionary(builder.getContext());
    }
    return emitSampleExternalDefault(builder, context, read, loc);
  }
  if (!read && !source)
    return lowerSampledDynamicValue(operand);
  if (read) {
    auto id = read.getAs<IntegerAttr>("id");
    Type root = externalRootType(read);
    if (read.getAs<BoolAttr>("is_net").getValue())
      source = sim::SimContextNetOp::create(
          builder, loc, sim::NetType::get(builder.getContext(), root), context,
          id);
    else
      source = getContextStorage(id.getInt(), root);
    if (auto indices = read.getAs<DenseI64ArrayAttr>("indices"))
      source = selectSamplePart(builder, loc, source, indices.asArrayRef(),
                                read.getAs<TypeAttr>("type").getValue());
  }
  if (source && isa<sim::RefType, sim::NetType>(source.getType())) {
    auto net = dyn_cast<sim::NetType>(source.getType());
    Type type = net ? net.getElementType() : getReferenceElementType(source);
    if (sim::getSampledValueWidth(type))
      return emitPreponedSampleRead(builder, loc, context, source, type);
  }
  StringRef name;
  if (read)
    name = read.getAs<StringAttr>("name").getValue();
  else if (operand) {
    if (auto member = operand->getAttrOfType<StringAttr>("member_name"))
      name = member.getValue();
    else
      name = getStaticNamedPath(operand).value_or("");
  }
  return emitError(loc) << "cannot sample '" << name << "'", failure();
}

/// The function `name` without the global clock, if it reads a past value.
static StringRef getHistoryFunction(StringRef name) {
  name.consume_back("_gclk");
  return llvm::StringSwitch<StringRef>(name)
      .Cases({"$past", "$rose", "$fell", "$stable", "$changed"}, name)
      .Default({});
}

bool UnitLowering::canLowerClockedHistory(Operation *expression,
                                          Operation *gateExpression,
                                          Operation *clock,
                                          HistoryFailure &reason) {
  // The sampler process receives each signal it reads as a descriptor-bound
  // capture of this unit.
  auto isCapturedClockSignal = [&](Operation *operand, bool allowEvent) {
    std::optional<StringRef> path = getStaticNamedPath(operand);
    if (!path || sim::has<sim::metadata::ClassField>(operand) ||
        operand->hasAttr(clockingAccessDirectionAttrName) ||
        operand->hasAttr("talos.current_sampled_value") ||
        coverageInputs.lookup(*path).formal)
      return false;
    Value bound;
    if (auto node = operand->getAttrOfType<IntegerAttr>("node_id"))
      bound = nodeLvalues.lookup(node.getValue().getZExtValue());
    if (!bound)
      bound = lvalues.lookup(*path);
    if (!bound)
      bound = values.lookup(*path);
    return bound && getSampleCapture(function, bound, allowEvent) &&
           !currentValueReferences.contains(bound);
  };
  auto isCapturedSignal = [&](Operation *operand) {
    return isCapturedClockSignal(operand, /*allowEvent=*/false);
  };
  auto isBarePackedCondition = [&](Operation *operand) {
    if (!isCapturedSignal(operand))
      return false;
    FailureOr<Type> type = queryNormalizedSemanticType(operand);
    return succeeded(type) && isa<sim::LogicType, IntegerType>(*type);
  };
  // The sampler waits for the resolved clock occurrence, including a
  // computed explicit event, a general gate expression, or an iff-qualified
  // global clock.
  gateExpression = normalizeHistoryGate(gateExpression);
  clock = resolveHistoryClock(clock);
  if (hasHistoryClockDescriptor(clock)) {
    if (gateExpression && !isBarePackedCondition(gateExpression) &&
        !canBindStaticObserver(gateExpression))
      return false;
  } else {
    auto event = dyn_cast_or_null<semantic::SVSignalEventControlOp>(clock);
    if (!event)
      return false;
    SmallVector<Operation *> clockChildren = getChildren(event);
    if (clockChildren.size() != (event.getHasIff() ? 2u : 1u))
      return false;
    if (clockChildren.front()->hasAttr(clockingBlockEventAttrName) ||
        clockChildren.front()->hasAttr(
            "virtual_interface_clocking_block_event"))
      return false;
    FailureOr<Type> primaryType =
        queryNormalizedSemanticType(clockChildren.front());
    bool isEventClock =
        succeeded(primaryType) && isa<sim::EventType>(*primaryType);
    bool bareGate = gateExpression && isBarePackedCondition(gateExpression);
    bool needsObs =
        needsSampleClockObserver(event) ||
        (gateExpression && (!bareGate || isEventClock || event.getHasIff())) ||
        (isEventClock && event.getHasIff());
    if (!needsObs) {
      if (!isCapturedClockSignal(clockChildren.front(),
                                 /*allowEvent=*/isEventClock))
        return false;
      if (event.getHasIff() && !isCapturedSignal(clockChildren[1]))
        return false;
    } else {
      if (!llvm::all_of(clockChildren, [&](Operation *child) {
            return canBindStaticObserver(child);
          }))
        return false;
      if (gateExpression && !canBindStaticObserver(gateExpression))
        return false;
    }
  }
  if (isEvaluatedAtTicks(expression)) {
    FailureOr<Type> type = queryNormalizedSemanticType(expression);
    return succeeded(type) && isClockedSampleSupportedType(*type) &&
           canBindStaticObserver(expression);
  }
  auto isSampledVariable = [&](Operation *operand) {
    if (!isCapturedSignal(operand))
      return false;
    FailureOr<Type> type = queryNormalizedSemanticType(operand);
    bool managed = false;
    unsigned remaining = 1024;
    return succeeded(type) &&
           sim::countClockedSampleLeaves(*type, remaining, &managed);
  };
  auto isHistoryOperand = [&](Operation *nested) {
    if (getStaticNamedPath(nested))
      return sim::has<sim::metadata::SampleDefaultCurrent>(nested) ||
             isSampledVariable(nested);
    if (auto member = dyn_cast<semantic::SVMemberAccessExpressionOp>(nested)) {
      SmallVector<Operation *> children = getChildren(member);
      if (children.size() != 1)
        return false;
      FailureOr<Type> baseType = queryNormalizedSemanticType(children.front());
      return succeeded(baseType) &&
             (sim::getPackedWidth(*baseType).has_value() ||
              isa<sim::UnpackedStructType>(*baseType));
    }
    // Evaluate the expression on the clocked values of its arguments
    // (16.5.1). Math functions (20.8), conversions and reductions need no
    // state of their own, even if the call is skipped or repeated.
    if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested)) {
      if (call.getIsBuiltinMethod()) {
        StringRef callee = call.getCalleeName();
        if (callee == "triggered" || callee == "matched")
          return isEvaluatedAtTicks(call) && canBindStaticObserver(call);
        auto args = getChildren(call);
        if (!args.empty() &&
            !analysis::SourcePurityAnalysis::mutatesReceiver(callee)) {
          auto type = queryNormalizedSemanticType(args.front());
          if (succeeded(type) && sim::isManagedHistoryType(*type))
            return true;
        }
        return isEnumIterationMethod(callee) || callee == "sum" ||
               callee == "product" || callee == "and" || callee == "or" ||
               callee == "xor";
      }
      if (!call.getIsSystemCall())
        return sim::has<sim::metadata::RepeatableCall>(call);
      StringRef callee = call.getCalleeName();
      return isRealMath(callee) || isRealConversion(callee) ||
             callee == "$clog2" || callee == "$sampled" ||
             callee == "$signed" || callee == "$unsigned" ||
             callee == "$countones" || callee == "$countbits" ||
             callee == "$onehot" || callee == "$onehot0" ||
             callee == "$isunknown";
    }
    return isa<
        semantic::SVIntegerLiteralOp,
        semantic::SVUnbasedUnsizedIntegerLiteralOp, semantic::SVRealLiteralOp,
        semantic::SVTimeLiteralOp, semantic::SVUnaryExpressionOp,
        semantic::SVBinaryExpressionOp, semantic::SVConditionalExpressionOp,
        semantic::SVInsideExpressionOp, semantic::SVValueRangeExpressionOp,
        semantic::SVConcatenationExpressionOp,
        semantic::SVReplicationExpressionOp,
        semantic::SVStreamingConcatenationExpressionOp,
        semantic::SVElementSelectExpressionOp,
        semantic::SVRangeSelectExpressionOp,
        semantic::SVConversionExpressionOp>(nested);
  };
  // The history of a history on the same clock and matching gate is the
  // history of the inner argument that many ticks earlier (16.9.3). Where an
  // unwritten-in-SV gate may still be written by VPI, the two samplers chain.
  // Outside a loop, distinct gates can use separate history stages.
  auto isNestedHistory = [&](Operation *nested) {
    auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
    if (!call || !call.getIsSystemCall())
      return false;
    StringRef history = getHistoryFunction(call.getCalleeName());
    if (history.empty())
      return false;
    SmallVector<Operation *> children = getChildren(call);
    Operation *resolvedClock = nullptr;
    if (children.size() == call.getArgumentCount() + 1 &&
        isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            children.back()))
      resolvedClock = children.pop_back_val();
    size_t maximum = history == "$past" ? 4 : 2;
    if (children.empty() || children.size() > maximum)
      return false;
    Operation *innerClock = nullptr;
    // For a global history the clock is on the call itself (16.9.4).
    if (isGlobalPastSampledFunction(call.getCalleeName())) {
      innerClock = call;
    } else if ((history == "$past" && children.size() >= 4) ||
               (history != "$past" && children.size() >= 2)) {
      auto clocking =
          dyn_cast<semantic::SVClockingEventExpressionOp>(children.back());
      SmallVector<Operation *> clockingChildren =
          clocking ? getChildren(clocking) : SmallVector<Operation *>{};
      if (clockingChildren.size() != 1)
        return false;
      innerClock = clockingChildren.front();
    } else {
      innerClock = resolvedClock ? resolvedClock : activeSampledClock;
    }
    if (!isSameSignalEdge(resolveHistoryClock(innerClock), clock))
      return false;
    Operation *innerGate =
        history == "$past" && children.size() >= 3 &&
                !isa<semantic::SVEmptyArgumentExpressionOp>(children[2])
            ? normalizeHistoryGate(children[2])
            : nullptr;
    if (isSameHistoryGate(gateExpression, innerGate))
      return canLowerClockedHistory(children.front(), gateExpression, clock,
                                    reason);
    // Under --vpi=full, a static variable gate initialized to 1 with no SV
    // writes is kept live via chained samplers instead of being assumed true.
    bool outerUnwrittenTrue =
        gateExpression &&
        sim::has<sim::metadata::UnwrittenTrueGate>(gateExpression);
    bool innerUnwrittenTrue =
        innerGate && sim::has<sim::metadata::UnwrittenTrueGate>(innerGate);
    if (loopTargets.empty() || (outerUnwrittenTrue && !innerGate) ||
        (innerUnwrittenTrue && !gateExpression))
      return canLowerClockedHistory(children.front(), innerGate, clock, reason);
    reason.differentGates = history == "$past";
    return false;
  };
  return !expression
              ->walk<WalkOrder::PreOrder>([&](Operation *nested) {
                if (isConstCast(nested) || getConstantSpelling(nested) ||
                    extractStaticClockedSubelement(nested) ||
                    (isEvaluatedAtTicks(nested) &&
                     canBindStaticObserver(nested)) ||
                    (sim::get<sim::metadata::Observer>(nested) &&
                     readsDynamicContainerValue(nested) &&
                     canBindStaticObserver(nested)) ||
                    isNestedHistory(nested))
                  return WalkResult::skip();
                if (isHistoryOperand(nested))
                  return WalkResult::advance();
                if (auto reads =
                        sim::get<sim::metadata::SampledExternalReads>(nested);
                    reads && !reads.empty()) {
                  auto first = cast<DictionaryAttr>(reads[0]);
                  reason.variable = first.getAs<StringAttr>("name").getValue();
                } else if (auto member =
                               nested->getAttrOfType<StringAttr>("member_name"))
                  reason.variable = member.getValue();
                else if (auto path = getStaticNamedPath(nested))
                  reason.variable = *path;
                return WalkResult::interrupt();
              })
              .wasInterrupted();
}

FailureOr<Value> UnitLowering::lowerClockedHistory(Operation *expression,
                                                   Operation *gateExpression,
                                                   Operation *clock,
                                                   uint64_t depth, uint64_t age,
                                                   Location location) {
  gateExpression = normalizeHistoryGate(gateExpression);
  std::optional<ClockedHistoryRead> saved = clockedHistoryRead;
  clockedHistoryRead =
      ClockedHistoryRead{{ClockedHistoryStage{clock, gateExpression, depth, age}}};
  FailureOr<Value> past =
      isEvaluatedAtTicks(expression)
          ? lowerSampledRead(expression, location)
          : lowerSampledValue(expression, location, /*allowString=*/true);
  clockedHistoryRead = std::move(saved);
  return past;
}

FailureOr<Value> UnitLowering::lowerSampledValue(Operation *expression,
                                                 Location location,
                                                 bool allowString,
                                                 bool allowAnySampled) {
  // IEEE 1800-2023 16.5.1 defines expression sampling recursively. Evaluate
  // operators on sampled operands, including nested sampled-value calls;
  // the expression itself need not denote storage. Reuse assertion rvalue
  // lowering so packed selections sample their base and selector correctly.
  // Restore the caller's mode before lowering surrounding procedural work.
  llvm::SaveAndRestore sampling(samplingFunctionOperand, true);
  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = !sampleAssertionDefaults;
  FailureOr<Value> sampled = lowerExpression(expression);
  sampleAssertionValues = savedSampleAssertionValues;
  if (failed(sampled))
    return failure();
  if (allowString && isa<sim::StringType>((*sampled).getType()))
    return *sampled;
  if (allowAnySampled && sim::getSampledValueWidth((*sampled).getType()))
    return *sampled;
  if (!sim::getPackedWidth((*sampled).getType()) &&
      !isa<FloatType>((*sampled).getType())) {
    emitError(getSemanticLocation(expression))
        << "sampled-value expressions currently require packed or real "
           "values";
    return failure();
  }
  return *sampled;
}

FailureOr<Value>
UnitLowering::lowerUserSystemTask(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  Value context = function.getBody().front().getArgument(0);
  auto site = sim::get<sim::metadata::VpiCallSite>(op);
  auto call =
      site ? lookupNearestSymbolFrom<sim::SimVPICallDeclOp>(function, site)
           : sim::SimVPICallDeclOp{};
  if (!call || !call.getUserTaskSlotAttr())
    return emitError(location)
               << "user-defined system task '" << op.getCalleeName()
               << "' has no VPI call site",
           failure();

  // The call does not evaluate its arguments (IEEE 1800-2023 36.4, 37.42
  // detail 7), yet they are what it reads: 9.2.2.2.1 adds the arguments of a
  // task call to an always_comb's sensitivity, and 9.4.2.2 adds the
  // variables "in subroutine calls" to @*.
  SmallVector<std::pair<Operation *, StringRef>> names;
  for (Operation *argument : getChildren(op))
    argument->walk([&](Operation *named) {
      if (auto value = dyn_cast<semantic::SVNamedValueExpressionOp>(named))
        names.push_back({named, value.getReferencedPath()});
      else if (auto value =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(named))
        names.push_back({named, value.getReferencedPath()});
    });
  for (auto [named, path] : names) {
    Value reference = lvalues.lookup(path);
    if (!reference)
      reference = values.lookup(path);
    if (reference)
      recordSensitivity(reference);
  }

  // The application reads automatic variables named by the arguments while
  // calltf runs (37.43). Unless the whole code unit publishes its frames,
  // publish exactly those variables for this call: the unit's root frame,
  // then each enclosing statement scope that declares one, outermost first
  // (a statement scope has a larger ID than the scopes enclosing it).
  struct ScopeFrame {
    std::optional<uint64_t> statement;
    SmallVector<std::pair<FlatSymbolRefAttr, Value>> locals;
  };
  SmallVector<ScopeFrame> frames;
  struct AutomaticName {
    Operation *source;
    StringRef path;
    FlatSymbolRefAttr declaration;
  };
  SmallVector<AutomaticName> automaticNames;
  auto module = designOp->getParentOfType<ModuleOp>();
  for (auto [named, path] : names) {
    if (auto local = vpiLocalDeclarations.lookup(path)) {
      automaticNames.push_back({named, path, local});
      continue;
    }
    auto reference = named->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    Operation *declaration =
        reference ? loweringInputs.lookupNearestSymbolFrom(module, reference)
                  : nullptr;
    if (!declaration)
      return emitError(getSemanticLocation(named))
                 << "cannot resolve variable '" << path
                 << "' in an argument of user-defined system task '"
                 << op.getCalleeName() << "'",
             failure();
    // The VPI local identity lives on the source declaration. A fork capture
    // has a reference but does not own the activation of that declaration.
    if (sim::get<sim::metadata::VpiLocal>(declaration))
      return emitError(getSemanticLocation(named))
                 << "automatic variable '" << path
                 << "' in an argument of user-defined system task '"
                 << op.getCalleeName() << "' is outside the calling activation",
             failure();
  }
  if (!hasVPIFrameInstrumentation()) {
    llvm::SmallPtrSet<Operation *, 4> seen;
    for (auto [named, path, symbol] : automaticNames) {
      Value reference = lvalues.lookup(path);
      auto local =
          lookupNearestSymbolFrom<sim::SimVPILocalDeclOp>(function, symbol);
      if (!local || !reference || !isa<sim::RefType>(reference.getType()) ||
          reference.getParentRegion() != &function.getBody())
        return emitError(getSemanticLocation(named))
                   << "automatic variable '" << path
                   << "' in an argument of user-defined system task '"
                   << op.getCalleeName() << "' cannot be published to VPI",
               failure();
      if (!seen.insert(local).second)
        continue;
      std::optional<uint64_t> statement = local.getStatementScopeId();
      auto frame = llvm::find_if(frames, [&](const ScopeFrame &frame) {
        return frame.statement == statement;
      });
      if (frame == frames.end()) {
        frames.push_back({statement, {}});
        frame = std::prev(frames.end());
      }
      frame->locals.push_back({symbol, reference});
    }
    if (!frames.empty()) {
      if (llvm::none_of(
              frames, [](const ScopeFrame &frame) { return !frame.statement; }))
        frames.push_back(ScopeFrame{std::nullopt, {}});
      llvm::sort(frames, [](const ScopeFrame &lhs, const ScopeFrame &rhs) {
        return std::pair(lhs.statement.has_value(), lhs.statement.value_or(0)) <
               std::pair(rhs.statement.has_value(), rhs.statement.value_or(0));
      });
    }
  }
  auto unit = builder.getI64IntegerAttr(*function.getCodeUnitId());
  SmallVector<std::pair<Value, SmallVector<Value>>> activations;
  for (const ScopeFrame &frame : frames) {
    Value activation = sim::SimVPIFrameEnterOp::create(
        builder, location, context, unit,
        frame.statement ? builder.getI64IntegerAttr(*frame.statement)
                        : IntegerAttr{});
    SmallVector<Value> observed;
    for (auto [symbol, reference] : frame.locals) {
      sim::SimVPIFrameBindOp::create(builder, location, context, reference,
                                     symbol);
      observed.push_back(reference);
    }
    activations.push_back({activation, std::move(observed)});
  }
  sim::SimVPIUserSystemTaskOp::create(builder, location, context,
                                      call.getUserTaskSlotAttr());
  for (auto &[activation, observed] : llvm::reverse(activations))
    sim::SimVPIFrameLeaveOp::create(builder, location, context, activation,
                                    observed);
  if (failed(emitTerminationPoll(location)))
    return failure();
  return arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                   builder.getBoolAttr(false))
      .getResult();
}

FailureOr<Value>
UnitLowering::lowerAtSampledTick(semantic::SVCallExpressionOp call) {
  // The history of a call in an operand advances at each tick too, whether or
  // not the operand evaluates the call.
  SmallVector<semantic::SVCallExpressionOp> calls;
  call->walk<WalkOrder::PreOrder>([&](Operation *nested) {
    if (isa<semantic::SVClockingEventExpressionOp>(nested))
      return WalkResult::skip();
    if (auto inner = dyn_cast<semantic::SVCallExpressionOp>(nested);
        inner && inner.getIsSystemCall() &&
        !getHistoryFunction(inner.getCalleeName()).empty())
      calls.push_back(inner);
    return WalkResult::advance();
  });

  Block *begin = sampledTick->begin;
  if (!sampledTick->end) {
    Block *rest = begin->splitBlock(begin->begin());
    if (current == begin)
      current = rest;
    OpBuilder beginBuilder = OpBuilder::atBlockEnd(begin);
    cf::BranchOp::create(beginBuilder, call.getLoc(), rest);
    sampledTick->end = begin;
  }
  Block *resume = current;
  llvm::scope_exit restore([&] {
    sampledTick->advancing = false;
    setCurrent(resume);
  });
  sampledTick->advancing = true;
  for (semantic::SVCallExpressionOp nested : llvm::reverse(calls)) {
    if (sampledTick->results.contains(nested))
      continue;
    auto exit = cast<cf::BranchOp>(sampledTick->end->getTerminator());
    Block *rest = exit.getDest();
    exit.erase();
    setCurrent(sampledTick->end);
    FailureOr<Value> result = lowerSystemCallBody(nested);
    if (failed(result))
      return failure();
    sampledTick->end = current;
    cf::BranchOp::create(builder, nested.getLoc(), rest);
    sampledTick->results[nested] = *result;
  }
  return sampledTick->results.lookup(call);
}

FailureOr<Value>
UnitLowering::lowerSystemCallBody(semantic::SVCallExpressionOp op) {
  Location location = getSemanticLocation(op);
  SmallVector<Operation *> children = getChildren(op);
  StringRef name = op.getCalleeName();
  Value context = function.getBody().front().getArgument(0);
  auto i32 = builder.getI32Type();
  auto i64 = builder.getI64Type();

  auto constant = [&](IntegerType type, int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, type,
                                     builder.getIntegerAttr(type, value));
  };
  auto lowerInteger = [&](Operation *child,
                          IntegerType type) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    return convert(*value, type, isSignedNode(child), location);
  };
  auto convertResult = [&](Value value) -> FailureOr<Value> {
    FailureOr<Type> type = getNormalizedSemanticType(op);
    if (failed(type))
      return failure();
    return convert(value, *type, true, location);
  };
  auto dummyTaskResult = [&]() -> Value {
    return constant(builder.getI1Type(), 0);
  };

  if (op.getIsUserSystemTask())
    return lowerUserSystemTask(op);

  if (name == "$talos_upf_supply_control") {
    // A compiler-registered nonconstant system function underlies package UPF
    // (IEEE 1801-2018 11.2.3.3.4-.6); ordinary user functions cannot match this
    // system-call identity. Evaluate every argument exactly once.
    if (children.size() != 3)
      return emitError(location) << "malformed UPF supply intrinsic", failure();
    auto supply = lowerExpression(children[0]);
    auto voltage = lowerExpression(children[1]);
    auto state = lowerInteger(children[2], builder.getI32Type());
    if (failed(supply) || failed(voltage) || failed(state))
      return failure();
    auto real = convert(*voltage, builder.getF64Type(), true, location);
    if (failed(real))
      return failure();
    return convertResult(sim::SimSupplyControlOp::create(
        builder, location, builder.getI1Type(), context, *supply, *real, *state));
  }

  if (name == "$talos_upf_supply_set_state") {
    if (children.size() != 2)
      return emitError(location) << "malformed UPF supply-state intrinsic",
             failure();
    auto supply = lowerExpression(children[0]);
    auto state = lowerInteger(children[1], i32);
    if (failed(supply) || failed(state))
      return failure();
    return convertResult(sim::SimSupplyStateSetOp::create(
        builder, location, builder.getI1Type(), context, *supply, *state));
  }

  if (name == "$talos_upf_set_power_state") {
    if (children.size() != 2)
      return emitError(location) << "malformed UPF power-state intrinsic",
             failure();
    auto object = lowerExpression(children[0]);
    auto state = lowerExpression(children[1]);
    if (failed(object) || failed(state))
      return failure();
    return convertResult(upf::UPFSetPowerStateOp::create(
        builder, location, builder.getI1Type(), context, *object, *state));
  }

  if (name == "$talos_upf_supply_read") {
    // IEEE 1801-2018 11.2.3.2.6: the registered nonconstant intrinsic samples
    // exactly once. Retain diagnostics even when the public result is unused.
    if (children.size() != 1)
      return emitError(location) << "malformed UPF supply read intrinsic",
             failure();
    auto supply = lowerExpression(children[0]);
    if (failed(supply))
      return failure();
    return convertResult(sim::SimSupplyReadOp::create(
        builder, location, builder.getI64Type(), context, *supply));
  }
  if (name == "$talos_upf_partial_on_is_on") {
    // IEEE 1801-2018 6.47/11.2.3.2.8: Tcl executes after Slang elaboration.
    // Resolve this static policy now, never guess it during SV constant
    // folding.
    if (!children.empty())
      return emitError(location) << "malformed UPF partial-on policy intrinsic",
             failure();
    return convertResult(
        constant(builder.getI1Type(), upf::getPartialOnTranslation(function) ==
                                          upf::PartialOnTranslation::FullOn));
  }

  if (auto table = op.getSdfRuntimeAttr()) {
    auto log = table.getAs<StringAttr>("log");
    if (children.empty() || !log || !table.getAs<ArrayAttr>("paths"))
      return emitError(location) << "invalid runtime SDF annotation metadata",
             failure();
    auto stringType = sim::StringType::get(builder.getContext());
    FailureOr<Value> file = lowerExpression(children.front());
    if (succeeded(file))
      file = convert(*file, stringType, false, location);
    if (failed(file))
      return failure();
    Value logPath = sim::SimStringLiteralOp::create(builder, location,
                                                    stringType, log.getValue());
    sim::SimSDFAnnotateOp::create(builder, location, context, *file, logPath,
                                  table);
    return dummyTaskResult();
  }

  if (name == "$sdf_annotate" &&
      op->hasAttr("talos.sdf_compile_time_applied")) {
    // IEEE 1800-2017 32.9 makes this task load timing data. The frontend has
    // already resolved this statically named file into the exact Clause 30
    // attributes. The log belongs to execution of the task (1800-2023 32.9,
    // lrm-2023.txt:61511–61512).
    if (auto log = op.getSdfLogAttr()) {
      auto path = log.getAs<StringAttr>("path");
      auto entries = log.getAs<StringAttr>("entries");
      if (!path || !entries)
        return emitError(location) << "invalid SDF annotation log metadata",
               failure();
      auto stringType = sim::StringType::get(builder.getContext());
      Value outputPath = sim::SimStringLiteralOp::create(
          builder, location, stringType, path.getValue());
      Value outputEntries = sim::SimStringLiteralOp::create(
          builder, location, stringType, entries.getValue());
      sim::SimSDFAnnotationLogOp::create(builder, location, context, outputPath,
                                         outputEntries);
    }
    return dummyTaskResult();
  }

  if (name.starts_with("$async$") || name.starts_with("$sync$"))
    return lowerPlaSystemCall(op);

  if (name == "$timeunit" || name == "$timeprecision") {
    if (children.size() > 1) {
      emitError(location) << name << " accepts zero or one scope";
      return failure();
    }
    StringAttr targetPath = op.getSystemScopePathAttr();
    if (!children.empty())
      targetPath =
          children.front()->getAttrOfType<StringAttr>("referenced_path");
    if (!targetPath) {
      emitError(location) << name << " has no elaborated target scope";
      return failure();
    }
    auto targetScope = snapshot.scopes.find(targetPath);
    IntegerAttr scale;
    if (targetScope != snapshot.scopes.end()) {
      scale = name == "$timeunit" ? targetScope->second.unit
                                  : targetScope->second.precision;
    } else if (!children.empty()) {
      // The frontend froze the time scale of a $unit target.
      StringRef scaleName = name == "$timeunit" ? "target_time_unit_fs"
                                                : "target_time_precision_fs";
      scale = op->getAttrOfType<IntegerAttr>(scaleName);
    } else {
      StringRef scaleName = name == "$timeunit"
                                ? "system_scope_time_unit_fs"
                                : "system_scope_time_precision_fs";
      scale = op->getAttrOfType<IntegerAttr>(scaleName);
    }
    if (!scale) {
      emitError(location) << name << " target scope '" << targetPath.getValue()
                          << "' has no simulation descriptor";
      return failure();
    }
    if (!scale.getValue().isStrictlyPositive()) {
      emitError(location) << name << " target has no frozen time scale";
      return failure();
    }
    uint64_t femtoseconds = scale.getValue().getZExtValue();
    int32_t exponent = -15;
    while (femtoseconds > 1 && femtoseconds % 10 == 0) {
      femtoseconds /= 10;
      ++exponent;
    }
    if (femtoseconds != 1) {
      emitError(location) << name
                          << " target time scale is not a decimal power";
      return failure();
    }
    return convertResult(constant(i32, exponent));
  }

  if (name == "$asserton" || name == "$assertoff" || name == "$assertkill" ||
      name == "$assertpasson" || name == "$assertpassoff" ||
      name == "$assertfailon" || name == "$assertfailoff" ||
      name == "$assertnonvacuouson" || name == "$assertvacuousoff" ||
      name == "$assertcontrol") {
    auto action = sim::get<sim::metadata::AssertionControlAction>(op);
    auto actionArgument =
        sim::get<sim::metadata::AssertionControlActionArgument>(op);
    auto targets = sim::get<sim::metadata::AssertionControlIds>(op);
    if (static_cast<bool>(action) == static_cast<bool>(actionArgument) ||
        !targets) {
      emitError(location) << name
                          << " has no prepared assertion-control selection";
      return failure();
    }
    auto depths = sim::get<sim::metadata::AssertionControlDepths>(op);
    auto levelsArgument =
        sim::get<sim::metadata::AssertionControlLevelsArgument>(op);
    auto assertionTypes =
        sim::get<sim::metadata::AssertionControlAssertionTypes>(op);
    auto assertionTypesArgument =
        sim::get<sim::metadata::AssertionControlAssertionTypesArgument>(op);
    auto directiveTypes =
        sim::get<sim::metadata::AssertionControlDirectiveTypes>(op);
    auto directiveTypesArgument =
        sim::get<sim::metadata::AssertionControlDirectiveTypesArgument>(op);
    if (static_cast<bool>(depths) != static_cast<bool>(levelsArgument) ||
        static_cast<bool>(assertionTypes) !=
            static_cast<bool>(assertionTypesArgument) ||
        static_cast<bool>(directiveTypes) !=
            static_cast<bool>(directiveTypesArgument) ||
        (depths && depths.size() != targets.size()) ||
        (assertionTypes && assertionTypes.size() != targets.size()) ||
        (directiveTypes && directiveTypes.size() != targets.size())) {
      emitError(location)
          << name << " has malformed dynamic assertion-control metadata";
      return failure();
    }

    auto lowerControlInteger = [&](IntegerAttr argument,
                                   StringRef role) -> FailureOr<Value> {
      uint64_t index = argument.getValue().getZExtValue();
      if (index >= children.size()) {
        emitError(location)
            << name << " has an invalid assertion-control " << role << " index";
        return failure();
      }
      FailureOr<Value> lowered = lowerExpression(children[index]);
      if (failed(lowered))
        return failure();
      FailureOr<Value> converted =
          convert(*lowered, i64, isSignedNode(children[index]), location);
      if (failed(converted)) {
        emitError(getSemanticLocation(children[index]))
            << name << " " << role << " value is not an executable integer";
        return failure();
      }
      return *converted;
    };

    Value assertionTypeMask;
    if (assertionTypes) {
      FailureOr<Value> lowered =
          lowerControlInteger(assertionTypesArgument, "assertion-type mask");
      if (failed(lowered))
        return failure();
      assertionTypeMask = *lowered;
    }
    Value directiveTypeMask;
    if (directiveTypes) {
      FailureOr<Value> lowered =
          lowerControlInteger(directiveTypesArgument, "directive-type mask");
      if (failed(lowered))
        return failure();
      directiveTypeMask = *lowered;
    }
    Value levels;
    if (depths) {
      FailureOr<Value> lowered = lowerControlInteger(levelsArgument, "levels");
      if (failed(lowered))
        return failure();
      levels = *lowered;
    }
    Value dynamicAction;
    if (actionArgument) {
      FailureOr<Value> lowered =
          lowerControlInteger(actionArgument, "control type");
      if (failed(lowered))
        return failure();
      dynamicAction = *lowered;
    }

    Value zero;
    if (depths || assertionTypes || directiveTypes)
      zero = constant(i64, 0);

    // A dynamic mask receives the same validity check as a literal mask, but
    // at the point where the task executes and after its argument expressions
    // have been evaluated. All eight assertion-type bits are defined by IEEE
    // 1800-2017 20.12, including unique/unique0/priority violation reports.
    Value invalidMask;
    auto addInvalidMask = [&](Value mask, uint64_t supported) {
      Value unsupported = arith::AndIOp::create(builder, location, mask,
                                                constant(i64, ~supported));
      Value invalid = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, unsupported, zero);
      invalidMask = invalidMask ? arith::OrIOp::create(builder, location,
                                                       invalidMask, invalid)
                                : invalid;
    };
    if (assertionTypes)
      addInvalidMask(assertionTypeMask, UINT64_C(255));
    if (directiveTypes)
      addInvalidMask(directiveTypeMask, UINT64_C(7));
    if (invalidMask) {
      Block *invalid = addBlock();
      Block *valid = addBlock();
      cf::CondBranchOp::create(builder, location, invalidMask, invalid, valid);
      setCurrent(invalid);
      if (failed(emitRuntimeFatal(
              location,
              "assertion-control mask contains a value outside the assertion "
              "or directive types defined by IEEE 1800-2017 20.12")))
        return failure();
      setCurrent(valid);
    }

    Block *dynamicActionResume = nullptr;
    if (dynamicAction) {
      Value belowRange =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                dynamicAction, constant(i64, 1));
      Value aboveRange =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ugt,
                                dynamicAction, constant(i64, 11));
      Value invalidAction =
          arith::OrIOp::create(builder, location, belowRange, aboveRange);
      Block *invalid = addBlock();
      Block *valid = addBlock();
      dynamicActionResume = addBlock();
      cf::CondBranchOp::create(builder, location, invalidAction, invalid,
                               valid);
      setCurrent(invalid);
      emitRuntimeWarning(
          location,
          "$assertcontrol control type is outside the valid range 1 through "
          "11; the task has no effect");
      emitBranch(dynamicActionResume);
      setCurrent(valid);
      dynamicAction =
          arith::TruncIOp::create(builder, location, i32, dynamicAction);
    }

    ArrayRef<int64_t> targetValues = targets.asArrayRef();
    ArrayRef<int64_t> depthValues =
        depths ? depths.asArrayRef() : ArrayRef<int64_t>{};
    ArrayRef<int64_t> assertionTypeValues =
        assertionTypes ? assertionTypes.asArrayRef() : ArrayRef<int64_t>{};
    ArrayRef<int64_t> directiveTypeValues =
        directiveTypes ? directiveTypes.asArrayRef() : ArrayRef<int64_t>{};
    for (auto [index, target] : llvm::enumerate(targetValues)) {
      int64_t depth = depths ? depthValues[index] : -1;
      Value selected;
      auto addSelection = [&](Value condition) {
        selected = selected ? arith::AndIOp::create(builder, location, selected,
                                                    condition)
                            : condition;
      };
      if (depths && depth >= 0) {
        Value allLevels = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, levels, zero);
        Value includesDepth = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ugt, levels,
            constant(i64, static_cast<uint64_t>(depth)));
        addSelection(
            arith::OrIOp::create(builder, location, allLevels, includesDepth));
      }
      if (assertionTypes) {
        Value matched = arith::AndIOp::create(
            builder, location, assertionTypeMask,
            constant(i64, static_cast<uint64_t>(assertionTypeValues[index])));
        addSelection(arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, matched, zero));
      }
      if (directiveTypes && directiveTypeValues[index] != 0) {
        Value matched = arith::AndIOp::create(
            builder, location, directiveTypeMask,
            constant(i64, static_cast<uint64_t>(directiveTypeValues[index])));
        addSelection(arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, matched, zero));
      }
      if (!selected) {
        if (dynamicAction)
          sim::SimAssertionControlDynamicOp::create(
              builder, location, context, dynamicAction,
              builder.getI64IntegerAttr(target));
        else
          sim::SimAssertionControlOp::create(
              builder, location, context,
              sim::AssertionControlActionAttr::get(
                  builder.getContext(),
                  static_cast<sim::AssertionControlAction>(
                      static_cast<int32_t>(action.getInt()))),
              builder.getI64IntegerAttr(target));
        continue;
      }

      Block *apply = addBlock();
      Block *resume = addBlock();
      cf::CondBranchOp::create(builder, location, selected, apply, resume);
      setCurrent(apply);
      if (dynamicAction)
        sim::SimAssertionControlDynamicOp::create(
            builder, location, context, dynamicAction,
            builder.getI64IntegerAttr(target));
      else
        sim::SimAssertionControlOp::create(
            builder, location, context,
            sim::AssertionControlActionAttr::get(
                builder.getContext(),
                static_cast<sim::AssertionControlAction>(
                    static_cast<int32_t>(action.getInt()))),
            builder.getI64IntegerAttr(target));
      emitBranch(resume);
      setCurrent(resume);
    }
    if (dynamicActionResume) {
      emitBranch(dynamicActionResume);
      setCurrent(dynamicActionResume);
    }
    return dummyTaskResult();
  }

  if (name == "$countdrivers") {
    if (children.empty() || children.size() > 6) {
      emitError(location) << "$countdrivers requires one to six arguments";
      return failure();
    }
    FailureOr<Value> net = lowerScalarNet(children.front());
    if (failed(net))
      return failure();
    auto netType =
        *net ? dyn_cast<sim::NetType>(net->getType()) : sim::NetType{};
    if (!netType || sim::getPackedWidth(netType.getElementType()) != 1) {
      emitError(getSemanticLocation(children.front()))
          << "$countdrivers requires a scalar net or a net bit";
      return failure();
    }
    auto counts = sim::SimNetCountDriversOp::create(
        builder, location, TypeRange{i32, i32, i32, i32, i32}, *net);
    SmallVector<Value, 5> values{counts.getForced(), counts.getTotal(),
                                 counts.getZero(), counts.getOne(),
                                 counts.getUnknown()};
    for (size_t index = 1; index != children.size(); ++index) {
      Operation *actual = children[index];
      if (auto assignment =
              dyn_cast<semantic::SVAssignmentExpressionOp>(actual)) {
        SmallVector<Operation *> outputChildren = getChildren(assignment);
        if (outputChildren.size() == 2) {
          Operation *placeholder = outputChildren[1];
          while (isa<semantic::SVConversionExpressionOp>(placeholder)) {
            SmallVector<Operation *> converted = getChildren(placeholder);
            if (converted.size() != 1)
              break;
            placeholder = converted.front();
          }
          if (isa<semantic::SVEmptyArgumentExpressionOp>(placeholder))
            actual = outputChildren.front();
        }
      }
      FailureOr<Value> destination = lowerWriteTarget(actual);
      Type destinationType = succeeded(destination)
                                 ? getReferenceElementType(*destination)
                                 : Type{};
      if (!destinationType) {
        emitError(getSemanticLocation(actual))
            << "$countdrivers output argument must be a writable variable";
        return failure();
      }
      FailureOr<Value> converted =
          convert(values[index - 1], destinationType, false, location);
      if (failed(converted) ||
          failed(storeReference(*destination, *converted, location)))
        return failure();
    }
    Value multiple =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ugt,
                              counts.getTotal(), constant(i32, 1));
    return convertResult(multiple);
  }

  if (isRealConversion(name))
    return lowerRealConversionSystemCall(op);

  if (name == "$urandom" || name == "$srandom") {
    constexpr size_t maximum = 1;
    size_t minimum = name == "$urandom" ? 0 : 1;
    if (children.size() < minimum || children.size() > maximum) {
      emitError(location) << name
                          << (name == "$urandom"
                                  ? " accepts zero or one seed argument"
                                  : " requires exactly one seed argument");
      return failure();
    }
    if (!children.empty()) {
      FailureOr<Value> seed32 = lowerInteger(children.front(), i32);
      if (failed(seed32))
        return failure();
      Value seed = arith::ExtUIOp::create(builder, location, i64, *seed32);
      sim::SimRandomSeedOp::create(builder, location, context, seed);
    }
    if (name == "$srandom")
      return dummyTaskResult();
    Value value = sim::SimRandomNextOp::create(builder, location, i64, context);
    value = arith::TruncIOp::create(builder, location, i32, value);
    return convertResult(value);
  }

  if (name == "$urandom_range") {
    if (children.empty() || children.size() > 2) {
      emitError(location) << "$urandom_range requires one or two arguments";
      return failure();
    }
    FailureOr<Value> first32 = lowerInteger(children[0], i32);
    if (failed(first32))
      return failure();
    Value first = arith::ExtUIOp::create(builder, location, i64, *first32);
    Value second = constant(i64, 0);
    if (children.size() == 2) {
      FailureOr<Value> second32 = lowerInteger(children[1], i32);
      if (failed(second32))
        return failure();
      second = arith::ExtUIOp::create(builder, location, i64, *second32);
    }
    Value firstBelow = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ult, first, second);
    Value low =
        arith::SelectOp::create(builder, location, firstBelow, first, second);
    Value high =
        arith::SelectOp::create(builder, location, firstBelow, second, first);
    Value extent = arith::SubIOp::create(builder, location, high, low);
    extent = arith::AddIOp::create(builder, location, extent, constant(i64, 1));
    Value draw = sim::SimRandomBoundedOp::create(builder, location, i64,
                                                 context, extent);
    Value value = arith::AddIOp::create(builder, location, low, draw);
    return convertResult(value);
  }

  if (name == "$random") {
    if (children.size() > 1) {
      emitError(location) << "$random accepts zero or one seed argument";
      return failure();
    }
    FailureOr<Value> seedDestination = failure();
    if (!children.empty()) {
      // The elaborated inout argument commonly carries an implicit integral
      // conversion.  That conversion describes the value passed to the
      // system function, but it is not itself an lvalue.  Preserve the
      // underlying writable variable so the updated seed is stored back.
      Operation *seedNode = children.front();
      while (isa<semantic::SVConversionExpressionOp>(seedNode)) {
        SmallVector<Operation *> converted = getChildren(seedNode);
        if (converted.size() != 1)
          break;
        seedNode = converted.front();
      }
      seedDestination = [&] {
        llvm::SaveAndRestore<bool> sensitiveCallTarget(
            sensitiveImplicitEventWriteTarget, observesImplicitEvent());
        return lowerExpression(seedNode, true);
      }();
      if (failed(seedDestination)) {
        emitError(getSemanticLocation(seedNode))
            << "$random seed must be a writable integral variable";
        return failure();
      }
      FailureOr<Value> seedValue =
          loadReference(*seedDestination, getSemanticLocation(seedNode));
      if (failed(seedValue))
        return failure();
      FailureOr<Value> seed32 =
          convert(*seedValue, i32, isSignedNode(seedNode), location);
      if (failed(seed32))
        return failure();
      Value low = constant(i32, INT32_MIN);
      Value high = constant(i32, INT32_MAX);
      auto draw = sim::SimRandomDistributionOp::create(
          builder, location, TypeRange{i32, i32}, context,
          sim::RandomDistribution::Uniform, *seed32, low, high);

      Type destinationType = getReferenceElementType(*seedDestination);
      FailureOr<Value> updated =
          convert(draw.getNextSeed(), destinationType, true, location);
      if (failed(updated) ||
          failed(storeReference(*seedDestination, *updated, location)))
        return failure();
      return convertResult(draw.getResult());
    }
    Value value =
        sim::SimLegacyRandomOp::create(builder, location, i32, context);
    return convertResult(value);
  }

  // IEEE 1800 20.15 and normative Annex N. Every $dist_* function leads with
  // an inout seed and is followed by one or two shape parameters. Annex N
  // defines a separate seed-threaded generator for these functions; it does
  // not draw from or reseed the active process stream.
  std::optional<sim::RandomDistribution> distribution =
      llvm::StringSwitch<std::optional<sim::RandomDistribution>>(name)
          .Case("$dist_uniform", sim::RandomDistribution::Uniform)
          .Case("$dist_normal", sim::RandomDistribution::Normal)
          .Case("$dist_exponential", sim::RandomDistribution::Exponential)
          .Case("$dist_poisson", sim::RandomDistribution::Poisson)
          .Case("$dist_chi_square", sim::RandomDistribution::ChiSquare)
          .Case("$dist_t", sim::RandomDistribution::T)
          .Case("$dist_erlang", sim::RandomDistribution::Erlang)
          .Default(std::nullopt);
  if (distribution) {
    bool twoParameters = *distribution == sim::RandomDistribution::Uniform ||
                         *distribution == sim::RandomDistribution::Normal ||
                         *distribution == sim::RandomDistribution::Erlang;
    size_t expected = twoParameters ? 3 : 2;
    if (children.size() != expected) {
      emitError(location) << name << " requires exactly " << expected
                          << " arguments";
      return failure();
    }
    Operation *seed = children[0];
    if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(seed)) {
      SmallVector<Operation *> outputChildren = getChildren(assignment);
      if (outputChildren.size() == 2)
        seed = outputChildren.front();
    }
    FailureOr<Value> seedDestination = [&] {
      llvm::SaveAndRestore<bool> sensitiveCallTarget(
          sensitiveImplicitEventWriteTarget, observesImplicitEvent());
      return lowerExpression(seed, true);
    }();
    if (failed(seedDestination)) {
      emitError(getSemanticLocation(seed))
          << name << " seed must be a writable integral variable";
      return failure();
    }
    FailureOr<Value> seedValue =
        loadReference(*seedDestination, getSemanticLocation(seed));
    if (failed(seedValue))
      return failure();
    FailureOr<Value> seed32 =
        convert(*seedValue, i32, isSignedNode(seed), location);
    if (failed(seed32))
      return failure();
    FailureOr<Value> first = lowerInteger(children[1], i32);
    if (failed(first))
      return failure();
    Value second = constant(i32, 0);
    if (twoParameters) {
      FailureOr<Value> lowered = lowerInteger(children[2], i32);
      if (failed(lowered))
        return failure();
      second = *lowered;
    }
    auto draw = sim::SimRandomDistributionOp::create(
        builder, location, TypeRange{i32, i32}, context, *distribution, *seed32,
        *first, second);

    Type destinationType = getReferenceElementType(*seedDestination);
    FailureOr<Value> updated =
        convert(draw.getNextSeed(), destinationType, true, location);
    if (failed(updated) ||
        failed(storeReference(*seedDestination, *updated, location)))
      return failure();
    return convertResult(draw.getResult());
  }

  std::optional<sim::StochasticQueueAction> queueAction =
      llvm::StringSwitch<std::optional<sim::StochasticQueueAction>>(name)
          .Case("$q_initialize", sim::StochasticQueueAction::Initialize)
          .Case("$q_add", sim::StochasticQueueAction::Add)
          .Case("$q_remove", sim::StochasticQueueAction::Remove)
          .Case("$q_full", sim::StochasticQueueAction::Full)
          .Case("$q_exam", sim::StochasticQueueAction::Exam)
          .Default(std::nullopt);
  if (queueAction) {
    size_t expected = name == "$q_full" ? 2 : 4;
    if (children.size() != expected) {
      emitError(location) << name << " requires exactly " << expected
                          << " arguments";
      return failure();
    }

    Type logic32 = sim::LogicType::get(function.getContext(), 32);
    Type logic64 = sim::LogicType::get(function.getContext(), 64);
    auto lowerLogic32 = [&](Operation *child) -> FailureOr<Value> {
      FailureOr<Value> value = lowerExpression(child);
      if (failed(value))
        return failure();
      return convert(*value, logic32, isSignedNode(child),
                     getSemanticLocation(child));
    };
    auto outputTarget = [&](Operation *actual) -> Operation * {
      auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(actual);
      if (!assignment)
        return actual;
      SmallVector<Operation *> outputChildren = getChildren(assignment);
      if (outputChildren.size() != 2)
        return actual;
      Operation *placeholder = outputChildren[1];
      while (isa<semantic::SVConversionExpressionOp>(placeholder)) {
        SmallVector<Operation *> converted = getChildren(placeholder);
        if (converted.size() != 1)
          break;
        placeholder = converted.front();
      }
      return isa<semantic::SVEmptyArgumentExpressionOp>(placeholder)
                 ? outputChildren.front()
                 : actual;
    };
    auto storeOutput = [&](Operation *actual, Value value,
                           bool sourceSigned = false) -> LogicalResult {
      Operation *target = outputTarget(actual);
      FailureOr<Value> destination = lowerWriteTarget(target);
      Type destinationType = succeeded(destination)
                                 ? getReferenceElementType(*destination)
                                 : Type{};
      if (!destinationType) {
        emitError(getSemanticLocation(target))
            << name << " output argument must be a writable variable";
        return failure();
      }
      FailureOr<Value> converted =
          convert(value, destinationType, sourceSigned, location);
      if (failed(converted))
        return failure();
      return storeReference(*destination, *converted, location);
    };

    FailureOr<Value> id = lowerLogic32(children[0]);
    if (failed(id))
      return failure();
    auto plane = builder.getI32Type();
    Value zero = sim::SimLogicConstantOp::create(
        builder, location, logic32, builder.getIntegerAttr(plane, 0),
        builder.getIntegerAttr(plane, 0));
    Value first = zero;
    Value second = zero;
    if (*queueAction == sim::StochasticQueueAction::Initialize ||
        *queueAction == sim::StochasticQueueAction::Add) {
      FailureOr<Value> loweredFirst = lowerLogic32(children[1]);
      FailureOr<Value> loweredSecond = lowerLogic32(children[2]);
      if (failed(loweredFirst) || failed(loweredSecond))
        return failure();
      first = *loweredFirst;
      second = *loweredSecond;
    } else if (*queueAction == sim::StochasticQueueAction::Exam) {
      FailureOr<Value> loweredCode = lowerLogic32(children[1]);
      if (failed(loweredCode))
        return failure();
      first = *loweredCode;
    }

    auto scale = sim::get<sim::metadata::DelayScale>(function);
    if (!scale || !scale.getValue().isStrictlyPositive()) {
      function.emitError("code unit has no valid frozen time scale");
      return failure();
    }
    auto queue = sim::SimStochasticQueueOp::create(
        builder, location, TypeRange{logic64, logic64, i32}, context,
        *queueAction, *id, first, second, scale.getValue().getZExtValue());

    size_t statusIndex = name == "$q_full" ? 1 : 3;
    if (*queueAction == sim::StochasticQueueAction::Remove) {
      if (failed(storeOutput(children[1], queue.getPrimary())) ||
          failed(storeOutput(children[2], queue.getSecondary())))
        return failure();
    } else if (*queueAction == sim::StochasticQueueAction::Exam) {
      if (failed(storeOutput(children[2], queue.getPrimary())))
        return failure();
    }
    if (failed(storeOutput(children[statusIndex], queue.getStatus())))
      return failure();
    if (*queueAction == sim::StochasticQueueAction::Full)
      return convertResult(queue.getPrimary());
    return dummyTaskResult();
  }

  auto sampledValue = [&](Operation *expression) -> FailureOr<Value> {
    return lowerSampledValue(expression, location);
  };
  auto sampledSiteID = [&]() {
    auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
    uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
    return stableCodeUnitID(
        (function.getSymName() + ".$sampled." + Twine(node) + "." + Twine(name))
            .str());
  };
  auto sampledHistory = [&](Value current, Value gate,
                            uint64_t depth) -> FailureOr<Value> {
    // The ring holds the samples of this code's own evaluations. Code that
    // runs only on some ticks of its clock would compare with an older tick
    // than the most recent prior one (16.9.3).
    if (conditionalAssertionEvaluation)
      return emitError(location)
                 << name
                 << " in an assertion evaluated only on some clock ticks "
                    "currently requires a clock on whole signals and an "
                    "operand of whole packed static variables, constants "
                    "and automatic variables",
             failure();
    Value previous = sim::SimSampledHistoryOp::create(
                         builder, location, current.getType(), context, current,
                         gate, builder.getI64IntegerAttr(sampledSiteID()),
                         builder.getI64IntegerAttr(depth))
                         .getResult();
    // A plain static variable without an initializer already has the type
    // default represented by the runtime ring. Keep that common path unchanged.
    if (!needsExpressionHistoryDefault(children.front()))
      return previous;
    // A parallel one-bit history describes which samples actually exist.
    // It uses the same gate/depth and the existing instruction/ABI. Underflow
    // evaluates the expression's default, rather than the result type's zero/X.
    uint64_t validID = historyValidityID(sampledSiteID());
    Value valid = sim::SimSampledHistoryOp::create(
        builder, location, builder.getI1Type(), context,
        constant(builder.getI1Type(), 1), gate,
        builder.getI64IntegerAttr(validID), builder.getI64IntegerAttr(depth));
    Block *missing = addBlock();
    Block *join = addBlock();
    join->addArgument(current.getType(), location);
    cf::CondBranchOp::create(builder, location, valid, join,
                             ValueRange{previous}, missing, ValueRange{});
    setCurrent(missing);
    bool savedDefaults = sampleAssertionDefaults;
    sampleAssertionDefaults = true;
    FailureOr<Value> initial = lowerSampledValue(children.front(), location);
    sampleAssertionDefaults = savedDefaults;
    if (failed(initial))
      return failure();
    // A real history holds bit patterns.
    if (isa<FloatType>((*initial).getType()) &&
        (*initial).getType() != current.getType())
      initial = arith::BitcastOp::create(builder, location, current.getType(),
                                         *initial)
                    .getResult();
    cf::BranchOp::create(builder, location, join, ValueRange{*initial});
    setCurrent(join);
    return join->getArgument(0);
  };

  if (name == "$sampled") {
    if (children.size() != 1) {
      emitError(location) << "$sampled requires exactly one argument";
      return failure();
    }
    FailureOr<Value> sampled = lowerSampledValue(
        children.front(), location, /*allowString=*/true,
        /*allowAnySampled=*/true);
    return failed(sampled) ? FailureOr<Value>(failure())
                           : convertResult(*sampled);
  }

  if (isGlobalFutureSampledFunction(name)) {
    if (children.size() != 1) {
      emitError(location) << name << " requires exactly one argument";
      return failure();
    }
    if (!sim::has<sim::metadata::GlobalFutureResolver>(function)) {
      emitError(location)
          << name << " requires the detached global-future assertion resolver";
      return failure();
    }
    FailureOr<Value> future = sampledValue(children.front());
    if (failed(future))
      return failure();
    if (name == "$future_gclk")
      return convertResult(*future);

    Value current = globalFutureCurrentCaptures.lookup(op.getOperation());
    if (!current) {
      emitError(location) << name << " has no frozen endpoint value";
      return failure();
    }
    FailureOr<Value> equal =
        conditionalEqual(current, *future, current.getType(), location,
                         /*caseEquality=*/true);
    if (failed(equal))
      return failure();
    if (name == "$steady_gclk")
      return convertResult(*equal);
    if (name == "$changing_gclk")
      return convertResult(arith::XOrIOp::create(
          builder, location, *equal, constant(builder.getI1Type(), 1)));

    FailureOr<Value> currentScalar = toPackedScalar(current, location);
    FailureOr<Value> futureScalar = toPackedScalar(*future, location);
    if (failed(currentScalar) || failed(futureScalar))
      return failure();
    bool rising = name == "$rising_gclk";
    Value currentBit, futureBit;
    if (isa<sim::LogicType>((*currentScalar).getType())) {
      Type bitType = sim::LogicType::get(function.getContext(), 1);
      currentBit = sim::SimLogicExtractOp::create(builder, location, bitType,
                                                  *currentScalar, 0);
      futureBit = sim::SimLogicExtractOp::create(builder, location, bitType,
                                                 *futureScalar, 0);
      Value target = sim::SimLogicConstantOp::create(
          builder, location, bitType,
          builder.getIntegerAttr(builder.getI1Type(), rising ? 1 : 0),
          builder.getIntegerAttr(builder.getI1Type(), 0));
      Value currentIsTarget = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
          currentBit, target);
      Value futureIsTarget = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
          futureBit, target);
      Value currentIsNotTarget = arith::XOrIOp::create(
          builder, location, currentIsTarget, constant(builder.getI1Type(), 1));
      return convertResult(arith::AndIOp::create(
          builder, location, currentIsNotTarget, futureIsTarget));
    }
    auto integer = cast<IntegerType>((*currentScalar).getType());
    auto bit = [&](Value value) -> Value {
      if (integer.getWidth() == 1)
        return value;
      return arith::TruncIOp::create(builder, location, builder.getI1Type(),
                                     value);
    };
    currentBit = bit(*currentScalar);
    futureBit = bit(*futureScalar);
    Value target = constant(builder.getI1Type(), rising ? 1 : 0);
    Value currentIsTarget = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, currentBit, target);
    Value futureIsTarget = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, futureBit, target);
    return convertResult(arith::AndIOp::create(
        builder, location,
        arith::XOrIOp::create(builder, location, currentIsTarget,
                              constant(builder.getI1Type(), 1)),
        futureIsTarget));
  }

  bool globalPastFunction = isGlobalPastSampledFunction(name);
  StringRef historyName = getHistoryFunction(name);
  if (!historyName.empty()) {
    Operation *resolvedClock = nullptr;
    if (!globalPastFunction && children.size() == op.getArgumentCount() + 1 &&
        isa<semantic::SVSignalEventControlOp, semantic::SVEventListControlOp>(
            children.back()))
      resolvedClock = children.pop_back_val();
    size_t maximum = globalPastFunction ? 1 : historyName == "$past" ? 4 : 2;
    if (children.empty() || children.size() > maximum) {
      emitError(location) << name << " requires "
                          << (globalPastFunction       ? "exactly one"
                              : historyName == "$past" ? "one to four"
                                                       : "one or two")
                          << " arguments";
      return failure();
    }
    if (sampleAssertionDefaults) {
      if (historyName == "$past") {
        FailureOr<Value> initial = sampledValue(children.front());
        return failed(initial) ? FailureOr<Value>(failure())
                               : convertResult(*initial);
      }
      return convertResult(
          constant(builder.getI1Type(), historyName == "$stable"));
    }
    if (sampledTick && sampleAssertionValues && !clockedHistoryRead &&
        !conditionalAssertionEvaluation) {
      if (Value result = sampledTick->results.lookup(op))
        return result;
      if (!sampledTick->advancing)
        return lowerAtSampledTick(op);
    }
    Operation *clockArgument = nullptr;
    semantic::SVSignalEventControlOp explicitEvent;
    if (!globalPastFunction &&
        ((historyName == "$past" && children.size() >= 4) ||
         (historyName != "$past" && children.size() >= 2)))
      clockArgument = children.back();
    if (clockArgument) {
      auto clocking =
          dyn_cast<semantic::SVClockingEventExpressionOp>(clockArgument);
      SmallVector<Operation *> clockingChildren =
          clocking ? getChildren(clocking) : SmallVector<Operation *>{};
      explicitEvent = clockingChildren.size() == 1
                          ? dyn_cast<semantic::SVSignalEventControlOp>(
                                clockingChildren.front())
                          : semantic::SVSignalEventControlOp{};
    }
    Operation *gateExpression =
        historyName == "$past" && !globalPastFunction && children.size() >= 3 &&
                !isa<semantic::SVEmptyArgumentExpressionOp>(children[2])
            ? normalizeHistoryGate(children[2])
            : nullptr;

    uint64_t depth = 1;
    if (historyName == "$past" && !globalPastFunction && children.size() >= 2 &&
        !isa<semantic::SVEmptyArgumentExpressionOp>(children[1])) {
      std::optional<StringRef> spelling =
          getElaboratedConstantSpelling(children[1]);
      if (!spelling) {
        emitError(getSemanticLocation(children[1]))
            << "$past history depth must be a constant positive integer";
        return failure();
      }
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(*spelling, 64, getSemanticLocation(children[1]));
      if (failed(parsed) || !parsed->unknown.isZero() ||
          parsed->value.isZero() || parsed->value.isNegative()) {
        emitError(getSemanticLocation(children[1]))
            << "$past history depth must be a constant positive integer";
        return failure();
      }
      depth = parsed->value.getZExtValue();
    }

    // IEEE 1800-2023 16.9.3 samples expression1 at every tick of its clock.
    // A concurrent predicate is evaluated once per tick of its own clock, so
    // the history of its evaluations is that sequence of samples. Procedural
    // code may evaluate the call several times in a tick, as in a loop, or
    // in none, so there a clocked sampler records each static variable, and
    // expression1 is evaluated over those past samples. A monitor with local
    // variables evaluates only what its live attempts reach, so that holds for
    // it too. Automatic variables keep their current values (16.5.1).
    Operation *historyClock = nullptr;
    HistoryFailure reason;
    // The evaluator of a sampled expression runs at the ticks of another clock
    // or in every time step.
    if (!clockedHistoryRead &&
        (!sampleAssertionValues || resolvedClock != nullptr ||
         function.getEntryKind() == sim::EntryKind::Observer ||
         conditionalAssertionEvaluation || gateExpression != nullptr ||
         needsSampleClockObserver(explicitEvent) ||
         isEvaluatedAtTicks(children.front())) &&
        !globalPastFunction) {
      Operation *clock =
          clockArgument ? explicitEvent.getOperation()
                        : (resolvedClock ? resolvedClock : activeSampledClock);
      auto inferredEvent = dyn_cast_or_null<semantic::SVSignalEventControlOp>(
          resolveHistoryClock(clock));
      // An inferred computed event from activeSampledClock (without a
      // frontend-resolved clock) may depend on the caller's activation.
      if ((clockArgument || resolvedClock ||
           !hasComputedOperand(inferredEvent)) &&
          canLowerClockedHistory(children.front(), gateExpression, clock,
                                 reason)) {
        // The history of the evaluations would miss each tick at which the
        // procedure does not evaluate the call (IEEE 1800-2023 16.9.3).
        if (!clockArgument && !resolvedClock &&
            needsSampleClockObserver(inferredEvent)) {
          emitError(location)
              << historyName
              << " with an inferred clock that has a real iff condition is "
                 "not supported";
          return failure();
        }
        historyClock = clock;
      }
    }

    bool alternateClock = globalPastFunction;
    if (clockArgument && !historyClock && !clockedHistoryRead) {
      SmallVector<Operation *> explicitChildren =
          explicitEvent ? getChildren(explicitEvent)
                        : SmallVector<Operation *>{};
      size_t expectedExplicitChildren =
          explicitEvent && explicitEvent.getHasIff() ? 2 : 1;
      auto explicitSignal = explicitChildren.size() == expectedExplicitChildren
                                ? dyn_cast<semantic::SVNamedValueExpressionOp>(
                                      explicitChildren.front())
                                : semantic::SVNamedValueExpressionOp{};
      auto explicitCondition =
          explicitEvent && explicitEvent.getHasIff() &&
                  explicitChildren.size() == 2
              ? dyn_cast<semantic::SVNamedValueExpressionOp>(
                    explicitChildren[1])
              : semantic::SVNamedValueExpressionOp{};
      if (!explicitSignal ||
          (explicitEvent.getHasIff() && !explicitCondition)) {
        emitError(getSemanticLocation(clockArgument))
            << name
            << " explicit clocks currently require one direct named-"
               "signal edge and an optional direct named iff "
               "condition";
        return failure();
      }

      auto activeEvent = dyn_cast_or_null<semantic::SVSignalEventControlOp>(
          activeSampledClock);
      SmallVector<Operation *> activeChildren =
          activeEvent ? getChildren(activeEvent) : SmallVector<Operation *>{};
      size_t expectedActiveChildren =
          activeEvent && activeEvent.getHasIff() ? 2 : 1;
      auto activeSignal = activeChildren.size() == expectedActiveChildren
                              ? dyn_cast<semantic::SVNamedValueExpressionOp>(
                                    activeChildren.front())
                              : semantic::SVNamedValueExpressionOp{};
      auto activeCondition =
          activeEvent && activeEvent.getHasIff() && activeChildren.size() == 2
              ? dyn_cast<semantic::SVNamedValueExpressionOp>(activeChildren[1])
              : semantic::SVNamedValueExpressionOp{};
      if (!activeSignal || (activeEvent.getHasIff() && !activeCondition)) {
        emitError(getSemanticLocation(clockArgument))
            << name
            << (sampleAssertionValues
                    ? " explicit clock requires a matching statically "
                      "enclosing direct event control"
                    : " explicit clock outside a procedure clocked by it "
                      "currently requires whole packed static variable "
                      "operands");
        return failure();
      }
      auto explicitPath = explicitSignal.getReferencedPathAttr();
      auto activePath = activeSignal.getReferencedPathAttr();
      bool sameCondition = explicitEvent.getHasIff() == activeEvent.getHasIff();
      if (sameCondition && explicitEvent.getHasIff()) {
        auto explicitConditionPath = explicitCondition.getReferencedPathAttr();
        auto activeConditionPath = activeCondition.getReferencedPathAttr();
        sameCondition = explicitConditionPath && activeConditionPath &&
                        explicitConditionPath == activeConditionPath;
      }
      alternateClock =
          !explicitPath || !activePath || explicitPath != activePath ||
          explicitEvent.getEdgeKind() != activeEvent.getEdgeKind() ||
          !sameCondition;
      if (alternateClock && !sampleAssertionValues) {
        emitError(getSemanticLocation(clockArgument))
            << name
            << " on a clock other than its procedure's currently requires "
               "whole packed static variable operands";
        return failure();
      }
    }

    // A predicate's sample on another clock needs that clock's sampler too.
    if (alternateClock && !historyClock) {
      Operation *sampleClock =
          globalPastFunction ? op.getOperation() : explicitEvent.getOperation();
      if (canLowerClockedHistory(children.front(), gateExpression, sampleClock,
                                 reason))
        historyClock = sampleClock;
    }

    FailureOr<Value> current = failure();
    Value previous;
    if (clockedHistoryRead) {
      // A history of this history: canLowerClockedHistory has checked that
      // both count the same ticks (or chain via an unwritten-in-SV VPI gate).
      const ClockedHistoryRead outer = *clockedHistoryRead;
      auto readEarlier = [&](uint64_t ticks) -> FailureOr<Value> {
        ClockedHistoryRead nested = outer;
        if (ticks > 0) {
          ClockedHistoryStage &back = nested.stages.back();
          if (isSameHistoryGate(back.gate, gateExpression)) {
            back.depth += ticks;
            back.age += ticks;
          } else {
            nested.stages.push_back(ClockedHistoryStage{
                back.clock, gateExpression, ticks, ticks - 1});
          }
        }
        std::optional<ClockedHistoryRead> saved = clockedHistoryRead;
        clockedHistoryRead = std::move(nested);
        FailureOr<Value> value =
            lowerSampledValue(children.front(), location, /*allowString=*/true);
        clockedHistoryRead = std::move(saved);
        return value;
      };
      FailureOr<Value> past = readEarlier(depth);
      if (failed(past))
        return failure();
      if (historyName == "$past")
        return convertResult(*past);
      previous = *past;
      current = readEarlier(0);
      if (failed(current))
        return failure();
      if (isa<FloatType>(previous.getType()) &&
          (historyName == "$rose" || historyName == "$fell")) {
        emitError(getSemanticLocation(children.front()))
            << historyName << " requires an integral expression";
        return failure();
      }
    } else if (historyClock) {
      if (historyName == "$past") {
        FailureOr<Value> past =
            lowerClockedHistory(children.front(), gateExpression, historyClock,
                                depth, depth - 1, location);
        return failed(past) ? FailureOr<Value>(failure())
                            : convertResult(*past);
      }
      current = lowerSampledValue(children.front(), location,
                                  /*allowString=*/historyName == "$changed" ||
                                      historyName == "$stable");
      if (failed(current))
        return failure();
      if (isa<FloatType>((*current).getType()) &&
          (historyName == "$rose" || historyName == "$fell")) {
        emitError(getSemanticLocation(children.front()))
            << historyName << " requires an integral expression";
        return failure();
      }
      FailureOr<Value> prior = lowerClockedHistory(
          children.front(), nullptr, historyClock, 1, 0, location);
      if (failed(prior))
        return failure();
      previous = *prior;
    } else if (alternateClock) {
      Operation *sampleClock =
          globalPastFunction ? op.getOperation() : explicitEvent.getOperation();
      if (historyName == "$past") {
        FailureOr<Value> past =
            lowerAlternateClockSample(children.front(), gateExpression,
                                      sampleClock, depth, depth - 1, location);
        return failed(past) ? FailureOr<Value>(failure())
                            : convertResult(*past);
      }
      current = lowerSampledValue(children.front(), location,
                                  /*allowString=*/historyName == "$changed" ||
                                      historyName == "$stable");
      FailureOr<Value> prior = lowerAlternateClockSample(
          children.front(), nullptr, sampleClock, 1, 0, location);
      if (failed(current) || failed(prior))
        return failure();
      previous = *prior;
    } else {
      if (!sampleAssertionValues &&
          isConditionallyEvaluatedInProcedure(op, activeSampledClock)) {
        if (reason.differentGates && name == "$past" && !loopTargets.empty())
          emitError(location)
              << "Nested $past in this loop needs the same gate on both calls";
        else if (!reason.variable.empty())
          emitError(location) << "cannot sample '" << reason.variable << "'";
        else
          emitError(location) << "unsupported operand of '" << name
                              << "' in a conditional statement";
        return failure();
      }
      current = sampledValue(children.front());
      if (failed(current))
        return failure();
      Value gate = constant(builder.getI1Type(), 1);
      if (gateExpression) {
        FailureOr<Value> sampledGate = sampledValue(gateExpression);
        if (failed(sampledGate))
          return failure();
        FailureOr<Value> truth =
            truthValue(*sampledGate, getSemanticLocation(gateExpression));
        if (failed(truth))
          return failure();
        gate = *truth;
      }
      // IEEE 1800-2023 16.9.3 admits a real expression. Its history is the
      // bit pattern of each sample.
      auto real = dyn_cast<FloatType>((*current).getType());
      Value sample = *current;
      if (real)
        sample = arith::BitcastOp::create(
            builder, location, builder.getIntegerType(real.getWidth()), sample);
      FailureOr<Value> prior = sampledHistory(sample, gate, depth);
      if (failed(prior))
        return failure();
      previous = *prior;
      if (historyName == "$past")
        return convertResult(
            real ? arith::BitcastOp::create(builder, location, real, previous)
                       .getResult()
                 : previous);
      if (real) {
        if (historyName == "$rose" || historyName == "$fell") {
          emitError(getSemanticLocation(children.front()))
              << historyName << " requires an integral expression";
          return failure();
        }
        current = sample;
      }
    }

    FailureOr<Value> equal =
        conditionalEqual(*current, previous, (*current).getType(), location,
                         /*caseEquality=*/true);
    if (failed(equal))
      return failure();
    if (historyName == "$stable")
      return convertResult(*equal);
    if (historyName == "$changed") {
      Value one = constant(builder.getI1Type(), 1);
      return convertResult(
          arith::XOrIOp::create(builder, location, *equal, one));
    }

    FailureOr<Value> currentScalar = toPackedScalar(*current, location);
    FailureOr<Value> previousScalar = toPackedScalar(previous, location);
    if (failed(currentScalar) || failed(previousScalar))
      return failure();
    Value currentBit, previousBit;
    if (auto logic = dyn_cast<sim::LogicType>((*currentScalar).getType())) {
      Type bitType = sim::LogicType::get(function.getContext(), 1);
      currentBit = sim::SimLogicExtractOp::create(builder, location, bitType,
                                                  *currentScalar, 0);
      previousBit = sim::SimLogicExtractOp::create(builder, location, bitType,
                                                   *previousScalar, 0);
      bool target = historyName == "$rose";
      Value targetBit = sim::SimLogicConstantOp::create(
          builder, location, bitType,
          builder.getIntegerAttr(builder.getI1Type(), target ? 1 : 0),
          builder.getIntegerAttr(builder.getI1Type(), 0));
      Value currentIsTarget = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
          currentBit, targetBit);
      Value previousIsTarget = sim::SimLogicCompareOp::create(
          builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
          previousBit, targetBit);
      Value notPrevious =
          arith::XOrIOp::create(builder, location, previousIsTarget,
                                constant(builder.getI1Type(), 1));
      return convertResult(arith::AndIOp::create(builder, location,
                                                 currentIsTarget, notPrevious));
    }
    auto integer = cast<IntegerType>((*currentScalar).getType());
    auto bit = [&](Value value) -> Value {
      if (integer.getWidth() == 1)
        return value;
      return arith::TruncIOp::create(builder, location, builder.getI1Type(),
                                     value);
    };
    currentBit = bit(*currentScalar);
    previousBit = bit(*previousScalar);
    Value transition =
        historyName == "$rose"
            ? arith::AndIOp::create(
                  builder, location, currentBit,
                  arith::XOrIOp::create(builder, location, previousBit,
                                        constant(builder.getI1Type(), 1)))
            : arith::AndIOp::create(
                  builder, location, previousBit,
                  arith::XOrIOp::create(builder, location, currentBit,
                                        constant(builder.getI1Type(), 1)));
    return convertResult(transition);
  }

  if (name == "$cast") {
    if (children.size() != 2) {
      emitError(location) << "$cast requires exactly two arguments";
      return failure();
    }
    Operation *destination = children.front();
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(destination)) {
      SmallVector<Operation *> outputChildren = getChildren(assignment);
      if (outputChildren.size() == 2) {
        Operation *placeholder = outputChildren[1];
        while (isa<semantic::SVConversionExpressionOp>(placeholder)) {
          SmallVector<Operation *> converted = getChildren(placeholder);
          if (converted.size() != 1)
            break;
          placeholder = converted.front();
        }
        if (isa<semantic::SVEmptyArgumentExpressionOp>(placeholder))
          destination = outputChildren.front();
      }
    }

    FailureOr<Value> destinationRef = lowerWriteTarget(destination);
    if (failed(destinationRef))
      return failure();
    Type destinationType = getReferenceElementType(*destinationRef);
    if (!destinationType) {
      emitError(location) << "$cast destination must be a writable reference";
      return failure();
    }
    std::optional<semantic::SVDynamicCastKind> kindAttr =
        op.getDynamicCastKind();
    if (!kindAttr) {
      emitError(location) << "$cast has no valid elaborated classification";
      return failure();
    }
    semantic::SVDynamicCastKind kind = *kindAttr;
    auto targetClass = dyn_cast<sim::ClassHandleType>(destinationType);
    Value source;
    if (isa<semantic::SVNullLiteralOp>(children[1])) {
      if (targetClass ||
          isa<sim::SemaphoreType, sim::MailboxType>(destinationType))
        source = createDefaultValue(builder, getSemanticLocation(children[1]),
                                    destinationType);
      else if (kind != semantic::SVDynamicCastKind::AlwaysFail) {
        emitError(location) << "$cast null source requires a class target";
        return failure();
      }
    } else {
      FailureOr<Value> lowered = lowerExpression(children[1]);
      if (failed(lowered))
        return failure();
      source = *lowered;
    }

    Value casted;
    Value succeeded;
    bool conditionalStore = false;
    switch (kind) {
    case semantic::SVDynamicCastKind::AlwaysSuccess: {
      FailureOr<Value> converted =
          source ? convert(source, destinationType, isSignedNode(children[1]),
                           location, isSignedNode(destination))
                 : FailureOr<Value>(failure());
      if (failed(converted))
        return failure();
      casted = *converted;
      succeeded = constant(builder.getI1Type(), 1);
      break;
    }
    case semantic::SVDynamicCastKind::AlwaysFail:
      succeeded = constant(builder.getI1Type(), 0);
      break;
    case semantic::SVDynamicCastKind::ClassRuntime: {
      if (!targetClass || !source ||
          !isa<sim::ClassHandleType, sim::SemaphoreType, sim::MailboxType>(
              source.getType())) {
        emitError(location) << "runtime class $cast has incompatible operands";
        return failure();
      }
      casted = sim::SimClassCastOp::create(builder, location, destinationType,
                                           source);
      Value instance = sim::SimClassIsInstanceOp::create(
          builder, location, builder.getI1Type(), source,
          FlatSymbolRefAttr::get(
              function.getContext(),
              targetClass.getClassName().getRootReference()));
      Value isNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), source);
      succeeded = arith::OrIOp::create(builder, location, instance, isNull);
      conditionalStore = true;
      break;
    }
    case semantic::SVDynamicCastKind::EnumMembership: {
      if (targetClass || !source ||
          isa<sim::ClassHandleType>(source.getType())) {
        emitError(location) << "enum $cast has incompatible operands";
        return failure();
      }
      FailureOr<Value> converted =
          convert(source, destinationType, isSignedNode(children[1]), location,
                  isSignedNode(destination));
      if (failed(converted))
        return failure();
      casted = *converted;
      Type sourceScalar = sim::getPackedScalarType(source.getType());
      Type destinationScalar = sim::getPackedScalarType(destinationType);
      std::optional<unsigned> sourceWidth =
          sourceScalar ? sim::getPackedWidth(sourceScalar) : std::nullopt;
      std::optional<unsigned> destinationWidth =
          destinationScalar ? sim::getPackedWidth(destinationScalar)
                            : std::nullopt;
      if (!sourceWidth || !destinationWidth) {
        emitError(location) << "enum $cast requires packed integral operands";
        return failure();
      }
      unsigned comparisonWidth = std::max(*sourceWidth, *destinationWidth);
      Type comparisonType =
          isa<sim::LogicType>(sourceScalar) ||
                  isa<sim::LogicType>(destinationScalar)
              ? Type(
                    sim::LogicType::get(function.getContext(), comparisonWidth))
              : Type(IntegerType::get(function.getContext(), comparisonWidth));
      bool comparisonSigned =
          isSignedNode(children[1]) && isSignedNode(destination);
      FailureOr<Value> comparisonSource = convert(
          source, comparisonType, comparisonSigned, location, comparisonSigned);
      if (failed(comparisonSource))
        return failure();
      ArrayAttr enumValues = sim::get<sim::metadata::DynamicCastEnumValues>(op);
      if (!enumValues || enumValues.empty()) {
        emitError(location) << "enum $cast has no valid frozen membership";
        return failure();
      }
      succeeded = constant(builder.getI1Type(), 0);
      for (Attribute attribute : enumValues) {
        auto frozen = dyn_cast<sim::FrozenConstantAttr>(attribute);
        FailureOr<Value> member =
            frozen && frozen.getType() == destinationType
                ? sim::materializeFrozenConstant(builder, location, frozen)
                : FailureOr<Value>(failure());
        if (failed(member)) {
          emitError(location) << "enum $cast has malformed frozen membership";
          return failure();
        }
        FailureOr<Value> comparisonMember =
            convert(*member, comparisonType, comparisonSigned, location,
                    comparisonSigned);
        if (failed(comparisonMember))
          return failure();
        FailureOr<Value> equal = conditionalEqual(
            *comparisonSource, *comparisonMember, comparisonType, location,
            /*caseEquality=*/true);
        if (failed(equal))
          return failure();
        succeeded = arith::OrIOp::create(builder, location, succeeded, *equal);
      }
      conditionalStore = true;
      break;
    }
    }

    bool taskForm = sim::has<sim::metadata::DynamicCastTask>(op);
    if (conditionalStore) {
      Block *store = addBlock();
      Block *resume = addBlock();
      Block *failedCast = taskForm ? addBlock() : resume;
      cf::CondBranchOp::create(builder, location, succeeded, store, failedCast);
      setCurrent(store);
      if (failed(storeReference(*destinationRef, casted, location)))
        return failure();
      emitBranch(resume);
      if (taskForm) {
        setCurrent(failedCast);
        if (failed(
                emitRuntimeFatal(location, "$cast failed when used as a task")))
          return failure();
      }
      setCurrent(resume);
    } else if (kind == semantic::SVDynamicCastKind::AlwaysSuccess) {
      if (failed(storeReference(*destinationRef, casted, location)))
        return failure();
    } else if (taskForm) {
      if (failed(
              emitRuntimeFatal(location, "$cast failed when used as a task")))
        return failure();
      setCurrent(addBlock());
      succeeded = constant(builder.getI1Type(), 0);
    }
    FailureOr<Type> resultType = getNormalizedSemanticType(op);
    if (failed(resultType))
      return failure();
    return convert(succeeded, *resultType, false, location);
  }

  if (name == "$bits") {
    if (getConstantSpelling(op))
      return lowerLiteral(op);
    if (children.size() != 1) {
      emitError(location) << "$bits requires exactly one argument";
      return failure();
    }
    auto semanticType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType) {
      emitError(getSemanticLocation(children.front()))
          << "$bits argument has no elaborated semantic type";
      return failure();
    }
    std::optional<uint64_t> width =
        getSemanticBitstreamWidth(semanticType.getValue());
    if (!width) {
      FailureOr<Value> operand = lowerExpression(children.front());
      if (failed(operand))
        return failure();

      auto constant32 = [&](uint64_t value) -> Value {
        return arith::ConstantOp::create(
            builder, location, i32,
            builder.getIntegerAttr(i32, APInt(32, value)));
      };
      auto constant64 = [&](uint64_t value) -> Value {
        return arith::ConstantOp::create(
            builder, location, i64,
            builder.getIntegerAttr(i64, APInt(64, value)));
      };
      auto add = [&](Value lhs, Value rhs) -> Value {
        return arith::AddIOp::create(builder, location, lhs, rhs);
      };

      // Implicit event controls need stable handles at their eventual wait
      // point. Dynamic parents carry value-semantic nested mutations through
      // their own watch. Fixed aggregates have no such identity, so enumerate
      // only their fixed shape here and watch each dynamic leaf directly.
      // Ordinary `$bits` calls do not build this dependency-only inventory.
      std::function<LogicalResult(Value, Type)> recordLiveDependencies;
      recordLiveDependencies = [&](Value value,
                                   Type sourceType) -> LogicalResult {
        if (getSemanticBitstreamWidth(sourceType) ||
            isa<semantic::VoidType, semantic::StringType>(sourceType))
          return success();

        if (isa<semantic::DynArrayType, semantic::QueueType,
                semantic::AssocArrayType>(sourceType)) {
          if (!isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
                  value.getType()))
            return failure();
          recordContainerSizeRead(value, location);
          return success();
        }

        Type fixedElementType;
        if (auto array =
                dyn_cast<semantic::RangedUnpackedArrayType>(sourceType))
          fixedElementType = array.getElementType();
        else if (auto array = dyn_cast<semantic::UnpackedArrayType>(sourceType))
          fixedElementType = array.getElementType();
        if (fixedElementType) {
          auto array = dyn_cast<sim::UnpackedArrayType>(value.getType());
          if (!array)
            return failure();
          for (uint64_t ordinal = 0,
                        count = sim::getAggregateNumElements(array);
               ordinal != count; ++ordinal) {
            Value element = sim::SimAggregateExtractOp::create(
                builder, location, array.getElementType(), value, ordinal);
            if (failed(recordLiveDependencies(element, fixedElementType)))
              return failure();
          }
          return success();
        }

        SmallVector<Type> fieldTypes;
        bool unionType = false;
        bool taggedUnion = false;
        if (auto aggregate =
                dyn_cast<semantic::SourceAggregateType>(sourceType)) {
          unionType = aggregate.getIsUnion();
          taggedUnion = aggregate.getIsTagged();
          for (Attribute fieldAttr : aggregate.getFields()) {
            auto field = dyn_cast<DictionaryAttr>(fieldAttr);
            auto type = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
            if (!type)
              return failure();
            fieldTypes.push_back(type.getValue());
          }
        } else if (auto structure =
                       dyn_cast<semantic::UnpackedStructType>(sourceType)) {
          for (NamedAttribute field : structure.getFields()) {
            auto type = dyn_cast<TypeAttr>(field.getValue());
            if (!type)
              return failure();
            fieldTypes.push_back(type.getValue());
          }
        } else if (isa<semantic::UnpackedUnionType>(sourceType)) {
          unionType = true;
        }
        if (fieldTypes.empty())
          return failure();
        if (unionType) {
          auto unionValue = dyn_cast<sim::UnpackedUnionType>(value.getType());
          if (!taggedUnion || !unionValue || !unionValue.getIsTagged())
            return failure();
        } else if (!isa<sim::UnpackedStructType>(value.getType())) {
          return failure();
        }
        for (auto [ordinal, fieldType] : llvm::enumerate(fieldTypes)) {
          if (getSemanticBitstreamWidth(fieldType) ||
              isa<semantic::VoidType, semantic::StringType>(fieldType))
            continue;
          Type valueFieldType =
              sim::getAggregateElementType(value.getType(), ordinal);
          if (!valueFieldType)
            return failure();
          Value field =
              unionType
                  ? Value(sim::SimUnionExtractOp::create(
                        builder, location, valueFieldType, value, ordinal))
                  : Value(sim::SimAggregateExtractOp::create(
                        builder, location, valueFieldType, value, ordinal));
          if (failed(recordLiveDependencies(field, fieldType)))
            return failure();
        }
        return success();
      };

      std::function<FailureOr<Value>(Value, Type, bool)> lowerLiveWidth;
      lowerLiveWidth = [&](Value value, Type sourceType,
                           bool recordDependency) -> FailureOr<Value> {
        if (std::optional<uint64_t> fixed =
                getSemanticBitstreamWidth(sourceType))
          return constant32(*fixed);
        if (isa<semantic::VoidType>(sourceType))
          return constant32(0);

        if (isa<semantic::StringType>(sourceType)) {
          if (!isa<sim::StringType>(value.getType()))
            return failure();
          Value size =
              sim::SimStringLengthOp::create(builder, location, i64, value);
          Value size32 = arith::TruncIOp::create(builder, location, i32, size);
          return Value(
              arith::MulIOp::create(builder, location, size32, constant32(8)));
        }

        Type elementType;
        if (auto array = dyn_cast<semantic::DynArrayType>(sourceType))
          elementType = array.getElementType();
        else if (auto queue = dyn_cast<semantic::QueueType>(sourceType))
          elementType = queue.getElementType();
        else if (auto associative =
                     dyn_cast<semantic::AssocArrayType>(sourceType))
          elementType = associative.getElementType();
        if (elementType) {
          Type valueElementType;
          if (auto array = dyn_cast<sim::DynamicArrayType>(value.getType()))
            valueElementType = array.getElementType();
          else if (auto queue = dyn_cast<sim::QueueType>(value.getType()))
            valueElementType = queue.getElementType();
          else if (auto associative =
                       dyn_cast<sim::AssocArrayType>(value.getType()))
            valueElementType = associative.getElementType();
          if (!valueElementType)
            return failure();
          // One managed-container watch covers every value-semantic mutation
          // reachable through that container. Do not manufacture a
          // non-dominating wait operand for a nested handle discovered only
          // inside the generated traversal loop.
          if (recordDependency)
            recordContainerSizeRead(value, location);
          Value size =
              sim::SimContainerSizeOp::create(builder, location, i64, value);
          if (std::optional<uint64_t> stride =
                  getSemanticBitstreamWidth(elementType)) {
            Value size32 =
                arith::TruncIOp::create(builder, location, i32, size);
            return Value(arith::MulIOp::create(builder, location, size32,
                                               constant32(*stride)));
          }

          if (isa<sim::DynamicArrayType, sim::QueueType>(value.getType())) {
            Block *header = addBlock();
            header->addArgument(i64, location);
            header->addArgument(i32, location);
            Block *body = addBlock();
            Block *exit = addBlock();
            exit->addArgument(i32, location);
            cf::BranchOp::create(builder, location, header,
                                 ValueRange{constant64(0), constant32(0)});
            setCurrent(header);
            Value index = header->getArgument(0);
            Value accumulated = header->getArgument(1);
            Value more = arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::ult, index, size);
            cf::CondBranchOp::create(builder, location, more, body,
                                     ValueRange{}, exit,
                                     ValueRange{accumulated});
            setCurrent(body);
            Value element = sim::SimContainerReadOp::create(
                builder, location, valueElementType, value, index);
            FailureOr<Value> nested =
                lowerLiveWidth(element, elementType, false);
            if (failed(nested))
              return failure();
            Value next =
                arith::AddIOp::create(builder, location, index, constant64(1));
            cf::BranchOp::create(builder, location, header,
                                 ValueRange{next, add(accumulated, *nested)});
            setCurrent(exit);
            return exit->getArgument(0);
          }

          auto associative = dyn_cast<sim::AssocArrayType>(value.getType());
          if (!associative)
            return failure();
          Value initialKey =
              createDefaultValue(builder, location, associative.getKeyType());
          if (!initialKey)
            return failure();
          FailureOr<std::pair<Value, Value>> first =
              traverseAssoc(value, initialKey, 1, true, location);
          if (failed(first))
            return failure();
          Block *header = addBlock();
          header->addArgument(associative.getKeyType(), location);
          header->addArgument(builder.getI1Type(), location);
          header->addArgument(i32, location);
          Block *body = addBlock();
          Block *exit = addBlock();
          exit->addArgument(i32, location);
          cf::BranchOp::create(
              builder, location, header,
              ValueRange{first->first, first->second, constant32(0)});
          setCurrent(header);
          Value key = header->getArgument(0);
          Value valid = header->getArgument(1);
          Value accumulated = header->getArgument(2);
          cf::CondBranchOp::create(builder, location, valid, body, ValueRange{},
                                   exit, ValueRange{accumulated});
          setCurrent(body);
          Value element = sim::SimAssocReadOp::create(
              builder, location, valueElementType, value, key);
          FailureOr<Value> nested = lowerLiveWidth(element, elementType, false);
          if (failed(nested))
            return failure();
          FailureOr<std::pair<Value, Value>> next =
              traverseAssoc(value, key, 1, false, location);
          if (failed(next))
            return failure();
          cf::BranchOp::create(
              builder, location, header,
              ValueRange{next->first, next->second, add(accumulated, *nested)});
          setCurrent(exit);
          return exit->getArgument(0);
        }

        Type fixedElementType;
        if (auto array =
                dyn_cast<semantic::RangedUnpackedArrayType>(sourceType))
          fixedElementType = array.getElementType();
        else if (auto array = dyn_cast<semantic::UnpackedArrayType>(sourceType))
          fixedElementType = array.getElementType();
        if (fixedElementType) {
          auto array = dyn_cast<sim::UnpackedArrayType>(value.getType());
          if (!array)
            return failure();
          Value total = constant32(0);
          for (uint64_t ordinal = 0,
                        count = sim::getAggregateNumElements(array);
               ordinal != count; ++ordinal) {
            Value element = sim::SimAggregateExtractOp::create(
                builder, location, array.getElementType(), value, ordinal);
            FailureOr<Value> nested =
                lowerLiveWidth(element, fixedElementType, false);
            if (failed(nested))
              return failure();
            total = add(total, *nested);
          }
          return total;
        }

        SmallVector<Type> fieldTypes;
        bool unionType = false;
        bool taggedUnion = false;
        if (auto aggregate =
                dyn_cast<semantic::SourceAggregateType>(sourceType)) {
          unionType = aggregate.getIsUnion();
          taggedUnion = aggregate.getIsTagged();
          for (Attribute fieldAttr : aggregate.getFields()) {
            auto field = dyn_cast<DictionaryAttr>(fieldAttr);
            auto type = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
            if (!type)
              return failure();
            fieldTypes.push_back(type.getValue());
          }
        } else if (auto structure =
                       dyn_cast<semantic::UnpackedStructType>(sourceType)) {
          for (NamedAttribute field : structure.getFields()) {
            auto type = dyn_cast<TypeAttr>(field.getValue());
            if (!type)
              return failure();
            fieldTypes.push_back(type.getValue());
          }
        } else if (isa<semantic::UnpackedUnionType>(sourceType)) {
          unionType = true;
        }
        if (unionType) {
          auto unionValue = dyn_cast<sim::UnpackedUnionType>(value.getType());
          if (!taggedUnion || !unionValue || !unionValue.getIsTagged() ||
              fieldTypes.empty())
            return failure();
          Block *exit = addBlock();
          exit->addArgument(i32, location);
          for (auto [ordinal, fieldType] : llvm::enumerate(fieldTypes)) {
            Value active = sim::SimUnionIsActiveOp::create(
                builder, location, builder.getI1Type(), value, ordinal);
            Block *selected = addBlock();
            Block *next = addBlock();
            cf::CondBranchOp::create(builder, location, active, selected,
                                     ValueRange{}, next, ValueRange{});
            setCurrent(selected);
            FailureOr<Value> nested = failure();
            if (isa<semantic::VoidType>(fieldType)) {
              nested = constant32(0);
            } else {
              Type valueFieldType =
                  sim::getAggregateElementType(value.getType(), ordinal);
              if (!valueFieldType)
                return failure();
              Value field = sim::SimUnionExtractOp::create(
                  builder, location, valueFieldType, value, ordinal);
              nested = lowerLiveWidth(field, fieldType, false);
            }
            if (failed(nested))
              return failure();
            cf::BranchOp::create(builder, location, exit, ValueRange{*nested});
            setCurrent(next);
          }
          cf::BranchOp::create(builder, location, exit,
                               ValueRange{constant32(0)});
          setCurrent(exit);
          return exit->getArgument(0);
        }
        if (fieldTypes.empty() ||
            !isa<sim::UnpackedStructType>(value.getType()))
          return failure();

        Value total = constant32(0);
        for (auto [ordinal, fieldType] : llvm::enumerate(fieldTypes)) {
          if (std::optional<uint64_t> fixed =
                  getSemanticBitstreamWidth(fieldType)) {
            total = add(total, constant32(*fixed));
            continue;
          }
          Type valueFieldType =
              sim::getAggregateElementType(value.getType(), ordinal);
          if (!valueFieldType)
            return failure();
          Value field = sim::SimAggregateExtractOp::create(
              builder, location, valueFieldType, value, ordinal);
          FailureOr<Value> nested =
              lowerLiveWidth(field, fieldType, recordDependency);
          if (failed(nested))
            return failure();
          total = add(total, *nested);
        }
        return total;
      };

      if (observedDependencies &&
          failed(recordLiveDependencies(*operand, semanticType.getValue()))) {
        emitError(getSemanticLocation(children.front()))
            << "$bits recursive dependency inventory is not executable";
        return failure();
      }
      FailureOr<Value> result =
          lowerLiveWidth(*operand, semanticType.getValue(), false);
      if (failed(result)) {
        emitError(getSemanticLocation(children.front()))
            << "$bits of this dynamically sized bitstream is not yet "
               "executable";
        return failure();
      }
      return convertResult(*result);
    }
    // `$bits` is an inquiry function: its operand is unevaluated. Preserve
    // Slang/SystemVerilog's signed 32-bit result by retaining the low 32 bits
    // even for an exceptionally large elaborated type.
    Value result = arith::ConstantOp::create(
        builder, location, i32, builder.getIntegerAttr(i32, APInt(32, *width)));
    return convertResult(result);
  }

  if (name == "$isunbounded") {
    if (children.size() != 1) {
      emitError(location) << "$isunbounded requires exactly one argument";
      return failure();
    }
    auto semanticType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType) {
      emitError(getSemanticLocation(children.front()))
          << "$isunbounded argument has no elaborated semantic type";
      return failure();
    }
    // `$isunbounded` is an inquiry function. Its operand is unevaluated, and
    // Slang records an unbounded parameter reference with !talos.unbounded.
    Value result = constant(builder.getI1Type(),
                            isa<ir::UnboundedType>(semanticType.getValue()));
    return convertResult(result);
  }

  if (name == "$typename") {
    if (children.size() != 1) {
      emitError(location) << "$typename requires exactly one argument";
      return failure();
    }
    auto semanticType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType) {
      emitError(getSemanticLocation(children.front()))
          << "$typename argument has no elaborated semantic type";
      return failure();
    }

    auto spelling = op.getTypenameSpellingAttr();
    if (!spelling) {
      emitError(getSemanticLocation(children.front()))
          << "$typename has no frozen elaborated spelling";
      return failure();
    }

    // `$typename` is an inquiry function; only its elaborated operand type is
    // observed. Materialize the spelling directly as a simulation string.
    Type resultType = sim::StringType::get(function.getContext());
    Value result = sim::SimStringLiteralOp::create(builder, location,
                                                   resultType, spelling);
    return convertResult(result);
  }

  if (name == "name") {
    if (children.size() != 1) {
      emitError(location) << "enum name() requires exactly one receiver";
      return failure();
    }
    auto semanticType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    ArrayAttr values = sim::get<sim::metadata::EnumMethodValues>(op);
    ArrayAttr names = sim::get<sim::metadata::EnumMethodNames>(op);
    if (!semanticType || !isa<semantic::EnumType>(semanticType.getValue()) ||
        !values || values.empty() || !names || values.size() != names.size()) {
      emitError(location) << "enum name() has no valid frozen inventory";
      return failure();
    }
    FailureOr<Value> receiver = lowerExpression(children.front());
    if (failed(receiver) || !sim::getPackedScalarType((*receiver).getType())) {
      emitError(location) << "enum name() requires a packed enum receiver";
      return failure();
    }

    Type stringType = sim::StringType::get(function.getContext());
    Value result = sim::SimStringLiteralOp::create(
        builder, location, stringType, builder.getStringAttr(""));
    for (auto [valueAttribute, nameAttribute] :
         llvm::zip_equal(values, names)) {
      auto frozen = dyn_cast<sim::FrozenConstantAttr>(valueAttribute);
      auto spelling = dyn_cast<StringAttr>(nameAttribute);
      FailureOr<Value> member =
          frozen && frozen.getType() == (*receiver).getType()
              ? sim::materializeFrozenConstant(builder, location, frozen)
              : FailureOr<Value>(failure());
      if (failed(member) || !spelling) {
        emitError(location) << "enum name() has malformed frozen inventory";
        return failure();
      }
      FailureOr<Value> equal =
          conditionalEqual(*receiver, *member, (*receiver).getType(), location,
                           /*caseEquality=*/true);
      if (failed(equal))
        return failure();
      Value candidate = sim::SimStringLiteralOp::create(builder, location,
                                                        stringType, spelling);
      result =
          arith::SelectOp::create(builder, location, *equal, candidate, result);
    }
    return convertResult(result);
  }

  if (isEnumIterationMethod(name)) {
    bool takesCount = name == "next" || name == "prev";
    if ((takesCount && (children.empty() || children.size() > 2)) ||
        (!takesCount && children.size() != 1)) {
      emitError(location) << "enum " << name << "() has invalid arguments";
      return failure();
    }
    auto semanticType =
        children.front()->getAttrOfType<TypeAttr>("semantic_type");
    ArrayAttr values = sim::get<sim::metadata::EnumMethodValues>(op);
    if (!semanticType || !isa<semantic::EnumType>(semanticType.getValue()) ||
        !values || values.empty()) {
      emitError(location) << "enum " << name
                          << "() has no valid frozen inventory";
      return failure();
    }
    FailureOr<Value> receiver = lowerExpression(children.front());
    if (failed(receiver) || !sim::getPackedScalarType((*receiver).getType())) {
      emitError(location) << "enum " << name
                          << "() requires a packed enum receiver";
      return failure();
    }
    SmallVector<sim::FrozenConstantAttr> frozenMembers;
    frozenMembers.reserve(values.size());
    for (Attribute attribute : values) {
      auto frozen = dyn_cast<sim::FrozenConstantAttr>(attribute);
      if (!frozen || frozen.getType() != (*receiver).getType()) {
        emitError(location)
            << "enum " << name << "() has malformed frozen inventory";
        return failure();
      }
      frozenMembers.push_back(frozen);
    }
    auto materializeMember = [&](sim::FrozenConstantAttr frozen) {
      return sim::materializeFrozenConstant(builder, location, frozen);
    };
    if (name == "first" || name == "last") {
      FailureOr<Value> result = materializeMember(
          name == "first" ? frozenMembers.front() : frozenMembers.back());
      if (failed(result))
        return failure();
      return convertResult(*result);
    }
    if (name == "num")
      return convertResult(
          constant(i64, static_cast<int64_t>(frozenMembers.size())));

    SmallVector<Value> members;
    members.reserve(frozenMembers.size());
    for (sim::FrozenConstantAttr frozen : frozenMembers) {
      FailureOr<Value> member = materializeMember(frozen);
      if (failed(member))
        return failure();
      members.push_back(*member);
    }

    Value count = constant(i64, static_cast<int64_t>(members.size()));
    Value ordinal = count;
    Value valid = constant(builder.getI1Type(), 0);
    for (auto [index, member] : llvm::enumerate(members)) {
      FailureOr<Value> equal =
          conditionalEqual(*receiver, member, (*receiver).getType(), location,
                           /*caseEquality=*/true);
      if (failed(equal))
        return failure();
      valid = arith::OrIOp::create(builder, location, valid, *equal);
      ordinal = arith::SelectOp::create(
          builder, location, *equal, constant(i64, static_cast<int64_t>(index)),
          ordinal);
    }

    Value amount = constant(i64, 1);
    if (children.size() == 2) {
      FailureOr<Value> amount32 = lowerInteger(children[1], i32);
      if (failed(amount32))
        return failure();
      amount = arith::ExtUIOp::create(builder, location, i64, *amount32);
    }
    amount = arith::RemUIOp::create(builder, location, amount, count);
    Value target;
    if (name == "next") {
      target = arith::RemUIOp::create(
          builder, location,
          arith::AddIOp::create(builder, location, ordinal, amount), count);
    } else {
      target = arith::RemUIOp::create(
          builder, location,
          arith::SubIOp::create(
              builder, location,
              arith::AddIOp::create(builder, location, ordinal, count), amount),
          count);
    }

    Value defaultResult =
        createDefaultValue(builder, location, (*receiver).getType());
    if (!defaultResult) {
      emitError(location) << "enum " << name
                          << "() cannot materialize its default value";
      return failure();
    }
    Value result = defaultResult;
    for (auto [index, member] : llvm::enumerate(members)) {
      Value selected = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, target,
          constant(i64, static_cast<int64_t>(index)));
      result =
          arith::SelectOp::create(builder, location, selected, member, result);
    }
    result = arith::SelectOp::create(builder, location, valid, result,
                                     defaultResult);
    return convertResult(result);
  }

  // The whole of IEEE 1800-2017 Table 20-4.
  if (isRealMath(name))
    return lowerRealMathSystemCall(op);

  bool arrayQuery =
      llvm::StringSwitch<bool>(name)
          .Cases({"$dimensions", "$unpacked_dimensions", "$left", "$right",
                  "$low", "$high", "$increment", "$size"},
                 true)
          .Default(false);
  if (arrayQuery)
    return lowerArrayQuerySystemCall(op);

  if (name == "$signed" || name == "$unsigned") {
    if (children.size() != 1) {
      emitError(location) << name << " requires exactly one argument";
      return failure();
    }
    FailureOr<Value> value = lowerExpression(children.front());
    if (failed(value))
      return failure();
    // Signedness is source-semantic metadata on the call expression. The
    // physical width and four-state domain are deliberately unchanged.
    return convertResult(*value);
  }

  // IEEE 1800-2023 D.3: $getpattern yields the stored memory-element pattern;
  // the continuous assignment it feeds re-evaluates whenever the element or
  // its index changes, like any other operand. Preparation has checked where
  // it is used. Slang types the result as two-state, but the pattern keeps the
  // X and Z bits that $readmem stored, so the element's value passes unchanged
  // to the conversion that targets the nets.
  if (name == "$getpattern") {
    if (children.size() != 1) {
      emitError(location) << name << " requires exactly one argument";
      return failure();
    }
    return lowerExpression(children.front());
  }

  auto lowerBitstream = [&](Operation *child) -> FailureOr<Value> {
    FailureOr<Value> value = lowerExpression(child);
    if (failed(value))
      return failure();
    if (sim::getPackedScalarType((*value).getType()))
      return toLogic(*value, getSemanticLocation(child));
    if (sim::getProvenanceSpan((*value).getType()))
      return *value;
    emitError(getSemanticLocation(child))
        << "operand is not a fixed bitstream value: " << (*value).getType();
    return failure();
  };
  auto lowerStateControl = [&](Operation *child) -> FailureOr<Value> {
    FailureOr<Value> control = lowerExpression(child);
    if (failed(control))
      return failure();
    FailureOr<Value> logic = toLogic(*control, getSemanticLocation(child));
    if (failed(logic))
      return failure();
    if (cast<sim::LogicType>((*logic).getType()).getWidth() == 1)
      return *logic;
    return sim::SimLogicExtractOp::create(
               builder, getSemanticLocation(child),
               sim::LogicType::get(function.getContext(), 1), *logic,
               builder.getI64IntegerAttr(0))
        .getResult();
  };
  auto stateConstant = [&](bool value, bool unknown) -> Value {
    auto logic = sim::LogicType::get(function.getContext(), 1);
    auto plane = builder.getI1Type();
    return sim::SimLogicConstantOp::create(
               builder, location, logic,
               builder.getIntegerAttr(plane, value ? 1 : 0),
               builder.getIntegerAttr(plane, unknown ? 1 : 0))
        .getResult();
  };

  if (name == "$clog2") {
    if (children.size() != 1) {
      emitError(location) << "$clog2 requires exactly one argument";
      return failure();
    }
    FailureOr<Value> input = lowerBitstream(children.front());
    if (failed(input))
      return failure();
    if (!isa<sim::LogicType>((*input).getType())) {
      emitError(getSemanticLocation(children.front()))
          << "$clog2 requires an integral operand";
      return failure();
    }
    Value result = sim::SimLogicClog2Op::create(builder, location, i32, *input);
    return convertResult(result);
  }

  if (name == "$countbits" || name == "$countones" || name == "$onehot" ||
      name == "$onehot0" || name == "$isunknown") {
    if ((name == "$countbits" && children.size() < 2) ||
        (name != "$countbits" && children.size() != 1)) {
      emitError(location)
          << name
          << (name == "$countbits"
                  ? " requires a bitstream and at least one control argument"
                  : " requires exactly one argument");
      return failure();
    }
    FailureOr<Value> input = lowerBitstream(children.front());
    if (failed(input))
      return failure();
    SmallVector<Value> controls;
    if (name == "$countbits") {
      for (Operation *child : ArrayRef(children).drop_front()) {
        FailureOr<Value> control = lowerStateControl(child);
        if (failed(control))
          return failure();
        controls.push_back(*control);
      }
    } else if (name == "$isunknown") {
      controls.push_back(stateConstant(false, true)); // X
      controls.push_back(stateConstant(true, true));  // Z
    } else {
      controls.push_back(stateConstant(true, false));
    }
    Value count = sim::SimLogicCountBitsOp::create(builder, location, i32,
                                                   *input, controls);
    if (name == "$countbits" || name == "$countones")
      return convertResult(count);

    arith::CmpIPredicate predicate = name == "$onehot0"
                                         ? arith::CmpIPredicate::ule
                                         : arith::CmpIPredicate::eq;
    int64_t limit = name == "$isunknown" ? 0 : 1;
    if (name == "$isunknown")
      predicate = arith::CmpIPredicate::ne;
    Value result = arith::CmpIOp::create(builder, location, predicate, count,
                                         constant(i32, limit));
    return convertResult(result);
  }

  if (name == "$time" || name == "$stime" || name == "$realtime") {
    if (!children.empty()) {
      emitError(location) << name << " accepts no arguments";
      return failure();
    }
    auto scaleAttr = sim::get<sim::metadata::DelayScale>(function);
    if (!scaleAttr || !scaleAttr.getValue().isStrictlyPositive()) {
      function.emitError("code unit has no valid frozen time scale");
      return failure();
    }
    if (name == "$realtime") {
      Value now = sim::SimTimeNowOp::create(builder, location, i64, context);
      Value real = sim::SimTimeToRealOp::create(
          builder, location, builder.getF64Type(), now, scaleAttr);
      return convertResult(real);
    }
    FailureOr<Value> rounded = currentTimeInUnits(location);
    if (failed(rounded))
      return failure();
    if (name == "$stime")
      rounded =
          arith::TruncIOp::create(builder, location, i32, *rounded).getResult();
    return convertResult(*rounded);
  }

  // IEEE 1800-2023 17.7.2: see synthesizeFreeCheckerVariables.
  if (name == "$talos_free_random") {
    std::optional<uint64_t> packed = getSemanticPackedWidth(
        op->getAttrOfType<TypeAttr>("semantic_type").getValue());
    unsigned width = packed.value_or(0);
    IntegerType wide = builder.getIntegerType(width);
    Value value = constant(wide, 0);
    for (unsigned low = 0; low < width; low += 64) {
      Value word = sim::SimRandomNextOp::create(builder, location,
                                                builder.getI64Type(), context);
      Value part = word;
      if (width > 64)
        part = arith::ExtUIOp::create(builder, location, wide, word);
      else if (width < 64)
        part = arith::TruncIOp::create(builder, location, wide, word);
      value = arith::OrIOp::create(
          builder, location, value,
          arith::ShLIOp::create(builder, location, part, constant(wide, low)));
    }
    return convertResult(value);
  }
  if (name == "$talos_free_solve") {
    // The solve reads sampled values, while what it assigns is current
    // (17.7.2). An unsuccessful solution attempt leaves any values, and its
    // failures are reported by the assume statements in the Observed region.
    // Each child after the randomize calls records an antecedent of `|=>` for
    // the next tick, in state of the process: `prior = antecedent`.
    //
    // With initialized targets (17.7), the first time step takes the second
    // randomize call, without them, if any target is left for it.
    auto firstStep =
        op->getAttrOfType<IntegerAttr>("talos.free_solve_first_step_solves");
    size_t solves = 1 + (firstStep ? firstStep.getInt() : 0);
    ArrayRef<Operation *> updates = ArrayRef(children).drop_front(solves);
    OpBuilder entryBuilder =
        OpBuilder::atBlockBegin(&function.getBody().front());
    for (Operation *update : updates) {
      Operation *prior = getChildren(update).front();
      FailureOr<Type> type = getNormalizedSemanticType(prior);
      if (failed(type))
        return failure();
      Value initial = createDefaultValue(entryBuilder, location, *type);
      Value record = sim::SimRefAllocOp::create(
          entryBuilder, location,
          sim::RefType::get(function.getContext(), *type), initial);
      StringRef path = prior->getAttrOfType<StringAttr>("referenced_path");
      values[path] = record;
      lvalues[path] = record;
    }
    llvm::SaveAndRestore<bool> sampling(sampleAssertionValues, true);
    if (firstStep) {
      IntegerType i64 = builder.getI64Type();
      Value now = sim::SimTimeNowOp::create(
          builder, location, i64, function.getBody().front().getArgument(0));
      Value later = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, now, constant(i64, 0));
      Block *solve = addBlock();
      Block *join = addBlock();
      Block *first = solves == 2 ? addBlock() : join;
      cf::CondBranchOp::create(builder, location, later, solve, first);
      setCurrent(solve);
      if (failed(lowerExpression(children.front())))
        return failure();
      cf::BranchOp::create(builder, location, join);
      if (solves == 2) {
        setCurrent(first);
        if (failed(lowerExpression(children[1])))
          return failure();
        cf::BranchOp::create(builder, location, join);
      }
      setCurrent(join);
    } else if (failed(lowerExpression(children.front()))) {
      return failure();
    }
    for (Operation *update : updates)
      if (failed(lowerExpression(update)))
        return failure();
    return dummyTaskResult();
  }

  // IEEE 1800-2023 16.13.5: see synthesizeMatchedTrackers. Each record holds
  // time plus one, so zero means none yet.
  if (name == "matched" || name == "$talos_matched_source" ||
      name == "$talos_matched_tick") {
    if (name == "matched") {
      if (sampleAssertionDefaults)
        return convertResult(constant(builder.getI1Type(), 0));
      if (clockedHistoryRead && isEvaluatedAtTicks(op))
        return lowerSampledRead(op, location);
    }
    auto storage = op->getAttrOfType<IntegerAttr>("talos.matched_storage");
    if (!storage) {
      emitError(location) << "sequence method matched has no records";
      return failure();
    }
    IntegerType i64 = builder.getI64Type();
    Value context = function.getBody().front().getArgument(0);
    auto record = [&](unsigned word) -> Value {
      return sim::SimContextStorageOp::create(
          builder, location, sim::RefType::get(function.getContext(), i64),
          context, builder.getI64IntegerAttr(storage.getInt() + word));
    };
    Value now = arith::AddIOp::create(
        builder, location,
        sim::SimTimeNowOp::create(builder, location, i64, context),
        constant(i64, 1));
    auto load = [&](Value reference) -> Value {
      return sim::SimRefLoadOp::create(builder, location, i64, reference);
    };
    Value lastEnd = record(0), priorEnd = record(1);
    Value lastTick = record(2), priorTick = record(3);
    if (name == "$talos_matched_source") {
      // Keep one end point before the current time: an end point now only counts
      // for a later tick.
      Value last = load(lastEnd);
      Value isNew = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, last, now);
      sim::SimRefStoreOp::create(
          builder, location,
          arith::SelectOp::create(builder, location, isNew, last, load(priorEnd)),
          priorEnd);
      sim::SimRefStoreOp::create(builder, location, now, lastEnd);
      return dummyTaskResult();
    }
    if (name == "$talos_matched_tick") {
      Value last = load(lastTick);
      Value isNew = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, last, now);
      sim::SimRefStoreOp::create(
          builder, location,
          arith::SelectOp::create(builder, location, isNew, last, load(priorTick)),
          priorTick);
      sim::SimRefStoreOp::create(builder, location, now, lastTick);
      return dummyTaskResult();
    }
    // F.6.1: some end point at or after the previous tick and before this one.
    Value last = load(lastEnd);
    Value endedNow = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, last, now);
    Value candidate = arith::SelectOp::create(builder, location, endedNow,
                                              load(priorEnd), last);
    Value some = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ne, candidate,
                                       constant(i64, 0));
    Value inWindow = arith::CmpIOp::create(builder, location,
                                           arith::CmpIPredicate::uge, candidate,
                                           load(priorTick));
    return convertResult(
        arith::AndIOp::create(builder, location, some, inWindow).getResult());
  }

  if (name == "triggered") {
    if (sampleAssertionDefaults)
      return convertResult(constant(builder.getI1Type(), 0));
    if (clockedHistoryRead && isEvaluatedAtTicks(op))
      return lowerSampledRead(op, location);
    if (children.size() != 1) {
      emitError(location) << "event .triggered requires one event operand";
      return failure();
    }
    FailureOr<Value> event = lowerExpression(children.front());
    if (failed(event))
      return failure();
    if (!isa<sim::EventType>((*event).getType())) {
      emitError(location) << ".triggered operand is not an event handle";
      return failure();
    }
    recordSensitivity(*event);
    // The trigger changes no signal. Subscribe to the named event itself
    // (15.5.3), including in an inferred list. Expiry is not a trigger.
    auto named = dyn_cast<BlockArgument>(*event);
    bool direct = named && named.getOwner() == &function.getBody().front();
    if (infersProceduralSensitivity()) {
      if (failed(recordNamedEvents(children.front(), *event)))
        return failure();
    } else if (observedDependencies &&
               (observesImplicitSensitivity() || !direct ||
                schedule::has<schedule::Field::OverrideEvaluator>(function) ||
                op->getParentOfType<
                    semantic::SVProceduralAssignStatementOp>())) {
      recordSensitivity(sim::SimManagedWatchOp::create(
          builder, location, sim::ManagedWatchType::get(function.getContext()),
          *event, sim::ManagedWatchKind::Event));
    }
    Value triggered = sim::SimEventTriggeredOp::create(
        builder, location, builder.getI1Type(), *event);
    return convertResult(triggered);
  }

  if (name == "$exit") {
    if (!children.empty()) {
      emitError(location) << "$exit accepts no arguments";
      return failure();
    }
    // IEEE 1800-2023 24.7: `$exit` ends the program whose initial procedure
    // the calling thread originates in. Any other thread ignores it, which a
    // shared subroutine can only decide when it runs.
    Value owned = sim::SimProgramOwnedOp::create(builder, location,
                                                 builder.getI1Type(), context);
    Block *exit = addBlock();
    Block *ignored = addBlock();
    cf::CondBranchOp::create(builder, location, owned, exit, ValueRange{},
                             ignored, ValueRange{});
    setCurrent(exit);
    sim::SimProgramExitOp::create(builder, location, context);
    if (failed(emitFunctionReturn(location, std::nullopt, false,
                                  /*emitBlockEventEnd=*/false)))
      return failure();
    setCurrent(ignored);
    return dummyTaskResult();
  }

  if (name == "$finish" || name == "$stop") {
    if (children.size() > 1) {
      emitError(location) << name << " accepts at most one verbosity argument";
      return failure();
    }
    Value verbosity = constant(i32, 1);
    if (!children.empty()) {
      FailureOr<Value> lowered = lowerInteger(children.front(), i32);
      if (failed(lowered))
        return failure();
      verbosity = *lowered;
    }
    if (failed(emitTerminationDiagnostic(name, verbosity, location)))
      return failure();
    if (name == "$finish")
      sim::SimFinishOp::create(builder, location, context, verbosity);
    else
      sim::SimStopOp::create(builder, location, context, verbosity);
    if (failed(emitFunctionReturn(location, std::nullopt, false,
                                  /*emitBlockEventEnd=*/false)))
      return failure();
    setCurrent(addBlock());
    return dummyTaskResult();
  }

  if (name == "$stacktrace") {
    // IEEE 1800-2023 20.17.2: the content of the call stack information is
    // implementation dependent. Generated code keeps no activation records, so
    // this is the calling scope and its source line, then each caller up to
    // the top-level process whose call site is unique (see Prepare).
    StringAttr scope = getSystemScopeDisplayPath(op);
    std::string text = scope ? scope.getValue().str() : std::string("$root");
    if (auto file = dyn_cast<FileLineColLoc>(location))
      text += (Twine(" at ") + file.getFilename().getValue() + ":" +
               Twine(file.getLine()))
                  .str();
    if (auto frames =
            op->getAttrOfType<ArrayAttr>("talos.stacktrace_frames"))
      for (auto frame : frames.getAsRange<StringAttr>())
        text += ("\n" + frame.getValue()).str();
    if (isa_and_nonnull<semantic::SVExpressionStatementOp>(op->getParentOp())) {
      Value item =
          sim::SimBytesConstantOp::create(builder, location, text).getResult();
      sim::SimDisplayOp::create(builder, location, context, constant(i32, 1),
                                item, true, sim::Radix::Decimal,
                                ArrayRef<int32_t>{0}, scope, StringAttr{},
                                builder.getI64IntegerAttr(1), IntegerAttr{});
      return dummyTaskResult();
    }
    return sim::SimStringLiteralOp::create(
               builder, location, sim::StringType::get(function.getContext()),
               text)
        .getResult();
  }

  bool displayCall =
      llvm::StringSwitch<bool>(name)
          .Cases({"$monitoron", "$monitoroff", "$printtimescale", "$strobe",
                  "$strobeb",   "$strobeo",    "$strobeh",        "$fstrobe",
                  "$fstrobeb",  "$fstrobeo",   "$fstrobeh",       "$monitor",
                  "$monitorb",  "$monitoro",   "$monitorh",       "$fmonitor",
                  "$fmonitorb", "$fmonitoro",  "$fmonitorh",      "$display",
                  "$displayb",  "$displayo",   "$displayh",       "$write",
                  "$writeb",    "$writeo",     "$writeh",         "$fdisplay",
                  "$fdisplayb", "$fdisplayo",  "$fdisplayh",      "$fwrite",
                  "$fwriteb",   "$fwriteo",    "$fwriteh",        "$info",
                  "$warning",   "$error",      "$fatal",          "$swrite",
                  "$swriteb",   "$swriteo",    "$swriteh"},
                 true)
          .Default(false);
  if (displayCall)
    return lowerDisplaySystemCall(op);

  if (name == "$sformat" || name == "$sformatf" || name == "$psprintf")
    return lowerStringFormatSystemCall(op);

  bool fileCall =
      llvm::StringSwitch<bool>(name)
          .Cases({"$fopen", "$fclose", "$fflush", "$fgetc", "$ungetc", "$fgets",
                  "$fread", "$feof", "$ferror", "$fseek", "$ftell", "$rewind",
                  "$timeformat", "$readmemb", "$readmemh", "$sreadmemb",
                  "$sreadmemh", "$writememb", "$writememh", "$system",
                  "$key", "$nokey"},
                 true)
          .Default(false);
  if (fileCall)
    return lowerFileSystemCall(op);

  bool dumpCall =
      llvm::StringSwitch<bool>(name)
          .Cases({"$dumpfile", "$dumpvars", "$dumpoff", "$dumpon", "$dumpall",
                  "$dumpflush", "$dumplimit", "$dumpports", "$dumpportsoff",
                  "$dumpportson", "$dumpportsall", "$dumpportsflush",
                  "$dumpportslimit"},
                 true)
          .Cases({"$log", "$nolog", "$reset", "$reset_count", "$reset_value",
                  "$input", "$scope", "$showscopes", "$showvars", "$list"},
                 true)
          .Default(false);
  if (dumpCall)
    return lowerDumpSystemCall(op);

  if (name == "$test$plusargs" || name == "$value$plusargs")
    return lowerPlusargSystemCall(op);

  if (name == "$sscanf" || name == "$fscanf")
    return lowerScanSystemCall(op);

  bool coverageCall =
      llvm::StringSwitch<bool>(name)
          .Cases({"$coverage_control", "$coverage_get_max", "$coverage_get",
                  "$coverage_merge", "$coverage_save", "$set_coverage_db_name",
                  "$load_coverage_db", "$get_coverage"},
                 true)
          .Default(false);
  if (coverageCall) {
    // IEEE 1800-2017 40.3.2 distinguishes string module-definition targets
    // from elaborated instance-path targets. Keep that distinction explicit
    // in Simulation IR so neither the backends nor the runtime have to infer
    // it from sentinel values.
    struct CoverageTarget {
      Value definition;
      uint64_t instance = 0;

      bool isDefinition() const { return static_cast<bool>(definition); }
    };
    auto lowerCoverageTarget =
        [&](Operation *target) -> FailureOr<CoverageTarget> {
      if (auto symbol =
              dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(target)) {
        std::optional<StringRef> path = symbol.getReferencedPath();
        auto instance =
            path ? loweringInputs.getCoverageInstanceID(designOp, *path)
                 : std::nullopt;
        if (!instance) {
          emitError(getSemanticLocation(target))
              << "coverage instance target has no elaborated module scope";
          return failure();
        }
        return CoverageTarget{Value{}, *instance};
      }
      FailureOr<Value> lowered = lowerExpression(target);
      if (failed(lowered) || !isa<sim::StringType>((*lowered).getType())) {
        emitError(getSemanticLocation(target))
            << "coverage scope must be a module instance or definition name";
        return failure();
      }
      return CoverageTarget{*lowered, 0};
    };

    if (name == "$coverage_control") {
      if (children.size() != 4) {
        emitError(location) << "$coverage_control requires four arguments";
        return failure();
      }
      FailureOr<Value> control = lowerInteger(children[0], i32);
      FailureOr<Value> coverageType = lowerInteger(children[1], i32);
      FailureOr<Value> scope = lowerInteger(children[2], i32);
      FailureOr<CoverageTarget> target = lowerCoverageTarget(children[3]);
      if (failed(control) || failed(coverageType) || failed(scope) ||
          failed(target))
        return failure();
      Value result =
          target->isDefinition()
              ? sim::SimCoverageControlDefinitionOp::create(
                    builder, location, i32, context, *control, *coverageType,
                    *scope, target->definition)
                    .getStatus()
              : sim::SimCoverageControlInstanceOp::create(
                    builder, location, i32, context, *control, *coverageType,
                    *scope, builder.getI64IntegerAttr(target->instance))
                    .getStatus();
      return convertResult(result);
    }

    if (name == "$coverage_get_max" || name == "$coverage_get") {
      if (children.size() != 3) {
        emitError(location) << name << " requires three arguments";
        return failure();
      }
      FailureOr<Value> coverageType = lowerInteger(children[0], i32);
      FailureOr<Value> scope = lowerInteger(children[1], i32);
      FailureOr<CoverageTarget> target = lowerCoverageTarget(children[2]);
      if (failed(coverageType) || failed(scope) || failed(target))
        return failure();
      BoolAttr maximum = builder.getBoolAttr(name == "$coverage_get_max");
      Value result =
          target->isDefinition()
              ? sim::SimCoverageQueryDefinitionOp::create(
                    builder, location, i32, context, *coverageType, *scope,
                    target->definition, maximum)
                    .getValue()
              : sim::SimCoverageQueryInstanceOp::create(
                    builder, location, i32, context, *coverageType, *scope,
                    builder.getI64IntegerAttr(target->instance), maximum)
                    .getValue();
      return convertResult(result);
    }

    if (name == "$coverage_merge" || name == "$coverage_save") {
      if (children.size() != 2) {
        emitError(location) << name << " requires two arguments";
        return failure();
      }
      FailureOr<Value> coverageType = lowerInteger(children[0], i32);
      FailureOr<Value> databaseName = lowerExpression(children[1]);
      if (failed(coverageType) || failed(databaseName) ||
          !isa<sim::StringType>((*databaseName).getType())) {
        emitError(location)
            << name << " requires a coverage type and string name";
        return failure();
      }
      Value result =
          name == "$coverage_merge"
              ? sim::SimCoverageMergeOp::create(builder, location, i32, context,
                                                *coverageType, *databaseName)
                    .getStatus()
              : sim::SimCoverageSaveOp::create(builder, location, i32, context,
                                               *coverageType, *databaseName)
                    .getStatus();
      return convertResult(result);
    }

    if (name == "$get_coverage") {
      if (!children.empty()) {
        emitError(location) << "$get_coverage takes no arguments";
        return failure();
      }
      FailureOr<Type> resultType = queryNormalizedSemanticType(op);
      auto floatType = succeeded(resultType) ? dyn_cast<FloatType>(*resultType)
                                             : FloatType{};
      if (!floatType) {
        emitError(location) << "$get_coverage has a non-real result type";
        return failure();
      }
      recordCoverageRead(location);
      Value result = sim::SimFunctionalCoverageGetOp::create(
          builder, location, builder.getF64Type(), context);
      return convertResult(result);
    }

    if (children.size() != 1) {
      emitError(location) << name << " requires one string argument";
      return failure();
    }
    FailureOr<Value> databaseName = lowerExpression(children.front());
    if (failed(databaseName) ||
        !isa<sim::StringType>((*databaseName).getType())) {
      emitError(location) << name << " requires a string argument";
      return failure();
    }
    if (name == "$set_coverage_db_name")
      sim::SimFunctionalCoverageSetDbNameOp::create(builder, location, context,
                                                    *databaseName);
    else
      sim::SimFunctionalCoverageLoadDbOp::create(builder, location, context,
                                                 *databaseName);
    return dummyTaskResult();
  }

  unsupported(op) << " (unsupported system call " << name << ")";
  return failure();
}

} // namespace talos::simlowering
