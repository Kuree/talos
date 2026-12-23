//===- LowerUnitConcurrentAttempts.cpp - Concurrent assertion attempts ----===//
//
// The bookkeeping of a concurrent assertion monitor's attempts: the gates that
// assertion and action control put on new attempts and actions, disable and
// kill observers, the monitor's state, the reports and the scheduling of
// results, the counts and aborts of persistent attempts, strength and abort
// handling, and the reports at the end of simulation.
//
//===----------------------------------------------------------------------===//

#include "ConcurrentAssertionLowering.h"

#include "LowerUnit.h"
#include "PropertyAutomaton.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <optional>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

Value ConcurrentAssertionLowering::queryAttemptEnabled(Value ticked) {
  Value sole;
  if (soleAttemptPending) {
    sole = sim::SimRefLoadOp::create(builder, location, builder.getI1Type(),
                                     soleAttemptPending);
    Value pending = arith::ConstantIntOp::create(builder, location, 0, 1);
    if (ticked)
      pending =
          arith::SelectOp::create(builder, location, ticked, pending, sole);
    sim::SimRefStoreOp::create(builder, location, pending, soleAttemptPending);
  }
  if (!attemptControlled)
    return sole;
  Value context = function.getBody().front().getArgument(0);
  auto enabled = sim::SimAssertionEnabledOp::create(
      builder, location, builder.getI1Type(), context, assertionControlID);
  sim::mark<sim::metadata::ConcurrentAttemptEnable>(enabled);
  if (sole)
    return arith::AndIOp::create(builder, location, enabled, sole);
  return enabled;
}

Value ConcurrentAssertionLowering::queryAttemptEnabledForCoverage() {
  // The one attempt of an initial procedure begins at the first tick even if
  // disable iff cancels it there.
  if (!cov::has<cov::LinePointIndex>(op) && !soleAttemptPending)
    return {};
  return queryAttemptEnabled();
}

void ConcurrentAssertionLowering::ensureAttemptEnabled(Value &enabled) {
  if (!enabled)
    enabled = queryAttemptEnabled();
}

Value ConcurrentAssertionLowering::gateNewAttempt(Value candidate,
                                                  Value enabled) {
  if (!enabled)
    return candidate;
  auto gated = arith::AndIOp::create(builder, location, candidate, enabled);
  sim::mark<sim::metadata::ConcurrentAttemptStart>(gated);
  return gated;
}

Value ConcurrentAssertionLowering::queryActionState() {
  if (!actionControlled)
    return {};
  Value context = function.getBody().front().getArgument(0);
  auto state = sim::SimAssertionActionStateOp::create(
      builder, location, builder.getI32Type(), context, assertionControlID);
  sim::mark<sim::metadata::ConcurrentAttemptActionState>(state);
  return state;
}

Value ConcurrentAssertionLowering::gateActionPermission(Value condition,
                                                        Value enabled,
                                                        bool reportedPassed,
                                                        bool vacuous) {
  if (!enabled)
    return condition;
  auto gated = arith::AndIOp::create(builder, location, condition, enabled);
  sim::mark<sim::metadata::ConcurrentActionControl>(gated);
  sim::set<sim::metadata::ConcurrentActionClass>(
      gated, builder.getStringAttr(
                 reportedPassed ? (vacuous ? "vacuous-pass" : "nonvacuous-pass")
                                : "fail"));
  return gated;
}

Value ConcurrentAssertionLowering::gateActionResult(Value condition,
                                                    Value actionState,
                                                    bool reportedPassed,
                                                    bool vacuous) {
  if (!actionState)
    return condition;
  int32_t mask = reportedPassed ? (vacuous ? 2 : 1) : 4;
  Value selected = arith::AndIOp::create(
      builder, location, actionState,
      arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                builder.getI32IntegerAttr(mask)));
  Value enabled = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, selected,
      arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                builder.getI32IntegerAttr(0)));
  return gateActionPermission(condition, enabled, reportedPassed, vacuous);
}

Value ConcurrentAssertionLowering::makeDisableActor(
    Operation *disableExpression, sim::SimObserverBindOp observerBinding,
    Value initialValue, StringRef role, sim::EventRegion home,
    ArrayRef<Value> extra,
    llvm::function_ref<void(OpBuilder &, Block &)> onTransition) {
  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  auto [scopeID, parentHierarchy] = unit.getCodeUnit();
  Value context = function.getBody().front().getArgument(0);
  std::string symbol =
      (function.getSymName() + ".$concurrent_" + role + "." + Twine(node))
          .str();
  std::string identity = (function.getSymName() + ".$concurrent_disable_" +
                          role + "." + Twine(node))
                             .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  std::string hierarchy = (Twine(parentHierarchy) + ".$concurrent_disable_" +
                           role + "." + Twine(node))
                              .str();
  SmallVector<Value> captures{context};
  llvm::append_range(captures, observerBinding.getValues());
  unsigned initialDisableIndex = captures.size();
  captures.push_back(initialValue);
  llvm::append_range(captures, extra);

  SmallVector<Type> inputs;
  SmallVector<DictionaryAttr> argumentAttrs;
  for (auto [index, capture] : llvm::enumerate(captures)) {
    inputs.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr source =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, source);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  OpBuilder outlineBuilder = unit.getOutlineBuilder();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(disableExpression), codeUnitID,
      scopeID, sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr("concurrent assertion disable observer"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region",
          sim::EventRegionAttr::get(function.getContext(), home)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
  };
  sim::SimFuncOp actor = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(disableExpression), symbol,
      FunctionType::get(function.getContext(), inputs, TypeRange{}),
      sim::EntryKind::Fork, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentCancel>(
      actor, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      actor, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
      actor, builder.getUnitAttr());

  Block &entry = actor.getBody().front();
  Block *waitDisable = new Block;
  Block *transition = new Block;
  waitDisable->addArgument(builder.getI1Type(),
                           getSemanticLocation(disableExpression));
  actor.getBody().push_back(waitDisable);
  actor.getBody().push_back(transition);
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  cf::BranchOp::create(entryBuilder, getSemanticLocation(disableExpression),
                       waitDisable,
                       ValueRange{entry.getArgument(initialDisableIndex)});

  OpBuilder waitBuilder = OpBuilder::atBlockEnd(waitDisable);
  SmallVector<Value> reboundValues;
  for (unsigned index = 1; index != initialDisableIndex; ++index)
    reboundValues.push_back(entry.getArgument(index));
  auto reboundObserver = sim::SimObserverBindOp::create(
      waitBuilder, getSemanticLocation(disableExpression),
      observerBinding.getResult().getType(), observerBinding.getEvaluatorAttr(),
      reboundValues, observerBinding.getCaptureCountAttr());
  SmallVector<Value> observed{reboundObserver.getResult(),
                              waitDisable->getArgument(0)};
  auto wait = sim::SimSuspendObserveOp::create(
      waitBuilder, getSemanticLocation(disableExpression), observed, 0,
      ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
      ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr::get(function.getContext(), home), transition);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentCancelLevelTrue>(
      wait, builder.getUnitAttr());

  OpBuilder transitionBuilder = OpBuilder::atBlockEnd(transition);
  onTransition(transitionBuilder, entry);
  Value currentTrue = arith::ConstantOp::create(
      transitionBuilder, getSemanticLocation(disableExpression),
      builder.getI1Type(), builder.getBoolAttr(true));
  cf::BranchOp::create(transitionBuilder,
                       getSemanticLocation(disableExpression), waitDisable,
                       ValueRange{currentTrue});

  SmallVector<Value> spawned(captures);
  return sim::SimSpawnOp::create(
             builder, getSemanticLocation(disableExpression),
             actor.getSymNameAttr(), spawned, ArrayAttr{}, ArrayAttr{})
      .getResult();
}

Value ConcurrentAssertionLowering::countNewAttempt(Value enabled) {
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  if (!enabled)
    return one;
  auto count = arith::SelectOp::create(builder, location, enabled, one, zero);
  sim::mark<sim::metadata::ConcurrentAttemptStart>(count);
  return count;
}

/// A zero for the counter or the bit set that `reference` holds.
static Value zeroFor(OpBuilder &builder, Location location, Value reference) {
  Type type = cast<sim::RefType>(reference.getType()).getElementType();
  return arith::ConstantOp::create(builder, location, type,
                                   builder.getIntegerAttr(type, 0));
}

void ConcurrentAssertionLowering::planAutomatonCounters() {
  // The monitors of one clock share a process, which carries the state of each
  // through the blocks of all of them. A few states with few decisions and
  // without action control keep their branches, which skip a state without
  // attempts.
  constexpr size_t maxBranchedStates = 32, maxBranchedNodes = 128;
  constexpr size_t maxStraightSteps = 65536;
  size_t states = automaton->states.size(), steps = 0;
  bool isAsync = !automaton->asyncAtoms.empty();
  automatonStraight = (actionControlled && !isAsync) ||
                      states > maxBranchedStates ||
                      automaton->nodes.size() > maxBranchedNodes;
  for (size_t state = 0; state != states && automatonStraight; ++state) {
    DenseSet<int> seen;
    SmallVector<int> pending{automaton->states[state].root};
    while (!pending.empty()) {
      int index = pending.pop_back_val();
      if (!seen.insert(index).second)
        continue;
      const PropertyAutomaton::Node &node = automaton->nodes[index];
      if (node.atom >= 0)
        pending.append({node.whenFalse, node.whenTrue});
    }
    steps += seen.size();
    automatonStraight = steps <= maxStraightSteps;
  }
  // The actor of the asynchronous conditions has a counter for each state.
  if (!automatonStraight || isAsync)
    return;
  // Follow an attempt from its first tick. One attempt starts on a tick, so a
  // target gets at most one on each tick of an attempt that can lead to it.
  DenseSet<int> reached{0};
  size_t ticks = 0;
  for (; !reached.empty(); ++ticks) {
    // An attempt without repeated states leaves one behind on each tick.
    if (ticks == states) {
      automatonArrivals.clear();
      return;
    }
    DenseSet<int> next, seen;
    SmallVector<int> pending;
    for (int state : reached)
      pending.push_back(automaton->states[state].root);
    while (!pending.empty()) {
      int index = pending.pop_back_val();
      if (!seen.insert(index).second)
        continue;
      const PropertyAutomaton::Node &node = automaton->nodes[index];
      if (node.atom >= 0)
        pending.append({node.whenFalse, node.whenTrue});
      else if (next.insert(node.whenFalse).second)
        ++automatonArrivals[node.whenFalse];
    }
    reached.clear();
    for (int target : next)
      if (target >= 0)
        reached.insert(target);
  }
  unsigned most = 1;
  for (auto [target, arrivals] : automatonArrivals)
    most = std::max(most, arrivals);
  unsigned laneBits = llvm::Log2_32(most) + 1;
  if (!actionControlled || states * 3 * laneBits > 128)
    return;
  automatonPacked = true;
  automatonLaneBits = laneBits;
  automatonWordBits = states * 3 * laneBits > 64 ? 128 : 64;
}

Type ConcurrentAssertionLowering::getAutomatonCounterType() const {
  return actionControlled ? builder.getIntegerType(automatonWordBits)
                          : stateType;
}

Value ConcurrentAssertionLowering::automatonCounter() {
  Type type = getAutomatonCounterType();
  return sim::SimRefAllocOp::create(
      builder, location, sim::RefType::get(function.getContext(), type),
      arith::ConstantOp::create(builder, location, type,
                                builder.getIntegerAttr(type, 0)));
}

Value ConcurrentAssertionLowering::automatonRef() {
  return sim::SimRefAllocOp::create(
      builder, location, sim::RefType::get(function.getContext(), stateType),
      zero);
}

void ConcurrentAssertionLowering::guardReactiveCallback(
    sim::SimFuncOp evaluator, SmallVectorImpl<Value> &captures,
    Location callbackLocation, StringRef killEpochAttr) {
  if (!killEpochStorage)
    return;
  SmallVector<Type> inputTypes(evaluator.getFunctionType().getInputs());
  inputTypes.push_back(killEpochStorage.getType());
  inputTypes.push_back(stateType);
  evaluator.setFunctionType(
      FunctionType::get(function.getContext(), inputTypes, TypeRange{}));
  Block &entry = evaluator.getBody().front();
  entry.addArgument(killEpochStorage.getType(), callbackLocation);
  BlockArgument expectedEpoch = entry.addArgument(stateType, callbackLocation);
  SmallVector<Attribute> argumentAttrs;
  if (ArrayAttr attrs = evaluator.getArgAttrsAttr())
    llvm::append_range(argumentAttrs, attrs);
  while (argumentAttrs.size() + 2 < inputTypes.size())
    argumentAttrs.push_back(builder.getDictionaryAttr({}));
  argumentAttrs.push_back(builder.getDictionaryAttr({
      sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
          function.getContext(), sim::CaptureKind::Formal)),
      sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()),
  }));
  argumentAttrs.push_back(builder.getDictionaryAttr(
      {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
          function.getContext(), sim::CaptureKind::Formal))}));
  evaluator.setArgAttrsAttr(builder.getArrayAttr(argumentAttrs));

  Block *body = entry.splitBlock(entry.begin());
  Block *canceled = new Block;
  evaluator.getBody().push_back(canceled);
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  auto currentEpoch = sim::SimAssertionKillEpochOp::create(
      entryBuilder, callbackLocation, stateType, entry.getArgument(0),
      assertionControlID);
  currentEpoch->setAttr(killEpochAttr, builder.getUnitAttr());
  Value current = arith::CmpIOp::create(entryBuilder, callbackLocation,
                                        arith::CmpIPredicate::eq, currentEpoch,
                                        expectedEpoch);
  cf::CondBranchOp::create(entryBuilder, callbackLocation, current, body,
                           canceled);
  OpBuilder canceledBuilder = OpBuilder::atBlockEnd(canceled);
  sim::SimReturnOp::create(canceledBuilder, callbackLocation, ValueRange{});
  captures.push_back(killEpochStorage);
}

SmallVector<Value>
ConcurrentAssertionLowering::materializeReactiveCallbackCaptures(
    ArrayRef<Value> callbackCaptures, Location callbackLocation) {
  SmallVector<Value> captures;
  for (Value capture : callbackCaptures) {
    captures.push_back(capture);
    if (capture == killEpochStorage)
      captures.push_back(sim::SimRefLoadOp::create(
          builder, callbackLocation, stateType, killEpochStorage));
  }
  return captures;
}

LogicalResult ConcurrentAssertionLowering::outlineDisableObserver(
    ArrayRef<Value> stateStorages) {
  if (!disable)
    return success();
  if (!unit.designOp || !disableObserverBinding)
    return function.emitError(
               "concurrent disable outlining requires a design and "
               "observer"),
           failure();

  // IEEE 1800-2023 16.12: the disable condition aborts an attempt when it is
  // true at any time from the attempt's Observed start to its end. An Active
  // canceller watches each false-to-true transition and clears the live
  // attempts before the next Observed evaluation, so an Active or NBA pulse
  // cannot cancel attempts that only start after it ended. An attempt that
  // has ended keeps its queued report even if the condition becomes true
  // before the action block runs, as assertion a3 of 16.9.4 shows.
  unsigned extraBegin = 1 + disableObserverBinding.getValues().size() + 1;
  makeDisableActor(
      disable, disableObserverBinding, initialDisable, "cancel",
      sim::EventRegion::Active, stateStorages,
      [&](OpBuilder &cancelBuilder, Block &entry) {
        Location at = getSemanticLocation(disable);
        for (unsigned index = 0; index != stateStorages.size(); ++index) {
          Value storage = entry.getArgument(extraBegin + index);
          sim::SimRefStoreOp::create(
              cancelBuilder, at, zeroFor(cancelBuilder, at, storage), storage);
        }
      });
  return success();
}

SmallVector<unsigned> ConcurrentAssertionLowering::captureDisableCondition(
    llvm::function_ref<unsigned(Value)> capture) {
  SmallVector<unsigned> indices;
  if (disableObserverBinding)
    for (Value value : disableObserverBinding.getCaptures())
      indices.push_back(capture(value));
  return indices;
}

// IEEE 1800-2023 16.12: an attempt is disabled when the condition, read from
// the current values, is true at any time up to its end, inclusive. An attempt
// that the end of simulation completes ends there. The time step that calls
// $finish may set the condition after the canceller ran for the last time.
Block *ConcurrentAssertionLowering::returnWhenDisabled(
    sim::SimFuncOp coordinator, ArrayRef<unsigned> disableCaptureIndices) {
  Block &entry = coordinator.getBody().front();
  if (!disableObserverBinding)
    return &entry;
  Location at = getSemanticLocation(disable);
  Block *disabled = new Block;
  Block *body = new Block;
  coordinator.getBody().push_back(disabled);
  coordinator.getBody().push_back(body);
  SmallVector<Value> operands{entry.getArgument(0)};
  for (unsigned index : disableCaptureIndices)
    operands.push_back(entry.getArgument(index));
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  auto condition = sim::SimCallOp::create(
      entryBuilder, at, TypeRange{entryBuilder.getI1Type()},
      disableObserverBinding.getEvaluatorAttr(), operands, ArrayAttr{},
      ArrayAttr{});
  cf::CondBranchOp::create(entryBuilder, at, condition.getResult(0), disabled,
                           ValueRange{}, body, ValueRange{});
  OpBuilder disabledBuilder = OpBuilder::atBlockEnd(disabled);
  sim::SimReturnOp::create(disabledBuilder, at, ValueRange{});
  return body;
}

LogicalResult ConcurrentAssertionLowering::cancelDisabledSample(
    Block *wait, ArrayRef<Value> stateStorages) {
  if (!disable)
    return success();
  FailureOr<Value> currentDisable = unit.lowerExpression(disable);
  if (failed(currentDisable))
    return failure();
  FailureOr<Value> disabled =
      unit.truthValue(*currentDisable, getSemanticLocation(disable));
  if (failed(disabled))
    return failure();
  Block *cancelSample = unit.addBlock();
  Block *evaluateSample = unit.addBlock();
  cf::CondBranchOp::create(builder, getSemanticLocation(disable), *disabled,
                           cancelSample, ValueRange{}, evaluateSample,
                           ValueRange{});
  unit.setCurrent(cancelSample);
  for (Value storage : stateStorages)
    sim::SimRefStoreOp::create(
        builder, getSemanticLocation(disable),
        zeroFor(builder, getSemanticLocation(disable), storage), storage);
  cf::BranchOp::create(builder, getSemanticLocation(disable), wait);
  unit.setCurrent(evaluateSample);
  disabledTicks.push_back({cancelSample, evaluateSample, wait});
  return success();
}

// A tick whose attempt `disable iff` cancels is still a tick of the assertion
// clock. A sampled value function at a later tick compares with the value
// sampled at it, the most recent strictly prior tick (IEEE 1800-2023 16.9.3),
// so the disabled tick advances the same histories as an enabled one.
LogicalResult ConcurrentAssertionLowering::advanceDisabledTickHistories() {
  for (const DisabledTick &tick : disabledTicks) {
    // The histories an enabled tick advances are those it reaches before it
    // suspends or waits for the next tick.
    SmallVector<sim::SimSampledHistoryOp> histories;
    DenseSet<Block *> visited{tick.wait, tick.cancel};
    SmallVector<Block *> worklist{tick.evaluate};
    while (!worklist.empty()) {
      Block *block = worklist.pop_back_val();
      if (!visited.insert(block).second)
        continue;
      block->walk([&](sim::SimSampledHistoryOp history) {
        histories.push_back(history);
      });
      if (isa<cf::BranchOp, cf::CondBranchOp, cf::SwitchOp>(
              block->getTerminator()))
        llvm::append_range(worklist, block->getSuccessors());
    }
    if (histories.empty())
      continue;

    // Recompute each history's sampled operands on the disabled path. They
    // are pure, read sampled values, or call functions, which have no side
    // effects in an assertion expression (IEEE 1800-2023 16.6), so the
    // disabled path computes the same values as an enabled one would.
    Operation *terminator = tick.cancel->getTerminator();
    DominanceInfo dominance(tick.cancel->getParentOp());
    OpBuilder cancelBuilder(terminator);
    IRMapping mapping;
    std::function<LogicalResult(Value)> materialize =
        [&](Value value) -> LogicalResult {
      if (mapping.contains(value) ||
          dominance.properlyDominates(value, terminator))
        return success();
      Operation *definition = value.getDefiningOp();
      if (!definition || definition->getNumRegions() != 0 ||
          !(isMemoryEffectFree(definition) ||
            isa<sim::SimSampledReadOp, sim::SimSampledHistoryOp,
                sim::SimCallOp>(definition)))
        return failure();
      for (Value operand : definition->getOperands())
        if (failed(materialize(operand)))
          return failure();
      cancelBuilder.clone(*definition, mapping);
      return success();
    };
    for (sim::SimSampledHistoryOp history : histories)
      if (failed(materialize(history.getResult())))
        return emitError(history.getLoc())
                   << "cannot advance this sampled value history on a clock "
                      "tick that disable iff cancels",
               failure();
  }
  return success();
}

LogicalResult
ConcurrentAssertionLowering::cancelKilledSample(ArrayRef<Value> stateStorages,
                                                ArrayRef<Value> queues) {
  if (!killEpochStorage)
    return success();
  Value context = function.getBody().front().getArgument(0);
  auto currentEpoch = sim::SimAssertionKillEpochOp::create(
      builder, location, stateType, context, assertionControlID);
  sim::mark<sim::metadata::ConcurrentKillEpochCheck>(currentEpoch);
  Value seenEpoch =
      sim::SimRefLoadOp::create(builder, location, stateType, killEpochStorage);
  Value current = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, currentEpoch, seenEpoch);
  Block *cancelLive = unit.addBlock();
  Block *continueSample = unit.addBlock();
  cf::CondBranchOp::create(builder, location, current, continueSample,
                           ValueRange{}, cancelLive, ValueRange{});
  unit.setCurrent(cancelLive);
  for (Value storage : stateStorages)
    if (storage)
      sim::SimRefStoreOp::create(builder, location,
                                 zeroFor(builder, location, storage), storage);
  for (Value queue : queues)
    sim::SimContainerDeleteOp::create(builder, location, queue);
  sim::SimRefStoreOp::create(builder, location, currentEpoch, killEpochStorage);
  cf::BranchOp::create(builder, location, continueSample);
  unit.setCurrent(continueSample);
  return success();
}

void ConcurrentAssertionLowering::scheduleReportedResult(bool passed) {
  std::optional<ReportCallback> &report = passed ? passReport : failReport;
  if (!report)
    return;
  SmallVector<Value> captures =
      materializeReactiveCallbackCaptures(report->captures, report->location);
  sim::SimSpawnOp::create(builder, report->location,
                          report->function.getSymNameAttr(), captures,
                          ArrayAttr{}, ArrayAttr{});
}

void ConcurrentAssertionLowering::scheduleResult(bool passed) {
  scheduleReportedResult(temporalNegation ? !passed : passed);
}

LogicalResult ConcurrentAssertionLowering::prepareMonitorState() {
  // IEEE 1800 evaluates sampled predicates and monitor state in Observed.
  function->setAttr(
      "home_region",
      sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));

  auto isProceduralAge = [](const FixedSequenceAge &age) {
    return age.caseGuards.empty() && age.matchItems.empty();
  };
  // A matured attempt that spans several clock ticks completes weakly when
  // the simulation ends first, and does not observe a disable condition
  // between its ticks.
  bool proceduralMultiCycle =
      sequence.ages.size() != 1 || nonoverlapped ||
      (implication && antecedentSequence.ages.size() != 1);
  if (proceduralAttempt &&
      (expectMonitor || multiClockAttempt || localMonitor || firstMatch ||
       temporalNegation || abort || attemptControlled || killControlled ||
       actionControlled || branchingSequence || branchingAntecedent ||
       branchingConsequent || hasPersistentDelay || hasPersistentUnary ||
       hasPersistentUntil || hasPersistentRepetition ||
       !sequenceAlternatives.empty() || !antecedentAlternatives.empty() ||
       !consequentAlternatives.empty() || sequence.ages.empty() ||
       !llvm::all_of(sequence.ages, isProceduralAge) ||
       (implication &&
        (antecedentSequence.ages.empty() ||
         !llvm::all_of(antecedentSequence.ages, isProceduralAge))) ||
       (proceduralMultiCycle &&
        (disable || (!cover && !usesWeakSequenceCompletion())))))
    return emitError(location)
               << "procedural concurrent assertion attempts currently "
                  "require one same-clock deterministic sequence, "
                  "implication, or followed-by without locals, match items, "
                  "abort, or assertion control; one spanning several clock "
                  "ticks also requires weak completion and no disable iff",
           failure();

  stateType = builder.getI64Type();
  zero = arith::ConstantOp::create(builder, location, stateType,
                                   builder.getI64IntegerAttr(0));
  if (killControlled && !proceduralAttempt) {
    Value context = function.getBody().front().getArgument(0);
    auto initialKillEpoch = sim::SimAssertionKillEpochOp::create(
        builder, location, stateType, context, assertionControlID);
    sim::mark<sim::metadata::ConcurrentKillEpoch>(initialKillEpoch);
    killEpochStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        initialKillEpoch);
    sim::mark<sim::metadata::ConcurrentKillEpochStorage>(
        killEpochStorage.getDefiningOp());
  }
  persistentStateOwner = hasPersistentDelay || hasPersistentUnary ||
                         hasPersistentUntil || hasPersistentRepetition;
  bool needsState =
      !proceduralAttempt &&
      ((disable && !persistentStateOwner && !branchingSequence &&
        !branchingAntecedent && !branchingConsequent) ||
       (abort && !abort.getIsSynchronous() && !persistentStateOwner) ||
       (!branchingSequence && sequence.ages.size() > 1) ||
       (implication && !branchingAntecedent && !branchingConsequent &&
        !hasPersistentDelay && !hasPersistentUnary && !hasPersistentUntil &&
        !hasPersistentRepetition &&
        (nonoverlapped || antecedentSequence.ages.size() > 1)));
  if (implication && antecedentHorizon > 1)
    sim::set<sim::metadata::BoundedAntecedentHorizon>(
        function, builder.getI64IntegerAttr(antecedentHorizon));
  if (needsState)
    stateStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  // An action-control change leaves an executing attempt unaffected (IEEE
  // 1800-2023 20.11, LRM 42105–42127). Save one bitset per action class
  // across the nonoverlapped handoff and multicycle consequents. Linear
  // monitors have one attempt per age, and uncontrolled paths need no bits.
  if (actionControlled && !branchingSequence && !branchingAntecedent &&
      !branchingConsequent && (consequentHorizon > 1 || nonoverlapped)) {
    attemptActionStateStorages.reserve(3);
    for (unsigned index = 0; index != 3; ++index) {
      Value storage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::ConcurrentAttemptActionStateStorage>(
          storage.getDefiningOp());
      attemptActionStateStorages.push_back(storage);
    }
  }
  if (stateStorage)
    fixedStateStorages.push_back(stateStorage);
  llvm::append_range(fixedStateStorages, attemptActionStateStorages);
  if (windowSequence) {
    auto allocate = [&]() -> Value {
      auto type = sim::RefType::get(function.getContext(), stateType);
      auto ref = sim::SimRefAllocOp::create(builder, location, type, zero);
      fixedStateStorages.push_back(ref);
      return ref;
    };
    windowLive = allocate();
    for (const auto &term : windowSequence->terms) {
      auto &history = windowHistories.emplace_back();
      for (unsigned delay = 0; delay != term.maxDelay; ++delay)
        history.push_back(allocate());
    }
  }
  // The automaton counts the live attempts per state and the attempts that
  // pass or fail if the run ends. Disable and kill clear these counts.
  if (automaton) {
    planAutomatonCounters();
    size_t counters = automatonPacked ? 1 : automaton->states.size();
    for (size_t index = 0; index != counters; ++index) {
      automatonCounts.push_back(automatonCounter());
      if (!automatonStraight || !automaton->asyncAtoms.empty())
        automatonNextCounts.push_back(automatonCounter());
    }
    automatonPassesAtEnd = automatonRef();
    automatonFailsAtEnd = automatonRef();
    llvm::append_range(fixedStateStorages, automatonCounts);
    fixedStateStorages.push_back(automatonPassesAtEnd);
    fixedStateStorages.push_back(automatonFailsAtEnd);
  }

  if (disable && !proceduralAttempt) {
    // `disable iff` is unsampled and asynchronous. Bind its two-state truth
    // value as a computed observer: every false-to-true transition wakes a
    // cold Reactive actor which clears live attempts and advances an epoch.
    // Reactive reports capture that epoch and become no-ops when cancellation
    // overtakes an already queued callback in the same time slot.
    FailureOr<Value> current = unit.lowerExpression(disable);
    if (failed(current))
      return failure();
    FailureOr<Value> truth =
        unit.truthValue(*current, getSemanticLocation(disable));
    if (failed(truth))
      return failure();
    initialDisable = *truth;
    FailureOr<Value> observer = unit.bindObserver(disable);
    if (failed(observer))
      return emitError(getSemanticLocation(disable))
                 << "disable iff expression has no asynchronous observer; "
                    "its operands are not executable",
             failure();
    disableObserverBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
    if (!disableObserverBinding)
      return emitError(getSemanticLocation(disable))
                 << "disable iff expression has no observer binding",
             failure();
    for (Value capture : disableObserverBinding.getValues())
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        return emitError(getSemanticLocation(disable))
                   << "disable iff cannot asynchronously observe an "
                      "automatic variable",
               failure();
    appendObserverRequest(function, concurrentCancelObserverRequestAttrName,
                          disableObserverBinding.getEvaluatorAttr());
  }

  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  nodeID = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  auto outlineReport =
      [&](bool passed, std::optional<ReportCallback> &report) -> LogicalResult {
    if (!observable || (!passed && cover))
      return success();
    // IEEE 1800-2023 40.2.2: a covered assertion needs its successes, so a
    // pass report exists whenever its success is a coverage point.
    IntegerAttr coveragePoint =
        passed ? cov::get<cov::AssertionPointIndex>(op) : IntegerAttr{};
    Operation *selected = nullptr;
    bool defaultFailure = false;
    if (passed && op.getHasPassAction())
      selected = children[leadingChildCount + 1];
    else if (!passed && op.getHasFailAction())
      selected = children[leadingChildCount + 1 + op.getHasPassAction()];
    else if (!passed && assertion)
      defaultFailure = true;
    if (selected && isa<semantic::SVEmptyStatementOp>(selected))
      selected = nullptr;
    if (!selected && !defaultFailure && !coveragePoint)
      return success();
    bool coverageOnly = !selected && !defaultFailure;

    Operation *outlined =
        defaultFailure || coverageOnly ? op.getOperation() : selected;
    unsigned ordinal = passed ? 0 : (defaultFailure ? 2 : 1);
    std::string identity = (function.getSymName() + ".$concurrent_report." +
                            Twine(nodeID) + "." + Twine(ordinal))
                               .str();
    auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(outlined);
    sim::set<sim::metadata::ForkCodeUnitId>(
        outlined, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
    if (defaultFailure)
      sim::mark<sim::metadata::DefaultAssertionFailure>(op);
    if (coverageOnly)
      sim::mark<sim::metadata::AssertionCoverageReport>(op);
    FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> callback = [&]() {
      SmallVector<std::pair<Operation *, Value>> frozenActionExpressions;
      outlined->walk([&](Operation *nested) {
        if (Value value = expressionCaptures.lookup(nested))
          frozenActionExpressions.emplace_back(nested, value);
      });
      return unit.outlineForkBranch(
          outlined, nodeID, ordinal, sim::EventRegion::Reactive,
          /*captureReferences=*/true, frozenActionExpressions);
    }();
    if (defaultFailure)
      sim::remove<sim::metadata::DefaultAssertionFailure>(op);
    if (coverageOnly)
      sim::remove<sim::metadata::AssertionCoverageReport>(op);
    if (previousCodeUnit)
      sim::set<sim::metadata::ForkCodeUnitId>(outlined, previousCodeUnit);
    else
      sim::remove<sim::metadata::ForkCodeUnitId>(outlined);
    if (failed(callback))
      return failure();
    if (selected)
      unit.recordThreadOrigin(callback->first, selected);
    if (coveragePoint && !coverageOnly) {
      // The pass action's report also records the success, ahead of the
      // kill-epoch guard that splits this entry block.
      Block &entry = callback->first.getBody().front();
      OpBuilder hitBuilder = OpBuilder::atBlockBegin(&entry);
      Value enabled = arith::ConstantOp::create(hitBuilder, location,
                                                hitBuilder.getI1Type(),
                                                hitBuilder.getBoolAttr(true));
      sim::SimCoveragePointHitOp::create(
          hitBuilder, location, entry.getArgument(0), enabled, coveragePoint,
          sim::CoveragePointKindAttr::get(function.getContext(),
                                          sim::CoveragePointKind::Assertion));
    }

    ::talos::schedule::set<::talos::schedule::Field::ConcurrentReport>(
        callback->first, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        callback->first, builder.getUnitAttr());
    guardReactiveCallback(
        callback->first, callback->second, location,
        sim::metadata::ConcurrentReportKillEpoch::getNameStr());
    report.emplace(ReportCallback{callback->first, std::move(callback->second),
                                  getSemanticLocation(outlined), selected});
    return success();
  };
  if (failed(outlineReport(true, passReport)) ||
      failed(outlineReport(false, failReport)))
    return failure();

  if (disable && !proceduralAttempt && !persistentStateOwner &&
      !branchingSequence && !branchingAntecedent && !branchingConsequent &&
      failed(outlineDisableObserver(fixedStateStorages)))
    return failure();
  return success();
}

bool ConcurrentAssertionLowering::shouldScheduleReportedResult(bool passed) {
  return (passed ? passReport : failReport).has_value();
}

bool ConcurrentAssertionLowering::shouldScheduleResult(bool operandPassed) {
  bool reportedPassed = temporalNegation ? !operandPassed : operandPassed;
  // A cover-property pass action executes for both vacuous and nonvacuous
  // successful attempts.  Query the actual outlined callback as well, so
  // silent pass/fail directions do not materialize empty conditional CFG.
  return shouldScheduleReportedResult(reportedPassed);
}

void ConcurrentAssertionLowering::scheduleCount(Value count, bool passed) {
  bool reportedPassed = temporalNegation ? !passed : passed;
  std::optional<ReportCallback> &report =
      reportedPassed ? passReport : failReport;
  if (!report)
    return;
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  Block *loop = unit.addBlock();
  Block *body = unit.addBlock();
  Block *done = unit.addBlock();
  loop->addArgument(stateType, location);
  cf::BranchOp::create(builder, location, loop, ValueRange{count});
  unit.setCurrent(loop);
  Value remaining = loop->getArgument(0);
  Value nonzero = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, remaining, zero);
  cf::CondBranchOp::create(builder, location, nonzero, body, ValueRange{}, done,
                           ValueRange{});
  unit.setCurrent(body);
  scheduleResult(passed);
  Value next = arith::SubIOp::create(builder, location, remaining, one);
  cf::BranchOp::create(builder, location, loop, ValueRange{next});
  unit.setCurrent(done);
}

// Compute the number of new attempts entering an aggregate persistent
// consequent on this clock. A missing antecedent denotes a standalone
// property. Nonoverlapped composition shifts a true antecedent through one
// explicit handoff cell; a false antecedent completes at once.
Value ConcurrentAssertionLowering::computePersistentAttemptCount(
    Value attemptEnabled, Value antecedentTruth, Value handoffStorage) {
  if (!antecedentTruth)
    return countNewAttempt(attemptEnabled);

  Value activeAntecedent = gateNewAttempt(antecedentTruth, attemptEnabled);
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value antecedentFailed =
      arith::XOrIOp::create(builder, location, antecedentTruth, trueValue);
  Value activeAntecedentFailure =
      gateNewAttempt(antecedentFailed, attemptEnabled);
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  Value activation =
      arith::SelectOp::create(builder, location, activeAntecedent, one, zero);
  sim::mark<sim::metadata::PersistentImplicationActivation>(
      activation.getDefiningOp());
  Value antecedentResultCount = arith::SelectOp::create(
      builder, location, activeAntecedentFailure, one, zero);
  sim::mark<sim::metadata::PersistentImplicationAntecedentResult>(
      antecedentResultCount.getDefiningOp());
  scheduleCount(antecedentResultCount, !followedBy);

  if (!handoffStorage)
    return activation;
  Value handoffActivation =
      sim::SimRefLoadOp::create(builder, location, stateType, handoffStorage);
  sim::SimRefStoreOp::create(builder, location, activation, handoffStorage);
  return handoffActivation;
}

LogicalResult ConcurrentAssertionLowering::outlineCountedEndOfSimulation(
    ArrayRef<Value> countStorages, ArrayRef<Value> bitsetStorages, bool passed,
    StringRef identityTag, Operation *source) {
  if (temporalNegation)
    passed = !passed;
  std::optional<ReportCallback> &report = passed ? passReport : failReport;
  if ((countStorages.empty() && bitsetStorages.empty()) || !report)
    return success();

  auto design = unit.designOp;
  if (!design)
    return function.emitError("counted end-of-simulation completion requires a "
                              "simulation design"),
           failure();

  auto [scopeID, parentHierarchy] = unit.getCodeUnit();

  Value context = function.getBody().front().getArgument(0);
  SmallVector<Value> captures{context};
  DenseMap<Value, unsigned> captureIndices;
  captureIndices.try_emplace(context, 0);
  SmallVector<unsigned> countIndices;
  for (Value storage : countStorages) {
    auto [entry, inserted] =
        captureIndices.try_emplace(storage, captures.size());
    if (inserted)
      captures.push_back(storage);
    countIndices.push_back(entry->second);
  }
  SmallVector<unsigned> bitsetIndices;
  for (Value storage : bitsetStorages) {
    auto [entry, inserted] =
        captureIndices.try_emplace(storage, captures.size());
    if (inserted)
      captures.push_back(storage);
    bitsetIndices.push_back(entry->second);
  }
  SmallVector<unsigned> reportCaptureIndices;
  for (Value capture : report->captures) {
    auto [entry, inserted] =
        captureIndices.try_emplace(capture, captures.size());
    if (inserted)
      captures.push_back(capture);
    reportCaptureIndices.push_back(entry->second);
  }
  SmallVector<unsigned> disableCaptureIndices =
      captureDisableCondition([&](Value value) {
        auto [entry, inserted] =
            captureIndices.try_emplace(value, captures.size());
        if (inserted)
          captures.push_back(value);
        return entry->second;
      });
  SmallVector<Type> inputTypes;
  SmallVector<DictionaryAttr> argumentAttrs;
  for (auto [index, capture] : llvm::enumerate(captures)) {
    inputTypes.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr sourceAttrs =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, sourceAttrs);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  std::string symbol = (function.getSymName() + ".$concurrent_eos_count." +
                        Twine(nodeID) + "." + identityTag)
                           .str();
  std::string identity =
      (function.getSymName() + ".$concurrent_eos_count_identity." +
       Twine(nodeID) + "." + identityTag)
          .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  std::string hierarchy = (Twine(parentHierarchy) + ".$concurrent_eos_count." +
                           Twine(nodeID) + "." + identityTag)
                              .str();
  OpBuilder outlineBuilder = unit.getOutlineBuilder();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(source), codeUnitID, scopeID,
      sim::EntryKind::Final, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr(
          "counted concurrent assertion end-of-simulation coordinator"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Active)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
  };
  sim::SimFuncOp coordinator = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(source), symbol,
      FunctionType::get(function.getContext(), inputTypes, TypeRange{}),
      sim::EntryKind::Final, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(coordinator,
                                   SymbolTable::Visibility::Private);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCoordinator>(
      coordinator, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCounted>(
      coordinator, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      coordinator, builder.getUnitAttr());
  if (identityTag.starts_with("multiclock_"))
    sim::mark<sim::metadata::MulticlockSequenceEosCoordinator>(coordinator);

  Block &entry = coordinator.getBody().front();
  Block *current = returnWhenDisabled(coordinator, disableCaptureIndices);
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(current);
  Value count =
      arith::ConstantOp::create(entryBuilder, getSemanticLocation(source),
                                stateType, entryBuilder.getI64IntegerAttr(0));
  for (unsigned index : countIndices) {
    Value amount =
        sim::SimRefLoadOp::create(entryBuilder, getSemanticLocation(source),
                                  stateType, entry.getArgument(index));
    count = arith::AddIOp::create(entryBuilder, getSemanticLocation(source),
                                  count, amount);
  }
  Value one =
      arith::ConstantOp::create(entryBuilder, getSemanticLocation(source),
                                stateType, entryBuilder.getI64IntegerAttr(1));
  for (unsigned index : bitsetIndices) {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(current);
    Value bits =
        sim::SimRefLoadOp::create(currentBuilder, getSemanticLocation(source),
                                  stateType, entry.getArgument(index));
    Block *bitLoop = new Block;
    Block *bitBody = new Block;
    Block *bitDone = new Block;
    bitLoop->addArgument(stateType, getSemanticLocation(source));
    bitLoop->addArgument(stateType, getSemanticLocation(source));
    bitDone->addArgument(stateType, getSemanticLocation(source));
    coordinator.getBody().push_back(bitLoop);
    coordinator.getBody().push_back(bitBody);
    coordinator.getBody().push_back(bitDone);
    cf::BranchOp::create(currentBuilder, getSemanticLocation(source), bitLoop,
                         ValueRange{bits, count});

    OpBuilder bitLoopBuilder = OpBuilder::atBlockEnd(bitLoop);
    Value remainingBits = bitLoop->getArgument(0);
    Value accumulated = bitLoop->getArgument(1);
    Value hasBits = arith::CmpIOp::create(
        bitLoopBuilder, getSemanticLocation(source), arith::CmpIPredicate::ne,
        remainingBits,
        arith::ConstantOp::create(bitLoopBuilder, getSemanticLocation(source),
                                  stateType,
                                  bitLoopBuilder.getI64IntegerAttr(0)));
    cf::CondBranchOp::create(bitLoopBuilder, getSemanticLocation(source),
                             hasBits, bitBody, ValueRange{}, bitDone,
                             ValueRange{accumulated});

    OpBuilder bitBodyBuilder = OpBuilder::atBlockEnd(bitBody);
    Value decremented = arith::SubIOp::create(
        bitBodyBuilder, getSemanticLocation(source), remainingBits, one);
    Value nextBits =
        arith::AndIOp::create(bitBodyBuilder, getSemanticLocation(source),
                              remainingBits, decremented);
    Value nextAccumulated = arith::AddIOp::create(
        bitBodyBuilder, getSemanticLocation(source), accumulated, one);
    cf::BranchOp::create(bitBodyBuilder, getSemanticLocation(source), bitLoop,
                         ValueRange{nextBits, nextAccumulated});
    current = bitDone;
    count = bitDone->getArgument(0);
  }
  Block *loop = new Block;
  Block *body = new Block;
  Block *done = new Block;
  loop->addArgument(stateType, getSemanticLocation(source));
  coordinator.getBody().push_back(loop);
  coordinator.getBody().push_back(body);
  coordinator.getBody().push_back(done);
  OpBuilder currentBuilder = OpBuilder::atBlockEnd(current);
  cf::BranchOp::create(currentBuilder, getSemanticLocation(source), loop,
                       ValueRange{count});

  OpBuilder loopBuilder = OpBuilder::atBlockEnd(loop);
  Value remaining = loop->getArgument(0);
  Value nonzero = arith::CmpIOp::create(
      loopBuilder, getSemanticLocation(source), arith::CmpIPredicate::ne,
      remaining,
      arith::ConstantOp::create(loopBuilder, getSemanticLocation(source),
                                stateType, loopBuilder.getI64IntegerAttr(0)));
  cf::CondBranchOp::create(loopBuilder, getSemanticLocation(source), nonzero,
                           body, ValueRange{}, done, ValueRange{});

  OpBuilder bodyBuilder = OpBuilder::atBlockEnd(body);
  SmallVector<Value> reportOperands;
  for (auto [capture, index] :
       llvm::zip_equal(report->captures, reportCaptureIndices)) {
    Value argument = entry.getArgument(index);
    reportOperands.push_back(argument);
    if (capture == killEpochStorage)
      reportOperands.push_back(sim::SimRefLoadOp::create(
          bodyBuilder, report->location, stateType, argument));
  }
  sim::SimSpawnOp::create(bodyBuilder, report->location,
                          report->function.getSymNameAttr(), reportOperands,
                          ArrayAttr{}, ArrayAttr{});
  Value next = arith::SubIOp::create(bodyBuilder, getSemanticLocation(source),
                                     remaining, one);
  cf::BranchOp::create(bodyBuilder, getSemanticLocation(source), loop,
                       ValueRange{next});

  OpBuilder doneBuilder = OpBuilder::atBlockEnd(done);
  sim::SimReturnOp::create(doneBuilder, getSemanticLocation(source),
                           ValueRange{});
  sim::SimSpawnOp::create(builder, getSemanticLocation(source),
                          coordinator.getSymNameAttr(), captures, ArrayAttr{},
                          ArrayAttr{});
  return success();
}

FailureOr<std::optional<ConcurrentAssertionLowering::PersistentAbortPlan>>
ConcurrentAssertionLowering::preparePersistentAbort(
    ArrayRef<Value> countStorages, ArrayRef<Value> bitsetStorages) {
  if (!abort)
    return std::optional<PersistentAbortPlan>{};
  if (countStorages.empty() && bitsetStorages.empty())
    return function.emitError(
               "persistent property abort requires aggregate monitor state"),
           failure();

  auto design = unit.designOp;
  if (!design)
    return function.emitError(
               "persistent property abort requires a simulation design"),
           failure();

  bool accepted = abort.getAction() == semantic::SVAssertionAbortAction::Accept;
  bool reportedPassed = temporalNegationOutsideAbort ? !accepted : accepted;
  std::optional<ReportCallback> *selectedReport =
      reportedPassed ? &passReport : &failReport;
  bool emitReports = selectedReport->has_value();

  Value context = function.getBody().front().getArgument(0);
  SmallVector<Value> captures{context};
  DenseMap<Value, unsigned> captureIndices;
  captureIndices.try_emplace(context, 0);
  auto appendCapture = [&](Value value) {
    auto [entry, inserted] = captureIndices.try_emplace(value, captures.size());
    if (inserted)
      captures.push_back(value);
    return entry->second;
  };
  SmallVector<unsigned> countIndices;
  for (Value storage : countStorages)
    countIndices.push_back(appendCapture(storage));
  SmallVector<unsigned> bitsetIndices;
  for (Value storage : bitsetStorages)
    bitsetIndices.push_back(appendCapture(storage));
  SmallVector<unsigned> reportCaptureIndices;
  if (emitReports)
    for (Value capture : (*selectedReport)->captures)
      reportCaptureIndices.push_back(appendCapture(capture));
  SmallVector<Type> inputTypes;
  SmallVector<DictionaryAttr> argumentAttrs;
  for (auto [index, capture] : llvm::enumerate(captures)) {
    inputTypes.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr sourceAttrs =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, sourceAttrs);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }
  unsigned extraCountIndex = inputTypes.size();
  inputTypes.push_back(stateType);
  argumentAttrs.push_back(builder.getDictionaryAttr(
      {sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
          function.getContext(), sim::CaptureKind::Formal))}));

  auto [scopeID, parentHierarchy] = unit.getCodeUnit();

  StringRef action = accepted ? "accept" : "reject";
  std::string symbol = (function.getSymName() + ".$concurrent_abort_count." +
                        Twine(nodeID) + "." + action)
                           .str();
  std::string identity =
      (function.getSymName() + ".$concurrent_abort_count_identity." +
       Twine(nodeID) + "." + action)
          .str();
  uint64_t codeUnitID = stableCodeUnitID(identity);
  std::string hierarchy =
      (Twine(parentHierarchy) + ".$concurrent_abort_count." + Twine(nodeID) +
       "." + action)
          .str();
  OpBuilder outlineBuilder = unit.getOutlineBuilder();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(abort), codeUnitID, scopeID,
      sim::EntryKind::Function, outlineBuilder.getStringAttr(hierarchy),
      outlineBuilder.getStringAttr(
          "counted persistent concurrent assertion abort dispatcher"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> attributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr("code_unit_id",
                                  outlineBuilder.getI64IntegerAttr(codeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Active)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(hierarchy)),
  };
  sim::SimFuncOp dispatcher = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(abort), symbol,
      FunctionType::get(function.getContext(), inputTypes, TypeRange{}),
      sim::EntryKind::Function, attributes, argumentAttrs);
  SymbolTable::setSymbolVisibility(dispatcher,
                                   SymbolTable::Visibility::Private);
  sim::mark<sim::metadata::ConcurrentAbortCounted>(dispatcher);

  Block &entry = dispatcher.getBody().front();
  OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
  Value dispatchZero =
      arith::ConstantOp::create(entryBuilder, getSemanticLocation(abort),
                                stateType, entryBuilder.getI64IntegerAttr(0));
  Value total = entry.getArgument(extraCountIndex);
  for (unsigned index : countIndices) {
    Value amount =
        sim::SimRefLoadOp::create(entryBuilder, getSemanticLocation(abort),
                                  stateType, entry.getArgument(index));
    total = arith::AddIOp::create(entryBuilder, getSemanticLocation(abort),
                                  total, amount);
    sim::SimRefStoreOp::create(entryBuilder, getSemanticLocation(abort),
                               dispatchZero, entry.getArgument(index));
  }

  // Count every live attempt represented by a bitset without introducing a
  // Math dialect dependency into design bytecode. Kernighan's recurrence
  // clears the least-significant set bit on each trip, so the generated CFG
  // is proportional to the number of live attempts rather than the fixed
  // state width. Each completed loop carries the accumulated total into the
  // next bitset.
  Value one;
  if (!bitsetIndices.empty() || emitReports)
    one =
        arith::ConstantOp::create(entryBuilder, getSemanticLocation(abort),
                                  stateType, entryBuilder.getI64IntegerAttr(1));
  Block *currentBlock = &entry;
  for (unsigned index : bitsetIndices) {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
    Value bits =
        sim::SimRefLoadOp::create(currentBuilder, getSemanticLocation(abort),
                                  stateType, entry.getArgument(index));
    sim::SimRefStoreOp::create(currentBuilder, getSemanticLocation(abort),
                               dispatchZero, entry.getArgument(index));

    Block *bitLoop = new Block;
    Block *bitBody = new Block;
    Block *bitDone = new Block;
    bitLoop->addArgument(stateType, getSemanticLocation(abort));
    bitLoop->addArgument(stateType, getSemanticLocation(abort));
    bitDone->addArgument(stateType, getSemanticLocation(abort));
    dispatcher.getBody().push_back(bitLoop);
    dispatcher.getBody().push_back(bitBody);
    dispatcher.getBody().push_back(bitDone);
    cf::BranchOp::create(currentBuilder, getSemanticLocation(abort), bitLoop,
                         ValueRange{bits, total});

    OpBuilder loopBuilder = OpBuilder::atBlockEnd(bitLoop);
    Value remainingBits = bitLoop->getArgument(0);
    Value accumulated = bitLoop->getArgument(1);
    Value nonzero = arith::CmpIOp::create(
        loopBuilder, getSemanticLocation(abort), arith::CmpIPredicate::ne,
        remainingBits, dispatchZero);
    cf::CondBranchOp::create(loopBuilder, getSemanticLocation(abort), nonzero,
                             bitBody, ValueRange{}, bitDone,
                             ValueRange{accumulated});

    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(bitBody);
    Value decremented = arith::SubIOp::create(
        bodyBuilder, getSemanticLocation(abort), remainingBits, one);
    Value nextBits = arith::AndIOp::create(
        bodyBuilder, getSemanticLocation(abort), remainingBits, decremented);
    Value nextAccumulated = arith::AddIOp::create(
        bodyBuilder, getSemanticLocation(abort), accumulated, one);
    cf::BranchOp::create(bodyBuilder, getSemanticLocation(abort), bitLoop,
                         ValueRange{nextBits, nextAccumulated});

    currentBlock = bitDone;
    total = bitDone->getArgument(0);
  }

  if (emitReports) {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
    Block *loop = new Block;
    Block *body = new Block;
    Block *done = new Block;
    loop->addArgument(stateType, getSemanticLocation(abort));
    dispatcher.getBody().push_back(loop);
    dispatcher.getBody().push_back(body);
    dispatcher.getBody().push_back(done);
    cf::BranchOp::create(currentBuilder, getSemanticLocation(abort), loop,
                         ValueRange{total});

    OpBuilder loopBuilder = OpBuilder::atBlockEnd(loop);
    Value remaining = loop->getArgument(0);
    Value nonzero = arith::CmpIOp::create(
        loopBuilder, getSemanticLocation(abort), arith::CmpIPredicate::ne,
        remaining, dispatchZero);
    cf::CondBranchOp::create(loopBuilder, getSemanticLocation(abort), nonzero,
                             body, ValueRange{}, done, ValueRange{});

    OpBuilder bodyBuilder = OpBuilder::atBlockEnd(body);
    SmallVector<Value> reportOperands;
    for (auto [capture, index] :
         llvm::zip_equal((*selectedReport)->captures, reportCaptureIndices)) {
      Value argument = entry.getArgument(index);
      reportOperands.push_back(argument);
      if (capture == killEpochStorage)
        reportOperands.push_back(sim::SimRefLoadOp::create(
            bodyBuilder, (*selectedReport)->location, stateType, argument));
    }
    sim::SimSpawnOp::create(bodyBuilder, (*selectedReport)->location,
                            (*selectedReport)->function.getSymNameAttr(),
                            reportOperands, ArrayAttr{}, ArrayAttr{});
    Value next = arith::SubIOp::create(bodyBuilder, getSemanticLocation(abort),
                                       remaining, one);
    cf::BranchOp::create(bodyBuilder, getSemanticLocation(abort), loop,
                         ValueRange{next});

    OpBuilder doneBuilder = OpBuilder::atBlockEnd(done);
    sim::SimReturnOp::create(doneBuilder, getSemanticLocation(abort),
                             ValueRange{});
  } else {
    OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
    sim::SimReturnOp::create(currentBuilder, getSemanticLocation(abort),
                             ValueRange{});
  }

  PersistentAbortPlan plan{
      FlatSymbolRefAttr::get(function.getContext(), dispatcher.getSymName()),
      captures};
  if (abort.getIsSynchronous())
    return std::optional<PersistentAbortPlan>{std::move(plan)};

  // IEEE 1800-2017 16.12.14 evaluates an asynchronous abort condition from
  // sampled values at every simulation time step. The private runtime event
  // is published immediately after the Preponed plane is captured. Static
  // signal dependencies are deliberately omitted: their raw changes cannot
  // change the sampled condition until the next event and would only cause
  // redundant evaluator work later in the same slot.
  Value preponedEvent = createPreponedSnapshotEvent(
      builder, getSemanticLocation(abortCondition), context);
  FailureOr<Value> observer =
      unit.bindObserver(abortCondition, preponedEvent,
                        /*includeStaticDependencies=*/false);
  if (failed(observer))
    return emitError(getSemanticLocation(abortCondition))
               << "asynchronous property abort expression has no observer; "
                  "its operands are not executable",
           failure();
  auto observerBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
  if (!observerBinding)
    return emitError(getSemanticLocation(abortCondition))
               << "asynchronous property abort expression has no observer "
                  "binding",
           failure();
  for (Value capture : observerBinding.getValues())
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      return emitError(getSemanticLocation(abortCondition))
                 << "asynchronous property abort cannot observe an "
                    "automatic variable",
             failure();
  appendObserverRequest(function, concurrentAbortObserverRequestAttrName,
                        observerBinding.getEvaluatorAttr());

  SmallVector<Value> actorCaptures{context};
  DenseMap<Value, unsigned> actorCaptureIndices;
  actorCaptureIndices.try_emplace(context, 0);
  auto appendActorCapture = [&](Value value) {
    auto [entry, inserted] =
        actorCaptureIndices.try_emplace(value, actorCaptures.size());
    if (inserted)
      actorCaptures.push_back(value);
    return entry->second;
  };
  SmallVector<unsigned> observerIndices;
  for (Value capture : observerBinding.getValues())
    observerIndices.push_back(appendActorCapture(capture));
  SmallVector<unsigned> dispatcherIndices;
  for (Value operand : plan.operands)
    dispatcherIndices.push_back(appendActorCapture(operand));

  SmallVector<Type> actorInputs;
  SmallVector<DictionaryAttr> actorArgumentAttrs;
  for (auto [index, capture] : llvm::enumerate(actorCaptures)) {
    actorInputs.push_back(capture.getType());
    SmallVector<NamedAttribute> metadata;
    if (auto argument = dyn_cast<BlockArgument>(capture);
        argument && argument.getOwner() == &function.getBody().front()) {
      if (DictionaryAttr sourceAttrs =
              function.getArgAttrDict(argument.getArgNumber()))
        llvm::append_range(metadata, sourceAttrs);
    }
    if (metadata.empty())
      metadata.push_back(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                : sim::CaptureKind::Formal)));
    if (isa<sim::RefType>(capture.getType()) &&
        !isStaticallyAllocatedOverrideTarget(capture))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    actorArgumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  std::string actorSymbol =
      (function.getSymName() + ".$concurrent_abort." + Twine(nodeID)).str();
  std::string actorIdentity =
      (function.getSymName() + ".$concurrent_abort_observer." + Twine(nodeID))
          .str();
  uint64_t actorCodeUnitID = stableCodeUnitID(actorIdentity);
  std::string actorHierarchy =
      (Twine(parentHierarchy) + ".$concurrent_abort." + Twine(nodeID)).str();
  sim::SimCodeUnitDeclOp::create(
      outlineBuilder, getSemanticLocation(abort), actorCodeUnitID, scopeID,
      sim::EntryKind::Fork, outlineBuilder.getStringAttr(actorHierarchy),
      outlineBuilder.getStringAttr("concurrent assertion abort observer"),
      outlineBuilder.getUnitAttr());
  SmallVector<NamedAttribute> actorAttributes{
      sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
      outlineBuilder.getNamedAttr(
          "code_unit_id", outlineBuilder.getI64IntegerAttr(actorCodeUnitID)),
      outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
      outlineBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Reactive)),
      outlineBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          outlineBuilder.getStringAttr(actorHierarchy)),
  };
  sim::SimFuncOp actor = sim::SimFuncOp::create(
      outlineBuilder, getSemanticLocation(abort), actorSymbol,
      FunctionType::get(function.getContext(), actorInputs, TypeRange{}),
      sim::EntryKind::Fork, actorAttributes, actorArgumentAttrs);
  SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbort>(
      actor, builder.getUnitAttr());
  sim::mark<sim::metadata::ConcurrentAbortCounted>(actor);
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      actor, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
      actor, builder.getUnitAttr());

  Block &actorEntry = actor.getBody().front();
  Block *waitAbort = new Block;
  Block *abortLiveAttempts = new Block;
  actor.getBody().push_back(waitAbort);
  actor.getBody().push_back(abortLiveAttempts);
  OpBuilder actorEntryBuilder = OpBuilder::atBlockEnd(&actorEntry);
  cf::BranchOp::create(actorEntryBuilder, getSemanticLocation(abort),
                       waitAbort);

  OpBuilder waitBuilder = OpBuilder::atBlockEnd(waitAbort);
  SmallVector<Value> reboundValues;
  for (unsigned index : observerIndices)
    reboundValues.push_back(actorEntry.getArgument(index));
  auto reboundObserver = sim::SimObserverBindOp::create(
      waitBuilder, getSemanticLocation(abortCondition),
      observerBinding.getResult().getType(), observerBinding.getEvaluatorAttr(),
      reboundValues, observerBinding.getCaptureCountAttr());
  Value initialFalse = arith::ConstantOp::create(
      waitBuilder, getSemanticLocation(abortCondition), waitBuilder.getI1Type(),
      waitBuilder.getBoolAttr(false));
  SmallVector<Value> observed{reboundObserver.getResult(), initialFalse};
  auto abortWait = sim::SimSuspendObserveOp::create(
      waitBuilder, getSemanticLocation(abortCondition), observed, 0,
      ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
      ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr::get(function.getContext(),
                                sim::EventRegion::Reactive),
      abortLiveAttempts);
  ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbortLevelTrue>(
      abortWait, builder.getUnitAttr());

  OpBuilder abortBuilder = OpBuilder::atBlockEnd(abortLiveAttempts);
  SmallVector<Value> dispatcherOperands;
  for (unsigned index : dispatcherIndices)
    dispatcherOperands.push_back(actorEntry.getArgument(index));
  dispatcherOperands.push_back(
      arith::ConstantOp::create(abortBuilder, getSemanticLocation(abort),
                                stateType, abortBuilder.getI64IntegerAttr(0)));
  sim::SimCallOp::create(abortBuilder, getSemanticLocation(abort), TypeRange{},
                         plan.dispatcher, dispatcherOperands, ArrayAttr{},
                         ArrayAttr{});
  cf::BranchOp::create(abortBuilder, getSemanticLocation(abort), waitAbort);

  sim::SimSpawnOp::create(builder, getSemanticLocation(abort),
                          actor.getSymNameAttr(), actorCaptures, ArrayAttr{},
                          ArrayAttr{});
  return std::optional<PersistentAbortPlan>{std::move(plan)};
}

LogicalResult ConcurrentAssertionLowering::abortPersistentSample(
    Block *wait, const std::optional<PersistentAbortPlan> &plan,
    Value currentAttemptCount) {
  if (!plan)
    return success();
  // Both synchronous and asynchronous abort conditions use the current
  // clock occurrence's Preponed sample. The asynchronous observer covers
  // every intervening time slot through the private snapshot event.
  FailureOr<Value> condition = unit.lowerExpression(abortCondition);
  if (failed(condition))
    return failure();
  FailureOr<Value> aborts =
      unit.truthValue(*condition, getSemanticLocation(abortCondition));
  if (failed(aborts))
    return failure();

  Block *aborted = unit.addBlock();
  Block *evaluate = unit.addBlock();
  cf::CondBranchOp::create(builder, getSemanticLocation(abort), *aborts,
                           aborted, ValueRange{}, evaluate, ValueRange{});
  unit.setCurrent(aborted);
  SmallVector<Value> dispatcherOperands(plan->operands);
  dispatcherOperands.push_back(currentAttemptCount);
  sim::SimCallOp::create(builder, getSemanticLocation(abort), TypeRange{},
                         plan->dispatcher, dispatcherOperands, ArrayAttr{},
                         ArrayAttr{});
  cf::BranchOp::create(builder, getSemanticLocation(abort), wait);
  unit.setCurrent(evaluate);
  return success();
}

/// How an attempt completes whose antecedent matched on the last tick, when
/// that differs from a consequent that has started. R |=> P is (R ##1 1) |-> P,
/// so there is no match and no obligation, whatever the strength of P, and
/// R #=# P, its dual, has failed (IEEE 1800-2023 16.12.9, F.3.4.3.3).
std::optional<bool>
ConcurrentAssertionLowering::decidePendingHandoff(bool consequentStrong) const {
  if (!implication || !nonoverlapped)
    return std::nullopt;
  // The result is the same, but a consequent that has started would make it
  // nonvacuous (16.14.8), which decides if the action executes (20.11).
  if (consequentStrong == followedBy && !actionControlled)
    return std::nullopt;
  return !followedBy;
}

LogicalResult ConcurrentAssertionLowering::outlineEndOfSimulationReports(
    ArrayRef<Value> liveStateStorages, size_t horizon, size_t firstLiveAge,
    std::optional<bool> operandStrongOverride,
    std::optional<bool> completionPassedOverride, StringRef identitySuffix,
    ArrayRef<Value> actionStateStorages, Value pendingCount) {
  if (!endStrengthSource)
    return success();
  bool operandStrong = operandStrongOverride.value_or(
      endStrength
          ? endStrength.getStrength() == semantic::SVAssertionStrength::Strong
          // A sequence is weak by default only as the property of
          // assert/assume. Cover-property and restrict use strong
          // sequence semantics.
          : !assertion);
  bool outerStrong = temporalNegation ? !operandStrong : operandStrong;
  semantic::SVAssertionStrength outerStrength =
      outerStrong ? semantic::SVAssertionStrength::Strong
                  : semantic::SVAssertionStrength::Weak;
  if (!completionPassedOverride) {
    sim::mark<sim::metadata::StrongWeakMonitor>(function);
    sim::set<sim::metadata::EndOfSimulationStrength>(
        function, builder.getStringAttr(
                      semantic::stringifySVAssertionStrength(outerStrength)));
    if (temporalNegation)
      sim::set<sim::metadata::NegatedOperandEndOfSimulationStrength>(
          function,
          builder.getStringAttr(semantic::stringifySVAssertionStrength(
              operandStrong ? semantic::SVAssertionStrength::Strong
                            : semantic::SVAssertionStrength::Weak)));
  }

  // A one-cycle property has no incomplete attempt at end of simulation.
  // For longer traces each age bit denotes one distinct property attempt.
  // Branching alternatives may carry the same attempt in several state
  // words, so the final coordinator first unions those words and then emits
  // exactly one completion per live age, oldest-first.
  //
  // A successful cover-property attempt executes its pass action regardless
  // of whether separate operator-specific vacuity accounting classifies it
  // as vacuous. In particular, IEEE 16.14.8 classifies sequence properties
  // and explicit strong/weak sequence properties as nonvacuous.
  bool operandPassed = !operandStrong;
  bool completionPassed = completionPassedOverride.value_or(operandPassed);
  if (temporalNegation)
    completionPassed = !completionPassed;
  Value actionStateStorage;
  if (!actionStateStorages.empty()) {
    if (actionStateStorages.size() != 3)
      return function.emitError(
                 "captured assertion action state requires three class "
                 "bitsets"),
             failure();
    unsigned actionClass =
        completionPassed ? (completionPassedOverride ? 1u : 0u) : 2u;
    actionStateStorage = actionStateStorages[actionClass];
  }
  std::optional<ReportCallback> *selectedReport =
      completionPassed ? &passReport : &failReport;
  if ((pendingCount ||
       (horizon > firstLiveAge && !liveStateStorages.empty())) &&
      *selectedReport) {
    auto design = unit.designOp;
    if (!design)
      return function.emitError(
                 "strong/weak finalization requires a simulation design"),
             failure();

    auto [scopeID, parentHierarchy] = unit.getCodeUnit();

    ReportCallback &report = **selectedReport;
    StringRef spelling =
        completionPassedOverride
            ? (completionPassed ? "pass" : "fail")
            : semantic::stringifySVAssertionStrength(outerStrength);
    std::string suffix = identitySuffix.empty()
                             ? std::string{}
                             : (Twine(".") + identitySuffix).str();
    std::string reportSymbol =
        (function.getSymName() + ".$concurrent_eos_report." + Twine(nodeID) +
         "." + spelling + suffix)
            .str();
    std::string reportIdentity =
        (function.getSymName() + ".$concurrent_eos_report_identity." +
         Twine(nodeID) + "." + spelling + suffix)
            .str();
    uint64_t reportCodeUnitID = stableCodeUnitID(reportIdentity);
    std::string reportHierarchy =
        (Twine(parentHierarchy) + ".$concurrent_eos_report." + Twine(nodeID) +
         "." + spelling + suffix)
            .str();

    OpBuilder outlineBuilder = unit.getOutlineBuilder();
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, getSemanticLocation(endStrengthSource),
        reportCodeUnitID, scopeID, sim::EntryKind::Fork,
        outlineBuilder.getStringAttr(reportHierarchy),
        outlineBuilder.getStringAttr(
            "concurrent assertion end-of-simulation report"),
        outlineBuilder.getUnitAttr());
    Operation *clonedReport = report.function->clone();
    auto finalReport = cast<sim::SimFuncOp>(clonedReport);
    finalReport.setSymName(reportSymbol);
    finalReport->setAttr(
        "entry_kind",
        sim::EntryKindAttr::get(function.getContext(), sim::EntryKind::Fork));
    finalReport->setAttr("home_region",
                         sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Reactive));
    finalReport->setAttr(
        "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                                sim::ExecutionDomain::Design));
    finalReport->setAttr("code_unit_id",
                         outlineBuilder.getI64IntegerAttr(reportCodeUnitID));
    sim::set<sim::metadata::HierarchicalName>(
        finalReport, outlineBuilder.getStringAttr(reportHierarchy));
    sim::mark<sim::metadata::ConcurrentEosReport>(finalReport);
    outlineBuilder.insert(clonedReport);
    if (report.action)
      unit.recordThreadOrigin(finalReport, report.action);

    Value context = function.getBody().front().getArgument(0);
    SmallVector<Value> captures{context};
    DenseMap<Value, unsigned> captureIndices;
    captureIndices.try_emplace(context, 0);
    SmallVector<unsigned> stateCaptureIndices;
    stateCaptureIndices.reserve(liveStateStorages.size());
    for (Value storage : liveStateStorages) {
      auto [entry, inserted] =
          captureIndices.try_emplace(storage, captures.size());
      if (inserted)
        captures.push_back(storage);
      stateCaptureIndices.push_back(entry->second);
    }
    std::optional<unsigned> countCaptureIndex;
    if (pendingCount) {
      auto [entry, inserted] =
          captureIndices.try_emplace(pendingCount, captures.size());
      if (inserted)
        captures.push_back(pendingCount);
      countCaptureIndex = entry->second;
    }
    std::optional<unsigned> actionStateCaptureIndex;
    if (actionStateStorage) {
      auto [entry, inserted] =
          captureIndices.try_emplace(actionStateStorage, captures.size());
      if (inserted)
        captures.push_back(actionStateStorage);
      actionStateCaptureIndex = entry->second;
    }
    SmallVector<unsigned> reportCaptureIndices;
    reportCaptureIndices.reserve(report.captures.size());
    for (Value capture : report.captures) {
      auto [entry, inserted] =
          captureIndices.try_emplace(capture, captures.size());
      if (inserted)
        captures.push_back(capture);
      reportCaptureIndices.push_back(entry->second);
    }
    SmallVector<unsigned> disableCaptureIndices =
        captureDisableCondition([&](Value value) {
          auto [entry, inserted] =
              captureIndices.try_emplace(value, captures.size());
          if (inserted)
            captures.push_back(value);
          return entry->second;
        });
    SmallVector<Type> inputs;
    SmallVector<DictionaryAttr> argumentAttrs;
    for (auto [index, capture] : llvm::enumerate(captures)) {
      inputs.push_back(capture.getType());
      SmallVector<NamedAttribute> metadata;
      if (auto argument = dyn_cast<BlockArgument>(capture);
          argument && argument.getOwner() == &function.getBody().front()) {
        if (DictionaryAttr source =
                function.getArgAttrDict(argument.getArgNumber()))
          llvm::append_range(metadata, source);
      }
      if (metadata.empty())
        metadata.push_back(
            sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                  : sim::CaptureKind::Formal)));
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }

    std::string coordinatorSymbol =
        (function.getSymName() + ".$concurrent_eos." + Twine(nodeID) + "." +
         spelling + suffix)
            .str();
    std::string coordinatorIdentity =
        (function.getSymName() + ".$concurrent_eos_identity." + Twine(nodeID) +
         "." + spelling + suffix)
            .str();
    uint64_t coordinatorCodeUnitID = stableCodeUnitID(coordinatorIdentity);
    std::string coordinatorHierarchy =
        (Twine(parentHierarchy) + ".$concurrent_eos." + Twine(nodeID) + "." +
         spelling + suffix)
            .str();
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, getSemanticLocation(endStrengthSource),
        coordinatorCodeUnitID, scopeID, sim::EntryKind::Final,
        outlineBuilder.getStringAttr(coordinatorHierarchy),
        outlineBuilder.getStringAttr(
            "concurrent assertion end-of-simulation coordinator"),
        outlineBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attributes{
        sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
        outlineBuilder.getNamedAttr(
            "code_unit_id",
            outlineBuilder.getI64IntegerAttr(coordinatorCodeUnitID)),
        outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
        outlineBuilder.getNamedAttr(
            "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                     sim::EventRegion::Active)),
        outlineBuilder.getNamedAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          function.getContext(), sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            outlineBuilder.getStringAttr(coordinatorHierarchy)),
    };
    sim::SimFuncOp coordinator = sim::SimFuncOp::create(
        outlineBuilder, getSemanticLocation(endStrengthSource),
        coordinatorSymbol,
        FunctionType::get(function.getContext(), inputs, TypeRange{}),
        sim::EntryKind::Final, attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(coordinator,
                                     SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCoordinator>(
        coordinator, builder.getUnitAttr());
    if (completionPassedOverride) {
      sim::mark<sim::metadata::ConcurrentEosForcedCompletion>(coordinator);
      sim::mark<sim::metadata::ConcurrentEosVacuous>(coordinator);
    }
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        coordinator, builder.getUnitAttr());

    Block &entry = coordinator.getBody().front();
    Block *current = returnWhenDisabled(coordinator, disableCaptureIndices);
    OpBuilder coordinatorBuilder = OpBuilder::atBlockEnd(current);
    Value finalZero = arith::ConstantOp::create(
        coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
        coordinatorBuilder.getI64IntegerAttr(0));
    auto spawnReport = [&](OpBuilder &reportBuilder) {
      SmallVector<Value> reportOperands;
      reportOperands.reserve(reportCaptureIndices.size());
      for (auto [capture, index] :
           llvm::zip_equal(report.captures, reportCaptureIndices)) {
        Value argument = entry.getArgument(index);
        reportOperands.push_back(argument);
        if (capture == killEpochStorage)
          reportOperands.push_back(sim::SimRefLoadOp::create(
              reportBuilder, report.location, stateType, argument));
      }
      sim::SimSpawnOp::create(reportBuilder, report.location,
                              finalReport.getSymNameAttr(), reportOperands,
                              ArrayAttr{}, ArrayAttr{});
    };
    if (countCaptureIndex) {
      // The automaton classifies every pending attempt using the strong
      // and weak rules of IEEE 1800-2023 16.12.2 (LRM 28847–28852).
      Location at = getSemanticLocation(endStrengthSource);
      Value count =
          sim::SimRefLoadOp::create(coordinatorBuilder, at, stateType,
                                    entry.getArgument(*countCaptureIndex));
      Block *loop = new Block;
      BlockArgument remaining = loop->addArgument(stateType, at);
      Block *reportBlock = new Block;
      Block *done = new Block;
      coordinator.getBody().push_back(loop);
      coordinator.getBody().push_back(reportBlock);
      coordinator.getBody().push_back(done);
      cf::BranchOp::create(coordinatorBuilder, at, loop, ValueRange{count});

      coordinatorBuilder.setInsertionPointToEnd(loop);
      Value hasPending =
          arith::CmpIOp::create(coordinatorBuilder, at,
                                arith::CmpIPredicate::ne, remaining, finalZero);
      cf::CondBranchOp::create(coordinatorBuilder, at, hasPending, reportBlock,
                               ValueRange{}, done, ValueRange{});

      coordinatorBuilder.setInsertionPointToEnd(reportBlock);
      spawnReport(coordinatorBuilder);
      Value one =
          arith::ConstantOp::create(coordinatorBuilder, at, stateType,
                                    coordinatorBuilder.getI64IntegerAttr(1));
      Value next =
          arith::SubIOp::create(coordinatorBuilder, at, remaining, one);
      cf::BranchOp::create(coordinatorBuilder, at, loop, ValueRange{next});
      current = done;
    }
    Value live = finalZero;
    for (unsigned index : stateCaptureIndices) {
      Value alternative = sim::SimRefLoadOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
          entry.getArgument(index));
      live = arith::OrIOp::create(coordinatorBuilder,
                                  getSemanticLocation(endStrengthSource), live,
                                  alternative);
    }
    Value permittedActions;
    if (actionStateCaptureIndex) {
      permittedActions = sim::SimRefLoadOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
          entry.getArgument(*actionStateCaptureIndex));
      sim::mark<sim::metadata::ConcurrentAttemptActionStateLoad>(
          permittedActions.getDefiningOp());
    }
    for (uint64_t age = horizon; age-- > firstLiveAge;) {
      Block *reportBlock = new Block;
      Block *continuation = new Block;
      coordinator.getBody().push_back(reportBlock);
      coordinator.getBody().push_back(continuation);
      coordinatorBuilder.setInsertionPointToEnd(current);
      Value mask = arith::ConstantOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), stateType,
          coordinatorBuilder.getI64IntegerAttr(uint64_t{1} << age));
      Value present = arith::AndIOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), live,
          mask);
      Value active = arith::CmpIOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource),
          arith::CmpIPredicate::ne, present, finalZero);
      if (permittedActions) {
        Value permittedBits = arith::AndIOp::create(
            coordinatorBuilder, getSemanticLocation(endStrengthSource),
            permittedActions, mask);
        Value permitted = arith::CmpIOp::create(
            coordinatorBuilder, getSemanticLocation(endStrengthSource),
            arith::CmpIPredicate::ne, permittedBits, finalZero);
        active = arith::AndIOp::create(coordinatorBuilder,
                                       getSemanticLocation(endStrengthSource),
                                       active, permitted);
        sim::mark<sim::metadata::ConcurrentActionControl>(
            active.getDefiningOp());
      }
      cf::CondBranchOp::create(
          coordinatorBuilder, getSemanticLocation(endStrengthSource), active,
          reportBlock, ValueRange{}, continuation, ValueRange{});

      OpBuilder reportBuilder = OpBuilder::atBlockEnd(reportBlock);
      spawnReport(reportBuilder);
      cf::BranchOp::create(
          reportBuilder, getSemanticLocation(endStrengthSource), continuation);
      current = continuation;
    }
    OpBuilder returnBuilder = OpBuilder::atBlockEnd(current);
    sim::SimReturnOp::create(
        returnBuilder, getSemanticLocation(endStrengthSource), ValueRange{});

    sim::SimSpawnOp::create(builder, getSemanticLocation(endStrengthSource),
                            coordinator.getSymNameAttr(), captures, ArrayAttr{},
                            ArrayAttr{});
  }
  return success();
}

LogicalResult ConcurrentAssertionLowering::prepareStrengthAndAbort() {
  std::optional<bool> intrinsicOperandStrengthOverride;
  if (explicitConsequentEndStrong)
    intrinsicOperandStrengthOverride = explicitConsequentEndStrong;
  else if (temporalNegation && hasPersistentUnary)
    intrinsicOperandStrengthOverride = persistentUnary.eventually;
  else if (temporalNegation && hasPersistentUntil)
    intrinsicOperandStrengthOverride = persistentUntil.strong;
  else if (deterministicImplicationNeedsEOS &&
           sequence.intrinsicEndStrong.has_value())
    intrinsicOperandStrengthOverride = sequence.intrinsicEndStrong;
  else if (plainEndStrong)
    intrinsicOperandStrengthOverride = plainEndStrong;
  // Aggregate monitors own their live state and final dispatcher. Still run
  // the shared setup to record switched strength metadata, but make its
  // bounded-state age range empty so it cannot capture their placeholder
  // stateStorage value.
  std::optional<bool> pendingHandoff;
  if (!persistentStateOwner && !branchingSequence && !branchingAntecedent &&
      !branchingConsequent)
    pendingHandoff =
        decidePendingHandoff(intrinsicOperandStrengthOverride.value_or(
            !usesWeakSequenceCompletion()));
  size_t firstEndOfSimulationAge =
      persistentStateOwner                              ? sequence.ages.size()
      : implication && nonoverlapped && !pendingHandoff ? 0
                                                        : 1;
  if (!branchingSequence && !branchingAntecedent && !branchingConsequent &&
      failed(outlineEndOfSimulationReports(
          {stateStorage}, sequence.ages.size(), firstEndOfSimulationAge,
          intrinsicOperandStrengthOverride,
          /*completionPassedOverride=*/
          std::nullopt,
          /*identitySuffix=*/{}, attemptActionStateStorages)))
    return failure();
  if (pendingHandoff &&
      failed(outlineEndOfSimulationReports(
          {stateStorage}, /*horizon=*/1, /*firstLiveAge=*/0,
          /*operandStrongOverride=*/std::nullopt, pendingHandoff,
          /*identitySuffix=*/"handoff", attemptActionStateStorages)))
    return failure();
  if (localMonitor && implication && antecedentSequence.ages.size() > 1 &&
      failed(outlineEndOfSimulationReports(
          {stateStorage}, sequence.ages.size() + antecedentSequence.ages.size(),
          sequence.ages.size() + 1,
          /*operandStrongOverride=*/std::nullopt,
          /*completionPassedOverride=*/!followedBy,
          /*identitySuffix=*/"antecedent_no_match")))
    return failure();

  if (abort && !abort.getIsSynchronous() && !persistentStateOwner) {
    // Asynchronous aborts need a persistent observer in addition to the
    // clocked monitor. Its evaluator reads only the once-per-slot Preponed
    // plane and is invoked by the private snapshot event; the clocked path
    // below handles the attempt beginning on a clock where that sampled
    // condition is already true.
    Value context = function.getBody().front().getArgument(0);
    Value preponedEvent = createPreponedSnapshotEvent(
        builder, getSemanticLocation(abortCondition), context);
    FailureOr<Value> observer =
        unit.bindObserver(abortCondition, preponedEvent,
                          /*includeStaticDependencies=*/false);
    if (failed(observer))
      return emitError(getSemanticLocation(abortCondition))
                 << "asynchronous property abort expression has no observer; "
                    "its operands are not executable",
             failure();
    auto observerBinding = observer->getDefiningOp<sim::SimObserverBindOp>();
    if (!observerBinding)
      return emitError(getSemanticLocation(abortCondition))
                 << "asynchronous property abort expression has no observer "
                    "binding",
             failure();
    for (Value capture : observerBinding.getValues())
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        return emitError(getSemanticLocation(abortCondition))
                   << "asynchronous property abort cannot observe an "
                      "automatic variable",
               failure();

    auto design = unit.designOp;
    appendObserverRequest(function, concurrentAbortObserverRequestAttrName,
                          observerBinding.getEvaluatorAttr());
    if (!design || !stateStorage)
      return function.emitError(
                 "asynchronous property abort outlining requires a design "
                 "and monitor state"),
             failure();

    auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
    uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
    std::string symbol =
        (function.getSymName() + ".$concurrent_abort." + Twine(node)).str();
    std::string identity =
        (function.getSymName() + ".$concurrent_abort_observer." + Twine(node))
            .str();
    uint64_t codeUnitID = stableCodeUnitID(identity);
    auto [scopeID, parentHierarchy] = unit.getCodeUnit();
    std::string hierarchy =
        (Twine(parentHierarchy) + ".$concurrent_abort." + Twine(node)).str();

    bool accepted =
        abort.getAction() == semantic::SVAssertionAbortAction::Accept;
    bool reportedPassed = temporalNegationOutsideAbort ? !accepted : accepted;
    std::optional<ReportCallback> *selectedReport =
        reportedPassed ? &passReport : &failReport;

    SmallVector<Value> captures{context};
    unsigned observerCaptureBegin = captures.size();
    llvm::append_range(captures, observerBinding.getValues());
    unsigned stateStorageIndex = captures.size();
    captures.push_back(stateStorage);
    SmallVector<unsigned> selectedCaptureIndices;
    auto appendReportCaptures = [&](const std::optional<ReportCallback> &report,
                                    SmallVector<unsigned> &indices) {
      if (!report)
        return;
      for (Value capture : report->captures) {
        if (isa<sim::ContextType>(capture.getType())) {
          indices.push_back(0);
          continue;
        }
        indices.push_back(captures.size());
        captures.push_back(capture);
      }
    };
    appendReportCaptures(*selectedReport, selectedCaptureIndices);
    SmallVector<Type> inputs;
    SmallVector<DictionaryAttr> argumentAttrs;
    for (Value capture : captures) {
      inputs.push_back(capture.getType());
      SmallVector<NamedAttribute> metadata;
      if (auto argument = dyn_cast<BlockArgument>(capture);
          argument && argument.getOwner() == &function.getBody().front()) {
        if (DictionaryAttr source =
                function.getArgAttrDict(argument.getArgNumber()))
          llvm::append_range(metadata, source);
      }
      if (metadata.empty())
        metadata.push_back(
            sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                function.getContext(), sim::CaptureKind::Formal)));
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }

    OpBuilder outlineBuilder = unit.getOutlineBuilder();
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, getSemanticLocation(abort), codeUnitID, scopeID,
        sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
        outlineBuilder.getStringAttr("concurrent assertion abort observer"),
        outlineBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attributes{
        sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
        outlineBuilder.getNamedAttr(
            "code_unit_id", outlineBuilder.getI64IntegerAttr(codeUnitID)),
        outlineBuilder.getNamedAttr("internal", outlineBuilder.getUnitAttr()),
        outlineBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(function.getContext(),
                                      sim::EventRegion::Reactive)),
        outlineBuilder.getNamedAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          function.getContext(), sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            outlineBuilder.getStringAttr(hierarchy)),
    };
    sim::SimFuncOp actor = sim::SimFuncOp::create(
        outlineBuilder, getSemanticLocation(abort), symbol,
        FunctionType::get(function.getContext(), inputs, TypeRange{}),
        sim::EntryKind::Fork, attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbort>(
        actor, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        actor, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
        actor, builder.getUnitAttr());

    Block &entry = actor.getBody().front();
    Block *waitAbort = new Block;
    Block *abortLiveAttempts = new Block;
    actor.getBody().push_back(waitAbort);
    actor.getBody().push_back(abortLiveAttempts);
    OpBuilder entryBuilder = OpBuilder::atBlockEnd(&entry);
    cf::BranchOp::create(entryBuilder, getSemanticLocation(abort), waitAbort);

    OpBuilder waitBuilder = OpBuilder::atBlockEnd(waitAbort);
    SmallVector<Value> reboundValues;
    for (unsigned index = observerCaptureBegin; index != stateStorageIndex;
         ++index)
      reboundValues.push_back(entry.getArgument(index));
    auto reboundObserver = sim::SimObserverBindOp::create(
        waitBuilder, getSemanticLocation(abortCondition),
        observerBinding.getResult().getType(),
        observerBinding.getEvaluatorAttr(), reboundValues,
        observerBinding.getCaptureCountAttr());
    Value initialFalse = arith::ConstantOp::create(
        waitBuilder, getSemanticLocation(abortCondition),
        waitBuilder.getI1Type(), waitBuilder.getBoolAttr(false));
    SmallVector<Value> observed{reboundObserver.getResult(), initialFalse};
    auto abortWait = sim::SimSuspendObserveOp::create(
        waitBuilder, getSemanticLocation(abortCondition), observed, 0,
        ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
        ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(function.getContext(),
                                  sim::EventRegion::Reactive),
        abortLiveAttempts);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbortLevelTrue>(
        abortWait, builder.getUnitAttr());

    Block *currentBlock = abortLiveAttempts;
    Value liveState;
    {
      OpBuilder abortBuilder = OpBuilder::atBlockEnd(currentBlock);
      liveState = sim::SimRefLoadOp::create(
          abortBuilder, getSemanticLocation(abort), stateType,
          entry.getArgument(stateStorageIndex));
    }
    // Oldest attempts complete first. The abort result is vacuous; an outer
    // temporal negation flips its truth while preserving that classification.
    // Every resulting cover-property success still executes the pass action.
    if (*selectedReport) {
      for (uint64_t age = sequence.ages.size(); age-- > 1;) {
        Block *reportBlock = new Block;
        Block *continuation = new Block;
        actor.getBody().push_back(reportBlock);
        actor.getBody().push_back(continuation);
        OpBuilder currentBuilder = OpBuilder::atBlockEnd(currentBlock);
        Value mask = arith::ConstantOp::create(
            currentBuilder, getSemanticLocation(abort), stateType,
            currentBuilder.getI64IntegerAttr(uint64_t{1} << age));
        Value present = arith::AndIOp::create(
            currentBuilder, getSemanticLocation(abort), liveState, mask);
        Value active = arith::CmpIOp::create(
            currentBuilder, getSemanticLocation(abort),
            arith::CmpIPredicate::ne, present,
            arith::ConstantOp::create(currentBuilder,
                                      getSemanticLocation(abort), stateType,
                                      currentBuilder.getI64IntegerAttr(0)));
        cf::CondBranchOp::create(currentBuilder, getSemanticLocation(abort),
                                 active, reportBlock, ValueRange{},
                                 continuation, ValueRange{});
        OpBuilder reportBuilder = OpBuilder::atBlockEnd(reportBlock);
        SmallVector<Value> reportCaptures;
        for (auto [capture, index] : llvm::zip_equal(
                 (*selectedReport)->captures, selectedCaptureIndices)) {
          Value argument = entry.getArgument(index);
          reportCaptures.push_back(argument);
          if (capture == killEpochStorage)
            reportCaptures.push_back(sim::SimRefLoadOp::create(
                reportBuilder, (*selectedReport)->location, stateType,
                argument));
        }
        sim::SimSpawnOp::create(reportBuilder, (*selectedReport)->location,
                                (*selectedReport)->function.getSymNameAttr(),
                                reportCaptures, ArrayAttr{}, ArrayAttr{});
        cf::BranchOp::create(reportBuilder, getSemanticLocation(abort),
                             continuation);
        currentBlock = continuation;
      }
    }
    OpBuilder finishBuilder = OpBuilder::atBlockEnd(currentBlock);
    Value abortZero = arith::ConstantOp::create(
        finishBuilder, getSemanticLocation(abort), stateType,
        finishBuilder.getI64IntegerAttr(0));
    sim::SimRefStoreOp::create(finishBuilder, getSemanticLocation(abort),
                               abortZero, entry.getArgument(stateStorageIndex));
    cf::BranchOp::create(finishBuilder, getSemanticLocation(abort), waitAbort);

    sim::SimSpawnOp::create(builder, getSemanticLocation(abort),
                            actor.getSymNameAttr(), captures, ArrayAttr{},
                            ArrayAttr{});
  }
  return success();
}

} // namespace talos::simlowering
