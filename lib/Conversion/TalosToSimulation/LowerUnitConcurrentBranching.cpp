//===- LowerUnitConcurrentBranching.cpp - Branching assertion monitors ----===//
//
// The monitors of sequences and implications whose antecedent or consequent
// branches into several alternatives.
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
#include "llvm/Support/SaveAndRestore.h"

#include <optional>
#include <string>
#include <utility>

using namespace mlir;

namespace talos::simlowering {

LogicalResult ConcurrentAssertionLowering::lowerBranchingAntecedent() {
  sim::mark<sim::metadata::BranchingAntecedentMonitor>(function);
  sim::mark<sim::metadata::BranchingAntecedentResultCoalescer>(function);
  sim::set<sim::metadata::BranchingAntecedentAlternatives>(
      function, builder.getI64IntegerAttr(antecedentAlternatives.size()));
  sim::set<sim::metadata::BranchingAntecedentMatchChannels>(
      function, builder.getI64IntegerAttr(antecedentAlternatives.size()));
  size_t currentTickChannels = llvm::count_if(
      antecedentAlternatives, [](const FixedSequence &alternative) {
        return alternative.currentTickConsequentStart;
      });
  if (currentTickChannels != 0) {
    sim::set<sim::metadata::MixedEmptyAntecedentCurrentTickChannels>(
        function, builder.getI64IntegerAttr(currentTickChannels));
    sim::set<sim::metadata::MixedEmptyAntecedentHandoffChannels>(
        function, builder.getI64IntegerAttr(antecedentAlternatives.size() -
                                            currentTickChannels));
  }
  if (combinedBoundedBranching) {
    sim::set<sim::metadata::BranchingConsequentAlternatives>(
        function, builder.getI64IntegerAttr(consequentAlternatives.size()));
    sim::set<sim::metadata::CombinedBoundedBranchingPairs>(
        function, builder.getI64IntegerAttr(antecedentAlternatives.size() *
                                            consequentAlternatives.size()));
    sim::set<sim::metadata::CombinedBoundedBranchingPairsBeforeMinimization>(
        function,
        builder.getI64IntegerAttr(antecedentAlternativeAdmissionCount *
                                  consequentAlternativeAdmissionCount));
    sim::mark<sim::metadata::CombinedBoundedBranchingMonitor>(function);
    if (combinedBooleanBranching) {
      sim::mark<sim::metadata::CombinedBooleanBranchingMonitor>(function);
      sim::set<sim::metadata::CombinedBooleanBranchingPairs>(
          function, builder.getI64IntegerAttr(antecedentAlternatives.size() *
                                              consequentAlternatives.size()));
      sim::set<sim::metadata::CombinedBooleanBranchingPairsBeforeMinimization>(
          function,
          builder.getI64IntegerAttr(antecedentAlternativeAdmissionCount *
                                    consequentAlternativeAdmissionCount));
    }
  }

  if (localMonitor && failed(prepareAssertionLocals()))
    return failure();
  llvm::SaveAndRestore<bool> conditional(conditionalAssertionEvaluation,
                                         conditionalAssertionEvaluation ||
                                             localMonitor);

  size_t consequentAlternativeCount =
      combinedBoundedBranching && !combinedBooleanBranching
          ? consequentAlternatives.size()
          : 1;
  auto getConsequentAlternative = [&](size_t index) -> const FixedSequence & {
    return combinedBoundedBranching && !combinedBooleanBranching
               ? consequentAlternatives[index]
               : sequence;
  };

  SmallVector<Value> alternativeStates;
  alternativeStates.reserve(antecedentAlternatives.size());
  for (const FixedSequence &alternative : antecedentAlternatives) {
    if (alternative.ages.size() == 1) {
      alternativeStates.push_back(Value{});
      continue;
    }
    alternativeStates.push_back(sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero));
  }
  auto channelIsNonoverlapped = [&](size_t channel) {
    return nonoverlapped &&
           !antecedentAlternatives[channel].currentTickConsequentStart;
  };
  // One source property attempt may produce several antecedent matches.
  // Their consequent evaluations are obligations of that one attempt, not
  // independent property results.  Retain a saw-match bit by original
  // source age until all antecedent paths and consequent obligations for the
  // attempt have resolved.  The last possible result age is the last
  // antecedent end point followed by the consequent horizon (plus the
  // nonoverlap handoff).
  size_t sourceAttemptHorizon = 1;
  for (auto [channel, alternative] : llvm::enumerate(antecedentAlternatives))
    for (size_t consequentIndex = 0;
         consequentIndex < consequentAlternativeCount; ++consequentIndex)
      sourceAttemptHorizon =
          std::max(sourceAttemptHorizon,
                   alternative.ages.size() - 1 +
                       (channelIsNonoverlapped(channel) ? 1 : 0) +
                       getConsequentAlternative(consequentIndex).ages.size());
  sim::set<sim::metadata::BranchingAntecedentResultHorizon>(
      function, builder.getI64IntegerAttr(sourceAttemptHorizon));
  Value matchedState;
  if (sourceAttemptHorizon > 1)
    matchedState = sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero);

  auto consequentStateIndex = [&](size_t channel, size_t consequentIndex) {
    return channel * consequentAlternativeCount + consequentIndex;
  };
  bool consequentNeedsState = false;
  SmallVector<Value> consequentStates(antecedentAlternatives.size() *
                                      consequentAlternativeCount);
  for (size_t channel = 0; channel < antecedentAlternatives.size(); ++channel)
    for (size_t consequentIndex = 0;
         consequentIndex < consequentAlternativeCount; ++consequentIndex) {
      const FixedSequence &consequent =
          getConsequentAlternative(consequentIndex);
      if (consequent.ages.size() == 1 && !channelIsNonoverlapped(channel))
        continue;
      consequentNeedsState = true;
      consequentStates[consequentStateIndex(channel, consequentIndex)] =
          sim::SimRefAllocOp::create(
              builder, location,
              sim::RefType::get(function.getContext(), stateType), zero);
    }

  // IEEE 1800-2023 16.10 (LRM 28466–28472) lets the matched branch's
  // local values flow out of an or. Keep one payload per branch and age
  // so simultaneous antecedent matches test independent consequents.
  using BranchLocalCells = SmallVector<SmallVector<Value>>;
  auto allocateLocalCells = [&](size_t ageCount) {
    BranchLocalCells cells(ageCount);
    for (const LocalState &local : locals) {
      Value initial = createDefaultValue(builder, location, local.type);
      assert(initial && "checked packed assertion-local type");
      for (SmallVector<Value> &age : cells)
        age.push_back(sim::SimRefAllocOp::create(
            builder, location,
            sim::RefType::get(function.getContext(), local.type), initial));
    }
    return cells;
  };
  SmallVector<BranchLocalCells> antecedentLocals, consequentLocals;
  if (localMonitor) {
    for (const FixedSequence &alternative : antecedentAlternatives)
      antecedentLocals.push_back(allocateLocalCells(alternative.ages.size()));
    for (size_t channel = 0; channel != antecedentAlternatives.size();
         ++channel)
      for (size_t consequent = 0; consequent != consequentAlternativeCount;
           ++consequent)
        consequentLocals.push_back(allocateLocalCells(
            getConsequentAlternative(consequent).ages.size()));
  }
  auto loadLocalCells = [&](ArrayRef<Value> cells) {
    SmallVector<Value> payload;
    for (auto [cell, local] : llvm::zip_equal(cells, locals))
      payload.push_back(
          sim::SimRefLoadOp::create(builder, location, local.type, cell));
    return payload;
  };
  auto storeLocalCells = [&](ArrayRef<Value> cells, ArrayRef<Value> payload) {
    for (auto [cell, value] : llvm::zip_equal(cells, payload))
      sim::SimRefStoreOp::create(builder, location, value, cell);
  };

  SmallVector<Value> branchingStateStorages;
  for (Value storage : alternativeStates)
    if (storage)
      branchingStateStorages.push_back(storage);
  if (matchedState)
    branchingStateStorages.push_back(matchedState);
  if (consequentNeedsState)
    for (Value storage : consequentStates)
      if (storage)
        branchingStateStorages.push_back(storage);
  if (failed(outlineDisableObserver(branchingStateStorages)))
    return failure();

  // At end of simulation, no pending antecedent path can produce another
  // match. A pending consequent completes according to intrinsic temporal
  // unary strength when present, otherwise the directive's default sequence
  // strength (weak for assert/assume, strong for cover/restrict).
  // Finalize those states by original source-attempt age, rather than by
  // antecedent alternative or consequent channel, so an evaluation still
  // produces at most one action callback.
  auto outlineBranchingAntecedentEndOfSimulation = [&]() -> LogicalResult {
    if (sourceAttemptHorizon <= 1 || branchingStateStorages.empty())
      return success();

    bool operandStrong = sequence.intrinsicEndStrong.value_or(!assertion);
    bool antecedentCanRemainPending = llvm::any_of(
        alternativeStates, [](Value storage) { return bool(storage); });
    // A consequent that would start on the next tick is no obligation either.
    antecedentCanRemainPending |= nonoverlapped;
    bool operandPassPossible =
        followedBy ? !operandStrong
                   : !operandStrong || antecedentCanRemainPending;
    bool operandFailPossible = followedBy
                                   ? operandStrong || antecedentCanRemainPending
                                   : operandStrong;
    bool passPossible =
        temporalNegation ? operandFailPossible : operandPassPossible;
    bool failPossible =
        temporalNegation ? operandPassPossible : operandFailPossible;
    bool emitPass = passPossible && passReport.has_value();
    bool emitFail = failPossible && failReport.has_value();
    if (!emitPass && !emitFail)
      return success();

    auto design = unit.designOp;
    if (!design)
      return function.emitError(
                 "branching antecedent finalization requires a simulation "
                 "design"),
             failure();

    Location finalLocation = getSemanticLocation(implication);
    StringRef strengthSpelling = operandStrong ? "strong" : "weak";
    sim::mark<sim::metadata::BranchingAntecedentEosCoalescer>(function);
    sim::set<sim::metadata::BranchingAntecedentConsequentEosStrength>(
        function, builder.getStringAttr(strengthSpelling));

    auto parent = unit.getCodeUnit();

    Value context = function.getBody().front().getArgument(0);
    SmallVector<Value> captures{context};
    DenseMap<Value, unsigned> captureIndices;
    captureIndices.try_emplace(context, 0);
    auto captureValue = [&](Value value) {
      auto [entry, inserted] =
          captureIndices.try_emplace(value, captures.size());
      if (inserted)
        captures.push_back(value);
      return entry->second;
    };

    SmallVector<std::optional<unsigned>> alternativeCaptureIndices;
    alternativeCaptureIndices.reserve(alternativeStates.size());
    for (Value storage : alternativeStates)
      alternativeCaptureIndices.push_back(
          storage ? std::optional<unsigned>(captureValue(storage))
                  : std::nullopt);
    std::optional<unsigned> matchedCaptureIndex;
    if (matchedState)
      matchedCaptureIndex = captureValue(matchedState);
    SmallVector<std::optional<unsigned>> consequentCaptureIndices;
    consequentCaptureIndices.reserve(consequentStates.size());
    for (Value storage : consequentStates)
      consequentCaptureIndices.push_back(
          storage ? std::optional<unsigned>(captureValue(storage))
                  : std::nullopt);

    struct FinalReportInfo {
      ReportCallback *report = nullptr;
      sim::SimFuncOp function;
      SmallVector<unsigned> captureIndices;
    };
    std::optional<FinalReportInfo> finalPass;
    std::optional<FinalReportInfo> finalFail;
    auto prepareReportCaptures = [&](ReportCallback &report) {
      FinalReportInfo info;
      info.report = &report;
      for (Value capture : report.captures)
        info.captureIndices.push_back(captureValue(capture));
      return info;
    };
    if (emitPass)
      finalPass = prepareReportCaptures(*passReport);
    if (emitFail)
      finalFail = prepareReportCaptures(*failReport);

    SmallVector<unsigned> disableCaptureIndices =
        captureDisableCondition(captureValue);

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
    auto outlineFinalReport = [&](FinalReportInfo &info,
                                  StringRef resultSpelling) {
      std::string symbol =
          (function.getSymName() + ".$concurrent_eos_branch_report." +
           Twine(nodeID) + "." + resultSpelling)
              .str();
      std::string identity =
          (function.getSymName() + ".$concurrent_eos_branch_report_identity." +
           Twine(nodeID) + "." + resultSpelling)
              .str();
      uint64_t codeUnitID = stableCodeUnitID(identity);
      std::string hierarchy =
          (Twine(parent.hierarchy) + ".$concurrent_eos_branch_report." +
           Twine(nodeID) + "." + resultSpelling)
              .str();
      sim::SimCodeUnitDeclOp::create(
          outlineBuilder, finalLocation, codeUnitID, parent.scopeID,
          sim::EntryKind::Fork, outlineBuilder.getStringAttr(hierarchy),
          outlineBuilder.getStringAttr(
              "branching antecedent end-of-simulation report"),
          outlineBuilder.getUnitAttr());
      Operation *clonedReport = info.report->function->clone();
      info.function = cast<sim::SimFuncOp>(clonedReport);
      info.function.setSymName(symbol);
      info.function->setAttr(
          "entry_kind",
          sim::EntryKindAttr::get(function.getContext(), sim::EntryKind::Fork));
      info.function->setAttr(
          "home_region", sim::EventRegionAttr::get(function.getContext(),
                                                   sim::EventRegion::Reactive));
      info.function->setAttr(
          "domain", sim::ExecutionDomainAttr::get(
                        function.getContext(), sim::ExecutionDomain::Design));
      info.function->setAttr("code_unit_id",
                             outlineBuilder.getI64IntegerAttr(codeUnitID));
      sim::set<sim::metadata::HierarchicalName>(
          info.function, outlineBuilder.getStringAttr(hierarchy));
      sim::mark<sim::metadata::ConcurrentEosReport>(info.function);
      sim::mark<sim::metadata::BranchingAntecedentEosReport>(info.function);
      outlineBuilder.insert(clonedReport);
      if (info.report->action)
        unit.recordThreadOrigin(info.function, info.report->action);
    };
    if (finalPass)
      outlineFinalReport(*finalPass, "pass");
    if (finalFail)
      outlineFinalReport(*finalFail, "fail");

    std::string coordinatorSymbol =
        (function.getSymName() + ".$concurrent_eos_branch." + Twine(nodeID))
            .str();
    std::string coordinatorIdentity =
        (function.getSymName() + ".$concurrent_eos_branch_identity." +
         Twine(nodeID))
            .str();
    uint64_t coordinatorCodeUnitID = stableCodeUnitID(coordinatorIdentity);
    std::string coordinatorHierarchy =
        (Twine(parent.hierarchy) + ".$concurrent_eos_branch." + Twine(nodeID))
            .str();
    sim::SimCodeUnitDeclOp::create(
        outlineBuilder, finalLocation, coordinatorCodeUnitID, parent.scopeID,
        sim::EntryKind::Final,
        outlineBuilder.getStringAttr(coordinatorHierarchy),
        outlineBuilder.getStringAttr(
            "branching antecedent end-of-simulation coordinator"),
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
        outlineBuilder, finalLocation, coordinatorSymbol,
        FunctionType::get(function.getContext(), inputs, TypeRange{}),
        sim::EntryKind::Final, attributes, argumentAttrs);
    SymbolTable::setSymbolVisibility(coordinator,
                                     SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::ConcurrentEosCoordinator>(
        coordinator, builder.getUnitAttr());
    sim::mark<sim::metadata::BranchingAntecedentEosCoalescer>(coordinator);
    ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
        coordinator, builder.getUnitAttr());

    Block *current = returnWhenDisabled(coordinator, disableCaptureIndices);
    OpBuilder finalBuilder = OpBuilder::atBlockEnd(current);
    Value finalZero =
        arith::ConstantOp::create(finalBuilder, finalLocation, stateType,
                                  finalBuilder.getI64IntegerAttr(0));
    Value finalFalse = arith::ConstantOp::create(
        finalBuilder, finalLocation, finalBuilder.getI1Type(),
        finalBuilder.getBoolAttr(false));
    Value finalTrue = arith::ConstantOp::create(finalBuilder, finalLocation,
                                                finalBuilder.getI1Type(),
                                                finalBuilder.getBoolAttr(true));
    auto loadCapturedState = [&](std::optional<unsigned> index) -> Value {
      if (!index)
        return {};
      return sim::SimRefLoadOp::create(
          finalBuilder, finalLocation, stateType,
          coordinator.getBody().front().getArgument(*index));
    };
    SmallVector<Value> finalAlternativeStates;
    for (std::optional<unsigned> index : alternativeCaptureIndices)
      finalAlternativeStates.push_back(loadCapturedState(index));
    Value finalMatchedState = loadCapturedState(matchedCaptureIndex);
    SmallVector<Value> finalConsequentStates;
    for (std::optional<unsigned> index : consequentCaptureIndices)
      finalConsequentStates.push_back(loadCapturedState(index));

    auto bitIsSet = [&](Value state, uint64_t bit) -> Value {
      Value mask = arith::ConstantOp::create(
          finalBuilder, finalLocation, stateType,
          finalBuilder.getI64IntegerAttr(uint64_t{1} << bit));
      Value present =
          arith::AndIOp::create(finalBuilder, finalLocation, state, mask);
      return arith::CmpIOp::create(finalBuilder, finalLocation,
                                   arith::CmpIPredicate::ne, present,
                                   finalZero);
    };
    auto emitFinalReportWhen = [&](Value condition, FinalReportInfo &info,
                                   StringRef resultSpelling,
                                   uint64_t sourceAge) {
      Block *reportBlock = new Block;
      Block *continuation = new Block;
      coordinator.getBody().push_back(reportBlock);
      coordinator.getBody().push_back(continuation);
      finalBuilder.setInsertionPointToEnd(current);
      auto dispatch = cf::CondBranchOp::create(
          finalBuilder, finalLocation, condition, reportBlock, ValueRange{},
          continuation, ValueRange{});
      sim::set<sim::metadata::BranchingAntecedentEosResult>(
          dispatch, builder.getStringAttr(resultSpelling));
      sim::set<sim::metadata::BranchingAntecedentEosSourceAge>(
          dispatch, builder.getI64IntegerAttr(sourceAge));

      OpBuilder reportBuilder = OpBuilder::atBlockEnd(reportBlock);
      SmallVector<Value> operands;
      for (auto [capture, index] :
           llvm::zip_equal(info.report->captures, info.captureIndices)) {
        Value argument = coordinator.getBody().front().getArgument(index);
        operands.push_back(argument);
        if (capture == killEpochStorage)
          operands.push_back(sim::SimRefLoadOp::create(
              reportBuilder, info.report->location, stateType, argument));
      }
      auto spawn = sim::SimSpawnOp::create(reportBuilder, info.report->location,
                                           info.function.getSymNameAttr(),
                                           operands, ArrayAttr{}, ArrayAttr{});
      sim::set<sim::metadata::BranchingAntecedentEosResult>(
          spawn, builder.getStringAttr(resultSpelling));
      sim::set<sim::metadata::BranchingAntecedentEosSourceAge>(
          spawn, builder.getI64IntegerAttr(sourceAge));
      cf::BranchOp::create(reportBuilder, finalLocation, continuation);
      current = continuation;
    };

    // Stored state is already shifted for the next clock. Therefore a bit's
    // index is the source-attempt age seen by this phase-final process.
    for (uint64_t sourceAge = sourceAttemptHorizon; sourceAge-- > 1;) {
      finalBuilder.setInsertionPointToEnd(current);
      Value antecedentPending = finalFalse;
      for (auto [index, alternative] :
           llvm::enumerate(antecedentAlternatives)) {
        if (!finalAlternativeStates[index] ||
            sourceAge >= alternative.ages.size())
          continue;
        antecedentPending = arith::OrIOp::create(
            finalBuilder, finalLocation, antecedentPending,
            bitIsSet(finalAlternativeStates[index], sourceAge));
      }

      Value consequentPending = finalFalse;
      for (size_t channel = 0; channel < antecedentAlternatives.size();
           ++channel)
        for (size_t consequentIndex = 0;
             consequentIndex < consequentAlternativeCount; ++consequentIndex) {
          Value state = finalConsequentStates[consequentStateIndex(
              channel, consequentIndex)];
          if (!state)
            continue;
          uint64_t antecedentEndAge =
              antecedentAlternatives[channel].ages.size() - 1;
          bool channelNonoverlapped = channelIsNonoverlapped(channel);
          uint64_t sourceOffset =
              antecedentEndAge + (channelNonoverlapped ? 1 : 0);
          if (sourceAge < sourceOffset)
            continue;
          uint64_t bit = sourceAge - sourceOffset;
          uint64_t firstBit = channelNonoverlapped ? 0 : 1;
          if (bit < firstBit ||
              bit >= getConsequentAlternative(consequentIndex).ages.size())
            continue;
          if (bit == 0) {
            antecedentPending =
                arith::OrIOp::create(finalBuilder, finalLocation,
                                     antecedentPending, bitIsSet(state, bit));
            continue;
          }
          consequentPending =
              arith::OrIOp::create(finalBuilder, finalLocation,
                                   consequentPending, bitIsSet(state, bit));
        }

      Value matched = finalMatchedState ? bitIsSet(finalMatchedState, sourceAge)
                                        : finalFalse;
      Value active = arith::OrIOp::create(
          finalBuilder, finalLocation, antecedentPending,
          arith::OrIOp::create(finalBuilder, finalLocation, consequentPending,
                               matched));
      Value operandPassed;
      if (followedBy)
        operandPassed = operandStrong ? finalFalse : consequentPending;
      else
        operandPassed =
            operandStrong ? arith::XOrIOp::create(finalBuilder, finalLocation,
                                                  consequentPending, finalTrue)
                                .getResult()
                          : finalTrue;
      Value operandFailed = arith::XOrIOp::create(finalBuilder, finalLocation,
                                                  operandPassed, finalTrue);
      Value resultPassed = temporalNegation ? operandFailed : operandPassed;
      Value resultFailed = temporalNegation ? operandPassed : operandFailed;
      Value passCondition = arith::AndIOp::create(finalBuilder, finalLocation,
                                                  active, resultPassed);
      Value failCondition = arith::AndIOp::create(finalBuilder, finalLocation,
                                                  active, resultFailed);
      if (finalPass)
        emitFinalReportWhen(passCondition, *finalPass, "pass", sourceAge);
      if (finalFail)
        emitFinalReportWhen(failCondition, *finalFail, "fail", sourceAge);
    }
    finalBuilder.setInsertionPointToEnd(current);
    sim::SimReturnOp::create(finalBuilder, finalLocation, ValueRange{});

    sim::SimSpawnOp::create(builder, finalLocation,
                            coordinator.getSymNameAttr(), captures, ArrayAttr{},
                            ArrayAttr{});
    return success();
  };
  if (failed(outlineBranchingAntecedentEndOfSimulation()))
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

  if (failed(cancelDisabledSample(wait, branchingStateStorages)))
    return failure();
  if (failed(cancelKilledSample(branchingStateStorages)))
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
  Value currentActionState = queryActionState();
  Value falseValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value newAttemptActive = attemptEnabled ? attemptEnabled : trueValue;
  SmallVector<Value> antecedentPendingNext(sourceAttemptHorizon, falseValue);
  SmallVector<Value> consequentActive(sourceAttemptHorizon, falseValue);
  SmallVector<Value> consequentPendingNext(sourceAttemptHorizon, falseValue);
  SmallVector<Value> consequentSucceeded(sourceAttemptHorizon, falseValue);
  SmallVector<Value> consequentFailed(sourceAttemptHorizon, falseValue);
  SmallVector<SmallVector<Value>> consequentChannelSucceeded(
      antecedentAlternatives.size(),
      SmallVector<Value>(sourceAttemptHorizon, falseValue));
  SmallVector<Value> antecedentMatched(sourceAttemptHorizon, falseValue);
  llvm::DenseMap<Operation *, Value> predicateCache;
  llvm::DenseMap<std::pair<Operation *, Operation *>, Value> caseGuardCache;
  llvm::DenseMap<Operation *, Value> caseSelectorCache;
  auto evaluateAge = [&](const FixedSequenceAge &age,
                         ArrayRef<Value> payload = {}) -> FailureOr<Value> {
    bindLocals(payload);
    Value result = trueValue;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      if (auto found = predicateCache.find(predicate);
          !localMonitor && found != predicateCache.end())
        return found->second;
      FailureOr<Value> value = unit.lowerExpression(predicate);
      if (failed(value))
        return failure();
      FailureOr<Value> truth =
          unit.truthValue(*value, getSemanticLocation(predicate));
      if (failed(truth))
        return failure();
      if (!localMonitor)
        predicateCache[predicate] = *truth;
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
      if (auto found = caseGuardCache.find(key);
          !localMonitor && found != caseGuardCache.end()) {
        matched = found->second;
      } else {
        Value selector;
        if (auto found = caseSelectorCache.find(guard.selector);
            !localMonitor && found != caseSelectorCache.end()) {
          selector = found->second;
        } else {
          FailureOr<Value> lowered = unit.lowerExpression(guard.selector);
          if (failed(lowered))
            return failure();
          selector = *lowered;
          if (!localMonitor)
            caseSelectorCache[guard.selector] = selector;
        }
        FailureOr<Value> comparison =
            unit.lowerCaseLabel(selector, selector.getType(), guard.selector,
                                guard.label, semantic::SVCaseCondition::Normal);
        if (failed(comparison) || !comparison->getType().isInteger(1))
          return failure();
        matched = *comparison;
        if (!localMonitor)
          caseGuardCache[key] = matched;
      }
      if (guard.negated)
        matched = arith::XOrIOp::create(builder, location, matched, trueValue);
      result = arith::AndIOp::create(builder, location, result, matched);
    }
    return result;
  };
  auto matchedPayload =
      [&](Value matched, const FixedSequenceAge &age,
          SmallVector<Value> input) -> FailureOr<SmallVector<Value>> {
    if (age.matchItems.empty())
      return input;
    Block *update = unit.addBlock();
    Block *next = unit.addBlock();
    for (const LocalState &local : locals)
      next->addArgument(local.type, location);
    cf::CondBranchOp::create(builder, location, matched, update, ValueRange{},
                             next, input);
    unit.setCurrent(update);
    FailureOr<SmallVector<Value>> output =
        applyMatchItems(age.matchItems, input);
    if (failed(output))
      return failure();
    cf::BranchOp::create(builder, location, next, *output);
    unit.setCurrent(next);
    return SmallVector<Value>(next->getArguments());
  };
  std::optional<Value> combinedConsequentTruth;
  auto evaluateConsequentAge =
      [&](size_t consequentIndex, uint64_t age,
          ArrayRef<Value> payload) -> FailureOr<Value> {
    if (combinedBooleanBranching) {
      assert(consequentIndex == 0 && age == 0 &&
             "combined Boolean consequent has one shared age");
      if (combinedConsequentTruth && !localMonitor)
        return *combinedConsequentTruth;
      Value result = falseValue;
      for (const FixedSequence &alternative : consequentAlternatives) {
        FailureOr<Value> matched =
            evaluateAge(alternative.ages.front(), payload);
        if (failed(matched))
          return failure();
        result = arith::OrIOp::create(builder, location, result, *matched);
      }
      combinedConsequentTruth = result;
      return result;
    }
    const FixedSequence &consequent = getConsequentAlternative(consequentIndex);
    assert(age < consequent.ages.size() && "consequent age out of range");
    return evaluateAge(consequent.ages[age], payload);
  };
  auto reportWhen = [&](Value condition, bool passed, bool vacuous = false) {
    if (!observable)
      return;
    bool reportedPassed = temporalNegation ? !passed : passed;
    condition = gateActionResult(condition, currentActionState, reportedPassed,
                                 vacuous);
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, condition, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    scheduleResult(passed);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
  };

  SmallVector<Value> activeAny(antecedentHorizon, falseValue);
  SmallVector<SmallVector<Value>> survives(antecedentAlternatives.size());
  SmallVector<Value> starts(antecedentAlternatives.size(), falseValue);
  SmallVector<Value> terminalMatches(antecedentAlternatives.size(), falseValue);
  SmallVector<Value> nextAlternativeStates(antecedentAlternatives.size(), zero);
  SmallVector<SmallVector<Value>> endpoints(antecedentAlternatives.size());
  SmallVector<Value> initialPayload;
  if (localMonitor) {
    FailureOr<SmallVector<Value>> initialized = initializeLocals();
    if (failed(initialized))
      return failure();
    initialPayload = std::move(*initialized);
  }
  for (auto [alternativeIndex, alternative] :
       llvm::enumerate(antecedentAlternatives)) {
    survives[alternativeIndex].resize(alternative.ages.size(), falseValue);
    FailureOr<Value> start =
        evaluateAge(alternative.ages.front(), initialPayload);
    if (failed(start))
      return failure();
    Value started = gateNewAttempt(*start, attemptEnabled);
    starts[alternativeIndex] = started;
    if (Value storage = alternativeStates[alternativeIndex]) {
      Value state =
          sim::SimRefLoadOp::create(builder, location, stateType, storage);
      for (size_t cursor = 1; cursor < alternative.ages.size(); ++cursor) {
        // When carrying locals, read the older source before replacing its
        // value with a payload advanced by the same clock.
        size_t age = localMonitor ? alternative.ages.size() - cursor : cursor;
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value present = arith::AndIOp::create(builder, location, state, mask);
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, present, zero);
        activeAny[age] =
            arith::OrIOp::create(builder, location, activeAny[age], active);
        SmallVector<Value> payload =
            localMonitor
                ? loadLocalCells(antecedentLocals[alternativeIndex][age])
                : SmallVector<Value>{};
        FailureOr<Value> matches = evaluateAge(alternative.ages[age], payload);
        if (failed(matches))
          return failure();
        Value advances =
            arith::AndIOp::create(builder, location, active, *matches);
        survives[alternativeIndex][age] = advances;
        if (localMonitor) {
          FailureOr<SmallVector<Value>> updated = matchedPayload(
              advances, alternative.ages[age], std::move(payload));
          if (failed(updated))
            return failure();
          if (age + 1 == alternative.ages.size())
            endpoints[alternativeIndex] = std::move(*updated);
          else
            storeLocalCells(antecedentLocals[alternativeIndex][age + 1],
                            *updated);
        }
      }
    }
    if (localMonitor) {
      FailureOr<SmallVector<Value>> updated =
          matchedPayload(started, alternative.ages.front(), initialPayload);
      if (failed(updated))
        return failure();
      if (alternative.ages.size() == 1)
        endpoints[alternativeIndex] = std::move(*updated);
      else
        storeLocalCells(antecedentLocals[alternativeIndex][1], *updated);
    }
    terminalMatches[alternativeIndex] = alternative.ages.size() == 1
                                            ? started
                                            : survives[alternativeIndex].back();
  }

  struct FirstMatchGroupState {
    SmallVector<FirstMatchGroupComponent, 4> path;
    SmallVector<Value> success;
  };
  SmallVector<FirstMatchGroupState> firstMatchGroups;
  auto getFirstMatchSuccess =
      [&](ArrayRef<FirstMatchGroupComponent> path) -> SmallVector<Value> & {
    for (FirstMatchGroupState &group : firstMatchGroups)
      if (ArrayRef<FirstMatchGroupComponent>(group.path) == path)
        return group.success;
    FirstMatchGroupState group;
    llvm::append_range(group.path, path);
    group.success.assign(antecedentHorizon, falseValue);
    firstMatchGroups.push_back(std::move(group));
    return firstMatchGroups.back().success;
  };
  for (auto [alternativeIndex, alternative] :
       llvm::enumerate(antecedentAlternatives))
    for (const FirstMatchBoundary &boundary :
         alternative.firstMatchBoundaries) {
      SmallVector<Value> &success = getFirstMatchSuccess(boundary.groupPath);
      Value matched = boundary.age == 0
                          ? starts[alternativeIndex]
                          : survives[alternativeIndex][boundary.age];
      success[boundary.age] = arith::OrIOp::create(
          builder, location, success[boundary.age], matched);
    }
  if (!firstMatchGroups.empty())
    sim::set<sim::metadata::FirstMatchPriorityGroups>(
        function, builder.getI64IntegerAttr(firstMatchGroups.size()));

  auto applyFirstMatchPriority = [&](Value enabled, size_t alternativeIndex,
                                     uint64_t age) -> Value {
    for (const FirstMatchBoundary &boundary :
         antecedentAlternatives[alternativeIndex].firstMatchBoundaries) {
      if (boundary.age < age)
        continue;
      Value groupMatched = getFirstMatchSuccess(boundary.groupPath)[age];
      Value selected = falseValue;
      if (boundary.age == age)
        selected = age == 0 ? starts[alternativeIndex]
                            : survives[alternativeIndex][age];
      Value allowed = arith::OrIOp::create(
          builder, location,
          arith::XOrIOp::create(builder, location, groupMatched, trueValue),
          selected);
      enabled = arith::AndIOp::create(builder, location, enabled, allowed);
      sim::mark<sim::metadata::FirstMatchPriority>(enabled.getDefiningOp());
    }
    return enabled;
  };

  for (auto [alternativeIndex, alternative] :
       llvm::enumerate(antecedentAlternatives)) {
    if (alternative.ages.size() == 1)
      continue;
    Value nextState = zero;
    Value enabled =
        applyFirstMatchPriority(starts[alternativeIndex], alternativeIndex, 0);
    antecedentPendingNext[0] = arith::OrIOp::create(
        builder, location, antecedentPendingNext[0], enabled);
    Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                builder.getI64IntegerAttr(2));
    nextState = arith::OrIOp::create(
        builder, location, nextState,
        arith::SelectOp::create(builder, location, enabled, firstMask, zero));
    for (uint64_t age = 1; age + 1 < alternative.ages.size(); ++age) {
      enabled = applyFirstMatchPriority(survives[alternativeIndex][age],
                                        alternativeIndex, age);
      antecedentPendingNext[age] = arith::OrIOp::create(
          builder, location, antecedentPendingNext[age], enabled);
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      nextState = arith::OrIOp::create(
          builder, location, nextState,
          arith::SelectOp::create(builder, location, enabled, nextMask, zero));
    }
    nextAlternativeStates[alternativeIndex] = nextState;
  }

  SmallVector<Value> nextConsequentStates(consequentStates.size(), zero);
  for (size_t channel = 0; channel < antecedentAlternatives.size(); ++channel) {
    uint64_t antecedentEndAge = antecedentAlternatives[channel].ages.size() - 1;
    bool channelNonoverlapped = channelIsNonoverlapped(channel);
    SmallVector<Value> channelActive(sourceAttemptHorizon, falseValue);
    SmallVector<Value> channelSucceeded(sourceAttemptHorizon, falseValue);
    SmallVector<Value> channelPending(sourceAttemptHorizon, falseValue);
    for (size_t consequentIndex = 0;
         consequentIndex < consequentAlternativeCount; ++consequentIndex) {
      size_t stateIndex = consequentStateIndex(channel, consequentIndex);
      if (!consequentStates[stateIndex])
        continue;
      const FixedSequence &consequent =
          getConsequentAlternative(consequentIndex);
      Value state = sim::SimRefLoadOp::create(builder, location, stateType,
                                              consequentStates[stateIndex]);
      uint64_t firstAge = channelNonoverlapped ? 0 : 1;
      for (uint64_t cursor = firstAge; cursor < consequent.ages.size();
           ++cursor) {
        uint64_t age = localMonitor
                           ? consequent.ages.size() - 1 - (cursor - firstAge)
                           : cursor;
        uint64_t sourceAge =
            antecedentEndAge + (channelNonoverlapped ? 1 : 0) + age;
        assert(sourceAge < sourceAttemptHorizon);
        Value mask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << age));
        Value present = arith::AndIOp::create(builder, location, state, mask);
        Value active = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, present, zero);
        channelActive[sourceAge] = arith::OrIOp::create(
            builder, location, channelActive[sourceAge], active);
        SmallVector<Value> payload =
            localMonitor ? loadLocalCells(consequentLocals[stateIndex][age])
                         : SmallVector<Value>{};
        FailureOr<Value> matches =
            evaluateConsequentAge(consequentIndex, age, payload);
        if (failed(matches))
          return failure();
        Value advances =
            arith::AndIOp::create(builder, location, active, *matches);
        if (localMonitor) {
          FailureOr<SmallVector<Value>> updated = matchedPayload(
              advances, consequent.ages[age], std::move(payload));
          if (failed(updated))
            return failure();
          if (age + 1 < consequent.ages.size())
            storeLocalCells(consequentLocals[stateIndex][age + 1], *updated);
        }
        if (age + 1 == consequent.ages.size()) {
          channelSucceeded[sourceAge] = arith::OrIOp::create(
              builder, location, channelSucceeded[sourceAge], advances);
        } else {
          channelPending[sourceAge] = arith::OrIOp::create(
              builder, location, channelPending[sourceAge], advances);
          Value nextMask = arith::ConstantOp::create(
              builder, location, stateType,
              builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
          nextConsequentStates[stateIndex] = arith::OrIOp::create(
              builder, location, nextConsequentStates[stateIndex],
              arith::SelectOp::create(builder, location, advances, nextMask,
                                      zero));
        }
      }
    }
    for (uint64_t sourceAge = 0; sourceAge < sourceAttemptHorizon;
         ++sourceAge) {
      consequentChannelSucceeded[channel][sourceAge] =
          channelSucceeded[sourceAge];
      Value channelNotSucceeded = arith::XOrIOp::create(
          builder, location, channelSucceeded[sourceAge], trueValue);
      Value effectivePending = arith::AndIOp::create(
          builder, location, channelPending[sourceAge], channelNotSucceeded);
      consequentActive[sourceAge] =
          arith::OrIOp::create(builder, location, consequentActive[sourceAge],
                               channelActive[sourceAge]);
      consequentSucceeded[sourceAge] = arith::OrIOp::create(
          builder, location, consequentSucceeded[sourceAge],
          channelSucceeded[sourceAge]);
      consequentPendingNext[sourceAge] = arith::OrIOp::create(
          builder, location, consequentPendingNext[sourceAge],
          effectivePending);
      Value channelResolved = arith::OrIOp::create(
          builder, location, channelSucceeded[sourceAge], effectivePending);
      Value channelFailed = arith::AndIOp::create(
          builder, location, channelActive[sourceAge],
          arith::XOrIOp::create(builder, location, channelResolved, trueValue));
      consequentFailed[sourceAge] = arith::OrIOp::create(
          builder, location, consequentFailed[sourceAge], channelFailed);
    }
  }

  auto markConsequentTrigger = [&](Operation *operation, size_t channel,
                                   size_t consequentIndex) {
    sim::mark<sim::metadata::BranchingAntecedentConsequentTrigger>(operation);
    sim::set<sim::metadata::BranchingAntecedentChannel>(
        operation, builder.getI64IntegerAttr(channel));
    sim::set<sim::metadata::BranchingConsequentAlternative>(
        operation, builder.getI64IntegerAttr(consequentIndex));
  };
  for (auto [channel, triggered] : llvm::enumerate(terminalMatches)) {
    uint64_t sourceAge = antecedentAlternatives[channel].ages.size() - 1;
    antecedentMatched[sourceAge] = arith::OrIOp::create(
        builder, location, antecedentMatched[sourceAge], triggered);
    if (channelIsNonoverlapped(channel)) {
      consequentPendingNext[sourceAge] = arith::OrIOp::create(
          builder, location, consequentPendingNext[sourceAge], triggered);
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(1));
      for (size_t consequentIndex = 0;
           consequentIndex < consequentAlternativeCount; ++consequentIndex) {
        size_t stateIndex = consequentStateIndex(channel, consequentIndex);
        if (localMonitor)
          storeLocalCells(consequentLocals[stateIndex][0], endpoints[channel]);
        auto launched = arith::SelectOp::create(builder, location, triggered,
                                                firstMask, zero);
        markConsequentTrigger(launched, channel, consequentIndex);
        nextConsequentStates[stateIndex] = arith::OrIOp::create(
            builder, location, nextConsequentStates[stateIndex], launched);
      }
      continue;
    }
    Value startSucceeded = falseValue;
    Value startPending = falseValue;
    for (size_t consequentIndex = 0;
         consequentIndex < consequentAlternativeCount; ++consequentIndex) {
      const FixedSequence &consequent =
          getConsequentAlternative(consequentIndex);
      FailureOr<Value> consequentStart =
          evaluateConsequentAge(consequentIndex, 0, endpoints[channel]);
      if (failed(consequentStart))
        return failure();
      Value matches =
          arith::AndIOp::create(builder, location, triggered, *consequentStart);
      markConsequentTrigger(matches.getDefiningOp(), channel, consequentIndex);
      if (localMonitor) {
        FailureOr<SmallVector<Value>> updated = matchedPayload(
            matches, consequent.ages.front(), endpoints[channel]);
        if (failed(updated))
          return failure();
        if (consequent.ages.size() > 1)
          storeLocalCells(consequentLocals[consequentStateIndex(
                              channel, consequentIndex)][1],
                          *updated);
      }
      if (consequent.ages.size() == 1) {
        startSucceeded =
            arith::OrIOp::create(builder, location, startSucceeded, matches);
      } else {
        startPending =
            arith::OrIOp::create(builder, location, startPending, matches);
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType, builder.getI64IntegerAttr(2));
        size_t stateIndex = consequentStateIndex(channel, consequentIndex);
        nextConsequentStates[stateIndex] = arith::OrIOp::create(
            builder, location, nextConsequentStates[stateIndex],
            arith::SelectOp::create(builder, location, matches, nextMask,
                                    zero));
      }
    }
    consequentSucceeded[sourceAge] = arith::OrIOp::create(
        builder, location, consequentSucceeded[sourceAge], startSucceeded);
    consequentChannelSucceeded[channel][sourceAge] = startSucceeded;
    Value startNotSucceeded =
        arith::XOrIOp::create(builder, location, startSucceeded, trueValue);
    startPending = arith::AndIOp::create(builder, location, startPending,
                                         startNotSucceeded);
    consequentPendingNext[sourceAge] = arith::OrIOp::create(
        builder, location, consequentPendingNext[sourceAge], startPending);
    Value startResolved =
        arith::OrIOp::create(builder, location, startSucceeded, startPending);
    Value startFailed = arith::AndIOp::create(
        builder, location, triggered,
        arith::XOrIOp::create(builder, location, startResolved, trueValue));
    consequentFailed[sourceAge] = arith::OrIOp::create(
        builder, location, consequentFailed[sourceAge], startFailed);
  }

  Value priorMatchedState =
      matchedState ? sim::SimRefLoadOp::create(builder, location, stateType,
                                               matchedState)
                   : zero;
  Value nextMatchedState = zero;
  SmallVector<Value> resultSucceeded(sourceAttemptHorizon, falseValue);
  SmallVector<Value> resultFailed(sourceAttemptHorizon, falseValue);
  SmallVector<Value> resultResolved(sourceAttemptHorizon, falseValue);
  SmallVector<Value> resultVacuous(sourceAttemptHorizon, falseValue);
  for (uint64_t age = 0; age < sourceAttemptHorizon; ++age) {
    Value priorMatched = falseValue;
    if (age != 0) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value present =
          arith::AndIOp::create(builder, location, priorMatchedState, mask);
      priorMatched = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, present, zero);
    }
    Value active = age == 0 ? newAttemptActive : priorMatched;
    if (age < activeAny.size())
      active = arith::OrIOp::create(builder, location, active, activeAny[age]);
    active =
        arith::OrIOp::create(builder, location, active, consequentActive[age]);
    Value matched = arith::OrIOp::create(builder, location, priorMatched,
                                         antecedentMatched[age]);
    Value pending =
        arith::OrIOp::create(builder, location, antecedentPendingNext[age],
                             consequentPendingNext[age]);
    Value finished =
        arith::XOrIOp::create(builder, location, pending, trueValue);
    Value completed =
        arith::AndIOp::create(builder, location, active, finished);
    Value unmatched =
        arith::XOrIOp::create(builder, location, matched, trueValue);
    Value noAntecedentMatch =
        arith::AndIOp::create(builder, location, completed, unmatched);
    resultVacuous[age] = noAntecedentMatch;
    sim::mark<sim::metadata::BranchingAntecedentVacuity>(
        noAntecedentMatch.getDefiningOp());

    if (followedBy) {
      // Followed-by is existential across all antecedent matches.  The
      // first successful consequent resolves the source attempt; failure is
      // known only when neither antecedent nor consequent can progress.
      resultSucceeded[age] = arith::AndIOp::create(builder, location, active,
                                                   consequentSucceeded[age]);
      Value notSucceeded = arith::XOrIOp::create(
          builder, location, consequentSucceeded[age], trueValue);
      Value matchedCompletion =
          arith::AndIOp::create(builder, location, completed, matched);
      Value matchedFailure = arith::AndIOp::create(
          builder, location, matchedCompletion, notSucceeded);
      resultFailed[age] = arith::OrIOp::create(
          builder, location, noAntecedentMatch, matchedFailure);
    } else {
      // Implication is universal across all antecedent matches.  One failed
      // consequent resolves the source attempt immediately; success is
      // known only after every possible match and obligation has finished.
      resultFailed[age] = arith::AndIOp::create(builder, location, active,
                                                consequentFailed[age]);
      Value notFailed = arith::XOrIOp::create(builder, location,
                                              consequentFailed[age], trueValue);
      Value matchedCompletion =
          arith::AndIOp::create(builder, location, completed, matched);
      Value matchedSuccess = arith::AndIOp::create(
          builder, location, matchedCompletion, notFailed);
      resultSucceeded[age] = arith::OrIOp::create(
          builder, location, noAntecedentMatch, matchedSuccess);
    }
    resultSucceeded[age].getDefiningOp()->setAttr(
        followedBy
            ? sim::metadata::BranchingAntecedentExistentialSuccess::getNameStr()
            : sim::metadata::BranchingAntecedentUniversalSuccess::getNameStr(),
        builder.getUnitAttr());
    resultFailed[age].getDefiningOp()->setAttr(
        followedBy
            ? sim::metadata::BranchingAntecedentExistentialFailure::getNameStr()
            : sim::metadata::BranchingAntecedentUniversalFailure::getNameStr(),
        builder.getUnitAttr());
    resultResolved[age] = arith::OrIOp::create(
        builder, location, resultSucceeded[age], resultFailed[age]);

    if (age + 1 < sourceAttemptHorizon) {
      Value decisive =
          followedBy ? consequentSucceeded[age] : consequentFailed[age];
      Value notDecisive =
          arith::XOrIOp::create(builder, location, decisive, trueValue);
      Value retain = arith::AndIOp::create(
          builder, location, matched,
          arith::AndIOp::create(builder, location, pending, notDecisive));
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      auto retained =
          arith::SelectOp::create(builder, location, retain, nextMask, zero);
      sim::mark<sim::metadata::BranchingAntecedentMatchedHistory>(retained);
      nextMatchedState =
          arith::OrIOp::create(builder, location, nextMatchedState, retained);
    }
  }

  // Several source attempts of different ages may resolve on one clock.
  // Dispatch each once, oldest first, independently of the antecedent
  // alternative or consequent channel that produced the decisive result.
  for (uint64_t age = sourceAttemptHorizon; age-- > 0;) {
    if (shouldScheduleResult(false))
      reportWhen(resultFailed[age], false);
    if (shouldScheduleResult(true)) {
      if (actionControlled && !followedBy) {
        Value nonvacuous = arith::AndIOp::create(
            builder, location, resultSucceeded[age],
            arith::XOrIOp::create(builder, location, resultVacuous[age],
                                  trueValue));
        reportWhen(nonvacuous, true, /*vacuous=*/false);
        reportWhen(resultVacuous[age], true, /*vacuous=*/true);
      } else {
        reportWhen(resultSucceeded[age], true);
      }
    }
  }

  auto clearBitWhen = [&](Value state, uint64_t bit, Value condition,
                          StringRef reason) {
    assert(bit < 64);
    Value keepMask = arith::ConstantOp::create(
        builder, location, stateType,
        builder.getI64IntegerAttr(static_cast<int64_t>(~(uint64_t{1} << bit))));
    Value cleared = arith::AndIOp::create(builder, location, state, keepMask);
    cleared.getDefiningOp()->setAttr(reason, builder.getUnitAttr());
    auto selected =
        arith::SelectOp::create(builder, location, condition, cleared, state);
    selected->setAttr(reason, builder.getUnitAttr());
    return selected.getResult();
  };
  auto clearResolvedBit = [&](Value state, uint64_t bit, uint64_t sourceAge) {
    assert(sourceAge < sourceAttemptHorizon);
    return clearBitWhen(
        state, bit, resultResolved[sourceAge],
        sim::metadata::BranchingAntecedentResultCancel::getNameStr());
  };

  for (auto [index, storage] : llvm::enumerate(alternativeStates)) {
    if (!storage)
      continue;
    Value nextState = nextAlternativeStates[index];
    for (uint64_t age = 0; age + 1 < antecedentAlternatives[index].ages.size();
         ++age)
      nextState = clearResolvedBit(nextState, age + 1, age);
    sim::SimRefStoreOp::create(builder, location, nextState, storage);
  }
  if (matchedState)
    sim::SimRefStoreOp::create(builder, location, nextMatchedState,
                               matchedState);
  if (consequentNeedsState) {
    for (size_t channel = 0; channel < antecedentAlternatives.size(); ++channel)
      for (size_t consequentIndex = 0;
           consequentIndex < consequentAlternativeCount; ++consequentIndex) {
        size_t stateIndex = consequentStateIndex(channel, consequentIndex);
        Value storage = consequentStates[stateIndex];
        if (!storage)
          continue;
        Value nextState = nextConsequentStates[stateIndex];
        uint64_t antecedentEndAge =
            antecedentAlternatives[channel].ages.size() - 1;
        bool channelNonoverlapped = channelIsNonoverlapped(channel);
        uint64_t firstBit = channelNonoverlapped ? 0 : 1;
        const FixedSequence &consequent =
            getConsequentAlternative(consequentIndex);
        for (uint64_t bit = firstBit; bit < consequent.ages.size(); ++bit) {
          uint64_t sourceAge =
              antecedentEndAge + (channelNonoverlapped ? 1 : 0) + bit - 1;
          nextState = clearResolvedBit(nextState, bit, sourceAge);
          nextState = clearBitWhen(
              nextState, bit, consequentChannelSucceeded[channel][sourceAge],
              sim::metadata::BranchingConsequentAlternativeCancel::
                  getNameStr());
        }
        sim::SimRefStoreOp::create(builder, location, nextState, storage);
      }
  }
  auto backedge = cf::BranchOp::create(builder, location, wait);
  sim::mark<sim::metadata::BranchingAntecedentBackedge>(backedge);
  return success();
}

LogicalResult ConcurrentAssertionLowering::lowerBranchingSequence() {
  ArrayRef<FixedSequence> alternatives =
      branchingConsequent ? ArrayRef<FixedSequence>(consequentAlternatives)
                          : ArrayRef<FixedSequence>(sequenceAlternatives);
  bool perMatchCover = coverSequence;
  IntegerAttr alternativeCount = builder.getI64IntegerAttr(alternatives.size());
  if (branchingConsequent) {
    sim::mark<sim::metadata::BranchingConsequentMonitor>(function);
    sim::set<sim::metadata::BranchingConsequentAlternatives>(function,
                                                             alternativeCount);
  } else {
    sim::mark<sim::metadata::BranchingSequenceMonitor>(function);
    sim::set<sim::metadata::BranchingSequenceAlternatives>(function,
                                                           alternativeCount);
  }
  if (branchingConsequent && nonoverlapped)
    sim::mark<sim::metadata::BranchingConsequentNonoverlapped>(function);
  size_t vacuousAlternatives =
      llvm::count_if(alternatives, [](const FixedSequence &alternative) {
        return alternative.vacuousSuccess;
      });
  if (vacuousAlternatives != 0)
    sim::set<sim::metadata::VacuousSequenceAlternatives>(
        function, builder.getI64IntegerAttr(vacuousAlternatives));
  SmallVector<Value> alternativeStates;
  alternativeStates.reserve(alternatives.size());
  size_t horizon = 0;
  for (const FixedSequence &alternative : alternatives) {
    horizon = std::max(horizon, alternative.ages.size());
    if (alternative.ages.size() == 1 &&
        !(branchingConsequent && nonoverlapped)) {
      alternativeStates.push_back(Value{});
      continue;
    }
    alternativeStates.push_back(sim::SimRefAllocOp::create(
        builder, location, sim::RefType::get(function.getContext(), stateType),
        zero));
  }
  SmallVector<Value> branchingStateStorages;
  for (Value storage : alternativeStates)
    if (storage)
      branchingStateStorages.push_back(storage);
  if (failed(outlineDisableObserver(branchingStateStorages)))
    return failure();
  if (branchingConsequent) {
    // A sequence consequent is weak by default for assert/assume and strong
    // for cover/restrict.  Use the implication as the semantic source when
    // no explicit outer strength/negation already supplied one so the
    // shared finalizer unions alternative words by relative source age.
    if (!endStrengthSource)
      endStrengthSource = implication.getOperation();
    sim::mark<sim::metadata::BranchingConsequentEosCoalescer>(function);
    if (consequentUniformIntrinsicEndStrong)
      sim::set<sim::metadata::BranchingConsequentIntrinsicEosStrength>(
          function,
          builder.getStringAttr(*consequentUniformIntrinsicEndStrong ? "strong"
                                                                     : "weak"));
  }
  std::optional<bool> pendingHandoff;
  if (branchingConsequent)
    pendingHandoff =
        decidePendingHandoff(consequentUniformIntrinsicEndStrong.value_or(
            !usesWeakSequenceCompletion()));
  if (pendingHandoff &&
      failed(outlineEndOfSimulationReports(
          branchingStateStorages, /*horizon=*/1, /*firstLiveAge=*/0,
          /*operandStrongOverride=*/std::nullopt, pendingHandoff,
          /*identitySuffix=*/"handoff")))
    return failure();
  if ((branchingSequence || branchingConsequent) &&
      failed(outlineEndOfSimulationReports(
          branchingStateStorages, horizon,
          branchingConsequent && nonoverlapped && !pendingHandoff ? 0 : 1,
          branchingConsequent ? consequentUniformIntrinsicEndStrong
                              : plainEndStrong)))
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

  if (failed(cancelDisabledSample(wait, branchingStateStorages)))
    return failure();
  if (failed(cancelKilledSample(branchingStateStorages)))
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
  Value currentActionState = queryActionState();
  Value falseValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(false));
  Value trueValue = arith::ConstantOp::create(
      builder, location, builder.getI1Type(), builder.getBoolAttr(true));
  Value newAttemptActive = attemptEnabled ? attemptEnabled : trueValue;
  SmallVector<Value> activeAny(horizon, falseValue);
  SmallVector<Value> successAny(horizon, falseValue);
  SmallVector<Value> nonvacuousSuccessAny(horizon, falseValue);
  SmallVector<Value> vacuousSuccessAny(horizon, falseValue);
  SmallVector<Value> continueAny(horizon, falseValue);
  SmallVector<SmallVector<Value>> survives(alternatives.size());
  SmallVector<Value> starts(alternatives.size(), falseValue);
  SmallVector<Value> nextStates(alternatives.size(), zero);
  llvm::DenseMap<Operation *, Value> predicateCache;
  llvm::DenseMap<std::pair<Operation *, Operation *>, Value> caseGuardCache;
  llvm::DenseMap<Operation *, Value> caseSelectorCache;
  auto evaluateAge = [&](const FixedSequenceAge &age) -> FailureOr<Value> {
    Value result = trueValue;
    auto evaluatePredicate = [&](Operation *predicate) -> FailureOr<Value> {
      Value truth;
      if (auto found = predicateCache.find(predicate);
          found != predicateCache.end()) {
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
      Value negated =
          arith::XOrIOp::create(builder, location, *truth, trueValue);
      result = arith::AndIOp::create(builder, location, result, negated);
    }
    for (const FixedSequenceAge::CaseGuard &guard : age.caseGuards) {
      std::pair<Operation *, Operation *> key{guard.selector, guard.label};
      Value matched;
      if (auto found = caseGuardCache.find(key);
          found != caseGuardCache.end()) {
        matched = found->second;
      } else {
        Value selector;
        if (auto found = caseSelectorCache.find(guard.selector);
            found != caseSelectorCache.end()) {
          selector = found->second;
        } else {
          FailureOr<Value> loweredSelector =
              unit.lowerExpression(guard.selector);
          if (failed(loweredSelector))
            return failure();
          selector = *loweredSelector;
          caseSelectorCache[guard.selector] = selector;
        }
        FailureOr<Value> comparison =
            unit.lowerCaseLabel(selector, selector.getType(), guard.selector,
                                guard.label, semantic::SVCaseCondition::Normal);
        if (failed(comparison) || !(*comparison).getType().isInteger(1))
          return failure();
        matched = *comparison;
        caseGuardCache[key] = matched;
      }
      if (guard.negated)
        matched = arith::XOrIOp::create(builder, location, matched, trueValue);
      result = arith::AndIOp::create(builder, location, result, matched);
    }
    return result;
  };

  Value rawAntecedentTrigger = trueValue;
  Value antecedentTrigger = trueValue;
  if (branchingConsequent) {
    FailureOr<Value> trigger = evaluateAge(antecedentSequence.ages.front());
    if (failed(trigger))
      return failure();
    rawAntecedentTrigger = *trigger;
    antecedentTrigger = gateNewAttempt(*trigger, attemptEnabled);
  }

  for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
    survives[alternativeIndex].resize(alternative.ages.size(), falseValue);
    uint64_t firstActiveAge = branchingConsequent && nonoverlapped ? 0 : 1;
    if (!(branchingConsequent && nonoverlapped)) {
      FailureOr<Value> start = evaluateAge(alternative.ages.front());
      if (failed(start))
        return failure();
      Value enabled = *start;
      if (branchingConsequent) {
        auto gated = arith::AndIOp::create(builder, location, antecedentTrigger,
                                           enabled);
        sim::mark<sim::metadata::BranchingConsequentTrigger>(gated);
        enabled = gated;
      } else
        enabled = gateNewAttempt(enabled, attemptEnabled);
      starts[alternativeIndex] = enabled;
      if (alternative.ages.size() == 1) {
        successAny[0] =
            arith::OrIOp::create(builder, location, successAny[0], enabled);
        SmallVector<Value> &classified = alternative.vacuousSuccess
                                             ? vacuousSuccessAny
                                             : nonvacuousSuccessAny;
        classified[0] =
            arith::OrIOp::create(builder, location, classified[0], enabled);
      } else
        continueAny[0] =
            arith::OrIOp::create(builder, location, continueAny[0], enabled);
    }

    if (alternative.ages.size() == 1 && firstActiveAge != 0)
      continue;
    Value state = sim::SimRefLoadOp::create(
        builder, location, stateType, alternativeStates[alternativeIndex]);
    for (uint64_t age = firstActiveAge; age < alternative.ages.size(); ++age) {
      Value mask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << age));
      Value presentBits = arith::AndIOp::create(builder, location, state, mask);
      Value active = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, presentBits, zero);
      activeAny[age] =
          arith::OrIOp::create(builder, location, activeAny[age], active);
      FailureOr<Value> matches = evaluateAge(alternative.ages[age]);
      if (failed(matches))
        return failure();
      Value advances =
          arith::AndIOp::create(builder, location, active, *matches);
      survives[alternativeIndex][age] = advances;
      if (age + 1 == alternative.ages.size()) {
        successAny[age] =
            arith::OrIOp::create(builder, location, successAny[age], advances);
        SmallVector<Value> &classified = alternative.vacuousSuccess
                                             ? vacuousSuccessAny
                                             : nonvacuousSuccessAny;
        classified[age] =
            arith::OrIOp::create(builder, location, classified[age], advances);
      } else
        continueAny[age] =
            arith::OrIOp::create(builder, location, continueAny[age], advances);
    }
  }

  struct FirstMatchGroupState {
    SmallVector<FirstMatchGroupComponent, 4> path;
    SmallVector<Value> success;
  };
  SmallVector<FirstMatchGroupState> firstMatchGroups;
  auto getFirstMatchSuccess =
      [&](ArrayRef<FirstMatchGroupComponent> path) -> SmallVector<Value> & {
    for (FirstMatchGroupState &group : firstMatchGroups)
      if (ArrayRef<FirstMatchGroupComponent>(group.path) == path)
        return group.success;
    FirstMatchGroupState group;
    llvm::append_range(group.path, path);
    group.success.assign(horizon, falseValue);
    firstMatchGroups.push_back(std::move(group));
    return firstMatchGroups.back().success;
  };
  auto matchAt = [&](size_t alternativeIndex, uint64_t age) -> Value {
    if (branchingConsequent && nonoverlapped)
      return survives[alternativeIndex][age];
    return age == 0 ? starts[alternativeIndex]
                    : survives[alternativeIndex][age];
  };
  for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
    for (const FirstMatchBoundary &boundary :
         alternative.firstMatchBoundaries) {
      SmallVector<Value> &success = getFirstMatchSuccess(boundary.groupPath);
      Value matched = matchAt(alternativeIndex, boundary.age);
      success[boundary.age] = arith::OrIOp::create(
          builder, location, success[boundary.age], matched);
    }
  }
  if (!firstMatchGroups.empty())
    sim::set<sim::metadata::FirstMatchPriorityGroups>(
        function, builder.getI64IntegerAttr(firstMatchGroups.size()));

  auto applyFirstMatchPriority = [&](Value enabled, size_t alternativeIndex,
                                     uint64_t age) -> Value {
    const FixedSequence &alternative = alternatives[alternativeIndex];
    for (const FirstMatchBoundary &boundary :
         alternative.firstMatchBoundaries) {
      if (boundary.age < age)
        continue;
      Value groupMatched = getFirstMatchSuccess(boundary.groupPath)[age];
      Value selected = falseValue;
      if (boundary.age == age)
        selected = matchAt(alternativeIndex, age);
      Value allowed = arith::OrIOp::create(
          builder, location,
          arith::XOrIOp::create(builder, location, groupMatched, trueValue),
          selected);
      auto gated = arith::AndIOp::create(builder, location, enabled, allowed);
      sim::mark<sim::metadata::FirstMatchPriority>(gated);
      enabled = gated;
    }
    return enabled;
  };

  for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
    if (branchingConsequent && nonoverlapped) {
      Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                  builder.getI64IntegerAttr(1));
      auto launch = arith::SelectOp::create(builder, location,
                                            antecedentTrigger, firstMask, zero);
      sim::mark<sim::metadata::BranchingConsequentTrigger>(launch);
      Value nextState = launch;
      for (uint64_t age = 0; age + 1 < alternative.ages.size(); ++age) {
        Value enabled = applyFirstMatchPriority(survives[alternativeIndex][age],
                                                alternativeIndex, age);
        if (!perMatchCover)
          enabled = arith::AndIOp::create(
              builder, location, enabled,
              arith::XOrIOp::create(builder, location, successAny[age],
                                    trueValue));
        Value nextMask = arith::ConstantOp::create(
            builder, location, stateType,
            builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
        nextState = arith::OrIOp::create(
            builder, location, nextState,
            arith::SelectOp::create(builder, location, enabled, nextMask,
                                    zero));
      }
      nextStates[alternativeIndex] = nextState;
      continue;
    }
    if (alternative.ages.size() == 1)
      continue;
    Value nextState = zero;
    Value startEnabled =
        applyFirstMatchPriority(starts[alternativeIndex], alternativeIndex, 0);
    if (!perMatchCover)
      startEnabled = arith::AndIOp::create(
          builder, location, startEnabled,
          arith::XOrIOp::create(builder, location, successAny[0], trueValue));
    Value firstMask = arith::ConstantOp::create(builder, location, stateType,
                                                builder.getI64IntegerAttr(2));
    nextState = arith::OrIOp::create(builder, location, nextState,
                                     arith::SelectOp::create(builder, location,
                                                             startEnabled,
                                                             firstMask, zero));
    for (uint64_t age = 1; age + 1 < alternative.ages.size(); ++age) {
      Value enabled = applyFirstMatchPriority(survives[alternativeIndex][age],
                                              alternativeIndex, age);
      if (!perMatchCover)
        enabled = arith::AndIOp::create(builder, location, enabled,
                                        arith::XOrIOp::create(builder, location,
                                                              successAny[age],
                                                              trueValue));
      Value nextMask = arith::ConstantOp::create(
          builder, location, stateType,
          builder.getI64IntegerAttr(uint64_t{1} << (age + 1)));
      nextState = arith::OrIOp::create(
          builder, location, nextState,
          arith::SelectOp::create(builder, location, enabled, nextMask, zero));
    }
    nextStates[alternativeIndex] = nextState;
  }

  auto reportWhen = [&](Value condition, bool passed, bool vacuous = false) {
    if (!observable)
      return;
    bool reportedPassed = temporalNegation ? !passed : passed;
    condition = gateActionResult(condition, currentActionState, reportedPassed,
                                 vacuous);
    Block *report = unit.addBlock();
    Block *continuation = unit.addBlock();
    cf::CondBranchOp::create(builder, location, condition, report, ValueRange{},
                             continuation, ValueRange{});
    unit.setCurrent(report);
    scheduleResult(passed);
    unit.emitBranch(continuation);
    unit.setCurrent(continuation);
  };
  if (perMatchCover) {
    sim::mark<sim::metadata::CoverSequencePerMatch>(function);
    for (auto [alternativeIndex, alternative] : llvm::enumerate(alternatives)) {
      Value matched = alternative.ages.size() == 1
                          ? starts[alternativeIndex]
                          : survives[alternativeIndex].back();
      reportWhen(matched, true, alternative.vacuousSuccess);
    }
  } else {
    if (branchingConsequent && shouldScheduleResult(!followedBy)) {
      Value noAntecedent = arith::XOrIOp::create(
          builder, location, rawAntecedentTrigger, trueValue);
      noAntecedent = gateNewAttempt(noAntecedent, attemptEnabled);
      reportWhen(noAntecedent, !followedBy, /*vacuous=*/true);
    }
    for (size_t age = 1; age < horizon; ++age) {
      reportWhen(successAny[age], true);
      Value finished = arith::OrIOp::create(builder, location, successAny[age],
                                            continueAny[age]);
      Value failedAttempt = arith::AndIOp::create(
          builder, location, activeAny[age],
          arith::XOrIOp::create(builder, location, finished, trueValue));
      reportWhen(failedAttempt, false);
    }
    if (actionControlled) {
      reportWhen(nonvacuousSuccessAny[0], true,
                 /*vacuous=*/false);
      Value onlyVacuous = arith::AndIOp::create(
          builder, location, vacuousSuccessAny[0],
          arith::XOrIOp::create(builder, location, nonvacuousSuccessAny[0],
                                trueValue));
      reportWhen(onlyVacuous, true, /*vacuous=*/true);
    } else {
      reportWhen(successAny[0], true);
    }
    Value startFinished =
        arith::OrIOp::create(builder, location, successAny[0], continueAny[0]);
    Value startActive = branchingConsequent
                            ? (nonoverlapped ? activeAny[0] : antecedentTrigger)
                            : newAttemptActive;
    Value startFailed = arith::AndIOp::create(
        builder, location, startActive,
        arith::XOrIOp::create(builder, location, startFinished, trueValue));
    reportWhen(startFailed, false);
  }

  for (auto [state, nextState] : llvm::zip_equal(alternativeStates, nextStates))
    if (state)
      sim::SimRefStoreOp::create(builder, location, nextState, state);
  auto backedge = cf::BranchOp::create(builder, location, wait);
  if (branchingConsequent)
    sim::mark<sim::metadata::BranchingConsequentBackedge>(backedge);
  return success();
}

} // namespace talos::simlowering
