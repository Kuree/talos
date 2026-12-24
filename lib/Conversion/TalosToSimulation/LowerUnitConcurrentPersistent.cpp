//===- LowerUnitConcurrentPersistent.cpp - Persistent assertion monitors --===//
//
// The monitors of the persistent forms: a delay sequence, a unary property, an
// until property and a repetition. Their attempts share aggregate token counts
// instead of one state per attempt.
//
//===----------------------------------------------------------------------===//

#include "ConcurrentAssertionLowering.h"

#include "LowerUnit.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"

#include <optional>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

LogicalResult ConcurrentAssertionLowering::lowerPersistentDelay() {
  sim::mark<sim::metadata::PersistentDelayMonitor>(function);
  sim::set<sim::metadata::PersistentDelayMinimum>(
      function, builder.getI64IntegerAttr(persistentDelay.minimum));
  sim::set<sim::metadata::PersistentDelayPrefixHorizon>(
      function, builder.getI64IntegerAttr(persistentDelay.prefix.ages.size()));
  sim::mark<sim::metadata::PersistentDelayAggregateTokens>(function);
  sim::set<sim::metadata::SvaTransitionNormalForm>(
      function, builder.getStringAttr("canonical-minimal"));
  if (implication) {
    sim::mark<sim::metadata::PersistentDelayImplication>(function);
    if (nonoverlapped)
      sim::mark<sim::metadata::PersistentDelayNonoverlapped>(function);
  }
  bool retainEveryCoverEndpoint = coverSequence && !firstMatch;
  if (retainEveryCoverEndpoint)
    sim::mark<sim::metadata::PersistentDelayAllMatches>(function);

  Value prefixStateStorage;
  if (persistentDelay.prefix.ages.size() > 1)
    prefixStateStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  Value warmupStorage;
  if (persistentDelay.minimum != 0)
    warmupStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  Value delayedActivationStorage;
  if (implication && nonoverlapped)
    delayedActivationStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  Value eligibleStorage = sim::SimRefAllocOp::create(
      builder, location, sim::RefType::get(function.getContext(), stateType),
      zero);

  SmallVector<Value> delayStateStorages;
  if (prefixStateStorage)
    delayStateStorages.push_back(prefixStateStorage);
  if (warmupStorage)
    delayStateStorages.push_back(warmupStorage);
  if (delayedActivationStorage)
    delayStateStorages.push_back(delayedActivationStorage);
  delayStateStorages.push_back(eligibleStorage);
  if (failed(outlineDisableObserver(delayStateStorages)))
    return failure();

  SmallVector<Value> abortCounts{eligibleStorage};
  SmallVector<Value> abortBitsets;
  if (prefixStateStorage)
    abortBitsets.push_back(prefixStateStorage);
  if (warmupStorage)
    abortBitsets.push_back(warmupStorage);
  if (delayedActivationStorage)
    abortBitsets.push_back(delayedActivationStorage);
  FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
      preparePersistentAbort(abortCounts, abortBitsets);
  if (failed(persistentAbort))
    return failure();

  bool weakCompletion = usesWeakSequenceCompletion();
  SmallVector<Value> endCounts;
  SmallVector<Value> endBitsets;
  std::optional<bool> pendingHandoff = decidePendingHandoff(!weakCompletion);
  // A sequence used by assert/assume is weak unless explicitly qualified;
  // other directives are strong. A successful cover-property completion
  // executes its pass action. Cover-sequence match accounting stays separate.
  if (!weakCompletion || !coverSequence) {
    endCounts.push_back(eligibleStorage);
    if (prefixStateStorage)
      endBitsets.push_back(prefixStateStorage);
    if (warmupStorage)
      endBitsets.push_back(warmupStorage);
    if (delayedActivationStorage && !pendingHandoff)
      endBitsets.push_back(delayedActivationStorage);
  }
  StringRef completionTag = weakCompletion ? "delay_weak" : "delay_strong";
  if (failed(outlineCountedEndOfSimulation(endCounts, endBitsets,
                                           weakCompletion, completionTag,
                                           sequenceCompletionSource)))
    return failure();
  if (pendingHandoff && failed(outlineCountedEndOfSimulation(
                            {}, {delayedActivationStorage}, *pendingHandoff,
                            "delay_handoff", sequenceCompletionSource)))
    return failure();

  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);

  if (failed(cancelDisabledSample(wait, delayStateStorages)))
    return failure();
  if (failed(cancelKilledSample(delayStateStorages)))
    return failure();

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  ensureAttemptEnabled(attemptEnabled);
  Value currentAttemptCount = countNewAttempt(attemptEnabled);
  if (failed(
          abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
    return failure();

  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  DenseMap<Operation *, Value> predicateCache;
  DenseMap<Attribute, Value> symbolicPredicateCache;
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = trueValue;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end())
        return found->second;
      Attribute referencedSymbol;
      if (isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(predicate))
        referencedSymbol = predicate->getAttr("referenced_symbol");
      if (referencedSymbol) {
        if (auto found = symbolicPredicateCache.find(referencedSymbol);
            found != symbolicPredicateCache.end()) {
          predicateCache[predicate] = found->second;
          return found->second;
        }
      }
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(truth))
        return failure();
      predicateCache[predicate] = *truth;
      if (referencedSymbol)
        symbolicPredicateCache[referencedSymbol] = *truth;
      return *truth;
    };
    for (Operation *predicate : age.predicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      result = arith::AndIOp::create(builder, location, result, *truth);
    }
    for (Operation *predicate : age.negatedPredicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value negated =
          arith::XOrIOp::create(builder, location, *truth, trueValue);
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };
  auto selectCount = [&](Value condition, Value count) {
    return arith::SelectOp::create(builder, location, condition, count, zero)
        .getResult();
  };
  auto addCount = [&](Value &target, Value count) {
    target = arith::AddIOp::create(builder, location, target, count);
  };

  Value prefixState =
      prefixStateStorage ? sim::SimRefLoadOp::create(
                               builder, location, stateType, prefixStateStorage)
                               .getResult()
                         : zero;
  Value nextPrefixState = zero;
  Value completedPrefix = zero;
  Value failedPrefix = zero;
  Value prefixActive = attemptEnabled ? attemptEnabled : trueValue;
  Value antecedentResultCount = zero;
  if (implication) {
    FailureOr<Value> antecedent = evaluateAge(antecedentSequence.ages.front());
    if (failed(antecedent))
      return failure();
    Value antecedentFails =
        arith::XOrIOp::create(builder, location, *antecedent, trueValue);
    Value activeAntecedent = gateNewAttempt(*antecedent, attemptEnabled);
    Value activeAntecedentFails =
        gateNewAttempt(antecedentFails, attemptEnabled);
    antecedentResultCount = selectCount(activeAntecedentFails, one);
    Value triggered = selectCount(activeAntecedent, one);
    if (delayedActivationStorage) {
      Value delayedActivation = sim::SimRefLoadOp::create(
          builder, location, stateType, delayedActivationStorage);
      prefixActive = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, delayedActivation, zero);
      sim::SimRefStoreOp::create(builder, location, triggered,
                                 delayedActivationStorage);
    } else {
      prefixActive = activeAntecedent;
    }
  }

  for (uint64_t age = 1; age < persistentDelay.prefix.ages.size(); ++age) {
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value present = arith::AndIOp::create(builder, location, prefixState, mask);
    Value active = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, present, zero);
    FailureOr<Value> matches = evaluateAge(persistentDelay.prefix.ages[age]);
    if (failed(matches))
      return failure();
    Value advances = arith::AndIOp::create(builder, location, active, *matches);
    Value notMatches =
        arith::XOrIOp::create(builder, location, *matches, trueValue);
    Value fails = arith::AndIOp::create(builder, location, active, notMatches);
    addCount(failedPrefix, selectCount(fails, one));
    if (age + 1 == persistentDelay.prefix.ages.size()) {
      addCount(completedPrefix, selectCount(advances, one));
    } else {
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      Value advanced = selectCount(advances, nextMask);
      nextPrefixState =
          arith::OrIOp::create(builder, location, nextPrefixState, advanced);
    }
  }

  FailureOr<Value> starts = evaluateAge(persistentDelay.prefix.ages.front());
  if (failed(starts))
    return failure();
  Value advances =
      arith::AndIOp::create(builder, location, *starts, prefixActive);
  Value failedStart = arith::AndIOp::create(
      builder, location,
      arith::XOrIOp::create(builder, location, *starts, trueValue),
      prefixActive);
  addCount(failedPrefix, selectCount(failedStart, one));
  if (persistentDelay.prefix.ages.size() == 1) {
    addCount(completedPrefix, selectCount(advances, one));
  } else {
    Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                builder.getI64IntegerAttr(2));
    Value started = selectCount(advances, firstMask);
    nextPrefixState =
        arith::OrIOp::create(builder, location, nextPrefixState, started);
    sim::SimRefStoreOp::create(builder, location, nextPrefixState,
                               prefixStateStorage);
  }

  Value matured = completedPrefix;
  if (warmupStorage) {
    Value warmup =
        sim::SimRefLoadOp::create(builder, location, stateType, warmupStorage);
    Value matureMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1}
                                  << (persistentDelay.minimum - 1)));
    Value matureBit =
        arith::AndIOp::create(builder, location, warmup, matureMask);
    Value isMature = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, matureBit, zero);
    matured = selectCount(isMature, one);
    Value shifted = arith::ShLIOp::create(builder, location, warmup, one);
    uint64_t queueMask = (uint64_t{1} << persistentDelay.minimum) - uint64_t{1};
    Value mask = arith::ConstantOp::create(
        builder, location, stateType, builder.getI64IntegerAttr(queueMask));
    Value retained = arith::AndIOp::create(builder, location, shifted, mask);
    Value entered = selectCount(arith::CmpIOp::create(builder, location,
                                                      arith::CmpIPredicate::ne,
                                                      completedPrefix, zero),
                                one);
    Value nextWarmup =
        arith::OrIOp::create(builder, location, retained, entered);
    sim::SimRefStoreOp::create(builder, location, nextWarmup, warmupStorage);
  }

  Value eligible =
      sim::SimRefLoadOp::create(builder, location, stateType, eligibleStorage);
  Value eligibleNow =
      arith::AddIOp::create(builder, location, eligible, matured);
  FailureOr<Value> terminal = evaluateAge(persistentDelay.terminal);
  if (failed(terminal))
    return failure();
  Value successCount = selectCount(*terminal, eligibleNow);
  Value nextEligible =
      retainEveryCoverEndpoint
          ? eligibleNow
          : arith::SelectOp::create(builder, location, *terminal, zero,
                                    eligibleNow)
                .getResult();
  sim::SimRefStoreOp::create(builder, location, nextEligible, eligibleStorage);
  scheduleCount(successCount, true);
  if (implication) {
    scheduleCount(failedPrefix, false);
    // A false followed-by antecedent is an operand failure. Under temporal
    // negation it becomes a vacuous outer success, whose cover pass action
    // still executes even though vacuity is accounted separately.
    if (shouldScheduleResult(!followedBy))
      scheduleCount(antecedentResultCount, !followedBy);
  } else {
    scheduleCount(failedPrefix, false);
  }
  cf::BranchOp::create(builder, location, wait);
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerPersistentUnary() {
  StringRef spelling =
      semantic::stringifySVAssertionUnaryOperator(persistentUnary.kind);
  sim::mark<sim::metadata::PersistentUnaryMonitor>(function);
  sim::set<sim::metadata::PersistentUnaryKind>(function,
                                               builder.getStringAttr(spelling));
  sim::set<sim::metadata::PersistentUnaryMinimum>(
      function, builder.getI64IntegerAttr(persistentUnary.minimum));
  sim::mark<sim::metadata::PersistentUnaryAggregateTokens>(function);
  sim::set<sim::metadata::SvaTransitionNormalForm>(
      function, builder.getStringAttr("canonical-minimal"));
  if (implication) {
    sim::mark<sim::metadata::PersistentUnaryImplication>(function);
    if (nonoverlapped)
      sim::mark<sim::metadata::PersistentUnaryNonoverlapped>(function);
  }

  Value eligibleStorage = sim::SimRefAllocOp::create(
      builder, location, sim::RefType::get(function.getContext(), stateType),
      zero);
  Value immatureStorage;
  if (persistentUnary.minimum != 0)
    immatureStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  Value handoffStorage;
  if (implication && nonoverlapped) {
    handoffStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
    sim::mark<sim::metadata::PersistentImplicationHandoff>(
        handoffStorage.getDefiningOp());
  }

  SmallVector<Value> unaryStateStorages{eligibleStorage};
  if (immatureStorage)
    unaryStateStorages.push_back(immatureStorage);
  if (handoffStorage)
    unaryStateStorages.push_back(handoffStorage);
  if (failed(outlineDisableObserver(unaryStateStorages)))
    return failure();
  SmallVector<Value> unaryBitsetStorages;
  if (immatureStorage)
    unaryBitsetStorages.push_back(immatureStorage);
  if (handoffStorage)
    unaryBitsetStorages.push_back(handoffStorage);
  FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
      preparePersistentAbort({eligibleStorage}, unaryBitsetStorages);
  if (failed(persistentAbort))
    return failure();

  SmallVector<Value> endCounts{eligibleStorage};
  SmallVector<Value> endBitsets;
  // An attempt younger than M remains vacuous through property negation,
  // but if the resulting cover property succeeds its pass action still
  // executes. Future counters retain the eligible/immature distinction.
  if (immatureStorage)
    endBitsets.push_back(immatureStorage);
  std::optional<bool> pendingHandoff =
      decidePendingHandoff(persistentUnary.eventually);
  if (handoffStorage && !pendingHandoff)
    endBitsets.push_back(handoffStorage);
  if (failed(outlineCountedEndOfSimulation(
          endCounts, endBitsets,
          /*passed=*/!persistentUnary.eventually, spelling, property)))
    return failure();
  if (pendingHandoff &&
      failed(outlineCountedEndOfSimulation(
          {}, {handoffStorage}, *pendingHandoff, "unary_handoff", property)))
    return failure();

  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);

  if (failed(cancelDisabledSample(wait, unaryStateStorages)))
    return failure();
  if (failed(cancelKilledSample(unaryStateStorages)))
    return failure();

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  DenseMap<Operation *, Value> predicateCache;
  DenseMap<Attribute, Value> symbolicPredicateCache;
  auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
    if (auto found = predicateCache.find(predicate);
        found != predicateCache.end())
      return found->second;
    Attribute referencedSymbol;
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp>(predicate))
      referencedSymbol = predicate->getAttr("referenced_symbol");
    // Direct references to the same static symbol observe one Preponed
    // snapshot, even when the antecedent and consequent own distinct AST
    // nodes. Share their assertion-truth conversion within this transition.
    if (referencedSymbol) {
      if (auto found = symbolicPredicateCache.find(referencedSymbol);
          found != symbolicPredicateCache.end()) {
        predicateCache[predicate] = found->second;
        return found->second;
      }
    }
    FailureOr<Value> value = unit.lowerExpression(predicate);
    if (failed(value))
      return failure();
    FailureOr<Value> result =
        unit.truthValue(*value, getSemanticLocation(predicate));
    if (failed(result))
      return failure();
    predicateCache[predicate] = *result;
    if (referencedSymbol)
      symbolicPredicateCache[referencedSymbol] = *result;
    return *result;
  };
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = trueValue;
    for (Operation *predicate : age.predicates) {
      FailureOr<Value> value = evaluatePredicate(predicate);
      if (failed(value))
        return failure();
      result = arith::AndIOp::create(builder, location, result, *value);
    }
    for (Operation *predicate : age.negatedPredicates) {
      FailureOr<Value> value = evaluatePredicate(predicate);
      if (failed(value))
        return failure();
      Value negated =
          arith::XOrIOp::create(builder, location, *value, trueValue);
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };
  FailureOr<Value> truth = evaluateAge(persistentUnary.operand);
  if (failed(truth))
    return failure();

  ensureAttemptEnabled(attemptEnabled);
  Value antecedentTruth;
  if (implication) {
    FailureOr<Value> antecedent = evaluateAge(antecedentSequence.ages.front());
    if (failed(antecedent))
      return failure();
    antecedentTruth = *antecedent;
  }
  Value currentAttemptCount = computePersistentAttemptCount(
      attemptEnabled, antecedentTruth, handoffStorage);
  if (failed(
          abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
    return failure();

  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  Value eligible =
      sim::SimRefLoadOp::create(builder, location, stateType, eligibleStorage);
  Value eligibleNow;
  if (!immatureStorage) {
    // The attempt beginning on this tick is immediately eligible.
    eligibleNow =
        arith::AddIOp::create(builder, location, eligible, currentAttemptCount);
  } else {
    // Preserve holes created while assertion checking is Off. A scalar
    // immature count is sufficient only when one attempt begins on every
    // clock; the age bitset keeps each enabled start's exact M-tick delay.
    Value immature = sim::SimRefLoadOp::create(builder, location, stateType,
                                               immatureStorage);
    Value matureMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1}
                                  << (persistentUnary.minimum - 1)));
    Value matureBit =
        arith::AndIOp::create(builder, location, immature, matureMask);
    Value isMature = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, matureBit, zero);
    Value matured =
        arith::SelectOp::create(builder, location, isMature, one, zero);
    Value shifted = arith::ShLIOp::create(builder, location, immature, one);
    uint64_t queueMask = (uint64_t{1} << persistentUnary.minimum) - uint64_t{1};
    Value retained = arith::AndIOp::create(
        builder, location, shifted,
        arith::ConstantOp::create(builder, location, stateType,
                                  builder.getI64IntegerAttr(queueMask)));
    Value nextImmature =
        arith::OrIOp::create(builder, location, retained, currentAttemptCount);
    sim::SimRefStoreOp::create(builder, location, nextImmature,
                               immatureStorage);
    eligibleNow = arith::AddIOp::create(builder, location, eligible, matured);
  }

  Value terminalCount;
  Value nextEligible;
  if (persistentUnary.eventually) {
    terminalCount =
        arith::SelectOp::create(builder, location, *truth, eligibleNow, zero);
    nextEligible =
        arith::SelectOp::create(builder, location, *truth, zero, eligibleNow);
  } else {
    terminalCount =
        arith::SelectOp::create(builder, location, *truth, zero, eligibleNow);
    nextEligible =
        arith::SelectOp::create(builder, location, *truth, eligibleNow, zero);
  }
  scheduleCount(terminalCount, persistentUnary.eventually);
  sim::SimRefStoreOp::create(builder, location, nextEligible, eligibleStorage);
  cf::BranchOp::create(builder, location, wait);
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerPersistentUntil() {
  sim::mark<sim::metadata::PersistentUntilMonitor>(function);
  sim::set<sim::metadata::PersistentUntilKind>(
      function,
      builder.getStringAttr(
          semantic::stringifySVAssertionBinaryOperator(persistentUntil.kind)));
  if (persistentUntil.inclusive)
    sim::mark<sim::metadata::PersistentUntilInclusive>(function);
  if (persistentUntil.strong)
    sim::mark<sim::metadata::PersistentUntilStrong>(function);
  sim::mark<sim::metadata::PersistentUntilAggregateTokens>(function);
  sim::set<sim::metadata::SvaTransitionNormalForm>(
      function, builder.getStringAttr("canonical-minimal"));
  if (implication) {
    sim::mark<sim::metadata::PersistentUntilImplication>(function);
    if (nonoverlapped)
      sim::mark<sim::metadata::PersistentUntilNonoverlapped>(function);
  }

  Value liveStorage = sim::SimRefAllocOp::create(
      builder, location, sim::RefType::get(function.getContext(), stateType),
      zero);
  SmallVector<Value> untilStateStorages{liveStorage};
  Value handoffStorage;
  if (implication && nonoverlapped) {
    handoffStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
    sim::mark<sim::metadata::PersistentImplicationHandoff>(
        handoffStorage.getDefiningOp());
    untilStateStorages.push_back(handoffStorage);
  }
  if (failed(outlineDisableObserver(untilStateStorages)))
    return failure();
  FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
      preparePersistentAbort({liveStorage},
                             handoffStorage ? ArrayRef<Value>{handoffStorage}
                                            : ArrayRef<Value>{});
  if (failed(persistentAbort))
    return failure();
  SmallVector<Value> endCounts;
  if (persistentUntil.strong || !coverSequence)
    endCounts.push_back(liveStorage);
  std::optional<bool> pendingHandoff =
      decidePendingHandoff(persistentUntil.strong);
  if (failed(outlineCountedEndOfSimulation(
          endCounts,
          handoffStorage && !pendingHandoff ? ArrayRef<Value>{handoffStorage}
                                            : ArrayRef<Value>{},
          /*passed=*/!persistentUntil.strong,
          persistentUntil.strong ? "until_strong" : "until_weak", property)))
    return failure();
  if (pendingHandoff &&
      failed(outlineCountedEndOfSimulation(
          {}, {handoffStorage}, *pendingHandoff, "until_handoff", property)))
    return failure();
  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);

  if (failed(cancelDisabledSample(wait, untilStateStorages)))
    return failure();
  if (failed(cancelKilledSample(untilStateStorages)))
    return failure();

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  DenseMap<Operation *, Value> predicateCache;
  DenseMap<Attribute, Value> symbolicPredicateCache;
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = trueValue;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end())
        return found->second;
      Attribute referencedSymbol;
      if (isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(predicate))
        referencedSymbol = predicate->getAttr("referenced_symbol");
      if (referencedSymbol) {
        if (auto found = symbolicPredicateCache.find(referencedSymbol);
            found != symbolicPredicateCache.end()) {
          predicateCache[predicate] = found->second;
          return found->second;
        }
      }
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(truth))
        return failure();
      predicateCache[predicate] = *truth;
      if (referencedSymbol)
        symbolicPredicateCache[referencedSymbol] = *truth;
      return *truth;
    };
    for (Operation *predicate : age.predicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      result = arith::AndIOp::create(builder, location, result, *truth);
    }
    for (Operation *predicate : age.negatedPredicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value negated =
          arith::XOrIOp::create(builder, location, *truth, trueValue);
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };
  auto negate = [&](Value value) {
    return arith::XOrIOp::create(builder, location, value, trueValue)
        .getResult();
  };

  ensureAttemptEnabled(attemptEnabled);
  Value antecedentTruth;
  if (implication) {
    FailureOr<Value> antecedent = evaluateAge(antecedentSequence.ages.front());
    if (failed(antecedent))
      return failure();
    antecedentTruth = *antecedent;
  }
  Value currentAttemptCount = computePersistentAttemptCount(
      attemptEnabled, antecedentTruth, handoffStorage);
  if (failed(
          abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
    return failure();

  FailureOr<Value> left = evaluateAge(persistentUntil.left);
  FailureOr<Value> right = evaluateAge(persistentUntil.right);
  if (failed(left) || failed(right))
    return failure();
  Value notLeft = negate(*left);
  Value notRight = negate(*right);
  Value succeeds;
  Value fails;
  Value continues;
  if (persistentUntil.inclusive) {
    // until_with requires the left property through and including the clock
    // on which the right property succeeds.
    succeeds = arith::AndIOp::create(builder, location, *left, *right);
    fails = notLeft;
    continues = arith::AndIOp::create(builder, location, *left, notRight);
  } else {
    // Plain until does not require the left property on the terminal clock.
    succeeds = *right;
    fails = arith::AndIOp::create(builder, location, notRight, notLeft);
    continues = arith::AndIOp::create(builder, location, notRight, *left);
  }

  Value live =
      sim::SimRefLoadOp::create(builder, location, stateType, liveStorage);
  Value attempts =
      arith::AddIOp::create(builder, location, live, currentAttemptCount);
  Value nextLive =
      arith::SelectOp::create(builder, location, continues, attempts, zero);
  sim::SimRefStoreOp::create(builder, location, nextLive, liveStorage);
  Value successCount =
      arith::SelectOp::create(builder, location, succeeds, attempts, zero);
  Value failureCount =
      arith::SelectOp::create(builder, location, fails, attempts, zero);
  scheduleCount(successCount, true);
  scheduleCount(failureCount, false);
  cf::BranchOp::create(builder, location, wait);
  return success();
}

FailureOr<Value> ConcurrentAssertionLowering::lowerKnownFalse(Value value,
                                                              Value truth,
                                                              Location at) {
  FailureOr<Value> scalar = unit.toPackedScalar(value, at);
  if (failed(scalar))
    return failure();
  if (auto logic = dyn_cast<sim::LogicType>((*scalar).getType())) {
    IntegerType bits = builder.getIntegerType(logic.getWidth());
    Value zeroLogic = sim::SimLogicConstantOp::create(
        builder, location, logic, builder.getIntegerAttr(bits, 0),
        builder.getIntegerAttr(bits, 0));
    return sim::SimLogicCompareOp::create(
               builder, location, builder.getI1Type(), sim::CompareKind::CaseEq,
               *scalar, zeroLogic)
        .getResult();
  }
  return arith::XOrIOp::create(
             builder, location, truth,
             arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                       builder.getBoolAttr(true)))
      .getResult();
}

LogicalResult ConcurrentAssertionLowering::lowerPersistentRepetition() {
  sim::mark<sim::metadata::PersistentRepetitionMonitor>(function);
  sim::set<sim::metadata::PersistentRepetitionKind>(
      function,
      builder.getStringAttr(semantic::stringifySVSequenceRepetitionKind(
          persistentRepetition.kind)));
  sim::set<sim::metadata::PersistentRepetitionMin>(
      function, builder.getI64IntegerAttr(persistentRepetition.minimum));
  if (persistentRepetition.unbounded)
    sim::mark<sim::metadata::PersistentRepetitionUnbounded>(function);
  else
    sim::set<sim::metadata::PersistentRepetitionMax>(
        function, builder.getI64IntegerAttr(persistentRepetition.maximum));
  sim::mark<sim::metadata::PersistentRepetitionDfa>(function);
  sim::set<sim::metadata::SvaTransitionNormalForm>(
      function, builder.getStringAttr("canonical-minimal"));
  // An implication must evaluate its consequent for every successful
  // antecedent match (IEEE 1800-2017 16.12.7).  In particular, a
  // nonconsecutive repetition can keep producing endpoints on later false
  // samples after its final occurrence.  Retain that live source just as a
  // plain cover sequence retains all of its observable matches.
  bool retainEveryRepetitionEndpoint =
      (coverSequence && !firstMatch) || persistentAntecedentImplication;
  if (retainEveryRepetitionEndpoint)
    sim::mark<sim::metadata::PersistentRepetitionAllMatches>(function);
  if (implication) {
    sim::mark<sim::metadata::PersistentRepetitionImplication>(function);
    if (persistentAntecedentImplication)
      sim::mark<sim::metadata::PersistentRepetitionAntecedent>(function);
    if (nonoverlapped)
      sim::mark<sim::metadata::PersistentRepetitionNonoverlapped>(function);
  }

  struct TokenState {
    uint64_t occurrences = 0;
    bool pending = false;
    Value storage;
  };
  SmallVector<TokenState> tokenStates;
  DenseMap<std::pair<uint64_t, uint8_t>, unsigned> tokenStateIndices;
  auto addTokenState = [&](uint64_t occurrences, bool pending) {
    unsigned index = tokenStates.size();
    tokenStateIndices.try_emplace(
        std::pair<uint64_t, uint8_t>{occurrences,
                                     static_cast<uint8_t>(pending)},
        index);
    tokenStates.push_back(
        {occurrences, pending,
         sim::SimRefAllocOp::create(
             builder, location,
             sim::RefType::get(function.getContext(), stateType), zero)});
  };
  if (persistentRepetition.unbounded && persistentRepetition.hasTerminal) {
    switch (persistentRepetition.kind) {
    case semantic::SVSequenceRepetitionKind::Consecutive:
      for (uint64_t count = 0; count < persistentRepetition.minimum; ++count)
        addTokenState(count, false);
      addTokenState(persistentRepetition.minimum, true);
      break;
    case semantic::SVSequenceRepetitionKind::GoTo:
      for (uint64_t count = 0; count < persistentRepetition.minimum; ++count)
        addTokenState(count, false);
      addTokenState(persistentRepetition.minimum, false);
      addTokenState(persistentRepetition.minimum, true);
      break;
    case semantic::SVSequenceRepetitionKind::Nonconsecutive:
      for (uint64_t count = 0; count <= persistentRepetition.minimum; ++count)
        addTokenState(count, false);
      break;
    }
  } else if (!persistentRepetition.hasTerminal) {
    uint64_t stateCount = persistentRepetition.minimum;
    // Property truth and first_match consume the first endpoint. Plain
    // cover sequence instead retains the counts needed to report every
    // later legal endpoint. Nonconsecutive repetition also needs its final
    // eligible count so strictly-false trailing clocks remain observable.
    if (retainEveryRepetitionEndpoint) {
      if (persistentRepetition.kind == semantic::SVSequenceRepetitionKind::GoTo)
        stateCount = persistentRepetition.unbounded
                         ? persistentRepetition.minimum
                         : persistentRepetition.maximum;
      else if (persistentRepetition.kind ==
               semantic::SVSequenceRepetitionKind::Nonconsecutive)
        stateCount =
            (persistentRepetition.unbounded ? persistentRepetition.minimum
                                            : persistentRepetition.maximum) +
            1;
    }
    for (uint64_t count = 0; count < stateCount; ++count)
      addTokenState(count, false);
  } else if (persistentRepetition.kind ==
             semantic::SVSequenceRepetitionKind::Nonconsecutive) {
    for (uint64_t count = 0; count <= persistentRepetition.maximum; ++count)
      addTokenState(count, false);
  } else {
    for (uint64_t count = 0; count < persistentRepetition.maximum; ++count)
      addTokenState(count, false);
    for (uint64_t count = persistentRepetition.minimum;
         count <= persistentRepetition.maximum; ++count)
      addTokenState(count, true);
  }
  sim::set<sim::metadata::PersistentRepetitionStates>(
      function, builder.getI64IntegerAttr(tokenStates.size()));
  auto findTokenState = [&](uint64_t occurrences, bool pending) {
    auto found =
        tokenStateIndices.find({occurrences, static_cast<uint8_t>(pending)});
    assert(found != tokenStateIndices.end() &&
           "persistent repetition DFA destination must exist");
    return found->second;
  };

  Value prefixStateStorage;
  if (persistentRepetition.entry.ages.size() > 1)
    prefixStateStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  Value handoffStorage;
  if (implication && nonoverlapped && !persistentAntecedentImplication) {
    handoffStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
    sim::mark<sim::metadata::PersistentImplicationHandoff>(
        handoffStorage.getDefiningOp());
  }
  SmallVector<Value> persistentAntecedentHandoffStorages;
  Value persistentAntecedentFinalHandoffStorage;
  if (persistentAntecedentImplication && nonoverlapped) {
    sim::set<sim::metadata::PersistentAntecedentHandoffStates>(
        function, builder.getI64IntegerAttr(tokenStates.size() + 1));
    persistentAntecedentHandoffStorages.reserve(tokenStates.size());
    for ([[maybe_unused]] const TokenState &state : tokenStates) {
      Value storage = sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), stateType), zero);
      sim::mark<sim::metadata::PersistentAntecedentHandoff>(
          storage.getDefiningOp());
      persistentAntecedentHandoffStorages.push_back(storage);
    }
    persistentAntecedentFinalHandoffStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
    sim::mark<sim::metadata::PersistentAntecedentFinalHandoff>(
        persistentAntecedentFinalHandoffStorage.getDefiningOp());
  }

  SmallVector<Value> repetitionStateStorages;
  for (const TokenState &state : tokenStates)
    repetitionStateStorages.push_back(state.storage);
  if (prefixStateStorage)
    repetitionStateStorages.push_back(prefixStateStorage);
  if (handoffStorage)
    repetitionStateStorages.push_back(handoffStorage);
  llvm::append_range(repetitionStateStorages,
                     persistentAntecedentHandoffStorages);
  if (persistentAntecedentFinalHandoffStorage)
    repetitionStateStorages.push_back(persistentAntecedentFinalHandoffStorage);
  if (failed(outlineDisableObserver(repetitionStateStorages)))
    return failure();

  SmallVector<Value> abortCounts;
  for (const TokenState &state : tokenStates)
    abortCounts.push_back(state.storage);
  SmallVector<Value> abortBitsets;
  if (prefixStateStorage)
    abortBitsets.push_back(prefixStateStorage);
  if (handoffStorage)
    abortBitsets.push_back(handoffStorage);
  llvm::append_range(abortCounts, persistentAntecedentHandoffStorages);
  if (persistentAntecedentFinalHandoffStorage)
    abortCounts.push_back(persistentAntecedentFinalHandoffStorage);
  FailureOr<std::optional<PersistentAbortPlan>> persistentAbort =
      preparePersistentAbort(abortCounts, abortBitsets);
  if (failed(persistentAbort))
    return failure();

  bool weakCompletion = usesWeakSequenceCompletion();
  SmallVector<Value> endCounts;
  SmallVector<Value> endBitsets;
  std::optional<bool> pendingHandoff;
  if (handoffStorage)
    pendingHandoff = decidePendingHandoff(!weakCompletion);
  if (!weakCompletion || !coverSequence) {
    for (const TokenState &state : tokenStates)
      endCounts.push_back(state.storage);
    if (prefixStateStorage)
      endBitsets.push_back(prefixStateStorage);
    if (handoffStorage && !pendingHandoff)
      endBitsets.push_back(handoffStorage);
    llvm::append_range(endCounts, persistentAntecedentHandoffStorages);
    if (persistentAntecedentFinalHandoffStorage)
      endCounts.push_back(persistentAntecedentFinalHandoffStorage);
  }
  StringRef completionTag =
      weakCompletion ? "repetition_weak" : "repetition_strong";
  // An antecedent that has not matched yet leaves no obligation, so its
  // attempts succeed, also those of a cover, whose sequences are strong
  // (IEEE 1800-2023 F.5.3.1).
  bool completionPasses = weakCompletion || persistentAntecedentImplication;
  if (failed(outlineCountedEndOfSimulation(endCounts, endBitsets,
                                           completionPasses, completionTag,
                                           sequenceCompletionSource)))
    return failure();
  if (pendingHandoff && failed(outlineCountedEndOfSimulation(
                            {}, {handoffStorage}, *pendingHandoff,
                            "repetition_handoff", sequenceCompletionSource)))
    return failure();

  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);

  if (failed(cancelDisabledSample(wait, repetitionStateStorages)))
    return failure();
  if (failed(cancelKilledSample(repetitionStateStorages)))
    return failure();

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  Value falseValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  DenseMap<Operation *, Value> predicateCache;
  DenseMap<Operation *, Value> predicateValueCache;
  DenseMap<Attribute, Value> symbolicPredicateCache;
  DenseMap<Attribute, Value> symbolicPredicateValueCache;
  auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
    if (auto found = predicateCache.find(predicate);
        found != predicateCache.end())
      return found->second;
    Attribute referencedSymbol;
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp>(predicate))
      referencedSymbol = predicate->getAttr("referenced_symbol");
    if (referencedSymbol) {
      if (auto found = symbolicPredicateCache.find(referencedSymbol);
          found != symbolicPredicateCache.end()) {
        predicateCache[predicate] = found->second;
        predicateValueCache[predicate] =
            symbolicPredicateValueCache.lookup(referencedSymbol);
        return found->second;
      }
    }
    FailureOr<Value> value = unit.lowerExpression(predicate);
    if (failed(value))
      return failure();
    FailureOr<Value> truth =
        unit.truthValue(*value, getSemanticLocation(predicate));
    if (failed(truth))
      return failure();
    predicateCache[predicate] = *truth;
    predicateValueCache[predicate] = *value;
    if (referencedSymbol) {
      symbolicPredicateCache[referencedSymbol] = *truth;
      symbolicPredicateValueCache[referencedSymbol] = *value;
    }
    return *truth;
  };
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = trueValue;
    for (Operation *predicate : age.predicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      result = arith::AndIOp::create(builder, location, result, *truth);
    }
    for (Operation *predicate : age.negatedPredicates) {
      FailureOr<Value> truth = evaluatePredicate(predicate);
      if (failed(truth))
        return failure();
      Value negated =
          arith::XOrIOp::create(builder, location, *truth, trueValue);
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };
  auto negate = [&](Value value) {
    return arith::XOrIOp::create(builder, location, value, trueValue)
        .getResult();
  };
  auto evaluateStrictFalse =
      [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    assert(age.predicates.size() + age.negatedPredicates.size() == 1 &&
           "persistent repetition term must be one Boolean literal");
    if (!age.negatedPredicates.empty())
      return evaluatePredicate(age.negatedPredicates.front());

    Operation *predicate = age.predicates.front();
    FailureOr<Value> truth = evaluatePredicate(predicate);
    if (failed(truth))
      return failure();
    return lowerKnownFalse(predicateValueCache.lookup(predicate), *truth,
                           getSemanticLocation(predicate));
  };
  auto selectCount = [&](Value condition, Value count) {
    return arith::SelectOp::create(builder, location, condition, count, zero)
        .getResult();
  };
  auto addCount = [&](Value &target, Value count) {
    target = arith::AddIOp::create(builder, location, target, count);
  };

  ensureAttemptEnabled(attemptEnabled);
  Value antecedentTruth;
  if (implication && !persistentAntecedentImplication) {
    FailureOr<Value> antecedent = evaluateAge(antecedentSequence.ages.front());
    if (failed(antecedent))
      return failure();
    antecedentTruth = *antecedent;
  }
  Value currentAttemptCount = computePersistentAttemptCount(
      attemptEnabled, antecedentTruth,
      persistentAntecedentImplication ? Value{} : handoffStorage);
  if (failed(
          abortPersistentSample(wait, *persistentAbort, currentAttemptCount)))
    return failure();
  Value currentAttemptActive = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, currentAttemptCount, zero);

  Value prefixState =
      prefixStateStorage ? sim::SimRefLoadOp::create(
                               builder, location, stateType, prefixStateStorage)
                               .getResult()
                         : zero;
  Value nextPrefixState = zero;
  Value entryCount = zero;
  Value failureCount = zero;
  for (uint64_t age = 1; age < persistentRepetition.entry.ages.size(); ++age) {
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value activeBits =
        arith::AndIOp::create(builder, location, prefixState, mask);
    Value active = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, activeBits, zero);
    FailureOr<Value> matches =
        evaluateAge(persistentRepetition.entry.ages[age]);
    if (failed(matches))
      return failure();
    Value advances = arith::AndIOp::create(builder, location, active, *matches);
    Value fails =
        arith::AndIOp::create(builder, location, active, negate(*matches));
    addCount(failureCount, selectCount(fails, one));
    if (age + 1 == persistentRepetition.entry.ages.size()) {
      addCount(entryCount, selectCount(advances, one));
    } else {
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      nextPrefixState = arith::OrIOp::create(
          builder, location, nextPrefixState,
          arith::SelectOp::create(builder, location, advances, nextMask, zero));
    }
  }
  FailureOr<Value> starts =
      evaluateAge(persistentRepetition.entry.ages.front());
  if (failed(starts))
    return failure();
  Value activeStart =
      arith::AndIOp::create(builder, location, *starts, currentAttemptActive);
  Value failedStart = arith::AndIOp::create(builder, location, negate(*starts),
                                            currentAttemptActive);
  addCount(failureCount, selectCount(failedStart, one));
  if (persistentRepetition.entry.ages.size() == 1) {
    addCount(entryCount, selectCount(activeStart, one));
  } else {
    Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                               builder.getI64IntegerAttr(2));
    nextPrefixState = arith::OrIOp::create(
        builder, location, nextPrefixState,
        arith::SelectOp::create(builder, location, activeStart, nextMask,
                                zero));
  }
  if (prefixStateStorage)
    sim::SimRefStoreOp::create(builder, location, nextPrefixState,
                               prefixStateStorage);

  SmallVector<Value> amounts;
  SmallVector<Value> nextAmounts(tokenStates.size(), zero);
  amounts.reserve(tokenStates.size());
  for (const TokenState &state : tokenStates)
    amounts.push_back(
        sim::SimRefLoadOp::create(builder, location, stateType, state.storage));
  bool entryPending = persistentRepetition.minimum == 0 &&
                      persistentRepetition.hasTerminal &&
                      persistentRepetition.kind !=
                          semantic::SVSequenceRepetitionKind::Nonconsecutive;
  addCount(amounts[findTokenState(0, entryPending)], entryCount);

  FailureOr<Value> repeated = evaluateAge(persistentRepetition.term);
  if (failed(repeated))
    return failure();
  Value notRepeated = negate(*repeated);
  Value repeatedUnknown = falseValue;
  if (persistentRepetition.kind !=
      semantic::SVSequenceRepetitionKind::Consecutive) {
    // The derived goto/nonconsecutive gap is !term[*0:$]. Unlike ordinary
    // sequence non-match, X/Z does not satisfy that logical negation: only
    // a known zero may wait, while an unknown value kills the trace.
    FailureOr<Value> strictFalse =
        evaluateStrictFalse(persistentRepetition.term);
    if (failed(strictFalse))
      return failure();
    notRepeated = *strictFalse;
    Value repeatedKnown =
        arith::OrIOp::create(builder, location, *repeated, notRepeated);
    repeatedUnknown = negate(repeatedKnown);
  }
  Value terminal = trueValue;
  Value notTerminal = falseValue;
  if (persistentRepetition.hasTerminal) {
    FailureOr<Value> evaluated = evaluateAge(persistentRepetition.terminal);
    if (failed(evaluated))
      return failure();
    terminal = *evaluated;
    notTerminal = negate(terminal);
  }

  Value successCount = zero;
  Value implicationFailureCount = zero;
  Value persistentConsequentTruth;
  Value persistentConsequentFailure;
  if (persistentAntecedentImplication) {
    FailureOr<Value> consequent = evaluateAge(persistentAntecedentConsequent);
    if (failed(consequent))
      return failure();
    persistentConsequentTruth = *consequent;
    persistentConsequentFailure = negate(*consequent);
  }
  auto route = [&](unsigned destination, Value amount, Value condition) {
    addCount(nextAmounts[destination], selectCount(condition, amount));
  };
  auto succeed = [&](Value amount, Value condition) {
    addCount(successCount, selectCount(condition, amount));
  };
  auto fail = [&](Value amount, Value condition) {
    addCount(failureCount, selectCount(condition, amount));
  };

  SmallVector<Value> nextPersistentAntecedentHandoffs(
      persistentAntecedentHandoffStorages.size(), zero);
  Value nextPersistentAntecedentFinalHandoff = zero;
  if (persistentAntecedentImplication && nonoverlapped) {
    for (auto [index, storage] :
         llvm::enumerate(persistentAntecedentHandoffStorages)) {
      Value pending =
          sim::SimRefLoadOp::create(builder, location, stateType, storage);
      addCount(implicationFailureCount,
               selectCount(persistentConsequentFailure, pending));
      addCount(amounts[index], selectCount(persistentConsequentTruth, pending));
    }
    Value pendingFinal = sim::SimRefLoadOp::create(
        builder, location, stateType, persistentAntecedentFinalHandoffStorage);
    addCount(implicationFailureCount,
             selectCount(persistentConsequentFailure, pendingFinal));
    addCount(successCount,
             selectCount(persistentConsequentTruth, pendingFinal));
  }
  auto routePersistentAntecedentEndpoint = [&](unsigned destination,
                                               Value amount, Value condition) {
    if (nonoverlapped) {
      addCount(nextPersistentAntecedentHandoffs[destination],
               selectCount(condition, amount));
      return;
    }
    Value passed = arith::AndIOp::create(builder, location, condition,
                                         persistentConsequentTruth);
    Value failed = arith::AndIOp::create(builder, location, condition,
                                         persistentConsequentFailure);
    route(destination, amount, passed);
    addCount(implicationFailureCount, selectCount(failed, amount));
  };
  auto finishPersistentAntecedentEndpoint = [&](Value amount, Value condition) {
    if (nonoverlapped) {
      addCount(nextPersistentAntecedentFinalHandoff,
               selectCount(condition, amount));
      return;
    }
    Value passed = arith::AndIOp::create(builder, location, condition,
                                         persistentConsequentTruth);
    Value failed = arith::AndIOp::create(builder, location, condition,
                                         persistentConsequentFailure);
    succeed(amount, passed);
    addCount(implicationFailureCount, selectCount(failed, amount));
  };

  for (auto [index, state] : llvm::enumerate(tokenStates)) {
    Value amount = amounts[index];
    if (!persistentRepetition.hasTerminal) {
      if (persistentAntecedentImplication) {
        if (persistentRepetition.kind ==
            semantic::SVSequenceRepetitionKind::GoTo) {
          uint64_t nextCount = state.occurrences + 1;
          bool endpoint = nextCount >= persistentRepetition.minimum;
          if (persistentRepetition.unbounded)
            nextCount = std::min(nextCount, persistentRepetition.minimum - 1);
          bool continues = persistentRepetition.unbounded ||
                           nextCount < persistentRepetition.maximum;
          if (endpoint) {
            if (continues)
              routePersistentAntecedentEndpoint(
                  findTokenState(nextCount, false), amount, *repeated);
            else
              finishPersistentAntecedentEndpoint(amount, *repeated);
          } else {
            route(findTokenState(nextCount, false), amount, *repeated);
          }
          route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
          continue;
        }

        // A nonconsecutive endpoint is produced by the occurrence that
        // reaches the admitted range and by every later strictly-false
        // sample.  A failed consequent consumes that assertion attempt;
        // only a successful endpoint may remain eligible for a later match.
        bool atMaximum = !persistentRepetition.unbounded &&
                         state.occurrences == persistentRepetition.maximum;
        if (atMaximum) {
          fail(amount, *repeated);
        } else {
          uint64_t nextCount = state.occurrences + 1;
          if (persistentRepetition.unbounded)
            nextCount = std::min(nextCount, persistentRepetition.minimum);
          if (nextCount >= persistentRepetition.minimum)
            routePersistentAntecedentEndpoint(findTokenState(nextCount, false),
                                              amount, *repeated);
          else
            route(findTokenState(nextCount, false), amount, *repeated);
        }
        if (state.occurrences >= persistentRepetition.minimum)
          routePersistentAntecedentEndpoint(index, amount, notRepeated);
        else
          route(index, amount, notRepeated);
        fail(amount, repeatedUnknown);
        continue;
      }
      if (retainEveryRepetitionEndpoint &&
          persistentRepetition.kind !=
              semantic::SVSequenceRepetitionKind::Consecutive) {
        // Goto endpoints occur only on the repeated term. A finite upper
        // bound therefore consumes the source at its last endpoint; an
        // unbounded range saturates the state immediately before it.
        if (persistentRepetition.kind ==
            semantic::SVSequenceRepetitionKind::GoTo) {
          uint64_t nextCount = state.occurrences + 1;
          if (nextCount >= persistentRepetition.minimum)
            succeed(amount, *repeated);
          if (persistentRepetition.unbounded)
            nextCount = std::min(nextCount, persistentRepetition.minimum - 1);
          if (persistentRepetition.unbounded ||
              nextCount < persistentRepetition.maximum)
            route(findTokenState(nextCount, false), amount, *repeated);
          route(index, amount, notRepeated);
          fail(amount, repeatedUnknown);
          continue;
        }

        // Nonconsecutive repetition may also end on any strictly-false
        // trailing clock. Preserve that eligible count, but let a true
        // operand beyond a finite maximum terminate the source.
        bool atMaximum = !persistentRepetition.unbounded &&
                         state.occurrences == persistentRepetition.maximum;
        if (atMaximum)
          fail(amount, *repeated);
        else {
          uint64_t nextCount = state.occurrences + 1;
          if (persistentRepetition.unbounded)
            nextCount = std::min(nextCount, persistentRepetition.minimum);
          if (nextCount >= persistentRepetition.minimum)
            succeed(amount, *repeated);
          route(findTokenState(nextCount, false), amount, *repeated);
        }
        if (state.occurrences >= persistentRepetition.minimum)
          succeed(amount, notRepeated);
        route(index, amount, notRepeated);
        fail(amount, repeatedUnknown);
        continue;
      }
      if (state.occurrences + 1 >= persistentRepetition.minimum) {
        succeed(amount, *repeated);
        if (retainEveryRepetitionEndpoint)
          route(index, amount, *repeated);
      } else {
        route(findTokenState(state.occurrences + 1, false), amount, *repeated);
      }
      if (persistentRepetition.kind ==
          semantic::SVSequenceRepetitionKind::Consecutive)
        fail(amount, notRepeated);
      else {
        route(index, amount, notRepeated);
        fail(amount, repeatedUnknown);
      }
      continue;
    }

    if (persistentRepetition.unbounded) {
      switch (persistentRepetition.kind) {
      case semantic::SVSequenceRepetitionKind::Consecutive: {
        if (!state.pending) {
          uint64_t nextCount = state.occurrences + 1;
          route(findTokenState(nextCount,
                               nextCount >= persistentRepetition.minimum),
                amount, *repeated);
          fail(amount, notRepeated);
          break;
        }
        succeed(amount, terminal);
        Value remaining =
            retainEveryRepetitionEndpoint ? trueValue : notTerminal;
        Value continues =
            arith::AndIOp::create(builder, location, remaining, *repeated);
        Value stops =
            arith::AndIOp::create(builder, location, remaining, notRepeated);
        route(index, amount, continues);
        fail(amount, stops);
        break;
      }
      case semantic::SVSequenceRepetitionKind::GoTo: {
        if (state.pending) {
          succeed(amount, terminal);
          Value remaining =
              retainEveryRepetitionEndpoint ? trueValue : notTerminal;
          Value consumes =
              arith::AndIOp::create(builder, location, remaining, *repeated);
          Value waits =
              arith::AndIOp::create(builder, location, remaining, notRepeated);
          Value unknown = arith::AndIOp::create(builder, location, remaining,
                                                repeatedUnknown);
          route(index, amount, consumes);
          route(findTokenState(persistentRepetition.minimum, false), amount,
                waits);
          fail(amount, unknown);
          break;
        }
        uint64_t nextCount =
            std::min(state.occurrences + 1, persistentRepetition.minimum);
        route(findTokenState(nextCount,
                             nextCount >= persistentRepetition.minimum),
              amount, *repeated);
        route(index, amount, notRepeated);
        fail(amount, repeatedUnknown);
        break;
      }
      case semantic::SVSequenceRepetitionKind::Nonconsecutive: {
        if (state.occurrences >= persistentRepetition.minimum) {
          succeed(amount, terminal);
          Value remaining =
              retainEveryRepetitionEndpoint ? trueValue : notTerminal;
          Value remainsKnown = arith::AndIOp::create(
              builder, location, remaining,
              arith::OrIOp::create(builder, location, *repeated, notRepeated));
          Value unknown = arith::AndIOp::create(builder, location, remaining,
                                                repeatedUnknown);
          route(index, amount, remainsKnown);
          fail(amount, unknown);
          break;
        }
        route(findTokenState(state.occurrences + 1, false), amount, *repeated);
        route(index, amount, notRepeated);
        fail(amount, repeatedUnknown);
        break;
      }
      }
      continue;
    }

    if (persistentRepetition.kind ==
        semantic::SVSequenceRepetitionKind::Nonconsecutive) {
      Value remaining = trueValue;
      if (state.occurrences >= persistentRepetition.minimum) {
        succeed(amount, terminal);
        if (!retainEveryRepetitionEndpoint)
          remaining = notTerminal;
      }
      Value consumes =
          arith::AndIOp::create(builder, location, remaining, *repeated);
      Value waits =
          arith::AndIOp::create(builder, location, remaining, notRepeated);
      Value unknown =
          arith::AndIOp::create(builder, location, remaining, repeatedUnknown);
      if (state.occurrences == persistentRepetition.maximum)
        fail(amount, consumes);
      else
        route(findTokenState(state.occurrences + 1, false), amount, consumes);
      route(index, amount, waits);
      fail(amount, unknown);
      continue;
    }

    if (!state.pending) {
      uint64_t nextCount = state.occurrences + 1;
      bool nextPending = nextCount >= persistentRepetition.minimum;
      route(findTokenState(nextCount, nextPending), amount, *repeated);
      route(index, amount, notRepeated);
      fail(amount, repeatedUnknown);
      continue;
    }

    succeed(amount, terminal);
    if (state.occurrences == persistentRepetition.maximum) {
      fail(amount, notTerminal);
      continue;
    }
    Value remaining = retainEveryRepetitionEndpoint ? trueValue : notTerminal;
    Value consumes =
        arith::AndIOp::create(builder, location, remaining, *repeated);
    Value waits =
        arith::AndIOp::create(builder, location, remaining, notRepeated);
    Value unknown =
        arith::AndIOp::create(builder, location, remaining, repeatedUnknown);
    route(findTokenState(state.occurrences + 1, true), amount, consumes);
    route(findTokenState(state.occurrences, false), amount, waits);
    fail(amount, unknown);
  }

  for (auto [state, nextAmount] : llvm::zip_equal(tokenStates, nextAmounts))
    sim::SimRefStoreOp::create(builder, location, nextAmount, state.storage);
  for (auto [storage, nextAmount] :
       llvm::zip_equal(persistentAntecedentHandoffStorages,
                       nextPersistentAntecedentHandoffs))
    sim::SimRefStoreOp::create(builder, location, nextAmount, storage);
  if (persistentAntecedentFinalHandoffStorage)
    sim::SimRefStoreOp::create(builder, location,
                               nextPersistentAntecedentFinalHandoff,
                               persistentAntecedentFinalHandoffStorage);

  if (persistentAntecedentImplication) {
    scheduleCount(successCount, true);
    scheduleCount(failureCount, true);
    scheduleCount(implicationFailureCount, false);
  } else {
    scheduleCount(successCount, true);
    scheduleCount(failureCount, false);
  }
  cf::BranchOp::create(builder, location, wait);
  return success();
}

} // namespace talos::simlowering
