//===- SimulationPackedLowering.cpp - Packed simulation conversion ----===//

#include "SimulationPackedLowering.h"
#include "NativeRuntimeCalls.h"
#include "SimulationLocalStorageLowering.h"
#include "SimulationPrivateQueues.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/AccessFootprintAnalysis.h"
#include "talos/Analysis/GuardedCover.h"
#include "talos/Analysis/LocalStorageAnalysis.h"
#include "talos/Analysis/NativeWordAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationSDF.h"

#include "talos/Analysis/ClassBitstreamPlan.h"
#include "talos/Analysis/IntegerRangeIPO.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationStorageAnalysis.h"
#include "talos/Analysis/StateDomainAnalysis.h"
#include "talos/Conversion/AssocReadSite.h"
#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Conversion/SimulationToRuntime.h"
#include "talos/Conversion/SimulationToStandard.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Conversion/SCFToControlFlow/SCFToControlFlow.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/SCF/IR/SCF.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/IR/DataLayout.h"
#include "llvm/IR/LLVMContext.h"
#include <chrono>
#include <cstring>
#include <limits>
#include <vector>

using namespace mlir;

namespace talos::detail {

namespace {

constexpr auto inductiveTwoStateAccessAttr =
    ::talos::schedule::Field::EvalInductiveTwoStateAccess;
constexpr auto inductiveTwoStateAttr =
    ::talos::schedule::Field::EvalInductiveTwoState;

/// Every read that `domains` takes as known in a two-state copy must lie in the
/// state that the guard of the copy tested, and no write that may be X/Z may
/// come between (GuardedCover).
LogicalResult verifyGuardedReads(sim::SimFuncOp function,
                                 const analysis::HandleDataflowResult &handles,
                                 const StateDomainAnalysis &domains) {
  auto state = analysis::GuardedCover::getState(function);
  auto path = analysis::GuardedCover::getPathState(function);
  std::optional<analysis::AccessFootprintAnalysis> footprints;
  WalkResult walked = function.walk([&](Operation *operation) {
    if (!isa<sim::SimRefLoadOp, sim::SimNetReadOp>(operation) ||
        !hasUnknownPlane(operation->getResult(0).getType()))
      return WalkResult::advance();
    StateDomainFact fact = domains.get(operation->getResult(0));
    if (fact.domain != StateDomain::TwoState ||
        fact.reason == StateDomainReason::InfeasibleCFG)
      return WalkResult::advance();
    Value reference = operation->getOperand(0);
    if (domains.isCoveredAccess(operation)) {
      if (state.contains(operation, reference, handles, nullptr) ||
          path.contains(operation, reference, handles, nullptr))
        return WalkResult::advance();
      if (!footprints)
        footprints.emplace(function, handles);
      if (state.contains(operation, reference, handles, &*footprints) ||
          path.contains(operation, reference, handles, &*footprints))
        return WalkResult::advance();
    }
    operation->emitError("internal error of the compiler: a two-state copy "
                         "takes this value as free of X and Z, but its guard "
                         "does not test all of the state read here, or a write "
                         "after the guard may store X or Z in it");
    return WalkResult::interrupt();
  });
  return failure(walked.wasInterrupted());
}

LogicalResult convertNativeAggregateType(Type type,
                                         SmallVectorImpl<Type> &results) {
  std::optional<unsigned> width = nativeStateWidth(type);
  if (!width)
    return failure();
  Type plane = IntegerType::get(type.getContext(), *width);
  results.push_back(plane);
  if (containsLogic(type))
    results.push_back(plane);
  return success();
}

bool hasNoLogic(Operation *operation) {
  for (Type type : operation->getOperandTypes())
    if (containsLogic(type))
      return false;
  for (Type type : operation->getResultTypes())
    if (containsLogic(type))
      return false;
  for (Region &region : operation->getRegions())
    for (Block &block : region)
      for (BlockArgument argument : block.getArguments())
        if (containsLogic(argument.getType()))
          return false;
  return true;
}

void fuseWideDynamicRefCopies(
    ModuleOp module, DenseSet<Operation *> &nativeTwoStateOperations,
    DenseMap<Operation *, NativeStateAccessInfo> &stateAccesses) {
  SmallVector<std::pair<sim::SimRefLoadOp, sim::SimRefStoreOp>> copies;
  DenseMap<Operation *, std::unique_ptr<analysis::LocalStorageAnalysis>> locals;
  module.walk([&](sim::SimRefStoreOp store) {
    auto load = store.getValue().getDefiningOp<sim::SimRefLoadOp>();
    std::optional<unsigned> width =
        nativeStateWidth(store.getValue().getType());
    if (!load || !load->hasOneUse() || load->getNextNode() != store || !width ||
        *width <= 64)
      return;
    auto destination = dyn_cast<BlockArgument>(store.getReference());
    sim::SimFuncOp function = store->getParentOfType<sim::SimFuncOp>();
    if (!destination || !function ||
        destination.getOwner() != &function.getBody().front() ||
        function.getArgAttr(destination.getArgNumber(),
                            sim::metadata::DescriptorId::getNameStr()))
      return;
    // Use the same closed-reference proof as lifetime and stack lowering,
    // including references forwarded through CFG arguments. A private source
    // has no runtime handle and must remain a value snapshot here.
    auto &storage = locals[function];
    if (!storage)
      storage = std::make_unique<analysis::LocalStorageAnalysis>(function);
    if (storage->lookup(load.getReference()))
      return;
    copies.emplace_back(load, store);
  });
  IRRewriter rewriter(module.getContext());
  for (auto [load, store] : copies) {
    rewriter.setInsertionPoint(store);
    auto copy = sim::SimRefCopyOp::create(
        rewriter, store.getLoc(), load.getReference(), store.getReference());
    copy->setAttrs(store->getAttrDictionary());
    if (::talos::schedule::has<assumeCleanSpecializationAttr>(load))
      native::mark<native::BulkCopySourceAssumeClean>(copy);
    nativeTwoStateOperations.erase(load.getOperation());
    stateAccesses.erase(load);
    stateAccesses.erase(store);
    rewriter.eraseOp(store);
    rewriter.eraseOp(load);
  }
}

std::string makeElementTraceBytes(ArrayRef<int64_t> offsets,
                                  ArrayRef<int32_t> kinds) {
  std::string bytes(offsets.size() * sizeof(talos_rt_element_trace_slot_v1),
                    '\0');
  for (auto [index, offset, kind] : llvm::enumerate(offsets, kinds)) {
    talos_rt_element_trace_slot_v1 slot{
        static_cast<uint64_t>(offset),
        static_cast<talos_rt_managed_slot_kind_v1>(kind), 0};
    std::memcpy(bytes.data() + index * sizeof(slot), &slot, sizeof(slot));
  }
  return bytes;
}

uint64_t appendStableHash(uint64_t hash, uint64_t value, unsigned bytes) {
  for (unsigned index = 0; index != bytes; ++index) {
    hash ^= (value >> (index * 8)) & 0xff;
    hash *= TALOS_STABLE_HASH_PRIME;
  }
  return hash;
}

std::string encodeBitstreamPlan(ArrayRef<int64_t> plan) {
  std::string bytes;
  bytes.reserve(plan.size() * sizeof(int64_t));
  for (int64_t signedWord : plan) {
    uint64_t word = static_cast<uint64_t>(signedWord);
    for (unsigned index = 0; index != sizeof(word); ++index)
      bytes.push_back(static_cast<char>(word >> (index * 8)));
  }
  return bytes;
}

std::string encodeUnsignedPlan(ArrayRef<uint64_t> plan) {
  std::string bytes;
  bytes.reserve(plan.size() * sizeof(uint64_t));
  for (uint64_t word : plan)
    for (unsigned index = 0; index != sizeof(word); ++index)
      bytes.push_back(static_cast<char>(word >> (index * 8)));
  return bytes;
}

// Before a constructor call, the fresh handle may only have initialized its
// own fields (for example its object RNG). An earlier capture, reference
// escape, or call with the handle in another formal keeps all stores.
bool hasPrivateNewReceiver(sim::SimCallOp call) {
  if (call.getNumOperands() < 2)
    return false;
  Value receiver = call.getOperand(1);
  auto allocation = receiver.getDefiningOp<sim::SimClassAllocOp>();
  Block *block = call->getBlock();
  if (!allocation || allocation->getBlock() != block)
    return false;
  auto before = [&](Operation *user) {
    auto *at = block->findAncestorOpInBlock(*user);
    return at && (at == call || at->isBeforeInBlock(call));
  };
  for (OpOperand &use : receiver.getUses()) {
    Operation *user = use.getOwner();
    if (user == call && use.getOperandNumber() == 1)
      continue;
    if (!before(user))
      continue;
    auto field = dyn_cast<sim::SimClassFieldRefOp>(user);
    if (!field)
      return false;
    for (OpOperand &access : field.getResult().getUses()) {
      if (!before(access.getOwner()))
        continue;
      auto store = dyn_cast<sim::SimManagedStoreOp>(access.getOwner());
      if (!store || store.getReference() != field.getResult() ||
          !analysis::isPlainValueType(store.getValue().getType()))
        return false;
    }
  }
  return true;
}

// Track direct fields in the straight-line initialization prefix. A read
// preserves the store that supplies it, and an opaque operation ends the
// prefix. RHS expressions, object RNG seeding and handle stores stay intact.
SmallVector<sim::SimManagedStoreOp> overwrittenInitialFields(Block &entry) {
  Value receiver = entry.getArgument(1);
  DenseMap<StringAttr, sim::SimManagedStoreOp> pending;
  SmallVector<sim::SimManagedStoreOp> redundant;
  auto fieldOf = [&](Value ref) {
    auto field = ref.getDefiningOp<sim::SimClassFieldRefOp>();
    return field && field.getObject() == receiver
               ? field.getFieldAttr().getAttr()
               : StringAttr{};
  };
  for (Operation &op : entry.without_terminator()) {
    if (auto store = dyn_cast<sim::SimManagedStoreOp>(op)) {
      auto field = fieldOf(store.getReference());
      if (!field)
        break;
      if (analysis::isPlainValueType(store.getValue().getType())) {
        auto &previous = pending[field];
        if (previous)
          redundant.push_back(previous);
        previous = store;
      }
    } else if (auto load = dyn_cast<sim::SimManagedLoadOp>(op)) {
      auto field = fieldOf(load.getReference());
      if (!field)
        break;
      pending.erase(field);
    } else if (!isa<sim::SimRefAllocOp, sim::SimRefLoadOp,
                    sim::SimClassFieldRefOp>(op) &&
               (op.getNumRegions() || !isMemoryEffectFree(&op))) {
      break;
    }
  }
  return redundant;
}

// IEEE 1800-2023 8.7: initialization precedes the user constructor body.
// A constructor or a private helper may overwrite several defaults before
// anyone can see them. Prove that property at every call on the executable
// IR, after the frontend has discarded constructor syntax.
unsigned elidePrivateConstructorStores(sim::SimDesignOp design) {
  auto graph = design.getComputeGraphAttr();
  if (!graph || graph.getVpi() != schedule::ComputeVPIMode::Off)
    return 0;
  struct Candidate {
    SmallVector<sim::SimManagedStoreOp> redundant;
    bool called = false, escaped = false;
  };
  DenseMap<StringAttr, Candidate> candidates;
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    if (function.isExternal() || !function.isPrivate() ||
        function.getEntryKind() != sim::EntryKind::Function ||
        function.getNumArguments() < 2)
      continue;
    Block &entry = function.getBody().front();
    if (!isa<sim::ClassHandleType>(entry.getArgument(1).getType()))
      continue;
    auto redundant = overwrittenInitialFields(entry);
    if (!redundant.empty())
      candidates.try_emplace(function.getSymNameAttr(),
                             Candidate{std::move(redundant)});
  }
  if (candidates.empty())
    return 0;
  DenseMap<StringAttr, StringAttr> methods;
  for (auto method : design.getOps<sim::SimClassMethodDeclOp>())
    if (auto impl = method.getImplementationAttr();
        impl && candidates.count(impl.getAttr())) {
      methods[method.getSymNameAttr()] = impl.getAttr();
      if (method.getIsVirtual() || method.getSlot())
        candidates[impl.getAttr()].escaped = true;
    }
  auto uses = analysis::getSymbolUsesConcurrently(&design.getBody());
  if (!uses)
    return 0;
  for (const auto &use : *uses) {
    auto name = use.getSymbolRef().getRootReference();
    Operation *user = use.getUser();
    if (auto method = methods.find(name);
        method != methods.end() && !isa<sim::SimClassDeclOp>(user)) {
      // The implementation names its declaring method. This reciprocal
      // metadata is not a callable reference to the receiver.
      auto function = dyn_cast<sim::SimFuncOp>(user);
      if (!function || function.getSymNameAttr() != method->second ||
          sim::get<sim::metadata::ClassMethod>(function) != use.getSymbolRef())
        candidates[method->second].escaped = true;
    }
    auto found = candidates.find(name);
    if (found == candidates.end() || isa<sim::SimClassMethodDeclOp>(user))
      continue;
    auto call = dyn_cast<sim::SimCallOp>(user);
    if (call && call.getCalleeAttr().getAttr() == name &&
        hasPrivateNewReceiver(call))
      found->second.called = true;
    else
      found->second.escaped = true;
  }
  unsigned removed = 0;
  for (auto &[name, candidate] : candidates)
    if (candidate.called && !candidate.escaped) {
      for (auto store : candidate.redundant)
        store.erase();
      removed += candidate.redundant.size();
    }
  return removed;
}

void fuseWideManagedBitStores(ModuleOp module) {
  SmallVector<sim::SimManagedStoreOp> stores;
  module.walk([&](sim::SimManagedStoreOp store) { stores.push_back(store); });
  IRRewriter rewriter(module.getContext());
  for (sim::SimManagedStoreOp store : stores) {
    auto unflatten =
        store.getValue().getDefiningOp<sim::SimPackedUnflattenOp>();
    auto insert =
        unflatten
            ? unflatten.getInput().getDefiningOp<sim::SimBitsDynInsertOp>()
            : sim::SimBitsDynInsertOp{};
    auto flatten =
        insert ? insert.getInput().getDefiningOp<sim::SimPackedFlattenOp>()
               : sim::SimPackedFlattenOp{};
    auto load = flatten
                    ? flatten.getInput().getDefiningOp<sim::SimManagedLoadOp>()
                    : sim::SimManagedLoadOp{};
    auto inputType = insert ? dyn_cast<IntegerType>(insert.getInput().getType())
                            : IntegerType{};
    auto replacementType =
        insert ? dyn_cast<IntegerType>(insert.getReplacement().getType())
               : IntegerType{};
    auto lowType = insert ? dyn_cast<IntegerType>(insert.getLowBit().getType())
                          : IntegerType{};
    if (!unflatten || !insert || !flatten || !load || !inputType ||
        !replacementType || !lowType || inputType.getWidth() <= 256 ||
        replacementType.getWidth() > 64 ||
        load.getReference() != store.getReference() ||
        !unflatten->hasOneUse() || !insert->hasOneUse() ||
        !flatten->hasOneUse() || !load->hasOneUse())
      continue;
    if (load->getBlock() != store->getBlock())
      continue;
    bool uninterrupted = false;
    for (Operation *operation = load->getNextNode(); operation;
         operation = operation->getNextNode()) {
      if (operation == store.getOperation()) {
        uninterrupted = true;
        break;
      }
      if (!isMemoryEffectFree(operation) || !isSpeculatable(operation))
        break;
    }
    if (!uninterrupted)
      continue;
    rewriter.setInsertionPoint(store);
    sim::SimManagedBitsDynStoreOp::create(
        rewriter, store.getLoc(), insert.getReplacement(), store.getReference(),
        insert.getLowBit());
    rewriter.eraseOp(store);
    rewriter.eraseOp(unflatten);
    rewriter.eraseOp(insert);
    rewriter.eraseOp(flatten);
    rewriter.eraseOp(load);
  }
}

} // namespace

void elideFreshConstructorStores(ModuleOp module) {
  if (native::has<native::ClosedExecutable>(module) &&
      !sim::has<sim::metadata::SnapshotPublications>(module)) {
    unsigned removed = 0;
    sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
      removed += elidePrivateConstructorStores(design);
    });
    if (native::has<native::DebugTiming>(module))
      llvm::errs() << "talos fresh constructor stores: elided=" << removed
                   << '\n';
  }
}

NativeStateLayout makeCleanEvalStateLayout(const NativeStateLayout &layout) {
  NativeStateLayout clean = layout;
  clean.directHandles.insert(clean.guardedHandles.begin(),
                             clean.guardedHandles.end());
  clean.guardedHandles.clear();
  auto authorize = [&](const auto &descriptors) {
    for (const auto &[descriptor, handle] : descriptors) {
      (void)descriptor;
      talos_rt_stable_handle_v1 decoded{};
      if (talos_rt_stable_handle_decode(handle, &decoded) &&
          decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC && decoded.offset == 0)
        clean.directHandles.insert(decoded.id);
    }
  };
  authorize(clean.nets);
  authorize(clean.drivers);
  return clean;
}

// The layout of a load that runs only as a process activation. Outside an
// observer's scoped publication view, the checked load of a fixed in-bounds
// range reads the plane that an installed generated plan owns
// (talos_rt_v1_native_state_load_plane). Such a load of a fixed range
// therefore reads guarded storage and static nets in place, as
// directSubscriberReads loads do. Only loads admitted site by site take it:
// dynamic selections, driver contributions and stores never do.
static NativeStateLayout
makeActivationReadLayout(const NativeStateLayout &layout) {
  NativeStateLayout reads = layout;
  reads.directHandles.insert(reads.guardedHandles.begin(),
                             reads.guardedHandles.end());
  reads.guardedHandles.clear();
  for (const auto &[descriptor, handle] : reads.nets) {
    (void)descriptor;
    talos_rt_stable_handle_v1 decoded{};
    if (talos_rt_stable_handle_decode(handle, &decoded) &&
        decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC && decoded.offset == 0)
      reads.directHandles.insert(decoded.id);
  }
  return reads;
}

// IEEE 1800-2023 4.4.2.5: a fused Observed kernel resumes all its members at
// its one shared wait. Collect the loads and sampled reads of the blocks that
// wait resumes, and count the markers whose proof no longer holds.
//
// The producer (FuseObservedProcesses) proves the kernel an Observed process
// that only the root initializer spawns, once, with its only suspension an
// Observed edge wait outside the entry block, and with start-up blocks that
// reach the wait and are disjoint from the resumed ones. Any pass in between
// may have changed that, so the marker is trusted only while all of it still
// holds; otherwise it is ignored and every read stays checked.
//
// The resumed blocks then run only as the kernel's own activation, which the
// scheduler starts, never inside an observer evaluation, whose scoped
// publication view the checked loads apply. An observer evaluator is an
// expression: it can enable no task (13.4 b, lrm-2023.txt:21962-21963), nor
// call an exported task through an import (35.8, lrm-2023.txt:64743-64744),
// the only ways back into the scheduler beneath it, and the runtime defers
// value-change callbacks at nonzero observer depth.
static unsigned
collectFusedObservedResumeReads(ModuleOp module, DenseSet<Operation *> &loads,
                                DenseSet<Operation *> &sampled) {
  unsigned stale = 0;
  module.walk([&](sim::SimSuspendEdgeOp suspend) {
    if (!schedule::has<schedule::Field::FusedObservedResume>(suspend))
      return;
    auto function = suspend->getParentOfType<sim::SimFuncOp>();
    auto design = function ? function->getParentOfType<sim::SimDesignOp>()
                           : sim::SimDesignOp{};
    std::optional<sim::EventRegion> resume = suspend.getResumeRegion();
    Block *wait = suspend->getBlock();
    Block *entry = wait->isEntryBlock() ? nullptr : &wait->getParent()->front();
    Block *continuation = suspend.getContinuation();
    if (!design || function.getHomeRegion() != sim::EventRegion::Observed ||
        !resume || *resume != sim::EventRegion::Observed ||
        suspend->getParentRegion() != &function.getBody() || !entry ||
        continuation == wait) {
      ++stale;
      return;
    }
    // Spawned once, by the root initializer's entry block, with no handle,
    // and never called.
    StringAttr name = function.getSymNameAttr();
    SmallVector<Operation *, 1> spawns;
    bool called = false;
    design.walk([&](Operation *operation) {
      if (auto spawn = dyn_cast<sim::SimSpawnOp>(operation)) {
        if (spawn.getCalleeAttr().getAttr() == name)
          spawns.push_back(operation);
      } else if (auto spawn = dyn_cast<schedule::NativeSpawnOp>(operation)) {
        if (spawn.getCalleeAttr().getAttr() == name)
          spawns.push_back(operation);
      } else if (auto call = dyn_cast<CallOpInterface>(operation)) {
        auto callee =
            dyn_cast_if_present<SymbolRefAttr>(call.getCallableForCallee());
        called |= callee && callee.getRootReference() == name;
      }
    });
    auto root = spawns.size() == 1
                    ? dyn_cast<sim::SimFuncOp>(spawns.front()->getParentOp())
                    : sim::SimFuncOp{};
    if (called || !root ||
        root.getEntryKind() != sim::EntryKind::RootInitializer ||
        spawns.front()->getBlock() != &root.getBody().front() ||
        !spawns.front()->getResult(0).use_empty()) {
      ++stale;
      return;
    }
    auto reach = [&](Block *start, DenseSet<Block *> &seen) {
      SmallVector<Block *> work{start};
      while (!work.empty()) {
        Block *block = work.pop_back_val();
        if (block == wait || !seen.insert(block).second)
          continue;
        llvm::append_range(work, block->getSuccessors());
      }
    };
    DenseSet<Block *> startup, resumed;
    reach(entry, startup);
    reach(continuation, resumed);
    if (llvm::none_of(startup,
                      [&](Block *block) {
                        return llvm::is_contained(block->getSuccessors(), wait);
                      }) ||
        llvm::any_of(resumed,
                     [&](Block *block) { return startup.contains(block); })) {
      ++stale;
      return;
    }
    for (Block *block : resumed)
      for (Operation &operation : *block) {
        if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(operation))
          loads.insert(&operation);
        else if (isa<sim::SimSampledReadOp>(operation))
          sampled.insert(&operation);
      }
  });
  return stale;
}

// A source publication may invoke a value-change application; vpiFinish
// takes effect when that application returns (38.4). A clean eval clone
// cannot enter a subscriber, and its original source actor supplies these
// fences when a real writer is watched. Propagate the cut through ordinary
// HDL calls so their callers do not resume after the application finishes.
static void fenceSourcePublications(ModuleOp module) {
  SymbolTableCollection symbols;
  DenseMap<Operation *, SmallVector<Operation *>> cuts, callers;
  llvm::SetVector<Operation *> publishing;
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (function.isExternal() || !function.getNumArguments() ||
        !isa<sim::ContextType>(function.getArgumentTypes().front()) ||
        schedule::has<schedule::Field::EvalContinuation>(function) ||
        schedule::has<schedule::Field::EvalRawCaptures>(function) ||
        schedule::has<schedule::metadata::nativeRegionBody>(function))
      return;
    function.walk([&](Operation *op) {
      if (isa<schedule::NativeStateFrameStoreOp, schedule::NativeTransitionOp,
              schedule::NativeHandleTransitionOp,
              schedule::NativeHandleTransitionBytesOp>(op) ||
          callsNativeRuntime(op, NativeRuntimeEntry::NativeOverride) ||
          callsNativeRuntime(op, NativeRuntimeEntry::NativeDynamicOverride) ||
          callsNativeRuntime(op, NativeRuntimeEntry::NativeReleaseOverride) ||
          callsNativeRuntime(op, NativeRuntimeEntry::MethodInvoke) ||
          callsNativeRuntime(op, NativeRuntimeEntry::InterfaceMethodInvoke)) {
        publishing.insert(function);
        cuts[function].push_back(op);
      } else if (auto call = dyn_cast<sim::SimCallOp>(op)) {
        if (auto callee = symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
                call, call.getCalleeAttr()))
          callers[callee].push_back(op);
      }
    });
  });
  for (size_t i = 0; i < publishing.size(); ++i)
    for (Operation *call : callers[publishing[i]]) {
      auto caller = call->getParentOfType<sim::SimFuncOp>();
      publishing.insert(caller);
      cuts[caller].push_back(call);
    }
  for (Operation *source : publishing) {
    auto function = cast<sim::SimFuncOp>(source);
    auto &sites = cuts[source];
    llvm::erase_if(sites, [](Operation *op) {
      return isa_and_nonnull<sim::SimReturnOp>(op->getNextNode());
    });
    if (sites.empty())
      continue;
    auto *stop = new Block;
    function.getBody().push_back(stop);
    OpBuilder builder = OpBuilder::atBlockBegin(stop);
    SmallVector<Value> results;
    for (Type type : function.getResultTypes()) {
      Type raw = convertProcessType(type, module.getContext());
      Value zero = LLVM::ZeroOp::create(builder, function.getLoc(), raw);
      if (raw != type)
        zero = UnrealizedConversionCastOp::create(builder, function.getLoc(),
                                                  type, zero)
                   .getResult(0);
      results.push_back(zero);
    }
    emitManagedRootRangePop(builder, function.getLoc(), function,
                            findManagedRootRangeRecord(function));
    sim::SimReturnOp::create(builder, function.getLoc(), results);
    for (Operation *op : llvm::reverse(sites)) {
      Block *resume = op->getBlock()->splitBlock(std::next(op->getIterator()));
      builder.setInsertionPointToEnd(op->getBlock());
      Value ctx = sim::SimContextRuntimeOp::create(
          builder, op->getLoc(), runtime::ContextType::get(module.getContext()),
          function.getArgument(0));
      auto finish = runtime::RTTerminationRequestedOp::create(
          builder, op->getLoc(), builder.getI1Type(), ctx);
      finish.setLiveContext(true);
      cf::CondBranchOp::create(builder, op->getLoc(), finish, stop, resume);
    }
  }
}

LogicalResult lowerPackedSimulationOperations(
    ModuleOp module, const llvm::DataLayout &dataLayout,
    const NativeStateLayout &stateLayout, bool enableDirectStaticState,
    bool directDriverStores, const NativeStaticNBAPlan *staticNBAPlan,
    bool vpiAllowsWrite, bool experimentalTwoState,
    bool generatedPlanOwnsPlanes,
    llvm::function_ref<LogicalResult()> threadStatuses) {
  MLIRContext *context = module.getContext();
  if (stateLayout.directContinuous) {
    OpBuilder builder = OpBuilder::atBlockBegin(module.getBody());
    auto pointer = LLVM::LLVMPointerType::get(context);
    // Each contribution plane is bound through a pointer global.
    for (schedule::StatePlane plane :
         {schedule::StatePlane::ContributionValue,
          schedule::StatePlane::ContributionUnknown,
          schedule::StatePlane::ContributionMask}) {
      StringRef name = schedule::getStatePlaneGlobalName(plane);
      auto global =
          LLVM::GlobalOp::create(builder, module.getLoc(), pointer, false,
                                 LLVM::Linkage::Internal, name, Attribute{}, 8);
      Block *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder initializer = OpBuilder::atBlockEnd(init);
      LLVM::ReturnOp::create(
          initializer, module.getLoc(),
          LLVM::ZeroOp::create(initializer, module.getLoc(), pointer));
    }
  }
  bool detailedTiming = native::has<native::DebugTiming>(module);
  auto lastTiming = std::chrono::steady_clock::now();
  auto markTiming = [&](StringRef name) {
    if (!detailedTiming)
      return;
    auto now = std::chrono::steady_clock::now();
    double seconds = std::chrono::duration<double>(now - lastTiming).count();
    llvm::errs() << "talos packed timing: " << name << ": " << seconds
                 << " s\n";
    lastTiming = now;
  };
  // Avoid lowering a narrow update of a wide managed packed field into one
  // enormous LLVM integer. Besides copying the whole field, i32k shifts make
  // SelectionDAG instruction selection superlinear. Bytecode has already been
  // frozen before this native-only rewrite.
  fuseWideManagedBitStores(module);
  localizeWideAggregateConstants(module);
  // Root spawns bind their owner's initialization RNG per spawn-table row.
  foldNativeSpawnInitializationScopes(module);
  // Consume the whole-design X/Z proof in the AOT path after suspension
  // threading has reached its final SSA shape. Signatures and canonical frames
  // remain two-plane ABI objects, but proven block arguments, call results,
  // and local producers expose a constant-zero unknown plane to LLVM.
  DenseSet<Value> nativeTwoStateValues;
  DenseSet<Operation *> nativeTwoStateOperations;
  module.walk([&](Operation *operation) {
    if (isTwoStateSpecializationEnabled(module) &&
        sim::has<sim::metadata::KnownLogicResult>(operation) &&
        operation->getNumResults() == 1 &&
        isa<sim::LogicType>(operation->getResult(0).getType()))
      nativeTwoStateValues.insert(operation->getResult(0));
  });
  // Keep selector proofs separate from value-domain proofs: a known index
  // does not imply that the selected four-state data is known. This snapshot
  // is consumed by the access patterns before their source ops are erased.
  DenseMap<Operation *, NativeStateAccessInfo> stateAccesses;
  DenseSet<Operation *> inBoundsSelections;
  DenseSet<Operation *> completePackedSliceNBAs;
  DenseSet<Value> byteAddressableState;
  FailureOr<uint64_t> stateDomainFunctionLimit =
      getNativeStateDomainFunctionLimit(module);
  if (failed(stateDomainFunctionLimit))
    return failure();
  // Selector safety is independent of optional whole-design X/Z propagation.
  // Freeze design normalization once, then solve each function in isolation
  // against the already-published interprocedural integer summaries.
  SmallVector<sim::SimFuncOp> proofFunctions;
  DenseMap<Operation *, size_t> proofIndices;
  DenseMap<Operation *, std::unique_ptr<analysis::HandleDataflowAnalysis>>
      designHandleInputs;
  sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
    designHandleInputs[design] =
        std::make_unique<analysis::HandleDataflowAnalysis>(design);
    for (auto function : design.getOps<sim::SimFuncOp>())
      if (!function.isExternal()) {
        proofIndices[function] = proofFunctions.size();
        proofFunctions.push_back(function);
      }
  });
  std::vector<analysis::HandleDataflowResult> handleProofs(
      proofFunctions.size());
  std::vector<SmallVector<Operation *>> completeSliceProofs(
      proofFunctions.size());
  parallelForEach(
      context, llvm::seq<size_t>(0, proofFunctions.size()), [&](size_t index) {
        auto function = proofFunctions[index];
        auto design = function->getParentOfType<sim::SimDesignOp>();
        handleProofs[index] =
            designHandleInputs.find(design)->second->analyze(function);
        // Freeze containment on the source CFG before conversion rewrites
        // handles. Each worker owns its solver and result; no proof is
        // inferred from a partially converted operation (LRM 11.5.1).
        std::unique_ptr<analysis::NativeWordRangeAnalysis> sliceRanges;
        function.walk([&](sim::SimNBAEnqueueOp enqueue) {
          Operation *view = enqueue.getDestination().getDefiningOp();
          if (!isa_and_present<sim::SimRefDynExtractOp,
                               sim::SimDriverDynExtractOp>(view))
            return;
          if (!sliceRanges)
            sliceRanges =
                std::make_unique<analysis::NativeWordRangeAnalysis>(function);
          if (sliceRanges->containsPackedSlice(view))
            completeSliceProofs[index].push_back(enqueue);
        });
      });
  for (const auto &proofs : completeSliceProofs)
    completePackedSliceNBAs.insert(proofs.begin(), proofs.end());
  for (const auto &handles : handleProofs) {
    nativeTwoStateValues.insert(handles.knownLogicValues.begin(),
                                handles.knownLogicValues.end());
    for (const auto &[reference, certificate] : handles.certificates) {
      Operation *selection = reference.getDefiningOp();
      if (!selection || !certificate.inBounds ||
          !isa<sim::SimRefArrayElementOp, sim::SimRefDynExtractOp,
               schedule::NativeWordViewOp>(selection))
        continue;
      auto fact = handles.facts.find(reference);
      if (fact == handles.facts.end() || !fact->second.descriptor ||
          fact->second.resource != schedule::ComputeResourceKind::Storage ||
          fact->second.rootWidth > INT32_MAX)
        continue;
      auto root = stateLayout.storage.find(*fact->second.descriptor);
      talos_rt_stable_handle_v1 decoded{};
      if (root != stateLayout.storage.end() &&
          talos_rt_stable_handle_decode(root->second, &decoded) &&
          decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC)
        inBoundsSelections.insert(selection);
    }
  }
  markTiming("parallel selector proofs");
  auto sampledRanges = getSampledRangeLayout(module, stateLayout.bitCount);
  if (failed(sampledRanges))
    return failure();
  // Collected before any rewrite; later only looked up, never dereferenced.
  // The producer marks a resume only under --vpi=read; a marker that another
  // mode retains, or one whose proof another pass broke, admits nothing.
  DenseSet<Operation *> resumeLoads, resumeSampledReads;
  unsigned staleResumes = stateLayout.directActivationReads
                              ? collectFusedObservedResumeReads(
                                    module, resumeLoads, resumeSampledReads)
                              : 0;
  // A resumed load reads in place only with a generated plan that owns the
  // planes it reads: without one, the checked load can read the canonical
  // image instead (talos_rt_v1_native_state_load_plane), which a guarded
  // store may have updated alone.
  std::optional<NativeStateLayout> activationLayout;
  if (enableDirectStaticState && generatedPlanOwnsPlanes &&
      !resumeLoads.empty())
    activationLayout = makeActivationReadLayout(stateLayout);
  // A resumed load of a fixed in-bounds range of a context projection whose
  // root the activation layout reads in place. A dynamic selection, or a
  // captured handle that names its root only in metadata, stays checked.
  DenseSet<Operation *> activationLoads;
  auto admitActivationLoad = [&](const analysis::HandleDataflowResult &handles,
                                 Operation *load, Value source) {
    if (!activationLayout || !resumeLoads.contains(load))
      return;
    auto fact = handles.facts.find(source);
    auto proof = handles.certificates.find(source);
    if (fact == handles.facts.end() || proof == handles.certificates.end() ||
        !fact->second.descriptor || fact->second.dynamic ||
        !proof->second.projected || !proof->second.inBounds ||
        proof->second.clipped)
      return;
    if (fact->second.resource != schedule::ComputeResourceKind::Storage &&
        fact->second.resource != schedule::ComputeResourceKind::Net)
      return;
    const auto &roots =
        fact->second.resource == schedule::ComputeResourceKind::Storage
            ? stateLayout.storage
            : stateLayout.nets;
    auto handle = roots.find(*fact->second.descriptor);
    talos_rt_stable_handle_v1 decoded{};
    if (handle != roots.end() &&
        talos_rt_stable_handle_decode(handle->second, &decoded) &&
        decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC && decoded.offset == 0 &&
        activationLayout->directHandles.contains(decoded.id))
      activationLoads.insert(load);
  };
  // Fixed static net handles, by descriptor, for the sampled reads of a
  // fused Observed resume.
  auto staticNetOffset = [&](uint64_t descriptor) -> std::optional<uint64_t> {
    auto handle = stateLayout.nets.find(descriptor);
    auto offset = stateLayout.netOffsets.find(descriptor);
    talos_rt_stable_handle_v1 decoded{};
    if (handle == stateLayout.nets.end() ||
        offset == stateLayout.netOffsets.end() ||
        !talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
      return std::nullopt;
    return offset->second;
  };
  DenseMap<Operation *, uint64_t> sampledOffsets;
  for (auto [index, function] : llvm::enumerate(proofFunctions)) {
    const auto &handles = handleProofs[index];
    const auto &provenance = handles.facts;
    // Freeze selector admission before rewriting handles. The producer can
    // omit its range/knownness/invalid-handle guard when every enclosing
    // selection is proved valid in a representable static storage root.
    function.walk([&](Operation *operation) {
      if (auto read = dyn_cast<sim::SimSampledReadOp>(operation)) {
        // A fixed, valid selection has an exact sampled bit range. A varying
        // CFG join and a possibly invalid index
        // still read through the evaluated handle (1800-2023 11.5, 16.5.1).
        auto fact = provenance.find(read.getSource());
        auto proof = handles.certificates.find(read.getSource());
        auto width = nativeStateWidth(read.getResult().getType());
        if (!dataLayout.isLittleEndian() || !width ||
            (*width > 4096 && !isWideAggregate(read.getResult().getType())) ||
            fact == provenance.end() || !fact->second.descriptor ||
            fact->second.dynamic || fact->second.width != *width ||
            proof == handles.certificates.end() || !proof->second.inBounds)
          return;
        std::optional<uint64_t> base;
        if (fact->second.resource == schedule::ComputeResourceKind::Storage &&
            proof->second.constantAddress) {
          auto offset =
              stateLayout.storageOffsets.find(*fact->second.descriptor);
          if (offset != stateLayout.storageOffsets.end())
            base = offset->second;
        } else if (fact->second.resource ==
                       schedule::ComputeResourceKind::Net &&
                   proof->second.projected && !proof->second.clipped &&
                   resumeSampledReads.contains(read)) {
          // The runtime samples a net through its static handle's canonical
          // bits, as it does a variable (Sampled.cpp resolveCanonicalRange),
          // so a fixed selection of a static net reads its snapshot in place.
          // A captured net names its descriptor in metadata alone; the spawn
          // can pass another net, which only the checked read follows.
          base = staticNetOffset(*fact->second.descriptor);
        }
        if (!base)
          return;
        uint64_t start = *base + fact->second.low;
        auto next =
            llvm::upper_bound(*sampledRanges, start,
                              [](uint64_t bit, const SampledRangeInfo &range) {
                                return bit < range.sourceBitOffset;
                              });
        if (next == sampledRanges->begin())
          return;
        const auto &range = *std::prev(next);
        uint64_t within = start - range.sourceBitOffset;
        if (within > range.bitWidth || *width > range.bitWidth - within ||
            range.snapshotByteOffset > (UINT64_MAX - within) / 8)
          return;
        uint64_t bit = range.snapshotByteOffset * 8 + within;
        sampledOffsets.try_emplace(read, bit);
        return;
      }
      if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
        return admitActivationLoad(handles, read, read.getNet());
      Value reference;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
        reference = load.getReference();
        admitActivationLoad(handles, load, reference);
      } else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
        reference = store.getReference();
      else
        return;
      auto fact = provenance.find(reference);
      auto proof = handles.certificates.find(reference);
      if (fact == provenance.end() || proof == handles.certificates.end() ||
          !fact->second.descriptor ||
          fact->second.resource != schedule::ComputeResourceKind::Storage)
        return;
      auto root = stateLayout.storage.find(*fact->second.descriptor);
      auto offset = stateLayout.storageOffsets.find(*fact->second.descriptor);
      if (proof->second.inBounds && proof->second.constantAddress &&
          !fact->second.dynamic && !proof->second.clipped &&
          offset != stateLayout.storageOffsets.end() &&
          (offset->second + fact->second.low) % 8 == 0)
        byteAddressableState.insert(reference);
      talos_rt_stable_handle_v1 decoded{};
      if (root != stateLayout.storage.end() &&
          talos_rt_stable_handle_decode(root->second, &decoded) &&
          decoded.kind == TALOS_RT_STABLE_HANDLE_STATIC) {
        auto isByteAddressable = [&](Value parent) {
          auto proof = handles.certificates.find(parent);
          return proof != handles.certificates.end() &&
                 proof->second.laneKnown && !proof->second.clipped &&
                 proof->second.low % 8 == 0 &&
                 (proof->second.constantAddress ||
                  proof->second.stride % 8 == 0);
        };
        auto unit =
            stateLayout.packedStorage->get(reference, isByteAddressable);
        // An ordinary byte-addressed scalar fills its LLVM memory unit.
        // Preserve runtime index guards, but do not read neighboring bytes
        // merely to store a complete element (Clang EmitStoreThroughLValue).
        auto width = nativeStateWidth(
            cast<sim::RefType>(reference.getType()).getElementType());
        if (!unit && width && *width % 8 == 0 && isByteAddressable(reference))
          unit = PackedAccessUnit{0, *width};
        stateAccesses.try_emplace(
            operation, NativeStateAccessInfo{decoded.id, proof->second.inBounds,
                                             proof->second.laneKnown &&
                                                 !proof->second.clipped,
                                             unit});
      }
    });
  }
  WalkResult stateDomainsComputed =
      sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
        if (design.getBody().empty()) {
          design.emitOpError("cannot analyze a design with no body");
          return WalkResult::interrupt();
        }
        bool hasGuardedCopies = false;
        uint64_t functionCount = 0;
        for (sim::SimFuncOp function :
             design.getBody().front().getOps<sim::SimFuncOp>()) {
          if (function.isExternal())
            continue;
          ++functionCount;
          hasGuardedCopies |=
              ::talos::schedule::has<inductiveTwoStateAttr>(function);
        }
        // Whole-design state-domain propagation is an optional
        // code-size/runtime optimization. On very large library-heavy O3
        // inputs, retain exact four-state lowering instead of spending an
        // unbounded cold-compile budget proving local unknown planes dead.
        // Guarded native variants still require their proof and are never
        // skipped.
        if (!hasGuardedCopies && functionCount > *stateDomainFunctionLimit)
          return WalkResult::advance();
        FailureOr<StateDomainAnalysis> stateDomains =
            StateDomainAnalysis::computeGuarded(design);
        if (failed(stateDomains))
          return WalkResult::interrupt();
        for (sim::SimFuncOp function :
             design.getBody().front().getOps<sim::SimFuncOp>()) {
          if (function.isExternal())
            continue;
          bool guardedTwoState =
              ::talos::schedule::has<inductiveTwoStateAttr>(function);
          auto isTwoState = [&](Value value) {
            return experimentalTwoState || stateDomains->isTwoState(value);
          };
          const auto &handles = handleProofs[proofIndices.lookup(function)];
          const auto &provenance = handles.facts;
          auto isValidSelection = [&](Value handle) {
            auto root = provenance.find(handle);
            auto proof = handles.certificates.find(handle);
            return root != provenance.end() && root->second.descriptor &&
                   (!root->second.dynamic ||
                    (proof != handles.certificates.end() &&
                     proof->second.inBounds && !proof->second.clipped));
          };
          // Without a listed root a copy has nothing known to read (see
          // GuardedCover). Check that against the list itself, apart from the
          // solve that decides: a wrong fact must not become a wrong value.
          if (guardedTwoState && !experimentalTwoState &&
              failed(verifyGuardedReads(function, handles, *stateDomains)))
            return WalkResult::interrupt();
          for (Block &block : function.getBody()) {
            for (BlockArgument argument : block.getArguments())
              if (isa<sim::LogicType>(argument.getType()) &&
                  isTwoState(argument))
                nativeTwoStateValues.insert(argument);
            for (Operation &operation : block) {
              for (Value result : operation.getResults())
                // Preponed snapshots retain the source's four-state domain, and
                // a history value has an IEEE default of X before its ring
                // contains enough enabled clock ticks, even when live
                // Active-region state is inductively two-state.
                if (isa<sim::LogicType>(result.getType()) &&
                    !isa<sim::SimSampledReadOp, sim::SimSampledHistoryOp,
                         sim::SimClockedSampleReadOp>(operation) &&
                    isTwoState(result))
                  nativeTwoStateValues.insert(result);
              if (!guardedTwoState)
                continue;
              if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
                if (stateDomains->isCoveredAccess(load) &&
                    stateDomains->isTwoState(load.getResult()) &&
                    isValidSelection(load.getReference()))
                  schedule::set<inductiveTwoStateAccessAttr>(
                      &operation, UnitAttr::get(context));
                continue;
              }
              if (auto read = dyn_cast<sim::SimNetReadOp>(operation)) {
                if (stateDomains->isCoveredAccess(read) &&
                    stateDomains->isTwoState(read.getResult()) &&
                    isValidSelection(read.getNet()))
                  schedule::set<inductiveTwoStateAccessAttr>(
                      &operation, UnitAttr::get(context));
                continue;
              }
              Value destination;
              Value stored;
              if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
                destination = store.getReference();
                stored = store.getValue();
              } else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
                destination = nba.getDestination();
                stored = nba.getValue();
              } else if (auto drive =
                             dyn_cast<sim::SimDriverDriveOp>(operation)) {
                // IEEE 1800-2023 6.3.1, 6.6.1: a known drive preserves a
                // certified single-driver net's knownness. The lowering also
                // checks isolation before omitting the net's unknown-plane
                // work.
                destination = drive.getDriver();
                stored = drive.getValue();
              } else if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(
                             operation)) {
                destination = drive.getDriver();
                stored = drive.getValue();
              }
              if (!destination || !stateDomains->isTwoState(stored) ||
                  !isValidSelection(destination))
                continue;
              // A store that omits the unknown plane needs a destination that
              // holds no X/Z. An NBA stages its value apart from what the
              // destination holds, and its commit tests that destination.
              if (!isa<sim::SimNBAEnqueueOp>(operation) &&
                  !stateDomains->isCoveredAccess(&operation))
                continue;
              schedule::set<inductiveTwoStateAccessAttr>(
                  &operation, UnitAttr::get(context));
            }
          }
        }
        return WalkResult::advance();
      });
  if (stateDomainsComputed.wasInterrupted())
    return failure();
  markTiming("state-domain analysis");
  for (Value value : nativeTwoStateValues) {
    auto result = dyn_cast<OpResult>(value);
    if (!result || result.getOwner()->getNumResults() != 1)
      continue;
    nativeTwoStateOperations.insert(result.getOwner());
  }
  // State-domain analysis needs to see the original load and store. Once its
  // facts have been attached, keep dynamic whole-vector copies byte-backed:
  // representing their payload as one giant LLVM integer makes SelectionDAG
  // scheduling superlinear.
  fuseWideDynamicRefCopies(module, nativeTwoStateOperations, stateAccesses);

  // Record the net driven by each operation before dialect conversion starts
  // rewriting function signatures and their block arguments.  Conversion
  // patterns should inspect stable operation metadata instead of chasing the
  // source SSA graph while it is being replaced.
  annotateStaticDriverNets(module, stateLayout);

  // Managed string lowering materializes one private byte global per literal
  // or scan prefix. Assign their names once in deterministic IR order. The
  // old patterns searched suffixes from zero for every operation, turning a
  // large library's literal inventory into quadratic symbol-table traffic.
  llvm::StringMap<StringAttr> assocReadSites;
  uint64_t assocReadOrdinal = 0;
  uint32_t nextSyntheticRead = UINT32_MAX;
  uint64_t stringOrdinal = 0;
  uint64_t sdfTableOrdinal = 0;
  uint64_t scanPrefixOrdinal = 0;
  uint64_t fileScanPrefixOrdinal = 0;
  llvm::StringSet<> reservedSymbols;
  llvm::StringMap<Operation *> existingSymbols;
  for (Operation &operation : *module.getBody())
    if (StringAttr symbol = SymbolTable::getSymbolName(&operation)) {
      reservedSymbols.insert(symbol.getValue());
      existingSymbols.try_emplace(symbol.getValue(), &operation);
    }
  auto allocateGlobalName = [&](StringRef base, uint64_t &ordinal) {
    std::string name;
    do {
      name = (base + Twine(ordinal++)).str();
    } while (!reservedSymbols.insert(name).second);
    return StringAttr::get(context, name);
  };
  struct ByteGlobal {
    Location location;
    std::string name;
    std::string bytes;
    unsigned alignment;
  };
  SmallVector<ByteGlobal> byteGlobals;
  llvm::StringMap<unsigned> byteGlobalIndices;
  SmallVector<Operation *> privateQueueOperations;
  DenseMap<Operation *, IntegerAttr> observerIds;
  DenseMap<Operation *, IntegerAttr> covergroupSchemaTypes;
  SymbolTableCollection sourceSymbols;
  bool needsDynamicFileScan = false;
  bool needsDynamicStringScan = false;
  bool needsDynamicScanValidation = false;
  bool needsContainerBitstreamABI = false;
  bool needsAggregateBitstreamABI = false;
  bool needsAggregateBitstreamImportABI = false;
  bool needsRecursiveBitstreamABI = false;
  bool needsClassBitstreamABI = false;
  sim::SimDesignOp classBitstreamDesign;
  auto reserveByteGlobal = [&](Location location, StringRef name,
                               StringRef bytes,
                               unsigned alignment = 1) -> LogicalResult {
    auto [entry, inserted] =
        byteGlobalIndices.try_emplace(name, byteGlobals.size());
    if (inserted) {
      byteGlobals.push_back({location, name.str(), bytes.str(), alignment});
      return success();
    }
    if (byteGlobals[entry->second].bytes != bytes)
      return emitError(location)
             << "native byte global @" << name << " has conflicting payloads";
    return success();
  };
  auto reserveTrace = [&](Location location, StringRef prefix, uint64_t typeID,
                          ArrayRef<int64_t> offsets,
                          ArrayRef<int32_t> kinds) -> LogicalResult {
    if (offsets.empty())
      return success();
    std::string name = (prefix + Twine(typeID)).str();
    return reserveByteGlobal(location, name,
                             makeElementTraceBytes(offsets, kinds));
  };
  WalkResult globalInventory = module.walk([&](Operation *operation) {
    auto reserve = [&](StringRef name, StringRef bytes) {
      if (failed(reserveByteGlobal(operation->getLoc(), name, bytes)))
        return WalkResult::interrupt();
      return WalkResult::advance();
    };
    if (isa<sim::SimContainerSizeOp, sim::SimContainerReadOp,
            sim::SimQueuePushBackOp, sim::SimQueuePopOp>(operation) &&
        native::has<native::PrivateQueue>(operation))
      privateQueueOperations.push_back(operation);
    needsDynamicFileScan |= isa<sim::SimFileScanDynamicOp>(operation);
    needsDynamicStringScan |= isa<sim::SimStringScanDynamicOp>(operation);
    needsDynamicScanValidation |= isa<sim::SimScanDynamicValidateOp>(operation);
    // A conversion rollback can restore another function's symbol
    // properties. Record the IDs while every symbol is stable.
    if (auto observer = dyn_cast<sim::SimObserverBindOp>(operation)) {
      auto evaluator = sourceSymbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
          observer, observer.getEvaluatorAttr());
      if (!evaluator || !evaluator.getCodeUnitIdAttr()) {
        observer.emitOpError(
            "observer evaluator is missing its stable code-unit ID");
        return WalkResult::interrupt();
      }
      observerIds.try_emplace(observer, evaluator.getCodeUnitIdAttr());
      return WalkResult::advance();
    }
    auto covergroup = TypeSwitch<Operation *, FlatSymbolRefAttr>(operation)
                          .Case<sim::SimCovergroupPrepareOp,
                                sim::SimCovergroupCreateOp,
                                sim::SimCovergroupTypeQueryOp>(
                              [](auto op) { return op.getDeclarationAttr(); })
                          .Default([](Operation *) {
                            return FlatSymbolRefAttr();
                          });
    if (covergroup) {
      auto declaration =
          sourceSymbols.lookupNearestSymbolFrom<sim::SimCovergroupDeclOp>(
              operation, covergroup);
      if (!declaration) {
        operation->emitOpError("missing covergroup declaration");
        return WalkResult::interrupt();
      }
      covergroupSchemaTypes.try_emplace(operation,
                                        declaration.getSchemaTypeAttr());
      return WalkResult::advance();
    }
    if (auto sdf = dyn_cast<sim::SimSDFAnnotateOp>(operation)) {
      auto data =
          sim::encodeSDFAnnotationTable(sdf, stateLayout.storageOffsets);
      if (failed(data))
        return WalkResult::interrupt();
      StringAttr name =
          allocateGlobalName("__talos_sdf_paths.", sdfTableOrdinal);
      native::set<native::SdfTableGlobal>(operation, name);
      auto size = IntegerAttr::get(IntegerType::get(context, 64), data->size());
      native::set<native::SdfTableBytes>(operation, size);
      return reserve(name.getValue(), *data);
    }
    if (auto literal = dyn_cast<sim::SimStringLiteralOp>(operation)) {
      if (literal.getValue().empty())
        return WalkResult::advance();
      StringAttr name =
          allocateGlobalName("__talos_string_literal.", stringOrdinal);
      native::set<native::StringGlobal>(operation, name);
      return reserve(name.getValue(), literal.getValue());
    }
    if (auto scan = dyn_cast<sim::SimStringScanFieldOp>(operation)) {
      if (scan.getPrefix().empty())
        return WalkResult::advance();
      StringAttr name =
          allocateGlobalName("__talos_scan_prefix.", scanPrefixOrdinal);
      native::set<native::ScanPrefixGlobal>(operation, name);
      return reserve(name.getValue(), scan.getPrefix());
    }
    if (isa<sim::SimStringScanRawOp, sim::SimStringSkipRawOp>(operation)) {
      StringRef prefix =
          operation->getAttrOfType<StringAttr>("prefix").getValue();
      if (prefix.empty())
        return WalkResult::advance();
      StringAttr name =
          allocateGlobalName("__talos_scan_prefix.", scanPrefixOrdinal);
      native::set<native::ScanPrefixGlobal>(operation, name);
      return reserve(name.getValue(), prefix);
    }
    if (auto scan = dyn_cast<sim::SimFileScanFieldOp>(operation)) {
      if (scan.getPrefix().empty())
        return WalkResult::advance();
      StringAttr name = allocateGlobalName("__talos_file_scan_prefix.",
                                           fileScanPrefixOrdinal);
      native::set<native::FileScanPrefixGlobal>(operation, name);
      return reserve(name.getValue(), scan.getPrefix());
    }
    if (isa<sim::SimFileScanRawOp, sim::SimFileSkipRawOp>(operation)) {
      StringRef prefix =
          operation->getAttrOfType<StringAttr>("prefix").getValue();
      if (prefix.empty())
        return WalkResult::advance();
      StringAttr name = allocateGlobalName("__talos_file_scan_prefix.",
                                           fileScanPrefixOrdinal);
      native::set<native::FileScanPrefixGlobal>(operation, name);
      return reserve(name.getValue(), prefix);
    }
    if (isa<sim::SimAggregateCreateEventsOp, sim::SimAggregateCreateStringsOp>(
            operation) &&
        isWideAggregate(operation->getResult(0).getType())) {
      SmallVector<uint64_t> words = getAggregateMemberTable(operation);
      if (words.empty())
        return WalkResult::advance();
      std::string bytes = encodeUnsignedPlan(words);
      std::string name = "__talos_aggregate_members_" +
                         llvm::utohexstr(llvm::hash_value(bytes));
      native::set<native::AggregateMemberTable>(operation,
                                                StringAttr::get(context, name));
      if (failed(reserveByteGlobal(operation->getLoc(), name, bytes,
                                   alignof(uint64_t))))
        return WalkResult::interrupt();
      return WalkResult::advance();
    }
    if (auto create = dyn_cast<sim::SimContainerCreateOp>(operation)) {
      if (failed(reserveTrace(create.getLoc(), "__talos_element_trace_",
                              create.getTypeId(), create.getTraceOffsets(),
                              create.getTraceKinds())))
        return WalkResult::interrupt();
      Type element = sim::getContainerElement(create.getResult().getType());
      std::optional<SmallVector<uint64_t>> plan =
          sim::getFixedArrayPatternPlan(element);
      if (!plan) {
        create.emitOpError("container pattern has no stable layout");
        return WalkResult::interrupt();
      }
      if (!plan->empty()) {
        std::string name = getElementPatternGlobalName(create.getTypeId());
        native::set<native::ContainerPatternPlanGlobal>(
            operation, StringAttr::get(context, name));
        std::string bytes = encodeUnsignedPlan(*plan);
        native::set<native::ContainerPatternPlanSize>(
            operation,
            IntegerAttr::get(IntegerType::get(context, 64), bytes.size()));
        if (failed(reserveByteGlobal(create.getLoc(), name, bytes)))
          return WalkResult::interrupt();
      }
      return WalkResult::advance();
    }
    if (isa<sim::SimContainerExportBitstreamOp>(operation)) {
      needsContainerBitstreamABI = true;
      return WalkResult::advance();
    }
    if (auto bitstream =
            dyn_cast<sim::SimAggregateExportBitstreamOp>(operation)) {
      std::string bytes = encodeBitstreamPlan(bitstream.getPlan());
      std::string name = "__talos_aggregate_bitstream_plan_" +
                         llvm::utohexstr(llvm::hash_value(bytes));
      native::set<native::AggregateBitstreamPlanGlobal>(
          operation, StringAttr::get(context, name));
      needsAggregateBitstreamABI = true;
      return reserve(name, bytes);
    }
    if (auto bitstream =
            dyn_cast<sim::SimAggregateImportBitstreamOp>(operation)) {
      std::string bytes = encodeBitstreamPlan(bitstream.getPlan());
      std::string name = "__talos_aggregate_bitstream_plan_" +
                         llvm::utohexstr(llvm::hash_value(bytes));
      native::set<native::AggregateBitstreamPlanGlobal>(
          operation, StringAttr::get(context, name));
      needsAggregateBitstreamImportABI = true;
      return reserve(name, bytes);
    }
    if (auto bitstream =
            dyn_cast<sim::SimRecursiveExportBitstreamOp>(operation)) {
      uint64_t identity = static_cast<uint64_t>(bitstream.getPlan()[0]);
      if (static_cast<uint32_t>(identity) ==
              TALOS_RT_RECURSIVE_BITSTREAM_PLAN_MAGIC &&
          static_cast<uint32_t>(identity >> 32) ==
              TALOS_RT_RECURSIVE_BITSTREAM_PLAN_OBJECT_VERSION) {
        needsClassBitstreamABI = true;
        classBitstreamDesign = bitstream->getParentOfType<sim::SimDesignOp>();
        return WalkResult::advance();
      }
      std::string bytes = encodeBitstreamPlan(bitstream.getPlan());
      std::string name = "__talos_recursive_bitstream_plan_" +
                         llvm::utohexstr(llvm::hash_value(bytes));
      native::set<native::AggregateBitstreamPlanGlobal>(
          operation, StringAttr::get(context, name));
      needsRecursiveBitstreamABI = true;
      return reserve(name, bytes);
    }
    if (auto path =
            dyn_cast<sim::SimReferencePathAggregateElementOp>(operation)) {
      if (failed(reserveTrace(path.getLoc(), "__talos_element_trace_",
                              path.getTypeId(), path.getTraceOffsets(),
                              path.getTraceKinds())))
        return WalkResult::interrupt();
      return WalkResult::advance();
    }
    if (auto path =
            dyn_cast<sim::SimReferencePathAggregateSliceOp>(operation)) {
      if (failed(reserveTrace(path.getLoc(), "__talos_element_trace_",
                              path.getTypeId(), path.getTraceOffsets(),
                              path.getTraceKinds())))
        return WalkResult::interrupt();
      return WalkResult::advance();
    }
    if (auto create = dyn_cast<sim::SimMailboxCreateOp>(operation)) {
      if (failed(reserveTrace(create.getLoc(), "__talos_mailbox_element_trace_",
                              create.getTypeId(), create.getTraceOffsets(),
                              create.getTraceKinds())))
        return WalkResult::interrupt();
      return WalkResult::advance();
    }
    if (auto key = dyn_cast<sim::SimArrayUniqueKeyOp>(operation)) {
      Type type = key.getInput().getType();
      auto descriptor = sim::getElementDescriptor(type);
      auto plan = sim::getArrayUniqueKeyPlan(type);
      if (!descriptor || !plan) {
        key.emitOpError("input has no locator key storage layout");
        return WalkResult::interrupt();
      }
      return reserve(getArrayUniqueKeyPlanGlobalName(descriptor->typeID),
                     encodeUnsignedPlan(*plan));
    }
    if (auto clone = dyn_cast<sim::SimContainerCloneOp>(operation);
        clone && clone.getCurrent()) {
      Type element = sim::getContainerElement(clone.getInput().getType());
      if (element && !isa<FloatType>(element) && containsRealLeaf(element)) {
        auto descriptor = sim::getElementDescriptor(element);
        auto plan = sim::getArrayUniqueKeyPlan(element);
        if (descriptor && plan)
          return reserve(getArrayUniqueKeyPlanGlobalName(descriptor->typeID),
                         encodeUnsignedPlan(*plan));
      }
    }
    if (isa<sim::SimAssocReadOp, sim::SimAssocTryReadOp>(operation) &&
        !isQuietAssocRead(operation)) {
      if (!sim::has<sim::metadata::AssocReadSite>(operation))
        sim::set<sim::metadata::AssocReadSite>(
            operation, Builder(context).getI32IntegerAttr(nextSyntheticRead--));
      std::string site = getAssocReadSite(operation->getLoc());
      auto [entry, inserted] = assocReadSites.try_emplace(site);
      if (inserted)
        entry->second =
            allocateGlobalName("__talos_assoc_read.", assocReadOrdinal);
      native::set<native::StringGlobal>(operation, entry->second);
      return reserve(entry->second.getValue(), site);
    }
    if (auto create = dyn_cast<sim::SimAssocCreateOp>(operation)) {
      if (failed(reserveTrace(create.getLoc(), "__talos_element_trace_",
                              create.getTypeId(), create.getTraceOffsets(),
                              create.getTraceKinds())))
        return WalkResult::interrupt();
      auto reservePattern = [&](Type element,
                                uint64_t typeID) -> LogicalResult {
        std::optional<SmallVector<uint64_t>> plan =
            sim::getFixedArrayPatternPlan(element);
        if (!plan)
          return create.emitOpError("container pattern has no stable layout");
        return plan->empty()
                   ? success()
                   : reserveByteGlobal(create.getLoc(),
                                       getElementPatternGlobalName(typeID),
                                       encodeUnsignedPlan(*plan));
      };
      if (failed(reservePattern(create.getResult().getType().getElementType(),
                                create.getTypeId())))
        return WalkResult::interrupt();
      if (create.getKeyKind() != sim::AssocKeyKind::Element)
        return WalkResult::advance();
      // An element key also needs its own descriptor trace and its equality
      // plan, both shared by every array keyed by that type.
      Type key = create.getResult().getType().getKeyType();
      std::optional<sim::ElementDescriptor> descriptor =
          sim::getElementDescriptor(key);
      std::optional<SmallVector<uint64_t>> plan = sim::getAssocKeyPlan(key);
      if (!descriptor || !plan) {
        create.emitOpError("element key has no runtime layout");
        return WalkResult::interrupt();
      }
      if (failed(reserveTrace(create.getLoc(), "__talos_element_trace_",
                              descriptor->typeID, descriptor->traceOffsets,
                              descriptor->traceKinds)) ||
          failed(reservePattern(key, descriptor->typeID)))
        return WalkResult::interrupt();
      return reserve(getAssocKeyPlanGlobalName(descriptor->typeID),
                     encodeUnsignedPlan(*plan));
    }
    StringRef program;
    if (auto solve = dyn_cast<sim::SimRandomSolveOp>(operation))
      program = solve.getProgram();
    else if (auto solve = dyn_cast<sim::SimRandomSolveWideOp>(operation))
      program = solve.getProgram();
    else if (auto stage = dyn_cast<sim::SimRandomFunctionStageOp>(operation))
      program = stage.getProgram();
    else if (auto cyclic = dyn_cast<sim::SimRandomCycleSampleOp>(operation))
      program = cyclic.getProgram();
    if (!program.empty()) {
      std::string name = "__talos_random_program_" +
                         llvm::utohexstr(llvm::hash_value(program));
      return reserve(name, program);
    }
    if (auto call = dyn_cast<sim::SimDPICallOp>(operation)) {
      if (call.getSourceFile().empty())
        return WalkResult::advance();
      uint64_t hash = TALOS_STABLE_HASH_OFFSET_BASIS;
      for (unsigned char byte : call.getSourceFile().bytes())
        hash = appendStableHash(hash, byte, 1);
      std::string name =
          (Twine("__talos_dpi_source_") + Twine(call.getImportId()) + "_" +
           Twine(call.getSourceLine()) + "_" + Twine(call.getSourceColumn()) +
           "_" + Twine(hash))
              .str();
      return reserve(name, call.getSourceFile());
    }
    return WalkResult::advance();
  });
  if (globalInventory.wasInterrupted())
    return failure();
  if (needsClassBitstreamABI &&
      !runtime::has<runtime::ClassBitstreamBlob>(module) &&
      (!classBitstreamDesign || failed(analysis::materializeClassBitstreamPlan(
                                    classBitstreamDesign, dataLayout))))
    return failure();
  if (needsClassBitstreamABI)
    needsClassBitstreamABI = runtime::has<runtime::ClassBitstreamBlob>(module);
  for (const ByteGlobal &global : byteGlobals) {
    auto existingIt = existingSymbols.find(global.name);
    if (existingIt != existingSymbols.end()) {
      auto existing = dyn_cast<LLVM::GlobalOp>(existingIt->second);
      if (!existing)
        return emitError(global.location)
               << "native byte global @" << global.name
               << " conflicts with a pre-existing symbol";
      Type expectedType = LLVM::LLVMArrayType::get(IntegerType::get(context, 8),
                                                   global.bytes.size());
      auto value = existing->getAttrOfType<StringAttr>("value");
      if (existing.getGlobalType() != expectedType || !existing.getConstant() ||
          existing.getLinkage() != LLVM::Linkage::Internal ||
          existing.getAlignment().value_or(0) != global.alignment || !value ||
          value.getValue() != global.bytes)
        return emitError(global.location)
               << "native byte global @" << global.name
               << " conflicts with a pre-existing symbol";
    } else {
      LLVM::GlobalOp created = makeByteArrayGlobal(module, global.location,
                                                   global.name, global.bytes);
      created.setAlignment(global.alignment);
      existingSymbols.try_emplace(global.name, created.getOperation());
    }
  }
  auto declareRuntimeABI = [&](Location location,
                               NativeRuntimeEntry entry) -> LogicalResult {
    StringRef name = getNativeRuntimeSymbol(entry);
    auto expected = getNativeRuntimeFunctionType(context, entry);
    auto existingIt = existingSymbols.find(name);
    if (existingIt != existingSymbols.end()) {
      auto function = dyn_cast<LLVM::LLVMFuncOp>(existingIt->second);
      if (!function || function.getFunctionType() != expected ||
          !function.isExternal() ||
          function.getLinkage() != LLVM::Linkage::External ||
          function.getCConv() != LLVM::cconv::CConv::C)
        return emitError(location) << "native runtime ABI symbol @" << name
                                   << " conflicts with a pre-existing symbol";
      return success();
    }
    LLVM::LLVMFuncOp function = declareNativeRuntime(module, entry);
    existingSymbols.try_emplace(name, function.getOperation());
    return success();
  };
  if (needsContainerBitstreamABI &&
      failed(declareRuntimeABI(module.getLoc(),
                               NativeRuntimeEntry::ContainerExportBitstream)))
    return failure();
  if (needsAggregateBitstreamABI &&
      failed(declareRuntimeABI(module.getLoc(),
                               NativeRuntimeEntry::AggregateExportBitstream)))
    return failure();
  if (needsAggregateBitstreamImportABI &&
      failed(declareRuntimeABI(module.getLoc(),
                               NativeRuntimeEntry::AggregateImportBitstream)))
    return failure();
  if (needsRecursiveBitstreamABI &&
      failed(declareRuntimeABI(module.getLoc(),
                               NativeRuntimeEntry::RecursiveExportBitstream)))
    return failure();
  if (needsClassBitstreamABI &&
      failed(declareRuntimeABI(module.getLoc(),
                               NativeRuntimeEntry::V2RecursiveExportBitstream)))
    return failure();
  if (needsClassBitstreamABI) {
    runtime::setFeatures(module, runtime::Features::ClassBitstream,
                         /*required=*/true);
  }
  if ((needsDynamicFileScan &&
       failed(declareRuntimeABI(module.getLoc(),
                                NativeRuntimeEntry::FileScanDynamic))) ||
      (needsDynamicStringScan &&
       failed(declareRuntimeABI(module.getLoc(),
                                NativeRuntimeEntry::StringScanDynamic))) ||
      (needsDynamicScanValidation &&
       failed(declareRuntimeABI(module.getLoc(),
                                NativeRuntimeEntry::ScanDynamicValidate))))
    return failure();
  markTiming("byte-global inventory and materialization");

  auto configurePackedConverter = [&](SimulationToStandardTypeConverter &c) {
    addSimulationPackedAggregateTypeConversions(c);
    c.addConversion(
        [](sim::UnpackedArrayType type, SmallVectorImpl<Type> &results) {
          return convertNativeAggregateType(type, results);
        });
    c.addConversion(
        [](sim::UnpackedStructType type, SmallVectorImpl<Type> &results) {
          return convertNativeAggregateType(type, results);
        });
    c.addConversion(
        [](sim::UnpackedUnionType type, SmallVectorImpl<Type> &results) {
          return convertNativeAggregateType(type, results);
        });
    addSimulationToRuntimeTypeConversions(c);
    c.addConversion([context](Type type) -> std::optional<Type> {
      if (sim::isSimulationHandleType(type) || sim::isManagedHandleType(type))
        return IntegerType::get(context, sim::simulationHandleBitWidth);
      return std::nullopt;
    });
    c.addConversion([context](sim::ArgumentRefType) -> Type {
      return IntegerType::get(context, 192);
    });
    c.addConversion(
        [context](sim::ManagedRefType, SmallVectorImpl<Type> &results) {
          results.push_back(IntegerType::get(context, 64));
          results.push_back(IntegerType::get(context, 64));
          return success();
        });
  };
  SimulationToStandardTypeConverter packedConverter;
  configurePackedConverter(packedConverter);
  // Publish queue helpers in first-use IR order before worker conversion.
  // Workers share the resulting callee table and never insert symbols.
  const auto privateQueueAccesses = materializePrivateQueueAccesses(
      module, packedConverter, privateQueueOperations);
  if (failed(privateQueueAccesses))
    return failure();
  llvm::DataLayout localDataLayout(dataLayout.getStringRepresentation());
  llvm::LLVMContext llvmContext;
  WalkResult virtualTaskABI =
      module.walk([&](sim::SimClassVirtualTaskCallOp call) {
        SmallVector<int64_t> sizes;
        SmallVector<int64_t> roots;
        SmallVector<int64_t> references;
        unsigned physicalIndex = 0;
        for (Value argument : call.getArguments()) {
          FailureOr<analysis::SimulationStorageProperties> storage =
              analysis::getSimulationStorageProperties(
                  argument.getType(), localDataLayout, llvmContext);
          if (failed(storage)) {
            call.emitOpError("argument has no canonical native ABI");
            return WalkResult::interrupt();
          }
          unsigned planes =
              analysis::getSimulationPhysicalStorageCount(*storage);
          for (const sim::ManagedHandleSlot &root : storage->managedRootSlots) {
            roots.push_back(physicalIndex);
            roots.push_back(root.bitOffset);
            roots.push_back(root.kindMask);
            roots.push_back(root.conditional ? 1 : 0);
          }
          for (unsigned plane = 0; plane != planes; ++plane)
            sizes.push_back(storage->size);
          if (isa<sim::RefType>(argument.getType()))
            references.push_back(physicalIndex);
          physicalIndex += planes;
        }
        native::set<native::MethodArgumentSizes>(
            call, DenseI64ArrayAttr::get(context, sizes));
        native::set<native::MethodArgumentRoots>(
            call, DenseI64ArrayAttr::get(context, roots));
        native::set<native::TransferredReferences>(
            call, DenseI64ArrayAttr::get(context, references));
        return WalkResult::advance();
      });
  if (virtualTaskABI.wasInterrupted())
    return failure();
  ReferenceArgumentMap referenceArguments;
  WalkResult lifetimeInputs = sim::forEachDesignOp(module, [&](sim::SimFuncOp
                                                                   function) {
    if (function.getBody().empty())
      return WalkResult::skip();
    // Observer captures are borrowed from the persistent computed-wait
    // record. Unlike an ordinary direct call, invoking an observer does not
    // transfer one retained reference per argument, so its return must not
    // consume captured automatic state. The waiting activation owns that
    // state across suspension and releases it on resumption or
    // cancellation.
    if (function.getEntryKind() == sim::EntryKind::Observer ||
        ::talos::schedule::has<::talos::schedule::Field::EvalBorrowedCaptures>(
            function))
      return WalkResult::skip();
    unsigned physical = 0;
    for (BlockArgument argument : function.getBody().front().getArguments()) {
      SmallVector<Type> converted;
      if (failed(packedConverter.convertType(argument.getType(), converted)))
        return WalkResult::interrupt();
      if (isa<sim::RefType>(argument.getType())) {
        if (converted.size() != 1)
          return WalkResult::interrupt();
        referenceArguments[function.getOperation()].push_back(physical);
      }
      physical += converted.size();
    }
    SmallVector<int64_t> referenceIndices;
    for (unsigned index : referenceArguments[function.getOperation()])
      referenceIndices.push_back(index);
    native::set<native::TransferredReferences>(
        function, DenseI64ArrayAttr::get(context, referenceIndices));
    return WalkResult::skip();
  });
  if (lifetimeInputs.wasInterrupted())
    return failure();
  markTiming("managed lifetime inventory");
  NativeStateLayout cleanEvalLayout = makeCleanEvalStateLayout(stateLayout);
  // Candidates are the loads and sampled reads of the resumed blocks; the
  // admitted ones read in place and from the Preponed snapshot in place.
  NativeActivationReads activationReads;
  if (native::has<native::DebugTiming>(module) &&
      (staleResumes || !resumeLoads.empty() || !resumeSampledReads.empty()))
    llvm::errs() << "talos fused Observed resume: loads=" << resumeLoads.size()
                 << " in_place=" << activationLoads.size()
                 << " sampled=" << resumeSampledReads.size() << " in_snapshot="
                 << llvm::count_if(resumeSampledReads,
                                   [&](Operation *read) {
                                     return sampledOffsets.contains(read);
                                   })
                 << " stale_markers=" << staleResumes << '\n';
  if (!activationLoads.empty()) {
    activationReads.operations = std::move(activationLoads);
    activationReads.layout = &*activationLayout;
  }
  auto classLowering = collectNativeClassLowering(module);
  if (failed(classLowering))
    return failure();
  DenseSet<uint64_t> combinationalCodeUnits;
  module.walk([&](sim::SimCodeUnitDeclOp declaration) {
    sim::EntryKind kind = declaration.getCodeUnitKind();
    if (kind == sim::EntryKind::AlwaysComb ||
        kind == sim::EntryKind::AlwaysLatch)
      combinationalCodeUnits.insert(declaration.getId());
  });
  auto holdConditions = staticNBAPlan ? collectNativeNBAHoldConditions(module)
                                      : NativeNBAHoldConditions{};
  // Single-wait processes with no calls, spawns, or tasks run every procedural
  // path write at the exact scheduler time and epoch of their wake, so the
  // runtime defaults directly to `(schedulerTime, activationEpoch)` without a
  // separate mark_activation call (IEEE 1800-2023 30.4.3, 30.5.3).
  DenseSet<Operation *> redundantProceduralPathMarks;
  module.walk([&](sim::SimFuncOp fn) {
    if (fn.getBody().empty())
      return;
    sim::EntryKind kind = fn.getEntryKind();
    if (kind != sim::EntryKind::Always && kind != sim::EntryKind::AlwaysFF &&
        kind != sim::EntryKind::AlwaysComb &&
        kind != sim::EntryKind::AlwaysLatch &&
        kind != sim::EntryKind::Continuous && kind != sim::EntryKind::Initial)
      return;
    SmallVector<sim::SimProceduralPathMarkActivationOp, 2> marks;
    unsigned suspendCount = 0;
    Block *singleSuspendDest = nullptr;
    bool hasCallOrSpawn = false;
    fn.walk([&](Operation *op) {
      if (auto mark = dyn_cast<sim::SimProceduralPathMarkActivationOp>(op)) {
        marks.push_back(mark);
        return WalkResult::advance();
      }
      if (isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimSpawnOp,
              sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
              sim::SimClassVirtualTaskCallOp, sim::SimDPICallOp>(op)) {
        hasCallOrSpawn = true;
        return WalkResult::interrupt();
      }
      if (op->getName().getStringRef().starts_with("simulation.suspend.")) {
        ++suspendCount;
        singleSuspendDest =
            op->getNumSuccessors() == 1 ? op->getSuccessor(0) : nullptr;
      }
      return WalkResult::advance();
    });
    if (marks.empty() || hasCallOrSpawn || suspendCount > 1)
      return;
    bool combinational = kind == sim::EntryKind::AlwaysComb ||
                         kind == sim::EntryKind::AlwaysLatch ||
                         kind == sim::EntryKind::Continuous;
    for (sim::SimProceduralPathMarkActivationOp mark : marks)
      if (suspendCount == 0 || combinational ||
          mark->getBlock() == singleSuspendDest)
        redundantProceduralPathMarks.insert(mark);
  });
  auto populatePackedPatterns = [&](SimulationToStandardTypeConverter &c,
                                    RewritePatternSet &patterns,
                                    SmallVectorImpl<Value> &zeroUnknownPlanes,
                                    bool cleanEval = false,
                                    const LocalStorageLowering *locals =
                                        nullptr) {
    const NativeStateLayout &selectedLayout =
        cleanEval ? cleanEvalLayout : stateLayout;
    populateSimulationToStandardPatterns(c, patterns, nativeTwoStateOperations);
    populateSimulationPackedAggregateViewPatterns(c, patterns);
    populateSimulationToRuntimePatterns(c, patterns);
    populateFunctionTypeConversionPatterns(patterns, c, nativeTwoStateValues,
                                           &zeroUnknownPlanes);
    populateAggregateToLLVMConversionPatterns(patterns, c,
                                              experimentalTwoState);
    populateControlToLLVMConversionPatterns(patterns, c);
    populateEventToLLVMConversionPatterns(patterns, c);
    populateSuspensionTypeConversionPatterns(patterns, c, observerIds);
    populateReferenceLifetimeToLLVMConversionPatterns(patterns, c);
    if (locals) {
      populateLocalStorageConversionPatterns(patterns, c, *locals);
      populateWideAggregateConversionPatterns(patterns, c, *locals);
    }
    populateNativeHandleConversionPatterns(
        patterns, c, stateLayout.storage, stateLayout.nets, stateLayout.drivers,
        locals, &inBoundsSelections);
    populateSchedulerToLLVMConversionPatterns(patterns, c);
    populateStateReadWriteToLLVMConversionPatterns(
        patterns, c, stateLayout.bitCount,
        enableDirectStaticState ? &selectedLayout : nullptr,
        experimentalTwoState, stateAccesses, locals, &stateLayout,
        cleanEval ? nullptr : &activationReads, &combinationalCodeUnits);
    populateKnownRootsToLLVMConversionPatterns(patterns, c, stateLayout);
    populateOverrideToLLVMConversionPatterns(patterns, c, stateLayout.bitCount,
                                             dataLayout);
    populateManagedToLLVMConversionPatterns(
        patterns, c, dataLayout, stateLayout.bitCount, *classLowering,
        sampledOffsets, *privateQueueAccesses, covergroupSchemaTypes, locals);
    populateDriverToLLVMConversionPatterns(patterns, c, selectedLayout,
                                           stateLayout, directDriverStores);
    populateNBAToLLVMConversionPatterns(
        patterns, c, stateLayout.bitCount, staticNBAPlan, &selectedLayout,
        staticNBAPlan != nullptr, vpiAllowsWrite && !cleanEval,
        experimentalTwoState, completePackedSliceNBAs, holdConditions,
        redundantProceduralPathMarks);
  };
  // Each conversion collects the unknown planes it proved zero; see below.
  SmallVector<Value> moduleZeroUnknownPlanes;
  RewritePatternSet packedPatterns(context);
  populatePackedPatterns(packedConverter, packedPatterns,
                         moduleZeroUnknownPlanes);
  auto configurePackedTarget = [&](ConversionTarget &target,
                                   SimulationToStandardTypeConverter &c) {
    target.addIllegalOp<
        schedule::NativeWordTableOp, schedule::NativeWordReverseOp,
        schedule::NativeWordResizeLanesOp, schedule::NativeWordExtractOp>();
    target.addIllegalOp<
        sim::SimBytesConstantOp, sim::SimFinishOp, sim::SimStopOp,
        sim::SimFatalOp, sim::SimErrorOp, sim::SimPublicationBatchBeginOp,
        sim::SimPublicationBatchEndOp, sim::SimTerminationRequestedOp,
        sim::SimProgramOwnedOp, sim::SimProgramExitOp, sim::SimTimeNowOp,
        sim::SimSchedulerCohortOp, sim::SimDisplayOp,
        sim::SimStringOutputFormatOp, sim::SimFileOpenMCDOp, sim::SimFileOpenOp,
        sim::SimFileCloseOp, sim::SimFileFlushOp, sim::SimFileGetcOp,
        sim::SimFileUngetcOp, sim::SimFileGetlineOp, sim::SimFileReadPackedOp,
        sim::SimFileEofOp, sim::SimFileSeekOp, sim::SimFileTellOp,
        sim::SimFileRewindOp, sim::SimDumpOpenOp, sim::SimDumpOpenStringOp,
        sim::SimDumpTimescaleOp, sim::SimDumpVarsOp, sim::SimDumpAllOp,
        sim::SimDumpControlOp, sim::SimDumpLimitOp, sim::SimDumpFlushOp,
        sim::SimDumpPortsOp, sim::SimDumpPortsControlOp>();
    target.addIllegalOp<
        sim::SimContextStorageOp, sim::SimContextNetOp, sim::SimContextDriverOp,
        sim::SimContextEventOp, sim::SimRefAllocOp, sim::SimRefReleaseOwnerOp,
        sim::SimRefLoadOp, sim::SimRefStoreOp, sim::SimRefCopyOp,
        sim::SimOverrideOp, sim::SimDynamicOverrideOp,
        sim::SimReleaseOverrideOp, sim::SimNetExtractOp, sim::SimRefExtractOp,
        sim::SimRefDynExtractOp, schedule::NativeWordViewOp,
        sim::SimRefSubelementOp, sim::SimRefArrayElementOp, sim::SimNetReadOp,
        sim::SimNetCountDriversOp, sim::SimNetAttachDelayEvaluatorOp,
        sim::SimContinuousUpdateOp, sim::SimPassSwitchControlOp,
        sim::SimPassSwitchControlDelayedOp, sim::SimMosDriveDelayedOp,
        sim::SimDriverDriveInertialOp, sim::SimDriverDriveInertialPathOp,
        sim::SimRefStoreInertialPathOp, sim::SimRefStoreProceduralPathOp,
        sim::SimProceduralPathRegisterOp,
        sim::SimProceduralPathMarkActivationOp, sim::SimDriverDriveOp,
        sim::SimDriverDriveInertialStrengthPairOp,
        sim::SimDriverDriveInertialPathStrengthPairOp,
        sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp,
        sim::SimDriverExtractOp, sim::SimDriverDynExtractOp,
        sim::SimDriverSubelementOp, sim::SimDriverArrayElementOp,
        sim::SimNBAEnqueueOp, sim::SimPowerNBAOp, sim::SimPowerNBAViewOp,
        sim::SimEventCreateOp, sim::SimAggregateCreateEventsOp,
        sim::SimEventTriggerOp, sim::SimEventTriggeredOp,
        sim::SimTimeStepNotifyOp, sim::SimClockingOutputTrackOp,
        sim::SimClockingOutputCurrentOp, sim::SimClockingBlockEventPendingOp,
        sim::SimClockingBlockEventOccurredOp, sim::SimWaitOrderFailedOp,
        sim::SimClockOccurrenceConsumeOp, sim::SimNoChangeUpdateOp,
        sim::SimEventEqualOp, sim::SimDisableChildrenOp, sim::SimControlEnterOp,
        sim::SimControlLeaveOp, sim::SimControlDisableOp,
        sim::SimControlDisableSelectedOp, sim::SimControlMatchOp,
        sim::SimControlEscapePendingOp, sim::SimControlNonlocalExitOp,
        sim::SimStaticOnceOp, sim::SimDeferredOnceOp, sim::SimDeferredEnqueueOp,
        sim::SimDeferredFlushOp, sim::SimDeferredMatureOp,
        sim::SimAssertionControlOp, sim::SimAssertionControlDynamicOp,
        sim::SimAssertionEnabledOp, sim::SimAssertionActionStateOp,
        sim::SimAssertionKillEpochOp, sim::SimSampledReadOp,
        sim::SimSampledHistoryOp, sim::SimClockedSampleUpdateOp,
        sim::SimClockedSampleReadOp, sim::SimMonitorRegisterOp,
        sim::SimMonitorControlOp, sim::SimMonitorSampledOp,
        sim::SimMonitorCurrentOp, sim::SimMonitorEnabledOp, sim::SimFileEpochOp,
        sim::SimFileBoundChannelsOp, sim::SimBitsDynExtractOp,
        sim::SimBitsDynInsertOp, sim::SimClassNullOp,
        sim::SimCoveragePointHitOp, sim::SimCoverageControlDefinitionOp,
        sim::SimCoverageControlInstanceOp, sim::SimCoverageQueryDefinitionOp,
        sim::SimCoverageQueryInstanceOp, sim::SimCoverageSaveOp,
        sim::SimCoverageMergeOp, sim::SimCovergroupNullOp,
        sim::SimCovergroupEqualOp, sim::SimCovergroupCreateOp,
        sim::SimCovergroupPrepareOp, sim::SimCovergroupCandidatesOp,
        sim::SimCovergroupBindWithOp, sim::SimCovergroupReleasePreparationOp,
        sim::SimCovergroupClockEventRegisterOp, sim::SimEventSnapshotRegisterOp,
        sim::SimEventSnapshotMaskOp, sim::SimEventSnapshotFlushOp,
        sim::SimCovergroupBlockEventRegisterOp,
        sim::SimCovergroupBlockEventFireOp, sim::SimCovergroupSampleEnabledOp,
        sim::SimCovergroupFormalReadOp, sim::SimCovergroupSampleOp,
        sim::SimCovergroupStartOp, sim::SimCovergroupStopOp,
        sim::SimCovergroupSetNameOp, sim::SimCovergroupSetIntegerOptionOp,
        sim::SimCovergroupGetIntegerOptionOp,
        sim::SimCovergroupGetStringOptionOp,
        sim::SimCovergroupSetStringOptionOp,
        sim::SimCovergroupSetTypeIntegerOptionOp,
        sim::SimCovergroupSetTypeStringOptionOp,
        sim::SimCovergroupInstanceQueryOp, sim::SimCovergroupTypeQueryOp,
        sim::SimFunctionalCoverageGetOp, sim::SimFunctionalCoverageSetDbNameOp,
        sim::SimFunctionalCoverageLoadDbOp, sim::SimManagedNullOp,
        sim::SimManagedWatchNullOp, sim::SimManagedIsNullOp,
        sim::SimEventNullOp, sim::SimRefNullOp, sim::SimNetNullOp,
        sim::SimContainerSizeOp, sim::SimContainerEqualOp,
        sim::SimContainerCreateLikeOp, sim::SimContainerCreateOp,
        sim::SimContainerCloneOp, sim::SimContainerImportFixedOp,
        sim::SimContainerExportFixedOp, sim::SimContainerExportBitstreamOp,
        sim::SimRecursiveExportBitstreamOp, sim::SimAggregateExportBitstreamOp,
        sim::SimAggregateImportBitstreamOp, sim::SimContainerSwapOp,
        sim::SimContainerEpochOp, sim::SimContainerNotifyOwnerOp,
        sim::SimContainerDeleteOp, sim::SimQueueDeleteOp, sim::SimQueueInsertOp,
        sim::SimContainerReadOp, sim::SimQueuePopOp, sim::SimQueuePushBackOp,
        sim::SimContainerWriteOp, sim::SimArrayUniqueKeyOp,
        sim::SimAssocCreateOp, sim::SimAssocReadOp, sim::SimAssocTryReadOp,
        sim::SimAssocWriteOp, sim::SimAssocExistsOp, sim::SimAssocHasDefaultOp,
        sim::SimAssocDeleteOp, sim::SimAssocSetDefaultOp,
        sim::SimAssocTraverseOp, sim::SimRandomInitializationEnterOp,
        sim::SimRandomInitializationLeaveOp, sim::SimRandomReserveSourceOp,
        sim::SimRandomSourceEnterOp, sim::SimRandomSourceLeaveOp,
        sim::SimRandomNextOp, sim::SimLegacyRandomOp, sim::SimRandomStateOp,
        sim::SimRandomSetStateOp, sim::SimRandomSeedOp, sim::SimRandomBoundedOp,
        sim::SimRandomDistributionOp, sim::SimStochasticQueueOp,
        sim::SimRandomCycleNextOp, sim::SimRandomSolveOp,
        sim::SimRandomSolveWideOp, sim::SimRandomFunctionStageOp,
        sim::SimRandomCycleSampleOp, sim::SimRandomRealToRankOp,
        sim::SimRandomRealFromRankOp, sim::SimStringLiteralOp,
        sim::SimAggregateCreateStringsOp, sim::SimStringFromPackedOp,
        sim::SimStringScanSourceOp, sim::SimStringToPackedOp,
        sim::SimStringToPackedExactOp, sim::SimStringConcatOp,
        sim::SimStringRepeatOp, sim::SimStringLengthOp, sim::SimStringGetcOp,
        sim::SimStringPutcOp, sim::SimStringSubstrOp, sim::SimStringCompareOp,
        sim::SimStringCaseConvertOp, sim::SimStringParseIntegerOp,
        sim::SimStringParseLogicOp, sim::SimStringParseRealOp,
        sim::SimStringParseRealConstantOp, sim::SimPlusargParseLogicOp,
        sim::SimPlusargParseRealOp, sim::SimStringScanFieldOp,
        sim::SimScanDynamicValidateOp, sim::SimStringScanDynamicOp,
        sim::SimStringScanRawOp, sim::SimStringSkipRawOp,
        sim::SimStringFormatIntegerOp, sim::SimStringFormatRealOp,
        sim::SimFileScanDynamicOp, sim::SimFileScanRawOp, sim::SimFileSkipRawOp,
        sim::SimFileOpenStringMCDOp, sim::SimFileOpenStringOp,
        sim::SimSDFAnnotateOp, sim::SimSDFAnnotationLogOp,
        sim::SimFileGetlineStringOp, sim::SimFileErrorStringOp,
        sim::SimTimeFormatOp, sim::SimTimeScanScaleOp, sim::SimPlusargTestOp,
        sim::SimPlusargValueOp, sim::SimPlusargScanOp, sim::SimSystemOp,
        sim::SimClassAllocOp, sim::SimClassCopyOp, sim::SimClassIsInstanceOp,
        sim::SimClassIdOp, sim::SimClassCastOp, sim::SimClassBuiltinUpcastOp,
        sim::SimClassFieldRefOp, sim::SimManagedWatchOp,
        sim::SimObserverManagedReadOp, sim::SimObserverReadsBeginOp,
        sim::SimClassRootBindOp, sim::SimManagedLoadOp, sim::SimBoxPackOp,
        sim::SimBoxCastOp, sim::SimBoxIsTypeOp, sim::SimBoxBindTypeOp,
        sim::SimVPIFrameBindOp, sim::SimVPIFrameEnterForeignOp,
        sim::SimVPIFrameObservationEndOp, sim::SimVPICallPrepareOp,
        sim::SimVPIResolutionPrepareOp, sim::SimVPIFrameEnterPreparedOp,
        sim::SimVPIFrameEnterOp, sim::SimVPIFrameCheckpointOp,
        sim::SimVPIFrameLeaveOp, sim::SimVPICallFinishOp,
        sim::SimVPIUserSystemTaskOp, sim::SimManagedStoreOp,
        sim::SimManagedBitsDynStoreOp, sim::SimManagedElementLoadOp,
        sim::SimManagedElementStoreOp, sim::SimManagedNBAEnqueueOp,
        sim::SimManagedNBAEnqueueMaskedOp, sim::SimReferencePathNBAEnqueueOp,
        sim::SimArgumentRefFromRefOp, sim::SimArgumentRefFromManagedOp,
        sim::SimArgumentRefRetypeOp, sim::SimReferencePathIndexOp,
        sim::SimReferencePathAssocOp, sim::SimReferencePathStringCharacterOp,
        sim::SimCovergroupOptionReferenceOp,
        sim::SimCovergroupTypeOptionReferenceOp,
        sim::SimReferencePathAggregateElementOp,
        sim::SimReferencePathAggregateSliceOp, sim::SimArgumentRefFromPathOp,
        sim::SimArgumentRefLoadOp, sim::SimArgumentRefStoreOp,
        sim::SimArgumentRefFrameRetainOp, sim::SimArgumentRefFrameReleaseOp,
        sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
        sim::SimWeakCreateOp, sim::SimWeakGetOp, sim::SimWeakClearOp,
        sim::SimGCSafepointOp>();
    target.addIllegalOp<sim::SimAggregateDefaultOp,
                        sim::SimAggregateConstructOp, sim::SimAggregateSplatOp,
                        sim::SimArrayCompareOp, sim::SimAggregateExtractOp,
                        sim::SimAggregateInsertOp, sim::SimArrayDynExtractOp,
                        sim::SimArrayDynInsertOp, sim::SimUnionConstructOp,
                        sim::SimUnionExtractOp, sim::SimUnionIsActiveOp>();
    target.addLegalDialect<runtime::TalosRuntimeDialect>();
    target.addLegalOp<sim::SimContextRuntimeOp, sim::SimStatusCheckOp>();
    target.addLegalDialect<schedule::ScheduleDialect>();
    target.addIllegalOp<schedule::NativeSynchronousClassCallOp>();
    target.addIllegalOp<schedule::NativeKnownValueOp>();
    // A test feeding only its block's branch lowers with that branch.
    target.addDynamicallyLegalOp<schedule::NativeKnownRootsOp>(
        [](schedule::NativeKnownRootsOp gate) {
          if (!gate->hasOneUse())
            return false;
          auto branch = dyn_cast<cf::CondBranchOp>(*gate->user_begin());
          return branch && branch.getCondition() == gate.getKnown() &&
                 branchesOnKnownRoots(branch);
        });
    target.addDynamicallyLegalOp<sim::SimFuncOp>([&](sim::SimFuncOp function) {
      return c.isSignatureLegal(function.getFunctionType()) &&
             c.isLegal(&function.getBody());
    });
    target.addDynamicallyLegalOp<
        sim::SimCallOp, sim::SimDPICallOp, sim::SimSpawnOp, sim::SimReturnOp,
        sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp,
        sim::SimObserverBindOp, sim::SimAggregateBitsOp,
        sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp,
        sim::SimSuspendDelayOp, sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
        sim::SimSuspendEdgeIffOp, sim::SimSuspendAnyOp,
        sim::SimSuspendClockSetOp, sim::SimSuspendEventOp,
        sim::SimSuspendEventOrderOp, sim::SimSuspendMailboxOp,
        sim::SimSuspendSemaphoreOp, sim::SimSuspendForeverOp,
        sim::SimSuspendAwaitOp, sim::SimSuspendJoinOp,
        sim::SimSuspendChildrenOp, sim::SimSuspendObserveOp,
        sim::SimProcessControlOp, sim::SimControlBoundaryOp>(
        [&](Operation *operation) { return c.isLegal(operation); });
    target.addDynamicallyLegalDialect<
        sim::TalosSimulationDialect, arith::ArithDialect,
        cf::ControlFlowDialect, func::FuncDialect>([&](Operation *operation) {
      return hasNoLogic(operation) && c.isLegal(operation);
    });
    target.addDynamicallyLegalOp<cf::BranchOp>(
        [&](Operation *operation) { return c.isLegal(operation); });
    target.addDynamicallyLegalOp<cf::CondBranchOp>(
        [&](cf::CondBranchOp branch) {
          return c.isLegal(branch) && !branchesOnKnownRoots(branch);
        });
    target.addIllegalOp<sim::SimSuspendDelayOp, sim::SimSuspendChangeOp,
                        sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
                        sim::SimSuspendAnyOp, sim::SimSuspendClockSetOp,
                        sim::SimSuspendEventOp, sim::SimSuspendEventOrderOp,
                        sim::SimSuspendMailboxOp, sim::SimSuspendSemaphoreOp,
                        sim::SimSuspendObserveOp, sim::SimSuspendForeverOp,
                        sim::SimSuspendAwaitOp, sim::SimSuspendJoinOp,
                        sim::SimSuspendChildrenOp, sim::SimSpawnOp>();
    target.addIllegalOp<sim::SimProcessControlOp, sim::SimControlBoundaryOp,
                        sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>();
    target.addDynamicallyLegalOp<ModuleOp>(hasNoLogic);
    target.markUnknownOpDynamicallyLegal(hasNoLogic);
  };
  ConversionTarget packedTarget(*context);
  configurePackedTarget(packedTarget, packedConverter);

  SmallVector<SmallVector<Operation *>> functionChunks;
  constexpr size_t functionsPerChunk = 64;
  constexpr uint64_t operationsPerChunk = 4096;
  uint64_t chunkOperations = 0;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        uint64_t operations = 0;
        function.walk([&](Operation *) { ++operations; });
        if (functionChunks.empty() ||
            functionChunks.back().size() == functionsPerChunk ||
            chunkOperations + operations > operationsPerChunk ||
            ::talos::schedule::has<cleanEvalBodyAttr>(
                functionChunks.back().front()) !=
                ::talos::schedule::has<cleanEvalBodyAttr>(function)) {
          functionChunks.emplace_back();
          chunkOperations = 0;
        }
        functionChunks.back().push_back(function);
        chunkOperations += operations;
      });
  struct ChunkTiming {
    std::string largestFunction;
    uint64_t sourceOps = 0;
    uint64_t loweredOps = 0;
    double cfgSeconds = 0;
    double storageSeconds = 0;
    double conversionSeconds = 0;
  };
  std::vector<ChunkTiming> chunkTimings(functionChunks.size());
  std::vector<SmallVector<Value>> chunkZeroUnknownPlanes(functionChunks.size());
  if (failed(failableParallelForEach(
          context, llvm::seq<size_t>(0, functionChunks.size()),
          [&](size_t index) {
            ArrayRef<Operation *> functions = functionChunks[index];
            auto &timing = chunkTimings[index];
            auto started = std::chrono::steady_clock::now();
            if (detailedTiming) {
              uint64_t largest = 0;
              for (Operation *function : functions) {
                uint64_t count = 0;
                function->walk([&](Operation *) { ++count; });
                timing.sourceOps += count;
                if (count > largest) {
                  largest = count;
                  timing.largestFunction =
                      cast<sim::SimFuncOp>(function).getSymName().str();
                }
              }
            }
            // Access guards can split blocks. Expose CFG before reference
            // lowering and signature conversion. Keep access operations
            // themselves intact so the frozen selector proofs still describe
            // those same accesses.
            RewritePatternSet controlPatterns(context);
            populateSCFToControlFlowConversionPatterns(controlPatterns);
            ConversionTarget controlTarget(*context);
            controlTarget.addIllegalDialect<scf::SCFDialect>();
            controlTarget.markUnknownOpDynamicallyLegal(
                [](Operation *) { return true; });
            if (failed(applyPartialConversion(functions, controlTarget,
                                              std::move(controlPatterns))))
              return failure();
            auto cfgDone = std::chrono::steady_clock::now();
            LocalStorageLowering locals(functions, dataLayout,
                                        byteAddressableState);
            for (Operation *function : functions)
              if (failed(locals.verifyIntegerAggregates(function)))
                return failure();
            auto storageDone = std::chrono::steady_clock::now();
            SimulationToStandardTypeConverter workerConverter;
            configurePackedConverter(workerConverter);
            locals.addValueConversions(workerConverter);
            RewritePatternSet workerPatterns(context);
            populatePackedPatterns(
                workerConverter, workerPatterns, chunkZeroUnknownPlanes[index],
                ::talos::schedule::has<cleanEvalBodyAttr>(functions.front()),
                &locals);
            FrozenRewritePatternSet workerFrozen(std::move(workerPatterns));
            ConversionTarget workerTarget(*context);
            configurePackedTarget(workerTarget, workerConverter);
            LogicalResult result =
                applyFullConversion(functions, workerTarget, workerFrozen);
            if (detailedTiming) {
              auto converted = std::chrono::steady_clock::now();
              timing.cfgSeconds =
                  std::chrono::duration<double>(cfgDone - started).count();
              timing.storageSeconds =
                  std::chrono::duration<double>(storageDone - cfgDone).count();
              timing.conversionSeconds =
                  std::chrono::duration<double>(converted - storageDone)
                      .count();
              for (Operation *function : functions)
                function->walk([&](Operation *) { ++timing.loweredOps; });
            }
            return result;
          })))
    return failure();
  markTiming("parallel function conversion");
  if (detailedTiming)
    for (const auto &timing : chunkTimings)
      if (timing.cfgSeconds + timing.storageSeconds + timing.conversionSeconds >
          1.0)
        llvm::errs() << "talos packed chunk: " << timing.largestFunction << ": "
                     << timing.sourceOps << " -> " << timing.loweredOps
                     << " ops; CFG " << timing.cfgSeconds << " s; storage "
                     << timing.storageSeconds << " s; conversion "
                     << timing.conversionSeconds << " s\n";
  SmallVector<Operation *> nonFunctionRoots;
  for (Operation &operation : *module.getBody()) {
    if (auto design = dyn_cast<sim::SimDesignOp>(operation)) {
      for (Operation &nested : design.getBody().front())
        if (!isa<sim::SimFuncOp>(nested))
          nonFunctionRoots.push_back(&nested);
      continue;
    }
    if (!isa<FunctionOpInterface>(operation))
      nonFunctionRoots.push_back(&operation);
  }
  if (failed(applyFullConversion(nonFunctionRoots, packedTarget,
                                 std::move(packedPatterns))))
    return failure();
  if (failed(materializeDPIThunks(module)))
    return failure();
  markTiming("non-function conversion and DPI thunks");

  // Region signature conversion records the physical unknown-plane block
  // arguments that the whole-design proof made redundant. Replace them only
  // after dialect conversion has finished remapping every original logic use;
  // doing this inside the signature pattern would not update future one-to-N
  // operand adaptors owned by the conversion driver.
  auto zeroUnknownPlanes = [&](ArrayRef<Value> planes) -> LogicalResult {
    // Each zero goes to the start of its block; visiting the planes in
    // reverse keeps a block's zeros in argument order.
    for (Value plane : llvm::reverse(planes)) {
      auto argument = cast<BlockArgument>(plane);
      Operation *function = argument.getOwner()->getParentOp();
      auto type = dyn_cast<IntegerType>(argument.getType());
      if (!type)
        return function->emitOpError(
            "has non-integer native two-state unknown plane");
      OpBuilder builder = OpBuilder::atBlockBegin(argument.getOwner());
      Value zero = arith::ConstantOp::create(
          builder, function->getLoc(), type,
          builder.getIntegerAttr(type, APInt::getZero(type.getWidth())));
      argument.replaceAllUsesWith(zero);
    }
    return success();
  };
  for (ArrayRef<Value> planes : chunkZeroUnknownPlanes)
    if (failed(zeroUnknownPlanes(planes)))
      return failure();
  if (failed(zeroUnknownPlanes(moduleZeroUnknownPlanes)))
    return failure();
  // These summaries describe semantic scalar arguments and results. Packed
  // conversion has changed their ABI and indices; no later pass may reuse
  // them as facts about the physical planes.
  // Each operation drops only its own attributes.
  auto dropFacts = [](Operation *operation) {
    sim::remove<sim::metadata::ResultRanges>(operation);
    sim::remove<sim::metadata::ResultExprs>(operation);
    sim::remove<sim::metadata::KnownLogicResult>(operation);
    if (auto function = dyn_cast<sim::SimFuncOp>(operation))
      for (unsigned index = 0; index < function.getNumArguments(); ++index)
        function.removeArgAttr(index,
                               sim::metadata::IntegerRange::getNameStr());
  };
  SmallVector<Operation *> topLevel;
  for (Operation &operation : *module.getBody())
    topLevel.push_back(&operation);
  analysis::parallelForChunked(
      module.getContext(), topLevel.size(),
      [&](size_t index) { topLevel[index]->walk(dropFacts); });
  dropFacts(module);
  markTiming("two-state block specialization");
  SmallVector<runtime::RTScratchOp> scratchBuffers;
  module.walk(
      [&](runtime::RTScratchOp scratch) { scratchBuffers.push_back(scratch); });
  for (auto scratch : scratchBuffers) {
    OpBuilder builder(scratch);
    auto native = schedule::NativeScratchOp::create(
        builder, scratch.getLoc(), scratch.getType(), scratch.getSizeAttr());
    scratch.replaceAllUsesWith(native.getResult());
    scratch.erase();
  }
  if (runtime::bitEnumContainsAny(runtime::getExecutionFlags(module),
                                  runtime::ExecutionFlags::PublishingWriters))
    fenceSourcePublications(module);
  if (failed(threadStatuses()))
    return failure();
  markTiming("runtime status threading");
  if (failed(releaseNativeAutomaticState(module, referenceArguments)))
    return failure();
  markTiming("automatic-state release");
  if (failed(validateRuntimeToLLVMPreconditions(module, dataLayout)))
    return failure();
  markTiming("runtime precondition validation");
  return success();
}

} // namespace talos::detail
