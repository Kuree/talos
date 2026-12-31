//===- ActivationSupportAnalysis.cpp - What an activation needs -----------===//

#include "talos/Analysis/ActivationSupportAnalysis.h"

#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"
#include "talos/Dialect/Runtime/RuntimeABI.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/Math/IR/Math.h"

#include "llvm/ADT/SmallPtrSet.h"

using namespace mlir;

namespace talos::analysis {

// A Pure operation can still call the runtime. A service is eligible only
// with the same permission used by the lowered call verifier (4.6).
static bool isInlineOperation(Operation *op) {
  if (isa_and_nonnull<runtime::TalosRuntimeDialect>(op->getDialect())) {
    auto call = runtime::getRuntimeCall(op);
    return call && isEvalInline(runtime::getRuntimeEntry(*call));
  }
  using Entry = NativeRuntimeEntry;
  static const DenseMap<TypeID, bool> allowed = {
#define TALOS_EVAL_VALUE(Op) {TypeID::get<sim::Op>(), true},
#define TALOS_EVAL_SERVICE(Op, Name)                                           \
  {TypeID::get<sim::Op>(), isEvalInline(Entry::Name)},
#define TALOS_EVAL_SERVICES(Op, First, Second)                                 \
  {TypeID::get<sim::Op>(),                                                     \
   isEvalInline(Entry::First) && isEvalInline(Entry::Second)},
#include "ActivationSupportOps.def"
#undef TALOS_EVAL_SERVICES
#undef TALOS_EVAL_SERVICE
#undef TALOS_EVAL_VALUE
  };
  return allowed.lookup(op->getName().getTypeID());
}

bool ActivationSupportAnalysis::holdsManaged(Type type) {
  auto [entry, inserted] = managedTypes.try_emplace(type, false);
  if (inserted) {
    SmallVector<uint64_t, 2> offsets;
    entry->second =
        !sim::getManagedHandleOffsets(type, offsets) || !offsets.empty();
  }
  return entry->second;
}

bool ActivationSupportAnalysis::canExecute(Operation *operation) {
  auto function = operation->getParentOfType<sim::SimFuncOp>();
  auto &paths = hotPaths[function];
  if (!paths)
    paths = std::make_unique<NativeHotPathReachability>(function);
  return paths->canExecute(operation);
}

ActivationSupport ActivationSupportAnalysis::classify(Operation *operation) {
  // NativeEvalSpecialization uses these predicates to select inline output and
  // to cut the path before a cold callback. The callback returns a status but
  // has no process (IEEE 1800-2023 16.9.3). Check every other operation even
  // inside such a block.
  if (isa<sim::SimDisplayOp, sim::SimStringOutputFormatOp,
          sim::SimStringScanFieldOp, sim::SimStopOp, sim::SimSpawnOp,
          sim::SimDeferredEnqueueOp, sim::SimFinishOp, sim::SimFatalOp,
          sim::SimClockedSampleReadOp, sim::SimMonitorRegisterOp>(operation) &&
      (isDirectOutput(operation) || sim::isColdRuntimeCheckpoint(operation)))
    return ActivationSupport::Generated;
  if (isa<sim::SimDPICallOp>(operation) &&
      (schedule::has<schedule::Field::EvalInlineWordImport>(operation) ||
       !canExecute(operation)))
    return ActivationSupport::Generated;
  // The descriptor epoch of a postponed display or a monitor is read at the
  // same checkpoint as its spawn (21.3.1).
  if (isa<sim::SimFileEpochOp>(operation) && !canExecute(operation) &&
      llvm::any_of(operation->getUsers(), [&](Operation *user) {
        auto spawn = dyn_cast<sim::SimSpawnOp>(user);
        return spawn &&
               (sim::isPostponedDisplaySpawn(spawn) ||
                sim::isMonitorSpawn(spawn)) &&
               user->getBlock() == operation->getBlock();
      }))
    return ActivationSupport::Generated;
  // A wide value may need a temporary plane through its last use. Only a
  // stack-sized buffer is independent of its users after specialization
  // (allocatePlaneBuffer).
  if (llvm::any_of(operation->getResultTypes(), [](Type type) {
        return isWideAggregate(type) &&
               !fitsStackBuffer(
                   llvm::divideCeil(*getSimulationStorageBitWidth(type), 8u));
      }))
    return ActivationSupport::Runtime;
  auto isManaged = [&](Type type) { return holdsManaged(type); };
  if (isa<sim::SimCallOp>(operation))
    return llvm::any_of(operation->getResultTypes(), isManaged)
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  if (isInlineOperation(operation))
    return !sim::isInlineStringOperation(operation) &&
                   llvm::any_of(operation->getResultTypes(), isManaged)
               ? ActivationSupport::Runtime
               : ActivationSupport::Generated;
  if (isa_and_nonnull<arith::ArithDialect, cf::ControlFlowDialect,
                      math::MathDialect>(operation->getDialect()))
    return ActivationSupport::Generated;
  // The storage layout knows whether generated code can access the object,
  // except for target-independent size and managed-handle limits.
  if (auto alloc = dyn_cast<sim::SimRefAllocOp>(operation))
    return holdsManaged(cast<sim::RefType>(alloc.getType()).getElementType())
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
    Type element =
        cast<sim::RefType>(load.getReference().getType()).getElementType();
    return holdsManaged(element) && !isa<sim::StringType>(element)
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  }
  if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
    Type element = store.getValue().getType();
    return holdsManaged(element) && !isa<sim::StringType>(element)
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  }
  if (auto copy = dyn_cast<sim::SimRefCopyOp>(operation)) {
    Type element =
        cast<sim::RefType>(copy.getSource().getType()).getElementType();
    std::optional<unsigned> width = getSimulationStorageBitWidth(element);
    return !width || !fitsStackBuffer(llvm::divideCeil(*width, 8u)) ||
                   holdsManaged(element)
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  }
  if (isa<sim::SimNetReadOp, sim::SimDriverReadOp>(operation))
    return holdsManaged(operation->getResult(0).getType())
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation))
    return holdsManaged(enqueue.getValue().getType())
               ? ActivationSupport::Runtime
               : ActivationSupport::DependsOnTarget;
  if (isa<sim::SimRefExtractOp, sim::SimRefSubelementOp,
          sim::SimRefArrayElementOp, sim::SimRefDynExtractOp,
          sim::SimNetExtractOp, sim::SimDriverExtractOp,
          sim::SimDriverSubelementOp, sim::SimDriverArrayElementOp,
          sim::SimDriverDynExtractOp, schedule::NativeWordViewOp,
          sim::SimNetWriteOp, sim::SimDriverDriveOp,
          sim::SimDriverDriveChangedOp, sim::SimArgumentRefFromRefOp>(
          operation))
    return ActivationSupport::DependsOnTarget;
  return ActivationSupport::Runtime;
}

Operation *ActivationSupportAnalysis::findRuntimeOperation(
    ArrayRef<Block *> blocks,
    llvm::function_ref<sim::SimFuncOp(sim::SimCallOp)> lookup) {
  Operation *found = nullptr;
  SmallVector<sim::SimFuncOp> pending;
  auto visit = [&](Operation *operation) {
    if (classify(operation) == ActivationSupport::Runtime) {
      found = operation;
      return WalkResult::interrupt();
    }
    if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
      sim::SimFuncOp callee = lookup(call);
      if (!callee || callee.isExternal()) {
        found = operation;
        return WalkResult::interrupt();
      }
      pending.push_back(callee);
    }
    return WalkResult::advance();
  };
  for (Block *block : blocks)
    if (block->walk(visit).wasInterrupted())
      return found;
  llvm::SmallPtrSet<Operation *, 8> visited;
  while (!pending.empty()) {
    sim::SimFuncOp callee = pending.pop_back_val();
    if (visited.insert(callee).second && callee.walk(visit).wasInterrupted())
      return found;
  }
  return nullptr;
}

} // namespace talos::analysis
