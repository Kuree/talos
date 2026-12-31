//===- Utils.cpp - Shared simulation transformation helpers ------------===//

#include "talos/Conversion/SimulationToSchedule/Utils.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Transforms/GreedyRewrite.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::simlowering {

bool isSuspensionTerminator(Operation *op) {
  return getFragmentActionKind(op) != schedule::ComputeActionKind::Continue &&
         !isa<sim::SimReturnOp>(op);
}

schedule::ComputeActionKind getFragmentActionKind(Operation *terminator) {
  return llvm::TypeSwitch<Operation *, schedule::ComputeActionKind>(terminator)
      .Case<sim::SimSuspendDelayOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendDelay; })
      .Case<sim::SimSuspendChangeOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendChange; })
      .Case<sim::SimSuspendEdgeOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendEdge; })
      .Case<sim::SimSuspendEdgeIffOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendEdge; })
      .Case<sim::SimSuspendAnyOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendAny; })
      .Case<sim::SimSuspendEventOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendEvent; })
      .Case<sim::SimSuspendEventOrderOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendEvent; })
      .Case<sim::SimSuspendMailboxOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendMailbox; })
      .Case<sim::SimSuspendSemaphoreOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendSemaphore; })
      .Case<sim::SimSuspendForeverOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendAny; })
      .Case<sim::SimSuspendAwaitOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendAwait; })
      .Case<sim::SimSuspendJoinOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendJoin; })
      .Case<sim::SimSuspendChildrenOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendChildren; })
      .Case<sim::SimSuspendObserveOp>(
          [](auto) { return schedule::ComputeActionKind::SuspendObserve; })
      .Case<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(
          [](auto) { return schedule::ComputeActionKind::TaskCall; })
      .Case<sim::SimProcessControlOp>(
          [](auto) { return schedule::ComputeActionKind::ProcessControl; })
      .Case<sim::SimReturnOp>(
          [](auto) { return schedule::ComputeActionKind::Terminate; })
      .Default(
          [](Operation *) { return schedule::ComputeActionKind::Continue; });
}

schedule::ContinuationSiteAttr getContinuationSite(Operation *operation) {
  schedule::ContinuationSiteAttr site;
  llvm::TypeSwitch<Operation *>(operation)
      .Case<sim::SimSuspendDelayOp, sim::SimSuspendChangeOp,
            sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
            sim::SimSuspendAnyOp, sim::SimSuspendEventOp,
            sim::SimSuspendEventOrderOp, sim::SimSuspendMailboxOp,
            sim::SimSuspendSemaphoreOp, sim::SimSuspendObserveOp,
            sim::SimSuspendForeverOp, sim::SimSuspendAwaitOp,
            sim::SimSuspendJoinOp, sim::SimSuspendChildrenOp,
            sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp,
            sim::SimProcessControlOp>(
          [&](auto op) { site = op.getSiteAttr(); });
  return site;
}

void setContinuationSite(Operation *operation,
                         schedule::ContinuationSiteAttr site) {
  llvm::TypeSwitch<Operation *>(operation)
      .Case<sim::SimSuspendDelayOp, sim::SimSuspendChangeOp,
            sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
            sim::SimSuspendAnyOp, sim::SimSuspendEventOp,
            sim::SimSuspendEventOrderOp, sim::SimSuspendMailboxOp,
            sim::SimSuspendSemaphoreOp, sim::SimSuspendObserveOp,
            sim::SimSuspendForeverOp, sim::SimSuspendAwaitOp,
            sim::SimSuspendJoinOp, sim::SimSuspendChildrenOp,
            sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp,
            sim::SimProcessControlOp>([&](auto op) { op.setSiteAttr(site); });
}

ReexecutingBlockSet getReexecutingBlocks(sim::SimFuncOp function) {
  SmallVector<Block *> blocks;
  DenseMap<Block *, SmallVector<Block *>> successors;
  for (Block &block : function.getBody()) {
    blocks.push_back(&block);
    successors.try_emplace(&block, block.getTerminator()->getSuccessors());
  }

  ReexecutingBlockSet reexecuting;
  for (ArrayRef<Block *> component :
       computeStronglyConnectedComponents<Block *>(blocks, successors)) {
    // A single-block component only re-executes when it branches to itself.
    bool cyclic = component.size() > 1 ||
                  llvm::is_contained(successors.lookup(component.front()),
                                     component.front());
    if (cyclic)
      reexecuting.insert(component.begin(), component.end());
  }
  return reexecuting;
}

/// The process that starts each time step copies the `$sampled` values for the
/// processes that read them (IEEE 1800-2023 16.5.1). Removes the copies that
/// have lost all readers, and with the last copy the process. A direct
/// observer can still need the step bit. Returns whether it removed anything.
static bool removeUnreadSampledCopies(sim::SimDesignOp design) {
  sim::SimTimeStepNotifyOp notify;
  DenseMap<uint64_t, SmallVector<sim::SimContextStorageOp, 2>> references;
  for (auto function : design.getBody().front().getOps<sim::SimFuncOp>())
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      function.walk([&](sim::SimTimeStepNotifyOp found) { notify = found; });
  if (!notify)
    return false;
  design.walk([&](sim::SimContextStorageOp reference) {
    references[reference.getId()].push_back(reference);
  });
  auto step = notify.getStep().getDefiningOp<sim::SimContextStorageOp>();
  if (!step)
    return false;
  sim::SimSpawnOp spawn;
  sim::SimFuncOp publisher;
  bool otherReaders = false;
  for (sim::SimContextStorageOp reference : references[step.getId()])
    for (Operation *user : reference->getUsers()) {
      if (user == notify)
        continue;
      auto found = dyn_cast<sim::SimSpawnOp>(user);
      auto callee =
          found ? design.lookupSymbol<sim::SimFuncOp>(found.getCalleeAttr())
                : sim::SimFuncOp{};
      if (!callee || callee.isExternal() ||
          !sim::has<sim::metadata::ClockingEdgeSampler>(callee)) {
        otherReaders = true;
        continue;
      }
      if (spawn && spawn != found)
        return false;
      spawn = found;
      publisher = callee;
    }
  if (!spawn) {
    if (otherReaders)
      return false;
    notify.erase();
    return true;
  }
  if (!spawn.getResult().use_empty())
    return false;

  bool copies = false, removed = false;
  Block &entry = publisher.getBody().front();
  SmallVector<sim::SimRefStoreOp> stores;
  publisher.walk([&](sim::SimRefStoreOp store) { stores.push_back(store); });
  for (sim::SimRefStoreOp store : stores) {
    auto argument = dyn_cast<BlockArgument>(store.getReference());
    auto copy = argument && argument.getOwner() == &entry
                    ? spawn.getOperands()[argument.getArgNumber()]
                          .getDefiningOp<sim::SimContextStorageOp>()
                    : sim::SimContextStorageOp{};
    bool read = !copy;
    if (copy)
      for (sim::SimContextStorageOp reference : references[copy.getId()])
        read |= llvm::any_of(reference->getUses(), [&](OpOperand &use) {
          auto initial = dyn_cast<sim::SimRefStoreOp>(use.getOwner());
          return use.getOwner() != spawn &&
                 !(initial && initial.getReference() == reference);
        });
    copies |= read;
    if (!read) {
      store.erase();
      removed = true;
    }
  }
  if (removed)
    publisher.removeEffectSummaryAttr();
  if (copies) {
    if (removed) {
      // The comparison guarding a removed store can keep an otherwise dead
      // history alive when another copy still needs the publisher.
      RewritePatternSet patterns(design.getContext());
      cf::CondBranchOp::getCanonicalizationPatterns(patterns,
                                                    design.getContext());
      (void)applyReachablePatternsGreedily(publisher, std::move(patterns));
    }
    return removed;
  }
  spawn.erase();
  if (!otherReaders)
    notify.erase();
  publisher.erase();
  return true;
}

/// IEEE 1800-2023 4.3: a simulator may use any algorithm whose user-visible
/// effect is consistent with the reference algorithm. A process that only
/// reads state and waits for changes writes nothing, calls nothing, reports
/// nothing and schedules no future event, so erasing it changes no value, no
/// event order and no end of simulation. The VPI-off contract excludes the
/// external observer that could still see it. Such processes remain when
/// stores to write-only state are removed (SimplifyBodies and compute-fusion
/// materialization); left in place they stay scheduled on every input change
/// and count as observers of those inputs. SimplifyBodies and the compute
/// graph build call this after those removals.
unsigned removeEffectFreeProcesses(sim::SimDesignOp design) {
  // A publisher can be the only reader of a clocked history. Drop unused
  // copies before collecting read sites, and check again after erasing
  // processes that only waited on copies (4.3, 16.9.3).
  bool pruned = removeUnreadSampledCopies(design);
  // One walk over the design: the result-less spawns of each function, and
  // the functions anything else refers to. The design's own attributes hold
  // only the compute graph, which the caller rebuilds after a change.
  DenseMap<StringAttr, SmallVector<Operation *>> spawns;
  DenseSet<StringAttr> otherwiseUsed;
  struct Uses {
    SmallVector<sim::SimSpawnOp, 0> spawns;
    SmallVector<StringAttr, 0> used;
    SmallVector<uint64_t, 0> historyReads;
  };
  SmallVector<Operation *> children;
  for (Operation &child : design.getBody().front())
    children.push_back(&child);
  SmallVector<Uses> found(children.size());
  auto scan = [&](size_t index) {
    // Reads the attributes of operations with properties in place, without
    // building their dictionaries.
    analysis::SymbolUseScanner scanner;
    children[index]->walk([&](Operation *op) {
      if (auto spawn = dyn_cast<sim::SimSpawnOp>(op);
          spawn && spawn.getResult().use_empty()) {
        found[index].spawns.push_back(spawn);
        return;
      }
      if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(op))
        found[index].historyReads.push_back(read.getId());
      scanner.forEachOwnUse(op, [&](SymbolRefAttr ref) {
        found[index].used.push_back(ref.getRootReference());
        for (FlatSymbolRefAttr nested : ref.getNestedReferences())
          found[index].used.push_back(nested.getAttr());
      });
    });
  };
  if (analysis::walksConcurrently(design, children.size()))
    analysis::parallelForChunked(design.getContext(), children.size(), scan);
  else
    for (size_t index = 0; index != children.size(); ++index)
      scan(index);
  DenseSet<uint64_t> historyReads;
  for (const Uses &uses : found) {
    historyReads.insert(uses.historyReads.begin(), uses.historyReads.end());
    for (sim::SimSpawnOp spawn : uses.spawns)
      spawns[spawn.getCalleeAttr().getAttr()].push_back(spawn);
    otherwiseUsed.insert(uses.used.begin(), uses.used.end());
  }
  SmallVector<sim::SimFuncOp> dead;
  unsigned pinned = 0;
  for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
    switch (function.getEntryKind()) {
    case sim::EntryKind::Always:
    case sim::EntryKind::AlwaysFF:
    case sim::EntryKind::AlwaysComb:
    case sim::EntryKind::AlwaysLatch:
    case sim::EntryKind::Continuous:
    case sim::EntryKind::PortInput:
    case sim::EntryKind::PortOutput:
      break;
    default:
      continue;
    }
    if (function.isExternal())
      continue;
    bool effectFree =
        !function.getBody()
             .walk([&](Operation *op) {
               if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(op))
                 return historyReads.contains(update.getId())
                            ? WalkResult::interrupt()
                            : WalkResult::advance();
               if (isa<cf::BranchOp, cf::CondBranchOp, sim::SimReturnOp,
                       sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                       sim::SimSuspendAnyOp, sim::SimRefLoadOp,
                       sim::SimNetReadOp, sim::SimSampledReadOp,
                       sim::SimClockedSampleReadOp>(op))
                 return WalkResult::advance();
               return op->getNumRegions() == 0 && isMemoryEffectFree(op)
                          ? WalkResult::advance()
                          : WalkResult::interrupt();
             })
             .wasInterrupted();
    if (!effectFree)
      continue;
    if (otherwiseUsed.contains(function.getSymNameAttr())) {
      ++pinned;
      continue;
    }
    dead.push_back(function);
  }
  for (auto function : dead) {
    for (Operation *spawn : spawns.lookup(function.getSymNameAttr()))
      spawn->erase();
    function.erase();
  }
  unsigned removed = pruned + dead.size();
  if (!dead.empty())
    removed += removeUnreadSampledCopies(design);
  if (auto module = design->getParentOfType<ModuleOp>();
      module && native::has<native::DebugTiming>(module))
    llvm::errs() << "talos effect-free processes: removed=" << removed
                 << " pinned=" << pinned << '\n';
  return removed;
}
} // namespace talos::simlowering
