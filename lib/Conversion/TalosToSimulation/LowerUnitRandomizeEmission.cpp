//===- LowerUnitRandomizeEmission.cpp - randomize() stages and writeback --===//
//
// Emits the native stages, retries and writeback of one randomize() call
// around its constraint check; they give the result of randomize().
//
//===----------------------------------------------------------------------===//

#include "RandomizeLowering.h"

#include "LowerUnit.h"

#include "talos/Solver/ConstraintSolver.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <limits>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {
FailureOr<Value> RandomizeLowering::emitStagesAndWriteback() {
  // The captures above dominate every candidate checker. State values first
  // encountered inside a runtime foreach must remain local to that checker.
  freezeSafeStateValues = false;

  if (hasNativeFunctionStages) {
    OpBuilder::InsertionGuard insertion(builder);
    Block *savedCurrent = current;
    unit.setCurrent(nativeDispatch);
    // Match the ordinary function-priority entry's aggregate draw. Checkers
    // and real programs consume no initial draw; real coordinates must also
    // start at valid ranks rather than arbitrary bit patterns. Earlier stages'
    // RNG draws are committed on completion or on a later stage failure so
    // consecutive calls remain independent (IEEE 1800-2023 18.5.11, 18.14).
    if (hasRealProgram) {
      cf::BranchOp::create(
          builder, location, nativeCaptureEntry,
          ValueRange{currentAssignment, mutableMask, nativeInitialState});
    } else {
      Block *draw = unit.addBlock();
      cf::CondBranchOp::create(
          builder, location, allPropertiesDisabled, nativeCaptureEntry,
          ValueRange{currentAssignment, mutableMask, nativeInitialState}, draw,
          ValueRange{});
      unit.setCurrent(draw);
      Value drawState = nativeInitialState;
      Value tentative = nextAssignment(drawState);
      tentative = arith::OrIOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, tentative, mutableMask),
          fixedAssignment);
      storeRandomState(drawState);
      cf::BranchOp::create(builder, location, nativeCaptureEntry,
                           ValueRange{tentative, mutableMask, drawState});
    }
    unit.setCurrent(nativeSample);
    auto stage = sim::SimRandomFunctionStageOp::create(
        builder, location, function.getBody().front().getArgument(0),
        nativeCandidate, nativeRemaining, relevantConstraintMode,
        constant64(fallbackAttempts), nativeState, increment, programCaptures,
        getSamplerProgram());
    Block *accepted = unit.addBlock();
    Block *complete = unit.addBlock();
    Block *stageFailed = unit.addBlock();
    cf::CondBranchOp::create(builder, location, stage.getSuccess(), accepted,
                             ValueRange{}, stageFailed, ValueRange{});
    unit.setCurrent(stageFailed);
    storeRandomState(stage.getNextRngState());
    cf::BranchOp::create(builder, location, failedBlock, ValueRange{});
    unit.setCurrent(accepted);
    cf::CondBranchOp::create(builder, location, stage.getComplete(), complete,
                             ValueRange{}, nativeCaptureEntry,
                             ValueRange{stage.getAssignment(),
                                        stage.getRemainingMask(),
                                        stage.getNextRngState()});
    unit.setCurrent(complete);
    storeRandomState(stage.getNextRngState());
    cf::BranchOp::create(builder, location, commit,
                         ValueRange{stage.getAssignment()});
    current = savedCurrent;
  }

  if (useCyclicPlan) {
    // IEEE 1800-2023 18.4.2: project each cyclic field before drawing ordinary
    // values. One shared operation specializes the same compiled relation at
    // every stage; accepted values, histories and RNG remain tentative.
    Type stringType = sim::StringType::get(function.getContext());
    Type i32 = builder.getI32Type();
    auto constant32 = [&](uint32_t value) -> Value {
      return arith::ConstantOp::create(builder, location, i32,
                                       builder.getI32IntegerAttr(value));
    };
    SmallVector<Block *> entries, accepted;
    SmallVector<int32_t> stages;
    for (unsigned stage = 0; stage != cyclicFields.size(); ++stage) {
      entries.push_back(unit.addBlock());
      accepted.push_back(unit.addBlock());
      stages.push_back(stage);
    }
    Block *probe = unit.addBlock();
    Value probeAssignment = probe->addArgument(assignmentType, location);
    Value probeMask = probe->addArgument(assignmentType, location);
    Value probeState = probe->addArgument(i64, location);
    Value probeKey = probe->addArgument(i64, location);
    Value probePosition = probe->addArgument(i64, location);
    Value probeDomain = probe->addArgument(stringType, location);
    Value probeOffset = probe->addArgument(i32, location);
    Value probeWidth = probe->addArgument(i32, location);
    Value probeStage = probe->addArgument(i32, location);
    Block *probeAccepted = unit.addBlock();
    Block *finalEntry = unit.addBlock();
    Value finalCandidate = finalEntry->addArgument(assignmentType, location);
    Value finalInputState = finalEntry->addArgument(i64, location);
    Block *finalAccepted = unit.addBlock();
    Value finalAssignment =
        finalAccepted->addArgument(assignmentType, location);
    Value finalState = finalAccepted->addArgument(i64, location);

    unit.setCurrent(cyclicPlanEntry);
    if (analysis.satisfiability == solver::Satisfiability::Unsatisfiable) {
      // Static UNSAT assumed every finite domain (such as an enum) is active.
      // When a variable has rand_mode(0), it keeps its state value and does
      // not enforce its random-variable domain (IEEE 1800-2023 18.8).
      Value fastFail = allConstraintsEnabled;
      if (hasFiniteDomains)
        fastFail = arith::AndIOp::create(builder, location, fastFail,
                                         randomizationEnabled);
      cf::CondBranchOp::create(builder, location, fastFail, failedBlock,
                               ValueRange{}, entries.front(),
                               ValueRange{currentAssignment, modeState});
    } else
      cf::BranchOp::create(builder, location, entries.front(),
                           ValueRange{currentAssignment, modeState});

    for (auto [stage, field] : llvm::enumerate(cyclicFields)) {
      Value entryAssignment =
          entries[stage]->addArgument(assignmentType, location);
      Value entryState = entries[stage]->addArgument(i64, location);
      Value acceptedAssignment =
          accepted[stage]->addArgument(assignmentType, location);
      Value acceptedState = accepted[stage]->addArgument(i64, location);
      Value acceptedKey = accepted[stage]->addArgument(i64, location);
      Value acceptedPosition = accepted[stage]->addArgument(i64, location);
      Value acceptedDomain = accepted[stage]->addArgument(stringType, location);
      Block *next =
          stage + 1 == entries.size() ? finalEntry : entries[stage + 1];
      unit.setCurrent(entries[stage]);
      // Inactive cyclic fields are frozen state and retain their histories.
      cf::CondBranchOp::create(
          builder, location, field.enabled, probe,
          ValueRange{entryAssignment, cyclicMasks[stage], entryState, field.key,
                     field.position, field.domain, constant32(field.offset),
                     constant32(field.width), constant32(stage)},
          next, ValueRange{entryAssignment, entryState});

      unit.setCurrent(accepted[stage]);
      sim::SimRefStoreOp::create(builder, location, acceptedKey,
                                 cyclicKeys[stage]);
      sim::SimRefStoreOp::create(builder, location, acceptedPosition,
                                 cyclicPositions[stage]);
      sim::SimRefStoreOp::create(builder, location, acceptedDomain,
                                 cyclicDomains[stage]);
      cf::BranchOp::create(builder, location, next,
                           ValueRange{acceptedAssignment, acceptedState});
    }

    unit.setCurrent(probe);
    auto cycle = sim::SimRandomCycleSampleOp::create(
        builder, location, function.getBody().front().getArgument(0),
        probeAssignment, probeMask, relevantConstraintMode, probeState,
        increment, probeKey, probePosition, probeDomain, probeOffset,
        probeWidth, programCaptures, getSamplerProgram());
    cf::CondBranchOp::create(builder, location, cycle.getSuccess(),
                             probeAccepted, ValueRange{}, failedBlock,
                             ValueRange{});

    unit.setCurrent(probeAccepted);
    auto caseType = RankedTensorType::get({static_cast<int64_t>(stages.size())},
                                          builder.getI32Type());
    auto caseValues = DenseIntElementsAttr::get(caseType, ArrayRef(stages));
    SmallVector<Value> acceptedValues{
        cycle.getAssignment(), cycle.getNextRngState(), cycle.getNextKey(),
        cycle.getNextPosition(), cycle.getNextDomain()};
    SmallVector<ValueRange> acceptedOperands(stages.size(),
                                             ValueRange(acceptedValues));
    cf::SwitchOp::create(builder, location, probeStage, failedBlock,
                         ValueRange{}, caseValues, accepted, acceptedOperands);

    unit.setCurrent(finalEntry);
    auto solve = sim::SimRandomSolveWideOp::create(
        builder, location, function.getBody().front().getArgument(0),
        finalCandidate, mutableMask, relevantConstraintMode,
        constant64(fallbackAttempts), finalInputState, increment,
        programCaptures, getSamplerProgram());
    cf::CondBranchOp::create(
        builder, location, solve.getSuccess(), finalAccepted,
        ValueRange{solve.getAssignment(), solve.getNextRngState()}, failedBlock,
        ValueRange{});

    unit.setCurrent(finalAccepted);
    storeRandomState(finalState);
    cf::BranchOp::create(builder, location, commit,
                         ValueRange{finalAssignment});
  }

  // A randc value is solved before ordinary random variables, but a value
  // excluded by the active constraints is skipped rather than making the
  // whole randomize call fail. For the single-property case there are no
  // later random variables to solve, so walk the remainder of the keyed
  // permutation directly. Count semantic values (rather than raw encoded
  // positions) so enum holes do not consume the exhaustion budget.
  //
  // IEEE 1800-2017 18.4.2 requires a new permutation when none of the
  // remaining values can satisfy the constraints. Trying one complete
  // semantic domain also proves that a fixed active constraint set is
  // unsatisfiable without looping forever.
  if (singleRandCLoop) {
    const Property &property = planned.front();
    uint64_t semanticCardinality = propertyDomainCardinality(property);
    Value randcCandidate =
        singleRandCLoop->addArgument(assignmentType, location);
    Value randcKey = singleRandCLoop->addArgument(i64, location);
    Value randcPosition = singleRandCLoop->addArgument(i64, location);
    Value randcRemaining = singleRandCLoop->addArgument(i64, location);
    Value randcFreshCycle =
        singleRandCLoop->addArgument(builder.getI1Type(), location);
    Value advanceKey = singleRandCAdvance->addArgument(i64, location);
    Value advancePosition = singleRandCAdvance->addArgument(i64, location);
    Value advanceRemaining = singleRandCAdvance->addArgument(i64, location);
    Value advanceFreshCycle =
        singleRandCAdvance->addArgument(builder.getI1Type(), location);
    Value commitCandidate =
        singleRandCCommit->addArgument(assignmentType, location);
    Value commitKey = singleRandCCommit->addArgument(i64, location);
    Value commitPosition = singleRandCCommit->addArgument(i64, location);

    unit.setCurrent(singleRandCLoop);
    FailureOr<ConstraintCheck> randcCheck =
        materializeConstraintCheck(randcCandidate);
    if (failed(randcCheck))
      return failure();
    cf::CondBranchOp::create(
        builder, location, randcCheck->preferred, singleRandCCommit,
        ValueRange{randcCandidate, randcKey, randcPosition}, singleRandCAdvance,
        ValueRange{randcKey, randcPosition, randcRemaining, randcFreshCycle});

    unit.setCurrent(singleRandCAdvance);
    Value nextRemaining = arith::SubIOp::create(
        builder, location, advanceRemaining, constant64(1));
    if (semanticCardinality == 1) {
      cf::BranchOp::create(builder, location, failedBlock, ValueRange{});
    } else {
      Value exhausted =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                nextRemaining, constant64(0));
      exhausted = arith::AndIOp::create(builder, location, exhausted,
                                        advanceFreshCycle);
      Block *candidateEntry = unit.addBlock();
      Block *rekeyBlock = unit.addBlock();
      Block *cycleBlock = unit.addBlock();
      Value entryKey = candidateEntry->addArgument(i64, location);
      Value entryPosition = candidateEntry->addArgument(i64, location);
      Value entryRemaining = candidateEntry->addArgument(i64, location);
      Value entryFreshCycle =
          candidateEntry->addArgument(builder.getI1Type(), location);
      Value activeKey = cycleBlock->addArgument(i64, location);
      Value activePosition = cycleBlock->addArgument(i64, location);
      Value activeRemaining = cycleBlock->addArgument(i64, location);
      Value activeFreshCycle =
          cycleBlock->addArgument(builder.getI1Type(), location);
      cf::CondBranchOp::create(builder, location, exhausted, failedBlock,
                               ValueRange{}, candidateEntry,
                               ValueRange{advanceKey, advancePosition,
                                          nextRemaining, advanceFreshCycle});

      unit.setCurrent(candidateEntry);
      Value needsRekey =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                entryPosition, constant64(0));
      cf::CondBranchOp::create(
          builder, location, needsRekey, rekeyBlock, ValueRange{}, cycleBlock,
          ValueRange{entryKey, entryPosition, entryRemaining, entryFreshCycle});

      unit.setCurrent(rekeyBlock);
      Value rekeyState = loadRandomState();
      Value newKey = next64(rekeyState);
      storeRandomState(rekeyState);
      cf::BranchOp::create(
          builder, location, cycleBlock,
          ValueRange{newKey, entryPosition, constant64(semanticCardinality),
                     arith::ConstantOp::create(builder, location,
                                               builder.getI1Type(),
                                               builder.getBoolAttr(true))});

      unit.setCurrent(cycleBlock);
      unsigned cycleWidth = llvm::Log2_64_Ceil(semanticCardinality);
      auto cycle = sim::SimRandomCycleNextOp::create(
          builder, location, activeKey, activePosition,
          builder.getI32IntegerAttr(cycleWidth));
      Value valid = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, cycle.getValue(),
          constant64(semanticCardinality));
      Value semanticValue =
          property.domains.empty()
              ? cycle.getValue()
              : materializePropertyDomainIndex(property, cycle.getValue());
      if (semanticValue.getType() != assignmentType)
        semanticValue = arith::ExtUIOp::create(builder, location,
                                               assignmentType, semanticValue);
      cf::CondBranchOp::create(builder, location, valid, singleRandCLoop,
                               ValueRange{semanticValue, activeKey,
                                          cycle.getNextPosition(),
                                          activeRemaining, activeFreshCycle},
                               candidateEntry,
                               ValueRange{activeKey, cycle.getNextPosition(),
                                          activeRemaining, activeFreshCycle});
    }

    unit.setCurrent(singleRandCCommit);
    FailureOr<SmallVector<Value>> candidates =
        materializeCandidates(commitCandidate);
    if (failed(candidates))
      return failure();
    if (failed(storeProperty(property, candidates->front())) ||
        failed(unit.storeReference(property.randcKeyReference, commitKey,
                                   location)) ||
        failed(unit.storeReference(property.randcPositionReference,
                                   commitPosition, location)))
      return failure();
    cf::BranchOp::create(builder, location, postBlock);
  }

  if (foreachRankEntry) {
    // The compiler's semantic domains form a mixed-radix assignment space.
    // Visit every rank once and reservoir-sample the satisfying assignments.
    // Starting a cyclic scan at a random rank and taking its first solution
    // would weight solutions by the preceding gaps instead of uniformly.
    Value initialState = foreachRankEntry->addArgument(i64, location);
    Block *rankLoop = unit.addBlock();
    Value rank = rankLoop->addArgument(i64, location);
    Value count = rankLoop->addArgument(i64, location);
    Value selected = rankLoop->addArgument(assignmentType, location);
    Value stream = rankLoop->addArgument(i64, location);
    Block *accepted = unit.addBlock();
    Block *rankAdvance = unit.addBlock();
    Value nextCount = rankAdvance->addArgument(i64, location);
    Value nextSelected = rankAdvance->addArgument(assignmentType, location);
    Value nextStream = rankAdvance->addArgument(i64, location);
    Block *finished = unit.addBlock();
    Value finalCount = finished->addArgument(i64, location);
    Value finalSelected = finished->addArgument(assignmentType, location);
    Value finalStream = finished->addArgument(i64, location);
    Block *successful = unit.addBlock();

    unit.setCurrent(foreachRankEntry);
    cf::BranchOp::create(
        builder, location, rankLoop,
        ValueRange{constant64(0), constant64(0), zeroAssignment, initialState});
    unit.setCurrent(rankLoop);
    Value remaining = rank;
    Value candidate = zeroAssignment;
    for (auto [index, property] : llvm::enumerate(planned)) {
      uint64_t cardinality = propertyDomainCardinality(property);
      Value fieldIndex = arith::RemUIOp::create(builder, location, remaining,
                                                constant64(cardinality));
      remaining = arith::DivUIOp::create(builder, location, remaining,
                                         constant64(cardinality));
      Value bits = property.domains.empty()
                       ? fieldIndex
                       : materializePropertyDomainIndex(property, fieldIndex);
      if (bits.getType() != assignmentType)
        bits = arith::ExtUIOp::create(builder, location, assignmentType, bits);
      if (propertyOffsets[index]) {
        Value shift = constant64(propertyOffsets[index]);
        if (assignmentType != i64)
          shift =
              arith::ExtUIOp::create(builder, location, assignmentType, shift);
        bits = arith::ShLIOp::create(builder, location, bits, shift);
      }
      candidate = arith::OrIOp::create(builder, location, candidate, bits);
    }
    candidate = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, candidate, mutableMask),
        fixedAssignment);
    FailureOr<ConstraintCheck> check = materializeConstraintCheck(candidate);
    if (failed(check))
      return failure();
    cf::CondBranchOp::create(builder, location, check->hard, accepted,
                             ValueRange{}, rankAdvance,
                             ValueRange{count, selected, stream});

    unit.setCurrent(accepted);
    Value acceptedCount =
        arith::AddIOp::create(builder, location, count, constant64(1));
    Value acceptedState = stream;
    Value draw = next64(acceptedState);
    Value choice =
        sampleDynamicBoundedIndex(acceptedCount, draw, acceptedState);
    Value replace = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, choice, constant64(0));
    Value acceptedValue = arith::SelectOp::create(builder, location, replace,
                                                  candidate, selected);
    cf::BranchOp::create(
        builder, location, rankAdvance,
        ValueRange{acceptedCount, acceptedValue, acceptedState});

    unit.setCurrent(rankAdvance);
    Value nextRank =
        arith::AddIOp::create(builder, location, rank, constant64(1));
    Value exhausted =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              nextRank, constant64(fallbackAttempts));
    cf::CondBranchOp::create(
        builder, location, exhausted, finished,
        ValueRange{nextCount, nextSelected, nextStream}, rankLoop,
        ValueRange{nextRank, nextCount, nextSelected, nextStream});

    unit.setCurrent(finished);
    Value found = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, finalCount, constant64(0));
    cf::CondBranchOp::create(builder, location, found, successful, ValueRange{},
                             failedBlock, ValueRange{});
    unit.setCurrent(successful);
    storeRandomState(finalStream);
    cf::BranchOp::create(builder, location, commit, ValueRange{finalSelected});
  }

  unit.setCurrent(disabledCheckBlock);
  FailureOr<ConstraintCheck> disabledCheck =
      materializeConstraintCheck(currentAssignment);
  if (failed(disabledCheck))
    return failure();
  if (resizedPlans.empty())
    cf::CondBranchOp::create(builder, location, disabledCheck->hard, postBlock,
                             ValueRange{}, failedBlock, ValueRange{});
  else
    cf::CondBranchOp::create(builder, location, disabledCheck->hard, commit,
                             ValueRange{currentAssignment}, failedBlock,
                             ValueRange{});

  unit.setCurrent(loop);
  FailureOr<Value> proposal =
      materializeProposal(counter, loopSampledDomainIndices);
  if (failed(proposal))
    return failure();
  if (exactProposal) {
    Block *partialCheck = unit.addBlock();
    cf::CondBranchOp::create(builder, location, randomizationEnabled, commit,
                             ValueRange{*proposal}, partialCheck, ValueRange{});
    unit.setCurrent(partialCheck);
    Value assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, *proposal, mutableMask),
        fixedAssignment);
    FailureOr<ConstraintCheck> check = materializeConstraintCheck(assignment);
    if (failed(check))
      return failure();
    cf::CondBranchOp::create(builder, location, check->preferred, commit,
                             ValueRange{assignment}, advance, ValueRange{});
  } else {
    Value assignment = arith::OrIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, *proposal, mutableMask),
        fixedAssignment);
    FailureOr<ConstraintCheck> check = materializeConstraintCheck(assignment);
    if (failed(check))
      return failure();
    cf::CondBranchOp::create(builder, location, check->preferred, commit,
                             ValueRange{assignment}, advance, ValueRange{});
  }
  unit.setCurrent(advance);
  // Retrying adjacent aggregate assignments can leave a higher random field
  // unchanged for the entire bounded sampling window.  Besides biasing the
  // accepted solutions, that makes a dense conditional constraint such as
  // `guard -> value == 0` spuriously fail whenever `guard` is packed above a
  // wide value.  Draw a fresh aggregate proposal and fresh independently
  // sampled domain indices for every retry.  Rejection sampling from the
  // uniform object stream preserves the required uniform distribution over
  // accepted legal assignments.
  Value next;
  SmallVector<Value> nextSampledDomainIndices;
  if (hasRuntimeForeachConstraint) {
    // The dynamic predicate is absent from the fixed-arity residual program.
    // Traverse the bounded aggregate domain cyclically from the initial
    // object-stream draw so a complete domain (at most 2^20 assignments) is
    // proved rather than probabilistically sampled with replacement.
    next = arith::AddIOp::create(builder, location, counter,
                                 constantAssignment64(1));
    nextSampledDomainIndices.assign(loopSampledDomainIndices.begin(),
                                    loopSampledDomainIndices.end());
  } else {
    Value retryState = loadRandomState();
    next = nextAssignment(retryState);
    nextSampledDomainIndices = sampleProposalDomainIndices(retryState);
    storeRandomState(retryState);
  }
  next = arith::OrIOp::create(
      builder, location,
      arith::AndIOp::create(builder, location, next, mutableMask),
      fixedAssignment);
  Value nextAttempt =
      arith::AddIOp::create(builder, location, attempt, constant64(1));
  Value exhausted = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::uge, nextAttempt,
      constant64(hasRuntimeForeachConstraint ? fallbackAttempts : 64));
  SmallVector<Value> retryArguments{next, nextAttempt};
  llvm::append_range(retryArguments, nextSampledDomainIndices);
  if (hasRuntimeForeachConstraint)
    cf::CondBranchOp::create(builder, location, exhausted, failedBlock,
                             ValueRange{}, loop, retryArguments);
  else
    cf::CondBranchOp::create(builder, location, exhausted, fallbackBlock,
                             ValueRange{next}, loop, retryArguments);

  unit.setCurrent(fallbackBlock);
  if (analysis.satisfiability == solver::Satisfiability::Unsatisfiable) {
    // Emit the compile-time unsatisfiability warning only when the hard
    // constraints remain unsatisfiable for every possible state of
    // constraint_mode (IEEE 1800-2023 18.9) and rand_mode (18.8) at this call.
    // Per-element container plans (which run zero times when empty) and shared
    // dispatch helpers never emit standalone warnings.
    if (!elementBindings &&
        !sim::has<sim::metadata::RandomizeHelperReceiver>(op)) {
      uint64_t fixedConstraintModes = 0;
      if (scopeRandomize || constraintCount == 0) {
        fixedConstraintModes = UINT64_MAX;
      } else if (auto fixedAttr =
                     sim::get<sim::metadata::RandomFixedConstraintModes>(op)) {
        fixedConstraintModes = fixedAttr.getValue().getZExtValue();
      }
      // A nested rand object handle may be null at runtime unless this
      // alternative was selected under an explicit non-null nested dispatch
      // (IEEE 1800-2023 18.4, 18.5.8). A null handle disables all constraints
      // owned by that nested object.
      if (nestedConstraintModes) {
        auto selectedPlans = sim::get<sim::metadata::RandomizeNestedPlans>(op);
        auto isSelectedNonNull = [&](sim::RandomNestedObjectAttr object) {
          if (!selectedPlans)
            return false;
          SmallVector<Attribute> path;
          path.push_back(object.getField());
          if (auto element = object.getElement())
            path.push_back(element);
          if (ArrayAttr steps = object.getPath())
            for (auto step : steps.getAsRange<sim::RandomObjectStepAttr>()) {
              path.push_back(step.getField());
              if (auto element = step.getElement())
                path.push_back(element);
            }
          return llvm::any_of(
              selectedPlans.getAsRange<sim::RandomNestedSelectionAttr>(),
              [&](sim::RandomNestedSelectionAttr selection) {
                if (!selection.getTarget())
                  return false;
                if (ArrayAttr selPath = selection.getPath())
                  return selPath.getValue() == ArrayRef<Attribute>(path);
                return path.size() == 1 &&
                       selection.getField() == object.getField();
              });
        };
        for (auto entry : nestedConstraintModes
                              .getAsRange<sim::RandomNestedConstraintsAttr>()) {
          if (isSelectedNonNull(entry.getObject()))
            continue;
          for (int64_t index : entry.getGlobalIndices().asArrayRef())
            if (index >= 0 && index < 64)
              fixedConstraintModes &= ~(uint64_t{1} << index);
        }
      }
      SmallVector<bool> fixedDomainModes;
      if (hasFiniteDomains) {
        auto fixedPropsAttr =
            sim::get<sim::metadata::RandomFixedPropertyModes>(op);
        ArrayRef<bool> fixedProps =
            fixedPropsAttr ? fixedPropsAttr.asArrayRef() : ArrayRef<bool>{};
        for (auto [index, property] : llvm::enumerate(planned)) {
          bool propertyFixed =
              property.isContainerSize ||
              (!checkerOnly && (scopeRandomize || (index < fixedProps.size() &&
                                                   fixedProps[index])));
          fixedDomainModes.append(property.domains.size(), propertyFixed);
        }
      }
      uint64_t allBlocksMask = constraintCount == 64
                                   ? UINT64_MAX
                                   : (uint64_t{1} << constraintCount) - 1;
      bool allFixed =
          (fixedConstraintModes & allBlocksMask) == allBlocksMask &&
          llvm::all_of(fixedDomainModes, [](bool fixed) { return fixed; });
      bool unconditionallyUnsat =
          allFixed ||
          solver::checkUnconditionalRandomSatisfiability(
              program.data(), program.size(), fixedConstraintModes,
              fixedDomainModes) == solver::Satisfiability::Unsatisfiable;
      if (unconditionallyUnsat) {
        if (unit.randomUnsatBackend)
          *unit.randomUnsatBackend = analysis.backend;
        else
          emitWarning(location)
              << "randomize hard constraints are statically unsatisfiable ("
              << analysis.backend << ")";
      }
    }
    cf::BranchOp::create(builder, location, failedBlock, ValueRange{});
  } else if (wideProgram) {
    Value fallbackState = loadRandomState();
    auto fallback = sim::SimRandomSolveWideOp::create(
        builder, location, function.getBody().front().getArgument(0),
        fallbackStart, mutableMask, relevantConstraintMode,
        constant64(fallbackAttempts), fallbackState, increment, programCaptures,
        getSamplerProgram());
    storeRandomState(fallback.getNextRngState());
    cf::CondBranchOp::create(builder, location, fallback.getSuccess(), commit,
                             ValueRange{fallback.getAssignment()}, failedBlock,
                             ValueRange{});
  } else {
    Value fallbackState = loadRandomState();
    auto fallback = sim::SimRandomSolveOp::create(
        builder, location, function.getBody().front().getArgument(0),
        fallbackStart, mutableMask, relevantConstraintMode,
        constant64(fallbackAttempts), fallbackState, increment, programCaptures,
        getSamplerProgram());
    storeRandomState(fallback.getNextRngState());
    cf::CondBranchOp::create(builder, location, fallback.getSuccess(), commit,
                             ValueRange{fallback.getAssignment()}, failedBlock,
                             ValueRange{});
  }

  unit.setCurrent(modeSamplingDispatchBlock);
  storeRandomState(modeState);
  if (foreachRankEntry)
    cf::BranchOp::create(builder, location, foreachRankEntry,
                         ValueRange{modeState});
  else if (!hasRuntimeForeachConstraint &&
           (hasRealProgram || weightedRequiresRuntime || hasSolveBefore ||
            hasFiniteDomains || !discardAwareSizes.empty()))
    cf::BranchOp::create(builder, location, modeFallbackBlock,
                         ValueRange{modeStart});
  else
    cf::BranchOp::create(builder, location, modeLoop,
                         ValueRange{modeStart, constant64(0)});

  unit.setCurrent(modeLoop);
  FailureOr<ConstraintCheck> modeCheck =
      materializeConstraintCheck(modeCounter);
  if (failed(modeCheck))
    return failure();
  cf::CondBranchOp::create(builder, location, modeCheck->preferred, commit,
                           ValueRange{modeCounter}, modeAdvance, ValueRange{});

  unit.setCurrent(modeAdvance);
  Value modeNext;
  if (hasRuntimeForeachConstraint) {
    modeNext = arith::AddIOp::create(builder, location, modeCounter,
                                     constantAssignment64(1));
  } else {
    Value modeRetryState = loadRandomState();
    modeNext = nextAssignment(modeRetryState);
    storeRandomState(modeRetryState);
  }
  modeNext = arith::OrIOp::create(
      builder, location,
      arith::AndIOp::create(builder, location, modeNext, mutableMask),
      fixedAssignment);
  Value modeNextAttempt =
      arith::AddIOp::create(builder, location, modeAttempt, constant64(1));
  Value modeExhausted = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::uge, modeNextAttempt,
      constant64(hasRuntimeForeachConstraint ? fallbackAttempts : 64));
  if (hasRuntimeForeachConstraint)
    cf::CondBranchOp::create(builder, location, modeExhausted, failedBlock,
                             ValueRange{}, modeLoop,
                             ValueRange{modeNext, modeNextAttempt});
  else
    cf::CondBranchOp::create(builder, location, modeExhausted,
                             modeFallbackBlock, ValueRange{modeNext}, modeLoop,
                             ValueRange{modeNext, modeNextAttempt});

  unit.setCurrent(modeFallbackBlock);
  if (wideProgram) {
    Value fallbackState = loadRandomState();
    auto modeFallback = sim::SimRandomSolveWideOp::create(
        builder, location, function.getBody().front().getArgument(0),
        modeFallbackStart, mutableMask, relevantConstraintMode,
        constant64(fallbackAttempts), fallbackState, increment, programCaptures,
        getSamplerProgram());
    storeRandomState(modeFallback.getNextRngState());
    cf::CondBranchOp::create(builder, location, modeFallback.getSuccess(),
                             commit, ValueRange{modeFallback.getAssignment()},
                             failedBlock, ValueRange{});
  } else {
    Value fallbackState = loadRandomState();
    auto modeFallback = sim::SimRandomSolveOp::create(
        builder, location, function.getBody().front().getArgument(0),
        modeFallbackStart, mutableMask, relevantConstraintMode,
        constant64(fallbackAttempts), fallbackState, increment, programCaptures,
        getSamplerProgram());
    storeRandomState(modeFallback.getNextRngState());
    cf::CondBranchOp::create(builder, location, modeFallback.getSuccess(),
                             commit, ValueRange{modeFallback.getAssignment()},
                             failedBlock, ValueRange{});
  }

  // Static UNSAT is known for every possible runtime capture value when all
  // constraint blocks are enabled. Bypass planned sampling instead of spending
  // its deterministic rejection budget on a set the compiler has already
  // proved impossible. A disabled block takes the separate live-mask path,
  // where the reduced constraint set may be satisfiable. The object stream
  // draw above remains observable in either case.
  unit.setCurrent(dispatchBlock);
  if (analysis.satisfiability == solver::Satisfiability::Unsatisfiable)
    cf::BranchOp::create(builder, location, failedBlock, ValueRange{});
  else if (foreachRankEntry)
    cf::BranchOp::create(builder, location, foreachRankEntry,
                         ValueRange{state});
  else if (singleRandCLoop)
    cf::BranchOp::create(
        builder, location, singleRandCLoop,
        ValueRange{fixedAssignment, planned.front().nextRandcKey,
                   planned.front().nextRandcPosition,
                   constant64(propertyDomainCardinality(planned.front())),
                   arith::ConstantOp::create(builder, location,
                                             builder.getI1Type(),
                                             builder.getBoolAttr(false))});
  else if (solveBeforeRequiresRuntime)
    cf::BranchOp::create(builder, location, fallbackBlock, ValueRange{start});
  else {
    SmallVector<Value> initialArguments{start, constant64(0)};
    llvm::append_range(initialArguments, sampledDomainIndices);
    cf::BranchOp::create(builder, location, loop, initialArguments);
  }

  unit.setCurrent(commit);
  FailureOr<SmallVector<Value>> committed =
      materializeCandidates(commitCounter);
  if (failed(committed))
    return failure();
  // 18.5.7.1 (lrm-2023.txt:35213–35220): the size solver settles the
  // shape before creating the iterative constraints. Use a tentative resize
  // so a failed element solve leaves the old container and scalar fields.
  for (auto [plan, index] : resizedPlans) {
    auto bits = unit.toPackedScalar((*committed)[index], location);
    if (failed(bits))
      return failure();
    auto size = unit.convert(*bits, i64, false, location, false);
    if (failed(size) || failed(stageElements(plan, *size)))
      return failure();
  }
  Block *commitDone = unit.addBlock();
  for (auto [index, entry] :
       llvm::enumerate(llvm::zip_equal(planned, *committed, propertyEnabled))) {
    auto [property, candidate, enabled] = entry;
    if (stagedSizeProperties.contains(index))
      continue;
    if (discardAwareSizes.contains(index)) {
      Value changed =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                candidate, property.currentValue);
      enabled = arith::AndIOp::create(builder, location, enabled, changed);
    }
    Block *store = unit.addBlock();
    Block *nextProperty = unit.addBlock();
    cf::CondBranchOp::create(builder, location, enabled, store, ValueRange{},
                             nextProperty, ValueRange{});
    unit.setCurrent(store);
    if (property.disabledElements &&
        isa<sim::LogicType>(property.originalScalar.getType())) {
      // Select entire four-state leaves. Ordinary bitwise masking would turn
      // preserved Z symbols into X and violate the inactive-value contract.
      FailureOr<Value> scalar = toRandomScalar(candidate, location);
      if (failed(scalar))
        return failure();
      auto bitmapType = cast<IntegerType>(property.disabledElements.getType());
      Type leafType =
          sim::LogicType::get(function.getContext(), property.elementWidth);
      SmallVector<Value> leaves;
      for (unsigned leaf = bitmapType.getWidth(); leaf != 0; --leaf) {
        Value oldLeaf = sim::SimLogicExtractOp::create(
            builder, location, leafType, property.originalScalar,
            builder.getI64IntegerAttr(uint64_t{leaf - 1} *
                                      property.elementWidth));
        Value newLeaf = sim::SimLogicExtractOp::create(
            builder, location, leafType, *scalar,
            builder.getI64IntegerAttr(uint64_t{leaf - 1} *
                                      property.elementWidth));
        Value bit = arith::ConstantOp::create(
            builder, location, bitmapType,
            builder.getIntegerAttr(
                bitmapType,
                APInt::getOneBitSet(bitmapType.getWidth(), leaf - 1)));
        Value zero = arith::ConstantOp::create(
            builder, location, bitmapType,
            builder.getIntegerAttr(bitmapType,
                                   APInt(bitmapType.getWidth(), 0)));
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            arith::AndIOp::create(builder, location, property.disabledElements,
                                  bit),
            zero);
        leaves.push_back(arith::SelectOp::create(builder, location, active,
                                                 newLeaf, oldLeaf));
      }
      Value preserved = leaves.size() == 1
                            ? leaves.front()
                            : sim::SimLogicConcatOp::create(
                                  builder, location,
                                  property.originalScalar.getType(), leaves)
                                  .getResult();
      FailureOr<Value> array =
          unit.convertFixedBitstreamTarget(preserved, property.type, location);
      if (failed(array))
        return failure();
      candidate = *array;
    }
    if (property.nestedObjectReference) {
      FailureOr<Value> loadedObject = unit.loadRandomObject(
          property.nestedObjectReference, property.nestedObjectSlot, location);
      if (failed(loadedObject))
        return failure();
      Value object = *loadedObject;
      if (object.getType() != property.nestedObjectType)
        object = sim::SimClassCastOp::create(builder, location,
                                             property.nestedObjectType, object);
      auto concreteType = cast<sim::ClassHandleType>(property.nestedObjectType);
      for (const ObjectPathElement &element : property.nestedObjectPath) {
        FailureOr<Value> loadedEdge = unit.loadRandomObject(
            object, element.slot, element.storageType, location);
        if (failed(loadedEdge))
          return failure();
        object = *loadedEdge;
        if (object.getType() != element.concreteType)
          object = sim::SimClassCastOp::create(builder, location,
                                               element.concreteType, object);
        concreteType = cast<sim::ClassHandleType>(element.concreteType);
      }
      Type nestedFieldType =
          property.isContainerSize || property.isContainerElements
              ? property.containerType
              : property.type;
      Type fieldReferenceType = sim::ManagedRefType::get(
          function.getContext(), nestedFieldType, concreteType.getClassName());
      Value fieldReference = sim::SimClassFieldRefOp::create(
          builder, location, fieldReferenceType, object, property.nestedField);
      if (property.isContainerSize) {
        // A never-allocated container has no element metadata to copy;
        // give it an empty allocation first (IEEE 1800-2023 18.4 resizes).
        FailureOr<Value> oldContainer =
            unit.loadReference(fieldReference, location);
        if (succeeded(oldContainer))
          oldContainer =
              unit.ensureSequentialContainer(*oldContainer, location);
        FailureOr<Value> scalarSize = unit.toPackedScalar(candidate, location);
        FailureOr<Value> size =
            succeeded(scalarSize)
                ? unit.convert(*scalarSize, i64, false, location, false)
                : FailureOr<Value>(failure());
        if (failed(oldContainer) || failed(size))
          return failure();
        Value resized = sim::SimContainerCreateLikeOp::create(
            builder, location, property.containerType, *oldContainer,
            *oldContainer, *size);
        sim::SimManagedStoreOp::create(builder, location, resized,
                                       fieldReference);
      } else if (property.isContainerElements) {
        FailureOr<Value> container =
            unit.loadReference(fieldReference, location);
        if (failed(container))
          return failure();
        storeContainerElements(property, *container, candidate);
      } else if (failed(unit.storeReference(fieldReference, candidate,
                                            location))) {
        return failure();
      }
    } else if (property.isContainerSize) {
      FailureOr<Value> oldContainer = loadContainerProperty(property);
      if (succeeded(oldContainer))
        oldContainer = unit.ensureSequentialContainer(*oldContainer, location);
      FailureOr<Value> scalarSize = unit.toPackedScalar(candidate, location);
      FailureOr<Value> size =
          succeeded(scalarSize)
              ? unit.convert(*scalarSize, i64, false, location, false)
              : FailureOr<Value>(failure());
      if (failed(oldContainer) || failed(size))
        return failure();
      Value resized = sim::SimContainerCreateLikeOp::create(
          builder, location, property.containerType, *oldContainer,
          *oldContainer, *size);
      // The resize creates a fresh container, so these stores can take it
      // directly. Scope variables are visible to implicit sensitivity
      // tracking, which excludes variables written by this statement.
      if (scopeRandomize)
        unit.recordImplicitWrite(property.reference);
      if (property.storagePath) {
        if (failed(storeProperty(property, resized)))
          return failure();
      } else if (isa<sim::ManagedRefType>(property.reference.getType()))
        sim::SimManagedStoreOp::create(builder, location, resized,
                                       property.reference);
      else if (isa<sim::RefType>(property.reference.getType()))
        sim::SimRefStoreOp::create(builder, location, resized,
                                   property.reference);
      else if (failed(
                   unit.storeReference(property.reference, resized, location)))
        return failure();
    } else if (property.isContainerElements) {
      FailureOr<Value> container = loadContainerProperty(property);
      if (failed(container))
        return failure();
      storeContainerElements(property, *container, candidate);
    } else if (failed(storeProperty(property, candidate)))
      return failure();
    if (property.isRandC) {
      Value key = property.nextRandcKey;
      Value position = property.nextRandcPosition;
      if (useCyclicPlan) {
        auto readHistory = [&, &index = index](
                               Type type, ArrayRef<Value> references) -> Value {
          unsigned cursor = cyclicFieldRanges[index].first;
          std::function<Value(Type)> build = [&](Type valueType) -> Value {
            if (auto array = dyn_cast<sim::UnpackedArrayType>(valueType)) {
              SmallVector<Value> elements;
              for (unsigned ordinal = 0;
                   ordinal != sim::getAggregateNumElements(array); ++ordinal)
                elements.push_back(build(array.getElementType()));
              return sim::SimAggregateConstructOp::create(builder, location,
                                                          valueType, elements);
            }
            return sim::SimRefLoadOp::create(builder, location, valueType,
                                             references[cursor++]);
          };
          Value result = build(type);
          assert(cursor == cyclicFieldRanges[index].second &&
                 "cyclic history shape mismatch");
          return result;
        };
        key = readHistory(
            unit.getReferenceElementType(property.randcKeyReference),
            cyclicKeys);
        position = readHistory(
            unit.getReferenceElementType(property.randcPositionReference),
            cyclicPositions);
        Value domain = readHistory(
            unit.getReferenceElementType(property.randcDomainReference),
            cyclicDomains);
        if (failed(unit.storeReference(property.randcDomainReference, domain,
                                       location)))
          return failure();
      }
      if (failed(
              unit.storeReference(property.randcKeyReference, key, location)) ||
          failed(unit.storeReference(property.randcPositionReference, position,
                                     location)))
        return failure();
    }
    cf::BranchOp::create(builder, location, nextProperty);
    unit.setCurrent(nextProperty);
  }
  cf::BranchOp::create(builder, location, commitDone);
  unit.setCurrent(commitDone);
  struct NestedContainerRuntime {
    Type ownerType;
    FlatSymbolRefAttr field;
    Value objectID;
    Value active;
  };
  SmallVector<NestedContainerRuntime> nestedContainerRuntimes;
  for (auto [containerIndex, property] : llvm::enumerate(plannedContainers)) {
    if (property.inertClassHandles)
      continue;
    Block *entryBlock = unit.addBlock();
    Block *header = unit.addBlock();
    Block *body = unit.addBlock();
    Block *nextProperty = unit.addBlock();
    Value propertyMode =
        arith::AndIOp::create(builder, location, relevantMode,
                              constant64(uint64_t{1} << property.modeIndex));
    Value enabled =
        checkerOnly
            ? arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                        builder.getBoolAttr(false))
                  .getResult()
            : arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                    propertyMode, constant64(0))
                  .getResult();
    Value container;
    Block *randomizeBlock;
    if (property.nestedObjectReference) {
      bool needsIdentity = containerNeedsIdentity[containerIndex];
      Block *inactiveBlock = needsIdentity ? unit.addBlock() : nextProperty;
      cf::CondBranchOp::create(builder, location, enabled, entryBlock,
                               ValueRange{}, inactiveBlock, ValueRange{});
      unit.setCurrent(entryBlock);
      FailureOr<Value> loadedObject = unit.loadRandomObject(
          property.nestedObjectReference, property.nestedObjectSlot, location);
      if (failed(loadedObject))
        return failure();
      Value isNull = sim::SimManagedIsNullOp::create(
          builder, location, builder.getI1Type(), *loadedObject);
      Block *objectBlock = unit.addBlock();
      cf::CondBranchOp::create(builder, location, isNull, inactiveBlock,
                               ValueRange{}, objectBlock, ValueRange{});
      unit.setCurrent(objectBlock);
      Value object = *loadedObject;
      if (object.getType() != property.nestedObjectType)
        object = sim::SimClassCastOp::create(builder, location,
                                             property.nestedObjectType, object);
      auto concreteType = cast<sim::ClassHandleType>(property.nestedObjectType);
      FlatSymbolRefAttr objectModeField = property.nestedModeField;
      for (const ObjectPathElement &element : property.nestedObjectPath) {
        Type modeReferenceType = sim::ManagedRefType::get(
            function.getContext(), i64, concreteType.getClassName());
        Value modeReference = sim::SimClassFieldRefOp::create(
            builder, location, modeReferenceType, object, objectModeField);
        Value objectMode = sim::SimManagedLoadOp::create(builder, location, i64,
                                                         modeReference);
        Value edgeModeBit =
            arith::AndIOp::create(builder, location, objectMode,
                                  constant64(uint64_t{1} << element.modeIndex));
        Value edgeEnabled =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  edgeModeBit, constant64(0));
        FailureOr<Value> loadedEdge = unit.loadRandomObject(
            object, element.slot, element.storageType, location);
        if (failed(loadedEdge))
          return failure();
        Value edgeNull = sim::SimManagedIsNullOp::create(
            builder, location, builder.getI1Type(), *loadedEdge);
        Value edgeNonNull = arith::XOrIOp::create(
            builder, location, edgeNull,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
        Value edgeActive =
            arith::AndIOp::create(builder, location, edgeEnabled, edgeNonNull);
        Block *edgeBlock = unit.addBlock();
        cf::CondBranchOp::create(builder, location, edgeActive, edgeBlock,
                                 ValueRange{}, inactiveBlock, ValueRange{});
        unit.setCurrent(edgeBlock);
        object = *loadedEdge;
        if (object.getType() != element.concreteType)
          object = sim::SimClassCastOp::create(builder, location,
                                               element.concreteType, object);
        concreteType = cast<sim::ClassHandleType>(element.concreteType);
        objectModeField = element.modeField;
      }
      Type modeReferenceType = sim::ManagedRefType::get(
          function.getContext(), i64, concreteType.getClassName());
      Value childModeReference = sim::SimClassFieldRefOp::create(
          builder, location, modeReferenceType, object, objectModeField);
      Value childMode = sim::SimManagedLoadOp::create(builder, location, i64,
                                                      childModeReference);
      Value childModeBit = arith::AndIOp::create(
          builder, location, childMode,
          constant64(uint64_t{1} << property.nestedModeIndex));
      Value childEnabled =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                childModeBit, constant64(0));
      Block *childActiveBlock = unit.addBlock();
      cf::CondBranchOp::create(builder, location, childEnabled,
                               childActiveBlock, ValueRange{}, inactiveBlock,
                               ValueRange{});
      unit.setCurrent(childActiveBlock);
      Type fieldReferenceType = sim::ManagedRefType::get(
          function.getContext(), property.type, concreteType.getClassName());
      Value containerReference = sim::SimClassFieldRefOp::create(
          builder, location, fieldReferenceType, object, property.nestedField);
      container = sim::SimManagedLoadOp::create(
          builder, location, property.type, containerReference);
      randomizeBlock = childActiveBlock;
      if (needsIdentity) {
        Block *resolvedBlock = unit.addBlock();
        resolvedBlock->addArgument(property.type, location);
        resolvedBlock->addArgument(i64, location);
        resolvedBlock->addArgument(builder.getI1Type(), location);
        Value objectID = sim::SimClassIdOp::create(builder, location, object);
        cf::BranchOp::create(
            builder, location, resolvedBlock,
            ValueRange{container, objectID,
                       arith::ConstantOp::create(builder, location,
                                                 builder.getI1Type(),
                                                 builder.getBoolAttr(true))});

        unit.setCurrent(inactiveBlock);
        Value missingContainer =
            createDefaultValue(builder, location, property.type);
        if (!missingContainer)
          return failure();
        cf::BranchOp::create(
            builder, location, resolvedBlock,
            ValueRange{missingContainer, constant64(0),
                       arith::ConstantOp::create(builder, location,
                                                 builder.getI1Type(),
                                                 builder.getBoolAttr(false))});

        unit.setCurrent(resolvedBlock);
        container = resolvedBlock->getArgument(0);
        objectID = resolvedBlock->getArgument(1);
        Value active = resolvedBlock->getArgument(2);
        Type ownerType = containerOwnerType(property);
        Value alreadyVisited = arith::ConstantOp::create(
            builder, location, builder.getI1Type(), builder.getBoolAttr(false));
        for (const NestedContainerRuntime &previous : nestedContainerRuntimes) {
          if (previous.ownerType != ownerType ||
              previous.field != property.nestedField)
            continue;
          Value sameID =
              arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                    objectID, previous.objectID);
          Value previousMatch =
              arith::AndIOp::create(builder, location, previous.active, sameID);
          alreadyVisited = arith::OrIOp::create(builder, location,
                                                alreadyVisited, previousMatch);
        }
        nestedContainerRuntimes.push_back(
            {ownerType, property.nestedField, objectID, active});
        Value firstVisit = arith::XOrIOp::create(
            builder, location, alreadyVisited,
            arith::ConstantOp::create(builder, location, builder.getI1Type(),
                                      builder.getBoolAttr(true)));
        Value randomize =
            arith::AndIOp::create(builder, location, active, firstVisit);
        randomizeBlock = unit.addBlock();
        cf::CondBranchOp::create(builder, location, randomize, randomizeBlock,
                                 ValueRange{}, nextProperty, ValueRange{});
        unit.setCurrent(randomizeBlock);
      }
    } else {
      randomizeBlock = entryBlock;
      cf::CondBranchOp::create(builder, location, enabled, entryBlock,
                               ValueRange{}, nextProperty, ValueRange{});
      unit.setCurrent(entryBlock);
      if (property.memberSizeProperty) {
        auto member =
            loadContainerProperty(planned[*property.memberSizeProperty]);
        if (failed(member))
          return failure();
        container = *member;
      } else {
        container = sim::SimManagedLoadOp::create(
            builder, location, property.type, property.reference);
      }
    }
    auto randomElement =
        [&, &property = property](Value &randomState) -> FailureOr<Value> {
      Type scalarType =
          IntegerType::get(function.getContext(), property.elementWidth);
      // Draw every bit of the integral element (18.4,
      // lrm-2023.txt:34395–34405). Keep the original first draw in the low bits
      // to preserve the stream for all elements that fit in a single word.
      constexpr unsigned wordWidth = std::numeric_limits<uint64_t>::digits;
      Value bits;
      for (uint64_t offset = 0; offset < property.elementWidth;
           offset += wordWidth) {
        unsigned width =
            std::min<uint64_t>(wordWidth, property.elementWidth - offset);
        Value word = next64(randomState);
        if (width < wordWidth)
          word = arith::TruncIOp::create(builder, location,
                                         builder.getIntegerType(width), word);
        if (width < property.elementWidth)
          word = arith::ExtUIOp::create(builder, location, scalarType, word);
        if (offset) {
          Value shift = arith::ConstantOp::create(
              builder, location, scalarType,
              builder.getIntegerAttr(scalarType, offset));
          word = arith::ShLIOp::create(builder, location, word, shift);
        }
        bits = bits ? arith::OrIOp::create(builder, location, bits, word)
                          .getResult()
                    : word;
      }
      return unit.convert(bits, property.elementType, false, location, false);
    };
    Value notifyReference =
        !property.memberSizeProperty ? property.reference : Value{};
    Value epoch = unit.containerEpoch(notifyReference, container, location);
    Block *loopExit = epoch ? unit.addBlock() : nextProperty;
    if (auto assoc = dyn_cast<sim::AssocArrayType>(property.type)) {
      // IEEE 1800-2023 18.4: the value at every existing key is randomized;
      // the keys themselves are not randomizable.
      Value noKey = createDefaultValue(builder, location, assoc.getKeyType());
      if (!noKey)
        return failure();
      FailureOr<std::pair<Value, Value>> first = unit.traverseAssoc(
          container, noKey, /*direction=*/1, /*endpoint=*/true, location);
      if (failed(first))
        return failure();
      Value containerState = loadRandomState();
      header->addArgument(assoc.getKeyType(), location);
      header->addArgument(builder.getI1Type(), location);
      header->addArgument(i64, location);
      cf::BranchOp::create(
          builder, location, header,
          ValueRange{first->first, first->second, containerState});
      unit.setCurrent(header);
      cf::CondBranchOp::create(builder, location, header->getArgument(1), body,
                               ValueRange{}, loopExit, ValueRange{});
      unit.setCurrent(body);
      Value key = header->getArgument(0);
      Value nextState = header->getArgument(2);
      FailureOr<Value> element = randomElement(nextState);
      if (failed(element))
        return failure();
      sim::SimAssocWriteOp::create(builder, location, container, key, *element);
      storeRandomState(nextState);
      FailureOr<std::pair<Value, Value>> next = unit.traverseAssoc(
          container, key, /*direction=*/1, /*endpoint=*/false, location);
      if (failed(next))
        return failure();
      cf::BranchOp::create(builder, location, header,
                           ValueRange{next->first, next->second, nextState});
      if (epoch) {
        unit.setCurrent(loopExit);
        sim::SimContainerNotifyOwnerOp::create(
            builder, location, notifyReference, container, epoch);
        cf::BranchOp::create(builder, location, nextProperty);
      }
      unit.setCurrent(nextProperty);
      continue;
    }
    Value size =
        sim::SimContainerSizeOp::create(builder, location, i64, container);
    Value containerState = loadRandomState();
    header->addArgument(i64, location);
    header->addArgument(i64, location);
    cf::BranchOp::create(builder, location, header,
                         ValueRange{constant64(0), containerState});

    unit.setCurrent(header);
    Value index = header->getArgument(0);
    Value loopState = header->getArgument(1);
    Value more = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ult, index, size);
    cf::CondBranchOp::create(builder, location, more, body, ValueRange{},
                             loopExit, ValueRange{});

    unit.setCurrent(body);
    Value nextState = loopState;
    FailureOr<Value> element = randomElement(nextState);
    if (failed(element))
      return failure();
    sim::SimContainerWriteOp::create(builder, location, container, index,
                                     *element);
    storeRandomState(nextState);
    Value nextIndex =
        arith::AddIOp::create(builder, location, index, constant64(1));
    cf::BranchOp::create(builder, location, header,
                         ValueRange{nextIndex, nextState});
    if (epoch) {
      unit.setCurrent(loopExit);
      sim::SimContainerNotifyOwnerOp::create(builder, location, notifyReference,
                                             container, epoch);
      cf::BranchOp::create(builder, location, nextProperty);
    }
    unit.setCurrent(nextProperty);
  }
  cf::BranchOp::create(builder, location, postBlock);

  unit.setCurrent(postBlock);
  for (const RuntimeElementWriteback &writeback : elementWritebacks) {
    Block *publish = unit.addBlock();
    Block *next = unit.addBlock();
    cf::CondBranchOp::create(builder, location, writeback.enabled, publish,
                             ValueRange{}, next, ValueRange{});
    unit.setCurrent(publish);
    if (writeback.resized) {
      Block *replace = unit.addBlock();
      Block *writeElements = unit.addBlock();
      cf::CondBranchOp::create(builder, location, writeback.resized, replace,
                               ValueRange{}, writeElements, ValueRange{});
      unit.setCurrent(replace);
      Value replacement =
          writeback.classElement ? writeback.original : writeback.staged;
      sim::SimManagedStoreOp::create(builder, location, replacement,
                                     writeback.containerReference);
      cf::BranchOp::create(builder, location,
                           writeback.classElement ? writeElements : next);
      unit.setCurrent(writeElements);
    }
    Type elementType =
        TypeSwitch<Type, Type>(writeback.original.getType())
            .Case<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(
                [](auto array) { return array.getElementType(); });
    Value writebackEpoch;
    if (!writeback.classElement && writeback.containerReference)
      writebackEpoch = unit.containerEpoch(writeback.containerReference,
                                           writeback.original, location);
    if (failed(forEachRuntimeElement(
            writeback.original, writeback.count, [&](Value index) {
              if (!writeback.classElement) {
                Value selected =
                    readRuntimeElement(elementType, writeback.staged, index);
                writeRuntimeElement(writeback.original, index, selected);
                return success();
              }
              Value object =
                  readRuntimeElement(elementType, writeback.original, index);
              Value null = sim::SimManagedIsNullOp::create(
                  builder, location, builder.getI1Type(), object);
              Block *present = unit.addBlock();
              Block *continueLoop = unit.addBlock();
              cf::CondBranchOp::create(builder, location, null, continueLoop,
                                       ValueRange{}, present, ValueRange{});
              unit.setCurrent(present);
              Value identity =
                  sim::SimClassIdOp::create(builder, location, object);
              Value exists = sim::SimAssocExistsOp::create(
                  builder, location, builder.getI1Type(), writeback.staged,
                  identity);
              Block *store = unit.addBlock();
              cf::CondBranchOp::create(builder, location, exists, store,
                                       ValueRange{}, continueLoop,
                                       ValueRange{});
              unit.setCurrent(store);
              Type fieldType = writeback.classElement.getElementFieldType();
              Value selected =
                  readRuntimeElement(fieldType, writeback.staged, identity);
              Value reference = elementFieldReference(
                  object, fieldType, writeback.classElement.getElementField());
              sim::SimManagedStoreOp::create(builder, location, selected,
                                             reference);
              sim::SimAssocDeleteOp::create(builder, location, writeback.staged,
                                            identity);
              cf::BranchOp::create(builder, location, continueLoop);
              unit.setCurrent(continueLoop);
              return success();
            })))
      return failure();
    if (writebackEpoch)
      sim::SimContainerNotifyOwnerOp::create(
          builder, location, writeback.containerReference, writeback.original,
          writebackEpoch);
    cf::BranchOp::create(builder, location, next);
    unit.setCurrent(next);
  }

  if (failed(callHook(sim::get<sim::metadata::RandomPostHook>(op), receiver)))
    return failure();
  for (const NestedHookRuntime &runtime : nestedHookRuntimes) {
    if (!runtime.hooks.getPost())
      continue;
    Block *callBlock = unit.addBlock();
    Block *mergeBlock = unit.addBlock();
    cf::CondBranchOp::create(builder, location, runtime.enabled, callBlock,
                             ValueRange{}, mergeBlock, ValueRange{});
    unit.setCurrent(callBlock);
    if (failed(callHook(runtime.hooks.getPost(), runtime.object)))
      return failure();
    cf::BranchOp::create(builder, location, mergeBlock);
    unit.setCurrent(mergeBlock);
  }
  Value success = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  cf::BranchOp::create(builder, location, doneBlock, ValueRange{success});

  unit.setCurrent(failedBlock);
  Value noSolution = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  cf::BranchOp::create(builder, location, doneBlock, ValueRange{noSolution});

  unit.setCurrent(doneBlock);
  FailureOr<Type> resultType = getNormalizedSemanticType(op);
  if (failed(resultType))
    return failure();
  return unit.convert(doneResult, *resultType, false, location);
}

} // namespace talos::simlowering
