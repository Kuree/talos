//===- LowerUnitConcurrentProcedural.cpp - Procedural assertions, expect --===//
//
// The monitors of procedural concurrent assertions (a statement queues its
// attempt, the attempt runs it) and of expect statements.
//
//===----------------------------------------------------------------------===//

#include "ConcurrentAssertionLowering.h"

#include "LowerUnit.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"

#include <optional>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

LogicalResult ConcurrentAssertionLowering::lowerProceduralStatement() {
  // IEEE 1800-2023 20.11. Off prevents queuing new instances, but
  // cannot cancel an instance already queued. Test before evaluating
  // queue-time expressions, and save the kill epoch with the instance.
  Block *resume = nullptr;
  Value queuedKill;
  if (sim::has<sim::metadata::AssertionControlled>(op)) {
    auto id = sim::get<sim::metadata::AssertionControlTargetId>(op);
    if (!id || !id.getValue().isStrictlyPositive())
      return op.emitError("procedural assertion has no control ID");
    Value context = function.getBody().front().getArgument(0);
    Value enabled = sim::SimAssertionEnabledOp::create(
        builder, location, builder.getI1Type(), context, id);
    Block *queue = unit.addBlock();
    resume = unit.addBlock();
    cf::CondBranchOp::create(builder, location, enabled, queue, resume);
    unit.setCurrent(queue);
    if (sim::has<sim::metadata::AssertionKillControlled>(op))
      queuedKill = sim::SimAssertionKillEpochOp::create(
          builder, location, builder.getI64Type(), context, id);
  }

  // The queue epoch advances at every flush point once the whole process
  // is lowered (materializeProceduralAssertionFlushPoints).
  if (!proceduralAssertionEpoch) {
    Block &entry = function.getBody().front();
    OpBuilder entryBuilder = OpBuilder::atBlockBegin(&entry);
    Value initialEpoch = arith::ConstantOp::create(
        entryBuilder, location, entryBuilder.getI64Type(),
        entryBuilder.getI64IntegerAttr(0));
    proceduralAssertionEpoch = sim::SimRefAllocOp::create(
        entryBuilder, location,
        sim::RefType::get(function.getContext(), entryBuilder.getI64Type()),
        initialEpoch);
  }
  Value queuedEpoch = sim::SimRefLoadOp::create(
      builder, location, builder.getI64Type(), proceduralAssertionEpoch);
  std::string epochReferencePath =
      (function.getSymName() + ".$procedural_assertion_epoch.reference").str();
  std::string epochValuePath =
      (function.getSymName() + ".$procedural_assertion_epoch.value").str();

  // IEEE 1800-2017 16.14.6.1 freezes const expressions and automatic
  // variables when a procedural assertion is queued. Preserve those values
  // explicitly; ordinary static design values remain references so the
  // outlined attempt samples their Preponed snapshots below.
  SmallVector<std::pair<Operation *, Value>> frozenExpressions;
  llvm::StringMap<Value> frozenAutomaticValues;
  LogicalResult captureResult = success();
  auto referencedPath = [](Operation *expression) -> StringRef {
    if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
      return named.getReferencedPath();
    if (auto hierarchical =
            dyn_cast<semantic::SVHierarchicalValueExpressionOp>(expression))
      return hierarchical.getReferencedPath();
    return {};
  };
  op->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
    if (failed(captureResult))
      return WalkResult::interrupt();

    BoolAttr constCast = nested->getAttrOfType<BoolAttr>("is_const_cast");
    bool freeze = constCast && constCast.getValue();
    StringRef automaticPath;
    if (freeze) {
      SmallVector<Operation *> operands = getChildren(nested);
      if (operands.size() == 1) {
        StringRef path = referencedPath(operands.front());
        Value storage = lvalues.lookup(path);
        if (storage && !isStaticallyAllocatedOverrideTarget(storage))
          automaticPath = path;
      }
    }
    if (!freeze) {
      StringRef path = referencedPath(nested);
      if (!path.empty()) {
        Value storage = lvalues.lookup(path);
        freeze = storage && !isStaticallyAllocatedOverrideTarget(storage);
        if (freeze)
          automaticPath = path;
      }
    }
    if (!freeze)
      return WalkResult::advance();

    Value frozen;
    if (!automaticPath.empty())
      frozen = frozenAutomaticValues.lookup(automaticPath);
    if (!frozen) {
      FailureOr<Value> value = unit.lowerExpression(nested);
      if (failed(value)) {
        captureResult = failure();
        return WalkResult::interrupt();
      }
      frozen = unit.cloneSequentialValue(*value, getSemanticLocation(nested));
      if (!automaticPath.empty())
        frozenAutomaticValues.try_emplace(automaticPath, frozen);
    }
    Type type = frozen.getType();
    if (isa<sim::RefType, sim::ArgumentRefType, sim::ManagedRefType,
            sim::NetType, sim::DriverType, sim::ReferencePathType>(type)) {
      emitError(getSemanticLocation(nested))
          << "procedural assertion saved expression has unsupported "
             "reference-valued type "
          << type;
      captureResult = failure();
      return WalkResult::interrupt();
    }
    frozenExpressions.emplace_back(nested, frozen);
    return WalkResult::skip();
  });
  if (failed(captureResult))
    return failure();

  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  std::string identity =
      (function.getSymName() + ".$procedural_assertion." + Twine(node)).str();
  auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(op);
  auto previousEpochReference =
      sim::get<sim::metadata::ProceduralAssertionEpochReference>(op);
  auto previousEpochValue =
      sim::get<sim::metadata::ProceduralAssertionEpochValue>(op);
  sim::set<sim::metadata::ForkCodeUnitId>(
      op, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
  sim::mark<sim::metadata::ProceduralAssertionAttempt>(op);
  sim::set<sim::metadata::ProceduralAssertionEpochReference>(
      op, builder.getStringAttr(epochReferencePath));
  sim::set<sim::metadata::ProceduralAssertionEpochValue>(
      op, builder.getStringAttr(epochValuePath));
  SmallVector<std::pair<StringRef, Value>> epochCaptures{
      {epochReferencePath, proceduralAssertionEpoch},
      {epochValuePath, queuedEpoch},
  };
  std::string killPath = epochValuePath + ".kill";
  if (queuedKill)
    epochCaptures.emplace_back(killPath, queuedKill);
  std::string labelReferencePath = epochReferencePath + ".label";
  std::string labelValuePath = epochValuePath + ".label";
  if (auto label = proceduralAssertionLabels.find(op);
      label != proceduralAssertionLabels.end()) {
    Value labelEpoch = unit.getAssertionEpoch(
        sim::get<sim::metadata::AssertionEpochStorage>(op->getParentOp()),
        location);
    epochCaptures.emplace_back(labelReferencePath, labelEpoch);
    epochCaptures.emplace_back(labelValuePath,
                               sim::SimRefLoadOp::create(builder, location,
                                                         builder.getI64Type(),
                                                         labelEpoch));
  }
  FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> attempt =
      unit.outlineForkBranch(op, node, /*branchIndex=*/48,
                             monitorHomeRegion,
                             /*captureReferences=*/true, frozenExpressions,
                             /*globalFutureCurrentCaptures=*/{}, epochCaptures);
  sim::remove<sim::metadata::ProceduralAssertionAttempt>(op);
  if (previousEpochReference)
    sim::set<sim::metadata::ProceduralAssertionEpochReference>(
        op, previousEpochReference);
  else
    sim::remove<sim::metadata::ProceduralAssertionEpochReference>(op);
  if (previousEpochValue)
    sim::set<sim::metadata::ProceduralAssertionEpochValue>(op,
                                                           previousEpochValue);
  else
    sim::remove<sim::metadata::ProceduralAssertionEpochValue>(op);
  if (previousCodeUnit)
    sim::set<sim::metadata::ForkCodeUnitId>(op, previousCodeUnit);
  else
    sim::remove<sim::metadata::ForkCodeUnitId>(op);
  if (failed(attempt))
    return failure();
  dropCarriedVPILocals(attempt->first);
  // IEEE 1800-2023 16.14.6.4: once matured, an attempt is not affected by
  // any disable, and it is no child of the queuing process for wait fork.
  // A pending instance is flushed through its queue epoch instead.
  ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
      attempt->first, builder.getUnitAttr());
  sim::SimSpawnOp::create(builder, location, attempt->first.getSymNameAttr(),
                          attempt->second, ArrayAttr{}, ArrayAttr{});
  if (resume) {
    unit.emitBranch(resume);
    unit.setCurrent(resume);
  }
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerExpect() {
  size_t actionCount = static_cast<size_t>(op.getHasPassAction()) +
                       static_cast<size_t>(op.getHasFailAction());
  if (children.size() <= actionCount)
    return op.emitError("malformed expect statement inventory"), failure();

  Value initialResult = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  Value resultStorage = sim::SimRefAllocOp::create(
      builder, location,
      sim::RefType::get(function.getContext(), builder.getI1Type()),
      initialResult);
  Value completed = sim::SimEventCreateOp::create(
      builder, location, sim::EventType::get(function.getContext()));

  auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id");
  uint64_t node = nodeAttr ? nodeAttr.getValue().getZExtValue() : 0;
  uint64_t occurrence = nextForkOrdinal;
  std::string donePath =
      (function.getSymName() + ".$expect_done." + Twine(node)).str();
  std::string resultPath =
      (function.getSymName() + ".$expect_result." + Twine(node)).str();
  std::string identity = (function.getSymName() + ".$expect_monitor." +
                          Twine(node) + "." + Twine(occurrence))
                             .str();

  bool hasDisable = false;
  op->walk([&](semantic::SVDisableIffAssertionExprOp) { hasDisable = true; });
  std::string cancelledPath = resultPath + ".cancelled";
  std::string watcherPath = resultPath + ".watcher";
  Value cancelled, watcherStorage;
  SmallVector<std::pair<StringRef, Value>> cancellationCaptures;
  if (hasDisable) {
    cancelled = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), builder.getI1Type()),
        arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                  builder.getBoolAttr(false)));
    Type process = sim::ProcessType::get(function.getContext());
    watcherStorage = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), process),
        sim::SimProcessNullOp::create(builder, location, process));
    cancellationCaptures.emplace_back(cancelledPath, cancelled);
    cancellationCaptures.emplace_back(watcherPath, watcherStorage);
  }

  auto previousCodeUnit = sim::get<sim::metadata::ForkCodeUnitId>(op);
  auto previousCaptures = sim::get<sim::metadata::CalleeCaptures>(op);
  sim::set<sim::metadata::ForkCodeUnitId>(
      op, builder.getI64IntegerAttr(stableCodeUnitID(identity)));
  sim::mark<sim::metadata::ExpectMonitor>(op);
  sim::set<sim::metadata::ExpectDonePath>(op, builder.getStringAttr(donePath));
  sim::set<sim::metadata::ExpectResultPath>(op,
                                            builder.getStringAttr(resultPath));
  SmallVector<Attribute> capturePaths;
  if (previousCaptures)
    llvm::append_range(capturePaths, previousCaptures);
  capturePaths.push_back(builder.getStringAttr(donePath));
  capturePaths.push_back(builder.getStringAttr(resultPath));
  sim::set<sim::metadata::CalleeCaptures>(op,
                                          builder.getArrayAttr(capturePaths));
  Value previousDoneValue = values.lookup(donePath);
  Value previousResultLValue = lvalues.lookup(resultPath);
  values[donePath] = completed;
  lvalues[resultPath] = resultStorage;
  // The first evaluation is on the next clocking event after expect executes
  // (IEEE 1800-2023 16.17), even one that a later update of this time step,
  // such as a nonblocking assignment, makes. The monitor therefore starts in
  // the region of the thread that executes expect, where it waits for its
  // clock; lowerExpectMonitor resumes each of its waits in the monitor's
  // resume region.
  FailureOr<std::pair<sim::SimFuncOp, SmallVector<Value>>> monitor =
      unit.outlineForkBranch(
          op, node, /*branchIndex=*/16, function.getHomeRegion(),
          /*captureReferences=*/true, {}, {}, cancellationCaptures);
  if (previousDoneValue)
    values[donePath] = previousDoneValue;
  else
    values.erase(donePath);
  if (previousResultLValue)
    lvalues[resultPath] = previousResultLValue;
  else
    lvalues.erase(resultPath);
  sim::remove<sim::metadata::ExpectMonitor>(op);
  sim::remove<sim::metadata::ExpectDonePath>(op);
  sim::remove<sim::metadata::ExpectResultPath>(op);
  if (previousCaptures)
    sim::set<sim::metadata::CalleeCaptures>(op, previousCaptures);
  else
    sim::remove<sim::metadata::CalleeCaptures>(op);
  if (previousCodeUnit)
    sim::set<sim::metadata::ForkCodeUnitId>(op, previousCodeUnit);
  else
    sim::remove<sim::metadata::ForkCodeUnitId>(op);
  if (failed(monitor))
    return failure();
  dropCarriedVPILocals(monitor->first);
  sim::mark<sim::metadata::ExpectMonitorActor>(monitor->first);
  ::talos::schedule::set<::talos::schedule::Field::DetachedRandom>(
      monitor->first, builder.getUnitAttr());
  Value monitorProcess = sim::SimSpawnOp::create(
      builder, location, monitor->first.getSymNameAttr(), monitor->second,
      ArrayAttr{}, ArrayAttr{});

  Block *completionWait = nullptr;
  if (hasDisable) {
    completionWait = unit.addBlock();
    unit.emitBranch(completionWait);
    unit.setCurrent(completionWait);
  }
  // The statement after expect is scheduled after the Observed region in which
  // the property completes (IEEE 1800-2023 16.17), so a module process goes on
  // in Active.
  Block *completedBlock = unit.addBlock();
  auto completion = sim::SimSuspendEventOp::create(
      builder, location, completed, ValueRange{},
      schedule::ContinuationSiteAttr{}, getPostObservedResume(function),
      completedBlock);
  // IEEE 1800-2023 9.7, 16.17: the statement stays complete, so a process
  // suspended while it completes goes on when it is resumed.
  ::talos::schedule::set<::talos::schedule::Field::ConditionWait>(
      completion, builder.getUnitAttr());
  nonFlushingSuspensions.insert(completion);
  unit.setCurrent(completedBlock);
  if (hasDisable) {
    Type process = sim::ProcessType::get(function.getContext());
    Value watcher =
        sim::SimRefLoadOp::create(builder, location, process, watcherStorage);
    Value noWatcher = sim::SimProcessNullOp::create(builder, location, process);
    Block *stop = unit.addBlock();
    Block *checkCancelled = unit.addBlock();
    Value absent =
        sim::SimProcessEqualOp::create(builder, location, watcher, noWatcher);
    cf::CondBranchOp::create(builder, location, absent, checkCancelled,
                             ValueRange{}, stop, ValueRange{});
    unit.setCurrent(stop);
    sim::SimProcessControlOp::create(
        builder, location, sim::ProcessControlKind::Kill, watcher, ValueRange{},
        schedule::ContinuationSiteAttr{}, checkCancelled);
    unit.setCurrent(checkCancelled);
    // Expect unblocks only on success or failure (IEEE 1800-2023 16.17,
    // LRM 32694–32697). A disabled attempt produces neither result
    // (16.12, LRM 28825–28829), so the caller remains blocked.
    Value suppressed = sim::SimRefLoadOp::create(
        builder, location, builder.getI1Type(), cancelled);
    Block *report = unit.addBlock();
    cf::CondBranchOp::create(builder, location, suppressed, completionWait,
                             ValueRange{}, report, ValueRange{});
    unit.setCurrent(report);
  }
  Value passed = sim::SimRefLoadOp::create(builder, location,
                                           builder.getI1Type(), resultStorage);
  Block *passBlock = unit.addBlock();
  Block *failBlock = unit.addBlock();
  Block *mergeBlock = unit.addBlock();
  cf::CondBranchOp::create(builder, location, passed, passBlock, ValueRange{},
                           failBlock, ValueRange{});
  size_t actionBase = children.size() - actionCount;
  // The code of an action block runs in Reactive (IEEE 1800-2023 4.4.2.6). A
  // jump out of it leaves that region too.
  auto lowerAction = [&](Operation *action) -> LogicalResult {
    if (isa<semantic::SVEmptyStatementOp>(action))
      return success();
    unit.moveToRegion(monitorProcess,
                      sim::EventRegionAttr::get(function.getContext(),
                                                sim::EventRegion::Reactive),
                      location);
    unit.expectActions.push_back({monitorProcess, unit.loopTargets.size(),
                                  unit.randSequenceContexts.size(),
                                  unit.randSequenceProductionReturns.size(),
                                  unit.controlScopes.size()});
    LogicalResult lowered = unit.lowerStatement(action);
    unit.expectActions.pop_back();
    if (failed(lowered))
      return failure();
    unit.moveToRegion(monitorProcess, sim::EventRegionAttr{}, location);
    return success();
  };
  unit.setCurrent(passBlock);
  unit.emitAssertionCoverageHit(op, location);
  if (op.getHasPassAction() && failed(lowerAction(children[actionBase])))
    return failure();
  unit.emitBranch(mergeBlock);
  unit.setCurrent(failBlock);
  if (op.getHasFailAction()) {
    if (failed(lowerAction(children[actionBase + op.getHasPassAction()])))
      return failure();
  } else if (failed(unit.emitDefaultAssertionFailure(op, location, "expect"))) {
    return failure();
  }
  unit.emitBranch(mergeBlock);
  unit.setCurrent(mergeBlock);
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerExpectMonitor() {
  // IEEE 1800-2023 16.17 admits any property. One attempt over a
  // deterministic antecedent and consequent is an ordered walk below.
  bool expectDeterministicImplication =
      implication && !branchingAntecedent && !branchingConsequent &&
      !hasPersistentDelay && !hasPersistentUnary && !hasPersistentUntil &&
      !hasPersistentRepetition && !antecedentSequence.ages.empty() &&
      !antecedentSequence.vacuousSuccess && !sequence.vacuousSuccess &&
      antecedentSequence.firstMatchBoundaries.empty() &&
      (!sequence.hasIntrinsicEndStrength ||
       consequentUniformIntrinsicEndStrong.has_value());
  if (localMonitor || (implication && !expectDeterministicImplication) ||
      (branchingSequence && !expectBoundedBranching) ||
      !sequence.firstMatchBoundaries.empty())
    return emitError(location)
               << "expect currently requires one deterministic fixed "
                  "sequence, optionally with outer first_match, bounded "
                  "alternatives with at most one outer first_match, or an "
                  "implication/followed-by between deterministic "
                  "sequences, without locals or branching "
                  "match items",
           failure();
  auto donePath = sim::get<sim::metadata::ExpectDonePath>(op);
  auto resultPath = sim::get<sim::metadata::ExpectResultPath>(op);
  Value completed = donePath ? values.lookup(donePath.getValue()) : Value{};
  Value resultStorage =
      resultPath ? lvalues.lookup(resultPath.getValue()) : Value{};
  if (!resultStorage && resultPath)
    resultStorage = values.lookup(resultPath.getValue());
  if (!completed || !isa<sim::EventType>(completed.getType()) ||
      !resultStorage || !isa<sim::RefType>(resultStorage.getType()))
    return emitError(location) << "expect monitor has no completion captures",
           failure();

  // The body is lowered for the monitor's home region; the monitor starts in
  // the region lowerExpect gave it, that of the thread that executes expect.
  sim::SimFuncOp monitorFunction = function;
  sim::EventRegion startRegion = monitorFunction.getHomeRegion();
  auto restoreStartRegion = llvm::scope_exit([&] {
    monitorFunction->setAttr(
        "home_region",
        sim::EventRegionAttr::get(monitorFunction.getContext(), startRegion));
  });
  function->setAttr(
      "home_region",
      sim::EventRegionAttr::get(function.getContext(), monitorHomeRegion));
  function->setAttr(
      "domain", sim::ExecutionDomainAttr::get(function.getContext(),
                                              sim::ExecutionDomain::Design));
  Block *successBlock = unit.addBlock();
  Block *failureBlock = unit.addBlock();
  Block *wait = unit.addBlock();
  Type expectStateType = builder.getI64Type();
  Value expectZero;
  SmallVector<Value> expectBranchingStateWords;
  if (expectBoundedBranching && !expectOneCycleBoolean) {
    expectZero = arith::ConstantOp::create(builder, location, expectStateType,
                                           builder.getI64IntegerAttr(0));
    size_t wordCount = (sequenceAlternatives.size() + 63) / 64;
    expectBranchingStateWords.reserve(wordCount);
    for (size_t word = 0; word < wordCount; ++word)
      expectBranchingStateWords.push_back(sim::SimRefAllocOp::create(
          builder, location,
          sim::RefType::get(function.getContext(), expectStateType),
          expectZero));
  }

  // Keep private start/completion bits so a final-phase coordinator can
  // close a started, still-pending one-shot evaluation with its implicit or
  // intrinsic strength without duplicating an ordinary-clock result.
  Value expectNotDone = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  Value expectDoneStorage = sim::SimRefAllocOp::create(
      builder, location,
      sim::RefType::get(function.getContext(), builder.getI1Type()),
      expectNotDone);
  Value expectStartedStorage = sim::SimRefAllocOp::create(
      builder, location,
      sim::RefType::get(function.getContext(), builder.getI1Type()),
      expectNotDone);
  // A started evaluation still pending at the end of simulation completes
  // with its operand's strength (IEEE 1800-2023 16.12.2). An implication is
  // vacuously true and a followed-by false while its antecedent is pending;
  // once the consequent starts, the consequent's strength decides.
  bool expectOperandStrong = implication
                                 ? (sequence.hasIntrinsicEndStrength
                                        ? *consequentUniformIntrinsicEndStrong
                                        : true)
                                 : expectEndStrong.value_or(true);
  auto pendingOuterResult = [&](bool operandResult) {
    return temporalNegation ? !operandResult : operandResult;
  };
  Value expectPendingStorage;
  if (implication)
    expectPendingStorage = sim::SimRefAllocOp::create(
        builder, location,
        sim::RefType::get(function.getContext(), builder.getI1Type()),
        arith::ConstantOp::create(
            builder, location, builder.getI1Type(),
            builder.getBoolAttr(pendingOuterResult(!followedBy))));
  auto design = unit.designOp;
  if (!design)
    return function.emitError(
               "expect end-of-simulation completion requires a design"),
           failure();
  Value watcher, cancelled;
  Block *cancelledBlock = nullptr;
  if (disable) {
    cancelled = lvalues.lookup((resultPath.getValue() + ".cancelled").str());
    Value watcherStorage =
        lvalues.lookup((resultPath.getValue() + ".watcher").str());
    if (!cancelled || !watcherStorage)
      return emitError(location)
                 << "expect disable has no cancellation captures",
             failure();
    Location at = getSemanticLocation(disable);
    FailureOr<Value> initial = unit.lowerExpression(disable);
    if (failed(initial))
      return failure();
    FailureOr<Value> disabled = unit.truthValue(*initial, at);
    FailureOr<Value> observer = unit.bindObserver(disable);
    if (failed(disabled) || failed(observer))
      return failure();
    auto binding = observer->getDefiningOp<sim::SimObserverBindOp>();
    if (!binding)
      return emitError(at) << "expect disable has no observer", failure();
    for (Value capture : binding.getValues())
      if (isa<sim::RefType>(capture.getType()) &&
          !isStaticallyAllocatedOverrideTarget(capture))
        return emitError(at)
                   << "expect disable cannot observe an automatic variable",
               failure();
    appendObserverRequest(function, concurrentCancelObserverRequestAttrName,
                          binding.getEvaluatorAttr());
    unsigned extraBegin = 2 + binding.getValues().size();
    // An unsampled pulse kills only an attempt that has started and not ended.
    // The caller checks this marker before it takes the result.
    watcher = makeDisableActor(
        disable, binding, *disabled, "expect_cancel", sim::EventRegion::Active,
        {expectStartedStorage, cancelled}, [&](OpBuilder &actor, Block &entry) {
          Type bit = actor.getI1Type();
          Value startedRef = entry.getArgument(extraBegin);
          Value cancelledRef = entry.getArgument(extraBegin + 1);
          Value started = sim::SimRefLoadOp::create(actor, at, bit, startedRef);
          Value previous =
              sim::SimRefLoadOp::create(actor, at, bit, cancelledRef);
          sim::SimRefStoreOp::create(
              actor, at, arith::OrIOp::create(actor, at, started, previous),
              cancelledRef);
          sim::SimRefStoreOp::create(
              actor, at,
              arith::ConstantOp::create(actor, at, bit,
                                        actor.getBoolAttr(false)),
              startedRef);
        });
    sim::SimRefStoreOp::create(builder, location, watcher, watcherStorage);
    cancelledBlock = unit.addBlock();
  }
  uint64_t expectNode = 0;
  if (auto nodeAttr = op->getAttrOfType<IntegerAttr>("node_id"))
    expectNode = nodeAttr.getValue().getZExtValue();
  auto [scopeID, parentHierarchy] = unit.getCodeUnit();

  std::string finalSymbol =
      (function.getSymName() + ".$expect_eos." + Twine(expectNode)).str();
  std::string finalIdentity =
      (function.getSymName() + ".$expect_eos_identity." + Twine(expectNode))
          .str();
  uint64_t finalCodeUnitID = stableCodeUnitID(finalIdentity);
  std::string finalHierarchy =
      (Twine(parentHierarchy) + ".$expect_eos." + Twine(expectNode)).str();
  Value context = function.getBody().front().getArgument(0);
  SmallVector<Value> finalCaptures{context, completed, resultStorage,
                                   expectDoneStorage, expectStartedStorage};
  if (expectPendingStorage)
    finalCaptures.push_back(expectPendingStorage);
  SmallVector<Type> finalInputs;
  SmallVector<DictionaryAttr> finalArgumentAttrs;
  for (auto [index, capture] : llvm::enumerate(finalCaptures)) {
    finalInputs.push_back(capture.getType());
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
        !isStaticallyAllocatedOverrideTarget(capture) &&
        llvm::none_of(metadata, [](NamedAttribute attribute) {
          return attribute.getName() ==
                 sim::metadata::AutomaticReferenceCapture::getNameStr();
        }))
      metadata.push_back(sim::named<sim::metadata::AutomaticReferenceCapture>(
          builder.getUnitAttr()));
    finalArgumentAttrs.push_back(builder.getDictionaryAttr(metadata));
  }

  OpBuilder finalBuilder = unit.getOutlineBuilder(/*after=*/true);
  sim::SimCodeUnitDeclOp::create(
      finalBuilder, location, finalCodeUnitID, scopeID, sim::EntryKind::Final,
      finalBuilder.getStringAttr(finalHierarchy),
      finalBuilder.getStringAttr("expect end-of-simulation coordinator"),
      finalBuilder.getUnitAttr());
  // The coordinator runs at the end of simulation. It is no thread of the
  // program whose thread executes expect, which ends without waiting for it
  // (IEEE 1800-2023 16.17, 24.3).
  SmallVector<NamedAttribute> finalAttributes{
      sim::named<sim::metadata::Bindings>(finalBuilder.getArrayAttr({})),
      finalBuilder.getNamedAttr(
          "code_unit_id", finalBuilder.getI64IntegerAttr(finalCodeUnitID)),
      finalBuilder.getNamedAttr("internal", finalBuilder.getUnitAttr()),
      ::talos::schedule::named<::talos::schedule::Field::DetachedControls>(
          finalBuilder.getUnitAttr()),
      finalBuilder.getNamedAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Active)),
      finalBuilder.getNamedAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design)),
      sim::named<sim::metadata::HierarchicalName>(
          finalBuilder.getStringAttr(finalHierarchy)),
  };
  sim::SimFuncOp finalCoordinator = sim::SimFuncOp::create(
      finalBuilder, location, finalSymbol,
      FunctionType::get(function.getContext(), finalInputs, TypeRange{}),
      sim::EntryKind::Final, finalAttributes, finalArgumentAttrs);
  SymbolTable::setSymbolVisibility(finalCoordinator,
                                   SymbolTable::Visibility::Private);
  sim::mark<sim::metadata::ExpectEosCoordinator>(finalCoordinator);
  bool expectOuterStrong =
      temporalNegation ? !expectOperandStrong : expectOperandStrong;
  if (endStrength || temporalNegation) {
    sim::mark<sim::metadata::StrongWeakMonitor>(function);
    sim::set<sim::metadata::EndOfSimulationStrength>(
        function, builder.getStringAttr(expectOuterStrong ? "strong" : "weak"));
  }
  if (temporalNegation) {
    sim::set<sim::metadata::NegatedOperandEndOfSimulationStrength>(
        function,
        builder.getStringAttr(expectOperandStrong ? "strong" : "weak"));
  }
  sim::set<sim::metadata::ExpectOperandStrength>(
      finalCoordinator,
      builder.getStringAttr(expectOperandStrong ? "strong" : "weak"));
  Block &finalEntry = finalCoordinator.getBody().front();
  Block *checkPending = new Block;
  Block *completePending = new Block;
  Block *alreadyComplete = new Block;
  finalCoordinator.getBody().push_back(checkPending);
  finalCoordinator.getBody().push_back(completePending);
  finalCoordinator.getBody().push_back(alreadyComplete);
  OpBuilder finalEntryBuilder = OpBuilder::atBlockEnd(&finalEntry);
  Value wasCompleted =
      sim::SimRefLoadOp::create(finalEntryBuilder, location,
                                builder.getI1Type(), finalEntry.getArgument(3));
  cf::CondBranchOp::create(finalEntryBuilder, location, wasCompleted,
                           alreadyComplete, checkPending);
  OpBuilder checkBuilder = OpBuilder::atBlockEnd(checkPending);
  Value wasStarted = sim::SimRefLoadOp::create(
      checkBuilder, location, builder.getI1Type(), finalEntry.getArgument(4));
  cf::CondBranchOp::create(checkBuilder, location, wasStarted, completePending,
                           alreadyComplete);
  OpBuilder completeBuilder = OpBuilder::atBlockEnd(completePending);
  Value finalResult =
      expectPendingStorage
          ? Value(sim::SimRefLoadOp::create(completeBuilder, location,
                                            builder.getI1Type(),
                                            finalEntry.getArgument(5)))
          : Value(arith::ConstantOp::create(
                completeBuilder, location, builder.getI1Type(),
                completeBuilder.getBoolAttr(!expectOuterStrong)));
  sim::SimRefStoreOp::create(completeBuilder, location, finalResult,
                             finalEntry.getArgument(2));
  Value nowComplete =
      arith::ConstantOp::create(completeBuilder, location, builder.getI1Type(),
                                completeBuilder.getBoolAttr(true));
  sim::SimRefStoreOp::create(completeBuilder, location, nowComplete,
                             finalEntry.getArgument(3));
  sim::SimEventTriggerOp::create(completeBuilder, location,
                                 finalEntry.getArgument(1), Value{},
                                 completeBuilder.getBoolAttr(false),
                                 schedule::EventSiteAttr{}, UnitAttr{});
  sim::SimReturnOp::create(completeBuilder, location, ValueRange{});
  OpBuilder alreadyCompleteBuilder = OpBuilder::atBlockEnd(alreadyComplete);
  sim::SimReturnOp::create(alreadyCompleteBuilder, location, ValueRange{});
  sim::SimSpawnOp::create(builder, location, finalCoordinator.getSymNameAttr(),
                          finalCaptures, ArrayAttr{}, ArrayAttr{});
  unit.emitBranch(wait);

  bool savedSampleAssertionValues = sampleAssertionValues;
  sampleAssertionValues = true;
  Operation *savedSampledClock = activeSampledClock;
  activeSampledClock = clock;
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });
  // The ticks before the statement count for a sampled value function too.
  llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation, true);
  auto markExpectStarted = [&] {
    Value started = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    sim::SimRefStoreOp::create(builder, location, started,
                               expectStartedStorage);
  };
  auto guardExpectSample = [&]() -> LogicalResult {
    if (!cancelled)
      return success();
    // A disabled evaluation is neither a success nor a failure. The
    // blocked caller has no result to consume (LRM 28825–28829,
    // 32694–32705).
    llvm::SaveAndRestore<bool> unsampled(sampleAssertionValues, false);
    Location at = getSemanticLocation(disable);
    FailureOr<Value> current = unit.lowerExpression(disable);
    if (failed(current))
      return failure();
    FailureOr<Value> disableNow = unit.truthValue(*current, at);
    if (failed(disableNow))
      return failure();
    Value alreadyCancelled =
        sim::SimRefLoadOp::create(builder, at, builder.getI1Type(), cancelled);
    Value skip =
        arith::OrIOp::create(builder, at, alreadyCancelled, *disableNow);
    Block *active = unit.addBlock();
    cf::CondBranchOp::create(builder, at, skip, cancelledBlock, ValueRange{},
                             active, ValueRange{});
    unit.setCurrent(active);
    return success();
  };
  // One clock tick's sampled match of a sequence age. Alternatives sampled
  // at the same tick share `cache`, so a common predicate, case selector or
  // case guard is evaluated once.
  struct ExpectAgeCache {
    DenseMap<Operation *, Value> predicates;
    DenseMap<Attribute, Value> symbols;
    DenseMap<std::pair<Operation *, Operation *>, Value> caseGuards;
    DenseMap<Operation *, Value> selectors;
    void clear() {
      predicates.clear();
      symbols.clear();
      caseGuards.clear();
      selectors.clear();
    }
  };
  auto evaluateExpectAge = [&](const FixedSequenceAge &age,
                               ExpectAgeCache &cache) -> FailureOr<Value> {
    Value trueValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    Value result = trueValue;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = cache.predicates.find(predicate);
          found != cache.predicates.end())
        return found->second;
      Attribute referencedSymbol;
      if (isa<semantic::SVNamedValueExpressionOp,
              semantic::SVHierarchicalValueExpressionOp>(predicate))
        referencedSymbol = predicate->getAttr("referenced_symbol");
      if (referencedSymbol) {
        if (auto found = cache.symbols.find(referencedSymbol);
            found != cache.symbols.end()) {
          cache.predicates[predicate] = found->second;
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
      cache.predicates[predicate] = *truth;
      if (referencedSymbol)
        cache.symbols[referencedSymbol] = *truth;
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
    for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
      std::pair<Operation *, Operation *> key{guard.selector, guard.label};
      Value matched;
      if (auto found = cache.caseGuards.find(key);
          found != cache.caseGuards.end()) {
        matched = found->second;
      } else {
        Value selector;
        if (auto found = cache.selectors.find(guard.selector);
            found != cache.selectors.end()) {
          selector = found->second;
        } else {
          FailureOr<Value> lowered = unit.lowerExpression(guard.selector);
          if (failed(lowered))
            return failure();
          selector = *lowered;
          cache.selectors[guard.selector] = selector;
        }
        FailureOr<Value> comparison =
            unit.lowerCaseLabel(selector, selector.getType(), guard.selector,
                                guard.label, semantic::SVCaseCondition::Normal);
        if (failed(comparison) || !comparison->getType().isInteger(1))
          return failure();
        matched = *comparison;
        cache.caseGuards[key] = matched;
      }
      if (guard.negated)
        matched = arith::XOrIOp::create(builder, location, matched, trueValue);
      result = arith::AndIOp::create(builder, location, result, matched);
    }
    return result;
  };

  if (expectOneCycleBoolean) {
    if (branchingSequence)
      sim::mark<sim::metadata::ExpectOneCycleBranching>(function);
    sim::set<sim::metadata::ExpectOneCycleAlternatives>(
        function, builder.getI64IntegerAttr(
                      branchingSequence ? sequenceAlternatives.size() : 1));
    Block *sample = unit.addBlock();
    unit.setCurrent(wait);
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    wait->getTerminator()->setAttr(
        "resume_region",
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion));
    unit.setCurrent(sample);
    if (failed(guardExpectSample()))
      return failure();
    emitEvaluationCoverageHit();
    markExpectStarted();
    Value falseValue = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(false));
    ExpectAgeCache cache;
    auto evaluateAge = [&](const FixedSequenceAge &age) {
      return evaluateExpectAge(age, cache);
    };

    Value successAny = falseValue;
    auto accumulateAlternative = [&](const FixedSequence &alternative) {
      FailureOr<Value> matches = evaluateAge(alternative.ages.front());
      if (failed(matches))
        return failure();
      successAny =
          arith::OrIOp::create(builder, location, successAny, *matches);
      return success();
    };
    if (branchingSequence) {
      for (const FixedSequence &alternative : sequenceAlternatives)
        if (failed(accumulateAlternative(alternative)))
          return failure();
    } else if (failed(accumulateAlternative(sequence))) {
      return failure();
    }
    cf::CondBranchOp::create(builder, location, successAny, successBlock,
                             ValueRange{}, failureBlock, ValueRange{});
  } else if (expectBoundedBranching) {
    size_t horizon = 0;
    for (const FixedSequence &alternative : sequenceAlternatives)
      horizon = std::max(horizon, alternative.ages.size());
    sim::mark<sim::metadata::ExpectBoundedBranching>(function);
    sim::set<sim::metadata::ExpectBoundedAlternatives>(
        function, builder.getI64IntegerAttr(sequenceAlternatives.size()));
    sim::set<sim::metadata::ExpectBoundedHorizon>(
        function, builder.getI64IntegerAttr(horizon));
    sim::set<sim::metadata::ExpectBoundedStateWords>(
        function, builder.getI64IntegerAttr(expectBranchingStateWords.size()));

    Block *ageWait = wait;
    for (size_t age = 0; age < horizon; ++age) {
      Block *sample = unit.addBlock();
      unit.setCurrent(ageWait);
      if (failed(unit.emitEventSuspend(clock, sample)))
        return failure();
      ageWait->getTerminator()->setAttr(
          "resume_region", sim::EventRegionAttr::get(function.getContext(),
                                                     monitorResumeRegion));
      unit.setCurrent(sample);
      if (failed(guardExpectSample()))
        return failure();
      if (age == 0) {
        emitEvaluationCoverageHit();
        markExpectStarted();
      }

      Value falseValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(false));
      Value trueValue = arith::ConstantOp::create(
          builder, location, builder.getI1Type(), builder.getBoolAttr(true));
      SmallVector<Value> currentWords;
      if (age != 0)
        for (Value storage : expectBranchingStateWords)
          currentWords.push_back(sim::SimRefLoadOp::create(
              builder, location, expectStateType, storage));
      SmallVector<Value> nextWords(expectBranchingStateWords.size(),
                                   expectZero);
      Value successAny = falseValue;
      Value continueAny = falseValue;
      ExpectAgeCache cache;
      auto evaluateAge = [&](const FixedSequenceAge &sequenceAge) {
        return evaluateExpectAge(sequenceAge, cache);
      };

      for (auto [alternativeIndex, alternative] :
           llvm::enumerate(sequenceAlternatives)) {
        if (age >= alternative.ages.size())
          continue;
        Value active = trueValue;
        size_t wordIndex = alternativeIndex / 64;
        uint64_t bit = uint64_t{1} << (alternativeIndex % 64);
        Value mask = arith::ConstantOp::create(
            builder, location, expectStateType, builder.getI64IntegerAttr(bit));
        if (age != 0) {
          Value present = arith::AndIOp::create(builder, location,
                                                currentWords[wordIndex], mask);
          active = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne, present, expectZero);
        }
        FailureOr<Value> matches = evaluateAge(alternative.ages[age]);
        if (failed(matches))
          return failure();
        Value advances =
            arith::AndIOp::create(builder, location, active, *matches);
        if (age + 1 == alternative.ages.size()) {
          successAny =
              arith::OrIOp::create(builder, location, successAny, advances);
        } else {
          continueAny =
              arith::OrIOp::create(builder, location, continueAny, advances);
          Value retained = arith::SelectOp::create(builder, location, advances,
                                                   mask, expectZero);
          nextWords[wordIndex] = arith::OrIOp::create(
              builder, location, nextWords[wordIndex], retained);
        }
      }

      if (age + 1 != horizon)
        for (auto [storage, nextWord] :
             llvm::zip_equal(expectBranchingStateWords, nextWords))
          sim::SimRefStoreOp::create(builder, location, nextWord, storage);

      if (age + 1 == horizon) {
        cf::CondBranchOp::create(builder, location, successAny, successBlock,
                                 ValueRange{}, failureBlock, ValueRange{});
        continue;
      }
      Block *notSuccessful = unit.addBlock();
      Block *nextWait = unit.addBlock();
      cf::CondBranchOp::create(builder, location, successAny, successBlock,
                               ValueRange{}, notSuccessful, ValueRange{});
      unit.setCurrent(notSuccessful);
      cf::CondBranchOp::create(builder, location, continueAny, nextWait,
                               ValueRange{}, failureBlock, ValueRange{});
      ageWait = nextWait;
    }
  } else {
    // A deterministic sequence is one ordered walk of sampled ages. An
    // implication (IEEE 1800-2023 16.12.7) or followed-by (16.12.9) walks
    // its antecedent first: a mismatch there is vacuous success for
    // implication and failure for followed-by. The consequent starts on
    // the antecedent's last tick, or one clock later for |=> and #=#.
    struct ExpectStep {
      const FixedSequenceAge *age;
      Block *mismatch;
      bool waitsForClock;
    };
    SmallVector<ExpectStep> steps;
    size_t consequentStep = 0;
    if (implication) {
      for (const FixedSequenceAge &age : antecedentSequence.ages)
        steps.push_back({&age, followedBy ? failureBlock : successBlock, true});
      consequentStep = steps.size();
    }
    for (auto [index, age] : llvm::enumerate(sequence.ages))
      steps.push_back(
          {&age, failureBlock, !implication || index != 0 || nonoverlapped});
    // An overlapped consequent samples the antecedent's tick, so it reuses
    // that tick's evaluated predicates.
    ExpectAgeCache cache;
    for (auto [index, step] : llvm::enumerate(steps)) {
      unit.setCurrent(wait);
      if (implication && index == consequentStep) {
        Value pending = arith::ConstantOp::create(
            builder, location, builder.getI1Type(),
            builder.getBoolAttr(pendingOuterResult(!expectOperandStrong)));
        sim::SimRefStoreOp::create(builder, location, pending,
                                   expectPendingStorage);
      }
      if (step.waitsForClock) {
        cache.clear();
        Block *sample = unit.addBlock();
        if (failed(unit.emitEventSuspend(clock, sample)))
          return failure();
        wait->getTerminator()->setAttr(
            "resume_region", sim::EventRegionAttr::get(function.getContext(),
                                                       monitorResumeRegion));
        unit.setCurrent(sample);
      }
      if (failed(guardExpectSample()))
        return failure();
      if (index == 0) {
        emitEvaluationCoverageHit();
        markExpectStarted();
      }
      FailureOr<Value> matches = evaluateExpectAge(*step.age, cache);
      if (failed(matches))
        return failure();
      Block *matched =
          index + 1 == steps.size() ? successBlock : unit.addBlock();
      Block *runItems =
          step.age->matchItems.empty() ? matched : unit.addBlock();
      cf::CondBranchOp::create(builder, location, *matches, runItems,
                               ValueRange{}, step.mismatch, ValueRange{});
      if (runItems != matched) {
        unit.setCurrent(runItems);
        SmallVector<OutlinedMatchCall> calls;
        for (Operation *item : step.age->matchItems) {
          auto call = dyn_cast<semantic::SVCallExpressionOp>(item);
          if (!call)
            return emitError(getSemanticLocation(item))
                       << "expect match items must be subroutine calls",
                   failure();
          FailureOr<OutlinedMatchCall> callback = outlineSampledMatchCall(
              call, expectNode, [](StringRef) { return false; });
          if (failed(callback))
            return failure();
          calls.push_back(std::move(*callback));
        }
        if (failed(scheduleMatchCalls(calls, expectNode)))
          return failure();
        unit.emitBranch(matched);
      }
      wait = matched;
    }
  }
  auto finish = [&](Block *block, bool passed) {
    unit.setCurrent(block);
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(passed));
    sim::SimRefStoreOp::create(builder, location, result, resultStorage);
    Value done = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    sim::SimRefStoreOp::create(builder, location, done, expectDoneStorage);
    // A disable that comes after the end of the attempt has no effect
    // (IEEE 1800-2023 16.12).
    if (watcher)
      sim::SimRefStoreOp::create(
          builder, location,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(false)),
          expectStartedStorage);
    sim::SimEventTriggerOp::create(builder, location, completed, Value{},
                                   builder.getBoolAttr(false),
                                   schedule::EventSiteAttr{}, UnitAttr{});
    sim::SimReturnOp::create(builder, location, ValueRange{});
  };
  finish(successBlock, !temporalNegation);
  finish(failureBlock, temporalNegation);
  if (cancelledBlock) {
    unit.setCurrent(cancelledBlock);
    Value yes = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    sim::SimRefStoreOp::create(builder, location, yes, cancelled);
    sim::SimRefStoreOp::create(builder, location, yes, expectDoneStorage);
    Block *done = unit.addBlock();
    sim::SimProcessControlOp::create(
        builder, location, sim::ProcessControlKind::Kill, watcher, ValueRange{},
        schedule::ContinuationSiteAttr{}, done);
    unit.setCurrent(done);
    sim::SimReturnOp::create(builder, location, ValueRange{});
  }
  unit.setCurrent(unit.addBlock());
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerProceduralAttempt() {
  Block *done = unit.addBlock();
  // A kill flushes pending instances and aborts live attempts (20.11).
  // Compare with the epoch at enqueue even after an intervening $asserton.
  // The ordinary queue epoch only matters until maturity (16.14.6).
  auto checkKill = [&] {
    if (!killEpochStorage)
      return;
    Value expected = sim::SimRefLoadOp::create(builder, location, stateType,
                                                killEpochStorage);
    Value current = sim::SimAssertionKillEpochOp::create(
        builder, location, stateType, function.getBody().front().getArgument(0),
        assertionControlID);
    Value live = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::eq, current,
                                       expected);
    Block *evaluate = unit.addBlock();
    cf::CondBranchOp::create(builder, location, live, evaluate, done);
    unit.setCurrent(evaluate);
  };
  Block *currentAttempt = unit.addBlock();
  cf::CondBranchOp::create(builder, location, proceduralEpochCurrent,
                           currentAttempt, ValueRange{}, done, ValueRange{});
  unit.setCurrent(currentAttempt);
  checkKill();

  // Waits for the next leading clock event and continues in `sample`.
  // Sampled predicates are evaluated in Observed.
  auto waitForClock = [&](Block *sample) -> LogicalResult {
    llvm::SmallPtrSet<Block *, 16> existing;
    for (Block &block : function.getBody())
      existing.insert(&block);
    Block *waitBlock = builder.getInsertionBlock();
    if (failed(unit.emitEventSuspend(clock, sample)))
      return failure();
    auto observed =
        sim::EventRegionAttr::get(function.getContext(), monitorResumeRegion);
    for (Block &block : function.getBody())
      if ((&block == waitBlock || !existing.contains(&block)) &&
          !block.empty() && sim::isSuspensionOp(&block.back()))
        block.back().setAttr("resume_region", observed);
    unit.setCurrent(sample);
    checkKill();
    return success();
  };

  // IEEE 1800-2023 16.14.6: a matured instance begins its attempt at once
  // when its leading clock occurred in this time step, and otherwise at the
  // next occurrence. A procedure whose own event is that clock reaches the
  // assertion only in such a time step.
  if (!op.getStartsOnCurrentClock().value_or(false)) {
    // Any member of an event list is an occurrence of the clock (F.3.1).
    SmallVector<Operation *> members =
        clockEventList ? getChildren(clock) : SmallVector<Operation *>{clock};
    Value current;
    for (Operation *member : members) {
      auto event = cast<semantic::SVSignalEventControlOp>(member);
      Operation *source = getChildren(event).front();
      auto path = source->getAttrOfType<StringAttr>("referenced_path");
      FailureOr<Value> clockReference = unit.lowerExpression(source, true);
      if (failed(clockReference))
        return failure();
      auto edge = static_cast<sim::EdgeKind>(event.getEdgeKind());
      auto tracked = unit.getTrackedClock(*clockReference, edge, path);
      if (event.getHasIff() || !tracked)
        return emitError(getSemanticLocation(member))
                   << "a procedural concurrent assertion whose leading clock "
                      "differs from the current procedural event requires a "
                      "static signal clock without iff",
               failure();
      Value occurred = sim::SimClockingOutputCurrentOp::create(
          builder, location, *clockReference, edge, tracked->width,
          tracked->descriptors);
      current = current
                    ? arith::OrIOp::create(builder, location, current, occurred)
                          .getResult()
                    : occurred;
    }
    Block *wait = unit.addBlock();
    Block *start = unit.addBlock();
    cf::CondBranchOp::create(builder, location, current, start, ValueRange{},
                             wait, ValueRange{});
    unit.setCurrent(wait);
    if (failed(waitForClock(start)))
      return failure();
  }
  if (disable) {
    FailureOr<Value> currentDisable = unit.lowerExpression(disable);
    if (failed(currentDisable))
      return failure();
    FailureOr<Value> disabled =
        unit.truthValue(*currentDisable, getSemanticLocation(disable));
    if (failed(disabled))
      return failure();
    Block *evaluate = unit.addBlock();
    cf::CondBranchOp::create(builder, getSemanticLocation(disable), *disabled,
                             done, ValueRange{}, evaluate, ValueRange{});
    unit.setCurrent(evaluate);
  }

  // Action controls are fixed for the lifetime of this attempt (20.11).
  Value actionState = queryActionState();
  bool savedSampleAssertionValues = sampleAssertionValues;
  Operation *savedSampledClock = activeSampledClock;
  sampleAssertionValues = true;
  activeSampledClock = clock;
  // The attempt is a process of its own that runs on the ticks its procedure
  // reaches, so a sampled value function takes its history from a sampler of
  // every tick of the clock (16.9.3, 16.14.6).
  llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation, true);
  llvm::scope_exit restoreSampling([&] {
    sampleAssertionValues = savedSampleAssertionValues;
    activeSampledClock = savedSampledClock;
  });

  DenseMap<Operation *, Value> predicateCache;
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = arith::ConstantOp::create(
        builder, location, builder.getI1Type(), builder.getBoolAttr(true));
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end())
        return found->second;
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(truth))
        return failure();
      predicateCache.try_emplace(predicate, *truth);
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
      Value negated = arith::XOrIOp::create(
          builder, location, *truth,
          arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                    builder.getBoolAttr(true)));
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    return result;
  };

  // IEEE 1800-2023 16.14.6: a matured attempt evaluates as a concurrent
  // attempt started on this clock tick, one sampled tick per sequence age.
  // An implication (16.12.7) or followed-by (16.12.9) walks its antecedent
  // first: a mismatch there is vacuous success for implication and failure
  // for followed-by. The consequent starts on the antecedent's last tick,
  // or one tick later for |=> and #=#.
  struct AttemptStep {
    const FixedSequenceAge *age;
    bool antecedent;
    bool waitsForClock;
  };
  SmallVector<AttemptStep> steps;
  if (implication)
    for (auto [index, age] : llvm::enumerate(antecedentSequence.ages))
      steps.push_back({&age, true, index != 0});
  for (auto [index, age] : llvm::enumerate(sequence.ages))
    steps.push_back(
        {&age, false, index != 0 || (implication && nonoverlapped)});
  Block *passedBlock = unit.addBlock();
  Block *failedBlock = unit.addBlock();
  Block *vacuous = followedBy ? failedBlock : passedBlock;
  if (implication && !followedBy && actionState)
    vacuous = unit.addBlock();
  for (auto [index, step] : llvm::enumerate(steps)) {
    if (step.waitsForClock) {
      predicateCache.clear();
      if (failed(waitForClock(unit.addBlock())))
        return failure();
    }
    FailureOr<Value> matches = evaluateAge(*step.age);
    if (failed(matches))
      return failure();
    Block *next = index + 1 == steps.size() ? passedBlock : unit.addBlock();
    cf::CondBranchOp::create(builder, location, *matches, next, ValueRange{},
                             step.antecedent ? vacuous : failedBlock,
                             ValueRange{});
    if (next != passedBlock)
      unit.setCurrent(next);
  }
  auto complete = [&](Block *block, bool passed, bool vacuousPass) {
    unit.setCurrent(block);
    if (actionState && shouldScheduleResult(passed)) {
      Value yes = arith::ConstantIntOp::create(builder, location, 1, 1);
      Value enabled = gateActionResult(yes, actionState, passed, vacuousPass);
      Block *report = unit.addBlock();
      cf::CondBranchOp::create(builder, location, enabled, report, done);
      unit.setCurrent(report);
    }
    scheduleResult(passed);
    cf::BranchOp::create(builder, location, done);
  };
  complete(passedBlock, true, false);
  complete(failedBlock, false, false);
  if (vacuous != passedBlock && vacuous != failedBlock)
    complete(vacuous, true, true);
  unit.setCurrent(done);
  sim::SimReturnOp::create(builder, location, ValueRange{});
  unit.setCurrent(unit.addBlock());
  return success();
}

} // namespace talos::simlowering
