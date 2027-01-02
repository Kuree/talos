//===- ProcessCleanup.cpp - Effect-free simulation process cleanup --------===//

#include "talos/Dialect/Simulation/Transforms/ProcessCleanup.h"

#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Transforms/GreedyRewrite.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;

namespace talos::sim {

/// The process that starts each time step copies the `$sampled` values for the
/// processes that read them (IEEE 1800-2023 16.5.1). Removes the copies that
/// have lost all readers, and with the last copy the process. A direct
/// observer can still need the step bit. Returns whether it removed anything.
static bool removeUnreadSampledCopies(SimDesignOp design) {
  SimTimeStepNotifyOp notify;
  DenseMap<uint64_t, SmallVector<SimContextStorageOp, 2>> references;
  for (auto function : design.getBody().front().getOps<SimFuncOp>())
    if (function.getEntryKind() == EntryKind::RootInitializer)
      function.walk([&](SimTimeStepNotifyOp found) { notify = found; });
  if (!notify)
    return false;
  design.walk([&](SimContextStorageOp reference) {
    references[reference.getId()].push_back(reference);
  });
  auto step = notify.getStep().getDefiningOp<SimContextStorageOp>();
  if (!step)
    return false;
  SimSpawnOp spawn;
  SimFuncOp publisher;
  bool otherReaders = false;
  for (SimContextStorageOp reference : references[step.getId()])
    for (Operation *user : reference->getUsers()) {
      if (user == notify)
        continue;
      auto found = dyn_cast<SimSpawnOp>(user);
      auto callee = found
                        ? design.lookupSymbol<SimFuncOp>(found.getCalleeAttr())
                        : SimFuncOp{};
      if (!callee || callee.isExternal() ||
          !has<metadata::ClockingEdgeSampler>(callee)) {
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
  SmallVector<SimRefStoreOp> stores;
  publisher.walk([&](SimRefStoreOp store) { stores.push_back(store); });
  for (SimRefStoreOp store : stores) {
    auto argument = dyn_cast<BlockArgument>(store.getReference());
    auto copy = argument && argument.getOwner() == &entry
                    ? spawn.getOperands()[argument.getArgNumber()]
                          .getDefiningOp<SimContextStorageOp>()
                    : SimContextStorageOp{};
    bool read = !copy;
    if (copy)
      for (SimContextStorageOp reference : references[copy.getId()])
        read |= llvm::any_of(reference->getUses(), [&](OpOperand &use) {
          auto initial = dyn_cast<SimRefStoreOp>(use.getOwner());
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
unsigned removeEffectFreeProcesses(SimDesignOp design) {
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
    SmallVector<SimSpawnOp, 0> spawns;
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
      if (auto spawn = dyn_cast<SimSpawnOp>(op);
          spawn && spawn.getResult().use_empty()) {
        found[index].spawns.push_back(spawn);
        return;
      }
      if (auto read = dyn_cast<SimClockedSampleReadOp>(op))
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
    for (SimSpawnOp spawn : uses.spawns)
      spawns[spawn.getCalleeAttr().getAttr()].push_back(spawn);
    otherwiseUsed.insert(uses.used.begin(), uses.used.end());
  }
  SmallVector<SimFuncOp> dead;
  unsigned pinned = 0;
  for (auto function : design.getBody().front().getOps<SimFuncOp>()) {
    switch (function.getEntryKind()) {
    case EntryKind::Always:
    case EntryKind::AlwaysFF:
    case EntryKind::AlwaysComb:
    case EntryKind::AlwaysLatch:
    case EntryKind::Continuous:
    case EntryKind::PortInput:
    case EntryKind::PortOutput:
      break;
    default:
      continue;
    }
    if (function.isExternal())
      continue;
    bool effectFree =
        !function.getBody()
             .walk([&](Operation *op) {
               if (auto update = dyn_cast<SimClockedSampleUpdateOp>(op))
                 return historyReads.contains(update.getId())
                            ? WalkResult::interrupt()
                            : WalkResult::advance();
               if (isa<cf::BranchOp, cf::CondBranchOp, SimReturnOp,
                       SimSuspendChangeOp, SimSuspendEdgeOp, SimSuspendAnyOp,
                       SimRefLoadOp, SimNetReadOp, SimSampledReadOp,
                       SimClockedSampleReadOp>(op))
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

} // namespace talos::sim
