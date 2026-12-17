//===- SimulationProcessFrameAnalysis.cpp - Process frame facts --------===//

#include "talos/Analysis/SimulationProcessFrameAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "talos/Analysis/SimulationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Dominance.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/LLVMContext.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <set>

using namespace mlir;

namespace talos {
namespace {

constexpr uint64_t kNoOffset = std::numeric_limits<uint64_t>::max();
constexpr uint64_t kWaitHeaderSize = sizeof(talos_rt_wait_record_v1);
constexpr uint64_t kWaitEntrySize = sizeof(talos_rt_wait_entry_v1);
constexpr uint64_t kWaitAlignment = alignof(talos_rt_wait_record_v1);
constexpr uint32_t kFrameChecksumReserved = 0;

bool alignUp(uint64_t value, uint64_t alignment, uint64_t &result) {
  if (value > std::numeric_limits<uint64_t>::max() - (alignment - 1))
    return false;
  result = llvm::alignTo(value, alignment);
  return true;
}

uint64_t appendHash(uint64_t hash, uint64_t value, unsigned bytes) {
  return talos_stable_hash_append_uint_le(hash, value, bytes);
}

FailureOr<uint64_t> getComputedWaitSize(sim::SimSuspendObserveOp operation) {
  uint64_t primaryCount = operation.getEdges().size();
  uint64_t conditionCount = operation.getConditionCount();
  uint64_t observerCount = primaryCount + conditionCount;
  uint64_t captureCount = 0;
  uint64_t dependencyCount = 0;
  uint64_t previousLimbs = 0;
  SmallVector<Value> observers(operation.getPrimaries());
  llvm::append_range(observers, operation.getConditions());
  if (observers.size() != observerCount)
    return failure();
  for (auto [index, value] : llvm::enumerate(observers)) {
    auto binding = value.getDefiningOp<sim::SimObserverBindOp>();
    if (!binding)
      return failure();
    captureCount += binding.getCaptures().size();
    dependencyCount += binding.getDependencies().size();
    if (index < primaryCount) {
      auto observerType = dyn_cast<sim::ObserverType>(value.getType());
      std::optional<unsigned> width =
          observerType ? isa<FloatType>(observerType.getResultType())
                             ? std::optional<unsigned>(
                                   cast<FloatType>(observerType.getResultType())
                                       .getWidth())
                             : sim::getPackedWidth(observerType.getResultType())
                       : std::nullopt;
      if (!width || *width == 0)
        return failure();
      previousLimbs += (*width + 63) / 64;
    }
  }
  auto addProduct = [](uint64_t &size, uint64_t count,
                       uint64_t stride) -> bool {
    if (count > (std::numeric_limits<uint64_t>::max() - size) / stride)
      return false;
    size += count * stride;
    return true;
  };
  uint64_t size = sizeof(talos_rt_computed_wait_record_v1);
  if (!addProduct(size, observerCount, sizeof(talos_rt_computed_observer_v1)) ||
      !addProduct(size, captureCount, sizeof(talos_rt_computed_capture_v1)) ||
      !addProduct(size, dependencyCount,
                  sizeof(talos_rt_computed_dependency_v1)) ||
      !addProduct(size, primaryCount, sizeof(talos_rt_computed_clause_v1)) ||
      !addProduct(size, previousLimbs, sizeof(uint64_t) * 2))
    return failure();
  return size;
}

FailureOr<uint64_t> getClockWaitSize(sim::SimSuspendClockSetOp operation) {
  uint64_t entries =
      operation.getPrimaries().size() + operation.getConditions().size();
  if (entries >
      (std::numeric_limits<uint64_t>::max() - kWaitHeaderSize) / kWaitEntrySize)
    return failure();
  uint64_t size = kWaitHeaderSize + entries * kWaitEntrySize;
  for (Value condition : operation.getConditions()) {
    auto binding = condition.getDefiningOp<sim::SimObserverBindOp>();
    if (!binding)
      continue;
    uint64_t captures = binding.getCaptures().size();
    if (captures > (std::numeric_limits<uint64_t>::max() - size) /
                       sizeof(talos_rt_computed_capture_v1))
      return failure();
    size += captures * sizeof(talos_rt_computed_capture_v1);
  }
  return size;
}

} // namespace

FailureOr<std::unique_ptr<SimulationProcessFrameAnalysis>>
SimulationProcessFrameAnalysis::create(sim::SimFuncOp function,
                                       const llvm::DataLayout &dataLayout) {
  if (function.isExternal() || function.getBody().empty()) {
    function.emitError("canonical process frame requires a definition");
    return failure();
  }
  auto result = std::make_unique<SimulationProcessFrameAnalysis>();
  result->bytecodeReadOnly =
      sim::has<sim::metadata::BytecodeReadOnly>(function);
  // Do not leave cached layouts for types owned by this temporary context in
  // a DataLayout that is subsequently reused by another analysis.
  llvm::DataLayout analysisLayout(dataLayout.getStringRepresentation());
  llvm::LLVMContext llvmContext;
  uint64_t cursor = 0;
  auto allocate =
      [&](Type type, ProcessFrameFieldKind kind,
          SmallVectorImpl<ProcessFrameValue> &values) -> LogicalResult {
    FailureOr<analysis::SimulationStorageProperties> storage =
        analysis::getSimulationStorageProperties(type, analysisLayout,
                                                 llvmContext);
    if (failed(storage)) {
      function.emitError() << "cannot place type " << type
                           << " in the canonical process frame";
      return failure();
    }
    uint64_t valueOffset;
    if (!alignUp(cursor, storage->alignment, valueOffset))
      return function.emitError("canonical process frame offset overflow");
    if (valueOffset > std::numeric_limits<uint64_t>::max() - storage->size)
      return function.emitError("canonical process frame size overflow");
    uint64_t end = valueOffset + storage->size;
    uint64_t unknownOffset = kNoOffset;
    uint64_t auxiliaryOffset = kNoOffset;
    if (storage->managedRootOffsets.empty()) {
      result->fields.push_back(
          {kind,
           storage->fourState ? ProcessFrameFieldFlags::FourStateValue
                              : ProcessFrameFieldFlags::None,
           valueOffset, storage->size, storage->alignment});
    } else {
      for (const sim::ManagedHandleSlot &root : storage->managedRootSlots)
        result->fields.push_back(
            {kind,
             root.conditional ? ProcessFrameFieldFlags::CandidateRoot
                              : ProcessFrameFieldFlags::ManagedRoot,
             valueOffset + root.bitOffset, storage->managedRootSize,
             storage->managedRootAlignment,
             root.conditional ? root.kindMask : 0});
    }
    if (storage->managedReference) {
      if (!alignUp(end, storage->alignment, auxiliaryOffset) ||
          auxiliaryOffset >
              std::numeric_limits<uint64_t>::max() - storage->size)
        return function.emitError("canonical process frame offset overflow");
      end = auxiliaryOffset + storage->size;
      result->fields.push_back({kind, ProcessFrameFieldFlags::None,
                                auxiliaryOffset, storage->size,
                                storage->alignment});
    } else if (storage->fourState) {
      // The transferred plane contains only the value's store bytes, but a
      // following typed LLVM load/store still requires its ABI alignment.
      if (!alignUp(end, storage->alignment, unknownOffset) ||
          unknownOffset > std::numeric_limits<uint64_t>::max() - storage->size)
        return function.emitError("canonical process frame size overflow");
      end = unknownOffset + storage->size;
      result->fields.push_back({kind, ProcessFrameFieldFlags::FourStateUnknown,
                                unknownOffset, storage->size,
                                storage->alignment});
    }
    cursor = end;
    result->frameAlignment =
        std::max<uint64_t>(result->frameAlignment, storage->alignment);
    values.push_back({valueOffset, unknownOffset, storage->size,
                      storage->alignment, auxiliaryOffset,
                      storage->managedRootOffsets, storage->managedRootSlots});
    return success();
  };

  // Only a spawned child or a task can be passed automatic storage.
  bool ownsReferences = function.getEntryKind() == sim::EntryKind::Fork ||
                        function.getEntryKind() == sim::EntryKind::Task;
  Block &entry = function.getBody().front();
  for (auto [index, argument] : llvm::enumerate(entry.getArguments())) {
    if (index == 0 && isa<sim::ContextType>(argument.getType())) {
      result->entryCaptureLayout.push_back({kNoOffset, kNoOffset, 0, 1});
      continue;
    }
    if (failed(allocate(argument.getType(), ProcessFrameFieldKind::Capture,
                        result->entryCaptureLayout)))
      return failure();
    if (ownsReferences && isa<sim::RefType>(argument.getType()))
      result->fields.back().flags = ProcessFrameFieldFlags::OwnedReference;
  }

  SmallVector<Operation *> suspensionOps;
  function.walk([&](Operation *operation) {
    if (sim::isSuspensionOp(operation))
      suspensionOps.push_back(operation);
  });
  llvm::SetVector<Block *> continuationBlocks;
  for (Operation *operation : suspensionOps)
    continuationBlocks.insert(operation->getSuccessor(0));

  // A control boundary checkpoints its resume operands for as long as its
  // body runs: a disable from another process resumes the block's exit with
  // them (IEEE 1800-2023 9.6.2). The continuation of a suspension inside the
  // body is resident at the same time, so the two never share a lane.
  DenseMap<Block *, SmallVector<Block *>> laneConflicts;
  SmallVector<Operation *> boundaries;
  for (Operation *operation : suspensionOps)
    if (isa<sim::SimControlBoundaryOp, schedule::NativeControlBoundaryOp>(
            operation))
      boundaries.push_back(operation);
  if (!boundaries.empty()) {
    DominanceInfo dominance(function);
    for (Operation *boundary : boundaries) {
      Block *resume = boundary->getSuccessor(0);
      Block *body = boundary->getSuccessor(1);
      for (Operation *operation : suspensionOps) {
        Block *continuation = operation->getSuccessor(0);
        if (operation == boundary || continuation == resume ||
            !dominance.dominates(body, operation->getBlock()))
          continue;
        laneConflicts[resume].push_back(continuation);
        laneConflicts[continuation].push_back(resume);
      }
    }
  }

  // Exactly one semantic continuation is resident while a serial process is
  // suspended, besides the resume continuations of the control boundaries it
  // is inside. Greedily color successor arguments into compatible liveness
  // lanes. A lane may be reused by distinct continuation targets that are
  // never resident together, but managed roots and managed references must
  // never alias ordinary bits.
  struct ContinuationLane {
    uint64_t planeSize = 0;
    uint32_t alignment = 1;
    bool fourState = false;
    bool initialized = false;
    bool managedReference = false;
    SmallVector<uint64_t, 2> managedRootOffsets;
    SmallVector<sim::ManagedHandleSlot, 2> managedRootSlots;
    uint64_t managedRootSize = 0;
    uint32_t managedRootAlignment = 1;
    uint64_t valueOffset = 0;
    uint64_t unknownOffset = kNoOffset;
    uint64_t auxiliaryOffset = kNoOffset;
  };
  SmallVector<ContinuationLane> lanes;
  DenseMap<Block *, SmallVector<unsigned>> continuationLaneAssignments;
  for (Block *block : continuationBlocks) {
    SmallVector<bool> used(lanes.size(), false);
    for (Block *resident : laneConflicts.lookup(block))
      if (auto colored = continuationLaneAssignments.find(resident);
          colored != continuationLaneAssignments.end())
        for (unsigned lane : colored->second)
          used[lane] = true;
    auto &assignments = continuationLaneAssignments[block];
    assignments.reserve(block->getNumArguments());
    for (BlockArgument argument : block->getArguments()) {
      FailureOr<analysis::SimulationStorageProperties> storage =
          analysis::getSimulationStorageProperties(argument.getType(),
                                                   analysisLayout, llvmContext);
      if (failed(storage)) {
        function.emitError() << "cannot place type " << argument.getType()
                             << " in the canonical process frame";
        return failure();
      }
      unsigned selected = lanes.size();
      for (auto [index, lane] : llvm::enumerate(lanes))
        if (!used[index] &&
            (!lane.initialized ||
             (lane.managedReference == storage->managedReference &&
              lane.managedRootSlots == storage->managedRootSlots))) {
          selected = index;
          break;
        }
      if (selected == lanes.size()) {
        lanes.emplace_back();
        used.push_back(false);
      }
      used[selected] = true;
      assignments.push_back(selected);
      ContinuationLane &lane = lanes[selected];
      lane.initialized = true;
      lane.managedReference = storage->managedReference;
      lane.managedRootOffsets = storage->managedRootOffsets;
      lane.managedRootSlots = storage->managedRootSlots;
      lane.managedRootSize = storage->managedRootSize;
      lane.managedRootAlignment = storage->managedRootAlignment;
      lane.planeSize = std::max(lane.planeSize, storage->size);
      lane.alignment = std::max(lane.alignment, storage->alignment);
      lane.fourState |= storage->fourState;
    }
  }
  for (ContinuationLane &lane : lanes) {
    if (!alignUp(lane.planeSize, lane.alignment, lane.planeSize) ||
        !alignUp(cursor, lane.alignment, lane.valueOffset) ||
        lane.valueOffset >
            std::numeric_limits<uint64_t>::max() - lane.planeSize)
      return function.emitError("canonical process frame size overflow");
    uint64_t end = lane.valueOffset + lane.planeSize;
    if (lane.managedRootOffsets.empty()) {
      result->fields.push_back(
          {ProcessFrameFieldKind::Continuation,
           lane.fourState ? ProcessFrameFieldFlags::FourStateValue
                          : ProcessFrameFieldFlags::None,
           lane.valueOffset, lane.planeSize, lane.alignment});
    } else {
      for (const sim::ManagedHandleSlot &root : lane.managedRootSlots)
        result->fields.push_back(
            {ProcessFrameFieldKind::Continuation,
             root.conditional ? ProcessFrameFieldFlags::CandidateRoot
                              : ProcessFrameFieldFlags::ManagedRoot,
             lane.valueOffset + root.bitOffset, lane.managedRootSize,
             lane.managedRootAlignment, root.conditional ? root.kindMask : 0});
    }
    if (lane.managedReference) {
      lane.auxiliaryOffset = end;
      if (end > std::numeric_limits<uint64_t>::max() - lane.planeSize)
        return function.emitError("canonical process frame size overflow");
      end += lane.planeSize;
      result->fields.push_back(
          {ProcessFrameFieldKind::Continuation, ProcessFrameFieldFlags::None,
           lane.auxiliaryOffset, lane.planeSize, lane.alignment});
    } else if (lane.fourState) {
      lane.unknownOffset = end;
      if (end > std::numeric_limits<uint64_t>::max() - lane.planeSize)
        return function.emitError("canonical process frame size overflow");
      end += lane.planeSize;
      result->fields.push_back({ProcessFrameFieldKind::Continuation,
                                ProcessFrameFieldFlags::FourStateUnknown,
                                lane.unknownOffset, lane.planeSize,
                                lane.alignment});
    }
    cursor = end;
    result->frameAlignment =
        std::max<uint64_t>(result->frameAlignment, lane.alignment);
  }
  for (Block *block : continuationBlocks) {
    auto &layout = result->continuationLayouts[block];
    auto assignmentsIt = continuationLaneAssignments.find(block);
    if (assignmentsIt == continuationLaneAssignments.end())
      return function.emitError("continuation lane assignment is missing");
    ArrayRef<unsigned> assignments = assignmentsIt->second;
    if (assignments.size() != block->getNumArguments())
      return function.emitError("continuation lane assignment is incomplete");
    for (auto [index, argument] : llvm::enumerate(block->getArguments())) {
      FailureOr<analysis::SimulationStorageProperties> storage =
          analysis::getSimulationStorageProperties(argument.getType(),
                                                   analysisLayout, llvmContext);
      if (failed(storage))
        return failure();
      const ContinuationLane &lane = lanes[assignments[index]];
      layout.push_back(
          {lane.valueOffset,
           storage->fourState ? lane.unknownOffset : kNoOffset, storage->size,
           storage->alignment,
           storage->managedReference ? lane.auxiliaryOffset : kNoOffset,
           storage->managedRootOffsets, storage->managedRootSlots});
    }
  }

  uint64_t nextID = 1;
  // LLVM's DenseSet reserves the two largest unsigned values as sentinels,
  // but both are valid continuation IDs in the runtime ABI.
  std::set<uint32_t> usedIDs;
  DenseMap<uint32_t, Block *> continuationTargets;
  uint64_t maxWaitSize = kWaitHeaderSize;
  for (Operation *operation : suspensionOps) {
    if (auto site =
            operation->getAttrOfType<schedule::ContinuationSiteAttr>("site")) {
      if (site.getId() == 0) {
        operation->emitError("requires a nonzero continuation ID");
        return failure();
      }
      auto [target, inserted] = continuationTargets.try_emplace(
          site.getId(), operation->getSuccessor(0));
      if (!inserted && target->second != operation->getSuccessor(0)) {
        operation->emitError("continuation ID names multiple successor blocks");
        return failure();
      }
      usedIDs.insert(site.getId());
    }
    uint64_t waitSize;
    if (auto observe = dyn_cast<sim::SimSuspendObserveOp>(operation)) {
      FailureOr<uint64_t> computed = getComputedWaitSize(observe);
      if (failed(computed))
        return operation->emitError(
            "cannot size the computed observer wait record");
      waitSize = *computed;
    } else if (auto clocks = dyn_cast<sim::SimSuspendClockSetOp>(operation)) {
      FailureOr<uint64_t> computed = getClockWaitSize(clocks);
      if (failed(computed))
        return operation->emitError("cannot size the clock wait record");
      waitSize = *computed;
    } else {
      uint64_t entries = sim::getWaitEntryCount(operation);
      if (entries > (std::numeric_limits<uint64_t>::max() - kWaitHeaderSize) /
                        kWaitEntrySize)
        return operation->emitError("wait record size overflow");
      waitSize = kWaitHeaderSize + entries * kWaitEntrySize;
    }
    maxWaitSize = std::max(maxWaitSize, waitSize);
  }
  uint64_t waitOffset = kNoOffset;
  if (!suspensionOps.empty()) {
    if (!alignUp(cursor, kWaitAlignment, waitOffset) ||
        waitOffset > std::numeric_limits<uint64_t>::max() - maxWaitSize)
      return function.emitError("canonical wait record offset overflow");
    result->fields.push_back(
        {ProcessFrameFieldKind::Wait, ProcessFrameFieldFlags::None, waitOffset,
         maxWaitSize, static_cast<uint32_t>(kWaitAlignment)});
    result->frameAlignment =
        std::max<uint64_t>(result->frameAlignment, kWaitAlignment);
    cursor = waitOffset + maxWaitSize;
  }

  for (Operation *operation : suspensionOps) {
    uint32_t id;
    if (auto site =
            operation->getAttrOfType<schedule::ContinuationSiteAttr>("site"))
      id = site.getId();
    else {
      while (nextID <= std::numeric_limits<uint32_t>::max() &&
             usedIDs.count(static_cast<uint32_t>(nextID)) != 0)
        ++nextID;
      if (nextID > std::numeric_limits<uint32_t>::max())
        return operation->emitError("continuation ID space is exhausted");
      id = static_cast<uint32_t>(nextID++);
      usedIDs.insert(id);
    }
    result->suspensions.push_back(
        {operation, operation->getSuccessor(0), id, waitOffset, maxWaitSize});
    result->continuationLayoutsByID[id] =
        result->continuationLayouts.lookup(operation->getSuccessor(0));
  }
  result->continuations.push_back(0);
  for (uint32_t id : usedIDs)
    result->continuations.push_back(id);
  llvm::sort(result->continuations);
  if (result->frameAlignment > 4096 ||
      result->fields.size() > std::numeric_limits<uint32_t>::max() ||
      result->continuations.size() > std::numeric_limits<uint32_t>::max())
    return function.emitError(
        "canonical process frame exceeds the runtime ABI limits");
  if (!alignUp(cursor, result->frameAlignment, result->frameSize))
    return function.emitError("canonical process frame size overflow");

  uint64_t hash = TALOS_STABLE_HASH_OFFSET_BASIS;
  hash = appendHash(hash, TALOS_RT_VERSION, 4);
  hash = appendHash(hash, kFrameChecksumReserved, 4);
  hash = appendHash(hash, result->frameSize, 8);
  hash = appendHash(hash, result->frameAlignment, 8);
  hash = appendHash(hash, result->fields.size(), 4);
  hash = appendHash(hash, result->continuations.size(), 4);
  for (const ProcessFrameField &field : result->fields) {
    hash = appendHash(hash, static_cast<uint32_t>(field.kind), 4);
    hash = appendHash(hash, static_cast<uint32_t>(field.flags), 4);
    hash = appendHash(hash, field.offset, 8);
    hash = appendHash(hash, field.size, 8);
    hash = appendHash(hash, field.alignment, 4);
    hash = appendHash(hash, field.reserved, 4);
  }
  for (uint32_t continuation : result->continuations)
    hash = appendHash(hash, continuation, 4);
  result->checksum = hash;
  return result;
}

ArrayRef<ProcessFrameValue>
SimulationProcessFrameAnalysis::getContinuationLayout(Block *block) const {
  auto found = continuationLayouts.find(block);
  return found == continuationLayouts.end()
             ? ArrayRef<ProcessFrameValue>{}
             : ArrayRef<ProcessFrameValue>(found->second);
}

native::FrameInputsAttr
SimulationProcessFrameAnalysis::getReplayInputs(sim::SimFuncOp function) const {
  Builder builder(function.getContext());
  DenseMap<Block *, int64_t> blockIDs;
  for (auto [index, block] : llvm::enumerate(function.getBody()))
    blockIDs[&block] = index;
  SmallVector<Attribute> sites;
  for (const auto &suspension : suspensions) {
    SmallVector<Attribute> types;
    for (Type type : suspension.continuation->getArgumentTypes())
      types.push_back(TypeAttr::get(type));
    sites.push_back(native::FrameSiteAttr::get(
        builder.getContext(),
        builder.getDenseI64ArrayAttr({int64_t(suspension.continuationID),
                                      blockIDs.lookup(suspension.continuation),
                                      int64_t(suspension.waitOffset),
                                      int64_t(suspension.waitSize)}),
        builder.getArrayAttr(types)));
  }
  return native::FrameInputsAttr::get(
      builder.getContext(), function.getFunctionType(),
      builder.getDenseI64ArrayAttr(
          {int64_t(function.getCodeUnitId().value_or(UINT64_MAX)),
           int64_t(function.getEntryKind()),
           int64_t(function.getHomeRegion())}),
      builder.getDenseI64ArrayAttr({int64_t(frameSize), int64_t(frameAlignment),
                                    int64_t(checksum),
                                    int64_t(bytecodeReadOnly)}),
      builder.getArrayAttr(sites), function.getArgAttrsAttr());
}

ArrayRef<ProcessFrameValue>
SimulationProcessFrameAnalysis::getContinuationLayout(
    uint32_t continuationID) const {
  auto found = continuationLayoutsByID.find(continuationID);
  return found == continuationLayoutsByID.end()
             ? ArrayRef<ProcessFrameValue>{}
             : ArrayRef<ProcessFrameValue>(found->second);
}

const ProcessSuspension *
SimulationProcessFrameAnalysis::getSuspension(Operation *operation) const {
  for (const ProcessSuspension &suspension : suspensions)
    if (suspension.operation == operation)
      return &suspension;
  return nullptr;
}

} // namespace talos
