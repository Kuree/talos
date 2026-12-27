//===- LowerUnitConcurrentMonitors.cpp - Concurrent assertion monitors ----===//
//
// The other monitors: sequences with delay windows, properties the automaton
// executes, multiclocked attempts, monitors with local variables, and the
// single-clock monitor.
//
//===----------------------------------------------------------------------===//

#include "ConcurrentAssertionLowering.h"

#include "LowerUnit.h"
#include "PropertyAutomaton.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"

#include <map>
#include <optional>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

LogicalResult ConcurrentAssertionLowering::lowerWindowSequence() {
  if (!endStrengthSource)
    endStrengthSource = property;
  if (failed(outlineEndOfSimulationReports({windowLive},
                                           windowSequence->horizon, 0,
                                           !usesWeakSequenceCompletion())))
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
  Value enabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(enabled);
  if (failed(cancelDisabledSample(wait, fixedStateStorages)) ||
      failed(cancelKilledSample(fixedStateStorages)))
    return failure();
  ensureAttemptEnabled(enabled);
  llvm::SaveAndRestore<bool> sampled(sampleAssertionValues, true);
  llvm::SaveAndRestore<Operation *> sampledClock(activeSampledClock, clock);

  Value one = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(1));
  Value all = arith::ConstantOp::create(builder, location, stateType,
                                        builder.getI64IntegerAttr(-1));
  auto load = [&](Value ref) -> Value {
    return sim::SimRefLoadOp::create(builder, location, stateType, ref);
  };
  auto store = [&](Value value, Value ref) {
    sim::SimRefStoreOp::create(builder, location, value, ref);
  };
  auto shifted = [&](Value value) -> Value {
    return arith::ShLIOp::create(builder, location, value, one);
  };
  auto either = [&](Value lhs, Value rhs) -> Value {
    return arith::OrIOp::create(builder, location, lhs, rhs);
  };
  auto both = [&](Value lhs, Value rhs) -> Value {
    return arith::AndIOp::create(builder, location, lhs, rhs);
  };
  auto complement = [&](Value value) -> Value {
    return arith::XOrIOp::create(builder, location, value, all);
  };

  Value now = countNewAttempt(enabled);
  Value live = either(shifted(load(windowLive)), now);
  Value possibleLater = zero;
  Value prefix = now;
  // IEEE 1800-2023 16.9.2 (LRM 26022–26027) allows any endpoint in a
  // delay window. Each cell tracks which source ages reached a prefix.
  // A bit is retained while any path could still reach another term.
  for (auto [index, term] : llvm::enumerate(windowSequence->terms)) {
    Value candidates = term.minDelay == 0 ? prefix : zero;
    ArrayRef<Value> history = windowHistories[index];
    for (unsigned delay = term.maxDelay; delay != 0; --delay) {
      Value earlier = shifted(load(history[delay - 1]));
      if (delay >= term.minDelay)
        candidates = either(candidates, earlier);
      if (delay < term.maxDelay) {
        possibleLater = either(possibleLater, earlier);
        store(earlier, history[delay]);
      }
    }
    if (!history.empty()) {
      possibleLater = either(possibleLater, prefix);
      store(prefix, history.front());
    }
    FailureOr<Value> value = unit.lowerExpression(term.predicate);
    if (failed(value))
      return failure();
    FailureOr<Value> matches =
        unit.truthValue(*value, getSemanticLocation(term.predicate));
    if (failed(matches))
      return failure();
    prefix =
        arith::SelectOp::create(builder, location, *matches, candidates, zero);
  }
  Value successes = both(live, prefix);
  Value incomplete = both(live, complement(successes));
  Value failures = both(incomplete, complement(possibleLater));
  store(both(incomplete, possibleLater), windowLive);
  // Cover property records one success for each attempt (LRM 31246–31252),
  // even when many choices of delays reach the last term.
  auto report = [&](Value ages, bool passed) {
    if (!shouldScheduleResult(passed))
      return;
    for (unsigned age = windowSequence->horizon; age-- != 0;) {
      Value bit = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value hasResult = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, both(ages, bit), zero);
      Block *matched = unit.addBlock();
      Block *next = unit.addBlock();
      cf::CondBranchOp::create(builder, location, hasResult, matched,
                               ValueRange{}, next, ValueRange{});
      unit.setCurrent(matched);
      scheduleResult(passed);
      unit.emitBranch(next);
      unit.setCurrent(next);
    }
  };
  report(successes, true);
  report(failures, false);
  unit.emitBranch(wait);
  return success();
}

Value ConcurrentAssertionLowering::getAutomatonLane(OpBuilder &atBuilder,
                                                    Location at, Value counter,
                                                    int outcome) const {
  if (!actionControlled)
    return counter;
  unsigned lane = outcome == PropertyAutomaton::kPass          ? 0
                  : outcome == PropertyAutomaton::kVacuousPass ? 1
                                                               : 2;
  Type type = counter.getType();
  Value shifted = arith::ShRUIOp::create(
      atBuilder, at, counter,
      arith::ConstantOp::create(
          atBuilder, at, type,
          atBuilder.getIntegerAttr(type, lane * automatonLaneBits)));
  Value low = type == stateType
                  ? shifted
                  : arith::TruncIOp::create(atBuilder, at, stateType, shifted);
  return arith::AndIOp::create(
      atBuilder, at, low,
      arith::ConstantOp::create(
          atBuilder, at, stateType,
          atBuilder.getI64IntegerAttr((int64_t{1} << automatonLaneBits) - 1)));
}

LogicalResult ConcurrentAssertionLowering::lowerAutomaton() {
  endStrengthSource = property;
  if (failed(outlineEndOfSimulationReports({}, 0, 0, std::nullopt, true,
                                           "automaton_pass", {},
                                           automatonPassesAtEnd)) ||
      failed(outlineEndOfSimulationReports({}, 0, 0, std::nullopt, false,
                                           "automaton_fail", {},
                                           automatonFailsAtEnd)))
    return failure();
  Type counterType = getAutomatonCounterType();
  auto noAttempts = [&](OpBuilder &atBuilder, Location at) -> Value {
    return arith::ConstantOp::create(atBuilder, at, counterType,
                                     atBuilder.getIntegerAttr(counterType, 0));
  };
  // A count that can grow without a bound starts from a zero in storage, whose
  // range the compiler does not know. Else its range analyses would follow the
  // count up one by one, for every monitor of the clock together.
  if (!automatonPacked) {
    Value start = sim::SimRefLoadOp::create(builder, location, stateType,
                                            automatonPassesAtEnd);
    if (counterType != stateType) {
      Value wide =
          arith::ExtUIOp::create(builder, location, counterType, start);
      Value high = arith::ShLIOp::create(
          builder, location, wide,
          arith::ConstantOp::create(builder, location, counterType,
                                    builder.getIntegerAttr(counterType, 64)));
      start = arith::OrIOp::create(builder, location, high, wide);
    }
    for (Value count : automatonCounts)
      sim::SimRefStoreOp::create(builder, location, start, count);
  }
  // The attempts that pass and those that fail if the run ends now.
  auto countAtEnd = [&](OpBuilder &atBuilder, Location at,
                        llvm::function_ref<Value(size_t)> countOf) {
    // The counters to add up and the most attempts in their sum.
    std::map<int, std::pair<SmallVector<Value>, uint64_t>> ended;
    for (auto [index, state] : llvm::enumerate(automaton->states))
      if (Value count = countOf(index)) {
        auto &[counts, most] = ended[state.atEnd];
        counts.push_back(count);
        auto arrivals = automatonArrivals.find(index);
        most += arrivals == automatonArrivals.end() ? 0 : arrivals->second;
      }
    Value passed, failed;
    for (auto &[ending, group] : ended) {
      int outcome = ending;
      auto &[counts, most] = group;
      Value &sum = outcome == PropertyAutomaton::kFail ? failed : passed;
      auto add = [&](Value count) {
        count = getAutomatonLane(atBuilder, at, count, outcome);
        sum = sum ? arith::AddIOp::create(atBuilder, at, sum, count) : count;
      };
      if (most >> automatonLaneBits) {
        llvm::for_each(counts, add);
        continue;
      }
      Value total = counts.front();
      for (Value count : ArrayRef(counts).drop_front())
        total = arith::AddIOp::create(atBuilder, at, total, count);
      add(total);
    }
    Value none = arith::ConstantIntOp::create(atBuilder, at, 0, 64);
    return std::pair(passed ? passed : none, failed ? failed : none);
  };
  Value abortActivation;
  auto hasLiveAttempts = [](OpBuilder &atBuilder, Location at, Value passes,
                            Value fails) -> Value {
    Value combined = arith::OrIOp::create(atBuilder, at, passes, fails);
    Value empty = arith::ConstantIntOp::create(atBuilder, at, 0, 64);
    return arith::CmpIOp::create(atBuilder, at, arith::CmpIPredicate::ne,
                                 combined, empty);
  };
  // The counts at the end of the run leave out an attempt whose action is off
  // for that outcome, but an abort can still give it the other one.
  auto hasCountedAttempts =
      [&](OpBuilder &atBuilder, Location at,
          llvm::function_ref<Value(size_t)> countOf) -> Value {
    Value combined = noAttempts(atBuilder, at);
    for (size_t state = 0; state != automaton->states.size(); ++state)
      if (Value count = countOf(state))
        combined = arith::OrIOp::create(atBuilder, at, combined, count);
    Value empty = noAttempts(atBuilder, at);
    return arith::CmpIOp::create(atBuilder, at, arith::CmpIPredicate::ne,
                                 combined, empty);
  };
  // Evaluate all asynchronous conditions against the same Preponed sample
  // before changing any live attempt (LRM 29708–29710, 29746–29764).
  if (!automaton->asyncAtoms.empty()) {
    Location at =
        getSemanticLocation(automaton->atoms[automaton->asyncAtoms.front()]);
    Value context = function.getBody().front().getArgument(0);
    Value preponedEvent = createPreponedSnapshotEvent(builder, at, context);
    SmallVector<sim::SimObserverBindOp> bindings;
    for (int atom : automaton->asyncAtoms) {
      Operation *condition = automaton->atoms[atom];
      FailureOr<Value> observer = unit.bindObserver(
          condition, preponedEvent, /*includeStaticDependencies=*/false);
      auto binding = succeeded(observer)
                         ? observer->getDefiningOp<sim::SimObserverBindOp>()
                         : sim::SimObserverBindOp{};
      if (!binding)
        return emitError(getSemanticLocation(condition))
                   << "asynchronous property abort expression has no "
                      "observer",
               failure();
      for (Value capture : binding.getValues())
        if (isa<sim::RefType>(capture.getType()) &&
            !isStaticallyAllocatedOverrideTarget(capture))
          return emitError(getSemanticLocation(condition))
                     << "asynchronous property abort cannot observe an "
                        "automatic variable",
                 failure();
      appendObserverRequest(function, concurrentAbortObserverRequestAttrName,
                            binding.getEvaluatorAttr());
      bindings.push_back(binding);
    }

    SmallVector<Value> captures{context};
    DenseMap<Value, unsigned> captureIndices;
    captureIndices.try_emplace(context, 0);
    auto capture = [&](Value value) {
      auto [entry, inserted] =
          captureIndices.try_emplace(value, captures.size());
      if (inserted)
        captures.push_back(value);
      return entry->second;
    };
    SmallVector<SmallVector<unsigned>> observerIndices;
    for (auto binding : bindings) {
      auto &indices = observerIndices.emplace_back();
      for (Value value : binding.getValues())
        indices.push_back(capture(value));
    }
    std::optional<unsigned> activationIndex;
    if (bindings.size() > 1) {
      abortActivation = sim::SimEventCreateOp::create(
          builder, at, sim::EventType::get(function.getContext()));
      activationIndex = capture(abortActivation);
    }
    SmallVector<unsigned> countIndices, nextCountIndices;
    for (Value count : automatonCounts)
      countIndices.push_back(capture(count));
    for (Value count : automatonNextCounts)
      nextCountIndices.push_back(capture(count));
    unsigned passAtEndIndex = capture(automatonPassesAtEnd);
    unsigned failAtEndIndex = capture(automatonFailsAtEnd);
    for (const std::optional<ReportCallback> *report :
         {&passReport, &failReport})
      if (*report)
        for (Value value : (*report)->captures)
          capture(value);

    SmallVector<Type> inputs;
    SmallVector<DictionaryAttr> argumentAttrs;
    for (auto [index, value] : llvm::enumerate(captures)) {
      inputs.push_back(value.getType());
      SmallVector<NamedAttribute> metadata;
      if (auto argument = dyn_cast<BlockArgument>(value);
          argument && argument.getOwner() == &function.getBody().front())
        if (DictionaryAttr source =
                function.getArgAttrDict(argument.getArgNumber()))
          llvm::append_range(metadata, source);
      if (metadata.empty())
        metadata.push_back(
            sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
                function.getContext(), index == 0 ? sim::CaptureKind::Context
                                                  : sim::CaptureKind::Formal)));
      if (isa<sim::RefType>(value.getType()) &&
          !isStaticallyAllocatedOverrideTarget(value))
        metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
            builder.getUnitAttr()));
      argumentAttrs.push_back(builder.getDictionaryAttr(metadata));
    }

    auto [scopeID, parentHierarchy] = unit.getCodeUnit();
    std::string suffix = (".$property_abort." + Twine(nodeID)).str();
    std::string hierarchy = (parentHierarchy + suffix).str();
    uint64_t actorID =
        stableCodeUnitID((function.getSymName() + suffix + ".identity").str());
    OpBuilder outlineBuilder = unit.getOutlineBuilder();
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, at, actorID, scopeID, sim::EntryKind::Fork,
        outlineBuilder.getStringAttr(hierarchy),
        outlineBuilder.getStringAttr("concurrent property abort observer"),
        outlineBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attributes{
        sim::named<sim::metadata::Bindings>(outlineBuilder.getArrayAttr({})),
        outlineBuilder.getNamedAttr("code_unit_id",
                                    outlineBuilder.getI64IntegerAttr(actorID)),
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
        outlineBuilder, at, (function.getSymName() + suffix).str(),
        FunctionType::get(function.getContext(), inputs, TypeRange{}),
        sim::EntryKind::Fork, attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(actor, SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentAbort>(
        actor, builder.getUnitAttr());
    sim::mark<sim::metadata::ConcurrentAbortCounted>(actor);
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        actor, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::PrioritySignalResume>(
        actor, builder.getUnitAttr());

    Block &entry = actor.getBody().front();
    Block *waitAbort = new Block;
    Block *current = new Block;
    actor.getBody().push_back(waitAbort);
    actor.getBody().push_back(current);
    OpBuilder actorBuilder = OpBuilder::atBlockEnd(&entry);
    cf::BranchOp::create(actorBuilder, at, waitAbort);
    auto newBlock = [&]() {
      Block *block = new Block;
      actor.getBody().push_back(block);
      return block;
    };
    auto actorHasLiveAttempts = [&]() -> Value {
      if (actionControlled)
        return hasCountedAttempts(actorBuilder, at, [&](size_t state) -> Value {
          return sim::SimRefLoadOp::create(
              actorBuilder, at, counterType,
              entry.getArgument(countIndices[state]));
        });
      Value pendingPasses = sim::SimRefLoadOp::create(
          actorBuilder, at, stateType, entry.getArgument(passAtEndIndex));
      Value pendingFails = sim::SimRefLoadOp::create(
          actorBuilder, at, stateType, entry.getArgument(failAtEndIndex));
      return hasLiveAttempts(actorBuilder, at, pendingPasses, pendingFails);
    };
    actorBuilder.setInsertionPointToEnd(waitAbort);
    auto resumeRegion = sim::EventRegionAttr::get(function.getContext(),
                                                  sim::EventRegion::Reactive);
    if (activationIndex) {
      // Idle monitors wait for a clock to start an attempt. Only a live
      // monitor subscribes to the shared Preponed snapshot (LRM 29708–29710).
      Block *waitStart = newBlock();
      Block *waitSnapshot = newBlock();
      Value live = actorHasLiveAttempts();
      cf::CondBranchOp::create(actorBuilder, at, live, waitSnapshot, waitStart);
      actorBuilder.setInsertionPointToEnd(waitStart);
      sim::SimSuspendEventOp::create(
          actorBuilder, at, entry.getArgument(*activationIndex), ValueRange{},
          schedule::ContinuationSiteAttr{}, resumeRegion, current);
      actorBuilder.setInsertionPointToEnd(waitSnapshot);
    }

    auto binding = bindings.front();
    SmallVector<Value> reboundValues;
    for (unsigned index : observerIndices.front())
      reboundValues.push_back(entry.getArgument(index));
    auto rebound = sim::SimObserverBindOp::create(
        actorBuilder, at, binding.getResult().getType(),
        binding.getEvaluatorAttr(), reboundValues,
        binding.getCaptureCountAttr());
    if (bindings.size() > 1) {
      // Register the snapshot dependency even when this is the only
      // assertion in the design. Resume on every live publication so the
      // decision tree uses all predicates from that same sample.
      ::talos::schedule::set<observerEventPrimaryAttrName>(
          rebound, actorBuilder.getUnitAttr());
    }
    Value initialFalse = arith::ConstantIntOp::create(actorBuilder, at, 0, 1);
    SmallVector<Value> observed{rebound.getResult(), initialFalse};
    auto abortWait = sim::SimSuspendObserveOp::create(
        actorBuilder, at, observed, 0,
        ArrayRef<int32_t>{static_cast<int32_t>(sim::EdgeKind::Posedge)},
        ArrayRef<int32_t>{-1}, schedule::ContinuationSiteAttr{}, resumeRegion,
        current);
    if (bindings.size() == 1) {
      // One condition can retain the level-true observer and skip false
      // samples without waking the monitor.
      ::talos::schedule::set<
          ::talos::schedule::Field::ConcurrentAbortLevelTrue>(
          abortWait, actorBuilder.getUnitAttr());
    }

    auto integerIn = [&](int64_t value) -> Value {
      return arith::ConstantOp::create(actorBuilder, at, stateType,
                                       actorBuilder.getI64IntegerAttr(value));
    };
    auto loadIn = [&](Value reference) -> Value {
      return sim::SimRefLoadOp::create(
          actorBuilder, at,
          cast<sim::RefType>(reference.getType()).getElementType(), reference);
    };
    auto storeIn = [&](Value value, Value reference) {
      sim::SimRefStoreOp::create(actorBuilder, at, value, reference);
    };
    auto addIn = [&](Value count, Value target) {
      storeIn(arith::AddIOp::create(actorBuilder, at, loadIn(target), count),
              target);
    };

    actorBuilder.setInsertionPointToEnd(current);
    if (activationIndex) {
      // A previously live attempt can finish in Observed before this wake.
      Block *evaluate = newBlock();
      Value live = actorHasLiveAttempts();
      cf::CondBranchOp::create(actorBuilder, at, live, evaluate, waitAbort);
      current = evaluate;
      actorBuilder.setInsertionPointToEnd(current);
    }
    DenseMap<int, Value> sampledConditions;
    for (auto [atom, binding, indices] :
         llvm::zip_equal(automaton->asyncAtoms, bindings, observerIndices)) {
      if (bindings.size() == 1) {
        sampledConditions[atom] = arith::ConstantOp::create(
            actorBuilder, at, actorBuilder.getI1Type(),
            actorBuilder.getBoolAttr(true));
        continue;
      }
      SmallVector<Value> args{entry.getArgument(0)};
      for (unsigned index :
           ArrayRef<unsigned>(indices).take_front(binding.getCaptureCount()))
        args.push_back(entry.getArgument(index));
      sampledConditions[atom] =
          sim::SimCallOp::create(
              actorBuilder, at, TypeRange{actorBuilder.getI1Type()},
              binding.getEvaluatorAttr(), args, ArrayAttr{}, ArrayAttr{})
              .getResult(0);
    }
    for (unsigned index : nextCountIndices)
      storeIn(noAttempts(actorBuilder, at), entry.getArgument(index));
    auto resultSlot = [&]() -> Value {
      OpBuilder::InsertionGuard guard(actorBuilder);
      actorBuilder.setInsertionPoint(entry.getTerminator());
      return sim::SimRefAllocOp::create(
          actorBuilder, at,
          sim::RefType::get(function.getContext(), counterType),
          noAttempts(actorBuilder, at));
    };
    Value passes = resultSlot(), fails = resultSlot();
    Value vacuousPasses = actionControlled ? resultSlot() : passes;
    storeIn(noAttempts(actorBuilder, at), passes);
    storeIn(noAttempts(actorBuilder, at), fails);
    if (actionControlled)
      storeIn(noAttempts(actorBuilder, at), vacuousPasses);
    for (auto [index, state] : llvm::enumerate(automaton->states)) {
      Value count = loadIn(entry.getArgument(countIndices[index]));
      if (state.abortRoot < 0) {
        addIn(count, entry.getArgument(nextCountIndices[index]));
        continue;
      }
      Block *next = newBlock();
      DenseMap<int, Block *> decisions;
      auto blockOf = [&](auto &&self, int nodeIndex) -> Block * {
        auto [found, inserted] = decisions.try_emplace(nodeIndex, nullptr);
        if (!inserted)
          return found->second;
        Block *block = found->second = newBlock();
        const auto &node = automaton->nodes[nodeIndex];
        if (node.atom >= 0) {
          Block *no = self(self, node.whenFalse);
          Block *yes = self(self, node.whenTrue);
          actorBuilder.setInsertionPointToEnd(block);
          cf::CondBranchOp::create(actorBuilder, at,
                                   sampledConditions.lookup(node.atom), yes,
                                   ValueRange{}, no, ValueRange{});
        } else {
          actorBuilder.setInsertionPointToEnd(block);
          int target = node.whenFalse;
          Value result =
              target >= 0 ? entry.getArgument(nextCountIndices[target])
              : target == PropertyAutomaton::kPass        ? passes
              : target == PropertyAutomaton::kVacuousPass ? vacuousPasses
                                                          : fails;
          addIn(count, result);
          cf::BranchOp::create(actorBuilder, at, next);
        }
        return block;
      };
      Block *branch = blockOf(blockOf, state.abortRoot);
      actorBuilder.setInsertionPointToEnd(current);
      Value live =
          arith::CmpIOp::create(actorBuilder, at, arith::CmpIPredicate::ne,
                                count, noAttempts(actorBuilder, at));
      cf::CondBranchOp::create(actorBuilder, at, live, branch, ValueRange{},
                               next, ValueRange{});
      current = next;
      actorBuilder.setInsertionPointToEnd(current);
    }
    for (auto [old, next] : llvm::zip_equal(countIndices, nextCountIndices))
      storeIn(loadIn(entry.getArgument(next)), entry.getArgument(old));
    auto reportAll = [&](Value slot, int outcome) {
      bool passed = outcome != PropertyAutomaton::kFail;
      std::optional<ReportCallback> &report = passed ? passReport : failReport;
      if (!report)
        return;
      Block *loop = newBlock();
      Block *body = newBlock();
      Block *next = newBlock();
      Value remaining = loop->addArgument(stateType, at);
      Value count = getAutomatonLane(actorBuilder, at, loadIn(slot), outcome);
      cf::BranchOp::create(actorBuilder, at, loop, ValueRange{count});
      actorBuilder.setInsertionPointToEnd(loop);
      Value more = arith::CmpIOp::create(
          actorBuilder, at, arith::CmpIPredicate::ne, remaining, integerIn(0));
      cf::CondBranchOp::create(actorBuilder, at, more, body, ValueRange{}, next,
                               ValueRange{});
      actorBuilder.setInsertionPointToEnd(body);
      SmallVector<Value> reportOperands;
      for (Value value : report->captures) {
        Value argument = entry.getArgument(captureIndices.lookup(value));
        reportOperands.push_back(argument);
        if (value == killEpochStorage)
          reportOperands.push_back(loadIn(argument));
      }
      sim::SimSpawnOp::create(actorBuilder, report->location,
                              report->function.getSymNameAttr(), reportOperands,
                              ArrayAttr{}, ArrayAttr{});
      cf::BranchOp::create(actorBuilder, at, loop,
                           ValueRange{arith::SubIOp::create(
                               actorBuilder, at, remaining, integerIn(1))});
      current = next;
      actorBuilder.setInsertionPointToEnd(current);
    };
    reportAll(passes, PropertyAutomaton::kPass);
    if (actionControlled)
      reportAll(vacuousPasses, PropertyAutomaton::kVacuousPass);
    reportAll(fails, PropertyAutomaton::kFail);
    // The end-of-run counts follow the attempts that moved.
    actorBuilder.setInsertionPointToEnd(current);
    auto [atEndPass, atEndFail] =
        countAtEnd(actorBuilder, at, [&](size_t state) {
          return loadIn(entry.getArgument(countIndices[state]));
        });
    sim::SimRefStoreOp::create(actorBuilder, at, atEndPass,
                               entry.getArgument(passAtEndIndex));
    sim::SimRefStoreOp::create(actorBuilder, at, atEndFail,
                               entry.getArgument(failAtEndIndex));
    cf::BranchOp::create(actorBuilder, at, waitAbort);

    sim::SimSpawnOp::create(builder, at, actor.getSymNameAttr(), captures,
                            ArrayAttr{}, ArrayAttr{});
  }

  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  // The clock occurrence samples in Preponed; evaluation resumes in Observed.
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);
  Value actionState = queryActionState();
  if (failed(cancelDisabledSample(wait, fixedStateStorages)) ||
      failed(cancelKilledSample(fixedStateStorages)))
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

  // The sampled truth of every atom is one letter of the property's word.
  SmallVector<Value> atoms;
  for (auto [atom, negated] :
       llvm::zip_equal(automaton->atoms, automaton->negatedAtoms)) {
    FailureOr<Value> value = unit.lowerExpression(atom);
    FailureOr<Value> truth =
        succeeded(value) ? unit.truthValue(*value, getSemanticLocation(atom))
                         : FailureOr<Value>(failure());
    if (succeeded(truth) && negated)
      truth = lowerKnownFalse(*value, *truth, getSemanticLocation(atom));
    if (failed(truth))
      return failure();
    atoms.push_back(*truth);
  }
  auto load = [&](Value reference) -> Value {
    return sim::SimRefLoadOp::create(
        builder, location,
        cast<sim::RefType>(reference.getType()).getElementType(), reference);
  };
  auto store = [&](Value value, Value reference) {
    sim::SimRefStoreOp::create(builder, location, value, reference);
  };
  auto addTo = [&](Value reference, Value amount) {
    store(arith::AddIOp::create(builder, location, load(reference), amount),
          reference);
  };
  auto integer = [&](int64_t value) -> Value {
    return arith::ConstantOp::create(builder, location, stateType,
                                     builder.getI64IntegerAttr(value));
  };
  Value attempts = gateNewAttempt(
      arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                builder.getBoolAttr(true)),
      attemptEnabled);
  Value wasLive;
  if (abortActivation && actionControlled)
    wasLive = hasCountedAttempts(builder, location, [&](size_t state) {
      return load(automatonCounts[state]);
    });
  // An action-control change leaves an executing attempt unaffected (20.11), so
  // each attempt takes the action state of the tick it starts on.
  Value started = noAttempts(builder, location);
  if (automatonLaneBits == 1) {
    // The lanes have the order of the bits in the action state.
    Value lanes = arith::AndIOp::create(
        builder, location, actionState,
        arith::ConstantIntOp::create(builder, location, 7, 32));
    started = arith::SelectOp::create(
        builder, location, attempts,
        arith::ExtUIOp::create(builder, location, counterType, lanes), started);
  } else {
    for (int outcome :
         {PropertyAutomaton::kPass, PropertyAutomaton::kVacuousPass,
          PropertyAutomaton::kFail}) {
      Value counted = gateActionResult(
          attempts, actionState, outcome != PropertyAutomaton::kFail,
          outcome == PropertyAutomaton::kVacuousPass);
      unsigned lane = outcome == PropertyAutomaton::kPass          ? 0
                      : outcome == PropertyAutomaton::kVacuousPass ? 1
                                                                   : 2;
      Value one = arith::ConstantOp::create(
          builder, location, counterType,
          builder.getIntegerAttr(
              counterType,
              APInt::getOneBitSet(counterType.getIntOrFloatBitWidth(),
                                  lane * automatonLaneBits)));
      started = arith::AddIOp::create(
          builder, location, started,
          arith::SelectOp::create(builder, location, counted, one,
                                  noAttempts(builder, location)));
      if (!actionControlled)
        break;
    }
  }
  if (!automatonStraight) {
    addTo(automatonCounts.front(), started);
    for (Value next : automatonNextCounts)
      store(noAttempts(builder, location), next);
  }
  Value passes, vacuousPasses, fails;
  if (!automatonStraight) {
    passes = automatonCounter();
    vacuousPasses = actionControlled ? automatonCounter() : passes;
    fails = automatonCounter();
  }
  auto destination = [&](int target) -> Value {
    return target >= 0                          ? automatonNextCounts[target]
           : target == PropertyAutomaton::kPass ? passes
           : target == PropertyAutomaton::kVacuousPass ? vacuousPasses
                                                       : fails;
  };
  // The attempts that a step moves to each target.
  std::map<int, Value> totals;
  auto stepWithoutBranches = [&](int root, Value count) {
    // The decisions come after those that lead to them.
    SmallVector<int> order;
    DenseSet<int> seen;
    auto visit = [&](auto &&self, int index) -> void {
      if (!seen.insert(index).second)
        return;
      const PropertyAutomaton::Node &node = automaton->nodes[index];
      if (node.atom >= 0) {
        self(self, node.whenFalse);
        self(self, node.whenTrue);
      }
      order.push_back(index);
    };
    visit(visit, root);
    // Whether the letter leads to a node, or null if every letter does.
    DenseMap<int, Value> reached;
    auto lead = [&](int target, Value from, Value condition) {
      if (from)
        condition = arith::AndIOp::create(builder, location, from, condition);
      Value &known = reached[target];
      known = known ? arith::OrIOp::create(builder, location, known, condition)
                    : condition;
    };
    for (int index : llvm::reverse(order)) {
      const PropertyAutomaton::Node &node = automaton->nodes[index];
      Value here = reached.lookup(index);
      if (node.atom < 0) {
        Value moved =
            here ? arith::SelectOp::create(builder, location, here, count,
                                           noAttempts(builder, location))
                 : count;
        Value &total = totals[node.whenFalse];
        total = total ? arith::AddIOp::create(builder, location, total, moved)
                      : moved;
        continue;
      }
      Value yes = atoms[node.atom];
      Value no = arith::XOrIOp::create(
          builder, location, yes,
          arith::ConstantIntOp::create(builder, location, 1, 1));
      lead(node.whenTrue, here, yes);
      lead(node.whenFalse, here, no);
    }
  };

  unsigned stateBits = 3 * automatonLaneBits;
  auto counterConstant = [&](const APInt &value) -> Value {
    return arith::ConstantOp::create(
        builder, location, counterType,
        builder.getIntegerAttr(counterType, value));
  };
  Value word = automatonPacked ? load(automatonCounts.front()) : Value();
  auto countOf = [&](size_t state) -> Value {
    if (!automatonPacked)
      return load(automatonCounts[state]);
    Value shifted =
        state == 0
            ? word
            : arith::ShRUIOp::create(
                  builder, location, word,
                  counterConstant(APInt(automatonWordBits, state * stateBits)));
    if (state + 1 == automaton->states.size())
      return shifted;
    return arith::AndIOp::create(
        builder, location, shifted,
        counterConstant(APInt::getLowBitsSet(automatonWordBits, stateBits)));
  };

  // Step each state with attempts: one decision per atom it depends on.
  for (auto [index, state] : llvm::enumerate(automaton->states)) {
    if (automatonStraight) {
      Value count = countOf(index);
      if (index == 0)
        count = arith::AddIOp::create(builder, location, count, started);
      stepWithoutBranches(state.root, count);
      continue;
    }
    Value count = load(automatonCounts[index]);
    Value live =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              count, noAttempts(builder, location));
    Block *done = unit.addBlock();
    DenseMap<int, Block *> nodeBlocks;
    std::function<Block *(int)> blockOf = [&](int node) -> Block * {
      if (Block *known = nodeBlocks.lookup(node))
        return known;
      Block *block = unit.addBlock();
      nodeBlocks[node] = block;
      const PropertyAutomaton::Node &decision = automaton->nodes[node];
      if (decision.atom >= 0) {
        Block *whenFalse = blockOf(decision.whenFalse);
        Block *whenTrue = blockOf(decision.whenTrue);
        unit.setCurrent(block);
        cf::CondBranchOp::create(builder, location, atoms[decision.atom],
                                 whenTrue, ValueRange{}, whenFalse,
                                 ValueRange{});
        return block;
      }
      unit.setCurrent(block);
      addTo(destination(decision.whenFalse), count);
      cf::BranchOp::create(builder, location, done);
      return block;
    };
    Block *entry = builder.getInsertionBlock();
    Block *root = blockOf(state.root);
    unit.setCurrent(entry);
    cf::CondBranchOp::create(builder, location, live, root, ValueRange{}, done,
                             ValueRange{});
    unit.setCurrent(done);
  }
  auto nextCount = [&](size_t state) -> Value {
    if (!automatonStraight)
      return load(automatonNextCounts[state]);
    return totals[state];
  };
  if (automatonPacked) {
    Value packed;
    for (size_t state = 0; state != automaton->states.size(); ++state) {
      Value count = totals[state];
      if (!count)
        continue;
      if (state != 0)
        count = arith::ShLIOp::create(
            builder, location, count,
            counterConstant(APInt(automatonWordBits, state * stateBits)));
      packed = packed ? arith::OrIOp::create(builder, location, packed, count)
                      : count;
    }
    store(packed ? packed : noAttempts(builder, location),
          automatonCounts.front());
  } else {
    for (auto [state, current] : llvm::enumerate(automatonCounts))
      if (Value count = nextCount(state))
        store(count, current);
      else
        store(noAttempts(builder, location), current);
  }

  // What the attempts still live would report if the run ended here.
  auto [atEndPass, atEndFail] = countAtEnd(
      builder, location, [&](size_t state) { return nextCount(state); });
  Value wakeAbort;
  if (abortActivation) {
    Value live;
    if (actionControlled) {
      live = hasCountedAttempts(builder, location, nextCount);
    } else {
      Value previousPass = load(automatonPassesAtEnd);
      Value previousFail = load(automatonFailsAtEnd);
      wasLive = hasLiveAttempts(builder, location, previousPass, previousFail);
      live = hasLiveAttempts(builder, location, atEndPass, atEndFail);
    }
    Value trueValue = arith::ConstantIntOp::create(builder, location, 1, 1);
    Value wasIdle =
        arith::XOrIOp::create(builder, location, wasLive, trueValue);
    wakeAbort = arith::AndIOp::create(builder, location, wasIdle, live);
  }
  store(atEndPass, automatonPassesAtEnd);
  store(atEndFail, automatonFailsAtEnd);
  if (wakeAbort) {
    Block *notify = unit.addBlock();
    Block *continueClock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, wakeAbort, notify,
                             continueClock);
    unit.setCurrent(notify);
    sim::SimEventTriggerOp::create(builder, location, abortActivation, Value{},
                                   builder.getBoolAttr(false),
                                   schedule::EventSiteAttr{}, UnitAttr{});
    unit.emitBranch(continueClock);
    unit.setCurrent(continueClock);
  }

  // Each attempt that finished on this letter reports once (16.14.1), and a
  // vacuous success is a success for a cover too (16.14.3).
  auto reportAll = [&](Value count, bool passed, unsigned most) {
    if (most == 1) {
      Block *report = unit.addBlock();
      Block *after = unit.addBlock();
      cf::CondBranchOp::create(builder, location,
                               arith::CmpIOp::create(builder, location,
                                                     arith::CmpIPredicate::ne,
                                                     count, zero),
                               report, ValueRange{}, after, ValueRange{});
      unit.setCurrent(report);
      scheduleResult(passed);
      cf::BranchOp::create(builder, location, after);
      unit.setCurrent(after);
      return;
    }
    Block *loop = unit.addBlock();
    Block *report = unit.addBlock();
    Block *after = unit.addBlock();
    loop->addArgument(stateType, location);
    cf::BranchOp::create(builder, location, loop, ValueRange{count});
    unit.setCurrent(loop);
    Value remaining = loop->getArgument(0);
    cf::CondBranchOp::create(builder, location,
                             arith::CmpIOp::create(builder, location,
                                                   arith::CmpIPredicate::ne,
                                                   remaining, zero),
                             report, ValueRange{}, after, ValueRange{});
    unit.setCurrent(report);
    scheduleResult(passed);
    cf::BranchOp::create(builder, location, loop,
                         ValueRange{arith::SubIOp::create(
                             builder, location, remaining, integer(1))});
    unit.setCurrent(after);
  };
  auto finished = [&](Value counter, int outcome) {
    if (automatonStraight) {
      Value total = totals[outcome];
      return total ? getAutomatonLane(builder, location, total, outcome)
                   : integer(0);
    }
    return getAutomatonLane(builder, location, load(counter), outcome);
  };
  auto arrivals = [&](int outcome) -> unsigned {
    auto found = automatonArrivals.find(outcome);
    return found == automatonArrivals.end() ? 0 : found->second;
  };
  Value passed = finished(passes, PropertyAutomaton::kPass);
  unsigned mostPassed = arrivals(PropertyAutomaton::kPass);
  if (actionControlled) {
    Value vacuous = finished(vacuousPasses, PropertyAutomaton::kVacuousPass);
    unsigned mostVacuous = arrivals(PropertyAutomaton::kVacuousPass);
    if (mostPassed == 1 && mostVacuous == 1) {
      reportAll(vacuous, true, 1);
    } else {
      passed = arith::AddIOp::create(builder, location, passed, vacuous);
      mostPassed += mostVacuous;
    }
  }
  reportAll(passed, true, mostPassed);
  reportAll(finished(fails, PropertyAutomaton::kFail), false,
            arrivals(PropertyAutomaton::kFail));
  cf::BranchOp::create(builder, location, wait);
  return success();
}

/// The ordinal of the argument bound to the local formal at `path` of `instance`.
static std::optional<uint64_t>
getLocalFormalArgument(semantic::SVAssertionInstanceExpressionOp instance,
                       StringRef path) {
  for (auto [ordinal, formal] :
       llvm::enumerate(instance.getArgumentFormalPaths()))
    if (cast<StringAttr>(formal).getValue() == path)
      return ordinal;
  return std::nullopt;
}

LogicalResult ConcurrentAssertionLowering::prepareAssertionLocals() {
  if (localInstance) {
    ArrayAttr typeAttrs =
        sim::get<sim::metadata::AssertionLocalTypes>(localInstance);
    if (!typeAttrs ||
        typeAttrs.size() != localInstance.getLocalVariableCount() ||
        localInstance.getLocalVariablePaths().size() != typeAttrs.size() ||
        localInstance.getLocalVariableHasInitializer().size() !=
            typeAttrs.size())
      return emitError(getSemanticLocation(localInstance))
                 << "assertion local-variable type inventory is malformed",
             failure();
    SmallVector<Operation *> instanceChildren = getChildren(localInstance);
    size_t initializerIndex = 1 + localInstance.getArgumentCount();
    for (auto [index, pathAttr, typeAttr, hasInitializer] :
         llvm::enumerate(localInstance.getLocalVariablePaths(), typeAttrs,
                         localInstance.getLocalVariableHasInitializer())) {
      auto path = dyn_cast<StringAttr>(pathAttr);
      auto type = dyn_cast<TypeAttr>(typeAttr);
      if (!path || !type || !sim::getPackedWidth(type.getValue()))
        return emitError(getSemanticLocation(localInstance))
                   << "bounded assertion locals require fixed packed types",
               failure();
      Operation *initializer = nullptr;
      if (hasInitializer != 0) {
        if (initializerIndex >= instanceChildren.size())
          return localInstance.emitError("missing assertion local initializer"),
                 failure();
        initializer = instanceChildren[initializerIndex++];
      } else if (std::optional<uint64_t> actual =
                     getLocalFormalArgument(localInstance, path.getValue())) {
        // IEEE 1800-2023 16.8.2, 16.12.19: an input local formal starts each
        // attempt with the value of its actual argument.
        initializer = instanceChildren[1 + *actual];
      }
      localIndices[path.getValue()] = locals.size();
      locals.push_back({path.getValue().str(), type.getValue(), initializer});
    }
    if (initializerIndex != instanceChildren.size())
      return localInstance.emitError(
                 "unexpected assertion instance operands after locals"),
             failure();
    // IEEE 1800-2023 16.8.2: an output or inout local formal of a nested
    // instance is copied to its actual, a local of the enclosing instance,
    // when the nested sequence matches. Nothing else can read or write that
    // actual while the single thread of this monitor is inside the nested
    // body, so the two can share one cell.
    for (semantic::SVAssertionInstanceExpressionOp nested :
         nestedLocalInstances) {
      SmallVector<Operation *> nestedChildren = getChildren(nested);
      for (Attribute pathAttr : nested.getLocalVariablePaths()) {
        StringRef path = cast<StringAttr>(pathAttr).getValue();
        std::optional<uint64_t> actual = getLocalFormalArgument(nested, path);
        auto reference =
            actual ? nestedChildren[1 + *actual]->getAttrOfType<StringAttr>(
                         "referenced_path")
                   : StringAttr{};
        auto target = reference ? localIndices.find(reference.getValue())
                                : localIndices.end();
        if (target == localIndices.end())
          return emitError(getSemanticLocation(nested))
                     << "bounded concurrent monitors require a nested "
                        "assertion "
                        "instance's locals to be formals whose actuals are "
                        "locals "
                        "of the enclosing instance",
                 failure();
        unsigned targetIndex = target->second;
        auto [existing, inserted] = localIndices.try_emplace(path, targetIndex);
        if (!inserted && existing->second != targetIndex)
          return emitError(getSemanticLocation(nested))
                     << "bounded concurrent monitors require one actual "
                        "local "
                        "for each local formal of a repeated assertion "
                        "instance",
                 failure();
        if (inserted)
          localAliases.emplace_back(path.str(), targetIndex);
      }
    }
  }
  return success();
}

void ConcurrentAssertionLowering::bindLocals(ArrayRef<Value> localValues) {
  for (auto [local, value] : llvm::zip_equal(locals, localValues)) {
    values[local.path] = value;
    lvalues.erase(local.path);
  }
  for (const auto &[path, index] : localAliases) {
    values[path] = localValues[index];
    lvalues.erase(path);
  }
}

FailureOr<SmallVector<Value>> ConcurrentAssertionLowering::initializeLocals() {
  SmallVector<Value> result;
  result.reserve(locals.size());
  for (LocalState &local : locals) {
    Value value = createDefaultValue(builder, location, local.type);
    if (!value)
      return failure();
    result.push_back(value);
  }
  for (auto [index, local] : llvm::enumerate(locals)) {
    if (!local.initializer)
      continue;
    bindLocals(result);
    FailureOr<Value> initialized = unit.lowerExpression(local.initializer);
    if (failed(initialized))
      return failure();
    FailureOr<Value> converted = unit.convert(
        *initialized, local.type, UnitLowering::isSignedNode(local.initializer),
        getSemanticLocation(local.initializer));
    if (failed(converted))
      return failure();
    result[index] = *converted;
  }
  return result;
}

FailureOr<SmallVector<Value>>
ConcurrentAssertionLowering::applyMatchItems(ArrayRef<Operation *> items,
                                             SmallVector<Value> localValues) {
  SmallVector<OutlinedMatchCall> calls;
  for (Operation *item : items) {
    auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(item);
    SmallVector<Operation *> operands = getChildren(item);
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(item)) {
      using Operator = semantic::SVUnaryOperator;
      Operator kind = unary.getOperatorKind();
      bool increment =
          kind == Operator::Preincrement || kind == Operator::Postincrement;
      bool decrement =
          kind == Operator::Predecrement || kind == Operator::Postdecrement;
      auto destination =
          operands.size() == 1
              ? dyn_cast<semantic::SVNamedValueExpressionOp>(operands.front())
              : semantic::SVNamedValueExpressionOp{};
      auto found = destination
                       ? localIndices.find(destination.getReferencedPath())
                       : localIndices.end();
      Location at = getSemanticLocation(item);
      if ((!increment && !decrement) || found == localIndices.end())
        return emitError(at)
                   << "assertion increment or decrement requires a local "
                      "variable",
               failure();
      // IEEE 1800-2023 16.10 and 16.11 (LRM 28189–28200, 28532–28539)
      // permit increment/decrement match items. The operand's new value
      // belongs to this attempt, including for the postfix form.
      unsigned index = found->second;
      FailureOr<Value> updated = unit.incrementOrDecrement(
          localValues[index], locals[index].type, increment,
          UnitLowering::isSignedNode(destination), at);
      if (failed(updated))
        return failure();
      localValues[index] = *updated;
      continue;
    }
    if (!assignment) {
      auto call = dyn_cast<semantic::SVCallExpressionOp>(item);
      if (!call)
        return emitError(getSemanticLocation(item))
                   << "bounded assertion local flow supports assignment "
                      "and subroutine-call match items",
               failure();
      bindLocals(localValues);
      FailureOr<OutlinedMatchCall> callback =
          outlineSampledMatchCall(call, nodeID, [&](StringRef path) {
            return localIndices.contains(path);
          });
      if (failed(callback))
        return failure();
      guardReactiveCallback(
          callback->function, callback->captures, callback->location,
          sim::metadata::ConcurrentMatchCallKillEpoch::getNameStr());
      callback->captures = materializeReactiveCallbackCaptures(
          callback->captures, callback->location);
      calls.push_back(std::move(*callback));
      continue;
    }
    if (assignment.getHasTimingControl() || assignment.getOperatorKind() ||
        assignment.getAssignmentKind() !=
            semantic::SVAssignmentKind::Blocking ||
        operands.size() != 2)
      return emitError(getSemanticLocation(item))
                 << "bounded assertion local flow currently requires "
                    "simple blocking match assignments",
             failure();
    auto destination =
        dyn_cast<semantic::SVNamedValueExpressionOp>(operands.front());
    auto found = destination
                     ? localIndices.find(destination.getReferencedPath())
                     : localIndices.end();
    if (found == localIndices.end())
      return emitError(getSemanticLocation(item))
                 << "assertion match assignment does not target a local "
                    "variable",
             failure();
    bindLocals(localValues);
    FailureOr<Value> rhs = unit.lowerExpression(operands.back());
    if (failed(rhs))
      return failure();
    unsigned index = found->second;
    FailureOr<Value> converted = unit.convert(
        *rhs, locals[index].type, UnitLowering::isSignedNode(operands.back()),
        getSemanticLocation(item),
        UnitLowering::isSignedNode(operands.front()));
    if (failed(converted))
      return failure();
    localValues[index] = *converted;
  }
  if (failed(scheduleMatchCalls(calls, nodeID)))
    return failure();
  return localValues;
}

LogicalResult ConcurrentAssertionLowering::lowerMultiClock() {
  if (localMonitor && failed(prepareAssertionLocals()))
    return failure();
  llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation,
                                         conditionalAssertionEvaluation ||
                                             localMonitor);
  function->setAttr("home_region",
                    sim::EventRegionAttr::get(function.getContext(),
                                              sim::EventRegion::Observed));
  function->setAttr(
      "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                              sim::ExecutionDomain::Design));
  sim::mark<sim::metadata::MulticlockSequenceCoordinator>(function);

  // Freeze one structurally distinct inventory of direct clocks. Dynamic
  // virtual-interface receivers remain distinct descriptors here even when
  // two receivers happen to alias at runtime; if they resolve to the same
  // signal, one publication correctly contributes both frozen clock bits.
  SmallVector<Operation *, 8> clocks;
  auto clockIndex = [&](Operation *candidate) {
    for (auto [index, existing] : llvm::enumerate(clocks))
      if (areEquivalentDirectClocks(existing, candidate))
        return static_cast<unsigned>(index);
    clocks.push_back(candidate);
    return static_cast<unsigned>(clocks.size() - 1);
  };
  unsigned sourceClockIndex = clockIndex(clock);
  SmallVector<unsigned, 8> stageClockIndices;
  for (const MultiClockSequenceStage &stage : multiClockSequence.stages)
    stageClockIndices.push_back(clockIndex(stage.clock));
  if (clocks.size() > 64)
    return emitError(getSemanticLocation(property))
               << "multi-clock occurrence coordinators support at most 64 "
                  "distinct frozen clocks",
           failure();

  SmallVector<Value, 8> clockHandles;
  SmallVector<Value, 8> conditionHandles;
  SmallVector<int32_t, 8> edges;
  SmallVector<int32_t, 8> conditionIndices;
  SmallVector<Operation *, 8> blockEventConditions(clocks.size());
  for (auto [clockNumber, clockOperation] : llvm::enumerate(clocks)) {
    auto event = dyn_cast<semantic::SVSignalEventControlOp>(clockOperation);
    SmallVector<Operation *> eventChildren = getChildren(event);
    size_t expectedChildren = event.getHasIff() ? 2 : 1;
    if (eventChildren.size() != expectedChildren)
      return emitError(getSemanticLocation(clockOperation))
                 << "malformed frozen multi-clock event inventory",
             failure();
    Operation *primaryExpression = eventChildren.front();
    bool virtualClockingBlockEvent =
        primaryExpression->hasAttr("virtual_interface_clocking_block_event");
    bool declaredClockingIff =
        primaryExpression->hasAttr(clockingEventHasIffAttrName) ||
        primaryExpression->hasAttr("virtual_interface_clock_event_has_iff");
    bool monitoredClockingEvent =
        primaryExpression->hasAttr(clockingEventMonitorRequiredAttrName) ||
        primaryExpression->hasAttr(clockingEventListAttrName) ||
        primaryExpression->hasAttr("virtual_interface_clock_event_monitor") ||
        primaryExpression->hasAttr("virtual_interface_clock_event_list");
    if (monitoredClockingEvent)
      return emitError(getSemanticLocation(clockOperation))
                 << "multi-clock occurrence coordination requires direct "
                    "clock handles; event-list descriptors remain "
                    "unsupported",
             failure();

    FailureOr<Value> handle = failure();
    Operation *handleExpression = primaryExpression;
    // IEEE 1800-2023 9.4.2.3: the scheduler evaluates an iff condition when
    // its clock's edge occurs, before clocking blocks update their variables
    // at that edge (14.13), as for a clock of a singly clocked property.
    Value condition;
    auto bindCondition = [&](FailureOr<Value> bound) -> LogicalResult {
      if (failed(bound))
        return failure();
      condition = *bound;
      return success();
    };
    if (virtualClockingBlockEvent) {
      auto access =
          dyn_cast<semantic::SVMemberAccessExpressionOp>(primaryExpression);
      SmallVector<Operation *> accessChildren =
          access ? getChildren(access) : SmallVector<Operation *>{};
      size_t expectedAccessChildren = declaredClockingIff ? 3 : 1;
      if (!access || accessChildren.size() != expectedAccessChildren)
        return emitError(getSemanticLocation(primaryExpression))
                   << "virtual multi-clock event has no frozen receiver, "
                      "clock, and iff inventory",
               failure();
      FailureOr<Value> receiver = unit.lowerVirtualInterfaceReceiver(access);
      if (failed(receiver))
        return failure();
      handle = unit.lowerVirtualInterfaceClock(access, *receiver);
      if (failed(handle))
        return failure();
      if (declaredClockingIff &&
          failed(bindCondition(unit.bindVirtualClockingObserver(
              accessChildren[2], access, *receiver, *handle))))
        return failure();
    } else if (declaredClockingIff) {
      SmallVector<Operation *> clockingChildren =
          getChildren(primaryExpression);
      if (clockingChildren.size() != 2)
        return emitError(getSemanticLocation(primaryExpression))
                   << "clocking-block event with iff has no frozen clock "
                      "and condition expressions",
               failure();
      handleExpression = clockingChildren.front();
      if (failed(bindCondition(unit.bindObserver(clockingChildren.back()))))
        return failure();
      handle = unit.lowerExpression(handleExpression, true);
    } else {
      handle = unit.lowerExpression(primaryExpression, true);
    }
    if (failed(handle))
      return failure();
    if (isa<sim::DriverType>((*handle).getType()))
      if (auto path =
              handleExpression->getAttrOfType<StringAttr>("referenced_path"))
        if (Value net = values.lookup(path.getValue());
            net && isa<sim::NetType>(net.getType()))
          handle = net;
    if (!isa<sim::RefType, sim::NetType, sim::DriverType>((*handle).getType()))
      return emitError(getSemanticLocation(primaryExpression))
                 << "multi-clock occurrence primary is not a direct signal "
                    "handle",
             failure();
    clockHandles.push_back(*handle);

    sim::EdgeKind edge = static_cast<sim::EdgeKind>(event.getEdgeKind());
    if (auto clockingEdge =
            primaryExpression->getAttrOfType<semantic::EdgeKindAttr>(
                "virtual_interface_clock_event_edge"))
      edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
    else if (auto clockingEdge =
                 primaryExpression->getAttrOfType<semantic::EdgeKindAttr>(
                     clockingEventEdgeAttrName))
      edge = static_cast<sim::EdgeKind>(clockingEdge.getValue());
    edges.push_back(static_cast<int32_t>(edge));

    if (event.getHasIff() && !condition) {
      Operation *iff = eventChildren.back();
      // The scheduler reads one bit of a direct condition.
      FailureOr<Type> iffType = getNormalizedSemanticType(iff);
      if (succeeded(iffType) && sim::getPackedWidth(*iffType) == 1 &&
          unit.hasConditionHandle(iff)) {
        FailureOr<Value> direct = unit.lowerExpression(iff, true);
        if (failed(direct))
          return failure();
        if (isa<sim::RefType, sim::NetType, sim::DriverType>(
                (*direct).getType()))
          condition = *direct;
      }
      // A clocking block event occurs once the block has updated its variables
      // (14.13), so its condition is evaluated in the Observed region.
      if (!condition &&
          (virtualClockingBlockEvent ||
           primaryExpression->hasAttr(clockingBlockEventAttrName)))
        blockEventConditions[clockNumber] = iff;
      else if (!condition && failed(bindCondition(unit.bindObserver(iff))))
        return failure();
    }
    if (!condition) {
      conditionIndices.push_back(-1);
      continue;
    }
    conditionIndices.push_back(conditionHandles.size());
    conditionHandles.push_back(condition);
  }

  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  uint64_t stableSite = stableCodeUnitID(
      (function.getSymName() + ".$clock_occurrence." + Twine(node)).str());
  uint32_t occurrenceSite = static_cast<uint32_t>(stableSite);
  if (occurrenceSite == 0)
    occurrenceSite = 1;

  // Persistent state is one count per ##1 destination, independent of the
  // number of source occurrences. ##0 chains are evaluated directly against
  // one finalized mask and therefore allocate no state of their own.
  size_t linearStageCount = multiClockSequence.terminalConjunction.value_or(
      multiClockSequence.stages.size());
  auto pendingCount = [&]() -> Value {
    return sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);
  };
  SmallVector<Value, 8> tokenStorages(multiClockSequence.stages.size());
  for (size_t index = 0; index < linearStageCount; ++index)
    if (multiClockSequence.stages[index].delay != 0)
      tokenStorages[index] = pendingCount();
  constexpr unsigned conjunctionOperands = 2;
  constexpr unsigned bothConjuncts = (1u << conjunctionOperands) - 1;
  SmallVector<Value, bothConjuncts> conjunctionCounts;
  if (multiClockSequence.terminalConjunction)
    for (unsigned waiting = 1; waiting <= bothConjuncts; ++waiting)
      conjunctionCounts.push_back(pendingCount());

  // How many of the attempts that wait for a strictly subsequent tick began
  // to wait in the time step of the latest cohort; the last count is that of
  // the conjunction. No tick of that time step ends their wait.
  SmallVector<Value, 8> freshStorages(tokenStorages.size() + 1);
  for (size_t index = 0; index < linearStageCount; ++index)
    if (multiClockSequence.stages[index].delay == 1)
      freshStorages[index] = pendingCount();
  if (multiClockSequence.terminalConjunction)
    freshStorages.back() = pendingCount();
  Value stepStorage = pendingCount();
  Value tickedStorage = pendingCount();

  SmallVector<SmallVector<Value>> payloadQueues;
  SmallVector<Value> allQueues;
  Value localSuccess, localFailure;
  if (localMonitor) {
    payloadQueues.resize(tokenStorages.size());
    for (auto [index, storage] : llvm::enumerate(tokenStorages)) {
      if (!storage)
        continue;
      for (const LocalState &local : locals) {
        FailureOr<ContainerElementDescriptor> descriptor =
            describeContainerElement(local.type, location);
        if (failed(descriptor))
          return failure();
        Value queue = sim::SimContainerCreateOp::create(
            builder, location,
            sim::QueueType::get(builder.getContext(), local.type, 0), zero,
            descriptor->typeID, descriptor->kind, descriptor->flags,
            descriptor->valueSize, descriptor->alignment, descriptor->bitWidth,
            builder.getDenseI64ArrayAttr(descriptor->traceOffsets),
            builder.getDenseI32ArrayAttr(descriptor->traceKinds),
            sim::ContainerKind::Queue, UINT64_MAX);
        payloadQueues[index].push_back(queue);
        allQueues.push_back(queue);
      }
    }
    auto type = sim::RefType::get(builder.getContext(), stateType);
    localSuccess = sim::SimRefAllocOp::create(builder, location, type, zero);
    localFailure = sim::SimRefAllocOp::create(builder, location, type, zero);
  }

  // Every ##1 storage is an exact count of still-pending attempts. Complete
  // those attempts in the Final phase with the same directive defaults as
  // the existing aggregate monitors: sequence properties are weak for
  // assert/assume and strong for cover-property/restrict unless explicitly
  // qualified. A weak cover-sequence has separate per-match accounting and
  // intentionally remains outside this executable slice.
  bool weakCompletion = usesWeakSequenceCompletion();
  // A pending antecedent completes vacuously.
  SmallVector<Value> endCounts;
  if (!weakCompletion || !coverSequence)
    for (auto [storage, stage] :
         llvm::zip_equal(tokenStorages, multiClockSequence.stages))
      if (storage && !stage.antecedent)
        endCounts.push_back(storage);
  llvm::append_range(endCounts, conjunctionCounts);
  StringRef completionTag =
      weakCompletion ? "multiclock_weak" : "multiclock_strong";
  if (failed(outlineCountedEndOfSimulation(
          endCounts, {}, weakCompletion, completionTag,
          sequenceCompletionSource ? sequenceCompletionSource : property)))
    return failure();

  Block *wait = unit.addBlock();
  Block *drain = unit.addBlock();
  Block *process = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  SmallVector<Value> waitValues(clockHandles.begin(), clockHandles.end());
  llvm::append_range(waitValues, conditionHandles);
  sim::SimSuspendClockSetOp::create(
      builder, location, waitValues,
      builder.getI32IntegerAttr(conditionHandles.size()),
      builder.getDenseI32ArrayAttr(edges),
      builder.getDenseI32ArrayAttr(conditionIndices), DenseI32ArrayAttr{},
      builder.getI64IntegerAttr(occurrenceSite), UnitAttr{}, UnitAttr{},
      schedule::ContinuationSiteAttr{},
      sim::EventRegionAttr::get(function.getContext(),
                                sim::EventRegion::Observed),
      drain);

  unit.setCurrent(drain);
  Value context = function.getBody().front().getArgument(0);
  Value cohort = sim::SimClockOccurrenceConsumeOp::create(
      builder, location, builder.getI64Type(), context,
      builder.getI64IntegerAttr(occurrenceSite));
  Value hasCohort = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, cohort, zero);
  cf::CondBranchOp::create(builder, location, hasCohort, process, ValueRange{},
                           wait, ValueRange{});

  unit.setCurrent(process);
  // IEEE 1800-2023 20.11 (LRM 42096–42104) kills all live attempts.
  // Clear every clock destination's pending tokens before this cohort
  // consumes them, even if $asserton ran after the kill.
  SmallVector<Value> liveStorages(tokenStorages.begin(), tokenStorages.end());
  llvm::append_range(liveStorages, conjunctionCounts);
  llvm::append_range(liveStorages, freshStorages);
  if (failed(cancelKilledSample(liveStorages, allQueues)))
    return failure();
  if (localMonitor) {
    sim::SimRefStoreOp::create(builder, location, zero, localSuccess);
    sim::SimRefStoreOp::create(builder, location, zero, localFailure);
  }
  for (auto [index, condition] : llvm::enumerate(blockEventConditions)) {
    if (!condition)
      continue;
    FailureOr<Value> value = unit.lowerExpression(condition);
    if (failed(value))
      return failure();
    FailureOr<Value> truth =
        unit.truthValue(*value, getSemanticLocation(condition));
    if (failed(truth))
      return failure();
    Value others = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(~(uint64_t{1} << index)));
    cohort = arith::SelectOp::create(
        builder, location, *truth, cohort,
        arith::AndIOp::create(builder, location, cohort, others));
  }
  // IEEE 1800-2023 16.13.1: a clock that ticks in the time step of an end
  // point overlaps it, in whichever region iteration its edge arrives, and is
  // not strictly subsequent to it. `ticked` holds the clocks that have ticked
  // in this time step.
  Value now = sim::SimTimeNowOp::create(builder, location, builder.getI64Type(),
                                        context);
  Value sameStep = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, now,
      sim::SimRefLoadOp::create(builder, location, stateType, stepStorage));
  sim::SimRefStoreOp::create(builder, location, now, stepStorage);
  auto loadInStep = [&](Value storage) -> Value {
    return arith::SelectOp::create(
        builder, location, sameStep,
        sim::SimRefLoadOp::create(builder, location, stateType, storage), zero);
  };
  Value ticked = arith::OrIOp::create(builder, location,
                                      loadInStep(tickedStorage), cohort);
  sim::SimRefStoreOp::create(builder, location, ticked, tickedStorage);
  SmallVector<Value, 8> freshCounts(freshStorages.size());
  for (auto [count, storage] : llvm::zip_equal(freshCounts, freshStorages))
    if (storage)
      count = loadInStep(storage);
  auto bitPresent = [&](Value mask, unsigned index) -> Value {
    Value bit = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << index));
    Value selected = arith::AndIOp::create(builder, location, mask, bit);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 selected, zero);
  };
  // Whether each stage's clock ticks in this cohort, and whether it has
  // ticked in this time step.
  SmallVector<Value, 8> present;
  SmallVector<Value, 8> overlaps;
  for (unsigned index : stageClockIndices) {
    present.push_back(bitPresent(cohort, index));
    overlaps.push_back(bitPresent(ticked, index));
  }

  if (localMonitor) {
    // IEEE 1800-2023 16.13.7 (LRM 30969–30982) initializes locals
    // at the leading clock. Keep each attempt's values through its handoff.
    // Process old destination queues in reverse route order, so payloads
    // added by this cohort cannot consume its strictly-later clock.
    Value one = arith::ConstantIntOp::create(builder, location, 1, 64);
    auto increment = [&](Value &count, Value amount) {
      count = arith::AddIOp::create(builder, location, count, amount);
    };
    auto queuePayload = [&](size_t index, ArrayRef<Value> payload) {
      for (auto [queue, value] : llvm::zip_equal(payloadQueues[index], payload))
        sim::SimQueuePushBackOp::create(builder, location, queue, value);
      Value storage = tokenStorages[index];
      Value count =
          sim::SimRefLoadOp::create(builder, location, stateType, storage);
      increment(count, one);
      sim::SimRefStoreOp::create(builder, location, count, storage);
      if (Value fresh = freshStorages[index]) {
        Value begun =
            sim::SimRefLoadOp::create(builder, location, stateType, fresh);
        increment(begun, one);
        sim::SimRefStoreOp::create(builder, location, begun, fresh);
      }
    };
    for (auto [count, storage] : llvm::zip_equal(freshCounts, freshStorages))
      if (storage)
        sim::SimRefStoreOp::create(builder, location, count, storage);
    auto runFrom = [&](size_t first,
                       SmallVector<Value> payload) -> LogicalResult {
      Block *end = unit.addBlock();
      for (size_t index = first; index != multiClockSequence.stages.size();
           ++index) {
        const MultiClockSequenceStage &stage = multiClockSequence.stages[index];
        if (index != first && stage.delay != 0) {
          if (stage.delay == MultiClockSequenceStage::kAtOrAfterTick) {
            Block *defer = unit.addBlock();
            Block *current = unit.addBlock();
            cf::CondBranchOp::create(builder, location, overlaps[index],
                                     current, ValueRange{}, defer,
                                     ValueRange{});
            unit.setCurrent(defer);
            queuePayload(index, payload);
            unit.emitBranch(end);
            unit.setCurrent(current);
          } else {
            queuePayload(index, payload);
            unit.emitBranch(end);
            unit.setCurrent(end);
            return success();
          }
        }
        llvm::SaveAndRestore<bool> sampled(sampleAssertionValues, true);
        llvm::SaveAndRestore<Operation *> sampledClock(activeSampledClock,
                                                       stage.clock);
        bindLocals(payload);
        Value matches = index == first ? present[index] : overlaps[index];
        for (Operation *predicate : stage.predicates) {
          FailureOr<Value> value = unit.lowerExpression(predicate);
          if (failed(value))
            return failure();
          FailureOr<Value> truth =
              unit.truthValue(*value, getSemanticLocation(predicate));
          if (failed(truth))
            return failure();
          matches = arith::AndIOp::create(builder, location, matches, *truth);
        }
        Block *matched = unit.addBlock();
        Block *missed = unit.addBlock();
        cf::CondBranchOp::create(builder, location, matches, matched,
                                 ValueRange{}, missed, ValueRange{});
        unit.setCurrent(missed);
        Value result = stage.antecedent ? localSuccess : localFailure;
        Value count =
            sim::SimRefLoadOp::create(builder, location, stateType, result);
        increment(count, one);
        sim::SimRefStoreOp::create(builder, location, count, result);
        unit.emitBranch(end);
        unit.setCurrent(matched);
        FailureOr<SmallVector<Value>> updated =
            applyMatchItems(stage.matchItems, std::move(payload));
        if (failed(updated))
          return failure();
        payload = std::move(*updated);
      }
      Value count =
          sim::SimRefLoadOp::create(builder, location, stateType, localSuccess);
      sim::SimRefStoreOp::create(
          builder, location,
          arith::AddIOp::create(builder, location, count, one), localSuccess);
      unit.emitBranch(end);
      unit.setCurrent(end);
      return success();
    };
    for (size_t index = multiClockSequence.stages.size(); index-- > 0;) {
      if (!tokenStorages[index])
        continue;
      Block *drainPayloads = unit.addBlock();
      Block *evaluate = unit.addBlock();
      Block *after = unit.addBlock();
      drainPayloads->addArgument(stateType, location);
      Value count = sim::SimRefLoadOp::create(builder, location, stateType,
                                              tokenStorages[index]);
      // The queue holds the attempts of this time step last.
      if (freshCounts[index])
        count =
            arith::SubIOp::create(builder, location, count, freshCounts[index]);
      Value amount = arith::SelectOp::create(builder, location, present[index],
                                             count, zero);
      cf::BranchOp::create(builder, location, drainPayloads,
                           ValueRange{amount});
      unit.setCurrent(drainPayloads);
      Value left = drainPayloads->getArgument(0);
      Value pending = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, left, zero);
      cf::CondBranchOp::create(builder, location, pending, evaluate,
                               ValueRange{}, after, ValueRange{});
      unit.setCurrent(evaluate);
      Value next = arith::SubIOp::create(builder, location, left, one);
      Value waiting = sim::SimRefLoadOp::create(builder, location, stateType,
                                                tokenStorages[index]);
      sim::SimRefStoreOp::create(
          builder, location,
          arith::SubIOp::create(builder, location, waiting, one),
          tokenStorages[index]);
      SmallVector<Value> payload;
      for (auto [queue, local] : llvm::zip_equal(payloadQueues[index], locals))
        payload.push_back(sim::SimQueuePopOp::create(builder, location,
                                                     local.type, queue, next));
      if (failed(runFrom(index, std::move(payload))))
        return failure();
      cf::BranchOp::create(builder, location, drainPayloads, ValueRange{next});
      unit.setCurrent(after);
    }
    Value enabled = bitPresent(cohort, sourceClockIndex);
    if (Value control = queryAttemptEnabled(enabled))
      enabled = arith::AndIOp::create(builder, location, enabled, control);
    Block *launch = unit.addBlock();
    Block *report = unit.addBlock();
    cf::CondBranchOp::create(builder, location, enabled, launch, ValueRange{},
                             report, ValueRange{});
    unit.setCurrent(launch);
    FailureOr<SmallVector<Value>> payload = initializeLocals();
    if (failed(payload))
      return failure();
    if (multiClockSequence.stages.front().delay == 1)
      queuePayload(0, *payload);
    else if (failed(runFrom(0, std::move(*payload))))
      return failure();
    unit.emitBranch(report);

    unit.setCurrent(report);
    scheduleCount(
        sim::SimRefLoadOp::create(builder, location, stateType, localSuccess),
        true);
    scheduleCount(
        sim::SimRefLoadOp::create(builder, location, stateType, localFailure),
        false);
    cf::BranchOp::create(builder, location, drain);
    return success();
  }

  SmallVector<Value, 8> stageMatches;
  for (const MultiClockSequenceStage &stage : multiClockSequence.stages) {
    bool savedSampleAssertionValues = sampleAssertionValues;
    Operation *savedSampledClock = activeSampledClock;
    sampleAssertionValues = true;
    activeSampledClock = stage.clock;
    Value matches = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    for (Operation *predicate : stage.predicates) {
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value)) {
        sampleAssertionValues = savedSampleAssertionValues;
        activeSampledClock = savedSampledClock;
        return failure();
      }
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(truth)) {
        sampleAssertionValues = savedSampleAssertionValues;
        activeSampledClock = savedSampledClock;
        return failure();
      }
      matches = arith::AndIOp::create(builder, location, matches, *truth);
    }
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
    stageMatches.push_back(matches);
  }

  Value successCount = zero;
  Value failureCount = zero;
  SmallVector<Value, 8> nextAmounts(multiClockSequence.stages.size(), zero);
  SmallVector<Value, 8> nextFreshCounts(freshCounts);
  auto add = [&](Value &destination, Value amount) {
    destination = arith::AddIOp::create(builder, location, destination, amount);
  };
  auto selectAmount = [&](Value condition, Value amount) -> Value {
    return arith::SelectOp::create(builder, location, condition, amount, zero);
  };
  // Attempts that fail at `stage`; an antecedent mismatch is vacuous.
  auto addMismatch = [&](size_t stage, Value amount) {
    add(multiClockSequence.stages[stage].antecedent ? successCount
                                                    : failureCount,
        amount);
  };
  // IEEE 1800-2023 16.13.2 (LRM 30441–30469) starts both
  // conjuncts at the first later tick of their respective clocks. An
  // attempt retains only those branches that have yet to see their tick.
  SmallVector<Value, bothConjuncts> nextConjunctionCounts(
      conjunctionCounts.size(), zero);
  if (!conjunctionCounts.empty()) {
    Value trueValue = arith::ConstantIntOp::create(builder, location, 1, 1);
    for (unsigned waiting = 1; waiting <= bothConjuncts; ++waiting) {
      Value count = sim::SimRefLoadOp::create(builder, location, stateType,
                                              conjunctionCounts[waiting - 1]);
      if (waiting == bothConjuncts) {
        count =
            arith::SubIOp::create(builder, location, count, freshCounts.back());
        add(nextConjunctionCounts.back(), freshCounts.back());
      }
      Value valid = trueValue;
      SmallVector<Value, conjunctionOperands> remains;
      for (unsigned branch = 0; branch < conjunctionOperands; ++branch) {
        unsigned bit = 1u << branch;
        if (!(waiting & bit)) {
          remains.push_back(
              arith::ConstantIntOp::create(builder, location, 0, 1));
          continue;
        }
        size_t index = linearStageCount + branch;
        Value waitingForClock =
            arith::XOrIOp::create(builder, location, present[index], trueValue);
        remains.push_back(waitingForClock);
        Value branchValid = arith::OrIOp::create(
            builder, location, waitingForClock, stageMatches[index]);
        valid = arith::AndIOp::create(builder, location, valid, branchValid);
      }
      Value live = selectAmount(valid, count);
      add(failureCount, arith::SubIOp::create(builder, location, count, live));
      for (unsigned destination = 0; destination <= bothConjuncts;
           ++destination) {
        if ((destination & waiting) != destination)
          continue;
        Value moved = trueValue;
        for (unsigned branch = 0; branch < conjunctionOperands; ++branch) {
          Value selected = remains[branch];
          if (!(destination & (1u << branch)))
            selected =
                arith::XOrIOp::create(builder, location, selected, trueValue);
          moved = arith::AndIOp::create(builder, location, moved, selected);
        }
        Value &total =
            destination ? nextConjunctionCounts[destination - 1] : successCount;
        add(total, selectAmount(moved, live));
      }
    }
  }
  auto routeAfter = [&](size_t completed, Value amount) {
    for (size_t index = completed + 1; index < linearStageCount; ++index) {
      uint8_t delay = multiClockSequence.stages[index].delay;
      if (delay == 1) {
        add(nextAmounts[index], amount);
        add(nextFreshCounts[index], amount);
        return;
      }
      // At or after: wait for the clock unless it ticks in this time step.
      if (delay == MultiClockSequenceStage::kAtOrAfterTick) {
        Value current = selectAmount(overlaps[index], amount);
        add(nextAmounts[index],
            arith::SubIOp::create(builder, location, amount, current));
        amount = current;
      }
      Value eligible = arith::AndIOp::create(builder, location, overlaps[index],
                                             stageMatches[index]);
      Value matched = selectAmount(eligible, amount);
      addMismatch(index,
                  arith::SubIOp::create(builder, location, amount, matched));
      amount = matched;
    }
    if (nextConjunctionCounts.empty())
      add(successCount, amount);
    else {
      add(nextConjunctionCounts.back(), amount);
      add(nextFreshCounts.back(), amount);
    }
  };

  // Existing ##1 tokens see this cohort first, except those of this time step.
  // A token created by the source occurrence below cannot consume the same
  // cohort, which is the exact nearest-strictly-later rule rather than an
  // artifact of publication order.
  for (size_t index = 0; index < linearStageCount; ++index) {
    if (!tokenStorages[index])
      continue;
    Value amount = sim::SimRefLoadOp::create(builder, location, stateType,
                                             tokenStorages[index]);
    Value waiting = amount;
    if (freshCounts[index])
      waiting =
          arith::SubIOp::create(builder, location, amount, freshCounts[index]);
    Value consumed = selectAmount(present[index], waiting);
    Value retained = arith::SubIOp::create(builder, location, amount, consumed);
    add(nextAmounts[index], retained);
    Value matched = selectAmount(stageMatches[index], consumed);
    addMismatch(index,
                arith::SubIOp::create(builder, location, consumed, matched));
    routeAfter(index, matched);
  }

  Value oneAmount = arith::ConstantOp::create(builder, location, stateType,
                                              builder.getI64IntegerAttr(1));
  Value sourceTicked = bitPresent(cohort, sourceClockIndex);
  Value sourceAmount = selectAmount(sourceTicked, oneAmount);
  if (Value enabled = queryAttemptEnabled(sourceTicked))
    sourceAmount = selectAmount(enabled, sourceAmount);
  if (multiClockSequence.stages.front().delay == 1) {
    add(nextAmounts.front(), sourceAmount);
    add(nextFreshCounts.front(), sourceAmount);
  } else {
    Value eligible = arith::AndIOp::create(builder, location, present.front(),
                                           stageMatches.front());
    Value matched = selectAmount(eligible, sourceAmount);
    addMismatch(
        0, arith::SubIOp::create(builder, location, sourceAmount, matched));
    routeAfter(0, matched);
  }

  for (auto [index, storage] : llvm::enumerate(tokenStorages))
    if (storage)
      sim::SimRefStoreOp::create(builder, location, nextAmounts[index],
                                 storage);
  for (auto [storage, count] :
       llvm::zip_equal(conjunctionCounts, nextConjunctionCounts))
    sim::SimRefStoreOp::create(builder, location, count, storage);
  for (auto [storage, count] : llvm::zip_equal(freshStorages, nextFreshCounts))
    if (storage)
      sim::SimRefStoreOp::create(builder, location, count, storage);
  scheduleCount(successCount, true);
  scheduleCount(failureCount, false);
  cf::BranchOp::create(builder, location, drain);
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerLocalMonitor() {
  if (failed(prepareAssertionLocals()))
    return failure();
  llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation, true);
  // A deterministic fixed sequence has at most one live attempt at each
  // age. Keep one typed cell per (local, consequent age) and per live
  // antecedent age after age zero. Processing ages from oldest to youngest
  // below prevents a newly advanced value from overwriting the value
  // consumed by an older attempt in the same Observed region.
  size_t consequentLocalAgeCount = sequence.ages.size();
  size_t antecedentLocalAgeCount =
      implication ? antecedentSequence.ages.size() - 1 : 0;
  size_t localAgeCount = consequentLocalAgeCount + antecedentLocalAgeCount;
  auto antecedentLocalAge = [&](uint64_t age) {
    assert(implication && age > 0 && age < antecedentSequence.ages.size());
    return consequentLocalAgeCount + age - 1;
  };
  SmallVector<SmallVector<Value>> ageLocals(locals.size());
  for (auto [local, cells] : llvm::zip_equal(locals, ageLocals)) {
    Value initial = createDefaultValue(builder, location, local.type);
    if (!initial)
      return emitError(location)
                 << "cannot materialize assertion local type " << local.type,
             failure();
    for (size_t age = 0; age < localAgeCount; ++age)
      cells.push_back(sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), local.type), initial));
  }

  auto loadLocals = [&](uint64_t age) {
    SmallVector<Value> result;
    for (auto [local, cells] : llvm::zip_equal(locals, ageLocals))
      result.push_back(
          sim::SimRefLoadOp::create(builder, location, local.type, cells[age]));
    return result;
  };
  auto storeLocals = [&](uint64_t age, ArrayRef<Value> localValues) {
    for (auto [cells, value] : llvm::zip_equal(ageLocals, localValues))
      sim::SimRefStoreOp::create(builder, location, value, cells[age]);
  };
  auto evaluatePredicates =
      [&](const FixedSequenceAge &age,
          ArrayRef<Value> localValues) -> FailureOr<Value> {
    bindLocals(localValues);
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      return unit.truthValue(*value, getSemanticLocation(predicate));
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
      Value negated = arith::XOrIOp::create(
          builder, location, *truth,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };
  // The action state ($assertvacuousoff, $assertpassoff, $assertfailoff of
  // IEEE 1800-2023 20.11) read at the sampling tick; it gates each report by
  // class.
  Value localActionState;
  auto reportFailure = [&](Value enabled, Value matches) -> LogicalResult {
    Value fails = arith::AndIOp::create(
        builder, location, enabled,
        arith::XOrIOp::create(
            builder, location, matches,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    fails = gateActionResult(fails, localActionState, /*reportedPassed=*/false,
                             /*vacuous=*/false);
    if (!observable)
      return success();
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, fails, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    scheduleResult(false);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
    return success();
  };
  auto reportSuccess = [&] {
    if (!localActionState) {
      scheduleResult(true);
      return;
    }
    // A match of the attempt's sequence is a nonvacuous pass (16.14.8).
    Value permitted = gateActionResult(
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)),
        localActionState, /*reportedPassed=*/true, /*vacuous=*/false);
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, permitted, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    scheduleResult(true);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
  };
  auto reportAntecedentFailure = [&](Value enabled,
                                     Value matches) -> LogicalResult {
    if (!shouldScheduleResult(!followedBy))
      return success();
    Value fails = arith::AndIOp::create(
        builder, location, enabled,
        arith::XOrIOp::create(
            builder, location, matches,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    sim::mark<sim::metadata::ImplicationAntecedentFailure>(
        fails.getDefiningOp());
    fails = gateActionResult(fails, localActionState,
                             /*reportedPassed=*/!followedBy,
                             /*vacuous=*/!followedBy);
    if (!observable)
      return success();
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, fails, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    scheduleResult(!followedBy);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
    return success();
  };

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
  localActionState = queryActionState();
  Value state;
  if (!killEpochStorage)
    state = stateStorage ? sim::SimRefLoadOp::create(builder, location,
                                                     stateType, stateStorage)
                         : zero;
  if (failed(cancelDisabledSample(wait, fixedStateStorages)))
    return failure();
  if (failed(cancelKilledSample(fixedStateStorages)))
    return failure();
  if (killEpochStorage)
    state = stateStorage ? sim::SimRefLoadOp::create(builder, location,
                                                     stateType, stateStorage)
                         : zero;

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  Value nextState = zero;
  auto launchConsequent = [&](Value triggered, SmallVector<Value> localValues,
                              Value baseState) -> FailureOr<Value> {
    if (nonoverlapped) {
      storeLocals(0, localValues);
      Value startMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(1));
      Value started = arith::SelectOp::create(builder, location, triggered,
                                              startMask, zero);
      return arith::OrIOp::create(builder, location, baseState, started)
          .getResult();
    }

    FailureOr<Value> first =
        evaluatePredicates(sequence.ages.front(), localValues);
    if (failed(first) || failed(reportFailure(triggered, *first)))
      return failure();
    Value matched = arith::AndIOp::create(builder, location, triggered, *first);
    Block *firstMatched = unit.addBlock();
    Block *afterFirst = unit.addBlock();
    afterFirst->addArgument(stateType, location);
    cf::CondBranchOp::create(builder, location, matched, firstMatched,
                             ValueRange{}, afterFirst, ValueRange{baseState});
    unit.setCurrent(firstMatched);
    FailureOr<SmallVector<Value>> updated =
        applyMatchItems(sequence.ages.front().matchItems, localValues);
    if (failed(updated))
      return failure();
    Value matchedState = baseState;
    if (sequence.ages.size() == 1) {
      reportSuccess();
    } else {
      storeLocals(1, *updated);
      Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(2));
      matchedState =
          arith::OrIOp::create(builder, location, baseState, nextMask);
    }
    cf::BranchOp::create(builder, location, afterFirst,
                         ValueRange{matchedState});
    unit.setCurrent(afterFirst);
    return afterFirst->getArgument(0);
  };

  uint64_t firstActiveAge = implication && nonoverlapped ? 0 : 1;
  for (uint64_t cursor = sequence.ages.size(); cursor-- > firstActiveAge;) {
    uint64_t age = cursor;
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value presentBits = arith::AndIOp::create(builder, location, state, mask);
    Value active = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, presentBits, zero);
    SmallVector<Value> ageLocals = loadLocals(age);
    FailureOr<Value> matches =
        evaluatePredicates(sequence.ages[age], ageLocals);
    if (failed(matches) || failed(reportFailure(active, *matches)))
      return failure();
    Value advances = arith::AndIOp::create(builder, location, active, *matches);
    Block *matched = unit.addBlock();
    Block *continued = unit.addBlock();
    cf::CondBranchOp::create(builder, location, advances, matched, ValueRange{},
                             continued, ValueRange{});
    unit.setCurrent(matched);
    FailureOr<SmallVector<Value>> updated =
        applyMatchItems(sequence.ages[age].matchItems, ageLocals);
    if (failed(updated))
      return failure();
    if (age + 1 == sequence.ages.size())
      reportSuccess();
    else
      storeLocals(age + 1, *updated);
    unit.emitBranch(continued);
    unit.setCurrent(continued);
    if (age + 1 != sequence.ages.size()) {
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      Value advancedBit =
          arith::SelectOp::create(builder, location, advances, nextMask, zero);
      nextState =
          arith::OrIOp::create(builder, location, nextState, advancedBit);
    }
  }

  // Antecedent attempts use the high portion of the same state word as the
  // ordinary deterministic monitor. Local values travel in parallel typed
  // cells. Process the oldest antecedent first so a same-clock terminal can
  // launch the consequent without clobbering an older consequent attempt.
  if (implication && antecedentSequence.ages.size() > 1) {
    uint64_t antecedentBase = sequence.ages.size();
    for (uint64_t cursor = antecedentSequence.ages.size(); cursor-- > 1;) {
      uint64_t age = cursor;
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (antecedentBase + age)));
      Value presentBits = arith::AndIOp::create(builder, location, state, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, presentBits, zero);
      SmallVector<Value> ageLocals = loadLocals(antecedentLocalAge(age));
      FailureOr<Value> matches =
          evaluatePredicates(antecedentSequence.ages[age], ageLocals);
      if (failed(matches) || failed(reportAntecedentFailure(active, *matches)))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      sim::mark<sim::metadata::ImplicationAntecedent>(advances.getDefiningOp());
      Block *matched = unit.addBlock();
      Block *continued = unit.addBlock();
      continued->addArgument(stateType, location);
      cf::CondBranchOp::create(builder, location, advances, matched,
                               ValueRange{}, continued, ValueRange{nextState});
      unit.setCurrent(matched);
      FailureOr<SmallVector<Value>> updated =
          applyMatchItems(antecedentSequence.ages[age].matchItems, ageLocals);
      if (failed(updated))
        return failure();
      Value advancedState = nextState;
      if (age + 1 == antecedentSequence.ages.size()) {
        FailureOr<Value> launched =
            launchConsequent(advances, *updated, nextState);
        if (failed(launched))
          return failure();
        advancedState = *launched;
      } else {
        storeLocals(antecedentLocalAge(age + 1), *updated);
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1}
                                      << (antecedentBase + age + 1)));
        advancedState =
            arith::OrIOp::create(builder, location, nextState, nextMask);
      }
      cf::BranchOp::create(builder, location, continued,
                           ValueRange{advancedState});
      unit.setCurrent(continued);
      nextState = continued->getArgument(0);
    }
  }

  Block *afterStart = unit.addBlock();
  afterStart->addArgument(stateType, location);
  ensureAttemptEnabled(attemptEnabled);
  if (attemptEnabled) {
    Block *evaluateStart = unit.addBlock();
    cf::CondBranchOp::create(builder, location, attemptEnabled, evaluateStart,
                             ValueRange{}, afterStart, ValueRange{nextState});
    unit.setCurrent(evaluateStart);
  }

  FailureOr<SmallVector<Value>> initialLocals = initializeLocals();
  if (failed(initialLocals))
    return failure();
  FailureOr<Value> starts =
      implication
          ? evaluatePredicates(antecedentSequence.ages.front(), *initialLocals)
          : evaluatePredicates(sequence.ages.front(), *initialLocals);
  if (failed(starts))
    return failure();
  Value one = arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(true));
  if ((!implication && failed(reportFailure(one, *starts))) ||
      (implication && failed(reportAntecedentFailure(one, *starts))))
    return failure();

  Block *startMatched = unit.addBlock();
  cf::CondBranchOp::create(builder, location, *starts, startMatched,
                           ValueRange{}, afterStart, ValueRange{nextState});
  unit.setCurrent(startMatched);
  SmallVector<Value> startLocals = *initialLocals;
  if (implication) {
    FailureOr<SmallVector<Value>> updated = applyMatchItems(
        antecedentSequence.ages.front().matchItems, startLocals);
    if (failed(updated))
      return failure();
    startLocals = std::move(*updated);
  }
  Value startedState = nextState;
  if (implication && antecedentSequence.ages.size() > 1) {
    storeLocals(antecedentLocalAge(1), startLocals);
    uint64_t antecedentBit = sequence.ages.size() + 1;
    Value startMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << antecedentBit));
    startedState =
        arith::OrIOp::create(builder, location, nextState, startMask);
  } else if (implication) {
    FailureOr<Value> launched =
        launchConsequent(*starts, startLocals, nextState);
    if (failed(launched))
      return failure();
    startedState = *launched;
  } else {
    FailureOr<SmallVector<Value>> updated =
        applyMatchItems(sequence.ages.front().matchItems, startLocals);
    if (failed(updated))
      return failure();
    if (sequence.ages.size() == 1) {
      reportSuccess();
    } else {
      storeLocals(1, *updated);
      Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(2));
      startedState =
          arith::OrIOp::create(builder, location, nextState, nextMask);
    }
  }
  cf::BranchOp::create(builder, location, afterStart, ValueRange{startedState});
  unit.setCurrent(afterStart);
  nextState = afterStart->getArgument(0);
  if (stateStorage)
    sim::SimRefStoreOp::create(builder, location, nextState, stateStorage);
  cf::BranchOp::create(builder, location, wait);
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerSingleClockMonitor() {
  Block *wait = unit.addBlock();
  Block *sample = unit.addBlock();
  unit.emitBranch(wait);
  unit.setCurrent(wait);
  if (failed(unit.emitEventSuspend(clock, sample)))
    return failure();
  // The clock occurrence samples in Preponed; bounded evaluation and monitor
  // bookkeeping resume in Observed.
  wait->getTerminator()->setAttr(
      "resume_region",
      sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
  unit.beginSampledTick(sample);
  Value attemptEnabled = queryAttemptEnabledForCoverage();
  emitEvaluationCoverageHit(attemptEnabled);
  Value state = zero;
  if (stateStorage && !killEpochStorage)
    state =
        sim::SimRefLoadOp::create(builder, location, stateType, stateStorage);
  if (failed(cancelDisabledSample(wait, fixedStateStorages)))
    return failure();
  if (failed(cancelKilledSample(fixedStateStorages)))
    return failure();
  if (stateStorage && killEpochStorage)
    state =
        sim::SimRefLoadOp::create(builder, location, stateType, stateStorage);

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  ensureAttemptEnabled(attemptEnabled);
  Value currentActionState = queryActionState();
  SmallVector<Value, 3> capturedActionStates;
  SmallVector<Value, 3> nextCapturedActionStates;
  capturedActionStates.reserve(attemptActionStateStorages.size());
  nextCapturedActionStates.reserve(attemptActionStateStorages.size());
  for (Value storage : attemptActionStateStorages) {
    Value captured =
        sim::SimRefLoadOp::create(builder, location, stateType, storage);
    sim::mark<sim::metadata::ConcurrentAttemptActionStateLoad>(
        captured.getDefiningOp());
    capturedActionStates.push_back(captured);
    nextCapturedActionStates.push_back(zero);
  }
  auto actionClassIndex = [](bool reportedPassed, bool vacuous) -> unsigned {
    return reportedPassed ? (vacuous ? 1u : 0u) : 2u;
  };
  auto capturedActionPermission = [&](unsigned actionClass,
                                      uint64_t age) -> Value {
    if (capturedActionStates.empty())
      return {};
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value bits = arith::AndIOp::create(builder, location,
                                       capturedActionStates[actionClass], mask);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 bits, zero);
  };
  SmallVector<Value, 3> currentActionPermissions;
  if (!attemptActionStateStorages.empty()) {
    assert(currentActionState && "captured action state requires a query");
    currentActionPermissions.reserve(3);
    for (int32_t mask : {1, 2, 4}) {
      Value selected = arith::AndIOp::create(
          builder, location, currentActionState,
          arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                    builder.getI32IntegerAttr(mask)));
      currentActionPermissions.push_back(arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, selected,
          arith::ConstantOp::create(builder, location, builder.getI32Type(),
                                    builder.getI32IntegerAttr(0))));
    }
  }
  auto routeCapturedAction = [&](Value advances, uint64_t sourceAge,
                                 uint64_t targetAge) {
    if (capturedActionStates.empty())
      return;
    Value targetMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << targetAge));
    for (unsigned actionClass = 0; actionClass != 3; ++actionClass) {
      Value permitted = capturedActionPermission(actionClass, sourceAge);
      Value carries =
          arith::AndIOp::create(builder, location, advances, permitted);
      Value carriedBit =
          arith::SelectOp::create(builder, location, carries, targetMask, zero);
      sim::set<sim::metadata::ConcurrentAttemptActionStateNext>(
          carriedBit.getDefiningOp(), builder.getI64IntegerAttr(actionClass));
      nextCapturedActionStates[actionClass] = arith::OrIOp::create(
          builder, location, nextCapturedActionStates[actionClass], carriedBit);
    }
  };
  auto startCapturedAction = [&](Value starts, uint64_t targetAge) {
    if (currentActionPermissions.empty())
      return;
    Value targetMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << targetAge));
    for (unsigned actionClass = 0; actionClass != 3; ++actionClass) {
      Value carries = arith::AndIOp::create(
          builder, location, starts, currentActionPermissions[actionClass]);
      Value carriedBit =
          arith::SelectOp::create(builder, location, carries, targetMask, zero);
      sim::set<sim::metadata::ConcurrentAttemptActionStateNext>(
          carriedBit.getDefiningOp(), builder.getI64IntegerAttr(actionClass));
      nextCapturedActionStates[actionClass] = arith::OrIOp::create(
          builder, location, nextCapturedActionStates[actionClass], carriedBit);
    }
  };
  llvm::DenseMap<Operation *, Value> predicateCache;
  auto conditionalResult = [&](Value condition, bool passed,
                               bool alreadyReported = false,
                               bool vacuous = false,
                               std::optional<uint64_t> capturedActionAge =
                                   std::nullopt) -> LogicalResult {
    if (!observable)
      return success();
    bool reportedPassed =
        alreadyReported ? passed : (temporalNegation ? !passed : passed);
    if (capturedActionAge && !capturedActionStates.empty()) {
      Value permitted = capturedActionPermission(
          actionClassIndex(reportedPassed, vacuous), *capturedActionAge);
      condition =
          gateActionPermission(condition, permitted, reportedPassed, vacuous);
    } else {
      condition = gateActionResult(condition, currentActionState,
                                   reportedPassed, vacuous);
    }
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, condition, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    if (alreadyReported)
      scheduleReportedResult(passed);
    else
      scheduleResult(passed);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
    return success();
  };
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      Value truth;
      auto found = predicateCache.find(predicate);
      if (found != predicateCache.end()) {
        truth = found->second;
      } else {
        FailureOr<Value> value = unit.lowerExpression(predicate);
        if (failed(value))
          return failure();
        FailureOr<Value> converted =
            unit.truthValue(*value, getSemanticLocation(predicate));
        if (failed(converted))
          return failure();
        truth = *converted;
        predicateCache[predicate] = truth;
      }
      return truth;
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
      Value negated = arith::XOrIOp::create(
          builder, location, *truth,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };

  if (abort) {
    // All four abort operators use the ordinary assertion-sampled value of
    // their Boolean condition. Async versus sync controls whether additional
    // time slots are observed, not the value domain at a property clock.
    FailureOr<Value> condition = unit.lowerExpression(abortCondition);
    if (failed(condition))
      return failure();
    FailureOr<Value> sampled =
        unit.truthValue(*condition, getSemanticLocation(abortCondition));
    if (failed(sampled))
      return failure();
    Value aborts = *sampled;
    bool accepted =
        abort.getAction() == semantic::SVAssertionAbortAction::Accept;
    bool reportedPassed = temporalNegationOutsideAbort ? !accepted : accepted;
    Block *aborted = unit.addBlock();
    Block *evaluate = unit.addBlock();
    cf::CondBranchOp::create(builder, location, aborts, aborted, ValueRange{},
                             evaluate, ValueRange{});
    unit.setCurrent(aborted);
    // Every live state bit represents one independent property attempt. Abort
    // each exactly once, then include the attempt that starts on this clock.
    // The abort result is vacuous and an enclosing temporal negation flips
    // its truth. Cover-property pass actions execute for every resulting
    // success, including the attempt starting now.
    if (shouldScheduleReportedResult(reportedPassed)) {
      for (uint64_t age = 1; age < sequence.ages.size(); ++age) {
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value presentBits =
            arith::AndIOp::create(builder, location, state, mask);
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, presentBits, zero);
        if (failed(conditionalResult(active, reportedPassed,
                                     /*alreadyReported=*/true,
                                     /*vacuous=*/true)))
          return failure();
      }
      Value current =
          attemptEnabled ? attemptEnabled
                         : arith::ConstantOp::create(builder, location,
                                                     builder.getI1Type(),
                                                     builder.getBoolAttr(true));
      if (failed(conditionalResult(current, reportedPassed,
                                   /*alreadyReported=*/true,
                                   /*vacuous=*/true)))
        return failure();
    }
    if (stateStorage)
      sim::SimRefStoreOp::create(builder, location, zero, stateStorage);
    cf::BranchOp::create(builder, location, wait);
    unit.setCurrent(evaluate);
  }

  Value nextState = zero;
  uint64_t firstActiveAge = implication && nonoverlapped ? 0 : 1;
  for (uint64_t age = firstActiveAge; age < sequence.ages.size(); ++age) {
    Value mask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(uint64_t{1} << age));
    Value presentBits = arith::AndIOp::create(builder, location, state, mask);
    Value active = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, presentBits, zero);
    FailureOr<Value> matches = evaluateAge(sequence.ages[age]);
    if (failed(matches))
      return failure();
    Value fails = arith::AndIOp::create(
        builder, location, active,
        arith::XOrIOp::create(
            builder, location, *matches,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    if (failed(conditionalResult(fails, false,
                                 /*alreadyReported=*/false,
                                 /*vacuous=*/false, age)))
      return failure();
    Value advances = arith::AndIOp::create(builder, location, active, *matches);
    if (age + 1 == sequence.ages.size()) {
      if (failed(conditionalResult(advances, true,
                                   /*alreadyReported=*/false,
                                   sequence.vacuousSuccess, age)))
        return failure();
    } else {
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      Value advancedBit =
          arith::SelectOp::create(builder, location, advances, nextMask, zero);
      nextState =
          arith::OrIOp::create(builder, location, nextState, advancedBit);
      routeCapturedAction(advances, age, age + 1);
    }
  }

  auto launchConsequent = [&](Value triggered) -> LogicalResult {
    if (nonoverlapped) {
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(1));
      Value started = arith::SelectOp::create(builder, location, triggered,
                                              firstMask, zero);
      nextState = arith::OrIOp::create(builder, location, nextState, started);
      // Action-control tasks do not affect an already executing attempt
      // (IEEE 1800-2023 20.11, LRM 42105–42127). Carry the permissions
      // through the clock separating the antecedent from the consequent.
      startCapturedAction(triggered, 0);
      return success();
    }

    FailureOr<Value> first = evaluateAge(sequence.ages.front());
    if (failed(first))
      return failure();
    Value matched = arith::AndIOp::create(builder, location, triggered, *first);
    Value failedStart = arith::AndIOp::create(
        builder, location, triggered,
        arith::XOrIOp::create(
            builder, location, *first,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true))));
    if (failed(conditionalResult(failedStart, false)))
      return failure();
    if (sequence.ages.size() == 1)
      return conditionalResult(matched, true,
                               /*alreadyReported=*/false,
                               sequence.vacuousSuccess);
    Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                               builder.getI64IntegerAttr(2));
    Value started =
        arith::SelectOp::create(builder, location, matched, nextMask, zero);
    nextState = arith::OrIOp::create(builder, location, nextState, started);
    startCapturedAction(matched, 1);
    return success();
  };

  if (implication && antecedentSequence.ages.size() > 1) {
    uint64_t antecedentBase = sequence.ages.size();
    for (uint64_t age = 1; age < antecedentSequence.ages.size(); ++age) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (antecedentBase + age)));
      Value presentBits = arith::AndIOp::create(builder, location, state, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, presentBits, zero);
      FailureOr<Value> matches = evaluateAge(antecedentSequence.ages[age]);
      if (failed(matches))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      sim::mark<sim::metadata::ImplicationAntecedent>(advances.getDefiningOp());
      Value notMatches = arith::XOrIOp::create(
          builder, location, *matches,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      Value vacuous =
          arith::AndIOp::create(builder, location, active, notMatches);
      sim::mark<sim::metadata::ImplicationAntecedentFailure>(
          vacuous.getDefiningOp());
      if (shouldScheduleResult(!followedBy) &&
          failed(conditionalResult(vacuous, !followedBy,
                                   /*alreadyReported=*/false,
                                   /*vacuous=*/true)))
        return failure();
      if (age + 1 == antecedentSequence.ages.size()) {
        if (failed(launchConsequent(advances)))
          return failure();
      } else {
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1}
                                      << (antecedentBase + age + 1)));
        Value advancedBit = arith::SelectOp::create(builder, location, advances,
                                                    nextMask, zero);
        nextState =
            arith::OrIOp::create(builder, location, nextState, advancedBit);
      }
    }
  }

  FailureOr<Value> starts = implication
                                ? evaluateAge(antecedentSequence.ages.front())
                                : evaluateAge(sequence.ages.front());
  if (failed(starts))
    return failure();
  Value activeStart = gateNewAttempt(*starts, attemptEnabled);

  if (implication) {
    Value vacuous = arith::XOrIOp::create(
        builder, location, *starts,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    vacuous = gateNewAttempt(vacuous, attemptEnabled);
    // Implication succeeds vacuously when its antecedent is false. Followed-by
    // instead fails vacuously; temporal negation turns that result into a
    // vacuous success whose cover pass action must still execute.
    if (shouldScheduleResult(!followedBy) &&
        failed(conditionalResult(vacuous, !followedBy,
                                 /*alreadyReported=*/false,
                                 /*vacuous=*/true)))
      return failure();
    if (antecedentSequence.ages.size() == 1) {
      if (failed(launchConsequent(activeStart)))
        return failure();
    } else {
      uint64_t firstAntecedentAge = sequence.ages.size() + 1;
      Value firstMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << firstAntecedentAge));
      Value started = arith::SelectOp::create(builder, location, activeStart,
                                              firstMask, zero);
      nextState = arith::OrIOp::create(builder, location, nextState, started);
    }
  } else {
    // The age-zero attempt is evaluated directly every clock. Older attempts
    // are represented by the state bits handled above.
    Value failedStart = arith::XOrIOp::create(
        builder, location, *starts,
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    failedStart = gateNewAttempt(failedStart, attemptEnabled);
    if (failed(conditionalResult(failedStart, false)))
      return failure();
    if (sequence.ages.size() == 1) {
      if (failed(conditionalResult(activeStart, true,
                                   /*alreadyReported=*/false,
                                   sequence.vacuousSuccess)))
        return failure();
    } else {
      Value nextMask = arith::ConstantOp::create(builder, location, stateType,
                                                 builder.getI64IntegerAttr(2));
      Value started = arith::SelectOp::create(builder, location, activeStart,
                                              nextMask, zero);
      nextState = arith::OrIOp::create(builder, location, nextState, started);
      startCapturedAction(activeStart, 1);
    }
  }

  assert((!disableEndsAtStart || (nextState == zero && !stateStorage)) &&
         "an attempt without a disable watcher ends where it starts");
  if (stateStorage)
    sim::SimRefStoreOp::create(builder, location, nextState, stateStorage);
  for (auto [storage, nextCaptured] :
       llvm::zip_equal(attemptActionStateStorages, nextCapturedActionStates)) {
    auto stored =
        sim::SimRefStoreOp::create(builder, location, nextCaptured, storage);
    sim::mark<sim::metadata::ConcurrentAttemptActionStateStore>(stored);
  }
  cf::BranchOp::create(builder, location, wait);
  return success();
}

} // namespace talos::simlowering
