//===- SimulationAOTMaterializationNBACommit.cpp - NBA commit -------------===//
//
// The NBA commit function (the ordered queue drain, dynamic slot commits,
// scalar root commits, the generic epilogue and the static publication), the
// runtime NBA commit function and the NBA known probe.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/IR/DataLayout.h"

using namespace mlir;

namespace talos::detail {

/// The widest whole-value change bank that a generated barrier commits.
static constexpr uint64_t kMaxGeneratedBankBits = 4096;

void NativeEvalPlanBuilder::beginNBACommitFunction() {
  builder.setInsertionPointToEnd(module.getBody());
  nbaCommit = LLVM::LLVMFuncOp::create(
      builder, location, nbaCommitName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, i32, pointer},
                                  false));
  nbaCommit->setAttr(
      "passthrough",
      builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
  nbaCommitEntry = nbaCommit.addEntryBlock(builder);
  genericNBACommit = new Block;
  nbaCommit.getBody().push_back(genericNBACommit);
  builder.setInsertionPointToStart(nbaCommitEntry);

  // A generated eval plan enters only at a clean boundary. Its private NBA
  // barrier may commit directly even when canonical actors remain guarded
  // for writable VPI; runtime handoffs use runtimeNBACommit below.
  generateScalarCommits =
      cleanSuperstepEnabled && enableDirectState &&
      (!guardedSpecializationEnabled || generatedEvalPlan) &&
      staticNBAPlan.generatedOffsets.size() == nbaRoots.size();
  scalarRootsByWord = SmallVector<SmallVector<uint32_t>>(nbaDirtyWordCount);
  llvm::DenseSet<StringRef> stagedAccumulators;
  if (generateScalarCommits && !orderedNBARoots.empty()) {
    module.walk([&](schedule::NativeNBAAccumulatorAddressOp address) {
      stagedAccumulators.insert(address.getGlobal());
    });
  }
  // When every scalar-addressable root is routed exclusively through the
  // ordered NBA queue (no generated accumulator staging exists in the module,
  // as under --vpi=full), omit the dead scalar commit and known-probe loops.
  bool allOrderedOnly =
      generateScalarCommits && !orderedNBARoots.empty() &&
      llvm::all_of(llvm::enumerate(nbaRoots), [&](auto indexed) {
        uint32_t rootIndex = indexed.index();
        const talos_rt_static_nba_root &root = indexed.value();
        if (root.bit_width == 0 || root.bit_width > 64 ||
            staticNBAPlan.generatedAccumulators[rootIndex].empty())
          return true;
        return orderedNBARoots.contains(rootIndex) &&
               !stagedAccumulators.contains(
                   staticNBAPlan.generatedAccumulators[rootIndex]);
      });
  uint64_t planeBytes = (stateLayout.bitCount + 7) / 8 + sizeof(uint64_t);
  if (generateScalarCommits && !allOrderedOnly)
    for (auto [rootIndex, root, accumulator, offset] :
         llvm::enumerate(nbaRoots, staticNBAPlan.generatedAccumulators,
                         staticNBAPlan.generatedOffsets)) {
      uint64_t firstByte = offset / 8;
      uint64_t shift = offset % 8;
      bool crossesWord = root.bit_width > 64 - shift;
      bool addressable = root.bit_width != 0 && root.bit_width <= 64 &&
                         !accumulator.empty() && firstByte + 8 <= planeBytes &&
                         (!crossesWord || firstByte + 9 <= planeBytes);
      if (addressable)
        scalarRootsByWord[rootIndex / 64].push_back(
            static_cast<uint32_t>(rootIndex));
    }
  if (nbaTaintWordCount != 0) {
    // Only fixed roots consumed by the value-only barrier have a persistent
    // destination certificate. Dynamic destinations retain canonical unknown
    // stores; their selected lanes are not certified by this root bitmap.
    SmallVector<Attribute> rootDependencies;
    for (ArrayRef<uint32_t> roots : scalarRootsByWord)
      for (uint32_t index : roots)
        rootDependencies.push_back(schedule::NBAProofDependencyAttr::get(
            builder.getContext(), builder.getI64IntegerAttr(index),
            builder.getDenseI64ArrayAttr(
                {static_cast<int64_t>(staticNBAPlan.generatedOffsets[index]),
                 static_cast<int64_t>(nbaRoots[index].bit_width)})));
    ::talos::schedule::set<::talos::schedule::Field::EvalNbaProofDependencies>(
        module.lookupSymbol<LLVM::GlobalOp>(evalFastNBARootsName),
        builder.getArrayAttr(rootDependencies));
  }
  // A wide root's waiter without a generated ready bit also needs the node
  // bitmap: the dynamic commit records its wake there (IEEE 1800-2023 9.4.2).
  uint64_t directFanoutBits = uint64_t{(mergedFragments.size() + 63) / 64} * 64;
  bool generateGroupedFanout =
      llvm::any_of(scalarRootsByWord,
                   [&](ArrayRef<uint32_t> roots) {
                     return llvm::any_of(roots, [&](uint32_t rootIndex) {
                       return !fanoutIndicesOf(nbaRoots[rootIndex].static_state)
                                   .empty();
                     });
                   }) ||
      llvm::any_of(llvm::enumerate(nbaRoots), [&](auto indexed) {
        uint32_t rootIndex = indexed.index();
        const talos_rt_static_nba_root &root = indexed.value();
        return (root.bit_width > 64 || orderedNBARoots.contains(rootIndex)) &&
               llvm::any_of(fanoutIndicesOf(root.static_state),
                            [&](uint32_t fanoutIndex) {
                              const auto &entry = fanoutEntries[fanoutIndex];
                              return fanoutRoute(entry) !=
                                         TALOS_RT_FANOUT_DIRECT ||
                                     entry.merged_bit >= directFanoutBits;
                            });
      });
  activationWordCount =
      generateGroupedFanout
          ? static_cast<uint32_t>((executableNodes.size() + 63) / 64)
          : 0;
  // Eval mode owns NBA fanout as well as active-region fanout.  The generated
  // commit epilogue translates changed roots straight into model-method bits
  // and immediately drains the generated fixpoint; it never reconstructs a
  // runtime ready-node worklist.
  directActivationWordCount =
      static_cast<uint32_t>((mergedFragments.size() + 63) / 64);
  // The two bitmaps have independent sizes. In large readable designs they
  // may cover thousands of retained actors. One bulk fill represents the
  // all-zero starting set before any NBA wakes are accumulated (4.5, 9.4.2).
  auto createActivationWords = [&](uint32_t words) -> Value {
    if (!words)
      return {};
    Value buffer = entryAlloca(builder, location, i64, words, 8);
    if (vpi.allowsRead() && words > runtime::ReadySetLayout::flatWordLimit) {
      Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
      LLVM::MemsetOp::create(builder, location, buffer, zero,
                             llvmConstant(builder, location, i64,
                                          uint64_t{words} * sizeof(uint64_t)),
                             /*isVolatile=*/false);
    } else {
      Value zero = llvmConstant(builder, location, i64, 0);
      for (uint32_t word = 0; word != words; ++word) {
        Value address = byteGEP(builder, location, buffer,
                                uint64_t{word} * sizeof(uint64_t));
        LLVM::StoreOp::create(builder, location, zero, address, 8);
      }
    }
    return buffer;
  };
  activatedNodes = createActivationWords(activationWordCount);
  activatedDirect = createActivationWords(directActivationWordCount);

  publicationEntry = new Block;
  nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                         publicationEntry);
  auto *orderedEntry = new Block;
  nbaCommit.getBody().getBlocks().insert(Region::iterator(publicationEntry),
                                         orderedEntry);
  cf::BranchOp::create(builder, location, orderedEntry);
  builder.setInsertionPointToStart(orderedEntry);
}

void NativeEvalPlanBuilder::beginOrderedNBAQueueDrain() {
  auto block = [&]() {
    auto *result = new Block;
    nbaCommit.getBody().getBlocks().insert(Region::iterator(publicationEntry),
                                           result);
    return result;
  };
  Block *call = block(), *drained = block(), *failed = block();
  // An empty queue without a latched failure has nothing to commit. A
  // publishing barrier drains it too (materializeEvalPublishingNBACommit).
  Value count = evalNBAQueueSize(builder, location);
  Value error = LLVM::LoadOp::create(
      builder, location, i32, evalNBAQueueField(builder, location, 3), 4);
  Value work = arith::OrIOp::create(builder, location, count, error);
  Value none = llvmConstant(builder, location, i32, 0);
  Value pending = arith::CmpIOp::create(builder, location,
                                        arith::CmpIPredicate::ne, work, none);
  cf::CondBranchOp::create(builder, location, pending, call, ValueRange{},
                           publicationEntry, ValueRange{});

  // The drain collects its wakes in words of its own. The commit's own words
  // are empty here, so they take over the collected ones, and their address
  // stays inside the commit. A set beyond the flat limit stays in memory
  // anyway and is passed directly.
  builder.setInsertionPointToStart(call);
  auto passWords = [&](Value words, uint32_t count) -> Value {
    if (!words)
      return LLVM::ZeroOp::create(builder, location, pointer);
    if (count > runtime::ReadySetLayout::flatWordLimit)
      return words;
    Value collected = entryAlloca(builder, location, i64, count, 8);
    Value zero = llvmConstant(builder, location, i64, 0);
    for (uint32_t word = 0; word != count; ++word)
      storeAt(builder, location, collected, uint64_t{word} * sizeof(uint64_t),
              zero, 8);
    return collected;
  };
  Value nodes = passWords(activatedNodes, activationWordCount);
  Value direct = passWords(activatedDirect, directActivationWordCount);
  Value status = LLVM::CallOp::create(
                     builder, location, TypeRange{i32},
                     SymbolRefAttr::get(context, orderedNBADrainName),
                     ValueRange{nbaCommitEntry->getArgument(1), nodes, direct})
                     .getResult();
  Value ok = llvmConstant(builder, location, i32, TALOS_RT_OK);
  Value succeeded = arith::CmpIOp::create(builder, location,
                                          arith::CmpIPredicate::eq, status, ok);
  cf::CondBranchOp::create(builder, location, succeeded, drained, ValueRange{},
                           failed, ValueRange{});
  builder.setInsertionPointToStart(failed);
  LLVM::ReturnOp::create(builder, location, status);
  builder.setInsertionPointToStart(drained);
  auto takeWords = [&](Value words, Value collected, uint32_t count) {
    if (!words || words == collected)
      return;
    for (uint32_t word = 0; word != count; ++word) {
      uint64_t offset = uint64_t{word} * sizeof(uint64_t);
      Value bits = loadAt(builder, location, collected, offset, i64, 8);
      storeAt(builder, location, words, offset, bits, 8);
    }
  };
  takeWords(activatedNodes, nodes, activationWordCount);
  takeWords(activatedDirect, direct, directActivationWordCount);
  cf::BranchOp::create(builder, location, publicationEntry);

  builder.setInsertionPointAfter(nbaCommit);
  orderedDrain = LLVM::LLVMFuncOp::create(
      builder, location, orderedNBADrainName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, pointer}, false));
  orderedDrain.setLinkage(LLVM::Linkage::Internal);
  builder.setInsertionPointToStart(orderedDrain.addEntryBlock(builder));
}

void NativeEvalPlanBuilder::emitOrderedNBAQueueDrain() {
  const bool checkWakeups = native::has<native::CheckWakeups>(module);
  // Drain records in staging order. No actor executes within the NBA barrier,
  // so the allocation and payload stay stable until the drain is complete.
  if (!hasOrderedNBA) {
    cf::BranchOp::create(builder, location, publicationEntry);
  } else {
    beginOrderedNBAQueueDrain();
    if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
            module)) {
      Value guard =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::StaticNbaDirectCommitGuard),
              ValueRange{orderedDrain.getArgument(0)})
              .getResult();
      orderedDirectGuard =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                guard, llvmConstant(builder, location, i32, 0));
    }
    auto block = [&]() {
      auto *result = new Block;
      orderedDrain.getBody().push_back(result);
      return result;
    };
    Block *head = block(), *select = block(), *done = block(),
          *invalid = block(), *failed = block();
    queueAdvance = block();
    head->addArgument(i32, location);
    // A failed reserve dropped an update. Publishing the rest would expose a
    // sequence the source never executed; report the latched status instead.
    Value error = LLVM::LoadOp::create(
        builder, location, i32, evalNBAQueueField(builder, location, 3), 4);
    Value clean = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, error,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(
        builder, location, clean, head,
        ValueRange{llvmConstant(builder, location, i32, 0)}, failed,
        ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, error);
    builder.setInsertionPointToStart(head);
    Value count = evalNBAQueueSize(builder, location);
    if (needsPublishingNBACommit()) {
      bool chunked = llvm::any_of(dynamicEvalNBAs, [](const auto &entry) {
        return entry.queued && !entry.atomicWidth &&
               (entry.site & evalNBAChunkTag);
      });
      if (chunked)
        schedule::set<schedule::Field::EvalNbaChunkBoundary>(
            count.getDefiningOp(), builder.getUnitAttr());
      else
        schedule::set<schedule::Field::EvalNbaRecordBoundary>(
            count.getDefiningOp(), builder.getUnitAttr());
    }
    Value pending =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                              head->getArgument(0), count);
    cf::CondBranchOp::create(builder, location, pending, select, ValueRange{},
                             done, ValueRange{});
    builder.setInsertionPointToStart(select);
    EvalNBARecords queueRecords(builder, location);
    Value index =
        arith::ExtUIOp::create(builder, location, i64, head->getArgument(0));
    Value record = queueRecords.at(index);
    Value site = queueRecords.loadSite(record);
    queueOffset = queueRecords.loadOffset(record);
    queueValue = queueRecords.loadValue(record);
    // A two-state route may still enqueue an explicit X/Z literal. Only the
    // compact accumulator's unknown load is proven zero by promotion.
    queueUnknown = queueRecords.loadUnknown(record);
    SmallVector<std::pair<uint64_t, Block *>> dispatchCases;
    llvm::MapVector<std::tuple<uint32_t, uint64_t, unsigned>, Block *>
        atomicCases;
    for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
      if (entry.queued) {
        if (entry.atomicWidth) {
          // Only the first chunk starts an assignment. Its executor
          // consumes every consecutive chunk before any observer can run.
          bool packed = runtime::isPackedWideNBASite(entry.site);
          if (!packed && evalNBAChunkIndex(entry.site) != 0)
            continue;
          auto [it, added] = atomicCases.try_emplace(
              std::tuple{entry.rootIndex, entry.atomicWidth, unsigned(packed)},
              nullptr);
          if (added)
            it->second = block();
          dispatchCases.push_back({entry.site, it->second});
          continue;
        }
        // A record retains its site and position in the ordered queue. The
        // commit action depends only on the exact root, captured width and,
        // for a fixed-target site, the offset every staging of that site
        // captures (siteFixedOffsets, IEEE 1800-2023 4.9.4, 10.4.2). This
        // includes wide chunks and the retained runtime implementations of
        // the same site. Other sites load the offset from their record. Both
        // RHS planes always come from the individual record. Share executable
        // preparation, never records or event history.
        std::optional<uint64_t> offset;
        if (auto target = staticNBAPlan.siteFixedOffsets.find(
                entry.site & evalNBASourceMask);
            target != staticNBAPlan.siteFixedOffsets.end())
          offset = target->second + evalNBAChunkIndex(entry.site) * 64;
        auto [commit, inserted] = commitCases.try_emplace(
            std::tuple{entry.rootIndex, entry.width,
                       offset.value_or(dynamicQueueOffset)},
            nullptr);
        if (inserted)
          commit->second = block();
        Block *destination = commit->second;
        fixedQueueOffsets.try_emplace(destination, offset);
        queueCases[entry.site] = destination;
        dispatchCases.push_back({entry.site, destination});
      }
    emitOrderedNBADispatch(site, dispatchCases, invalid);
    if (native::has<native::DebugTiming>(module)) {
      unsigned fixed = llvm::count_if(fixedQueueOffsets, [](const auto &entry) {
        return entry.second.has_value();
      });
      llvm::errs() << "talos eval ordered NBA commit cases: fixed-offset="
                   << fixed
                   << " dynamic-offset=" << fixedQueueOffsets.size() - fixed
                   << " atomic=" << atomicCases.size() << '\n';
    }
    if (!atomicCases.empty()) {
      Block *failedPublication = block();
      failedPublication->addArgument(i32, location);
      for (auto [key, target] : atomicCases) {
        auto [root, width, packed] = key;
        uint64_t words = (width + 63) / 64;
        uint64_t records =
            packed ? runtime::packedWideNBARecords(words) : words;
        builder.setInsertionPointToStart(target);
        Value available = arith::SubIOp::create(builder, location, count,
                                                head->getArgument(0));
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeSymbol(
                    checkWakeups
                        ? NativeRuntimeEntry::StaticNbaCommitWideOrderedChecked
                        : NativeRuntimeEntry::StaticNbaCommitWideOrdered),
                ValueRange{orderedDrain.getArgument(0),
                           llvmConstant(builder, location, i32, root),
                           llvmConstant(builder, location, i64, width), record,
                           available})
                .getResult();
        Value next = arith::AddIOp::create(
            builder, location, head->getArgument(0),
            llvmConstant(builder, location, i32, records));
        cf::CondBranchOp::create(
            builder, location,
            arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::eq, status,
                llvmConstant(builder, location, i32, TALOS_RT_OK)),
            head, ValueRange{next}, failedPublication, ValueRange{status});
      }
      builder.setInsertionPointToStart(failedPublication);
      LLVM::ReturnOp::create(builder, location,
                             failedPublication->getArgument(0));
    }
    builder.setInsertionPointToStart(invalid);
    LLVM::ReturnOp::create(
        builder, location,
        llvmConstant(builder, location, i32, TALOS_RT_INVALID_ARGUMENT));
    builder.setInsertionPointToStart(queueAdvance);
    Value next = arith::AddIOp::create(builder, location, head->getArgument(0),
                                       llvmConstant(builder, location, i32, 1));
    cf::BranchOp::create(builder, location, head, ValueRange{next});
    builder.setInsertionPointToStart(done);
    LLVM::StoreOp::create(builder, location,
                          llvmConstant(builder, location, i32, 0),
                          evalNBAQueueField(builder, location, 1), 4);
    if (trackFIFO) {
      Value pending = LLVM::AddressOfOp::create(builder, location, pointer,
                                                fifoPendingName);
      Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
      LLVM::MemsetOp::create(
          builder, location, pending, zero,
          llvmConstant(builder, location, i64, fifoWords * 8), false);
    }
    LLVM::ReturnOp::create(builder, location,
                           llvmConstant(builder, location, i32, TALOS_RT_OK));
  }
  builder.setInsertionPointToStart(publicationEntry);
}

/// Folds the range tests of the commit cases. A record of a fixed target has a
/// constant offset, which leaves one of the aligned and unaligned merges. The
/// variants of the barrier share this function: a record holds both planes of
/// its value and can meet any destination, so its commit is the same in all of
/// them.
void NativeEvalPlanBuilder::simplifyOrderedNBAQueueDrain() {
  orderedDrain.walk(
      [](Operation *operation) { clearNativeLatchDestination(operation); });
  RewritePatternSet patterns(context);
  cf::CondBranchOp::getCanonicalizationPatterns(patterns, context);
  GreedyRewriteConfig config;
  config.setRegionSimplificationLevel(GreedySimplifyRegionLevel::Normal);
  (void)applyPatternsGreedily(orderedDrain, std::move(patterns), config);
}

LogicalResult NativeEvalPlanBuilder::emitDynamicNBASlotCommits() {
  llvm::SmallPtrSet<Block *, 32> emittedCommitCases;
  const bool publishes = needsPublishingNBACommit();
  for (const DynamicEvalNBA &entry : dynamicEvalNBAs) {
    if (entry.atomicWidth)
      continue;
    // Fixed latches belong to the canonical barrier in a shared calendar.
    // Only the ordered queue is drained by this generated callback.
    if (!entry.queued &&
        ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
            module))
      continue;
    auto legacyIP = builder.saveInsertionPoint();
    Value validAddress, active;
    Block *nextDynamic;
    // A record's commit case belongs to the ordered drain, a latch's commit to
    // the barrier itself.
    auto insertBlock = [&](Block *block) {
      if (entry.queued)
        orderedDrain.getBody().push_back(block);
      else
        nbaCommit.getBody().getBlocks().insert(
            Region::iterator(genericNBACommit), block);
    };
    Value nodes =
        entry.queued ? Value(orderedDrain.getArgument(1)) : activatedNodes;
    Value directNodes =
        entry.queued ? Value(orderedDrain.getArgument(2)) : activatedDirect;
    if (entry.queued) {
      Block *commit = queueCases.lookup(entry.site);
      if (!emittedCommitCases.insert(commit).second)
        continue;
      builder.setInsertionPointToStart(commit);
      if (orderedDirectGuard) {
        Block *direct = new Block, *canonical = new Block, *failed = new Block;
        insertBlock(direct);
        insertBlock(canonical);
        insertBlock(failed);
        // LRM 4.5, 9.4.2, 10.4.2: ordered commits to a runtime-watched root
        // must notify its live waits at this barrier. Generated ingress alone
        // does not deliver a testbench task's clock event.
        const uint32_t state =
            staticNBAPlan.roots[entry.rootIndex].static_state;
        Value directCommit = orderedDirectGuard;
        if (staticFanoutPlan.runtimeTransitionStates.contains(state))
          directCommit =
              llvmConstant(builder, location, builder.getI1Type(), 0);
        else
          noteUnreportedWrite(state, TALOS_RT_UNREPORTED_ORDERED);
        cf::CondBranchOp::create(builder, location, directCommit, direct,
                                 ValueRange{}, canonical, ValueRange{});
        builder.setInsertionPointToStart(canonical);
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeCallee(
                    context,
                    native::has<native::CheckWakeups>(module)
                        ? NativeRuntimeEntry::StaticNbaCommitOrderedChecked
                        : NativeRuntimeEntry::StaticNbaCommitOrdered),
                ValueRange{
                    orderedDrain.getArgument(0),
                    llvmConstant(builder, location, i32, entry.rootIndex),
                    queueOffset,
                    llvmConstant(builder, location, i64, entry.width),
                    queueValue, queueUnknown})
                .getResult();
        Value ok = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, status,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        cf::CondBranchOp::create(builder, location, ok, queueAdvance,
                                 ValueRange{}, failed, ValueRange{});
        builder.setInsertionPointToStart(failed);
        LLVM::ReturnOp::create(builder, location, status);
        builder.setInsertionPointToStart(direct);
      }
      active = llvmConstant(builder, location, builder.getI1Type(), 1);
      nextDynamic = queueAdvance;
    } else {
      validAddress = LLVM::AddressOfOp::create(builder, location, pointer,
                                               entry.validName);
      auto valid =
          LLVM::LoadOp::create(builder, location, i32, validAddress, 4);
      // The latches of a wide site are consecutive and share one valid
      // condition. Only its first latch starts an assignment (4.9.4,
      // lrm-2023.txt:3924-3929).
      if (publishes && !(entry.site & evalNBAChunkMask))
        ::talos::schedule::set<::talos::schedule::Field::EvalNbaRecordBoundary>(
            valid, builder.getUnitAttr());
      active =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                valid, llvmConstant(builder, location, i32, 0));
      // An empty latch must not read its stale payload.
      Block *commitDynamic = new Block;
      nextDynamic = new Block;
      insertBlock(commitDynamic);
      insertBlock(nextDynamic);
      auto dispatch =
          cf::CondBranchOp::create(builder, location, active, commitDynamic,
                                   ValueRange{}, nextDynamic, ValueRange{});
      publicationActions.push_back(
          {entry.rootIndex, dispatch, nextDynamic, false});
      builder.setInsertionPointToStart(commitDynamic);
    }
    auto loadStaged = [&](StringRef name) -> Value {
      if (entry.queued)
        return name == entry.offsetName  ? queueOffset
               : name == entry.valueName ? queueValue
                                         : queueUnknown;
      return LLVM::LoadOp::create(
          builder, location, i64,
          LLVM::AddressOfOp::create(builder, location, pointer, name), 8);
    };
    // A fixed-target slot stages the offset its site is certified with
    // (siteFixedOffsets: the target captured at the enqueue, IEEE 1800-2023
    // 4.9.4 and 10.4.2). Use that constant, so that the range clipping and
    // window arithmetic below fold to a fixed-offset merge.
    auto offset = entry.queued
                      ? fixedQueueOffsets.lookup(queueCases.lookup(entry.site))
                      : entry.constantOffset;
    Value dynamicBit = offset ? llvmConstant(builder, location, i64, *offset)
                              : loadStaged(entry.offsetName);
    uint64_t rootWidth = staticNBAPlan.roots[entry.rootIndex].bit_width;
    auto publicationRange = builder.getDenseI64ArrayAttr(
        {static_cast<int64_t>(staticNBAPlan.generatedOffsets[entry.rootIndex]),
         static_cast<int64_t>(rootWidth)});
    Value zero64 = llvmConstant(builder, location, i64, 0);
    Value rootWidthValue = llvmConstant(builder, location, i64, rootWidth);
    Value lowerBound = llvmConstant(builder, location, i64,
                                    -static_cast<int64_t>(entry.width));
    Value belowEnd =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::slt,
                              dynamicBit, rootWidthValue);
    Value aboveBegin = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::sgt, dynamicBit, lowerBound);
    Value overlaps =
        arith::AndIOp::create(builder, location, belowEnd, aboveBegin);
    Value safeRequestedStart = arith::SelectOp::create(
        builder, location, overlaps, dynamicBit, zero64);
    Value maximumOffset =
        llvmConstant(builder, location, i64, rootWidth - entry.width);
    Value below =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::slt,
                              safeRequestedStart, zero64);
    Value above =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sgt,
                              safeRequestedStart, maximumOffset);
    Value clampedLow = arith::SelectOp::create(builder, location, below, zero64,
                                               safeRequestedStart);
    Value safeDynamicBit = arith::SelectOp::create(builder, location, above,
                                                   maximumOffset, clampedLow);
    Value lowClip = arith::SelectOp::create(
        builder, location, below,
        arith::SubIOp::create(builder, location, zero64, safeRequestedStart),
        zero64);
    Value highClip = arith::SelectOp::create(
        builder, location, above,
        arith::SubIOp::create(builder, location, safeRequestedStart,
                              maximumOffset),
        zero64);
    Value lowContained = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, lowClip, zero64);
    Value fullyContained = arith::AndIOp::create(
        builder, location, lowContained,
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              highClip, zero64));
    Value dynamicByte =
        arith::ShRUIOp::create(builder, location, safeDynamicBit,
                               llvmConstant(builder, location, i64, 3));
    Value byteOffset = arith::AddIOp::create(
        builder, location, dynamicByte,
        llvmConstant(builder, location, i64,
                     staticNBAPlan.generatedOffsets[entry.rootIndex] / 8));
    // The selected window of a plane at the dynamic byte offset.
    auto loadWindow = [&](schedule::StatePlane plane, Type type) {
      return schedule::NativeStateLoadOp::create(builder, location, type, plane,
                                                 byteOffset, 0, 1);
    };
    // The clipped mask preserves every bit outside this canonical root,
    // including neighbors in the byte-rounded load/store window.
    auto storeWindow = [&](schedule::StatePlane plane, Value value) {
      auto store = schedule::NativeStateStoreOp::create(
          builder, location, value, plane, byteOffset, 0, 1);
      detail::setNativeAccessWrittenBits(store, publicationRange);
      return store;
    };
    active = arith::AndIOp::create(builder, location, active, overlaps);
    Value oldFieldValue = entryAlloca(builder, location, i64, 1, 8);
    Value oldFieldUnknown = entryAlloca(builder, location, i64, 1, 8);
    Value bitInByte = arith::AndIOp::create(
        builder, location, safeDynamicBit,
        llvmConstant(builder, location, i64, uint64_t{7}));
    Block *dynamicJoin = nullptr;
    if ((entry.width & 7) == 0) {
      Block *aligned = new Block;
      Block *unaligned = new Block;
      dynamicJoin = new Block;
      insertBlock(aligned);
      insertBlock(unaligned);
      insertBlock(dynamicJoin);
      Value byteAligned =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                bitInByte,
                                llvmConstant(builder, location, i64, 0))
              .getResult();
      byteAligned =
          arith::AndIOp::create(builder, location, byteAligned, fullyContained);
      cf::CondBranchOp::create(builder, location, byteAligned, aligned,
                               ValueRange{}, unaligned, ValueRange{});

      builder.setInsertionPointToStart(aligned);
      IntegerType alignedType = IntegerType::get(context, entry.width);
      auto commitAlignedPlane = [&](schedule::StatePlane plane,
                                    StringRef stagedName, Value oldField) {
        Operation *oldLoad = loadWindow(plane, alignedType);
        Value old = oldLoad->getResult(0);
        if (plane == stateUnknown)
          detail::setNativeLatchDestination(oldLoad);
        LLVM::StoreOp::create(
            builder, location,
            resizeNativeInteger(builder, location, old, cast<IntegerType>(i64)),
            oldField, 8);
        Value staged64 = loadStaged(stagedName);
        Value staged =
            resizeNativeInteger(builder, location, staged64, alignedType);
        Operation *store =
            storeWindow(plane, arith::SelectOp::create(builder, location,
                                                       active, staged, old));
        if (plane == stateUnknown)
          detail::setNativeLatchDestination(store);
      };
      commitAlignedPlane(stateValue, entry.valueName, oldFieldValue);
      if (!forcedTwoStateEval)
        commitAlignedPlane(stateUnknown, entry.unknownName, oldFieldUnknown);
      else
        LLVM::StoreOp::create(builder, location,
                              llvmConstant(builder, location, i64, 0),
                              oldFieldUnknown, 8);
      cf::BranchOp::create(builder, location, dynamicJoin);
      builder.setInsertionPointToStart(unaligned);
    }
    // Load the exact byte window touched by an unaligned field. The state
    // planes carry an eight-byte guard, so a <=64-bit field can safely use its
    // width+7-bit window at the final root while the dynamic mask preserves
    // adjacent roots sharing those bytes.
    // LLVM stores an odd-width integer using its byte-rounded storage size.
    // The padding bits are not represented by the SSA value and therefore
    // cannot participate in the merge below.  Use an explicitly byte-sized
    // window so an unaligned dynamic field cannot clear the first bit of the
    // adjacent packed element (for example an i39 store for a 32-bit field
    // at bit offset 32 would otherwise overwrite bit 39).
    uint64_t windowWidth = llvm::alignTo(entry.width + 7, uint64_t{8});
    IntegerType windowType = IntegerType::get(context, windowWidth);
    Value windowShift =
        resizeNativeInteger(builder, location, bitInByte, windowType);
    uint64_t fieldMask =
        entry.width == 64 ? UINT64_MAX : (uint64_t{1} << entry.width) - 1;
    Value unshiftedMask =
        llvmConstant(builder, location, windowType, fieldMask);
    Value windowLowClip =
        resizeNativeInteger(builder, location, lowClip, windowType);
    Value windowHighClip =
        resizeNativeInteger(builder, location, highClip, windowType);
    Value destinationMask =
        arith::ShRUIOp::create(builder, location, unshiftedMask, windowLowClip);
    destinationMask = arith::ShLIOp::create(builder, location, destinationMask,
                                            windowHighClip);
    Value shiftedMask =
        arith::ShLIOp::create(builder, location, destinationMask, windowShift);
    Value oldValue = loadWindow(stateValue, windowType)->getResult(0);
    Value oldSelectedValue = arith::AndIOp::create(
        builder, location,
        arith::ShRUIOp::create(builder, location, oldValue, windowShift),
        unshiftedMask);
    oldSelectedValue = arith::ShRUIOp::create(builder, location,
                                              oldSelectedValue, windowHighClip);
    oldSelectedValue = arith::ShLIOp::create(builder, location,
                                             oldSelectedValue, windowLowClip);
    LLVM::StoreOp::create(builder, location,
                          resizeNativeInteger(builder, location,
                                              oldSelectedValue,
                                              cast<IntegerType>(i64)),
                          oldFieldValue, 8);
    Value staged64 = loadStaged(entry.valueName);
    Value stagedValue =
        resizeNativeInteger(builder, location, staged64, windowType);
    stagedValue =
        arith::ShRUIOp::create(builder, location, stagedValue, windowLowClip);
    stagedValue =
        arith::ShLIOp::create(builder, location, stagedValue, windowHighClip);
    stagedValue = arith::ShLIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, stagedValue, destinationMask),
        windowShift);
    Value mergedValue = arith::XOrIOp::create(
        builder, location, oldValue,
        arith::AndIOp::create(
            builder, location,
            arith::XOrIOp::create(builder, location, oldValue, stagedValue),
            shiftedMask));
    storeWindow(stateValue, arith::SelectOp::create(builder, location, active,
                                                    mergedValue, oldValue));
    if (!forcedTwoStateEval) {
      Operation *oldUnknownLoad = loadWindow(stateUnknown, windowType);
      Value oldUnknown = oldUnknownLoad->getResult(0);
      detail::setNativeLatchDestination(oldUnknownLoad);
      Value oldSelectedUnknown = arith::AndIOp::create(
          builder, location,
          arith::ShRUIOp::create(builder, location, oldUnknown, windowShift),
          unshiftedMask);
      oldSelectedUnknown = arith::ShRUIOp::create(
          builder, location, oldSelectedUnknown, windowHighClip);
      oldSelectedUnknown = arith::ShLIOp::create(
          builder, location, oldSelectedUnknown, windowLowClip);
      LLVM::StoreOp::create(builder, location,
                            resizeNativeInteger(builder, location,
                                                oldSelectedUnknown,
                                                cast<IntegerType>(i64)),
                            oldFieldUnknown, 8);
      Value stagedUnknown64 = loadStaged(entry.unknownName);
      Value stagedUnknown =
          resizeNativeInteger(builder, location, stagedUnknown64, windowType);
      stagedUnknown = arith::ShRUIOp::create(builder, location, stagedUnknown,
                                             windowLowClip);
      stagedUnknown = arith::ShLIOp::create(builder, location, stagedUnknown,
                                            windowHighClip);
      stagedUnknown = arith::ShLIOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, stagedUnknown,
                                destinationMask),
          windowShift);
      Value mergedUnknown = arith::XOrIOp::create(
          builder, location, oldUnknown,
          arith::AndIOp::create(builder, location,
                                arith::XOrIOp::create(builder, location,
                                                      oldUnknown,
                                                      stagedUnknown),
                                shiftedMask));
      Operation *store = storeWindow(
          stateUnknown, arith::SelectOp::create(builder, location, active,
                                                mergedUnknown, oldUnknown));
      detail::setNativeLatchDestination(store);
    } else
      LLVM::StoreOp::create(builder, location,
                            llvmConstant(builder, location, i64, 0),
                            oldFieldUnknown, 8);
    if (dynamicJoin) {
      cf::BranchOp::create(builder, location, dynamicJoin);
      builder.setInsertionPointToStart(dynamicJoin);
    }
    if (!entry.queued)
      LLVM::StoreOp::create(builder, location,
                            llvmConstant(builder, location, i32, 0),
                            validAddress, 4);
    Value oldPublishedValue =
        LLVM::LoadOp::create(builder, location, i64, oldFieldValue, 8);
    Value oldPublishedUnknown =
        LLVM::LoadOp::create(builder, location, i64, oldFieldUnknown, 8);
    Value stagedPublishedValue = loadStaged(entry.valueName);
    Value stagedPublishedUnknown = loadStaged(entry.unknownName);
    Value publishedMask = llvmConstant(
        builder, location, i64,
        entry.width == 64 ? UINT64_MAX : (uint64_t{1} << entry.width) - 1);
    Value requestedMask =
        arith::ShRUIOp::create(builder, location, publishedMask, highClip);
    requestedMask =
        arith::ShLIOp::create(builder, location, requestedMask, lowClip);
    requestedMask = arith::SelectOp::create(builder, location, active,
                                            requestedMask, zero64);
    auto mergePublished = [&](Value oldValue, Value stagedValue) {
      Value requested =
          arith::AndIOp::create(builder, location, stagedValue, requestedMask);
      return arith::OrIOp::create(
          builder, location, requested,
          arith::AndIOp::create(
              builder, location, oldValue,
              arith::XOrIOp::create(
                  builder, location, requestedMask,
                  llvmConstant(builder, location, i64, UINT64_MAX))));
    };
    Value newPublishedValue = arith::SelectOp::create(
        builder, location, active,
        mergePublished(oldPublishedValue, stagedPublishedValue),
        oldPublishedValue);
    Value newPublishedUnknown = arith::SelectOp::create(
        builder, location, active,
        mergePublished(oldPublishedUnknown, stagedPublishedUnknown),
        oldPublishedUnknown);
    uint64_t publishedMaskBits =
        entry.width == 64 ? UINT64_MAX : (uint64_t{1} << entry.width) - 1;
    auto invertPublished = [&](Value value) {
      Value allOnes = llvmConstant(builder, location, i64, UINT64_MAX);
      return arith::XOrIOp::create(builder, location, value, allOnes)
          .getResult();
    };
    Value widthMask = llvmConstant(builder, location, i64, publishedMaskBits);
    Value valueChanged = arith::XOrIOp::create(
        builder, location, oldPublishedValue, newPublishedValue);
    Value unknownChanged = arith::XOrIOp::create(
        builder, location, oldPublishedUnknown, newPublishedUnknown);
    Value rawChanged =
        arith::OrIOp::create(builder, location, valueChanged, unknownChanged);
    Value changed =
        arith::AndIOp::create(builder, location, rawChanged, widthMask);
    const talos_rt_static_nba_root &dynamicRoot = nbaRoots[entry.rootIndex];
    auto dynamicFanout = fanoutIndicesOf(dynamicRoot.static_state);
    if (entry.queued && !dynamicFanout.empty() &&
        (native::has<native::ReadableEvalState>(module) ||
         schedule::has<schedule::Field::EvalRuntimeCalendar>(module))) {
      // The record is committed. An unchanged four-state field cannot wake
      // a reader (9.4.2), even when the record's target is dynamic. Preserve
      // every wake collected by earlier records in the same NBA barrier.
      Block *publish = new Block;
      insertBlock(publish);
      Value anyChanged = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, changed, zero64);
      cf::CondBranchOp::create(builder, location, anyChanged, publish,
                               ValueRange{}, nextDynamic, ValueRange{});
      builder.setInsertionPointToStart(publish);
    }
    struct FourStateEdges {
      Value oldOne, newOne, posedge, negedge;
    };
    auto computeFourState = [&](bool needEdges) -> FourStateEdges {
      FourStateEdges result;
      Value invOldUnknown = invertPublished(oldPublishedUnknown);
      Value oldKnown =
          arith::AndIOp::create(builder, location, invOldUnknown, widthMask);
      Value invNewUnknown = invertPublished(newPublishedUnknown);
      Value newKnown =
          arith::AndIOp::create(builder, location, invNewUnknown, widthMask);
      result.oldOne =
          arith::AndIOp::create(builder, location, oldKnown, oldPublishedValue);
      result.newOne =
          arith::AndIOp::create(builder, location, newKnown, newPublishedValue);
      if (needEdges) {
        Value invOldValue = invertPublished(oldPublishedValue);
        Value oldZero =
            arith::AndIOp::create(builder, location, oldKnown, invOldValue);
        Value invNewValue = invertPublished(newPublishedValue);
        Value newZero =
            arith::AndIOp::create(builder, location, newKnown, invNewValue);
        Value invNewZero = invertPublished(newZero);
        Value fromZero =
            arith::AndIOp::create(builder, location, oldZero, invNewZero);
        Value fromUnknownToOne = arith::AndIOp::create(
            builder, location, oldPublishedUnknown, result.newOne);
        Value posedgeRaw =
            arith::OrIOp::create(builder, location, fromZero, fromUnknownToOne);
        result.posedge =
            arith::AndIOp::create(builder, location, posedgeRaw, widthMask);
        Value invNewOne = invertPublished(result.newOne);
        Value fromOne =
            arith::AndIOp::create(builder, location, result.oldOne, invNewOne);
        Value fromUnknownToZero = arith::AndIOp::create(
            builder, location, oldPublishedUnknown, newZero);
        Value negedgeRaw =
            arith::OrIOp::create(builder, location, fromOne, fromUnknownToZero);
        result.negedge =
            arith::AndIOp::create(builder, location, negedgeRaw, widthMask);
      }
      return result;
    };
    // A fixed NBA record and its wait ranges have compile-time coordinates.
    // Combine all destinations with the same predicate and bitmap word. This
    // keeps FIFO replay and the per-record old/new edge, without generating
    // dynamic overlap arithmetic or a separate update per subscriber.
    bool fixedFanout = entry.queued && offset && *offset <= rootWidth &&
                       entry.width <= rootWidth - *offset;
    if (fixedFanout) {
      using WakeKey = std::tuple<uint32_t, uint64_t, unsigned, uint32_t>;
      llvm::MapVector<WakeKey, uint64_t> wakes;
      bool needsToBits = false;
      bool needsEdges = false;
      for (unsigned fanoutIndex : dynamicFanout) {
        const auto &fanout = fanoutEntries[fanoutIndex];
        uint64_t low = std::max<uint64_t>(*offset, fanout.low_bit);
        uint64_t end = std::min<uint64_t>(
            *offset + entry.width, uint64_t{fanout.low_bit} + fanout.bit_width);
        if (low >= end)
          continue;
        uint64_t mask = (UINT64_MAX >> (64 - (end - low))) << (low - *offset);
        bool direct = fanoutRoute(fanout) == TALOS_RT_FANOUT_DIRECT &&
                      fanout.merged_bit < directActivationWordCount * 64;
        uint32_t bit = direct ? fanout.merged_bit : fanout.compute_node;
        if (bit / 64 >=
                (direct ? directActivationWordCount : activationWordCount) ||
            !(direct ? directNodes : nodes))
          return module.emitError(
              "fixed NBA fanout has no generated activation target");
        if (fanout.edge == TALOS_RT_WAIT_CHANGE_TO_BITS)
          needsToBits = true;
        else if (fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE ||
                 fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE ||
                 fanout.edge == TALOS_RT_WAIT_EDGE_BOTH)
          needsEdges = true;
        wakes[{fanout.edge, mask, direct, bit / 64}] |= uint64_t{1}
                                                        << (bit % 64);
      }
      auto storeAdditions =
          [&](const llvm::MapVector<std::pair<unsigned, uint32_t>, Value>
                  &additions) {
            for (const auto &addition : additions) {
              auto [direct, word] = addition.first;
              Value address =
                  byteGEP(builder, location, direct ? directNodes : nodes,
                          uint64_t{word} * sizeof(uint64_t));
              Value prior =
                  LLVM::LoadOp::create(builder, location, i64, address, 8);
              Value updated = arith::OrIOp::create(builder, location, prior,
                                                   addition.second);
              LLVM::StoreOp::create(builder, location, updated, address, 8);
            }
          };
      // When every watched bit is known two-state before and after commit,
      // CHANGE_TO_BITS agrees with CHANGE and both collapse to one value mask.
      if (needsToBits && !needsEdges) {
        Block *fastBlock = new Block;
        Block *slowBlock = new Block;
        Block *doneBlock = new Block;
        insertBlock(fastBlock);
        insertBlock(slowBlock);
        insertBlock(doneBlock);
        Value anyUnknownRaw = arith::OrIOp::create(
            builder, location, oldPublishedUnknown, newPublishedUnknown);
        Value anyUnknown =
            arith::AndIOp::create(builder, location, anyUnknownRaw, widthMask);
        Value knownTwoState = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, anyUnknown, zero64);
        cf::CondBranchOp::create(builder, location, knownTwoState, fastBlock,
                                 ValueRange{}, slowBlock, ValueRange{});

        builder.setInsertionPointToStart(fastBlock);
        llvm::MapVector<std::tuple<unsigned, uint32_t, uint64_t>, uint64_t>
            mergedMasks;
        for (const auto &wake : wakes) {
          auto [edge, mask, direct, word] = wake.first;
          (void)edge;
          mergedMasks[{direct, word, wake.second}] |= mask;
        }
        llvm::MapVector<std::pair<unsigned, uint32_t>, Value> fastAdditions;
        for (const auto &entryMask : mergedMasks) {
          auto [direct, word, wakeBits] = entryMask.first;
          Value maskVal =
              llvmConstant(builder, location, i64, entryMask.second);
          Value tested =
              arith::AndIOp::create(builder, location, valueChanged, maskVal);
          Value triggered = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne, tested, zero64);
          Value wakeVal = llvmConstant(builder, location, i64, wakeBits);
          Value add = arith::SelectOp::create(builder, location, triggered,
                                              wakeVal, zero64);
          auto &pending = fastAdditions[{direct, word}];
          pending =
              pending
                  ? Value(arith::OrIOp::create(builder, location, pending, add))
                  : add;
        }
        storeAdditions(fastAdditions);
        cf::BranchOp::create(builder, location, doneBlock);

        builder.setInsertionPointToStart(slowBlock);
        FourStateEdges fs = computeFourState(/*needEdges=*/false);
        Value toBitsChanged =
            arith::XOrIOp::create(builder, location, fs.oldOne, fs.newOne);
        llvm::MapVector<std::tuple<unsigned, uint32_t, uint64_t>, Value>
            slowTests;
        for (const auto &wake : wakes) {
          auto [edge, mask, direct, word] = wake.first;
          Value bits =
              edge == TALOS_RT_WAIT_CHANGE_TO_BITS ? toBitsChanged : changed;
          Value maskVal = llvmConstant(builder, location, i64, mask);
          Value tested =
              arith::AndIOp::create(builder, location, bits, maskVal);
          auto &combined = slowTests[{direct, word, wake.second}];
          combined = combined ? Value(arith::OrIOp::create(builder, location,
                                                           combined, tested))
                              : tested;
        }
        llvm::MapVector<std::pair<unsigned, uint32_t>, Value> slowAdditions;
        for (const auto &entryTest : slowTests) {
          auto [direct, word, wakeBits] = entryTest.first;
          Value triggered =
              arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                    entryTest.second, zero64);
          Value wakeVal = llvmConstant(builder, location, i64, wakeBits);
          Value add = arith::SelectOp::create(builder, location, triggered,
                                              wakeVal, zero64);
          auto &pending = slowAdditions[{direct, word}];
          pending =
              pending
                  ? Value(arith::OrIOp::create(builder, location, pending, add))
                  : add;
        }
        storeAdditions(slowAdditions);
        cf::BranchOp::create(builder, location, doneBlock);

        builder.setInsertionPointToStart(doneBlock);
      } else {
        FourStateEdges fs;
        if (needsToBits || needsEdges)
          fs = computeFourState(needsEdges);
        Value toBitsChanged;
        if (needsToBits)
          toBitsChanged =
              arith::XOrIOp::create(builder, location, fs.oldOne, fs.newOne);
        llvm::MapVector<std::pair<unsigned, uint32_t>, Value> additions;
        for (const auto &wake : wakes) {
          auto [edge, mask, direct, word] = wake.first;
          Value bits = changed;
          if (edge == TALOS_RT_WAIT_CHANGE_TO_BITS)
            bits = toBitsChanged;
          else if (edge == TALOS_RT_WAIT_EDGE_POSEDGE)
            bits = fs.posedge;
          else if (edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
            bits = fs.negedge;
          else if (edge == TALOS_RT_WAIT_EDGE_BOTH)
            bits =
                arith::OrIOp::create(builder, location, fs.posedge, fs.negedge);
          Value maskVal = llvmConstant(builder, location, i64, mask);
          Value tested =
              arith::AndIOp::create(builder, location, bits, maskVal);
          Value triggered = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne, tested, zero64);
          Value wakeVal = llvmConstant(builder, location, i64, wake.second);
          Value add = arith::SelectOp::create(builder, location, triggered,
                                              wakeVal, zero64);
          auto &pending = additions[{direct, word}];
          pending =
              pending
                  ? Value(arith::OrIOp::create(builder, location, pending, add))
                  : add;
        }
        storeAdditions(additions);
      }
    } else {
      FourStateEdges fs = computeFourState(/*needEdges=*/true);
      Value oldOne = fs.oldOne;
      Value newOne = fs.newOne;
      Value posedge = fs.posedge;
      Value negedge = fs.negedge;
      Value publishedStart =
          arith::AddIOp::create(builder, location, safeDynamicBit, highClip);
      Value publishedWidth = arith::SubIOp::create(
          builder, location,
          arith::SubIOp::create(
              builder, location,
              llvmConstant(builder, location, i64, entry.width), lowClip),
          highClip);
      for (uint32_t fanoutIndex : dynamicFanout) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanout.bit_width == 0)
          continue;
        Value writeHigh = arith::AddIOp::create(builder, location,
                                                publishedStart, publishedWidth);
        Value fanoutLow = llvmConstant(builder, location, i64, fanout.low_bit);
        Value fanoutHigh = llvmConstant(builder, location, i64,
                                        fanout.low_bit + fanout.bit_width);
        Value dynamicAbove =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::uge,
                                  publishedStart, fanoutLow);
        Value overlapLow = arith::SelectOp::create(
            builder, location, dynamicAbove, publishedStart, fanoutLow);
        Value dynamicBelow =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                                  writeHigh, fanoutHigh);
        Value overlapHigh = arith::SelectOp::create(
            builder, location, dynamicBelow, writeHigh, fanoutHigh);
        Value overlaps =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                  overlapLow, overlapHigh);
        Value localLow = arith::SubIOp::create(builder, location, overlapLow,
                                               publishedStart);
        Value overlapWidth =
            arith::SubIOp::create(builder, location, overlapHigh, overlapLow);
        Value safeLocalLow =
            arith::SelectOp::create(builder, location, overlaps, localLow,
                                    llvmConstant(builder, location, i64, 0));
        Value safeOverlapWidth =
            arith::SelectOp::create(builder, location, overlaps, overlapWidth,
                                    llvmConstant(builder, location, i64, 1));
        Value observed = changed;
        switch (fanout.edge) {
        case TALOS_RT_WAIT_CHANGE_TO_BITS:
          observed = arith::XOrIOp::create(builder, location, oldOne, newOne);
          break;
        case TALOS_RT_WAIT_EDGE_POSEDGE:
          observed = posedge;
          break;
        case TALOS_RT_WAIT_EDGE_NEGEDGE:
          observed = negedge;
          break;
        case TALOS_RT_WAIT_EDGE_BOTH:
          observed = arith::OrIOp::create(builder, location, posedge, negedge);
          break;
        default:
          break;
        }
        // Edge masks above use the source-language field coordinates.  Remove
        // the invalid low prefix so bit zero now names `publishedStart`, which
        // is the coordinate used by the fanout overlap below.
        observed = arith::ShRUIOp::create(builder, location, observed, lowClip);
        Value selectedObserved =
            arith::ShRUIOp::create(builder, location, observed, safeLocalLow);
        Value maskShift = arith::SubIOp::create(
            builder, location, llvmConstant(builder, location, i64, 64),
            safeOverlapWidth);
        Value overlapMask = arith::ShRUIOp::create(
            builder, location, llvmConstant(builder, location, i64, UINT64_MAX),
            maskShift);
        Value observedOverlap = arith::AndIOp::create(
            builder, location, selectedObserved, overlapMask);
        Value anyObserved = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, observedOverlap,
            llvmConstant(builder, location, i64, 0));
        Value triggered =
            arith::AndIOp::create(builder, location, overlaps, anyObserved);
        bool direct = fanoutRoute(fanout) == TALOS_RT_FANOUT_DIRECT &&
                      fanout.merged_bit < directActivationWordCount * 64 &&
                      directActivationWordCount != 0;
        Value activation = direct ? directNodes : nodes;
        uint32_t activationBit =
            direct ? fanout.merged_bit : fanout.compute_node;
        uint32_t activationWords =
            direct ? directActivationWordCount : activationWordCount;
        if (!activation || activationBit >= activationWords * 64)
          return module.emitError(
              "dynamic NBA fanout has no generated activation target");
        Value activationAddress =
            byteGEP(builder, location, activation,
                    uint64_t{activationBit / 64} * sizeof(uint64_t));
        Value priorActivation =
            LLVM::LoadOp::create(builder, location, i64, activationAddress, 8);
        Value activationMask = llvmConstant(
            builder, location, i64, uint64_t{1} << (activationBit % 64));
        Value selectedActivation = arith::SelectOp::create(
            builder, location, triggered, activationMask,
            llvmConstant(builder, location, i64, 0));
        LLVM::StoreOp::create(builder, location,
                              arith::OrIOp::create(builder, location,
                                                   priorActivation,
                                                   selectedActivation),
                              activationAddress, 8);
      }
    }
    cf::BranchOp::create(builder, location, nextDynamic);
    if (entry.queued)
      builder.restoreInsertionPoint(legacyIP);
    else
      builder.setInsertionPointToStart(nextDynamic);
  }
  if (orderedDrain)
    simplifyOrderedNBAQueueDrain();
  // Every fixed slot was consumed above, and the commit runs no actor before
  // this store, so no slot is restaged before the coordinator's next
  // quiescence test (applying the whole batch first is an order IEEE
  // 1800-2023 4.4.2.2 and 4.5 permit). An early error return keeps the
  // summary set, which is conservative.
  if (hasDynamicNBASlots) {
    Value notPending = llvmConstant(builder, location, i32, 0);
    LLVM::StoreOp::create(builder, location, notPending,
                          LLVM::AddressOfOp::create(builder, location, pointer,
                                                    evalDynamicNBAPendingName),
                          4);
  }
  return success();
}

Block *NativeEvalPlanBuilder::nextWordAfter(uint32_t current) {
  for (uint32_t word = current + 1; word != nbaDirtyWordCount; ++word)
    if (wordBlocks[word])
      return wordBlocks[word];
  return genericNBACommit;
}

uint64_t NativeEvalPlanBuilder::scalarMask(uint64_t width) {
  return width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
}

Value NativeEvalPlanBuilder::loadRoot(schedule::StatePlane plane,
                                      uint64_t offset, uint64_t width) {
  uint64_t firstByte = offset / 8;
  uint64_t shift = offset % 8;
  if (shift == 0 && width < 8) {
    Value exact = schedule::NativeStateLoadOp::create(
                      builder, location, builder.getI8Type(), plane, Value{},
                      firstByte, 1)
                      ->getResult(0);
    exact = arith::AndIOp::create(builder, location, exact,
                                  llvmConstant(builder, location,
                                               builder.getI8Type(),
                                               scalarMask(width)));
    return LLVM::ZExtOp::create(builder, location, i64, exact).getResult();
  }
  if (shift == 0 && (width == 8 || width == 16 || width == 32 || width == 64)) {
    IntegerType rootType = IntegerType::get(context, width);
    Value exact = schedule::NativeStateLoadOp::create(
                      builder, location, rootType, plane, Value{}, firstByte, 1)
                      ->getResult(0);
    return width == 64 ? exact
                       : LLVM::ZExtOp::create(builder, location, i64, exact)
                             .getResult();
  }
  Value low = schedule::NativeStateLoadOp::create(builder, location, i64, plane,
                                                  Value{}, firstByte, 1)
                  ->getResult(0);
  Value value = low;
  if (shift != 0)
    value = arith::ShRUIOp::create(builder, location, value,
                                   llvmConstant(builder, location, i64, shift));
  if (width > 64 - shift) {
    Value high = schedule::NativeStateLoadOp::create(builder, location,
                                                     builder.getI8Type(), plane,
                                                     Value{}, firstByte + 8, 1)
                     ->getResult(0);
    high = LLVM::ZExtOp::create(builder, location, i64, high);
    high =
        arith::ShLIOp::create(builder, location, high,
                              llvmConstant(builder, location, i64, 64 - shift));
    value = arith::OrIOp::create(builder, location, value, high);
  }
  return arith::AndIOp::create(
             builder, location, value,
             llvmConstant(builder, location, i64, scalarMask(width)))
      .getResult();
}

void NativeEvalPlanBuilder::storeRoot(schedule::StatePlane plane,
                                      uint64_t offset, uint64_t width,
                                      Value value) {
  uint64_t firstByte = offset / 8;
  uint64_t shift = offset % 8;
  if (shift == 0 && width < 8) {
    Value exact =
        LLVM::TruncOp::create(builder, location, builder.getI8Type(), value);
    schedule::NativeStateStoreOp::create(builder, location, exact, plane,
                                         Value{}, firstByte, 1);
    return;
  }
  if (shift == 0 && (width == 8 || width == 16 || width == 32 || width == 64)) {
    IntegerType rootType = IntegerType::get(context, width);
    Value exact =
        width == 64 ? value
                    : LLVM::TruncOp::create(builder, location, rootType, value)
                          .getResult();
    schedule::NativeStateStoreOp::create(builder, location, exact, plane,
                                         Value{}, firstByte, 1);
    return;
  }
  Value oldLow = schedule::NativeStateLoadOp::create(
                     builder, location, i64, plane, Value{}, firstByte, 1)
                     ->getResult(0);
  uint64_t lowMask = scalarMask(width) << shift;
  Value cleared =
      arith::AndIOp::create(builder, location, oldLow,
                            llvmConstant(builder, location, i64, ~lowMask));
  Value positioned = value;
  if (shift != 0)
    positioned =
        arith::ShLIOp::create(builder, location, positioned,
                              llvmConstant(builder, location, i64, shift));
  positioned =
      arith::AndIOp::create(builder, location, positioned,
                            llvmConstant(builder, location, i64, lowMask));
  schedule::NativeStateStoreOp::create(
      builder, location,
      arith::OrIOp::create(builder, location, cleared, positioned), plane,
      Value{}, firstByte, 1);
  if (width <= 64 - shift)
    return;
  uint64_t highWidth = width - (64 - shift);
  uint8_t highMask = static_cast<uint8_t>((uint16_t{1} << highWidth) - 1);
  Value oldHigh = schedule::NativeStateLoadOp::create(
                      builder, location, builder.getI8Type(), plane, Value{},
                      firstByte + 8, 1)
                      ->getResult(0);
  Value highValue =
      arith::ShRUIOp::create(builder, location, value,
                             llvmConstant(builder, location, i64, 64 - shift));
  highValue =
      LLVM::TruncOp::create(builder, location, builder.getI8Type(), highValue);
  Value newHigh = arith::OrIOp::create(
      builder, location,
      arith::AndIOp::create(builder, location, oldHigh,
                            llvmConstant(builder, location, builder.getI8Type(),
                                         static_cast<uint8_t>(~highMask))),
      arith::AndIOp::create(
          builder, location, highValue,
          llvmConstant(builder, location, builder.getI8Type(), highMask)));
  schedule::NativeStateStoreOp::create(builder, location, newHigh, plane,
                                       Value{}, firstByte + 8, 1);
}

void NativeEvalPlanBuilder::prepareScalarNBACommit() {
  for (const auto &roots : scalarRootsByWord)
    scalarCount += roots.size();
  scalarEntry = builder.getInsertionBlock();
  for (Block &block : nbaCommit.getBody())
    beforeScalar.insert(&block);

  wordBlocks = SmallVector<Block *>(nbaDirtyWordCount);
  for (uint32_t word = 0; word != nbaDirtyWordCount; ++word)
    if (!scalarRootsByWord[word].empty()) {
      wordBlocks[word] = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                             wordBlocks[word]);
    }
  Block *firstWord = genericNBACommit;
  for (Block *block : wordBlocks)
    if (block) {
      firstWord = block;
      break;
    }
  cf::BranchOp::create(builder, location, firstWord);
}

void NativeEvalPlanBuilder::emitScalarNBACommitWords() {
  const bool clearTwoStateSummary = native::has<native::TwoState>(module);
  for (uint32_t word = 0; word != nbaDirtyWordCount; ++word) {
    if (!wordBlocks[word])
      continue;
    builder.setInsertionPointToStart(wordBlocks[word]);
    Value dirty =
        loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
    Value wordEmpty =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              dirty, llvmConstant(builder, location, i64, 0));
    Block *next = nextWordAfter(word);
    Block *afterWord = next;
    if (clearTwoStateSummary) {
      afterWord = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(next), afterWord);
    }
    Block *firstRoot = new Block;
    nbaCommit.getBody().getBlocks().insert(Region::iterator(afterWord),
                                           firstRoot);
    cf::CondBranchOp::create(builder, location, wordEmpty, next, ValueRange{},
                             firstRoot, ValueRange{});

    Block *rootBlock = firstRoot;
    Block *afterGroup = afterWord;
    // Keep dense roots in source order, but skip clean clusters with one
    // mask test instead of visiting every root in a nonempty 64-bit word.
    constexpr unsigned rootsPerGroup = 8;

    for (auto [position, rootIndex] :
         llvm::enumerate(scalarRootsByWord[word])) {
      if (scalarRootsByWord[word].size() > rootsPerGroup &&
          position % rootsPerGroup == 0) {
        size_t groupEnd =
            std::min(position + rootsPerGroup, scalarRootsByWord[word].size());
        afterGroup =
            groupEnd == scalarRootsByWord[word].size() ? afterWord : new Block;
        if (afterGroup != afterWord)
          nbaCommit.getBody().getBlocks().insert(Region::iterator(afterWord),
                                                 afterGroup);
        Block *firstInGroup = new Block;
        nbaCommit.getBody().getBlocks().insert(Region::iterator(afterGroup),
                                               firstInGroup);
        uint64_t groupMask = 0;
        for (size_t index = position; index != groupEnd; ++index)
          groupMask |= uint64_t{1} << (scalarRootsByWord[word][index] % 64);
        builder.setInsertionPointToStart(rootBlock);
        Value groupEmpty = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            arith::AndIOp::create(
                builder, location, dirty,
                llvmConstant(builder, location, i64, groupMask)),
            llvmConstant(builder, location, i64, 0));
        cf::CondBranchOp::create(builder, location, groupEmpty, afterGroup,
                                 ValueRange{}, firstInGroup, ValueRange{});
        rootBlock = firstInGroup;
      }
      const talos_rt_static_nba_root &root = nbaRoots[rootIndex];
      uint64_t offset = staticNBAPlan.generatedOffsets[rootIndex];
      uint32_t fixedCommitRegion =
          staticNBAPlan.generatedCommitRegions[rootIndex];
      bool fixedRegionStage = fixedCommitRegion != UINT32_MAX;
      bool fullRootStage =
          rootIndex < staticNBAPlan.generatedFullRootStages.size() &&
          staticNBAPlan.generatedFullRootStages[rootIndex];
      uint64_t fixedWriteMask =
          rootIndex < staticNBAPlan.generatedFixedWriteMasks.size()
              ? staticNBAPlan.generatedFixedWriteMasks[rootIndex]
              : 0;
      StringRef accumulator = staticNBAPlan.generatedAccumulators[rootIndex];
      Block *afterRoot = position + 1 == scalarRootsByWord[word].size() ||
                                 (position + 1) % rootsPerGroup == 0
                             ? afterGroup
                             : new Block;
      if (afterRoot != afterGroup)
        nbaCommit.getBody().getBlocks().insert(Region::iterator(afterGroup),
                                               afterRoot);
      Block *commitRoot = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(afterRoot),
                                             commitRoot);
      builder.setInsertionPointToStart(rootBlock);
      // Extract the one-bit predicate directly. On x86 this gives instruction
      // selection a `bt`/shift-immediate shape for upper-half roots instead of
      // materializing a 64-bit mask in a register at every barrier.
      Value selected = arith::TruncIOp::create(
          builder, location, builder.getI1Type(),
          arith::ShRUIOp::create(
              builder, location, dirty,
              llvmConstant(builder, location, i64, rootIndex % 64)));
      Value accumulatorBase = schedule::NativeNBAAccumulatorAddressOp::create(
          builder, location, accumulator);
      Value regionMatches;
      if (fixedRegionStage) {
        regionMatches = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            nbaCommitEntry->getArgument(2),
            llvmConstant(builder, location, i32, fixedCommitRegion));
      } else {
        Value valid = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::Valid, 0, 4);
        Value region = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::ExecRegion, 0,
            4);
        regionMatches = arith::AndIOp::create(
            builder, location,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  valid,
                                  llvmConstant(builder, location, i32, 0)),
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  region, nbaCommitEntry->getArgument(2)));
      }
      Value validRoot =
          arith::AndIOp::create(builder, location, selected, regionMatches);
      auto dispatch =
          cf::CondBranchOp::create(builder, location, validRoot, commitRoot,
                                   ValueRange{}, afterRoot, ValueRange{});
      publicationActions.push_back({rootIndex, dispatch, afterRoot, true});

      builder.setInsertionPointToStart(commitRoot);
      // Consume only the roots this barrier commits. A runtime-executed actor
      // stages its NBA in the canonical accumulator (IEEE 1800-2023 4.9.4,
      // 10.4.2); that root, or any other root sharing the word, keeps its bit
      // for the canonical index owner instead of losing its update.
      {
        Value current = loadNBAIndex(builder, location,
                                     schedule::NBAIndex::DirtyRoots, word);
        storeNBAIndex(builder, location,
                      arith::AndIOp::create(
                          builder, location, current,
                          llvmConstant(builder, location, i64,
                                       ~(uint64_t{1} << (rootIndex % 64)))),
                      schedule::NBAIndex::DirtyRoots, word);
      }
      Value stagedValue = schedule::NativeNBAAccumulatorLoadOp::create(
          builder, location, i64, accumulatorBase, NBAField::Value, 0, 8);
      Value stagedUnknown;
      if (forcedTwoStateEval) {
        stagedUnknown = llvmConstant(builder, location, i64, 0);
      } else {
        // The two-state commit variants read this staged X/Z data, which an
        // earlier four-state slot may have left, as zero.
        stagedUnknown = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i64, accumulatorBase, NBAField::Unknown, 0, 8);
      }
      Value writeMask;
      if (fixedWriteMask != 0) {
        writeMask = llvmConstant(builder, location, i64, fixedWriteMask);
      } else {
        // The NBA prefix consumes the captured mask even after claiming its
        // dirty word (LRM 4.9.4/10.4.2); it is not a test for a new stage.
        auto capturedMask = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i64, accumulatorBase, NBAField::WriteMask, 0, 8);
        capturedMask.setAtCommit(true);
        writeMask = arith::AndIOp::create(
            builder, location, capturedMask,
            llvmConstant(builder, location, i64, scalarMask(root.bit_width)));
      }
      Value oldValue = loadRoot(stateValue, offset, root.bit_width);
      Value oldUnknown = forcedTwoStateEval
                             ? llvmConstant(builder, location, i64, 0)
                             : loadRoot(stateUnknown, offset, root.bit_width);
      Value inverseMask = arith::XOrIOp::create(
          builder, location, writeMask,
          llvmConstant(builder, location, i64, UINT64_MAX));
      Value newValue = arith::OrIOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, oldValue, inverseMask),
          arith::AndIOp::create(builder, location, stagedValue, writeMask));
      Value newUnknown =
          forcedTwoStateEval
              ? llvmConstant(builder, location, i64, 0)
              : arith::OrIOp::create(
                    builder, location,
                    arith::AndIOp::create(builder, location, oldUnknown,
                                          inverseMask),
                    arith::AndIOp::create(builder, location, stagedUnknown,
                                          writeMask))
                    .getResult();
      storeRoot(stateValue, offset, root.bit_width, newValue);
      if (!forcedTwoStateEval)
        storeRoot(stateUnknown, offset, root.bit_width, newUnknown);
      if (!staticNBAPlan.generatedCompactStages[rootIndex] ||
          (fixedWriteMask == 0 && !fullRootStage)) {
        schedule::NativeNBAAccumulatorStoreOp::create(
            builder, location, llvmConstant(builder, location, i64, 0),
            accumulatorBase, NBAField::WriteMask, 0, 8);
        schedule::NativeNBAAccumulatorStoreOp::create(
            builder, location, llvmConstant(builder, location, i32, 0),
            accumulatorBase, NBAField::Valid, 0, 4);
      }
      Value changed = arith::OrIOp::create(
          builder, location,
          arith::XOrIOp::create(builder, location, oldValue, newValue),
          arith::XOrIOp::create(builder, location, oldUnknown, newUnknown));
      // A change watcher also wakes on a bit that changed and changed back
      // within this barrier. Only change triggers read `changed`; a tracked
      // root has no edge watcher.
      if (rootIndex < staticNBAPlan.trackTransients.size() &&
          staticNBAPlan.trackTransients[rootIndex]) {
        changed = arith::OrIOp::create(
            builder, location, changed,
            arith::AndIOp::create(builder, location,
                                  schedule::NativeNBAAccumulatorLoadOp::create(
                                      builder, location, i64, accumulatorBase,
                                      NBAField::Transient, 0, 8),
                                  llvmConstant(builder, location, i64,
                                               scalarMask(root.bit_width))));
        schedule::NativeNBAAccumulatorStoreOp::create(
            builder, location, llvmConstant(builder, location, i64, 0),
            accumulatorBase, NBAField::Transient, 0, 8);
      }
      struct TriggerGroup {
        uint32_t edge;
        uint64_t mask;
        SmallVector<uint64_t> nodes;
        SmallVector<uint64_t> direct;
      };
      SmallVector<TriggerGroup> groups;
      for (uint32_t fanoutIndex : fanoutIndicesOf(root.static_state)) {
        const talos_rt_static_fanout_entry &entry = fanoutEntries[fanoutIndex];
        if (entry.low_bit >= root.bit_width)
          continue;
        uint64_t high =
            std::min<uint64_t>(root.bit_width, entry.low_bit + entry.bit_width);
        if (entry.low_bit >= high)
          continue;
        uint64_t mask = scalarMask(high - entry.low_bit) << entry.low_bit;
        auto group = llvm::find_if(groups, [&](const TriggerGroup &candidate) {
          return candidate.edge == entry.edge && candidate.mask == mask;
        });
        if (group == groups.end()) {
          groups.push_back(
              {entry.edge, mask, SmallVector<uint64_t>(activationWordCount, 0),
               SmallVector<uint64_t>(directActivationWordCount, 0)});
          group = std::prev(groups.end());
        }
        if (fanoutRoute(entry) == TALOS_RT_FANOUT_DIRECT &&
            entry.merged_bit < directActivationWordCount * 64 &&
            directActivationWordCount != 0)
          group->direct[entry.merged_bit / 64] |= uint64_t{1}
                                                  << (entry.merged_bit % 64);
        else
          group->nodes[entry.compute_node / 64] |= uint64_t{1}
                                                   << (entry.compute_node % 64);
      }
      if (!groups.empty()) {
        bool hasChangeToBits =
            llvm::any_of(groups, [](const TriggerGroup &group) {
              return group.edge == TALOS_RT_WAIT_CHANGE_TO_BITS;
            });
        bool needsEdges = !hasChangeToBits ||
                          llvm::any_of(groups, [](const TriggerGroup &group) {
                            return group.edge == TALOS_RT_WAIT_EDGE_POSEDGE ||
                                   group.edge == TALOS_RT_WAIT_EDGE_NEGEDGE ||
                                   group.edge == TALOS_RT_WAIT_EDGE_BOTH;
                          });
        Value widthMask =
            llvmConstant(builder, location, i64, scalarMask(root.bit_width));
        auto invert = [&](Value value) {
          Value allOnes = llvmConstant(builder, location, i64, UINT64_MAX);
          return arith::XOrIOp::create(builder, location, value, allOnes)
              .getResult();
        };
        Value oldKnownMask = invert(oldUnknown);
        Value oldKnown =
            arith::AndIOp::create(builder, location, oldKnownMask, widthMask);
        Value newKnownMask = invert(newUnknown);
        Value newKnown =
            arith::AndIOp::create(builder, location, newKnownMask, widthMask);
        Value oldOne =
            arith::AndIOp::create(builder, location, oldKnown, oldValue);
        Value newOne =
            arith::AndIOp::create(builder, location, newKnown, newValue);
        Value posedge, negedge;
        if (needsEdges) {
          Value notOldValue = invert(oldValue);
          Value oldZero =
              arith::AndIOp::create(builder, location, oldKnown, notOldValue);
          Value notNewValue = invert(newValue);
          Value newZero =
              arith::AndIOp::create(builder, location, newKnown, notNewValue);
          Value notNewZero = invert(newZero);
          Value fromZero =
              arith::AndIOp::create(builder, location, oldZero, notNewZero);
          Value fromUnknownToOne =
              arith::AndIOp::create(builder, location, oldUnknown, newOne);
          Value posedgeRaw = arith::OrIOp::create(builder, location, fromZero,
                                                  fromUnknownToOne);
          posedge =
              arith::AndIOp::create(builder, location, posedgeRaw, widthMask);
          Value notNewOne = invert(newOne);
          Value fromOne =
              arith::AndIOp::create(builder, location, oldOne, notNewOne);
          Value fromUnknownToZero =
              arith::AndIOp::create(builder, location, oldUnknown, newZero);
          Value negedgeRaw = arith::OrIOp::create(builder, location, fromOne,
                                                  fromUnknownToZero);
          negedge =
              arith::AndIOp::create(builder, location, negedgeRaw, widthMask);
        }
        if (hasChangeToBits) {
          Value zero64 = llvmConstant(builder, location, i64, 0);
          SmallVector<Value> nodeAdditions(activationWordCount);
          SmallVector<Value> directAdditions(directActivationWordCount);
          for (const TriggerGroup &group : groups) {
            Value observed = changed;
            switch (group.edge) {
            case TALOS_RT_WAIT_CHANGE_TO_BITS:
              observed =
                  arith::XOrIOp::create(builder, location, oldOne, newOne);
              break;
            case TALOS_RT_WAIT_EDGE_POSEDGE:
              observed = posedge;
              break;
            case TALOS_RT_WAIT_EDGE_NEGEDGE:
              observed = negedge;
              break;
            case TALOS_RT_WAIT_EDGE_BOTH:
              observed =
                  arith::OrIOp::create(builder, location, posedge, negedge);
              break;
            default:
              break;
            }
            Value maskConstant =
                llvmConstant(builder, location, i64, group.mask);
            Value masked = arith::AndIOp::create(builder, location, observed,
                                                 maskConstant);
            Value triggered = arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::ne, masked, zero64);
            for (auto [activationWord, nodeMask] :
                 llvm::enumerate(group.nodes)) {
              if (nodeMask == 0)
                continue;
              Value maskVal = llvmConstant(builder, location, i64, nodeMask);
              Value selected = arith::SelectOp::create(
                  builder, location, triggered, maskVal, zero64);
              nodeAdditions[activationWord] =
                  nodeAdditions[activationWord]
                      ? Value(arith::OrIOp::create(
                            builder, location, nodeAdditions[activationWord],
                            selected))
                      : selected;
            }
            for (auto [activationWord, directMask] :
                 llvm::enumerate(group.direct)) {
              if (directMask == 0)
                continue;
              Value maskVal = llvmConstant(builder, location, i64, directMask);
              Value selected = arith::SelectOp::create(
                  builder, location, triggered, maskVal, zero64);
              directAdditions[activationWord] =
                  directAdditions[activationWord]
                      ? Value(arith::OrIOp::create(
                            builder, location, directAdditions[activationWord],
                            selected))
                      : selected;
            }
          }
          for (auto [activationWord, addition] :
               llvm::enumerate(nodeAdditions)) {
            if (!addition)
              continue;
            Value address =
                byteGEP(builder, location, activatedNodes,
                        uint64_t{activationWord} * sizeof(uint64_t));
            Value active =
                LLVM::LoadOp::create(builder, location, i64, address, 8);
            Value updated =
                arith::OrIOp::create(builder, location, active, addition);
            LLVM::StoreOp::create(builder, location, updated, address, 8);
          }
          for (auto [activationWord, addition] :
               llvm::enumerate(directAdditions)) {
            if (!addition)
              continue;
            Value address =
                byteGEP(builder, location, activatedDirect,
                        uint64_t{activationWord} * sizeof(uint64_t));
            Value active =
                LLVM::LoadOp::create(builder, location, i64, address, 8);
            Value updated =
                arith::OrIOp::create(builder, location, active, addition);
            LLVM::StoreOp::create(builder, location, updated, address, 8);
          }
        } else {
          for (const TriggerGroup &group : groups) {
            Value observed = changed;
            switch (group.edge) {
            case TALOS_RT_WAIT_EDGE_POSEDGE:
              observed = posedge;
              break;
            case TALOS_RT_WAIT_EDGE_NEGEDGE:
              observed = negedge;
              break;
            case TALOS_RT_WAIT_EDGE_BOTH:
              observed =
                  arith::OrIOp::create(builder, location, posedge, negedge);
              break;
            default:
              break;
            }
            Value maskConstant =
                llvmConstant(builder, location, i64, group.mask);
            Value masked = arith::AndIOp::create(builder, location, observed,
                                                 maskConstant);
            Value zeroCompare = llvmConstant(builder, location, i64, 0);
            Value triggered = arith::CmpIOp::create(builder, location,
                                                    arith::CmpIPredicate::ne,
                                                    masked, zeroCompare);
            for (auto [activationWord, nodeMask] :
                 llvm::enumerate(group.nodes)) {
              if (nodeMask == 0)
                continue;
              Value address =
                  byteGEP(builder, location, activatedNodes,
                          uint64_t{activationWord} * sizeof(uint64_t));
              Value active =
                  LLVM::LoadOp::create(builder, location, i64, address, 8);
              Value maskVal = llvmConstant(builder, location, i64, nodeMask);
              Value zeroSelect = llvmConstant(builder, location, i64, 0);
              Value selected = arith::SelectOp::create(
                  builder, location, triggered, maskVal, zeroSelect);
              Value updated =
                  arith::OrIOp::create(builder, location, active, selected);
              LLVM::StoreOp::create(builder, location, updated, address, 8);
            }
            for (auto [activationWord, directMask] :
                 llvm::enumerate(group.direct)) {
              if (directMask == 0)
                continue;
              Value address =
                  byteGEP(builder, location, activatedDirect,
                          uint64_t{activationWord} * sizeof(uint64_t));
              Value active =
                  LLVM::LoadOp::create(builder, location, i64, address, 8);
              Value maskVal = llvmConstant(builder, location, i64, directMask);
              Value zeroSelect = llvmConstant(builder, location, i64, 0);
              Value selected = arith::SelectOp::create(
                  builder, location, triggered, maskVal, zeroSelect);
              Value updated =
                  arith::OrIOp::create(builder, location, active, selected);
              LLVM::StoreOp::create(builder, location, updated, address, 8);
            }
          }
        }
      }
      cf::BranchOp::create(builder, location, afterRoot);
      rootBlock = afterRoot;
    }
    if (clearTwoStateSummary) {
      // In --two-state builds, NBA staging sets DirtySummary because the body
      // is shared with runtime execution; clear the page bit once all roots in
      // this word have been committed so the scheduler keeps its zero-summary
      // fast path.
      builder.setInsertionPointToStart(afterWord);
      Value remaining =
          loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
      Value clearMask = arith::SelectOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                remaining, llvmConstant(builder, location, i64, 0)),
          llvmConstant(builder, location, i64, ~(uint64_t{1} << (word % 64))),
          llvmConstant(builder, location, i64, UINT64_MAX));
      Value summary = loadNBAIndex(
          builder, location, schedule::NBAIndex::DirtySummary, word / 64);
      storeNBAIndex(builder, location,
                    arith::AndIOp::create(builder, location, summary, clearMask),
                    schedule::NBAIndex::DirtySummary, word / 64);
      cf::BranchOp::create(builder, location, next);
    }
  }
}

void NativeEvalPlanBuilder::emitGenericNBAEpilogue() {
  for (Block &block : nbaCommit.getBody())
    if (!beforeScalar.contains(&block))
      scalarBlocks.push_back(&block);

  builder.setInsertionPointToStart(genericNBACommit);
  // IEEE 1800-2023 4.5, 10.4.2: an NBA update is an update event for every
  // process sensitive to the root (9.4.2). A static fanout waiter without a
  // generated ready bit (Runtime route: a finite initial bootstrap, a
  // Reactive or another runtime-owned actor) is recorded in activatedNodes by
  // the commits above, whose edge tests are exact. Hand those wakes to the
  // runtime, which marks a node ready only while its actor still waits at that
  // continuation. Periodic handoff declines while such a waiter is live, so a
  // woken actor runs in this time slot.
  // Only words holding such a waiter's node can be set; test them inline so
  // a barrier without a runtime-routed wake makes no runtime call.
  SmallVector<uint64_t> runtimeNodeWords(activationWordCount, 0);
  for (const talos_rt_static_nba_root &root : staticNBAPlan.roots)
    for (uint32_t fanoutIndex : fanoutIndicesOf(root.static_state)) {
      const auto &entry = fanoutEntries[fanoutIndex];
      bool direct = fanoutRoute(entry) == TALOS_RT_FANOUT_DIRECT &&
                    entry.merged_bit < directActivationWordCount * 64 &&
                    directActivationWordCount != 0;
      if (!direct && entry.compute_node < activationWordCount * 64)
        runtimeNodeWords[entry.compute_node / 64] |=
            uint64_t{1} << (entry.compute_node % 64);
    }
  if (activatedNodes && llvm::any_of(runtimeNodeWords, [](uint64_t word) {
        return word != 0;
      })) {
    Value any = llvmConstant(builder, location, builder.getI1Type(), 0);
    for (auto [word, mask] : llvm::enumerate(runtimeNodeWords)) {
      if (mask == 0)
        continue;
      Value activated =
          LLVM::LoadOp::create(builder, location, i64,
                               byteGEP(builder, location, activatedNodes,
                                       uint64_t{word} * sizeof(uint64_t)),
                               8);
      any = arith::OrIOp::create(
          builder, location, any,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                activated,
                                llvmConstant(builder, location, i64, 0)));
    }
    Block *activate = new Block;
    Block *activated = new Block;
    auto &blocks = nbaCommit.getBody().getBlocks();
    blocks.insertAfter(Region::iterator(genericNBACommit), activate);
    blocks.insertAfter(Region::iterator(activate), activated);
    cf::CondBranchOp::create(builder, location, any, activate, ValueRange{},
                             activated, ValueRange{});
    builder.setInsertionPointToStart(activate);
    auto call = LLVM::CallOp::create(
        builder, location, TypeRange{},
        getNativeRuntimeCallee(
            context, NativeRuntimeEntry::SchedulerActivateStaticNodes),
        ValueRange{nbaCommitEntry->getArgument(1), activatedNodes,
                   llvmConstant(builder, location, i32, activationWordCount)});
    ::talos::schedule::set<
        ::talos::schedule::Field::EvalRuntimeRoutedPublication>(
        call, UnitAttr::get(context));
    cf::BranchOp::create(builder, location, activated);
    builder.setInsertionPointToStart(activated);
  }
  if (directActivationWordCount != 0 && !clockKernels.empty()) {
    if (directActivationWordCount > runtime::ReadySetLayout::flatWordLimit) {
      // Publish at the same NBA barrier (IEEE 1800-2023 4.5, 4.6, 10.4.2),
      // without expanding a large pending set into a dense SSA index graph.
      schedule::NativeReadyMergeOp::create(
          builder, location, schedule::ReadySet::Ingress, activatedDirect,
          readyLayout.capacity);
    } else {
      Value any = llvmConstant(builder, location, builder.getI1Type(), 0);
      for (uint32_t word = 0; word != directActivationWordCount; ++word) {
        Value activated =
            LLVM::LoadOp::create(builder, location, i64,
                                 byteGEP(builder, location, activatedDirect,
                                         uint64_t{word} * sizeof(uint64_t)),
                                 8);
        Value selected = activated;
        updateEvalReadyWord(builder, location, schedule::ReadySet::Ingress,
                            readyLayout, word, selected);
        any = arith::OrIOp::create(
            builder, location, any,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  selected,
                                  llvmConstant(builder, location, i64, 0)));
      }
      (void)any;
    }
  }
  Block *directDone = new Block;
  nbaCommit.getBody().push_back(directDone);
  cf::BranchOp::create(builder, location, directDone);

  builder.setInsertionPointToStart(directDone);
  LLVM::ReturnOp::create(builder, location,
                         llvmConstant(builder, location, i32, TALOS_RT_OK));
}

void NativeEvalPlanBuilder::emitStaticPublicationAndScalarLoop() {
  NativeNBAStaticPublicationPlan publicationPlan;
  publicationPlan.scalarRoots.assign(nbaDirtyWordCount, 0);
  publicationPlan.hasOrdered = hasOrderedNBA;
  llvm::DenseSet<uint32_t> publicationOwners;
  if (generateScalarCommits && staticNBAPlan.completeSourceWriters &&
      resolved->transaction.sourceGraph == computeGraph &&
      !vpi.requiresPublicationGuards() &&
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    publicationOwners.insert(resolved->transaction.publicationRoots.begin(),
                             resolved->transaction.publicationRoots.end());
  // The static publication clones the commit above, including the
  // comparison of converted ranges. It needs no separate edge history.
  llvm::DenseSet<uint32_t> observedPublicationStates;
  for (const auto &entry : fanoutEntries)
    if (fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
        !talos_rt_is_change_wait(entry.edge))
      observedPublicationStates.insert(entry.static_state);
  auto privatePublication = [&](uint32_t root) {
    uint32_t state = nbaRoots[root].static_state;
    return publicationOwners.contains(root) &&
           !observedPublicationStates.contains(state) &&
           !staticFanoutPlan.runtimeTransitionStates.contains(state);
  };
  for (auto roots : scalarRootsByWord)
    for (uint32_t root : roots)
      if (privatePublication(root) &&
          staticNBAPlan.generatedCommitRegions[root] == TALOS_RT_REGION_NBA)
        publicationPlan.scalarRoots[root / 64] |= uint64_t{1} << (root % 64);
  for (const auto &entry : dynamicEvalNBAs) {
    if (entry.queued)
      continue;
    // Nonqueued entries exist only after every implementation passed the
    // periodic/disjoint-site or whole-root coalescing protocol. Keep that
    // exact order. A canonical accumulator may exist for cold execution of a
    // wide root; its dirty bit is deliberately absent from the scalar mask,
    // so the entry guard rejects that capture form independently of slots.
    if (privatePublication(entry.rootIndex) &&
        !orderedNBARoots.contains(entry.rootIndex) &&
        nbaRoots[entry.rootIndex].bit_width > 64)
      publicationPlan.slotRoots.insert(entry.rootIndex);
    else
      publicationPlan.rejectedSlots.push_back(entry.validName);
  }
  if (native::has<native::DebugTiming>(module)) {
    uint64_t scalar = 0;
    for (uint64_t mask : publicationPlan.scalarRoots)
      scalar += llvm::popcount(mask);
    llvm::errs() << "talos eval static NBA publication: scalar=" << scalar
                 << " slot-roots=" << publicationPlan.slotRoots.size()
                 << " rejected-slots=" << publicationPlan.rejectedSlots.size()
                 << " ordered-fallback=" << hasOrderedNBA << '\n';
  }
  materializeNativeNBAStaticPublication(module, nbaCommit, publicationEntry,
                                        publicationActions, publicationPlan);

  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    // The shared calendar commits scalar accumulators and fixed slots through
    // the canonical barrier. Give it only the generated ordered drain, while
    // retaining scalar publication/proof metadata for the private eval path.
    IRMapping mapping;
    builder.setInsertionPointAfter(nbaCommit);
    auto ordered = cast<LLVM::LLVMFuncOp>(builder.clone(*nbaCommit, mapping));
    ordered.setSymName(orderedCommitName);
    ordered.setLinkage(LLVM::Linkage::Internal);
    Block *entry = mapping.lookup(scalarEntry);
    entry->getTerminator()->erase();
    for (Block *block : scalarBlocks)
      mapping.lookup(block)->dropAllReferences();
    for (Block *block : scalarBlocks)
      mapping.lookup(block)->erase();
    builder.setInsertionPointToEnd(entry);
    cf::BranchOp::create(builder, location, mapping.lookup(genericNBACommit));
  }

  // The unrolled commit's size in its LLVM form: each accumulator field
  // access has its own field address, except that a transient field read and
  // its clear share one, and each index word read or written has an index
  // base and a word address.
  uint64_t directScalarCost = 0;
  llvm::SmallDenseSet<std::pair<StringRef, uint64_t>, 8> indexWords;
  for (Block *block : scalarBlocks) {
    llvm::SmallPtrSet<Value, 4> transientReads;
    for (Operation &operation : *block) {
      ++directScalarCost;
      if (auto load =
              dyn_cast<schedule::NativeNBAAccumulatorLoadOp>(operation)) {
        ++directScalarCost;
        if (load.getField() == NBAField::Transient)
          transientReads.insert(load.getRecord());
      } else if (auto store = dyn_cast<schedule::NativeNBAAccumulatorStoreOp>(
                     operation)) {
        if (store.getField() != NBAField::Transient ||
            !transientReads.contains(store.getRecord()))
          ++directScalarCost;
      } else if (auto load =
                     dyn_cast<schedule::NativeNBAIndexLoadOp>(operation)) {
        if (!load.getDynamicWord())
          indexWords.insert({load.getGlobal(), load.getStaticWord()});
      } else if (auto store =
                     dyn_cast<schedule::NativeNBAIndexStoreOp>(operation)) {
        if (!store.getDynamicWord())
          indexWords.insert({store.getGlobal(), store.getStaticWord()});
      }
    }
  }
  directScalarCost += 2 * indexWords.size();
  // Compare the actual generated direct footprint with the bounded loop
  // footprint. A handful of heavily observed roots can be larger than many
  // sparse simple roots; root count alone does not capture that tradeoff.
  // The loop spends more instructions on each dirty root to save footprint.
  // A fully static schedule commits every NBA root through these barriers at
  // each NBA region, where that cost dominated (the assertion-free CVA6
  // commits about 128 dirty roots per cycle), so it keeps the direct commits.
  // An eval island keeps the footprint choice.
  uint64_t tableScalarCost = 512 + 16 * scalarRootsByWord.size();
  bool scalarCommitLoop =
      scalarCount >= 8 && directScalarCost > tableScalarCost && !fullyStatic;
  if (native::has<native::DebugTiming>(module) && scalarCount != 0)
    llvm::errs() << "talos static NBA scalar commits: roots=" << scalarCount
                 << " direct-cost=" << directScalarCost
                 << " loop-cost=" << tableScalarCost
                 << " fully-static=" << fullyStatic
                 << " form=" << (scalarCommitLoop ? "loop" : "direct") << '\n';
  if (scalarCommitLoop) {
    // IEEE 1800-2023 6.3.1, 10.4.2: retain separate canonicalizing and
    // value-only commits. The latter already has a destination proof.
    scalarEntry->getTerminator()->erase();
    for (Block *block : scalarBlocks)
      block->dropAllReferences();
    for (Block *block : scalarBlocks)
      block->erase();
    builder.setInsertionPointToEnd(scalarEntry);
    emitScalarNBACommitLoop(builder, module, nbaCommit, genericNBACommit,
                            nbaCommitEntry->getArgument(2), staticNBAPlan,
                            scalarRootsByWord, fanoutEntries, activatedNodes,
                            activatedDirect, directActivationWordCount);
    // The destination-known variant uses the same chosen representation.
    // Keeping an unrolled clone here would duplicate the footprint we just
    // bounded. Its domain specialization still happens after construction.
    defineNBABarrierVariant(module, nbaCommit, staticNBACommitFastName);
  }
}

void NativeEvalPlanBuilder::emitRuntimeNBACommit() {
  // The generated coordinator consumes eval latches and publishes model
  // ingress itself. Runtime-owned actors instead stage canonical accumulators
  // (including wide roots with no generated accumulator). Their barrier must
  // publish through the runtime, both during bootstrap and Tier-2 fallback.
  // Reusing the pure eval barrier here can leave a pending runtime write
  // unconsumed forever.
  builder.setInsertionPointToEnd(module.getBody());
  auto runtimeNBACommit = LLVM::LLVMFuncOp::create(
      builder, location, runtimeNBACommitName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, i32, pointer},
                                  false));
  Block *runtimeCommitEntry = runtimeNBACommit.addEntryBlock(builder);
  builder.setInsertionPointToStart(runtimeCommitEntry);
  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    Block *ordered = new Block, *canonical = new Block, *failed = new Block;
    runtimeNBACommit.getBody().push_back(ordered);
    runtimeNBACommit.getBody().push_back(canonical);
    runtimeNBACommit.getBody().push_back(failed);
    Value isNBA = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq,
        runtimeCommitEntry->getArgument(2),
        llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA));
    cf::CondBranchOp::create(builder, location, isNBA, ordered, ValueRange{},
                             canonical, ValueRange{});
    builder.setInsertionPointToStart(ordered);
    Value count = evalNBAQueueSize(builder, location);
    Value changedAddress = runtimeCommitEntry->getArgument(3);
    Value prior =
        LLVM::LoadOp::create(builder, location, i32, changedAddress, 4);
    Value pending =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              count, llvmConstant(builder, location, i32, 0));
    LLVM::StoreOp::create(
        builder, location,
        arith::OrIOp::create(
            builder, location, prior,
            LLVM::ZExtOp::create(builder, location, i32, pending)),
        changedAddress, 4);
    Value status =
        LLVM::CallOp::create(builder, location, TypeRange{i32},
                             SymbolRefAttr::get(context, orderedCommitName),
                             runtimeCommitEntry->getArguments())
            .getResult();
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, ok, canonical, ValueRange{},
                             failed, ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, status);
    builder.setInsertionPointToStart(canonical);
  }
  // The typed NBA and fanout plans, not LLVM store shapes, certify admission.
  // Runtime/edge observers keep ordered publication. Change-only generated
  // consumers retain per-bit transient masks and receive one pending
  // activation.
  SmallVector<uint32_t> privateRoots;
  SmallVector<uint32_t> barrierRoots;
  bool closedBarrier = staticFanoutPlan.exact &&
                       staticNBAPlan.completeSourceWriters && computeGraph &&
                       computeGraph.getVpi() == schedule::ComputeVPIMode::Off &&
                       native::has<native::ClosedExecutable>(module) &&
                       !sim::has<sim::metadata::SnapshotPublications>(module);
  llvm::DenseSet<uint32_t> nonPrivateFanout;
  for (const auto &entry : fanoutEntries)
    if (fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
        entry.edge != TALOS_RT_WAIT_EDGE_CHANGE)
      nonPrivateFanout.insert(entry.static_state);
  if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module))
    for (auto [index, root] : llvm::enumerate(nbaRoots)) {
      // Even an empty batch entry consumes the dirty bit of a pending
      // runtime assignment. Only generated captures belong here (4.6(b)).
      if (!generatedNBARoots[index])
        continue;
      bool accumulator = !staticNBAPlan.generatedAccumulators[index].empty();
      // A larger bank keeps the runtime loop: the generated commit has code
      // for every word.
      bool bank = !changeBanks[index].empty() &&
                  root.bit_width <= kMaxGeneratedBankBits &&
                  staticNBAPlan.generatedOffsets[index] % 8 == 0;
      if (root.bit_width == 0 ||
          (!accumulator && !bank && rootSlots[index].empty()) ||
          (accumulator && !staticNBAPlan.mergeSafeRoots[index]) ||
          staticFanoutPlan.runtimeTransitionStates.contains(
              root.static_state) ||
          nonPrivateFanout.contains(root.static_state))
        continue;
      if (!staticNBAPlan.privateInfluenceRoots[index]) {
        // The change wait awakens Active work only after this NBA drain
        // (4.5, 9.4.2). Keep its exact pending bit even when later Active
        // logic drives an edge-sensitive output. No ordered record, runtime
        // waiter, edge consumer, or uncaptured intermediate pulse is folded.
        if (!closedBarrier || !accumulator ||
            !staticNBAPlan.barrierChangeRoots[index] ||
            staticNBAPlan.generatedCommitRegions[index] != TALOS_RT_REGION_NBA)
          continue;
        barrierRoots.push_back(index);
      } else {
        privateRoots.push_back(index);
      }
      noteUnreportedWrite(root.static_state, TALOS_RT_UNREPORTED_BATCH);
    }
  if (native::has<native::DebugTiming>(module))
    llvm::errs()
        << "talos native NBA batch: candidates="
        << privateRoots.size() + barrierRoots.size()
        << " roots=" << nbaRoots.size() << " private-cone="
        << llvm::count(staticNBAPlan.privateInfluenceRoots, true)
        << " unread=" << llvm::count(staticNBAPlan.unreadRoots, true)
        << " wide="
        << llvm::count_if(
               llvm::concat<const uint32_t>(privateRoots, barrierRoots),
               [&](uint32_t root) { return nbaRoots[root].bit_width > 64; })
        << " slots="
        << llvm::count_if(
               llvm::concat<const uint32_t>(privateRoots, barrierRoots),
               [&](uint32_t root) { return !rootSlots[root].empty(); })
        << " barrier-local=" << barrierRoots.size() << '\n';
  auto emitBatch = [&](ArrayRef<uint32_t> roots, bool barrierLocal) {
    if (roots.empty())
      return;
    auto batch = schedule::NativeNBABatchOp::create(
        builder, location, i32, runtimeCommitEntry->getArgument(1),
        runtimeCommitEntry->getArgument(2), runtimeCommitEntry->getArgument(3),
        schedule::NBABatchLayoutAttr::get(
            context, FlatSymbolRefAttr::get(context, planName),
            FlatSymbolRefAttr::get(context, schedule::getStatePlaneGlobalName(
                                                schedule::StatePlane::Value)),
            FlatSymbolRefAttr::get(context, schedule::getStatePlaneGlobalName(
                                                schedule::StatePlane::Unknown)),
            FlatSymbolRefAttr::get(context, nbaDirtyRootsName),
            FlatSymbolRefAttr::get(context, nbaDirtySummaryName),
            FlatSymbolRefAttr::get(context, evalModelIngressName),
            stateLayout.bitCount, nbaRoots.size(), mergedFragments.size()),
        barrierLocal ? builder.getUnitAttr() : UnitAttr{});
    {
      OpBuilder::InsertionGuard guard(builder);
      builder.createBlock(&batch.getBody());
      for (uint32_t root : roots) {
        SmallVector<Attribute> slots, consumers;
        for (const auto *slot : rootSlots[root])
          slots.push_back(schedule::NBASlotLayoutAttr::get(
              context, FlatSymbolRefAttr::get(context, slot->offsetName),
              FlatSymbolRefAttr::get(context, slot->valueName),
              FlatSymbolRefAttr::get(context, slot->unknownName),
              FlatSymbolRefAttr::get(context, slot->validName), slot->width,
              slot->constantOffset
                  ? builder.getI64IntegerAttr(*slot->constantOffset)
                  : IntegerAttr{}));
        for (uint32_t fanoutIndex :
             fanoutIndicesOf(nbaRoots[root].static_state))
          if (const auto &entry = fanoutEntries[fanoutIndex];
              entry.low_bit < nbaRoots[root].bit_width && entry.bit_width)
            consumers.push_back(schedule::NBAConsumerAttr::get(
                context, entry.low_bit,
                std::min(entry.bit_width,
                         nbaRoots[root].bit_width - entry.low_bit),
                entry.merged_bit));
        auto name = staticNBAPlan.generatedAccumulators[root];
        schedule::NBABankLayoutAttr bank;
        if (!changeBanks[root].empty()) {
          auto field = [&](StringRef suffix) {
            return FlatSymbolRefAttr::get(
                context, (Twine(changeBanks[root]) + "." + suffix).str());
          };
          bank = schedule::NBABankLayoutAttr::get(
              context, field("value"),
              twoStateBanks ? FlatSymbolRefAttr{} : field("unknown"),
              field("transient"), field("valid"));
        }
        schedule::NativeNBACommitOp::create(
            builder, location, root,
            schedule::NBACommitLayoutAttr::get(
                context, staticNBAPlan.generatedOffsets[root],
                nbaRoots[root].bit_width,
                name.empty() ? FlatSymbolRefAttr{}
                             : FlatSymbolRefAttr::get(context, name),
                builder.getArrayAttr(slots), builder.getArrayAttr(consumers),
                bank));
      }
      schedule::NativeNBAYieldOp::create(builder, location);
    }
    auto *canonical = new Block, *failed = new Block;
    runtimeNBACommit.getBody().push_back(canonical);
    runtimeNBACommit.getBody().push_back(failed);
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, batch.getStatus(),
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, ok, canonical, ValueRange{},
                             failed, ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, batch.getStatus());
    builder.setInsertionPointToStart(canonical);
  };
  emitBatch(privateRoots, false);
  emitBatch(barrierRoots, true);
  Value runtimeCommitStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(context,
                                 NativeRuntimeEntry::StaticNbaCommitRoots),
          ValueRange{runtimeCommitEntry->getArgument(1),
                     llvmConstant(builder, location, i32, nbaRoots.size()),
                     runtimeCommitEntry->getArgument(2),
                     runtimeCommitEntry->getArgument(3)})
          .getResult();
  LLVM::ReturnOp::create(builder, location, runtimeCommitStatus);
}

void NativeEvalPlanBuilder::emitNBAKnownProbe() {
  // A four-state owner does not necessarily stage an unknown NBA value.  A
  // common example is a checkpoint-capable monitor incrementing a known
  // cycle counter.  Before selecting the expensive four-state barrier, scan
  // only dirty fixed roots and prove that the overwritten canonical and
  // staged unknown bits are zero.  This is a quiescent handoff test, not a
  // persistent shadow state: the canonical planes remain authoritative.
  builder.setInsertionPointToEnd(module.getBody());
  auto nbaKnown = LLVM::LLVMFuncOp::create(
      builder, location, nbaKnownName,
      LLVM::LLVMFunctionType::get(
          builder.getI1Type(), {i32, builder.getI1Type(), builder.getI1Type()},
          false));
  nbaKnown.setLinkage(LLVM::Linkage::Internal);
  Block *knownEntry = nbaKnown.addEntryBlock(builder);
  Block *knownTrue = new Block;
  Block *knownFalse = new Block;
  nbaKnown.getBody().push_back(knownTrue);
  nbaKnown.getBody().push_back(knownFalse);
  builder.setInsertionPointToStart(knownTrue);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, builder.getI1Type(), 1));
  builder.setInsertionPointToStart(knownFalse);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, builder.getI1Type(), 0));

  builder.setInsertionPointToStart(knownEntry);
  Block *wordCursor = knownEntry;
  if (!dynamicEvalNBAs.empty()) {
    Value dynamicActive =
        llvmConstant(builder, location, builder.getI1Type(), 0);
    if (hasOrderedNBA)
      dynamicActive =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                evalNBAQueueSize(builder, location),
                                llvmConstant(builder, location, i32, 0));
    if (hasDynamicNBASlots) {
      // Staging and draining already maintain this summary for quiescence.
      // Use it for the known-value guard too, rather than scanning every
      // fixed slot on each barrier. A stale set bit only selects the exact
      // four-state commit; it cannot authorize a two-state commit (LRM 6.3.1).
      Value valid =
          LLVM::LoadOp::create(builder, location, i32,
                               LLVM::AddressOfOp::create(
                                   builder, location, pointer,
                                   evalDynamicNBAPendingName),
                               4);
      dynamicActive = arith::OrIOp::create(
          builder, location, dynamicActive,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                valid,
                                llvmConstant(builder, location, i32, 0)));
    } else
      for (const DynamicEvalNBA &entry : dynamicEvalNBAs) {
        if (entry.queued)
          continue;
        Value valid = LLVM::LoadOp::create(
            builder, location, i32,
            LLVM::AddressOfOp::create(builder, location, pointer,
                                      entry.validName),
            4);
        dynamicActive = arith::OrIOp::create(
            builder, location, dynamicActive,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  valid,
                                  llvmConstant(builder, location, i32, 0)));
      }
    wordCursor = new Block;
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          wordCursor);
    cf::CondBranchOp::create(builder, location, dynamicActive, knownFalse,
                             ValueRange{}, wordCursor, ValueRange{});
  }

  for (uint32_t word = 0; word != nbaDirtyWordCount; ++word) {
    if (scalarRootsByWord[word].empty()) {
      // Even when no scalar root in this word is staged by generated code,
      // reject the fast path if any dirty bit is set for this word.
      builder.setInsertionPointToStart(wordCursor);
      Value dirty =
          loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
      Value taintedRoots = loadMaskWord(
          builder, location, schedule::EvalMask::StepFourStateNBARoots, word);
      taintedRoots = arith::SelectOp::create(
          builder, location, knownEntry->getArgument(1),
          llvmConstant(builder, location, i64, UINT64_MAX), taintedRoots);
      dirty = arith::AndIOp::create(builder, location, dirty, taintedRoots);
      Block *nextWord = new Block;
      nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                            nextWord);
      Value emptyWord =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                dirty, llvmConstant(builder, location, i64, 0));
      cf::CondBranchOp::create(builder, location, emptyWord, nextWord,
                               ValueRange{}, knownFalse, ValueRange{});
      wordCursor = nextWord;
      continue;
    }
    builder.setInsertionPointToStart(wordCursor);
    Value dirty =
        loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
    Value taintedRoots = loadMaskWord(
        builder, location, schedule::EvalMask::StepFourStateNBARoots, word);
    taintedRoots = arith::SelectOp::create(
        builder, location, knownEntry->getArgument(1),
        llvmConstant(builder, location, i64, UINT64_MAX), taintedRoots);
    dirty = arith::AndIOp::create(builder, location, dirty, taintedRoots);
    // Post-NBA combinational settling often reaches this predicate without
    // staging another NBA. Skip an empty bitmap word before examining any of
    // its roots; otherwise even an empty barrier tests up to 64 accumulators.
    // Dynamic accumulators were checked above and retain their cold route.
    Block *inspectWord = new Block;
    Block *nextWord = new Block;
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          inspectWord);
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          nextWord);
    Value emptyWord =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              dirty, llvmConstant(builder, location, i64, 0));
    cf::CondBranchOp::create(builder, location, emptyWord, nextWord,
                             ValueRange{}, inspectWord, ValueRange{});
    builder.setInsertionPointToStart(inspectWord);
    uint64_t supportedMask = 0;
    for (uint32_t rootIndex : scalarRootsByWord[word])
      supportedMask |= uint64_t{1} << (rootIndex % 64);
    Value unsupported = arith::AndIOp::create(
        builder, location, dirty,
        llvmConstant(builder, location, i64, ~supportedMask));
    Value hasUnsupported = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, unsupported,
        llvmConstant(builder, location, i64, 0));
    Block *rootCursor = new Block;
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          rootCursor);
    cf::CondBranchOp::create(builder, location, hasUnsupported, knownFalse,
                             ValueRange{}, rootCursor, ValueRange{});

    for (uint32_t rootIndex : scalarRootsByWord[word]) {
      const talos_rt_static_nba_root &root = nbaRoots[rootIndex];
      StringRef accumulator = staticNBAPlan.generatedAccumulators[rootIndex];
      uint32_t fixedCommitRegion =
          staticNBAPlan.generatedCommitRegions[rootIndex];
      uint64_t fixedWriteMask =
          rootIndex < staticNBAPlan.generatedFixedWriteMasks.size()
              ? staticNBAPlan.generatedFixedWriteMasks[rootIndex]
              : 0;
      builder.setInsertionPointToStart(rootCursor);
      Value selected = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne,
          arith::AndIOp::create(builder, location, dirty,
                                llvmConstant(builder, location, i64,
                                             uint64_t{1} << (rootIndex % 64))),
          llvmConstant(builder, location, i64, 0));
      Value accumulatorBase = schedule::NativeNBAAccumulatorAddressOp::create(
          builder, location, accumulator);
      Value regionMatches;
      if (fixedCommitRegion != UINT32_MAX) {
        regionMatches = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            knownEntry->getArgument(0),
            llvmConstant(builder, location, i32, fixedCommitRegion));
      } else {
        Value valid = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::Valid, 0, 4);
        Value region = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::ExecRegion, 0,
            4);
        regionMatches = arith::AndIOp::create(
            builder, location,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  valid,
                                  llvmConstant(builder, location, i32, 0)),
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  region, knownEntry->getArgument(0)));
      }
      Value inspectRoot =
          arith::AndIOp::create(builder, location, selected, regionMatches);
      Block *inspect = new Block;
      Block *nextRoot = new Block;
      nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                            inspect);
      nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                            nextRoot);
      cf::CondBranchOp::create(builder, location, inspectRoot, inspect,
                               ValueRange{}, nextRoot, ValueRange{});

      builder.setInsertionPointToStart(inspect);
      Value writeMask =
          fixedWriteMask != 0
              ? llvmConstant(builder, location, i64, fixedWriteMask)
              : arith::AndIOp::create(
                    builder, location,
                    schedule::NativeNBAAccumulatorLoadOp::create(
                        builder, location, i64, accumulatorBase,
                        NBAField::WriteMask, 0, 8),
                    llvmConstant(builder, location, i64,
                                 scalarMask(root.bit_width)))
                    .getResult();
      Value stagedUnknown = schedule::NativeNBAAccumulatorLoadOp::create(
          builder, location, i64, accumulatorBase, NBAField::Unknown, 0, 8);
      stagedUnknown = arith::SelectOp::create(
          builder, location, knownEntry->getArgument(2), stagedUnknown,
          llvmConstant(builder, location, i64, 0));
      Value oldUnknown =
          loadRoot(schedule::StatePlane::Unknown,
                   staticNBAPlan.generatedOffsets[rootIndex], root.bit_width);
      // The destination certificate survives this barrier and later writes
      // can use a different mask. Prove the entire canonical root known
      // when latching it; a per-update four-state check needs only its mask
      // (IEEE 1800-2023 6.3.1, 10.4.2, 11.5.1).
      Value knownMask = arith::SelectOp::create(
          builder, location, knownEntry->getArgument(2), writeMask,
          llvmConstant(builder, location, i64, scalarMask(root.bit_width)));
      Value relevantUnknown = arith::AndIOp::create(
          builder, location,
          arith::OrIOp::create(builder, location, stagedUnknown, oldUnknown),
          knownMask);
      Value hasUnknown = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, relevantUnknown,
          llvmConstant(builder, location, i64, 0));
      cf::CondBranchOp::create(builder, location, hasUnknown, knownFalse,
                               ValueRange{}, nextRoot, ValueRange{});
      rootCursor = nextRoot;
    }
    builder.setInsertionPointToStart(rootCursor);
    cf::BranchOp::create(builder, location, nextWord);
    wordCursor = nextWord;
  }
  builder.setInsertionPointToStart(wordCursor);
  cf::BranchOp::create(builder, location, knownTrue);

  getOrDeclareGeneratedFunction(module, invalidateRangeName,
                                LLVM::LLVMVoidType::get(context), {i64, i64});
  getOrDeclareGeneratedFunction(module, recheckRangeName,
                                LLVM::LLVMVoidType::get(context), {i64, i64});
  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    Type i8 = builder.getI8Type();
    Type rootsType = LLVM::LLVMArrayType::get(i8, nbaRoots.size());
    makeConstantGlobal(
        module, location, rootsType, "__talos_eval_nba_runtime_roots_v1",
        LLVM::Linkage::Internal, 1, [&](OpBuilder &init) {
          Value flags = LLVM::ZeroOp::create(init, location, rootsType);
          for (uint32_t root : orderedNBARoots)
            flags = LLVM::InsertValueOp::create(
                init, location, flags, llvmConstant(init, location, i8, 1),
                ArrayRef<int64_t>{root});
          return flags;
        });
    Type bridgeType =
        LLVM::LLVMStructType::getLiteral(context, {pointer, pointer});
    makeConstantGlobal(
        module, location, bridgeType, "__talos_eval_nba_runtime_bridge_v1",
        LLVM::Linkage::Internal, dataLayout.getPointerSize(),
        [&](OpBuilder &init) {
          Value bridge = LLVM::ZeroOp::create(init, location, bridgeType);
          bridge = insertValue(init, location, bridge,
                               LLVM::AddressOfOp::create(
                                   init, location, pointer, evalNBAQueueName),
                               0);
          return insertValue(
              init, location, bridge,
              LLVM::AddressOfOp::create(init, location, pointer,
                                        "__talos_eval_nba_runtime_roots_v1"),
              1);
        });
  }
}

} // namespace talos::detail
