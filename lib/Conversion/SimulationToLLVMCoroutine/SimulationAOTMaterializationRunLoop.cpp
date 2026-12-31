//===- SimulationAOTMaterializationRunLoop.cpp - Bind, run, dispatch ------===//
//
// The bind and run functions (the clockless run loop, or the periodic-clock
// loop), the eval coordinator plan and its dispatch, the four-state NBA
// handoff and the snapshot function.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "../SimulationToSchedule/NativeRankTrial.h"
#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "NativeUnknownWrites.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/GraphAlgorithms.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/LLVM/FunctionRoles.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/MathExtras.h"
#include <cstddef>
#include <map>

using namespace mlir;

namespace talos::detail {

// Adjacent logical samples can occupy native byte or word containers while
// still having their own Preponed bounds. Project all lanes in one load,
// masking the private tail of each field in both the value and X/Z planes.
static size_t emitSampledRun(OpBuilder &builder, Location loc, Value source,
                             Value destination,
                             ArrayRef<SampledRangeInfo> ranges) {
  const auto &first = ranges.front();
  unsigned bytes = (first.bitWidth + 7) / 8;
  if (first.sourceBitOffset % 8 || first.bitWidth >= 64 ||
      !llvm::isPowerOf2_32(bytes) || first.bitWidth == bytes * 8)
    return 0;
  size_t count = 1;
  while (count < ranges.size()) {
    const auto &next = ranges[count];
    if (next.bitWidth != first.bitWidth ||
        next.sourceBitOffset != first.sourceBitOffset + count * bytes * 8 ||
        next.snapshotByteOffset != first.snapshotByteOffset + count * bytes)
      break;
    ++count;
  }
  if (count < 2)
    return 0;
  auto element = builder.getIntegerType(bytes * 8);
  auto low = builder.getIntegerAttr(
      element, APInt::getLowBitsSet(bytes * 8, first.bitWidth));
  for (size_t i = 0; i != count;) {
    unsigned lanes = llvm::bit_floor(std::min<size_t>(16 / bytes, count - i));
    Type type = element;
    Attribute mask = low;
    if (lanes > 1) {
      auto vector = VectorType::get({int64_t(lanes)}, element);
      type = vector;
      mask = DenseElementsAttr::get(vector, low);
    }
    Value from =
        byteGEP(builder, loc, source, first.sourceBitOffset / 8 + i * bytes);
    Value to = byteGEP(builder, loc, destination,
                       first.snapshotByteOffset + i * bytes);
    Value value = LLVM::LoadOp::create(builder, loc, type, from, 1);
    Value masked = LLVM::AndOp::create(
        builder, loc, value,
        LLVM::ConstantOp::create(builder, loc, type, cast<TypedAttr>(mask)));
    LLVM::StoreOp::create(builder, loc, masked, to, 1);
    i += lanes;
  }
  return count;
}

// IEEE 1800-2023 4.4.2.1 and 16.5.1. A generated clock edge enters the same
// Preponed region as the runtime. The execution descriptor fixes every
// source and destination byte, so a bounded plan can compile the gather.
static FailureOr<LLVM::LLVMFuncOp> makePeriodicSampleCopy(ModuleOp module,
                                                          uint64_t stateBits) {
  if (!module.lookupSymbol("__talos_execution_descriptor_v1"))
    return LLVM::LLVMFuncOp{};
  auto ranges = getSampledRangeLayout(module, stateBits);
  if (failed(ranges))
    return failure();
  if (ranges->empty())
    return LLVM::LLVMFuncOp{};
  uint64_t budget = schedule::getMaxInlineOperations(module);
  for (const auto &range : *ranges) {
    uint64_t pieces = range.sourceBitOffset % 8 ? 1 + (range.bitWidth - 1) / 64
                                                : 1 + (range.bitWidth % 8 != 0);
    if (pieces > budget / 8)
      return LLVM::LLVMFuncOp{};
    budget -= pieces * 8;
  }
  OpBuilder builder = OpBuilder::atBlockEnd(module.getBody());
  auto loc = module.getLoc();
  Type ptr = LLVM::LLVMPointerType::get(module.getContext());
  auto copy = LLVM::LLVMFuncOp::create(
      builder, loc, "__talos_sampled_plane_copy_v1",
      LLVM::LLVMFunctionType::get(LLVM::LLVMVoidType::get(module.getContext()),
                                  {ptr, ptr}),
      LLVM::Linkage::Internal);
  Block *entry = copy.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  for (size_t index = 0; index < ranges->size();) {
    size_t copied = emitSampledRun(
        builder, loc, entry->getArgument(0), entry->getArgument(1),
        ArrayRef<SampledRangeInfo>(*ranges).drop_front(index));
    if (copied) {
      index += copied;
      continue;
    }
    const auto &range = (*ranges)[index++];
    uint64_t bit = 0;
    if (range.sourceBitOffset % 8 == 0 && range.bitWidth >= 8) {
      uint64_t bytes = range.bitWidth / 8;
      LLVM::MemcpyOp::create(
          builder, loc,
          byteGEP(builder, loc, entry->getArgument(1),
                  range.snapshotByteOffset),
          byteGEP(builder, loc, entry->getArgument(0),
                  range.sourceBitOffset / 8),
          llvmConstant(builder, loc, builder.getI64Type(), bytes), false);
      bit = bytes * 8;
    }
    while (bit < range.bitWidth) {
      unsigned width = std::min<uint64_t>(64, range.bitWidth - bit);
      unsigned shift = range.sourceBitOffset % 8;
      auto span = builder.getIntegerType(((width + shift + 7) / 8) * 8);
      auto output = builder.getIntegerType(((width + 7) / 8) * 8);
      Value source = byteGEP(builder, loc, entry->getArgument(0),
                             (range.sourceBitOffset + bit) / 8);
      Value value = LLVM::LoadOp::create(builder, loc, span, source, 1);
      if (shift)
        value = arith::ShRUIOp::create(builder, loc, value,
                                       llvmConstant(builder, loc, span, shift));
      value = resizeNativeInteger(builder, loc, value, output);
      if (width % 8)
        value = arith::AndIOp::create(
            builder, loc, value,
            llvmConstant(builder, loc, output, (uint64_t{1} << width) - 1));
      Value target = byteGEP(builder, loc, entry->getArgument(1),
                             range.snapshotByteOffset + bit / 8);
      LLVM::StoreOp::create(builder, loc, value, target, 1);
      bit += width;
    }
  }
  LLVM::ReturnOp::create(builder, loc, ValueRange{});
  return copy;
}

// Publish a run of equal one-bit port values with no intervening observer.
// The caller flushes a run before each runtime transition. All names and the
// physical driver bits remain available to an arbitrary VPI lookup (4.10).
static void emitClockViewRun(OpBuilder &b, ModuleOp module, Location loc,
                             const Twine &name, Value level,
                             const llvm::MapVector<uint64_t, uint8_t> &bytes) {
  if (bytes.empty())
    return;
  Type i8 = b.getI8Type(), i64 = b.getI64Type();
  Type pointer = LLVM::LLVMPointerType::get(b.getContext());
  Value ones = llvmConstant(b, loc, i8, 255);
  Value fill =
      arith::SelectOp::create(b, loc, level, ones, llvmConstant(b, loc, i8, 0));
  auto store = [&](Value offset, uint64_t fixed, Value mask) {
    auto plane = schedule::StatePlane::Value;
    Value old = schedule::NativeStateLoadOp::create(b, loc, i8, plane, offset,
                                                    fixed, 1);
    Value changed = arith::AndIOp::create(
        b, loc, mask, arith::XOrIOp::create(b, loc, old, fill));
    schedule::NativeStateStoreOp::create(
        b, loc, arith::XOrIOp::create(b, loc, old, changed), plane, offset,
        fixed, 1);
  };
  // Small runs fit inline. A long run reuses one loop over byte offsets and
  // bit masks. Very large offsets keep their full, unencoded representation.
  if (bytes.size() < 8 || llvm::any_of(bytes, [](const auto &entry) {
        return entry.first > (UINT64_MAX >> 8);
      })) {
    for (auto [offset, mask] : bytes)
      store(Value{}, offset, llvmConstant(b, loc, i8, mask));
    return;
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos periodic alias byte run: bytes=" << bytes.size()
                 << '\n';
  SmallVector<uint64_t> rows;
  for (auto [offset, mask] : bytes)
    rows.push_back((offset << 8) | mask);
  auto table = makeConstantGlobal(
      module, loc, LLVM::LLVMArrayType::get(i64, rows.size()), name.str(),
      LLVM::Linkage::Internal, 8,
      DenseElementsAttr::get(
          RankedTensorType::get({static_cast<int64_t>(rows.size())}, i64),
          ArrayRef(rows)));
  Value base = LLVM::AddressOfOp::create(b, loc, pointer, table.getSymName());
  Region *region = b.getInsertionBlock()->getParent();
  Block *loop = new Block, *done = new Block;
  region->push_back(loop);
  region->push_back(done);
  Value cursor = loop->addArgument(i64, loc);
  cf::BranchOp::create(b, loc, loop, ValueRange{llvmConstant(b, loc, i64, 0)});
  b.setInsertionPointToStart(loop);
  Value ptr =
      LLVM::GEPOp::create(b, loc, pointer, i64, base, ValueRange{cursor});
  Value row = LLVM::LoadOp::create(b, loc, i64, ptr, 8);
  Value offset =
      arith::ShRUIOp::create(b, loc, row, llvmConstant(b, loc, i64, 8));
  store(offset, 0, LLVM::TruncOp::create(b, loc, i8, row));
  Value next =
      arith::AddIOp::create(b, loc, cursor, llvmConstant(b, loc, i64, 1));
  Value more = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ult, next,
                                     llvmConstant(b, loc, i64, rows.size()));
  cf::CondBranchOp::create(b, loc, more, loop, ValueRange{next}, done,
                           ValueRange{});
  b.setInsertionPointToStart(done);
}

LogicalResult NativeEvalPlanBuilder::emitBindAndRunFunctions() {
  builder.setInsertionPointToEnd(module.getBody());
  auto bind = LLVM::LLVMFuncOp::create(
      builder, location, bindName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, i32, pointer},
                                  false));
  Block *bindEntry = bind.addEntryBlock(builder);
  builder.setInsertionPointToStart(bindEntry);
  Value slot =
      LLVM::ZExtOp::create(builder, location, i64, bindEntry->getArgument(2));
  Value actorAddress =
      LLVM::GEPOp::create(builder, location, pointer, pointer,
                          bindEntry->getArgument(0), ValueRange{slot});
  LLVM::StoreOp::create(builder, location, bindEntry->getArgument(3),
                        actorAddress, 8);
  LLVM::ReturnOp::create(builder, location,
                         llvmConstant(builder, location, i32, TALOS_RT_OK));

  materializeClockedKernelReadiness(module, resolved->rankedNodes);
  const SymbolTable promotionSymbols(module);
  DenseSet<uint32_t> clockedKernelOwners =
      collectClockedKernelOwners(resolved->rankedNodes);

  builder.setInsertionPointToEnd(module.getBody());
  run = LLVM::LLVMFuncOp::create(
      builder, location, runName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false));
  Block *runEntry = run.addEntryBlock(builder);
  builder.setInsertionPointToStart(runEntry);
  generatedEvalPlan =
      !clockKernels.empty() && !mergedFragments.empty() &&
      mergedExecutors.size() == mergedFragments.size() &&
      mergedTwoStateExecutors.size() == mergedFragments.size() &&
      llvm::none_of(mergedExecutors,
                    [](const std::string &name) { return name.empty(); });
  if (!generatedEvalPlan) {
    auto firstEmpty = llvm::find_if(
        mergedExecutors, [](const std::string &name) { return name.empty(); });
    auto diagnostic = module.emitError();
    diagnostic << "cannot materialize generated eval loop: clocks="
               << periodicClocks.size() << " kernels=" << clockKernels.size()
               << " fragments=" << mergedFragments.size()
               << " executors=" << mergedTwoStateExecutors.size()
               << " empty-executors="
               << llvm::count_if(mergedExecutors, [](const std::string &name) {
                    return name.empty();
                  });
    if (firstEmpty != mergedExecutors.end()) {
      size_t index = static_cast<size_t>(firstEmpty - mergedExecutors.begin());
      diagnostic << " first-empty-actor=" << mergedFragments[index].actor_slot
                 << " continuation=" << mergedFragments[index].continuation;
      if (auto planned = staticFanoutPlan.fragments.find(
              {mergedFragments[index].actor_slot,
               mergedFragments[index].continuation});
          planned != staticFanoutPlan.fragments.end()) {
        diagnostic << " planned-fragments=";
        for (uint32_t fragment : planned->second)
          diagnostic << fragment << ",";
        diagnostic << " intersecting-direct=";
        for (const NativeDirectFragment &candidate : directFragments)
          if (llvm::any_of(planned->second, [&](uint32_t fragment) {
                return llvm::is_contained(candidate.fragmentIDs, fragment);
              })) {
            diagnostic << "[" << candidate.actorSlot << ":"
                       << candidate.continuation << ":";
            for (uint32_t fragment : candidate.fragmentIDs)
              diagnostic << fragment << ",";
            diagnostic << "]";
          }
      }
      for (const NativeDirectFragment &direct : directFragments)
        if (direct.actorSlot == mergedFragments[index].actor_slot) {
          diagnostic << " direct-continuation=" << direct.continuation
                     << " direct-fragments=" << direct.fragmentIDs.size()
                     << " direct-ranges=" << direct.promotionRanges.size()
                     << " direct-two-state=" << !direct.twoStateWrapper.empty();
          for (uint32_t fragment : direct.fragmentIDs)
            diagnostic << " fragment=" << fragment;
        }
      diagnostic << " available-direct=";
      for (const NativeDirectFragment &direct : directFragments)
        diagnostic << "[" << direct.actorSlot << ":" << direct.continuation
                   << ":" << direct.fusionGroup << ":"
                   << !direct.twoStateWrapper.empty() << "]";
    }
    return failure();
  }
  sharedPeriodic =
      !periodicClocks.empty() &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module);
  if (periodicClocks.empty()) {
    // A clockless design retains ordinary calendar/control ownership in the
    // trusted AOT node loop. Static fanout queues generated ingress there, so
    // the same coordinator below drains event-driven model work without the
    // legacy metadata-only schedule wrapper.
    LLVM::StoreOp::create(
        builder, location, runEntry->getArgument(0),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointMutableStateName),
        8);
    Value nodes =
        LLVM::AddressOfOp::create(builder, location, pointer, nodesName);
    Value status = LLVM::CallOp::create(
                       builder, location, TypeRange{i32},
                       getNativeRuntimeCallee(
                           context, NativeRuntimeEntry::SchedulerRunAotNodes),
                       ValueRange{runEntry->getArgument(1), nodes,
                                  llvmConstant(builder, location, i32,
                                               executableNodes.size())})
                       .getResult();
    Block *checkpoint = new Block;
    Block *finished = new Block;
    run.getBody().push_back(checkpoint);
    run.getBody().push_back(finished);
    finished->addArgument(i32, location);
    Value needsCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    cf::CondBranchOp::create(builder, location, needsCheckpoint, checkpoint,
                             ValueRange{}, finished, ValueRange{status});
    builder.setInsertionPointToStart(checkpoint);
    // IEEE 1800-2023 4.6, 10.4.2: resume the exact suspended actor before
    // downstream generated work, also when the runtime owns the calendar.
    Value actor = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointActorName),
        4);
    Value continuation = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointContinuationName),
        4);
    Value callback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointCallbackName),
        8);
    Value queued =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{runEntry->getArgument(1), actor, continuation, callback})
            .getResult();
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, queued,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value result = arith::SelectOp::create(
        builder, location, ok,
        llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT), queued);
    LLVM::ReturnOp::create(builder, location, result);
    builder.setInsertionPointToStart(finished);
    LLVM::ReturnOp::create(builder, location, finished->getArgument(0));
  } else {
    // One model-wide ready bit owns each direct fragment. Physical trigger
    // groups remain distinct and merely OR into that shared model mask, so a
    // fragment reached by coincident clocks executes once before the common
    // NBA barrier. Every kernel publishes into the same ingress under the
    // same clock condition, so each clock keeps one (rising, falling) owner
    // pair; per-kernel masks would only replicate the same ingress updates.
    DenseMap<uint32_t, uint32_t> projectedWaits;
    for (const auto &alias : periodicAliases)
      projectedWaits.try_emplace(alias.getForwardingActorSlot(),
                                 alias.getForwardingContinuation());
    auto projectsActivation = [&](const talos_rt_static_fanout_entry &entry) {
      auto found = projectedWaits.find(entry.actor_slot);
      return found != projectedWaits.end() &&
             found->second == entry.continuation;
    };
    SmallVector<std::pair<APInt, APInt>> clockMasks(
        periodicClocks.size(), {APInt(ownerCount, 0), APInt(ownerCount, 0)});
    const bool conditionalViews = sharedPeriodic &&
                                  stateLayout.directSubscriberReads &&
                                  !stateLayout.retainContinuousHistory;
    SmallVector<std::pair<APInt, APInt>> sourceClockMasks;
    if (conditionalViews)
      sourceClockMasks.assign(periodicClocks.size(),
                              {APInt(ownerCount, 0), APInt(ownerCount, 0)});
    SmallVector<std::pair<APInt, APInt>> clockDirectMasks(
        periodicClocks.size(), {APInt(ownerCount, 0), APInt(ownerCount, 0)});
    // The first merged record of each owner bit.
    DenseMap<uint32_t, size_t> mergedIndexByBit;
    for (auto [index, record] : llvm::enumerate(mergedFragments))
      mergedIndexByBit.try_emplace(record.bit, index);
    llvm::StringSet<> readCaptureWrappers;
    if (conditionalViews)
      for (const auto &fragment : directFragments)
        if (fragment.readClockCaptureOnly)
          readCaptureWrappers.insert(fragment.wrapper);
    auto canDispatchClockOwnerDirectly = [&](uint32_t bit) {
      auto record = mergedIndexByBit.find(bit);
      if (record == mergedIndexByBit.end())
        return false;
      size_t index = record->second;
      // A deferred owner runs only after every Active owner of its pass; the
      // dispatcher selects it once nothing else is pending. A member of an
      // Active handoff's selection waits for its lower-ranked members there.
      if (mergedExecutors[index].empty() || bit >= firstDeferredBit ||
          (index < handoffPredecessorMasks.size() &&
           !handoffPredecessorMasks[index].isZero()))
        return false;
      if (vpi.requiresPublicationGuards() && !vpi.allowsWrite())
        return conditionalViews && ownerSubsumptionMasks[index].isZero() &&
               readCaptureWrappers.contains(mergedExecutors[index]);
      LLVM::LLVMFuncOp executor =
          executorSymbols->lookup<LLVM::LLVMFuncOp>(mergedExecutors[index]);
      // A fractured checkpoint owner can share the direct prefix with an
      // infallible owner because the prefix checks its status before any
      // downstream owner executes. Convergence owners must consume their ready
      // bit before execution
      // so self-publication survives and drives the next fixpoint iteration;
      // the straight-line clock bypass deliberately clears after execution.
      // Coincident clocks OR into the shared direct-ready mask and the owner
      // table is traversed once, so one outlined module-instance body still
      // executes exactly once in a multi-clock slot.
      bool directStatus =
          executor &&
          (::talos::schedule::has<schedule::metadata::evalInfallible>(
               executor) ||
           ::talos::schedule::has<schedule::metadata::evalCheckpointSafe>(
               executor));
      return directStatus &&
             !::talos::schedule::has<schedule::metadata::evalTier2Convergence>(
                 executor);
    };
    auto periodicBitTouchesFanout =
        [](uint64_t bit, const talos_rt_static_fanout_entry &fanout) {
          if (fanout.bit_width == 0 || fanout.low_bit > bit ||
              bit - fanout.low_bit >= fanout.bit_width)
            return false;
          return talos_rt_is_change_wait(fanout.edge) || fanout.low_bit == bit;
        };
    for (auto [clockIndex, clock] : llvm::enumerate(periodicClocks)) {
      auto clockState = clock.getStaticState();
      const auto *bound = stateLayout.findBound(clockState);
      if (!bound || clock.getBitOffset() < bound->offset ||
          clock.getBitOffset() - bound->offset >= bound->width)
        continue;
      uint64_t localBit = clock.getBitOffset() - bound->offset;
      for (uint32_t fanoutIndex : fanoutIndicesOf(clock.getStaticState())) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
            !periodicBitTouchesFanout(localBit, fanout) ||
            fanout.kernel >= clockKernels.size())
          continue;
        uint32_t owner = periodicOwnerBits[fanoutIndex] == UINT32_MAX
                             ? fanout.merged_bit
                             : periodicOwnerBits[fanoutIndex];
        if (conditionalViews) {
          auto &[rising, falling] = sourceClockMasks[clockIndex];
          if (talos_rt_is_change_wait(fanout.edge) ||
              fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
              fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
            rising.setBit(owner);
          if (talos_rt_is_change_wait(fanout.edge) ||
              fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
              fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
            falling.setBit(owner);
        }
        if (projectsActivation(fanout))
          continue;
        auto &masks = canDispatchClockOwnerDirectly(owner)
                          ? clockDirectMasks[clockIndex]
                          : clockMasks[clockIndex];
        auto &[rising, falling] = masks;
        if (talos_rt_is_change_wait(fanout.edge) ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          rising.setBit(owner);
        if (talos_rt_is_change_wait(fanout.edge) ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          falling.setBit(owner);
      }
    }
    // Each edge of a clock is a time step of its own or a part of one, so it
    // wakes the waits for the beginning of the step as well. The runtime does
    // not wake them in a step that the loop entered
    // (talos_rt_v1_time_step_notify).
    const std::optional<uint32_t> stepState = staticFanoutPlan.timeStepState;
    if (stepState)
      for (uint32_t fanoutIndex : fanoutIndicesOf(*stepState)) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
            fanout.kernel >= clockKernels.size())
          continue;
        uint32_t owner = periodicOwnerBits[fanoutIndex] == UINT32_MAX
                             ? fanout.merged_bit
                             : periodicOwnerBits[fanoutIndex];
        auto &masks = canDispatchClockOwnerDirectly(owner) ? clockDirectMasks
                                                           : clockMasks;
        for (auto &[rising, falling] : masks) {
          rising.setBit(owner);
          falling.setBit(owner);
        }
        if (conditionalViews)
          for (auto &[rising, falling] : sourceClockMasks) {
            rising.setBit(owner);
            falling.setBit(owner);
          }
      }
    for (const NativePeriodicAlias &alias : periodicAliases) {
      auto clock = llvm::find_if(periodicClocks, [&](const auto &candidate) {
        return candidate.getStaticState() == alias.getSourceStaticState() &&
               candidate.getBitOffset() == alias.getSourceBitOffset();
      });
      if (clock == periodicClocks.end())
        continue;
      size_t clockIndex = static_cast<size_t>(clock - periodicClocks.begin());
      const auto *targetBound =
          stateLayout.findBound(alias.getTargetStaticState());
      if (!targetBound || alias.getTargetBitOffset() < targetBound->offset ||
          alias.getTargetBitOffset() - targetBound->offset >=
              targetBound->width)
        continue;
      uint64_t targetLocalBit =
          alias.getTargetBitOffset() - targetBound->offset;
      for (uint32_t fanoutIndex :
           fanoutIndicesOf(alias.getTargetStaticState())) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
            fanoutRoute(fanout) == TALOS_RT_FANOUT_PERIODIC_ALIAS ||
            projectsActivation(fanout) ||
            !periodicBitTouchesFanout(targetLocalBit, fanout) ||
            fanout.kernel >= clockKernels.size())
          continue;
        uint32_t owner = periodicOwnerBits[fanoutIndex] == UINT32_MAX
                             ? fanout.merged_bit
                             : periodicOwnerBits[fanoutIndex];
        auto &masks = canDispatchClockOwnerDirectly(owner)
                          ? clockDirectMasks[clockIndex]
                          : clockMasks[clockIndex];
        auto &[rising, falling] = masks;
        if (talos_rt_is_change_wait(fanout.edge) ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          rising.setBit(owner);
        if (talos_rt_is_change_wait(fanout.edge) ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          falling.setBit(owner);
      }
    }

    // In a shared calendar only fixed immediate captures are indexed by
    // the dirty summary alone (IEEE 1800-2023 4.6(b), 4.9.4). Keep the
    // decision bounded to one ingress word and one summary word.
    auto canTryQuietEdges = [&] {
      if (!sharedPeriodic || !staticFanoutPlan.computedFrameDelay ||
          vpi.allowsRead() || !native::has<native::ClosedExecutable>(module) ||
          !staticFanoutPlan.exact || !periodicAliases.empty() ||
          firstDeferredBit < mergedFragments.size() ||
          mergedFragments.size() > 64 || hasOrderedNBA ||
          module.lookupSymbol(evalNBAHeldWakesName) ||
          schedule::has<schedule::Field::ForceGenericNBA>(module) ||
          sim::has<sim::metadata::SnapshotPublications>(module) ||
          nbaDirtySummaryWordCount > 1 ||
          nbaTaintWordCount != nbaDirtyWordCount ||
          generatedNBARoots.size() != nbaRoots.size())
        return false;
      for (auto [root, captured] : llvm::enumerate(generatedNBARoots))
        if (captured && (staticNBAPlan.generatedCommitRegions[root] !=
                             TALOS_RT_REGION_NBA ||
                         (staticNBAPlan.generatedAccumulators[root].empty() &&
                          rootSlots[root].empty())))
          return false;
      return true;
    };

    // Only the final executor closure can authorize a grant. Until then
    // the query returns false. A runtime or checkpoint invocation of the
    // dispatcher never inherits the clock loop's decision. The runtime may
    // run many deadlines between two edges (9.4.1): a drain only marks the
    // decision stale, and the next edge asks for it.
    Value grant, stale;
    if (canTryQuietEdges()) {
      grant = entryAlloca(builder, location, builder.getI1Type(), 1, 1);
      stale = entryAlloca(builder, location, builder.getI1Type(), 1, 1);
      declareNativeRuntime(module, NativeRuntimeEntry::PeriodicQuietEnd);
      OpBuilder stub = OpBuilder::atBlockEnd(module.getBody());
      auto query = LLVM::LLVMFuncOp::create(
          stub, location, periodicQuietName,
          LLVM::LLVMFunctionType::get(i32, {pointer}, false));
      query.setLinkage(LLVM::Linkage::Internal);
      stub.setInsertionPointToStart(query.addEntryBlock(stub));
      Value denied = llvmConstant(stub, location, i32, 0);
      LLVM::ReturnOp::create(stub, location, denied);
    }
    auto expireGrant = [&] {
      if (!grant)
        return;
      Value yes = llvmConstant(builder, location, builder.getI1Type(), 1);
      LLVM::StoreOp::create(builder, location, yes, stale, 1);
    };
    auto dispatch = [&](Value quiet = {}) -> Value {
      SmallVector<Value> args(runEntry->getArguments());
      if (grant)
        args.push_back(
            quiet ? quiet
                  : llvmConstant(builder, location, builder.getI1Type(), 0));
      return LLVM::CallOp::create(builder, location, TypeRange{i32},
                                  evalDispatchName, args)
          .getResult();
    };

    Value nextEdges =
        entryAlloca(builder, location, i64, periodicClocks.size(), 8);
    // The loop reads the fields of the runtime's structure by number: two
    // pointers, a 64-bit time and three pointers. Pointers have four bytes in
    // the compiler for the browser.
    using Control = talos_rt_native_periodic_control_v1;
    constexpr size_t pointerSize = sizeof(void *);
    static_assert(
        offsetof(Control, scheduler_time) == 0 &&
        offsetof(Control, termination_requested) == pointerSize &&
        offsetof(Control, next_runtime_deadline) == 2 * pointerSize &&
        offsetof(Control, postponed_slot_hooks) == 2 * pointerSize + 8 &&
        offsetof(Control, slot_watches) == 3 * pointerSize + 8 &&
        offsetof(Control, time_step_published) == 4 * pointerSize + 8 &&
        sizeof(Control) == llvm::alignTo<8>(5 * pointerSize + 8));
    Type controlType = LLVM::LLVMStructType::getLiteral(
        context, {pointer, pointer, i64, pointer, pointer, pointer});
    Value control = entryAlloca(builder, location, controlType, 1, 8);
    Value nodes =
        LLVM::AddressOfOp::create(builder, location, pointer, nodesName);
    Value clocks = LLVM::AddressOfOp::create(builder, location, pointer,
                                             "__talos_periodic_clock_plan_v2");
    LLVM::StoreOp::create(
        builder, location, runEntry->getArgument(0),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointMutableStateName),
        8);
    Value aliases =
        periodicAliases.empty()
            ? LLVM::ZeroOp::create(builder, location, pointer).getResult()
            : LLVM::AddressOfOp::create(builder, location, pointer,
                                        periodicAliasesName)
                  .getResult();
    SmallVector<Value> prepareArgs{
        runEntry->getArgument(1),
        nodes,
        llvmConstant(builder, location, i32, executableNodes.size()),
        clocks,
        llvmConstant(builder, location, i32, periodicClocks.size()),
        aliases,
        llvmConstant(builder, location, i32, periodicAliases.size()),
        nextEdges,
        control};
    Value viewFlag, useViews;
    auto entry = NativeRuntimeEntry::SchedulerPreparePeriodicAot;
    if (conditionalViews) {
      entry = NativeRuntimeEntry::PrepareReadPeriodic;
      declareNativeRuntime(module, entry);
      declareNativeRuntime(module, NativeRuntimeEntry::PublishReadClock);
      viewFlag = entryAlloca(builder, location, i32, 1, 4);
      prepareArgs.push_back(viewFlag);
    }
    Value prepareStatus =
        LLVM::CallOp::create(builder, location, TypeRange{i32},
                             getNativeRuntimeCallee(context, entry),
                             prepareArgs)
            .getResult();
    if (viewFlag) {
      Value selected =
          LLVM::LoadOp::create(builder, location, i32, viewFlag, 4);
      useViews = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ne, selected,
                                       llvmConstant(builder, location, i32, 0));
    }

    Value prepared = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));

    Block *preparedEntry = new Block;
    Block *promote = new Block;
    Block *loop = new Block;
    Block *step = new Block;
    Block *dispatchStep = new Block;
    Block *executeStep = new Block;
    Block *drainSlot = sharedPeriodic ? new Block : nullptr;
    Block *runtimeSlot = sharedPeriodic ? new Block : nullptr;
    if (sharedPeriodic) {
      run.getBody().push_back(drainSlot);
      run.getBody().push_back(runtimeSlot);
    }
    Block *silentFall = nullptr;
    Block *advanceSilentFall = nullptr;
    Block *afterStep = new Block;
    Block *handoff = new Block;
    Block *executeCheckpoint = new Block;
    Block *prepareFailed = new Block;
    Block *prepareUnavailable = new Block;
    Block *runFallbackNodes = new Block;
    Block *executePrepareCheckpoint = new Block;
    Block *returnFromHandoff = new Block;
    Block *failed = new Block;
    run.getBody().push_back(preparedEntry);
    run.getBody().push_back(promote);
    run.getBody().push_back(loop);
    run.getBody().push_back(step);
    run.getBody().push_back(dispatchStep);
    run.getBody().push_back(executeStep);
    APInt directOwnerMask(ownerCount, 0);
    for (const auto &[rising, falling] : clockDirectMasks)
      directOwnerMask |= rising | falling;
    SmallVector<unsigned> directOwnerRecords;
    for (auto [index, record] : llvm::enumerate(mergedFragments))
      if (directOwnerMask[record.bit])
        directOwnerRecords.push_back(static_cast<unsigned>(index));
    auto directOwnerNeedsStatusCheck = [&](unsigned recordIndex) {
      auto mayTerminate = [&](StringRef symbol) {
        LLVM::LLVMFuncOp executor =
            symbol.empty() ? LLVM::LLVMFuncOp{}
                           : executorSymbols->lookup<LLVM::LLVMFuncOp>(symbol);
        return executor &&
               ::talos::schedule::has<schedule::metadata::evalMayTerminate>(
                   executor);
      };
      return mayTerminate(mergedExecutors[recordIndex]) ||
             mayTerminate(mergedTwoStateExecutors[recordIndex]);
    };
    // With no runtime observer of a source or its aliases, an edge which
    // produces no generated ingress needs only its physical clock update.
    // Keep those updates in calendar order: another domain may sample the
    // clock level even when it has no sensitivity to that edge.
    const bool runtimeWaitsForStep =
        stepState &&
        staticFanoutPlan.runtimeTransitionStates.contains(*stepState);
    bool canSkipSilentSlot =
        !runtimeWaitsForStep &&
        llvm::none_of(
            periodicClocks,
            [&](const NativePeriodicClock &clock) {
              return staticFanoutPlan.runtimeTransitionStates.contains(
                  clock.getStaticState());
            }) &&
        llvm::none_of(periodicAliases, [&](const NativePeriodicAlias &alias) {
          return staticFanoutPlan.runtimeTransitionStates.contains(
              alias.getTargetStaticState());
        });
    bool postponedHooks = ::talos::schedule::has<
        ::talos::schedule::Field::EvalPostponedObservers>(module);
    // Another writer can change the level without a runtime checkpoint.
    // We cannot assume the next edge is a fall or even that the bit stays
    // known. The clock inference proof covers each physical bit separately.
    SmallVector<analysis::ClockBit> mutableClocks;
    for (const auto &clock : periodicClocks) {
      analysis::ClockBit bit{clock.getStaticState(), clock.getBitOffset()};
      if (!stateLayout.clockFacts.exclusiveAfterStartup.contains(bit))
        mutableClocks.push_back(bit);
    }
    bool canCompressSilentFall =
        !sharedPeriodic && periodicClocks.size() == 1 &&
        mutableClocks.empty() && clockMasks.front().second == 0 &&
        clockDirectMasks.front().second == 0 && canSkipSilentSlot;
    if (canCompressSilentFall) {
      silentFall = new Block;
      advanceSilentFall = new Block;
      run.getBody().push_back(silentFall);
      run.getBody().push_back(advanceSilentFall);
    }
    run.getBody().push_back(afterStep);
    run.getBody().push_back(handoff);
    run.getBody().push_back(executeCheckpoint);
    run.getBody().push_back(prepareFailed);
    run.getBody().push_back(prepareUnavailable);
    run.getBody().push_back(runFallbackNodes);
    run.getBody().push_back(executePrepareCheckpoint);
    run.getBody().push_back(returnFromHandoff);
    run.getBody().push_back(failed);
    afterStep->addArgument(i32, location);
    handoff->addArgument(i32, location);
    returnFromHandoff->addArgument(i32, location);
    cf::CondBranchOp::create(builder, location, prepared, preparedEntry,
                             ValueRange{}, prepareFailed, ValueRange{});

    builder.setInsertionPointToStart(preparedEntry);
    bool forcedTwoState =
        ::talos::schedule::has<::talos::schedule::Field::EvalForceTwoState>(
            module);
    if (forcedTwoState)
      LLVM::MemsetOp::create(
          builder, location,
          detail::createStatePlaneAddress(builder, location,
                                          schedule::StatePlane::Unknown),
          llvmConstant(builder, location, builder.getI8Type(), 0),
          llvmConstant(builder, location, i64, (stateLayout.bitCount + 7) / 8),
          /*isVolatile=*/false);
    // Pointer fields have target-dependent offsets (0/4/8 on wasm32,
    // 0/8/16 on x86_64). Use the same struct type as the out-parameter alloca.
    Value preparedTerminationAddress = LLVM::LoadOp::create(
        builder, location, pointer,
        fieldGEP(builder, location, control, controlType, 1), 0);
    // Exit from a direct clock-edge owner before __talos_eval_dispatch_v1 runs:
    // keep a dedicated cold block so NBA metadata/summary export runs only on
    // mid-step direct-owner exits, never on normal slot-boundary handoffs.
    auto directHandoff = [&]() -> Block * {
      if (!directOwnerHandoffBlock) {
        directOwnerHandoffBlock = new Block;
        directOwnerHandoffBlock->addArgument(i32, location);
        run.getBody().push_back(directOwnerHandoffBlock);
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(directOwnerHandoffBlock);
        cf::BranchOp::create(
            builder, location, afterStep,
            ValueRange{directOwnerHandoffBlock->getArgument(0)});
      }
      return directOwnerHandoffBlock;
    };
    // Continue at `next` after a direct owner that returned `status`. A
    // generated $finish or $fatal only requests termination and returns OK
    // (IEEE 1800-2023 20.2, 20.10), so after an owner that may terminate the
    // loop also polls the termination word: no further owner runs and the
    // slot is not collected. The runtime runs the final procedures (9.2.3).
    auto continueAfterDirectOwner = [&](Value status, Block *next,
                                        bool pollTermination) {
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, status,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      Block *exitBlock = directHandoff();
      if (!pollTermination) {
        cf::CondBranchOp::create(builder, location, ok, next, ValueRange{},
                                 exitBlock, ValueRange{status});
        return;
      }
      Block *poll = new Block;
      run.getBody().push_back(poll);
      cf::CondBranchOp::create(builder, location, ok, poll, ValueRange{},
                               exitBlock, ValueRange{status});
      builder.setInsertionPointToStart(poll);
      Value requested = LLVM::LoadOp::create(builder, location, i32,
                                             preparedTerminationAddress, 4);
      Value running = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, requested,
          llvmConstant(builder, location, i32, 0));
      cf::CondBranchOp::create(
          builder, location, running, next, ValueRange{}, exitBlock,
          ValueRange{
              llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE)});
    };
    // Control addresses are stable across shared slot drains. The exclusive
    // loop also has an immutable deadline; the shared loop reloads that field
    // after runtime continuations install new timed waits.
    Value preparedTimeAddress = LLVM::LoadOp::create(
        builder, location, pointer,
        fieldGEP(builder, location, control, controlType, 0), 0);
    Value preparedDeadline = LLVM::LoadOp::create(
        builder, location, i64,
        fieldGEP(builder, location, control, controlType, 2), 8);
    Value stepPublishedAddress;
    if (stepState)
      stepPublishedAddress = LLVM::LoadOp::create(
          builder, location, pointer,
          fieldGEP(builder, location, control, controlType, 5), 0);
    // IEEE 1800-2023 4.4.2.9, 21.7: an open value change dump records each
    // slot's changes at the slot's own time. While the runtime's postponed
    // byte is set, every slot this loop owns ends in the runtime's hook; a
    // design without dump tasks never opens a file and carries no hook.
    Value postponedHooksAddress;
    Value slotWatches;
    if (postponedHooks) {
      postponedHooksAddress = LLVM::LoadOp::create(
          builder, location, pointer,
          fieldGEP(builder, location, control, controlType, 3), 0);
      bool hasMonitor = false;
      sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
        hasMonitor |= sim::has<sim::metadata::PersistentMonitor>(function);
      });
      if (hasMonitor)
        slotWatches = LLVM::LoadOp::create(
            builder, location, pointer,
            fieldGEP(builder, location, control, controlType, 4), 0);
    }
    auto loadPostponedHooks = [&] {
      Value hooks = LLVM::LoadOp::create(builder, location, builder.getI8Type(),
                                         postponedHooksAddress, 1);
      return arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, hooks,
          llvmConstant(builder, location, builder.getI8Type(), 0));
    };
    // Only design dump tasks arm the byte, and the exclusive loop runs no
    // runtime work without returning first (every handoff and checkpoint
    // leaves `run`; dump tasks always run at a runtime checkpoint, see
    // NativeSchedulePasses.cpp admitActor), so it reads the byte once per
    // entry: a loop-invariant test instead of a load at each slot end. Only the
    // hook itself can clear the byte meanwhile (the last file closed); the loop
    // then leaves, and the runtime re-enters it with a transient handoff. The
    // shared loop drains runtime work, which may arm or clear it, every slot.
    Value entryPostponedHooks;
    // A guarded read owner can enqueue a source NBA inside the clock loop.
    // Its same-slot drain can arm and clear the byte without leaving run_until.
    if (postponedHooks && !sharedPeriodic &&
        !(vpi.requiresPublicationGuards() && !vpi.allowsWrite()))
      entryPostponedHooks = loadPostponedHooks();
    // Direct periodic forwarding elides checkpoint-only driver writes in the
    // hot loop. Reconstruct both canonical planes before runtime callbacks,
    // the end-of-slot dump or asynchronous Tier-2 intervention observe them.
    auto reconstructAliasDrivers = [&] {
      // Shared read execution maintains both the physical contribution and
      // resolved value. An unprojected edge may have stopped before its copy.
      if (conditionalViews)
        return;
      constexpr auto handoffState = schedule::StatePlane::Value;
      for (const NativePeriodicAlias &alias : periodicAliases) {
        auto source = llvm::find_if(periodicClocks, [&](const auto &clock) {
          return clock.getStaticState() == alias.getSourceStaticState() &&
                 clock.getBitOffset() == alias.getSourceBitOffset();
        });
        if (source == periodicClocks.end())
          continue;
        Value sourceByte =
            schedule::NativeStateLoadOp::create(
                builder, location, builder.getI8Type(), handoffState, Value{},
                source->getBitOffset() / 8, 1)
                ->getResult(0);
        uint8_t sourceMask = uint8_t{1} << (source->getBitOffset() % 8);
        Value sourceBits = arith::AndIOp::create(
            builder, location, sourceByte,
            llvmConstant(builder, location, builder.getI8Type(), sourceMask));
        Value sourceSet = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, sourceBits,
            llvmConstant(builder, location, builder.getI8Type(), 0));
        Value driverByte =
            schedule::NativeStateLoadOp::create(
                builder, location, builder.getI8Type(), handoffState, Value{},
                alias.getDriverBitOffset() / 8, 1)
                ->getResult(0);
        uint8_t driverMask = uint8_t{1} << (alias.getDriverBitOffset() % 8);
        Value driverSet = arith::OrIOp::create(
            builder, location, driverByte,
            llvmConstant(builder, location, builder.getI8Type(), driverMask));
        Value driverValue = arith::SelectOp::create(
            builder, location, sourceSet, driverSet,
            arith::AndIOp::create(
                builder, location, driverByte,
                llvmConstant(builder, location, builder.getI8Type(),
                             static_cast<uint8_t>(~driverMask))));
        schedule::NativeStateStoreOp::create(builder, location, driverValue,
                                             handoffState, Value{},
                                             alias.getDriverBitOffset() / 8, 1);
        Value driverUnknown =
            schedule::NativeStateLoadOp::create(
                builder, location, builder.getI8Type(), stateUnknown, Value{},
                alias.getDriverBitOffset() / 8, 1)
                ->getResult(0);
        schedule::NativeStateStoreOp::create(
            builder, location,
            arith::AndIOp::create(
                builder, location, driverUnknown,
                llvmConstant(builder, location, builder.getI8Type(),
                             static_cast<uint8_t>(~driverMask))),
            stateUnknown, Value{}, alias.getDriverBitOffset() / 8, 1);
      }
    };
    auto postponedHooksActive = [&]() -> Value {
      return entryPostponedHooks ? entryPostponedHooks : loadPostponedHooks();
    };
    // IEEE 1800-2023 4.4.2.9, 21.2.3: a $monitor displays at the end of a time
    // slot in which one of its arguments changed value. When a waiting monitor
    // is all that the byte stands for, compare the state that its arguments
    // read, as talos_rt_monitor_due_unlocked does, and continue at `next` if
    // nothing differs. Otherwise the insertion point is where the runtime ends
    // the slot.
    auto emitSlotWatches = [&](Block *next) {
      Type watchesType =
          LLVM::LLVMStructType::getLiteral(context, {i32, i32, pointer});
      Type watchType =
          LLVM::LLVMStructType::getLiteral(context, {pointer, i64, i64});
      Block *compare = new Block, *test = new Block, *advance = new Block,
            *due = new Block;
      for (Block *block : {compare, test, advance, due})
        run.getBody().push_back(block);
      Value hooks = LLVM::LoadOp::create(builder, location, builder.getI8Type(),
                                         postponedHooksAddress, 1);
      Value onlyMonitor = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, hooks,
          llvmConstant(builder, location, builder.getI8Type(),
                       TALOS_RT_POSTPONED_HOOK_MONITOR));
      Value pending = LLVM::LoadOp::create(
          builder, location, i32,
          fieldGEP(builder, location, slotWatches, watchesType, 0), 4);
      Value none = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, pending,
          llvmConstant(builder, location, i32, 0));
      Value comparable =
          arith::AndIOp::create(builder, location, onlyMonitor, none);
      cf::CondBranchOp::create(builder, location, comparable, compare,
                               ValueRange{}, due, ValueRange{});

      builder.setInsertionPointToStart(compare);
      Value count = LLVM::LoadOp::create(
          builder, location, i32,
          fieldGEP(builder, location, slotWatches, watchesType, 1), 4);
      Value entries = LLVM::LoadOp::create(
          builder, location, pointer,
          fieldGEP(builder, location, slotWatches, watchesType, 2), 8);
      Value end = LLVM::GEPOp::create(builder, location, pointer, watchType,
                                      entries, ArrayRef<LLVM::GEPArg>{count});
      Value cursor = test->addArgument(pointer, location);
      cf::BranchOp::create(builder, location, test, ValueRange{entries});

      builder.setInsertionPointToStart(test);
      Value done = LLVM::ICmpOp::create(builder, location,
                                        LLVM::ICmpPredicate::eq, cursor, end);
      cf::CondBranchOp::create(builder, location, done, next, ValueRange{},
                               advance, ValueRange{});

      builder.setInsertionPointToStart(advance);
      Value address = LLVM::LoadOp::create(
          builder, location, pointer,
          fieldGEP(builder, location, cursor, watchType, 0), 8);
      Value mask = LLVM::LoadOp::create(
          builder, location, i64,
          fieldGEP(builder, location, cursor, watchType, 1), 8);
      Value expected = LLVM::LoadOp::create(
          builder, location, i64,
          fieldGEP(builder, location, cursor, watchType, 2), 8);
      Value word = LLVM::LoadOp::create(builder, location, i64, address, 1);
      Value current = arith::AndIOp::create(builder, location, word, mask);
      Value same = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, current, expected);
      Value following =
          LLVM::GEPOp::create(builder, location, pointer, watchType, cursor,
                              ArrayRef<LLVM::GEPArg>{1});
      cf::CondBranchOp::create(builder, location, same, test,
                               ValueRange{following}, due, ValueRange{});
      builder.setInsertionPointToStart(due);
    };
    // End the current slot, then continue at `next`. The shared loop keeps
    // its forwarding drivers current; the exclusive one restores them first.
    // `skip`, tested only once the byte is set, defers the slot's end.
    auto emitPostponedSlot = [&](Block *next,
                                 llvm::function_ref<Value()> skip = {}) {
      Block *runHooks = new Block;
      run.getBody().push_back(runHooks);
      cf::CondBranchOp::create(builder, location, postponedHooksActive(),
                               runHooks, ValueRange{}, next, ValueRange{});
      builder.setInsertionPointToStart(runHooks);
      if (skip) {
        Block *endSlot = new Block;
        run.getBody().push_back(endSlot);
        cf::CondBranchOp::create(builder, location, skip(), next, ValueRange{},
                                 endSlot, ValueRange{});
        builder.setInsertionPointToStart(endSlot);
      }
      if (slotWatches)
        emitSlotWatches(next);
      if (!sharedPeriodic)
        reconstructAliasDrivers();
      Value status =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerPostponedSlotAot),
              ValueRange{runEntry->getArgument(1)})
              .getResult();
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, status,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      if (!entryPostponedHooks) {
        cf::CondBranchOp::create(builder, location, ok, next, ValueRange{},
                                 afterStep, ValueRange{status});
        return;
      }
      // The hook closed the last dump file: stop testing the stale entry
      // value. Leave as a transient handoff; the next entry reads zero.
      Block *stillArmed = new Block;
      run.getBody().push_back(stillArmed);
      cf::CondBranchOp::create(builder, location, ok, stillArmed, ValueRange{},
                               afterStep, ValueRange{status});
      builder.setInsertionPointToStart(stillArmed);
      cf::CondBranchOp::create(
          builder, location, loadPostponedHooks(), next, ValueRange{},
          afterStep,
          ValueRange{
              llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE)});
    };
    Value terminationSlot = LLVM::AddressOfOp::create(
        builder, location, pointer, periodicTerminationName);
    LLVM::StoreOp::create(builder, location, preparedTerminationAddress,
                          terminationSlot, 8);
    LLVM::StoreOp::create(builder, location, runEntry->getArgument(1),
                          LLVM::AddressOfOp::create(builder, location, pointer,
                                                    terminationContextName),
                          8);
    Value preparedTermination = LLVM::LoadOp::create(
        builder, location, i32, preparedTerminationAddress, 4);
    Value alreadyStopping = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, preparedTermination,
        llvmConstant(builder, location, i32, 0));
    Value enterHotLoop = arith::XOrIOp::create(
        builder, location, alreadyStopping,
        llvmConstant(builder, location, builder.getI1Type(), 1));
    // From here on, allocation leaves reclamation to designated collection
    // points: those of this loop and the runtime's own slot boundaries.
    LLVM::CallOp::create(
        builder, location, TypeRange{i32},
        getNativeRuntimeCallee(context, NativeRuntimeEntry::GcDesignate),
        ValueRange{runEntry->getArgument(1)});
    cf::CondBranchOp::create(builder, location, enterHotLoop, promote,
                             ValueRange{}, handoff,
                             ValueRange{llvmConstant(builder, location, i32,
                                                     TALOS_RT_AOT_CHECKPOINT)});

    builder.setInsertionPointToStart(promote);
    // Close the handoff slot before the loop advances time; a shared loop
    // seeding initial owners closes it in its drain instead.
    Block *promoted = loop;
    auto promotedSlotEnd = [&] {
      if (postponedHooks && promoted == loop) {
        promoted = new Block;
        run.getBody().push_back(promoted);
      }
      return promoted;
    };
    // Synthetic region kernels do not have a source coroutine whose initial
    // activation can run during bootstrap. Seed exactly those combinational
    // owners once; clocked and ordinary always-process bodies were already
    // evaluated by the generic time-zero drain and must not be replayed.
    APInt initialMask(ownerCount, 0);
    llvm::StringMap<SmallVector<unsigned, 1>> directsByWrapper;
    for (auto [index, direct] : llvm::enumerate(directFragments))
      directsByWrapper[direct.wrapper].push_back(index);
    for (auto [index, executor] : llvm::enumerate(mergedExecutors)) {
      auto candidates = directsByWrapper.find(executor);
      if (candidates == directsByWrapper.end())
        continue;
      auto direct = llvm::find_if(
          candidates->second, [&, &index = index](unsigned candidate) {
            return directFragments[candidate].actorSlot ==
                       mergedFragments[index].actor_slot &&
                   directFragments[candidate].continuation ==
                       mergedFragments[index].continuation;
          });
      if (direct != candidates->second.end() &&
          directFragments[*direct].initialActivation)
        initialMask.setBit(mergedFragments[index].bit);
    }
    if (initialMask != 0) {
      updateReadyMask(builder, location, schedule::ReadySet::Ingress,
                      readyLayout, initialMask);
      // Re-establish combinational quiescence before the first generated
      // clock edge. The runtime cold prefix may end immediately after a
      // clocked reset continuation; deferring these level-sensitive owners
      // until the first edge lets clocked logic sample stale canonical nets.
      Value initialStatus = dispatch();
      Value initialized = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, initialStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, initialized,
                               sharedPeriodic ? drainSlot : promotedSlotEnd(),
                               ValueRange{}, afterStep,
                               ValueRange{initialStatus});
    } else {
      expireGrant();
      cf::BranchOp::create(builder, location, promotedSlotEnd());
    }
    if (promoted != loop) {
      builder.setInsertionPointToStart(promoted);
      emitPostponedSlot(loop);
    }

    builder.setInsertionPointToStart(loop);
    // Hand back the entire calendar before changing time or any clock.
    // Bitwise negation maps both X and Z to X (lrm-2023.txt:18186-18196).
    for (auto [state, bit] : mutableClocks) {
      if (!stateLayout.findBound(state)->fourState)
        continue;
      Value unknown = schedule::NativeStateLoadOp::create(
                          builder, location, builder.getI8Type(), stateUnknown,
                          Value{}, bit / 8, 1)
                          ->getResult(0);
      Value mask = llvmConstant(builder, location, builder.getI8Type(),
                                uint8_t{1} << (bit % 8));
      Value masked = arith::AndIOp::create(builder, location, unknown, mask);
      Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
      Value known = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, masked, zero);
      Block *next = new Block;
      run.getBody().push_back(next);
      cf::CondBranchOp::create(
          builder, location, known, next, ValueRange{}, handoff,
          ValueRange{
              llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE)});
      builder.setInsertionPointToStart(next);
    }
    Value nextTime = LLVM::LoadOp::create(builder, location, i64, nextEdges, 8);
    for (uint32_t index = 1; index != periodicClocks.size(); ++index) {
      Value candidate =
          LLVM::LoadOp::create(builder, location, i64,
                               byteGEP(builder, location, nextEdges,
                                       uint64_t{index} * sizeof(uint64_t)),
                               8);
      Value earlier = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, candidate, nextTime);
      nextTime = arith::SelectOp::create(builder, location, earlier, candidate,
                                         nextTime);
    }
    // Runtime continuations can install a new positive delay while the clock
    // bindings stay installed. Reload its exact deadline (LRM 9.4.1).
    Value runtimeDeadline = preparedDeadline;
    if (sharedPeriodic)
      runtimeDeadline = LLVM::LoadOp::create(
          builder, location, i64,
          fieldGEP(builder, location, control, controlType, 2), 8);
    // On a tie the shared loop takes all due clock sources first in
    // Active (IEEE 1800-2023 4.7). The ordinary shared dispatcher drains
    // runtime work and rechecks generated ingress before the NBA barrier
    // (4.4.2.2-4, 4.5, 4.6). An exclusive loop has no such cut.
    auto due = sharedPeriodic ? arith::CmpIPredicate::ult
                              : arith::CmpIPredicate::ule;
    Value runtimeDue = arith::CmpIOp::create(builder, location, due,
                                             runtimeDeadline, nextTime);
    step->addArgument(i64, location);
    if (sharedPeriodic) {
      cf::CondBranchOp::create(builder, location, runtimeDue, runtimeSlot,
                               ValueRange{}, step, ValueRange{nextTime});
      builder.setInsertionPointToStart(runtimeSlot);
      LLVM::StoreOp::create(builder, location, runtimeDeadline,
                            preparedTimeAddress, 8);
      cf::BranchOp::create(builder, location, drainSlot);
    } else {
      cf::CondBranchOp::create(
          builder, location, runtimeDue, handoff,
          ValueRange{llvmConstant(builder, location, i32,
                                  TALOS_RT_AOT_TIMED_CHECKPOINT)},
          step, ValueRange{nextTime});
    }

    // Designated collection points: between time slots no activation runs, so
    // the heap may reclaim there (IEEE 1800-2023 8.29 leaves the timing of
    // reclamation to the implementation). Every clock edge and every slot end
    // gets one; schedule-thin-gc-collections keeps one per clock cycle.
    auto emitCollection = [&](Block *next, Value edge,
                              std::optional<unsigned> clockIndex,
                              uint64_t period, bool posedge) {
      auto collection = schedule::NativeGCCollectOp::create(
          builder, location, i32, runEntry->getArgument(1), edge,
          clockIndex ? builder.getI32IntegerAttr(*clockIndex) : IntegerAttr(),
          clockIndex ? builder.getI64IntegerAttr(period) : IntegerAttr(),
          posedge ? builder.getUnitAttr() : UnitAttr());
      Value collected = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, collection.getStatus(),
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, collected, next, ValueRange{},
                               afterStep, ValueRange{collection.getStatus()});
    };
    auto emitEdgeCollection = [&](Value edge, unsigned clockIndex,
                                  uint64_t period, bool posedge) {
      // Keep the continuation next to its block, in loop order.
      Block *next = new Block;
      run.getBody().getBlocks().insert(
          std::next(Region::iterator(builder.getInsertionBlock())), next);
      emitCollection(next, edge, clockIndex, period, posedge);
      builder.setInsertionPointToStart(next);
    };

    builder.setInsertionPointToStart(step);
    if (stepPublishedAddress)
      LLVM::StoreOp::create(builder, location, step->getArgument(0),
                            stepPublishedAddress, 8);
    Value quiet;
    Block *quietEnd = nullptr;
    auto sampledRanges = getSampledRangeLayout(module, stateLayout.bitCount);
    if (mlir::failed(sampledRanges))
      return mlir::failure();
    // A sampled value is the one from before the first change of the time step
    // (IEEE 1800-2023 4.4.2.1, 16.5.1). The exclusive loop reaches the runtime
    // in the middle of a step, at a checkpoint, so it keeps the values here as
    // well. Without sampled values, it only advances the time.
    if (sharedPeriodic || !sampledRanges->empty()) {
      Block *toggle = new Block;
      run.getBody().push_back(toggle);
      if (grant) {
        auto *ask = new Block, *decided = new Block;
        auto *before = new Block, *local = new Block, *enterSlot = new Block;
        quietEnd = new Block;
        for (Block *block : {before, ask, decided, local, enterSlot, quietEnd})
          run.getBody().push_back(block);
        Type flag = builder.getI1Type();
        quiet = decided->addArgument(flag, location);
        // A quiet edge bypasses the runtime cut. Even a cached grant
        // cannot cover a slot with a deadline of its own (4.5).
        Value no = llvmConstant(builder, location, flag, 0);
        Value alone = arith::CmpIOp::create(builder, location,
                                             arith::CmpIPredicate::ult,
                                             step->getArgument(0),
                                             runtimeDeadline);
        cf::CondBranchOp::create(builder, location, alone, before,
                                 ValueRange{}, decided, ValueRange{no});
        builder.setInsertionPointToStart(before);
        Value expired =
            LLVM::LoadOp::create(builder, location, flag, stale, 1);
        Value granted =
            LLVM::LoadOp::create(builder, location, flag, grant, 1);
        cf::CondBranchOp::create(builder, location, expired, ask, ValueRange{},
                                 decided, ValueRange{granted});
        // This edge is strictly before the runtime's next deadline, and
        // simulation time has not advanced yet (4.5).
        builder.setInsertionPointToStart(ask);
        Value mode = LLVM::CallOp::create(builder, location, TypeRange{i32},
                                          periodicQuietName,
                                          ValueRange{runEntry->getArgument(1)})
                         .getResult();
        Value zero = llvmConstant(builder, location, i32, 0);
        granted = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, mode, zero);
        LLVM::StoreOp::create(builder, location, granted, grant, 1);
        LLVM::StoreOp::create(builder, location, no, stale, 1);
        cf::BranchOp::create(builder, location, decided, ValueRange{granted});
        builder.setInsertionPointToStart(decided);
        cf::CondBranchOp::create(builder, location, quiet, local, enterSlot);
        builder.setInsertionPointToStart(local);
        LLVM::StoreOp::create(builder, location, step->getArgument(0),
                              preparedTimeAddress, 8);
        cf::BranchOp::create(builder, location, toggle);
        builder.setInsertionPointToStart(enterSlot);
      }
      auto capture = makePeriodicSampleCopy(module, stateLayout.bitCount);
      if (mlir::failed(capture))
        return mlir::failure();
      SmallVector<Value> args{runEntry->getArgument(1), step->getArgument(0)};
      StringRef enter =
          getNativeRuntimeSymbol(NativeRuntimeEntry::SchedulerEnterPeriodicAot);
      if (*capture) {
        enter = getNativeRuntimeSymbol(
            NativeRuntimeEntry::SchedulerEnterSampledPeriodicAot);
        args.push_back(LLVM::AddressOfOp::create(
            builder, location, pointer, "__talos_execution_descriptor_v1"));
        args.push_back(LLVM::AddressOfOp::create(builder, location, pointer,
                                                 (*capture).getSymName()));
      }
      Value entered =
          LLVM::CallOp::create(builder, location, TypeRange{i32},
                               SymbolRefAttr::get(context, enter), args)
              .getResult();
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, entered,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, ok, toggle, ValueRange{},
                               afterStep, ValueRange{entered});
      builder.setInsertionPointToStart(toggle);
    } else {
      LLVM::StoreOp::create(builder, location, step->getArgument(0),
                            preparedTimeAddress, 8);
    }
    Value hasIngress = llvmConstant(builder, location, builder.getI1Type(), 0);
    SmallVector<Value> directReady(allOwners.getNumWords(),
                                   llvmConstant(builder, location, i64, 0));
    auto recordClockCoverage = [&](const NativePeriodicClock &clock,
                                   Value enabled) {
      if (clock.getCoveragePoints().empty())
        return;
      Value flag = arith::ExtUIOp::create(builder, location, i32, enabled);
      for (uint64_t point : clock.getCoveragePoints())
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(context,
                                   NativeRuntimeEntry::CoveragePointHit),
            ValueRange{runEntry->getArgument(1),
                       llvmConstant(builder, location, i64, point), flag});
    };
    auto publishRuntimeClockBit = [&](uint32_t staticState,
                                      uint64_t absoluteBit, Value oldSet,
                                      Value newSet) -> LogicalResult {
      if (!staticFanoutPlan.runtimeTransitionStates.contains(staticState)) {
        noteUnreportedWrite(staticState, TALOS_RT_UNREPORTED_CLOCK);
        return success();
      }
      const auto *bound = stateLayout.findBound(staticState);
      if (!bound || absoluteBit < bound->offset ||
          absoluteBit - bound->offset >= bound->width)
        return module.emitError(
            "runtime-owned periodic observer has an invalid static root");
      Block *skip = nullptr;
      if (quiet) {
        auto *publish = new Block;
        skip = new Block;
        run.getBody().push_back(publish);
        run.getBody().push_back(skip);
        cf::CondBranchOp::create(builder, location, quiet, skip, publish);
        builder.setInsertionPointToStart(publish);
      }
      Value oldValue = arith::ExtUIOp::create(builder, location, i64, oldSet);
      Value newValue = arith::ExtUIOp::create(builder, location, i64, newSet);
      // The loop wakes every direct reader, even without forwarded copies.
      // Keep the existing off-mode choice for identical generated objects.
      bool routed =
          sharedPeriodic && (vpi.allowsRead() || !periodicAliases.empty()) &&
          staticFanoutPlan.runtimeRoutedTransitionStates.contains(staticState);
      StringRef publication = getNativeRuntimeSymbol(
          routed ? NativeRuntimeEntry::SchedulerPeriodicRoutedTransition
                 : NativeRuntimeEntry::SchedulerPeriodicTransition);
      getOrDeclareGeneratedFunction(module, publication,
                                    LLVM::LLVMVoidType::get(context),
                                    {pointer, i32, i64, i64, i64});
      LLVM::CallOp::create(
          builder, location, TypeRange{},
          SymbolRefAttr::get(context, publication),
          ValueRange{
              runEntry->getArgument(1),
              llvmConstant(builder, location, i32, staticState),
              llvmConstant(builder, location, i64, absoluteBit - bound->offset),
              oldValue, newValue});
      if (skip) {
        cf::BranchOp::create(builder, location, skip);
        builder.setInsertionPointToStart(skip);
      }
      return success();
    };
    // A process of the runtime waits for a real change of the bit.
    if (runtimeWaitsForStep) {
      const uint64_t bit = stateLayout.findBound(*stepState)->offset;
      Value mask = llvmConstant(builder, location, builder.getI8Type(),
                                uint8_t{1} << (bit % 8));
      Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
      Value oldByte = schedule::NativeStateLoadOp::create(
                          builder, location, builder.getI8Type(), stateValue,
                          Value{}, bit / 8, 1)
                          ->getResult(0);
      Value newByte = arith::XOrIOp::create(builder, location, oldByte, mask);
      schedule::NativeStateStoreOp::create(builder, location, newByte,
                                           stateValue, Value{}, bit / 8, 1);
      Value oldBit = arith::AndIOp::create(builder, location, oldByte, mask);
      Value newBit = arith::AndIOp::create(builder, location, newByte, mask);
      Value oldSet = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, oldBit, zero);
      Value newSet = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, newBit, zero);
      if (mlir::failed(publishRuntimeClockBit(*stepState, bit, oldSet, newSet)))
        return failure();
    }
    for (auto [clockIndex, clock] : llvm::enumerate(periodicClocks)) {
      Value edgeAddress = byteGEP(builder, location, nextEdges,
                                  uint64_t{clockIndex} * sizeof(uint64_t));
      Value edge = LLVM::LoadOp::create(builder, location, i64, edgeAddress, 8);
      // Inactive domains do not touch clock/alias storage or ready words.
      // Carry the accumulated owner masks across this branch so coincident
      // clocks still union their ingress before any Active owner executes.
      Block *afterClock = nullptr;
      if (periodicClocks.size() != 1) {
        Block *toggleClock = new Block;
        afterClock = new Block;
        run.getBody().push_back(toggleClock);
        run.getBody().push_back(afterClock);
        afterClock->addArgument(builder.getI1Type(), location);
        for (unsigned word = 0; word != directReady.size(); ++word)
          afterClock->addArgument(i64, location);
        SmallVector<Value> unchanged{hasIngress};
        llvm::append_range(unchanged, directReady);
        Value due =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  edge, step->getArgument(0));
        cf::CondBranchOp::create(builder, location, due, toggleClock,
                                 ValueRange{}, afterClock, unchanged);
        builder.setInsertionPointToStart(toggleClock);
      }
      Value due = llvmConstant(builder, location, builder.getI1Type(), 1);
      Value oldByte = schedule::NativeStateLoadOp::create(
                          builder, location, builder.getI8Type(), stateValue,
                          Value{}, clock.getBitOffset() / 8, 1)
                          ->getResult(0);
      uint8_t bitMask = uint8_t{1} << (clock.getBitOffset() % 8);
      Value oldBits = arith::AndIOp::create(
          builder, location, oldByte,
          llvmConstant(builder, location, builder.getI8Type(), bitMask));
      Value oldSet = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, oldBits,
          llvmConstant(builder, location, builder.getI8Type(), 0));
      // The new level lasts until the next edge.
      Value levelTime =
          llvmConstant(builder, location, i64, clock.getHighTime());
      if (clock.getHighTime() != clock.getLowTime())
        levelTime = arith::SelectOp::create(
            builder, location, oldSet,
            llvmConstant(builder, location, i64, clock.getLowTime()),
            levelTime);
      Value lastTime = arith::SubIOp::create(
          builder, location, llvmConstant(builder, location, i64, UINT64_MAX),
          levelTime);
      Value noOverflow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, edge, lastTime);
      Value advancedCandidate =
          arith::AddIOp::create(builder, location, edge, levelTime);
      Value advanced = arith::SelectOp::create(
          builder, location, noOverflow, advancedCandidate,
          llvmConstant(builder, location, i64, UINT64_MAX));
      LLVM::StoreOp::create(
          builder, location,
          arith::SelectOp::create(builder, location, due, advanced, edge),
          edgeAddress, 8);

      Value toggled = arith::XOrIOp::create(
          builder, location, oldByte,
          llvmConstant(builder, location, builder.getI8Type(), bitMask));
      schedule::NativeStateStoreOp::create(
          builder, location,
          arith::SelectOp::create(builder, location, due, toggled, oldByte),
          stateValue, Value{}, clock.getBitOffset() / 8, 1);
      Value newSet = arith::SelectOp::create(
          builder, location, due,
          arith::XOrIOp::create(
              builder, location, oldSet,
              llvmConstant(builder, location, builder.getI1Type(), 1)),
          oldSet);
      uint64_t period =
          llvm::SaturatingAdd(clock.getHighTime(), clock.getLowTime());
      emitEdgeCollection(arith::AndIOp::create(builder, location, due, newSet),
                         clockIndex, period, /*posedge=*/true);
      emitEdgeCollection(arith::AndIOp::create(builder, location, due, oldSet),
                         clockIndex, period, /*posedge=*/false);
      recordClockCoverage(clock, due);
      Block *afterViews = nullptr;
      if (conditionalViews) {
        Block *project = new Block, *original = new Block;
        afterViews = new Block;
        run.getBody().push_back(project);
        run.getBody().push_back(original);
        run.getBody().push_back(afterViews);
        cf::CondBranchOp::create(builder, location, useViews, project,
                                 original);
        builder.setInsertionPointToStart(original);
        const auto *bound = stateLayout.findBound(clock.getStaticState());
        if (!bound || clock.getBitOffset() < bound->offset ||
            clock.getBitOffset() - bound->offset >= bound->width)
          return module.emitError("invalid readable primary clock range");
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeSymbol(NativeRuntimeEntry::PublishReadClock),
                ValueRange{
                    runEntry->getArgument(1),
                    llvmConstant(builder, location, i32, clock.getActorSlot()),
                    llvmConstant(builder, location, i32,
                                 clock.getStaticState()),
                    llvmConstant(builder, location, i64,
                                 clock.getBitOffset() - bound->offset),
                    arith::ExtUIOp::create(builder, location, i64, oldSet),
                    arith::ExtUIOp::create(builder, location, i64, newSet),
                    llvmConstant(builder, location, i32,
                                 staticFanoutPlan.runtimeTransitionStates
                                     .contains(clock.getStaticState()))})
                .getResult();
        Value ok = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, status,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        cf::CondBranchOp::create(builder, location, ok, afterViews,
                                 ValueRange{}, afterStep, ValueRange{status});
        builder.setInsertionPointToStart(project);
      }
      if (mlir::failed(publishRuntimeClockBit(
              clock.getStaticState(), clock.getBitOffset(), oldSet, newSet)))
        return failure();

      bool compactViews = sharedPeriodic && stateLayout.directSubscriberReads &&
                          !stateLayout.retainContinuousHistory &&
                          periodicAliases.size() >= 16;
      llvm::MapVector<uint64_t, uint8_t> viewBytes;
      unsigned viewRun = 0;
      size_t domainIndex = clockIndex;
      auto flushViews = [&] {
        if (!viewBytes.empty()) {
          emitClockViewRun(builder, module, location,
                           Twine("__talos_clock_view_bytes_") +
                               Twine(domainIndex) + "_" + Twine(viewRun++),
                           newSet, viewBytes);
          viewBytes.clear();
        }
      };
      for (const NativePeriodicAlias &alias : periodicAliases) {
        if (alias.getSourceStaticState() != clock.getStaticState() ||
            alias.getSourceBitOffset() != clock.getBitOffset())
          continue;
        // The forwarding driver's canonical plane is not consumed inside the
        // closed generated loop. Keep the resolved net current for model
        // reads, and reconstruct the driver at a runtime/checkpoint handoff.
        // A shared periodic driver enters the runtime every slot, so it also
        // maintains the driver's projection before that slot's drain.
        SmallVector<uint64_t, 2> aliasBits{alias.getTargetBitOffset()};
        if (sharedPeriodic &&
            alias.getDriverBitOffset() != alias.getTargetBitOffset())
          aliasBits.push_back(alias.getDriverBitOffset());
        if (compactViews && !staticFanoutPlan.runtimeTransitionStates.contains(
                                alias.getTargetStaticState())) {
          noteUnreportedWrite(alias.getTargetStaticState(),
                              TALOS_RT_UNREPORTED_CLOCK_COPY);
          for (uint64_t bit : aliasBits)
            viewBytes[bit / 8] |= uint8_t{1} << (bit % 8);
          continue;
        }
        flushViews();
        for (uint64_t bitOffset : aliasBits) {
          Value aliasOld = schedule::NativeStateLoadOp::create(
                               builder, location, builder.getI8Type(),
                               stateValue, Value{}, bitOffset / 8, 1)
                               ->getResult(0);
          uint8_t aliasMask = uint8_t{1} << (bitOffset % 8);
          Value aliasCleared = arith::AndIOp::create(
              builder, location, aliasOld,
              llvmConstant(builder, location, builder.getI8Type(),
                           static_cast<uint8_t>(~aliasMask)));
          Value aliasValue = arith::SelectOp::create(
              builder, location, oldSet, aliasCleared,
              arith::OrIOp::create(builder, location, aliasOld,
                                   llvmConstant(builder, location,
                                                builder.getI8Type(),
                                                aliasMask)));
          Value storedAlias = arith::SelectOp::create(builder, location, due,
                                                      aliasValue, aliasOld);
          schedule::NativeStateStoreOp::create(builder, location, storedAlias,
                                               stateValue, Value{},
                                               bitOffset / 8, 1);
          // Whether `byte` has the alias bit set.
          auto aliasBitSet = [&](Value byte) -> Value {
            Value bits = arith::AndIOp::create(builder, location, byte,
                                               llvmConstant(builder, location,
                                                            builder.getI8Type(),
                                                            aliasMask));
            return arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::ne, bits,
                llvmConstant(builder, location, builder.getI8Type(), 0));
          };
          Value aliasOldSet = aliasBitSet(aliasOld);
          Value aliasNewSet = aliasBitSet(storedAlias);
          if (bitOffset == alias.getTargetBitOffset() &&
              mlir::failed(publishRuntimeClockBit(alias.getTargetStaticState(),
                                                  bitOffset, aliasOldSet,
                                                  aliasNewSet)))
            return failure();
        }
      }

      flushViews();
      if (afterViews) {
        cf::BranchOp::create(builder, location, afterViews);
        builder.setInsertionPointToStart(afterViews);
      }
      const auto &[riseOwners, fallOwners] = clockMasks[clockIndex];
      for (unsigned word = 0; word != allOwners.getNumWords(); ++word) {
        uint64_t riseMask = ownerMaskWord(riseOwners, word);
        uint64_t fallMask = ownerMaskWord(fallOwners, word);
        uint64_t sourceRise =
            conditionalViews
                ? ownerMaskWord(sourceClockMasks[clockIndex].first, word)
                : riseMask;
        uint64_t sourceFall =
            conditionalViews
                ? ownerMaskWord(sourceClockMasks[clockIndex].second, word)
                : fallMask;
        if (!(riseMask | fallMask | sourceRise | sourceFall))
          continue;
        auto maskForEdge = [&](uint64_t rise, uint64_t fall) -> Value {
          Value falling = llvmConstant(builder, location, i64, fall);
          return arith::SelectOp::create(
              builder, location, oldSet, falling,
              llvmConstant(builder, location, i64, rise));
        };
        Value edgeMask = maskForEdge(riseMask, fallMask);
        if (riseMask != sourceRise || fallMask != sourceFall)
          edgeMask =
              arith::SelectOp::create(builder, location, useViews, edgeMask,
                                      maskForEdge(sourceRise, sourceFall));
        Value selected =
            arith::SelectOp::create(builder, location, due, edgeMask,
                                    llvmConstant(builder, location, i64, 0));
        hasIngress = arith::OrIOp::create(
            builder, location, hasIngress,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  selected,
                                  llvmConstant(builder, location, i64, 0)));
        updateEvalReadyWord(builder, location, schedule::ReadySet::Ingress,
                            readyLayout, word, selected);
      }
      const auto &[directRiseOwners, directFallOwners] =
          clockDirectMasks[clockIndex];
      for (unsigned word = 0; word != allOwners.getNumWords(); ++word) {
        uint64_t riseMask = ownerMaskWord(directRiseOwners, word);
        uint64_t fallMask = ownerMaskWord(directFallOwners, word);
        if (riseMask == 0 && fallMask == 0)
          continue;
        Value fall = llvmConstant(builder, location, i64, fallMask);
        Value edgeMask = arith::SelectOp::create(
            builder, location, oldSet, fall,
            llvmConstant(builder, location, i64, riseMask));
        Value selected =
            arith::SelectOp::create(builder, location, due, edgeMask,
                                    llvmConstant(builder, location, i64, 0));
        if (conditionalViews)
          selected =
              arith::SelectOp::create(builder, location, useViews, selected,
                                      llvmConstant(builder, location, i64, 0));
        directReady[word] = arith::OrIOp::create(builder, location,
                                                 directReady[word], selected);
        // The straight-line prefix can stop at a cold checkpoint before its
        // last owner. Keep unconsumed direct owners in the same-slot ready
        // set so the callback's coordinator can finish that edge. Each owner
        // clears only its own bit after execution below; an SSA-only mask
        // silently drops the suffix when control leaves run_until.
        updateEvalReadyWord(builder, location, schedule::ReadySet::Ingress,
                            readyLayout, word, selected);
        hasIngress = arith::OrIOp::create(
            builder, location, hasIngress,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  selected,
                                  llvmConstant(builder, location, i64, 0)));
      }
      if (afterClock) {
        SmallVector<Value> updated{hasIngress};
        llvm::append_range(updated, directReady);
        cf::BranchOp::create(builder, location, afterClock, updated);
        builder.setInsertionPointToStart(afterClock);
        hasIngress = afterClock->getArgument(0);
        for (unsigned word = 0; word != directReady.size(); ++word)
          directReady[word] = afterClock->getArgument(word + 1);
      }
    }
    // This also handles silent edges after checkpoint re-entry. All due
    // clocks and aliases have been updated before skipping dispatch, including
    // coincident edges; a later CDC consumer sees the correct physical levels.
    if (canSkipSilentSlot) {
      // A silent edge still changes its clock: it ends a slot of its own.
      Block *silentSlotEnd = loop;
      if (postponedHooks) {
        silentSlotEnd = new Block;
        run.getBody().push_back(silentSlotEnd);
      }
      Block *silent = silentSlotEnd;
      if (conditionalViews) {
        // An edge that was published may have called a client of the clock,
        // which can ask for a callback or a write in this time slot or before
        // the next edge (IEEE 1800-2023 38.36.2). Only the drain sees that.
        silent = new Block;
        run.getBody().push_back(silent);
        OpBuilder check = OpBuilder::atBlockBegin(silent);
        cf::CondBranchOp::create(check, location, useViews, silentSlotEnd,
                                 drainSlot);
      }
      if (quiet) {
        Block *unquiet = silent;
        silent = new Block;
        run.getBody().push_back(silent);
        OpBuilder check = OpBuilder::atBlockBegin(silent);
        cf::CondBranchOp::create(check, location, quiet, quietEnd, unquiet);
      }
      cf::CondBranchOp::create(builder, location, hasIngress, dispatchStep,
                               ValueRange{}, silent, ValueRange{});
      if (silentSlotEnd != loop) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(silentSlotEnd);
        // In the shared loop, runtime work due at this edge runs after it,
        // in the runtime slot drain, which then ends the slot; dumping here
        // would record a Postponed state before that slot's Active work
        // (4.4.2.9).
        auto runtimeAtEdge = [&]() -> Value {
          Value deadline = LLVM::LoadOp::create(
              builder, location, i64,
              fieldGEP(builder, location, control, controlType, 2), 8);
          return arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ule, deadline,
                                       step->getArgument(0));
        };
        if (sharedPeriodic)
          emitPostponedSlot(loop, runtimeAtEdge);
        else
          emitPostponedSlot(loop);
      }
    } else {
      cf::BranchOp::create(builder, location, dispatchStep);
    }

    builder.setInsertionPointToStart(dispatchStep);
    Value stepFourStateFallback = LLVM::AddressOfOp::create(
        builder, location, pointer, evalStepFourStateFallbackName);
    auto resetStepFourStateTracking = [&] {
      LLVM::StoreOp::create(
          builder, location,
          llvmConstant(builder, location, builder.getI8Type(), 0),
          stepFourStateFallback, 1);
      for (uint32_t word = 0; word != nbaTaintWordCount; ++word)
        storeMaskWord(builder, location,
                      llvmConstant(builder, location, i64, 0),
                      schedule::EvalMask::StepFourStateNBARoots, word);
    };
    // The compressed single-clock path below has a structurally separate
    // trusted two-state block. Keep transient four-state accounting out of
    // that block entirely; it is initialized only when routing through the
    // hybrid prefix. General coincident-clock dispatch still shares one
    // coordinator entry, so retain its common initialization here.
    if (!canCompressSilentFall || directOwnerRecords.empty())
      resetStepFourStateTracking();
    if (conditionalViews && !directOwnerRecords.empty()) {
      // A source-only clock capture cannot enter a client before the NBA
      // cut. Only a clean model takes this fixed Active prefix. Otherwise
      // the original ingress bits route each actor through its writer guard.
      if (native::has<native::DebugTiming>(module))
        llvm::errs() << "talos read clock capture prefix: owners="
                     << directOwnerRecords.size() << '\n';
      // A shared calendar can owe the runtime an Active or Postponed event
      // even when none of its generated owners woke. Drain that slot without
      // scanning a capture prefix or entering an empty eval coordinator.
      if (!canSkipSilentSlot) {
        auto *active = new Block;
        run.getBody().push_back(active);
        cf::CondBranchOp::create(builder, location, hasIngress, active,
                                 drainSlot);
        builder.setInsertionPointToStart(active);
      }
      // A different clock can wake other generated work while all of the
      // captures in this prefix remain idle.
      Value directBits = llvmConstant(builder, location, i64, 0);
      for (unsigned word = 0; word != directOwnerMask.getNumWords(); ++word)
        if (ownerMaskWord(directOwnerMask, word))
          directBits = arith::OrIOp::create(builder, location, directBits,
                                            directReady[word]);
      Value directPending = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, directBits,
          llvmConstant(builder, location, i64, 0));
      Value fast = LLVM::LoadOp::create(
          builder, location, i32,
          LLVM::AddressOfOp::create(builder, location, pointer,
                                    "__talos_static_specialization_fast_v1"),
          4);
      Value clean =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                fast, llvmConstant(builder, location, i32, 0));
      Block *prefix = new Block;
      run.getBody().push_back(prefix);
      cf::CondBranchOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, clean, directPending),
          prefix, executeStep);
      builder.setInsertionPointToStart(prefix);
    }
    if (sharedPeriodic && vpi.requiresPublicationGuards() &&
        vpi.allowsWrite() && !directOwnerRecords.empty()) {
      // The direct sequence calls clean bodies. Leave a slot with a revoked
      // owner to the dispatcher, which finds every owner still in the ingress
      // set and sends the revoked ones to their source routes. The runtime
      // does not enter an exclusive loop while an owner is revoked.
      APInt directRecords(mergedFragments.size(), 0);
      for (unsigned recordIndex : directOwnerRecords)
        directRecords.setBit(recordIndex);
      Value revokedTable = LLVM::AddressOfOp::create(builder, location, pointer,
                                                     evalRevokedOwnersName);
      Value revoked = llvmConstant(builder, location, i64, 0);
      for (unsigned word = 0; word != directRecords.getNumWords(); ++word) {
        uint64_t mask = directRecords.getRawData()[word];
        if (!mask)
          continue;
        Value bits =
            LLVM::LoadOp::create(builder, location, i64,
                                 byteGEP(builder, location, revokedTable,
                                         uint64_t{word} * sizeof(uint64_t)),
                                 8);
        revoked = arith::OrIOp::create(
            builder, location, revoked,
            arith::AndIOp::create(builder, location, bits,
                                  llvmConstant(builder, location, i64, mask)));
      }
      Value guarded = arith::AndIOp::create(
          builder, location, hasIngress,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                revoked,
                                llvmConstant(builder, location, i64, 0)));
      Block *direct = new Block;
      run.getBody().push_back(direct);
      cf::CondBranchOp::create(builder, location, guarded, executeStep, direct);
      builder.setInsertionPointToStart(direct);
    }

    auto handoffPrioritySignal = [&] {
      if (!prioritySignalHandoff)
        return;
      Block *executeOwner = new Block;
      run.getBody().push_back(executeOwner);
      Value prioritySignalPending =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerPrioritySignalPending),
              ValueRange{runEntry->getArgument(1)})
              .getResult();
      Value mustHandoff = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, prioritySignalPending,
          llvmConstant(builder, location, i32, 0));
      Block *handoff = directHandoff();
      Value checkpoint =
          llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT);
      cf::CondBranchOp::create(builder, location, mustHandoff, handoff,
                               ValueRange{checkpoint}, executeOwner,
                               ValueRange{});
      builder.setInsertionPointToStart(executeOwner);
    };
    // Clock-edge owners are already quiescent with respect to the preceding
    // slot, so invoke them directly and reserve the cttz coordinator for the
    // publications they produce. A bitset keeps coincident-clock dispatch
    // compact while ensuring a shared owner executes exactly once.
    auto directOwnerConsumedMask = [&](unsigned recordIndex) {
      return APInt::getOneBitSet(ownerCount, mergedFragments[recordIndex].bit) |
             ownerSubsumptionMasks[recordIndex];
    };
    auto clearDirectOwner = [&](unsigned recordIndex) {
      // Preserve coordinator fixpoint semantics between owners.  A
      // preceding owner may republish an earlier clock owner; clearing
      // the whole initial mask after the sequence would erase that
      // required retrigger.  Clear only the owner just executed, exactly
      // where the bitset coordinator would consume it. Consume it on a
      // checkpoint return as well: the queued callback owns that activation,
      // so retaining its ingress would replay it after the handoff.
      updateReadyMask(builder, location, schedule::ReadySet::Ingress,
                      readyLayout, directOwnerConsumedMask(recordIndex),
                      /*clear=*/true);
    };
    // Coincident domains share one test when every direct owner has an
    // inductive two-state body. Mixed/path-guarded owners retain the per-owner
    // check below. The owners run once each, in the order of this list, so the
    // shared test holds for an owner unless one before it may write X or Z to
    // the bits it relies on: from known inputs, in four states where it has no
    // two-state body, or where its own path predicate fails. The write sets the
    // pending bit of such an owner, which is tested again just before it runs.
    llvm::BitVector retestDirectOwner(mergedFragments.size());
    if (directOwnerRecords.size() > 1) {
      llvm::StringMap<SmallVector<unsigned, 1>> executorMembers;
      DenseMap<uint32_t, SmallVector<unsigned>> fusionMembers;
      for (auto [index, direct] : llvm::enumerate(directFragments))
        if (direct.fusionGroup != UINT32_MAX)
          fusionMembers[direct.fusionGroup].push_back(index);
      for (auto [index, direct] : llvm::enumerate(directFragments)) {
        auto &members = executorMembers[direct.wrapper];
        if (direct.instanceCoordinator && direct.fusionGroup != UINT32_MAX)
          members.append(fusionMembers[direct.fusionGroup]);
        else
          members.push_back(index);
      }
      NativeUnknownWrites unknownWrites(module);
      NativeUnknownWrites::Writes written;
      for (unsigned recordIndex : directOwnerRecords) {
        bool twoState = !mergedTwoStateExecutors[recordIndex].empty();
        bool pathGuarded =
            pathGuardedOwnerMask[mergedFragments[recordIndex].bit];
        if (twoState && !pathGuarded && !alwaysKnownOwners.test(recordIndex) &&
            written.meets(mergedPromotionRanges[recordIndex]))
          retestDirectOwner.set(recordIndex);
        auto members = executorMembers.find(mergedExecutors[recordIndex]);
        if (members == executorMembers.end())
          written.everywhere = true;
        else
          for (unsigned member : members->second) {
            const NativeDirectFragment &direct = directFragments[member];
            if (twoState && !direct.twoStateBody.empty())
              written.add(unknownWrites.of(direct.twoStateBody));
            if (!twoState || pathGuarded || direct.twoStateBody.empty())
              written.add(unknownWrites.of(direct.body));
          }
      }
      if (native::has<native::DebugTiming>(module))
        llvm::errs() << "talos direct owner proofs: owners="
                     << directOwnerRecords.size()
                     << " retested=" << retestDirectOwner.count() << '\n';
    }
    bool canShareDirectProof =
        canCompressSilentFall ||
        llvm::all_of(directOwnerRecords, [&](unsigned index) {
          return !mergedTwoStateExecutors[index].empty() &&
                 !pathGuardedOwnerMask[mergedFragments[index].bit];
        });
    if (canShareDirectProof && !directOwnerRecords.empty()) {
      // Single-clock ingress is constant; multiple clocks select a subset of
      // the same ranked instance sequence. Test the participating proofs once
      // and keep all per-owner scanners out of the promoted path.
      Block *prepareDirectHybrid = new Block;
      Block *executeDirectHybrid = new Block;
      Block *executeDirectTwoState = new Block;
      Block *afterDirectSequence = new Block;
      run.getBody().push_back(prepareDirectHybrid);
      run.getBody().push_back(executeDirectHybrid);
      run.getBody().push_back(executeDirectTwoState);
      run.getBody().push_back(afterDirectSequence);
      APInt directPromotionMask(ownerCount, 0);
      for (unsigned recordIndex : directOwnerRecords)
        if (!mergedTwoStateExecutors[recordIndex].empty())
          directPromotionMask.setBit(mergedFragments[recordIndex].bit);
      // Without an owner to test, the hybrid sequence below would repeat the
      // promoted one.
      const bool needsHybrid =
          llvm::any_of(directOwnerRecords, [&](unsigned recordIndex) {
            return !mergedTwoStateExecutors[recordIndex].empty() &&
                   !alwaysKnownOwners.test(recordIndex);
          });
      // This ingress sequence checks only its participating owner proofs.
      cf::BranchOp::create(builder, location, prepareDirectHybrid);
      builder.setInsertionPointToStart(prepareDirectHybrid);
      resetStepFourStateTracking();
      Value pendingOwners;
      if (!needsHybrid) {
        pendingOwners = llvmConstant(builder, location, i64, 0);
      } else if (canCompressSilentFall) {
        pendingOwners = maskedMaskWords(
            builder, location, schedule::EvalMask::PromotionPending,
            directPromotionMask & ~pathGuardedOwnerMask);
      } else {
        pendingOwners = llvmConstant(builder, location, i64, 0);
        for (unsigned word = 0; word != directReady.size(); ++word) {
          uint64_t mask = ownerMaskWord(directPromotionMask, word);
          if (!mask)
            continue;
          Value selected =
              arith::AndIOp::create(builder, location, directReady[word],
                                    llvmConstant(builder, location, i64, mask));
          Value pending = arith::AndIOp::create(
              builder, location, selected,
              loadMaskWord(builder, location,
                           schedule::EvalMask::PromotionPending, word));
          pendingOwners =
              arith::OrIOp::create(builder, location, pendingOwners, pending);
        }
      }
      if (needsHybrid) {
        Value directOwnersPromoted = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, pendingOwners,
            llvmConstant(builder, location, i64, 0));
        cf::CondBranchOp::create(builder, location, directOwnersPromoted,
                                 executeDirectTwoState, ValueRange{},
                                 executeDirectHybrid, ValueRange{});
      } else {
        cf::BranchOp::create(builder, location, executeDirectTwoState);
      }
      auto selectDirectOwner = [&](unsigned recordIndex) -> Block * {
        if (canCompressSilentFall)
          return nullptr;
        unsigned bit = mergedFragments[recordIndex].bit;
        Value readyBit = arith::AndIOp::create(
            builder, location, directReady[bit / 64],
            llvmConstant(builder, location, i64, uint64_t{1} << (bit % 64)));
        Value selected = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, readyBit,
            llvmConstant(builder, location, i64, 0));
        Block *executeOwner = new Block;
        Block *nextOwner = new Block;
        run.getBody().push_back(executeOwner);
        run.getBody().push_back(nextOwner);
        cf::CondBranchOp::create(builder, location, selected, executeOwner,
                                 ValueRange{}, nextOwner, ValueRange{});
        builder.setInsertionPointToStart(executeOwner);
        return nextOwner;
      };
      // Where the hybrid sequence below starts with a retested owner.
      DenseMap<unsigned, Block *> hybridOwner;
      builder.setInsertionPointToStart(executeDirectTwoState);
      for (unsigned recordIndex : directOwnerRecords) {
        Block *nextSelectedOwner = selectDirectOwner(recordIndex);
        if (retestDirectOwner.test(recordIndex)) {
          Value pending = maskedMaskWords(
              builder, location, schedule::EvalMask::PromotionPending,
              APInt::getOneBitSet(ownerCount,
                                  mergedFragments[recordIndex].bit));
          Value known = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, pending,
              llvmConstant(builder, location, i64, 0));
          Block *execute = new Block, *hybrid = new Block;
          run.getBody().push_back(execute);
          run.getBody().push_back(hybrid);
          hybridOwner[recordIndex] = hybrid;
          cf::CondBranchOp::create(builder, location, known, execute,
                                   ValueRange{}, hybrid, ValueRange{});
          builder.setInsertionPointToStart(execute);
        }
        handoffPrioritySignal();
        if (mergedTwoStateExecutors[recordIndex].empty()) {
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
        }
        StringRef executor =
            mergedTwoStateExecutors[recordIndex].empty()
                ? StringRef(mergedExecutors[recordIndex])
                : StringRef(mergedTwoStateExecutors[recordIndex]);
        Value status =
            LLVM::CallOp::create(builder, location, TypeRange{i32},
                                 SymbolRefAttr::get(context, executor),
                                 ValueRange{runEntry->getArgument(1)})
                .getResult();
        if (!mergedTwoStateExecutors[recordIndex].empty())
          ::talos::schedule::set<
              ::talos::schedule::Field::EvalProvenTwoStateCall>(
              status.getDefiningOp(), builder.getUnitAttr());
        clearDirectOwner(recordIndex);
        if (directOwnerNeedsStatusCheck(recordIndex)) {
          Block *nextOwner = new Block;
          run.getBody().push_back(nextOwner);
          continueAfterDirectOwner(status, nextOwner, /*pollTermination=*/true);
          builder.setInsertionPointToStart(nextOwner);
        }
        if (nextSelectedOwner) {
          cf::BranchOp::create(builder, location, nextSelectedOwner);
          builder.setInsertionPointToStart(nextSelectedOwner);
        }
      }
      cf::BranchOp::create(builder, location, afterDirectSequence);

      Block *hybridCursor = executeDirectHybrid;
      for (unsigned recordIndex : needsHybrid
                                      ? ArrayRef<unsigned>(directOwnerRecords)
                                      : ArrayRef<unsigned>()) {
        // Consecutive infallible owners share this block. Append each call in
        // source order; restarting at the block front would put the eventual
        // branch before earlier calls and leave an invalid CFG.
        builder.setInsertionPointToEnd(hybridCursor);
        if (Block *entry = hybridOwner.lookup(recordIndex)) {
          cf::BranchOp::create(builder, location, entry);
          hybridCursor = entry;
          builder.setInsertionPointToEnd(hybridCursor);
        }
        Block *nextSelectedOwner = selectDirectOwner(recordIndex);
        handoffPrioritySignal();
        const bool alwaysKnown = alwaysKnownOwners.test(recordIndex);
        if (alwaysKnown || mergedTwoStateExecutors[recordIndex].empty()) {
          if (!alwaysKnown) {
            LLVM::StoreOp::create(
                builder, location,
                llvmConstant(builder, location, builder.getI8Type(), 1),
                stepFourStateFallback, 1);
            if (ownerMayTaintNBA(recordIndex))
              markOwnerNBATaint(recordIndex);
          }
          auto call = LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              SymbolRefAttr::get(
                  context, alwaysKnown ? mergedTwoStateExecutors[recordIndex]
                                       : mergedExecutors[recordIndex]),
              ValueRange{runEntry->getArgument(1)});
          if (alwaysKnown)
            schedule::set<schedule::Field::EvalProvenTwoStateCall>(
                call, builder.getUnitAttr());
          Value status = call.getResult();
          clearDirectOwner(recordIndex);
          hybridCursor = builder.getInsertionBlock();
          if (directOwnerNeedsStatusCheck(recordIndex)) {
            Block *nextOwner = new Block;
            run.getBody().push_back(nextOwner);
            continueAfterDirectOwner(status, nextOwner,
                                     /*pollTermination=*/true);
            hybridCursor = nextOwner;
          }
          if (nextSelectedOwner) {
            builder.setInsertionPointToEnd(hybridCursor);
            cf::BranchOp::create(builder, location, nextSelectedOwner);
            hybridCursor = nextSelectedOwner;
          }
          continue;
        }
        Block *executeFourState = new Block;
        Block *executeTwoState = new Block;
        Block *nextOwner = new Block;
        run.getBody().push_back(executeFourState);
        run.getBody().push_back(executeTwoState);
        run.getBody().push_back(nextOwner);
        Value kernelReady =
            emitOwnerKernelReady(builder, location, recordIndex,
                                 clockedKernelOwners.contains(recordIndex), promotionSymbols);
        cf::CondBranchOp::create(builder, location, kernelReady,
                                 executeTwoState, ValueRange{},
                                 executeFourState, ValueRange{});
        builder.setInsertionPointToStart(executeFourState);
        LLVM::StoreOp::create(
            builder, location,
            llvmConstant(builder, location, builder.getI8Type(), 1),
            stepFourStateFallback, 1);
        if (ownerMayTaintNBA(recordIndex))
          markOwnerNBATaint(recordIndex);
        Value fourStateStatus =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                SymbolRefAttr::get(context, mergedExecutors[recordIndex]),
                ValueRange{runEntry->getArgument(1)})
                .getResult();
        clearDirectOwner(recordIndex);
        if (directOwnerNeedsStatusCheck(recordIndex)) {
          continueAfterDirectOwner(fourStateStatus, nextOwner,
                                   /*pollTermination=*/true);
        } else {
          cf::BranchOp::create(builder, location, nextOwner);
        }
        builder.setInsertionPointToStart(executeTwoState);
        Value twoStateStatus =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                SymbolRefAttr::get(context,
                                   mergedTwoStateExecutors[recordIndex]),
                ValueRange{runEntry->getArgument(1)})
                .getResult();
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalProvenTwoStateCall>(
            twoStateStatus.getDefiningOp(), builder.getUnitAttr());
        clearDirectOwner(recordIndex);
        if (directOwnerNeedsStatusCheck(recordIndex)) {
          continueAfterDirectOwner(twoStateStatus, nextOwner,
                                   /*pollTermination=*/true);
        } else {
          cf::BranchOp::create(builder, location, nextOwner);
        }
        hybridCursor = nextOwner;
        if (nextSelectedOwner) {
          builder.setInsertionPointToEnd(hybridCursor);
          cf::BranchOp::create(builder, location, nextSelectedOwner);
          hybridCursor = nextSelectedOwner;
        }
      }
      if (needsHybrid) {
        builder.setInsertionPointToEnd(hybridCursor);
        cf::BranchOp::create(builder, location, afterDirectSequence);
      } else {
        executeDirectHybrid->erase();
      }
      builder.setInsertionPointToStart(afterDirectSequence);
    }
    if (!canShareDirectProof)
      for (unsigned recordIndex : directOwnerRecords) {
        handoffPrioritySignal();
        const auto &record = mergedFragments[recordIndex];
        Value selected = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne,
            arith::AndIOp::create(
                builder, location, directReady[record.bit / 64],
                llvmConstant(builder, location, i64,
                             uint64_t{1} << (record.bit % 64))),
            llvmConstant(builder, location, i64, 0));
        Block *executeDirect = new Block;
        Block *nextDirect = new Block;
        run.getBody().push_back(executeDirect);
        run.getBody().push_back(nextDirect);
        cf::CondBranchOp::create(builder, location, selected, executeDirect,
                                 ValueRange{}, nextDirect, ValueRange{});
        builder.setInsertionPointToStart(executeDirect);
        StringRef fourState = mergedExecutors[recordIndex];
        StringRef twoState = mergedTwoStateExecutors[recordIndex];
        if (alwaysKnownOwners.test(recordIndex)) {
          auto call =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, twoState),
                                   ValueRange{runEntry->getArgument(1)});
          schedule::set<schedule::Field::EvalProvenTwoStateCall>(
              call, builder.getUnitAttr());
          clearDirectOwner(recordIndex);
          Block *afterExecute = new Block;
          run.getBody().push_back(afterExecute);
          continueAfterDirectOwner(call.getResult(), afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(afterExecute);
        } else if (!twoState.empty() && twoState != fourState) {
          Block *selectTransientVariant = new Block;
          Block *executeFourState = new Block;
          Block *executeTwoState = new Block;
          Block *afterExecute = new Block;
          run.getBody().push_back(selectTransientVariant);
          run.getBody().push_back(executeFourState);
          run.getBody().push_back(executeTwoState);
          run.getBody().push_back(afterExecute);
          // Check only this active owner's proof. Dormant clock domains may
          // still contain X/Z without slowing down a promoted domain. Reload
          // at each owner, rather than caching a slot-wide certificate: an
          // earlier coincident owner can invalidate a CDC consumer through a
          // blocking publication before that consumer executes. NBA crossings
          // retain the common commit barrier below.
          Value pending = maskedMaskWords(
              builder, location, schedule::EvalMask::PromotionPending,
              APInt::getOneBitSet(ownerCount, record.bit) &
                  ~pathGuardedOwnerMask);
          Value promoted = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, pending,
              llvmConstant(builder, location, i64, 0));
          cf::CondBranchOp::create(builder, location, promoted, executeTwoState,
                                   ValueRange{}, selectTransientVariant,
                                   ValueRange{});
          builder.setInsertionPointToStart(selectTransientVariant);
          Value kernelReady =
              emitOwnerKernelReady(builder, location, recordIndex,
                                   clockedKernelOwners.contains(recordIndex), promotionSymbols);
          cf::CondBranchOp::create(builder, location, kernelReady,
                                   executeTwoState, ValueRange{},
                                   executeFourState, ValueRange{});
          builder.setInsertionPointToStart(executeFourState);
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
          Value fourStateStatus =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, fourState),
                                   ValueRange{runEntry->getArgument(1)})
                  .getResult();
          clearDirectOwner(recordIndex);
          continueAfterDirectOwner(fourStateStatus, afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(executeTwoState);
          Value twoStateStatus =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, twoState),
                                   ValueRange{runEntry->getArgument(1)})
                  .getResult();
          ::talos::schedule::set<
              ::talos::schedule::Field::EvalProvenTwoStateCall>(
              twoStateStatus.getDefiningOp(), builder.getUnitAttr());
          clearDirectOwner(recordIndex);
          continueAfterDirectOwner(twoStateStatus, afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(afterExecute);
        } else {
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
          Value directStatus =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, fourState),
                                   ValueRange{runEntry->getArgument(1)})
                  .getResult();
          clearDirectOwner(recordIndex);
          Block *afterExecute = new Block;
          run.getBody().push_back(afterExecute);
          continueAfterDirectOwner(directStatus, afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(afterExecute);
        }
        cf::BranchOp::create(builder, location, nextDirect);
        builder.setInsertionPointToStart(nextDirect);
      }
    Block *completeStep = new Block;
    completeStep->addArgument(i32, location);
    run.getBody().push_back(completeStep);
    cf::CondBranchOp::create(
        builder, location, hasIngress, executeStep, ValueRange{}, completeStep,
        ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)});

    builder.setInsertionPointToStart(executeStep);
    // One dispatcher owns Active/NBA iteration. Value-domain selection is
    // local to the selected executor, never another model-wide controller.
    Value stepStatus = dispatch(quiet);
    cf::BranchOp::create(builder, location, completeStep,
                         ValueRange{stepStatus});

    builder.setInsertionPointToStart(completeStep);
    Value completedStatus = completeStep->getArgument(0);
    if (sharedPeriodic) {
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, completedStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      Block *settle = drainSlot;
      Block *localDone = nullptr;
      if (quiet) {
        settle = new Block;
        localDone = new Block;
        run.getBody().push_back(settle);
        run.getBody().push_back(localDone);
      }
      cf::CondBranchOp::create(builder, location, ok, settle, ValueRange{},
                               afterStep, ValueRange{completedStatus});
      if (quiet) {
        builder.setInsertionPointToStart(settle);
        cf::CondBranchOp::create(builder, location, quiet, quietEnd, drainSlot);
        builder.setInsertionPointToStart(quietEnd);
        Value ended =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeSymbol(NativeRuntimeEntry::PeriodicQuietEnd),
                ValueRange{runEntry->getArgument(1)})
                .getResult();
        Value zero = llvmConstant(builder, location, i32, 0);
        Value done = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, ended, zero);
        cf::CondBranchOp::create(builder, location, done, localDone, drainSlot);
      }
      builder.setInsertionPointToStart(drainSlot);
      Value drained =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerDrainPeriodicAot),
              ValueRange{runEntry->getArgument(1), control})
              .getResult();
      Value drainedOK = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, drained,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      Value terminated = LLVM::LoadOp::create(builder, location, i32,
                                              preparedTerminationAddress, 4);
      Value running = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, terminated,
          llvmConstant(builder, location, i32, 0));
      Block *collectSlot = new Block;
      run.getBody().push_back(collectSlot);
      cf::CondBranchOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, drainedOK, running),
          collectSlot, ValueRange{}, afterStep, ValueRange{drained});
      builder.setInsertionPointToStart(collectSlot);
      if (quiet) {
        expireGrant();
        cf::BranchOp::create(builder, location, localDone);
        builder.setInsertionPointToStart(localDone);
      }
      emitCollection(loop, Value(), std::nullopt, 0, /*posedge=*/false);
    } else {
      Value stepOK = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, completedStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      // Successful preparation owns the context lock for this entire loop.
      declareNativeRuntime(module, NativeRuntimeEntry::PeriodicHandoffPending);
      Value handoffPending =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::PeriodicHandoffPending),
              ValueRange{runEntry->getArgument(1)})
              .getResult();
      Value noRuntimeHandoff = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, handoffPending,
          llvmConstant(builder, location, i32, 0));
      Value continueGenerated =
          arith::AndIOp::create(builder, location, stepOK, noRuntimeHandoff);
      Value runtimeHandoffStatus = arith::SelectOp::create(
          builder, location, stepOK,
          llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE),
          completedStatus);
      Block *collectSlot = new Block;
      run.getBody().push_back(collectSlot);
      Block *slotEnd = collectSlot;
      if (postponedHooks) {
        slotEnd = new Block;
        run.getBody().push_back(slotEnd);
      }
      cf::CondBranchOp::create(builder, location, continueGenerated, slotEnd,
                               ValueRange{}, afterStep,
                               ValueRange{runtimeHandoffStatus});
      if (slotEnd != collectSlot) {
        builder.setInsertionPointToStart(slotEnd);
        emitPostponedSlot(collectSlot);
      }
      builder.setInsertionPointToStart(collectSlot);
      emitCollection(canCompressSilentFall ? silentFall : loop, Value(),
                     std::nullopt, 0, /*posedge=*/false);
    }

    if (canCompressSilentFall) {
      // A falling phase with no physical fanout is not an event region. It may
      // be compressed into the generated run_until loop provided no runtime
      // deadline occurs at or before that edge.
      builder.setInsertionPointToStart(silentFall);
      if (postponedHooks) {
        // While dumping, the fall is a slot of its own: take it through the
        // loop, which ends it in the postponed hook.
        Block *compressFall = new Block;
        run.getBody().push_back(compressFall);
        cf::CondBranchOp::create(builder, location, postponedHooksActive(),
                                 loop, ValueRange{}, compressFall,
                                 ValueRange{});
        builder.setInsertionPointToStart(compressFall);
      }
      Value fallTime =
          LLVM::LoadOp::create(builder, location, i64, nextEdges, 8);
      Value runtimeAtFall =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                                preparedDeadline, fallTime);
      cf::CondBranchOp::create(
          builder, location, runtimeAtFall, handoff,
          ValueRange{llvmConstant(builder, location, i32,
                                  TALOS_RT_AOT_TIMED_CHECKPOINT)},
          advanceSilentFall, ValueRange{});

      builder.setInsertionPointToStart(advanceSilentFall);
      const NativePeriodicClock &clock = periodicClocks.front();
      recordClockCoverage(
          clock, llvmConstant(builder, location, builder.getI1Type(), 1));
      Value source = schedule::NativeStateLoadOp::create(
                         builder, location, builder.getI8Type(), stateValue,
                         Value{}, clock.getBitOffset() / 8, 1)
                         ->getResult(0);
      uint8_t sourceMask = uint8_t{1} << (clock.getBitOffset() % 8);
      schedule::NativeStateStoreOp::create(
          builder, location,
          arith::AndIOp::create(
              builder, location, source,
              llvmConstant(builder, location, builder.getI8Type(),
                           static_cast<uint8_t>(~sourceMask))),
          stateValue, Value{}, clock.getBitOffset() / 8, 1);
      for (const NativePeriodicAlias &alias : periodicAliases) {
        if (alias.getSourceStaticState() != clock.getStaticState() ||
            alias.getSourceBitOffset() != clock.getBitOffset())
          continue;
        for (uint64_t bitOffset : {alias.getTargetBitOffset()}) {
          Value old = schedule::NativeStateLoadOp::create(
                          builder, location, builder.getI8Type(), stateValue,
                          Value{}, bitOffset / 8, 1)
                          ->getResult(0);
          uint8_t mask = uint8_t{1} << (bitOffset % 8);
          schedule::NativeStateStoreOp::create(
              builder, location,
              arith::AndIOp::create(builder, location, old,
                                    llvmConstant(builder, location,
                                                 builder.getI8Type(),
                                                 static_cast<uint8_t>(~mask))),
              stateValue, Value{}, bitOffset / 8, 1);
        }
      }
      Value noOverflow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, fallTime,
          llvmConstant(builder, location, i64,
                       UINT64_MAX - clock.getLowTime()));
      Value nextRiseCandidate = arith::AddIOp::create(
          builder, location, fallTime,
          llvmConstant(builder, location, i64, clock.getLowTime()));
      Value nextRise = arith::SelectOp::create(
          builder, location, noOverflow, nextRiseCandidate,
          llvmConstant(builder, location, i64, UINT64_MAX));
      LLVM::StoreOp::create(builder, location, nextRise, nextEdges, 8);
      cf::BranchOp::create(builder, location, loop);
    }

    builder.setInsertionPointToStart(afterStep);
    // prepare_periodic_aot detaches the runtime clock deadlines.  Once that
    // succeeds every generated exit, including TierUnavailable and fatal body
    // statuses, must restore them before returning to the runtime. Held NBA
    // wakes return to the ingress set first: the runtime may run the next NBA
    // region itself.
    emitNBAHeldWakeMerge(builder, location, module, handoff,
                         afterStep->getArgument(0), handoff,
                         afterStep->getArgument(0));

    builder.setInsertionPointToStart(handoff);
    reconstructAliasDrivers();
    Value handoffStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerHandoffPeriodicAot),
            ValueRange{
                runEntry->getArgument(1), clocks,
                llvmConstant(builder, location, i32, periodicClocks.size()),
                nextEdges})
            .getResult();
    Value handoffOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, handoffStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value isCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, handoff->getArgument(0),
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    Value runCheckpoint =
        arith::AndIOp::create(builder, location, handoffOK, isCheckpoint);
    Value ordinaryStatus = arith::SelectOp::create(
        builder, location, handoffOK, handoff->getArgument(0), handoffStatus);
    cf::CondBranchOp::create(builder, location, runCheckpoint,
                             executeCheckpoint, ValueRange{}, returnFromHandoff,
                             ValueRange{ordinaryStatus});

    builder.setInsertionPointToStart(executeCheckpoint);
    Value checkpointActor = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointActorName),
        4);
    Value checkpointContinuation = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointContinuationName),
        4);
    Value checkpointCallback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointCallbackName),
        8);
    Value checkpointStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{runEntry->getArgument(1), checkpointActor,
                       checkpointContinuation, checkpointCallback})
            .getResult();
    Value checkpointOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, checkpointStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value checkpointReturn = arith::SelectOp::create(
        builder, location, checkpointOK,
        llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT),
        checkpointStatus);
    cf::BranchOp::create(builder, location, returnFromHandoff,
                         ValueRange{checkpointReturn});

    // A generated evaluator may discover a cold checkpoint while
    // prepare_periodic_aot is draining the finite Tier-3/bootstrap prefix.
    // Periodic deadlines have not been detached in that case, so there is no
    // handoff to restore. Publish the exact actor continuation and let the
    // outer scheduler drain it once through the normal checkpoint path.
    builder.setInsertionPointToStart(prepareFailed);
    Value prepareIsCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    cf::CondBranchOp::create(builder, location, prepareIsCheckpoint,
                             executePrepareCheckpoint, ValueRange{},
                             prepareUnavailable, ValueRange{});

    // An open waveform or persistent runtime clock consumer prevents whole
    // clock-group ownership, not native fragment execution. Preparation has
    // not detached periodic deadlines on failure; retain the installed plan
    // and its canonical state while the Tier-2 node loop owns the calendar.
    builder.setInsertionPointToStart(prepareUnavailable);
    Value unavailable = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE));
    cf::CondBranchOp::create(builder, location, unavailable, runFallbackNodes,
                             ValueRange{}, failed, ValueRange{prepareStatus});
    builder.setInsertionPointToStart(runFallbackNodes);
    Value fallbackStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(context,
                                   NativeRuntimeEntry::SchedulerRunAotNodes),
            ValueRange{
                runEntry->getArgument(1), nodes,
                llvmConstant(builder, location, i32, executableNodes.size())})
            .getResult();
    Value fallbackCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, fallbackStatus,
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    cf::CondBranchOp::create(builder, location, fallbackCheckpoint,
                             executePrepareCheckpoint, ValueRange{}, failed,
                             ValueRange{fallbackStatus});

    builder.setInsertionPointToStart(executePrepareCheckpoint);
    Value prepareCheckpointActor = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointActorName),
        4);
    Value prepareCheckpointContinuation = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointContinuationName),
        4);
    Value prepareCheckpointCallback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointCallbackName),
        8);
    Value prepareCheckpointStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{runEntry->getArgument(1), prepareCheckpointActor,
                       prepareCheckpointContinuation,
                       prepareCheckpointCallback})
            .getResult();
    Value prepareCheckpointOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareCheckpointStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value prepareCheckpointReturn = arith::SelectOp::create(
        builder, location, prepareCheckpointOK,
        llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT),
        prepareCheckpointStatus);
    LLVM::ReturnOp::create(builder, location, prepareCheckpointReturn);

    builder.setInsertionPointToStart(returnFromHandoff);
    LLVM::ReturnOp::create(builder, location,
                           returnFromHandoff->getArgument(0));

    failed->addArgument(i32, location);
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, failed->getArgument(0));
  }
  return success();
}

/// The owners whose processes can wake each other in a cycle with a process that
/// has an exchange filter. An owner that also runs other processes settles
/// nothing itself.
static SmallVector<NativeExchangeCycle> collectExchangeCycles(
    schedule::ComputeGraphAttr graph, const NativeStateLayout &layout,
    ArrayRef<talos_rt_native_merged_fragment> owners,
    ArrayRef<APInt> subsumed) {
  SmallVector<NativeExchangeCycle> cycles;
  if (layout.exchangeStates.empty())
    return cycles;
  // The static state that `effect` names, or null.
  auto boundOf = [&](schedule::ComputeEffectAttr effect)
      -> const NativeStateLayout::Bound * {
    bool net = effect.getResource() == schedule::ComputeResourceKind::Net;
    if ((!net &&
         effect.getResource() != schedule::ComputeResourceKind::Storage) ||
        effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
      return nullptr;
    const auto &handles = net ? layout.nets : layout.storage;
    auto handle = handles.find(effect.getDescriptor());
    talos_rt_stable_handle_v1 decoded{};
    if (handle == handles.end() ||
        !talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset)
      return nullptr;
    return layout.findBound(decoded.id);
  };
  DenseMap<uint32_t, StringAttr> functions;
  llvm::MapVector<StringAttr, SmallVector<schedule::ComputeEffectAttr>> effects;
  for (Attribute node : graph.getNodes()) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    StringAttr name = fragment.getFunction().getAttr();
    functions[fragment.getId()] = name;
    llvm::append_range(
        effects[name],
        fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>());
  }
  DenseSet<StringAttr> filtered;
  for (auto &[name, list] : effects)
    if (llvm::any_of(list, [&](auto effect) {
          auto *bound = boundOf(effect);
          return bound && layout.exchangeStates.contains(bound->handleID);
        }))
      filtered.insert(name);
  if (filtered.empty())
    return cycles;
  // The position of a function in `effects` names it in the graph of wakes.
  DenseMap<StringAttr, unsigned> numberOf;
  SmallVector<unsigned> numbers;
  for (auto &[name, list] : effects) {
    numberOf[name] = numbers.size();
    numbers.push_back(numbers.size());
  }
  DenseMap<unsigned, SmallVector<unsigned>> wakes;
  for (auto edge : graph.getEdges().getAsRange<schedule::ComputeEdgeAttr>()) {
    StringAttr from = functions.lookup(edge.getSource()),
               to = functions.lookup(edge.getTarget());
    if (from && to && edge.getKind() == schedule::ComputeEdgeKind::Sensitivity)
      wakes[numberOf.lookup(from)].push_back(numberOf.lookup(to));
  }
  SmallVector<unsigned> componentOf(numbers.size());
  for (auto [index, component] :
       llvm::enumerate(analysis::computeStronglyConnectedComponents<unsigned>(
           numbers, wakes)))
    for (unsigned number : component)
      componentOf[number] = index;
  llvm::MapVector<unsigned, NativeExchangeCycle> byComponent;
  for (auto [owner, record] : llvm::enumerate(owners)) {
    StringAttr name = functions.lookup(record.continuation);
    if (!name)
      continue;
    NativeExchangeCycle &cycle = byComponent[componentOf[numberOf.lookup(name)]];
    cycle.owners.push_back(owner);
    if (!filtered.contains(name) || !subsumed[owner].isZero())
      continue;
    NativeExchangeCycle::Filter filter{unsigned(owner), {}};
    for (schedule::ComputeEffectAttr effect : effects[name]) {
      if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
        continue;
      auto *bound = boundOf(effect);
      if (!bound || layout.exchangeStates.contains(bound->handleID) ||
          effect.getLow() >= bound->width)
        continue;
      uint64_t width =
          std::min<uint64_t>(effect.getWidth() ? effect.getWidth() : UINT64_MAX,
                             bound->width - effect.getLow());
      filter.ranges.push_back(
          {bound->offset + effect.getLow(), width, bound->fourState});
    }
    cycle.filters.push_back(std::move(filter));
  }
  for (auto &[component, cycle] : byComponent)
    if (!cycle.filters.empty() && cycle.owners.size() > 1)
      cycles.push_back(std::move(cycle));
  return cycles;
}

LogicalResult NativeEvalPlanBuilder::planCoordinatorAndEmitDispatch() {
  // Keep the exceptional unknown-NBA drain out of coordinators that are
  // intentionally inlined into run_until. Otherwise each promoted variant
  // duplicates the complete four-state coordinator on a cold edge and
  // needlessly expands the instruction working set of the periodic loop.
  constexpr StringLiteral evalFourStateNBAHandoffName =
      "__talos_eval_four_state_nba_handoff_v1";

  // Fixed slots summarize their valid words when the coordinator, not a
  // shared runtime calendar, decides whether an NBA barrier is pending. Their
  // staging sites already OR into this word; the NBA commit clears it under
  // the same rule (emitDynamicNBASlotCommits).
  hasDynamicNBASlots =
      !::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module) &&
      llvm::any_of(dynamicEvalNBAs,
                   [](const DynamicEvalNBA &entry) { return !entry.queued; });
  if (hasDynamicNBASlots) {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(module.getBody());
    LLVM::GlobalOp::create(builder, location, i32, /*isConstant=*/false,
                           LLVM::Linkage::Internal, evalDynamicNBAPendingName,
                           builder.getI32IntegerAttr(0), alignof(uint32_t));
  }
  SmallVector<Attribute> transactionRoots;
  for (const auto &root : resolved->transaction.roots) {
    SmallVector<int64_t> entry{static_cast<int64_t>(root.descriptor),
                               root.root,
                               root.staticState,
                               static_cast<int64_t>(root.bitOffset),
                               static_cast<int64_t>(root.bitWidth),
                               static_cast<int64_t>(root.writeMask),
                               root.region,
                               root.trackTransients};
    SmallVector<int64_t> writers(root.writerFragments.begin(),
                                 root.writerFragments.end());
    SmallVector<int64_t> owners(root.owners.begin(), root.owners.end());
    SmallVector<int64_t> sites(root.sites.begin(), root.sites.end());
    SmallVector<NamedAttribute> fields{
        builder.getNamedAttr("root", DenseI64ArrayAttr::get(context, entry)),
        builder.getNamedAttr(
            "accumulator",
            FlatSymbolRefAttr::get(
                context, staticNBAPlan.generatedAccumulators[root.root])),
        builder.getNamedAttr("writers",
                             DenseI64ArrayAttr::get(context, writers)),
        builder.getNamedAttr("owners", DenseI64ArrayAttr::get(context, owners)),
        builder.getNamedAttr("sites", DenseI64ArrayAttr::get(context, sites))};
    if (root.preArming)
      fields.push_back(
          builder.getNamedAttr("pre_arming", builder.getUnitAttr()));
    transactionRoots.push_back(DictionaryAttr::get(context, fields));
  }
  if (!transactionRoots.empty())
    schedule::set<schedule::Field::EvalTransactionRoots>(
        module, ArrayAttr::get(context, transactionRoots));
  NativeEvalCoordinatorPlan coordinatorPlan{
      clockKernels,          mergedFragments,
      mergedExecutors,       mergedTwoStateExecutors,
      alwaysKnownOwners,     ownerSubsumptionMasks,
      resolved->rankedNodes, recordNBATaintMasks,
      nbaTaintedRecords,     nbaTaintWordCount,
      prioritySignalHandoff, hasDynamicNBASlots,
      hasOrderedNBA};
  coordinatorPlan.firstDeferredBit = firstDeferredBit;
  coordinatorPlan.handoffPredecessorMasks = handoffPredecessorMasks;
  const SmallVector<NativeExchangeCycle> exchangeCycles =
      collectExchangeCycles(resolved->exchangeGraph, stateLayout,
                            mergedFragments, ownerSubsumptionMasks);
  coordinatorPlan.exchangeCycles = exchangeCycles;
  coordinatorPlan.publishingNBACommit = needsPublishingNBACommit();
  coordinatorPlan.publishesToVPI = vpi.allowsRead();
  SmallVector<SmallVector<uint32_t>> ownerGuardInputs;
  SmallVector<APInt> ownerFineIngress;
  SmallVector<talos_rt_native_owner_root> ownerRoots;
  if (vpi.requiresPublicationGuards()) {
    coordinatorPlan.guardSubscriberActors = !vpi.allowsWrite();
    coordinatorPlan.cacheReadOwnerGuard =
        coordinatorPlan.guardSubscriberActors &&
        !stateLayout.retainContinuousHistory;
    ownerGuardInputs.resize(mergedFragments.size());
    ownerFineIngress.assign(mergedFragments.size(), APInt(ownerCount, 0));
    // Index certificates once. Full VPI needs the exact root dependencies of
    // each owner, but scanning the entire design for every owner makes
    // preparation quadratic even when no foreign write ever occurs.
    llvm::DenseMap<uint32_t, SmallVector<std::pair<uint32_t, uint32_t>, 1>>
        rootsByActor;
    if (!coordinatorPlan.guardSubscriberActors)
      for (const auto &dependency : actorRoots)
        if (dependency.static_state)
          rootsByActor[dependency.actor_slot].emplace_back(
              dependency.static_state,
              dependency.flags &
                  (TALOS_RT_STATIC_ROOT_READ | TALOS_RT_STATIC_ROOT_WRITE));
    SmallVector<SmallVector<uint32_t, 1>> actorsByBit(ownerCount);
    SmallVector<SmallVector<unsigned, 1>> ownersByBit(ownerCount);
    for (auto [owner, record] : llvm::enumerate(mergedFragments)) {
      actorsByBit[record.bit].push_back(record.actor_slot);
      ownersByBit[record.bit].push_back(owner);
    }
    llvm::DenseSet<uint32_t> unscopedActors(writableVPIUnscopedActors.begin(),
                                            writableVPIUnscopedActors.end());
    for (auto [index, entry] : llvm::enumerate(indexedFanoutEntries))
      if (index < periodicOwnerBits.size() && entry.merged_bit < ownerCount) {
        uint32_t bit = periodicOwnerBits[index];
        if (bit < ownersByBit.size())
          for (unsigned owner : ownersByBit[bit])
            ownerFineIngress[owner].setBit(entry.merged_bit);
      }
    for (auto [owner, record] : llvm::enumerate(mergedFragments)) {
      // An owner executes its own actor and every member it subsumes.
      llvm::SmallDenseSet<uint32_t, 8> actors;
      actors.insert(record.actor_slot);
      const APInt &members = ownerSubsumptionMasks[owner];
      for (unsigned word = 0; word != members.getNumWords(); ++word)
        for (uint64_t bits = members.getRawData()[word]; bits; bits &= bits - 1)
          for (uint32_t actor :
               actorsByBit[word * 64 + llvm::countr_zero(bits)])
            actors.insert(actor);
      if (coordinatorPlan.guardSubscriberActors) {
        // A read plan guards each owner by the writers a client watches.
        ownerGuardInputs[owner].assign(actors.begin(), actors.end());
        llvm::sort(ownerGuardInputs[owner]);
        continue;
      }
      // A write-capable plan revokes the owner when one of its roots is
      // disturbed. An incomplete source summary may touch any root: one
      // UNSCOPED row stands for all of them, and every disturbance revokes
      // the owner.
      if (llvm::any_of(actors, [&](uint32_t actor) {
            return unscopedActors.contains(actor);
          })) {
        ownerRoots.push_back({static_cast<uint32_t>(owner), 0,
                              TALOS_RT_STATIC_ROOT_UNSCOPED, 0});
        continue;
      }
      std::map<uint32_t, uint32_t> access;
      for (uint32_t actor : actors)
        for (auto [root, flags] : rootsByActor.lookup(actor))
          access[root] |= flags;
      // Every certified root row carries its direction (NativePlanning.cpp).
      for (auto [root, flags] : access)
        ownerRoots.push_back({static_cast<uint32_t>(owner), root, flags, 0});
    }
    coordinatorPlan.writableVPI = true;
    coordinatorPlan.ownerGuardInputs = ownerGuardInputs;
    coordinatorPlan.ownerFineIngress = ownerFineIngress;
    coordinatorPlan.ownerRoots = ownerRoots;
    coordinatorPlan.ownerRevocationSize =
        getNativeOwnerRevocationSize(dataLayout);
  }
  // Body rewriting is complete: retain the existing ranked cost decisions,
  // then freeze exact group proof domains before emitting their helpers and
  // before finalization builds the reverse index/unknown-write publications.
  auto rankedPlan = planNativeRankedGroups(
      module, coordinatorPlan, mergedPromotionRanges, stateLayout.bitCount);
  if (failed(rankedPlan))
    return failure();
  if (!rankedPlan->domains.empty()) {
    builder.setInsertionPointToStart(module.getBody());
    auto type = LLVM::LLVMArrayType::get(builder.getI8Type(),
                                         rankedPlan->domains.size());
    auto latches = LLVM::GlobalOp::create(
        builder, location, type, false, LLVM::Linkage::Internal,
        groupPromotionLatchName, Attribute{}, 1);
    SmallVector<Attribute> domains(rankedPlan->domains.begin(),
                                   rankedPlan->domains.end());
    schedule::set<schedule::Field::EvalGroupProofDependencies>(
        latches, builder.getArrayAttr(domains));
    latches.getInitializerRegion().push_back(new Block);
    builder.setInsertionPointToStart(&latches.getInitializerRegion().front());
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, type));
    if (failed(materializeNativeGroupPromotionReadiness(module)))
      return failure();
  }
  emitPromotionReset(rankedPlan->domains.size());
  auto rankedGroups = materializeNativeRankedGroups(
      module, coordinatorPlan, *rankedPlan,
      resolvedPlan.rankTrial ? &resolvedPlan.rankTrial->layout : nullptr);
  if (failed(rankedGroups))
    return failure();
  coordinatorPlan.rankedGroupExecutors = *rankedGroups;
  getOrDeclareGeneratedFunction(module, staticNBAPublicationName,
                                builder.getI1Type(),
                                {pointer, pointer, i32, pointer});
  if (failed(materializeNativeEvalDispatch(module, coordinatorPlan)))
    return failure();
  releaseNBAHeldWakesBeforeReturns(run);

  // Cold four-state commit returns to the same region dispatcher. It must
  // not recursively drain post-NBA work in another controller activation.
  builder.setInsertionPointToEnd(module.getBody());
  auto evalFourStateNBAHandoff = LLVM::LLVMFuncOp::create(
      builder, location, evalFourStateNBAHandoffName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, pointer}, false));
  evalFourStateNBAHandoff->setAttr(
      "passthrough", builder.getArrayAttr({builder.getStringAttr("noinline"),
                                           builder.getStringAttr("cold")}));
  Block *handoffEntry = evalFourStateNBAHandoff.addEntryBlock(builder);
  builder.setInsertionPointToStart(handoffEntry);
  // IEEE 1800-2023 6.3.1: four-state values also include 0 and 1, so
  // four-state provenance does not imply a destination becomes unknown.
  // The canonical stores publish their actual X/Z changes after value-domain
  // cloning, including dynamic and partial writes. Those publications revoke
  // exactly the affected destination proofs before fanout (4.5, 10.4.2).
  // Retain positive proofs across known-to-known four-state commits.
  auto fourStateCall = LLVM::CallOp::create(
      builder, location, TypeRange{i32},
      SymbolRefAttr::get(context, nbaCommitName),
      ValueRange{handoffEntry->getArgument(0), handoffEntry->getArgument(1),
                 llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA),
                 handoffEntry->getArgument(2)});
  LLVM::ReturnOp::create(builder, location, fourStateCall.getResult());

  builder.setInsertionPointToEnd(module.getBody());
  auto snapshot = LLVM::LLVMFuncOp::create(
      builder, location, snapshotName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, pointer}, false));
  Block *snapshotEntry = snapshot.addEntryBlock(builder);
  builder.setInsertionPointToStart(snapshotEntry);
  Value snapshotStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(context,
                                 NativeRuntimeEntry::SchedulerSnapshotAot),
          ValueRange{snapshotEntry->getArgument(1),
                     snapshotEntry->getArgument(2)})
          .getResult();
  LLVM::ReturnOp::create(builder, location, snapshotStatus);
  if (needsNBAHandOver())
    emitNBAHandOver();
  return success();
}

bool NativeEvalPlanBuilder::needsNBAHandOver() const {
  return llvm::any_of(dynamicEvalNBAs, [&](const DynamicEvalNBA &entry) {
    return entry.queued ||
           !schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  });
}

void NativeEvalPlanBuilder::emitNBAHandOver() {
  constexpr StringLiteral sitesName = "__talos_eval_nba_hand_over_sites_v1";
  constexpr StringLiteral latchesName = "__talos_eval_nba_hand_over_latches_v1";
  // talos::runtime::EvalNBARecord, EvalNBAQueue and EvalNBASite.
  Type recordType =
      LLVM::LLVMStructType::getLiteral(context, {i64, i64, i64, i64});
  Type queueType =
      LLVM::LLVMStructType::getLiteral(context, {pointer, i32, i32, i32});
  Type siteType =
      LLVM::LLVMStructType::getLiteral(context, {i64, i64, i32, i32});

  // The runtime finds the latches of a shared calendar in the tables of their
  // roots.
  const bool ownsLatches =
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  std::vector<const DynamicEvalNBA *> entries;
  size_t latches = 0;
  for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
    if (entry.queued || ownsLatches) {
      entries.push_back(&entry);
      latches += !entry.queued;
    }
  llvm::sort(entries, [](const auto *lhs, const auto *rhs) {
    return lhs->site < rhs->site;
  });
  Type sitesType = LLVM::LLVMArrayType::get(siteType, entries.size());
  makeConstantGlobal(
      module, location, sitesType, sitesName, LLVM::Linkage::Internal, 8,
      [&](OpBuilder &init) {
        Value sites = LLVM::ZeroOp::create(init, location, sitesType);
        for (auto [index, entry] : llvm::enumerate(entries)) {
          Value site = LLVM::ZeroOp::create(init, location, siteType);
          Value id = llvmConstant(init, location, i64, entry->site);
          Value width = llvmConstant(init, location, i64, entry->width);
          Value root = llvmConstant(init, location, i32, entry->rootIndex);
          site = insertValue(init, location, site, id, 0);
          site = insertValue(init, location, site, width, 1);
          site = insertValue(init, location, site, root, 2);
          sites = LLVM::InsertValueOp::create(
              init, location, sites, site, ArrayRef<int64_t>{int64_t(index)});
        }
        return sites;
      });
  if (latches) {
    OpBuilder globals = OpBuilder::atBlockEnd(module.getBody());
    Type type = LLVM::LLVMArrayType::get(recordType, latches);
    auto global = LLVM::GlobalOp::create(globals, location, type, false,
                                         LLVM::Linkage::Internal, latchesName,
                                         Attribute{}, 8);
    Block *init = new Block;
    global.getInitializerRegion().push_back(init);
    OpBuilder initBuilder = OpBuilder::atBlockBegin(init);
    LLVM::ReturnOp::create(initBuilder, location,
                           LLVM::ZeroOp::create(initBuilder, location, type));
  }

  builder.setInsertionPointToEnd(module.getBody());
  auto function = LLVM::LLVMFuncOp::create(
      builder, location, nbaHandOverName,
      LLVM::LLVMFunctionType::get(i32, {pointer}, false));
  function.setPassthroughAttr(builder.getArrayAttr(
      {builder.getStringAttr("cold"), builder.getStringAttr(kHandOverFnAttr)}));
  Block *entryBlock = function.addEntryBlock(builder);
  Region &body = function.getBody();
  builder.setInsertionPointToStart(entryBlock);
  Value runtimeContext = entryBlock->getArgument(0);
  auto addressOf = [&](StringRef name) -> Value {
    return LLVM::AddressOfOp::create(builder, location, pointer, name);
  };
  auto handOver = [&](Value queue) -> Value {
    Value sites = addressOf(sitesName);
    Value count = llvmConstant(builder, location, i64, entries.size());
    return LLVM::CallOp::create(
               builder, location, TypeRange{i32},
               getNativeRuntimeCallee(context,
                                      NativeRuntimeEntry::EvalNbaHandOver),
               ValueRange{runtimeContext, queue, sites, count})
        .getResult();
  };
  Value latched;
  if (latches)
    latched = entryAlloca(builder, location, queueType, 1, 8);
  // In the order of the generated commit: the queue, then the latches.
  if (latches != entries.size()) {
    Value status = handOver(addressOf(evalNBAQueueName));
    if (!latches) {
      LLVM::ReturnOp::create(builder, location, status);
      return;
    }
    auto *failed = new Block, *next = new Block;
    body.push_back(failed);
    body.push_back(next);
    Value ok = llvmConstant(builder, location, i32, TALOS_RT_OK);
    Value good = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::eq, status, ok);
    cf::CondBranchOp::create(builder, location, good, next, failed);
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, status);
    builder.setInsertionPointToStart(next);
  }
  // Collect the set latches as the records of a queue of their own.
  Value records = addressOf(latchesName);
  Value zero = llvmConstant(builder, location, i32, 0);
  Value one = llvmConstant(builder, location, i32, 1);
  Value size = zero;
  for (const DynamicEvalNBA &entry : dynamicEvalNBAs) {
    if (entry.queued)
      continue;
    Value validAddress = addressOf(entry.validName);
    Value valid = LLVM::LoadOp::create(builder, location, i32, validAddress, 4);
    Value set = arith::CmpIOp::create(builder, location,
                                      arith::CmpIPredicate::ne, valid, zero);
    auto *pending = new Block, *next = new Block;
    body.push_back(pending);
    body.push_back(next);
    next->addArgument(i32, location);
    cf::CondBranchOp::create(builder, location, set, pending, ValueRange{},
                             next, ValueRange{size});
    builder.setInsertionPointToStart(pending);
    LLVM::StoreOp::create(builder, location, zero, validAddress, 4);
    Value record = LLVM::GEPOp::create(builder, location, pointer, recordType,
                                       records, ValueRange{size});
    Value id = llvmConstant(builder, location, i64, entry.site);
    LLVM::StoreOp::create(builder, location, id, record, 8);
    const std::string *names[] = {&entry.offsetName, &entry.valueName,
                                  &entry.unknownName};
    for (auto [field, name] : llvm::enumerate(names)) {
      Value word;
      if (field == 0 && entry.constantOffset)
        word = llvmConstant(builder, location, i64, *entry.constantOffset);
      else
        word =
            LLVM::LoadOp::create(builder, location, i64, addressOf(*name), 8);
      Value address =
          LLVM::GEPOp::create(builder, location, pointer, recordType, record,
                              ArrayRef<LLVM::GEPArg>{0, int32_t(field + 1)});
      LLVM::StoreOp::create(builder, location, word, address, 8);
    }
    Value more = arith::AddIOp::create(builder, location, size, one);
    cf::BranchOp::create(builder, location, next, ValueRange{more});
    builder.setInsertionPointToStart(next);
    size = next->getArgument(0);
  }
  Value queue = LLVM::ZeroOp::create(builder, location, queueType);
  queue = insertValue(builder, location, queue, records, 0);
  queue = insertValue(builder, location, queue, size, 1);
  queue = insertValue(builder, location, queue, size, 2);
  LLVM::StoreOp::create(builder, location, queue, latched, 8);
  Value status = handOver(latched);
  LLVM::ReturnOp::create(builder, location, status);
}

} // namespace talos::detail
