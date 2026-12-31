//===- StorageAccessInventory.cpp - Who uses which variable ---------------===//

#include "talos/Analysis/StorageAccessInventory.h"
#include "talos/Analysis/ParallelWalk.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/SCCIterator.h"

using namespace mlir;
namespace talos::analysis {
namespace {
using Resource = schedule::ComputeResourceKind;

/// Whether a function of this kind runs as a process. Others can be part of an
/// expression that a wait evaluates in the middle of a run (9.4.2).
bool isProcess(sim::EntryKind kind) {
  return kind != sim::EntryKind::Function && kind != sim::EntryKind::Task &&
         kind != sim::EntryKind::Observer;
}
} // namespace

StorageAccessInventory::StorageAccessInventory(
    sim::SimDesignOp design, const HandleDataflowAnalysis &handles) {
  Block &body = design.getBody().front();
  for (auto storage : body.getOps<sim::SimStorageDeclOp>())
    declarations.try_emplace(storage.getId(), storage);
  for (auto function : body.getOps<sim::SimFuncOp>())
    if (function.getEntryKind() == sim::EntryKind::RootInitializer) {
      if (root)
        return;
      root = function;
    }
  if (!root || root.isExternal())
    return;
  for (auto it = llvm::scc_begin(&root.getBody().front()); !it.isAtEnd(); ++it)
    if (it.hasCycle())
      return;
  DominanceInfo dominance(root);
  SmallVector<Operation *> exits;
  for (Block &block : root.getBody())
    if (!block.getNumSuccessors())
      exits.push_back(block.getTerminator());
  SymbolTable symbols(design);
  DenseMap<Operation *, unsigned> uses;
  DenseSet<Operation *> openBindings;
  auto allUses = getSymbolUsesConcurrently(&design.getBody());
  if (!allUses)
    return;
  for (const auto &use : *allUses)
    if (auto *target = symbols.lookup(use.getSymbolRef().getRootReference())) {
      ++uses[target];
      if (!isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimSpawnOp>(
              use.getUser()))
        openBindings.insert(target);
    }
  // A process can run only when the root waits, or in a function that is not
  // part of the design. The initial value of a variable can be stored by a
  // function that the root calls (10.5).
  DenseSet<Operation *> initializers;
  root.walk([&](sim::SimCallOp call) {
    auto function = symbols.lookup<sim::SimFuncOp>(call.getCallee());
    if (function && !function.isExternal() && function.isPrivate() &&
        uses.lookup(function) == 1 && !openBindings.contains(function) &&
        !function
             .walk([](Operation *op) {
               return sim::isSuspensionOp(op) || isa<CallOpInterface>(op)
                          ? WalkResult::interrupt()
                          : WalkResult::advance();
             })
             .wasInterrupted())
      initializers.insert(function);
  });
  auto isInitializer = [&](sim::SimCallOp call) {
    return initializers.contains(symbols.lookup(call.getCallee()));
  };
  NoBarrierAnalysis initialization(root, [&](Operation *op) {
    auto call = dyn_cast<sim::SimCallOp>(op);
    return sim::isSuspensionOp(op) || isa<sim::SimTaskCallOp>(op) ||
           (call && !isInitializer(call));
  });
  DenseSet<Operation *> beforeProcesses;
  root.walk([&](sim::SimCallOp call) {
    if (isInitializer(call) && initialization.isSafeBefore(call))
      beforeProcesses.insert(symbols.lookup(call.getCallee()));
  });
  root.walk([&](sim::SimSpawnOp spawn) {
    auto function = symbols.lookup<sim::SimFuncOp>(spawn.getCallee());
    if (function && function.isPrivate() && uses.lookup(function) == 1 &&
        spawn->getParentRegion() == &root.getBody() &&
        llvm::all_of(exits, [&](Operation *exit) {
          return dominance.dominates(spawn.getOperation(), exit);
        }))
      instances.try_emplace(function, spawn);
  });
  // Freeze intraprocedural sparse facts before inspecting any call binding.
  handles.prepare(design);
  for (auto function : body.getOps<sim::SimFuncOp>())
    facts[function] = handles.derive(function);
  bool unknownWrite = false;
  for (auto function : body.getOps<sim::SimFuncOp>()) {
    auto &derived = facts[function];
    bool process = isProcess(function.getEntryKind());
    function.walk([&](Operation *op) {
      if (auto driver = dyn_cast<sim::SimContextDriverOp>(op))
        ++driverHandles[driver.getId()];
      if (op == function ||
          isa<sim::SimReturnOp, cf::BranchOp, cf::CondBranchOp, cf::SwitchOp>(
              op))
        return;
      bool wait = sim::isSuspensionOp(op);
      bool reads = !process && isa<sim::SimRefLoadOp>(op);
      // A wait for a change is kept with its process. A sampled value is the
      // one from before the time slot (16.5.1), which no run can change.
      // Every other use may see each value that the variable takes.
      if (wait || reads || isa<sim::SimObserverBindOp>(op) ||
          (!isMemoryEffectFree(op) &&
           !isa<sim::SimRefLoadOp, sim::SimRefStoreOp, sim::SimSampledReadOp>(
               op)))
        for (auto [index, operand] : llvm::enumerate(op->getOperands())) {
          if (!isa<sim::RefType>(operand.getType()))
            continue;
          auto found = derived.find(operand);
          if (found != derived.end() &&
              found->second.resource == Resource::Local)
            continue;
          if (found == derived.end() || !found->second.descriptor) {
            // The caller of the function passes the variable to it, which is
            // a use there.
            if (found == derived.end() || !found->second.formal ||
                !function.isPrivate() || openBindings.contains(function))
              unknownObserver = true;
            continue;
          }
          if (process &&
              isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp>(op)) {
            changeWaits[*found->second.descriptor].emplace_back(op,
                                                                found->second);
            continue;
          }
          if (auto spawn = dyn_cast<sim::SimSpawnOp>(op)) {
            auto callee = symbols.lookup<sim::SimFuncOp>(spawn.getCallee());
            if (callee && !callee.isExternal() &&
                index < callee.getNumArguments()) {
              const HandleFacts &inner = facts[callee];
              auto formal = inner.find(callee.getArgument(index));
              if (formal != inner.end() && formal->second == found->second)
                continue;
            }
          }
          observed.insert(*found->second.descriptor);
        }
      bool call = isa<sim::SimCallOp, sim::SimTaskCallOp>(op);
      auto spawn = dyn_cast<sim::SimSpawnOp>(op);
      if (!call && !spawn &&
          (isMemoryEffectFree(op) ||
           isa<sim::SimRefLoadOp, sim::SimSampledReadOp>(op) || wait))
        return;
      if (call || spawn) {
        StringRef name = spawn ? spawn.getCallee()
                         : isa<sim::SimCallOp>(op)
                             ? cast<sim::SimCallOp>(op).getCallee()
                             : cast<sim::SimTaskCallOp>(op).getCallee();
        auto callee = symbols.lookup<sim::SimFuncOp>(name);
        unknownWrite |= !callee || callee.isExternal();
      } else if (auto effects = dyn_cast<MemoryEffectOpInterface>(op)) {
        SmallVector<MemoryEffects::EffectInstance> effectList;
        effects.getEffects(effectList);
        for (const auto &effect : effectList) {
          if (!isa<MemoryEffects::Write, MemoryEffects::Free>(
                  effect.getEffect()))
            continue;
          // Erased argument references, class dispatch and opaque effects
          // may reach canonical storage without an ordinary ref operand.
          if (effect.getResource() == SideEffects::DefaultResource::get())
            unknownWrite = true;
          if (!isa<sim::StorageResource>(effect.getResource()) ||
              isa<sim::SimRefStoreOp, sim::SimRefCopyOp,
                  sim::SimRefStoreProceduralPathOp, sim::SimContinuousUpdateOp>(
                  op))
            continue;
          bool localFree = isa<sim::SimRefReleaseOwnerOp>(op) &&
                           llvm::all_of(op->getOperands(), [&](Value value) {
                             auto fact = derived.find(value);
                             return fact != derived.end() &&
                                    fact->second.resource == Resource::Local;
                           });
          unknownWrite |= !localFree;
        }
      } else {
        unknownWrite = true;
      }
      // Pin the entire actual reference at synchronous call boundaries.
      // Private formal-only writes then add no new roots: every ingress to
      // that closed call graph is covered by a concrete actual or a local
      // allocation. Unknown joins and externally callable formals stay open.
      for (auto [index, operand] : llvm::enumerate(op->getOperands())) {
        if (!isa<sim::RefType>(operand.getType()))
          continue;
        auto found = derived.find(operand);
        if (found != derived.end() &&
            (found->second.resource == Resource::Local ||
             (!found->second.descriptor && found->second.formal &&
              function.isPrivate() && uses.lookup(function) &&
              !openBindings.contains(function))))
          continue;
        if (found == derived.end() || !found->second.descriptor) {
          unknownWrite = true;
          continue;
        }
        if (spawn) {
          auto callee = symbols.lookup<sim::SimFuncOp>(spawn.getCallee());
          if (callee && index < callee.getNumArguments()) {
            const HandleFacts &inner = facts[callee];
            auto formal = inner.find(callee.getArgument(index));
            if (formal != inner.end() && formal->second == found->second)
              continue;
          }
        }
        // The variable has this value before a process runs.
        if (isa<sim::SimRefStoreOp>(op) &&
            (beforeProcesses.contains(function) ||
             (function == root && initialization.isSafeBefore(op))))
          continue;
        writers[*found->second.descriptor].add(found->second.low,
                                               found->second.width, op);
      }
    });
  }
  for (auto &[descriptor, index] : writers)
    index.finish();
  valid = !unknownWrite;
}

bool StorageAccessInventory::hasMatchingBindings(
    sim::SimFuncOp function) const {
  sim::SimSpawnOp instance = getInstance(function);
  if (!instance || instance.getNumOperands() != function.getNumArguments())
    return false;
  const HandleFacts &outer = getFacts(root), &inner = getFacts(function);
  for (auto [actual, formal] :
       llvm::zip(instance.getOperands(), function.getArguments()))
    if (isa<sim::RefType, sim::NetType, sim::DriverType>(formal.getType())) {
      auto a = outer.find(actual), f = inner.find(formal);
      if (a == outer.end() || f == inner.end() || !(a->second == f->second))
        return false;
    }
  return true;
}

bool StorageAccessInventory::hasOtherWriter(
    uint64_t descriptor, uint64_t low, uint64_t width,
    llvm::function_ref<bool(Operation *)> own) const {
  auto found = writers.find(descriptor);
  return found != writers.end() &&
         found->second.any(low, width,
                           [&](uint64_t, uint64_t, Operation *writer) {
                             return !own(writer);
                           });
}

bool StorageAccessInventory::isWrittenApart(uint64_t descriptor, uint64_t low,
                                            uint64_t width) const {
  auto found = writers.find(descriptor);
  if (found == writers.end())
    return false;
  bool inside = false;
  bool across = found->second.any(
      low, width, [&](uint64_t first, uint64_t count, Operation *) {
        bool before = first < low;
        bool after = first + count > low + width;
        inside |= !before && !after;
        return before && after;
      });
  return inside && !across;
}
} // namespace talos::analysis
