//===- DPIEffectAnalysis.cpp - Design state reachable from DPI calls ------===//

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Interfaces/ViewLikeInterface.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringSet.h"

using namespace mlir;

namespace talos::analysis {

bool mayRunForeignDesignCode(Operation *operation, bool contextOnly) {
  if (auto call = dyn_cast<sim::SimDPICallOp>(operation))
    return !contextOnly || call.getIsContext();
  return isa<sim::SimVPIUserSystemTaskOp>(operation);
}

namespace {

/// Effects a transparent export closure may have: values, its own locals and
/// arguments, output, and state private to the foreign side.
bool isTransparentResource(SideEffects::Resource *resource) {
  return isa<sim::IOResource, sim::ExternalResource, sim::InventoryResource,
             sim::StorageResource, sim::NetResource,
             SideEffects::AutomaticAllocationScopeResource>(resource);
}

/// Whether `reference` addresses only an automatic stack allocation or a
/// `subroutine_storage` descriptor that nothing waits for.
bool isLocalOrUnawaitedStorageRef(
    Value reference, const llvm::DenseSet<uint64_t> &unawaitedStorage,
    llvm::DenseSet<Value> &visited) {
  if (!reference)
    return false;
  if (!visited.insert(reference).second)
    return true;
  if (auto arg = dyn_cast<BlockArgument>(reference)) {
    Block *block = arg.getOwner();
    if (!block || !block->getParent() || block->hasNoPredecessors())
      return false;
    unsigned index = arg.getArgNumber();
    for (Block *pred : block->getPredecessors()) {
      auto branch = dyn_cast<BranchOpInterface>(pred->getTerminator());
      if (!branch)
        return false;
      bool matched = false;
      for (unsigned i = 0, e = pred->getNumSuccessors(); i < e; ++i) {
        if (pred->getSuccessor(i) != block)
          continue;
        SuccessorOperands operands = branch.getSuccessorOperands(i);
        if (index >= operands.size())
          return false;
        matched = true;
        if (!isLocalOrUnawaitedStorageRef(operands[index], unawaitedStorage,
                                          visited))
          return false;
      }
      if (!matched)
        return false;
    }
    return true;
  }
  Operation *def = reference.getDefiningOp();
  if (!def)
    return false;
  if (isa<sim::SimRefAllocOp>(def))
    return true;
  if (auto storage = dyn_cast<sim::SimContextStorageOp>(def))
    return unawaitedStorage.contains(storage.getId());
  if (auto view = dyn_cast<ViewLikeOpInterface>(def))
    return isLocalOrUnawaitedStorageRef(view.getViewSource(), unawaitedStorage,
                                        visited);
  if (auto select = dyn_cast<arith::SelectOp>(def))
    return isLocalOrUnawaitedStorageRef(select.getTrueValue(), unawaitedStorage,
                                        visited) &&
           isLocalOrUnawaitedStorageRef(select.getFalseValue(),
                                        unawaitedStorage, visited);
  return false;
}

/// Whether `value` is a heap container or string that was created locally or
/// loaded from a value-type container in such storage (IEEE
/// 1800-2023 7.5, 7.8, 7.10 value semantics: never aliasing design storage).
bool isLocalOnlyContainerValue(Value value,
                               const llvm::DenseSet<uint64_t> &unawaitedStorage,
                               llvm::DenseSet<Value> &visited) {
  if (!value)
    return false;
  if (!visited.insert(value).second)
    return true;
  if (auto arg = dyn_cast<BlockArgument>(value)) {
    Block *block = arg.getOwner();
    if (!block || !block->getParent() || block->hasNoPredecessors())
      return false;
    unsigned index = arg.getArgNumber();
    for (Block *pred : block->getPredecessors()) {
      auto branch = dyn_cast<BranchOpInterface>(pred->getTerminator());
      if (!branch)
        return false;
      bool matched = false;
      for (unsigned i = 0, e = pred->getNumSuccessors(); i < e; ++i) {
        if (pred->getSuccessor(i) != block)
          continue;
        SuccessorOperands operands = branch.getSuccessorOperands(i);
        if (index >= operands.size())
          return false;
        matched = true;
        if (!isLocalOnlyContainerValue(operands[index], unawaitedStorage,
                                       visited))
          return false;
      }
      if (!matched)
        return false;
    }
    return true;
  }
  Operation *def = value.getDefiningOp();
  if (!def)
    return false;
  if (isa<sim::SimManagedNullOp, sim::SimContainerCreateOp,
          sim::SimContainerCreateLikeOp, sim::SimContainerCloneOp,
          sim::SimContainerImportFixedOp, sim::SimAssocCreateOp>(def))
    return true;
  if (auto select = dyn_cast<arith::SelectOp>(def))
    return isLocalOnlyContainerValue(select.getTrueValue(), unawaitedStorage,
                                     visited) &&
           isLocalOnlyContainerValue(select.getFalseValue(), unawaitedStorage,
                                     visited);
  if (auto load = dyn_cast<sim::SimRefLoadOp>(def)) {
    if (!isa<sim::QueueType, sim::DynamicArrayType, sim::AssocArrayType,
             sim::StringType>(load.getType()))
      return false;
    llvm::DenseSet<Value> refVisited;
    return isLocalOrUnawaitedStorageRef(load.getReference(), unawaitedStorage,
                                        refVisited);
  }
  if (auto ext = dyn_cast<sim::SimAggregateExtractOp>(def))
    return isLocalOnlyContainerValue(ext.getInput(), unawaitedStorage, visited);
  if (auto ext = dyn_cast<sim::SimArrayDynExtractOp>(def))
    return isLocalOnlyContainerValue(ext.getInput(), unawaitedStorage, visited);
  if (auto ext = dyn_cast<sim::SimUnionExtractOp>(def))
    return isLocalOnlyContainerValue(ext.getInput(), unawaitedStorage, visited);
  return false;
}

/// Heap-allocating operations that construct a fresh managed value without
/// mutating any pre-existing heap object.
bool isFreshHeapAllocationOp(Operation *op) {
  return isa<
      sim::SimContainerCreateOp, sim::SimContainerCreateLikeOp,
      sim::SimContainerCloneOp, sim::SimContainerImportFixedOp,
      sim::SimAssocCreateOp, sim::SimAssocTraverseOp, sim::SimStringLiteralOp,
      sim::SimStringFromPackedOp, sim::SimStringConcatOp,
      sim::SimStringRepeatOp, sim::SimStringSubstrOp, sim::SimStringPutcOp,
      sim::SimStringCaseConvertOp, sim::SimStringFormatIntegerOp,
      sim::SimStringFormatRealOp, sim::SimStringOutputFormatOp,
      sim::SimAggregateCreateStringsOp, sim::SimStringScanFieldOp,
      sim::SimScanDynamicValidateOp, sim::SimStringScanDynamicOp,
      sim::SimArrayUniqueKeyOp, sim::SimBoxPackOp, sim::SimBoxBindTypeOp>(op);
}

/// If `op` mutates a single heap container operand, return that operand.
Value getMutatedContainerTarget(Operation *op) {
  if (auto write = dyn_cast<sim::SimContainerWriteOp>(op))
    return write.getContainer();
  if (auto swap = dyn_cast<sim::SimContainerSwapOp>(op))
    return swap.getContainer();
  if (auto del = dyn_cast<sim::SimContainerDeleteOp>(op))
    return del.getContainer();
  if (auto del = dyn_cast<sim::SimQueueDeleteOp>(op))
    return del.getQueue();
  if (auto pop = dyn_cast<sim::SimQueuePopOp>(op))
    return pop.getContainer();
  if (auto ins = dyn_cast<sim::SimQueueInsertOp>(op))
    return ins.getQueue();
  if (auto push = dyn_cast<sim::SimQueuePushBackOp>(op))
    return push.getContainer();
  if (auto write = dyn_cast<sim::SimAssocWriteOp>(op))
    return write.getArray();
  if (auto del = dyn_cast<sim::SimAssocDeleteOp>(op))
    return del.getArray();
  if (auto def = dyn_cast<sim::SimAssocSetDefaultOp>(op))
    return def.getArray();
  return {};
}

/// The compute graph's summary of `function`, including its callees, names
/// every design root it touches; a formal target is one of its own
/// arguments, which a DPI export receives and returns by value.
bool hasAllowedTargets(sim::SimFuncOp function, bool allowReads,
                       const llvm::DenseSet<uint64_t> &unawaitedStorage) {
  ArrayAttr summary = function.getEffectSummaryAttr();
  if (!summary) {
    // Before compute-graph construction, a pure computation on plain value
    // operands/results needs no storage inventory. In particular, constant
    // parameter-query exports cannot let a context import reach design state
    // (1800-2023 35.5.1.3/35.5.3). Handles, loads, effects and unknown ops keep
    // the conservative fallback until complete summaries exist.
    bool pure = true;
    function.walk([&](Operation *op) {
      if (op == function)
        return;
      pure &= op->getNumRegions() == 0 && isMemoryEffectFree(op) &&
              llvm::all_of(op->getOperandTypes(), isPlainValueType) &&
              llvm::all_of(op->getResultTypes(), isPlainValueType);
    });
    return pure;
  }
  return llvm::all_of(
      summary, [allowReads, &unawaitedStorage](Attribute attribute) {
        auto effect = dyn_cast<schedule::ComputeEffectAttr>(attribute);
        if (!effect)
          return false;
        if (effect.getTarget() == schedule::ComputeTargetKind::Local ||
            effect.getTarget() == schedule::ComputeTargetKind::Formal)
          return true;
        if (!allowReads ||
            effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
          return false;
        if (effect.getEffect() == schedule::ComputeEffectKind::Read)
          return true;
        return effect.getEffect() == schedule::ComputeEffectKind::Write &&
               unawaitedStorage.contains(effect.getDescriptor());
      });
}

bool isTransparentOperation(Operation *operation, bool allowReads,
                            const llvm::DenseSet<uint64_t> &unawaitedStorage) {
  // A call is judged by its callee, which the closure walk visits.
  if (isa<sim::SimCallOp>(operation))
    return true;
  if (sim::isSuspensionOp(operation) || mayRunForeignDesignCode(operation) ||
      isa<sim::SimSpawnOp, sim::SimProcessControlOp, sim::SimControlDisableOp,
          sim::SimControlDisableSelectedOp, sim::SimTaskCallOp,
          sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
          sim::SimClassVirtualTaskCallOp>(operation))
    return false;
  auto interface = dyn_cast<MemoryEffectOpInterface>(operation);
  if (!interface)
    return operation->getNumRegions() == 0 ||
           operation->hasTrait<OpTrait::IsTerminator>();
  SmallVector<MemoryEffects::EffectInstance> effects;
  interface.getEffects(effects);
  return llvm::all_of(effects, [&](const MemoryEffects::EffectInstance &e) {
    if (isTransparentResource(e.getResource()))
      return true;
    if (!allowReads || !isa<sim::HeapResource>(e.getResource()))
      return false;
    // Reading a queue, dynamic/associative array, string or class property
    // cannot publish a value change (IEEE 1800-2023 35.8, 38.36.1).
    if (isa<MemoryEffects::Read>(e.getEffect()))
      return true;
    if (isFreshHeapAllocationOp(operation))
      return true;
    if (Value target = getMutatedContainerTarget(operation)) {
      llvm::DenseSet<Value> visited;
      return isLocalOnlyContainerValue(target, unawaitedStorage, visited);
    }
    return false;
  });
}

SmallVector<sim::SimFuncOp, 0> getExports(sim::SimDesignOp design) {
  SmallVector<sim::SimFuncOp, 0> exports;
  for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
    if (dpi::has<dpi::Export>(function))
      exports.push_back(function);
  return exports;
}

/// Mark the `subroutine_storage` that a process waits for or writes with a
/// nonblocking assignment. The effect summaries name it, but later passes drop
/// the summaries of the processes that they fuse.
void markAwaitedStorage(sim::SimDesignOp design) {
  llvm::DenseSet<uint64_t> awaited;
  for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
    if (ArrayAttr summary = function.getEffectSummaryAttr())
      for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>())
        if (effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
            effect.getEffect() != schedule::ComputeEffectKind::Read &&
            effect.getEffect() != schedule::ComputeEffectKind::Write)
          awaited.insert(effect.getDescriptor());
  for (sim::SimStorageDeclOp decl : design.getOps<sim::SimStorageDeclOp>())
    if (sim::has<sim::metadata::SubroutineStorage>(decl) &&
        awaited.contains(decl.getId()))
      sim::mark<sim::metadata::AwaitedStorage>(decl);
}

/// Collect the `subroutine_storage` descriptors that no process waits for. HDL
/// can call an exported function and its callees too (IEEE 1800-2023 35.7), and
/// any of these calls can be inlined, so every code unit may read and write the
/// storage. Only a waiting process would have to see a store that an export
/// makes.
llvm::DenseSet<uint64_t>
collectUnawaitedSubroutineStorage(sim::SimDesignOp design) {
  llvm::DenseSet<uint64_t> storage;
  for (sim::SimStorageDeclOp decl : design.getOps<sim::SimStorageDeclOp>())
    if (sim::has<sim::metadata::SubroutineStorage>(decl) &&
        !sim::has<sim::metadata::AwaitedStorage>(decl))
      storage.insert(decl.getId());
  return storage;
}

/// Check every export closure. Only the writer check permits design reads and
/// writes to subroutine storage that nothing waits for.
bool checkExportClosures(sim::SimDesignOp design, bool allowReads = false) {
  auto pending = getExports(design);
  if (pending.empty())
    return true;
  SymbolTable symbols(design);
  llvm::DenseSet<Operation *> exportClosure;
  bool validClosure = true;
  while (validClosure && !pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!exportClosure.insert(function).second)
      continue;
    if (function.isExternal()) {
      validClosure = false;
      break;
    }
    function.walk([&](sim::SimCallOp call) {
      if (!validClosure)
        return;
      if (auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee()))
        pending.push_back(callee);
      else
        validClosure = false;
    });
  }
  if (!validClosure)
    return false;

  llvm::DenseSet<uint64_t> unawaitedStorage;
  if (allowReads)
    unawaitedStorage = collectUnawaitedSubroutineStorage(design);

  bool transparent = true;
  for (Operation *op : exportClosure) {
    auto function = cast<sim::SimFuncOp>(op);
    if (!hasAllowedTargets(function, allowReads, unawaitedStorage)) {
      transparent = false;
      break;
    }
    function.walk([&](Operation *operation) {
      if (!transparent || operation == function.getOperation())
        return;
      // A call continuation tests for termination and loops may poll GC
      // even when the callee only reads or mutates its own locals. Neither
      // can publish a value change (38.36.1).
      if (allowReads &&
          isa<sim::SimTerminationRequestedOp, sim::SimGCSafepointOp>(operation))
        return;
      if (!isTransparentOperation(operation, allowReads, unawaitedStorage))
        transparent = false;
    });
    if (!transparent)
      break;
  }
  return transparent;
}

} // namespace

bool DPIEffectAnalysis::exportsAreUnreachable(ModuleOp module,
                                              runtime::ExecutionFlags flags) {
  using Flags = runtime::ExecutionFlags;
  // A host can register and invoke an import through the runtime API. Only
  // the generated main owns its context exclusively. Other interfaces, in
  // particular VPI callbacks, have simulator-defined access (35.5.3).
  // Keep the VPI contract even when the driver elided a read link's
  // reflection tables after finding no application.
  if (!native::has<native::ClosedExecutable>(module) ||
      module.lookupSymbol("main") || native::has<native::StartupVpi>(module) ||
      native::has<native::NoVPIApplication>(module) ||
      native::has<native::ReadableEvalState>(module) ||
      runtime::bitEnumContainsAny(flags, Flags::VPIRead | Flags::VPIWrite))
    return false;
  auto designs = module.getOps<sim::SimDesignOp>();
  if (!llvm::hasSingleElement(designs))
    return false;
  auto graph = (*designs.begin()).getComputeGraphAttr();
  if (!graph || graph.getVpi() != schedule::ComputeVPIMode::Off)
    return false;

  // Only a context import call installs the active scope required by
  // export_call. A declaration installs no scope. svSetScope can select
  // any instance, so check every call site (IEEE 1800-2023 35.5.3, 35.8).
  return !anyNested<Operation *>(module, [](Operation *op) {
    return mayRunForeignDesignCode(op, /*contextOnly=*/true);
  });
}

SmallVector<sim::SimFuncOp, 0>
DPIEffectAnalysis::getReachableExports(sim::SimDesignOp design) {
  auto exports = getExports(design);
  if (exports.empty() ||
      !anyNested<sim::SimDPICallOp>(
          design, [](sim::SimDPICallOp call) { return call.getIsContext(); }))
    return {};
  // C can select any instantiated export scope with svGetScopeFromName and
  // svSetScope (IEEE 1800-2023 35.5.3, lines 64220-64226).
  return exports;
}

ArrayAttr
DPIEffectAnalysis::getExportWrites(sim::SimDesignOp design,
                                   ArrayRef<sim::SimFuncOp> reachableExports) {
  // The transparency certificate survives rewrites that discard summaries.
  if (auto recorded = dpi::get<dpi::TransparentExports>(design);
      recorded && recorded.getValue())
    return ArrayAttr::get(design.getContext(), {});
  SmallVector<Attribute> writes;
  for (sim::SimFuncOp function : reachableExports) {
    ArrayAttr summary = function.getEffectSummaryAttr();
    if (!summary)
      return {};
    for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
      using Kind = schedule::ComputeEffectKind;
      using Target = schedule::ComputeTargetKind;
      if (effect.getEffect() != Kind::Write &&
          effect.getEffect() != Kind::Drive && effect.getEffect() != Kind::NBA)
        continue;
      if (effect.getTarget() == Target::Unknown)
        return {};
      // The export's formals live in its DPI argument frame. An import's
      // copy-outs to design storage are already ordinary HDL writes.
      if (effect.getTarget() == Target::Descriptor)
        writes.push_back(effect);
    }
  }
  return ArrayAttr::get(design.getContext(), writes);
}

bool DPIEffectAnalysis::exportsAreReadOnly(sim::SimDesignOp design) {
  if (auto recorded = dpi::get<dpi::TransparentExports>(design);
      recorded && recorded.getValue())
    return true;
  return checkExportClosures(design, /*allowReads=*/true);
}

bool DPIEffectAnalysis::getExportUnwatchableWrites(
    sim::SimDesignOp design, llvm::DenseSet<uint64_t> &storageIds,
    llvm::DenseSet<uint64_t> &netIds) {
  storageIds.clear();
  netIds.clear();
  if (auto recorded = dpi::get<dpi::TransparentExports>(design);
      recorded && recorded.getValue())
    return true;
  auto pending = getReachableExports(design);
  if (pending.empty())
    return true;
  SymbolTable symbols(design);
  llvm::DenseSet<Operation *> exportClosure;
  while (!pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!exportClosure.insert(function).second)
      continue;
    if (function.isExternal())
      return false;
    bool resolved = true;
    function.walk([&](sim::SimCallOp call) {
      if (!resolved)
        return;
      if (auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee()))
        pending.push_back(callee);
      else
        resolved = false;
    });
    if (!resolved)
      return false;
  }

  llvm::DenseSet<uint64_t> unawaitedStorage =
      collectUnawaitedSubroutineStorage(design);
  for (Operation *op : exportClosure) {
    auto function = cast<sim::SimFuncOp>(op);
    ArrayAttr summary = function.getEffectSummaryAttr();
    if (!summary) {
      if (!hasAllowedTargets(function, /*allowReads=*/true, unawaitedStorage))
        return false;
    } else {
      for (Attribute attribute : summary) {
        auto effect = dyn_cast<schedule::ComputeEffectAttr>(attribute);
        if (!effect)
          return false;
        using Kind = schedule::ComputeEffectKind;
        using Resource = schedule::ComputeResourceKind;
        using Target = schedule::ComputeTargetKind;
        if (effect.getTarget() == Target::Local ||
            effect.getTarget() == Target::Formal)
          continue;
        if (effect.getTarget() != Target::Descriptor)
          return false;
        if (effect.getEffect() == Kind::Read)
          continue;
        if (effect.getEffect() != Kind::Write &&
            effect.getEffect() != Kind::Drive &&
            effect.getEffect() != Kind::NBA)
          return false;
        if (effect.getResource() == Resource::Storage) {
          if (effect.getEffect() == Kind::Write &&
              unawaitedStorage.contains(effect.getDescriptor()))
            continue;
          storageIds.insert(effect.getDescriptor());
        } else if (effect.getResource() == Resource::Net) {
          netIds.insert(effect.getDescriptor());
        } else {
          return false;
        }
      }
    }
    bool bounded = true;
    function.walk([&](Operation *operation) {
      if (!bounded || operation == function.getOperation())
        return;
      if (isa<sim::SimTerminationRequestedOp, sim::SimGCSafepointOp>(operation))
        return;
      if (!isTransparentOperation(operation, /*allowReads=*/true,
                                  unawaitedStorage))
        bounded = false;
    });
    if (!bounded)
      return false;
  }
  return true;
}

void DPIEffectAnalysis::record(sim::SimDesignOp design) {
  if (!getExports(design).empty())
    markAwaitedStorage(design);
  dpi::set<dpi::TransparentExports>(
      design, BoolAttr::get(design.getContext(), checkExportClosures(design)));
}

DPIEffectAnalysis::DPIEffectAnalysis(sim::SimDesignOp design) {
  schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
  bool vpiOff = graph && graph.getVpi() == schedule::ComputeVPIMode::Off;
  if (BoolAttr recorded = dpi::get<dpi::TransparentExports>(design))
    transparentExports = recorded.getValue();
  else
    transparentExports = checkExportClosures(design);
  transparentContext = vpiOff && transparentExports;
  // With a transparent context mayAccessDesign is false for every op.
  // Skip the whole-design walk, including its parallel work list.
  if (!transparentContext)
    opaqueCalls = anyNested<Operation *>(
        design, [&](Operation *op) { return mayAccessDesign(op); });
}

bool DPIEffectAnalysis::mayAccessDesign(Operation *operation) const {
  return !transparentContext &&
         mayRunForeignDesignCode(operation, /*contextOnly=*/true);
}

bool DPIEffectAnalysis::mayReachDesignThroughExports(
    sim::SimDPICallOp call) const {
  return call.getIsContext() && !transparentExports;
}

} // namespace talos::analysis
