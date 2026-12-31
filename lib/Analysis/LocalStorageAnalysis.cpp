//===- LocalStorageAnalysis.cpp - Private local storage -------------------===//

#include "talos/Analysis/LocalStorageAnalysis.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/DenseAnalysis.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Interfaces/ViewLikeInterface.h"
#include "talos/Analysis/OrderedDenseAnalysis.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;
namespace talos::analysis {

namespace {
/// The suspensions an invocation-scoped family must not be live across, each
/// anchored at its ancestor in the function body, or nullopt when the
/// function has no body. Coroutine lifetime constrains none.
std::optional<SmallVector<Operation *>>
invocationSuspensions(sim::SimFuncOp function,
                      LocalStorageAnalysis::Lifetime lifetime) {
  if (function.isExternal())
    return std::nullopt;
  llvm::SetVector<Operation *> anchors;
  if (lifetime == LocalStorageAnalysis::Lifetime::Invocation)
    function.walk([&](Operation *op) {
      if (sim::isSuspensionOp(op))
        anchors.insert(function.getBody().findAncestorOpInRegion(*op));
    });
  return SmallVector<Operation *>(anchors.begin(), anchors.end());
}

/// Whether a reference of `family` is live across one of `anchors`. A native
/// invocation's frame ends at a suspension, and the process may continue in
/// another execution tier from its canonical frame (LRM 6.21), so storage
/// that must survive one keeps the runtime lifetime. A family defined inside
/// an anchoring region operation is treated as crossing it.
bool crossesSuspension(const llvm::SetVector<Value> &family,
                       ArrayRef<Operation *> anchors, ValueLiveness &liveness) {
  for (Operation *anchor : anchors) {
    Block *block = anchor->getBlock();
    for (Value value : family) {
      Operation *definition = value.getDefiningOp();
      if (definition && anchor->isAncestor(definition))
        return true;
      bool liveBefore = definition && definition->getBlock() == block
                            ? definition->isBeforeInBlock(anchor)
                            : value.getParentBlock() == block ||
                                  liveness.isLiveIn(value, block);
      if (!liveBefore)
        continue;
      if (liveness.isLiveOut(value, block) ||
          llvm::any_of(value.getUsers(), [&](Operation *user) {
            Operation *ancestor = block->findAncestorOpInBlock(*user);
            return ancestor &&
                   (ancestor == anchor || anchor->isBeforeInBlock(ancestor));
          }))
        return true;
    }
  }
  return false;
}
/// The reference family of `allocation` if native local storage can hold it.
/// Forwarding facts are requested only when the family crosses a branch.
std::optional<llvm::SetVector<Value>>
localFamily(sim::SimRefAllocOp allocation, sim::SimFuncOp function,
            llvm::function_ref<const SemanticValueRootAnalysis &()> forwarding,
            bool passesToCalls = false) {
  Type type = allocation.getInitialValue().getType();
  auto width = sim::getProvenanceSpan(type);
  SmallVector<sim::ManagedHandleSlot> managed;
  if (!width || !*width || *width > UINT_MAX ||
      !sim::getManagedHandleSlots(type, managed) || !managed.empty())
    return std::nullopt;
  // Bound stack growth independently of the target's register width.
  if (*width > 32768)
    return std::nullopt;
  llvm::SetVector<Value> family;
  family.insert(allocation.getResult());
  for (size_t index = 0; index != family.size(); ++index) {
    Value reference = family[index];
    for (OpOperand &use : reference.getUses()) {
      Operation *user = use.getOwner();
      if (user->getParentOfType<sim::SimFuncOp>() != function)
        return std::nullopt;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(user)) {
        if (load.getReference() == reference)
          continue;
      } else if (passesToCalls && isa<sim::SimCallOp>(user)) {
        continue;
      } else if (auto release = dyn_cast<sim::SimRefReleaseOwnerOp>(user);
                 release &&
                 native::has<native::BytecodeOwnerRelease>(release)) {
        // Bytecode's own release of this storage ends its lifetime.
        continue;
      } else if (auto store = dyn_cast<sim::SimRefStoreOp>(user)) {
        if (store.getReference() == reference)
          continue;
      } else if (isa<sim::SimRefExtractOp, schedule::NativeWordViewOp,
                     sim::SimRefSubelementOp, sim::SimRefArrayElementOp>(
                     user)) {
        auto view = cast<ViewLikeOpInterface>(user);
        if (view.getViewSource() != reference)
          return std::nullopt;
        // Tagged unions need active-member checks. Partial dynamic bit
        // selections need clipping; neither may become an unchecked GEP.
        Type parent = cast<sim::RefType>(reference.getType()).getElementType();
        if (auto field = dyn_cast<sim::SimRefSubelementOp>(user))
          for (int64_t ordinal : field.getIndices()) {
            if (isa<sim::UnpackedUnionType>(parent))
              return std::nullopt;
            if (auto u = dyn_cast<sim::PackedUnionType>(parent);
                u && u.getIsTagged())
              return std::nullopt;
            parent = sim::getAggregateElementType(parent, ordinal);
          }
        family.insert(user->getResult(0));
        continue;
      } else if (auto branch = dyn_cast<BranchOpInterface>(user)) {
        if (!branch.getSuccessorBlockArgument(use.getOperandNumber()))
          return std::nullopt;
        bool forwarded = false;
        for (unsigned edge = 0; edge != user->getNumSuccessors(); ++edge) {
          auto operands = branch.getSuccessorOperands(edge);
          for (BlockArgument argument :
               user->getSuccessor(edge)->getArguments()) {
            unsigned ordinal = argument.getArgNumber();
            if (operands.isOperandProduced(ordinal) ||
                operands[ordinal] != reference)
              continue;
            if (forwarding().lookup(argument) != forwarding().lookup(reference))
              return std::nullopt;
            family.insert(argument);
            forwarded = true;
          }
        }
        if (forwarded)
          continue;
      }
      // Calls, captures, ownership transfers, reference PHIs and unknown
      // accessors retain the existing runtime lifetime implementation.
      return std::nullopt;
    }
  }
  return family;
}
} // namespace

LocalStorageAnalysis::LocalStorageAnalysis(sim::SimFuncOp function,
                                           Lifetime lifetime,
                                           bool passesToCalls)
    : function(function) {
  auto suspensions = invocationSuspensions(function, lifetime);
  if (!suspensions)
    return;
  SmallVector<sim::SimRefAllocOp> allocations;
  function.walk([&](sim::SimRefAllocOp allocation) {
    allocations.push_back(allocation);
  });
  if (allocations.empty())
    return;
  SemanticValueRootAnalysis forwarding(function);
  auto roots = [&]() -> const SemanticValueRootAnalysis & {
    return forwarding;
  };
  ValueLiveness liveness;
  for (sim::SimRefAllocOp allocation : allocations)
    if (auto family = localFamily(allocation, function, roots, passesToCalls);
        family && !crossesSuspension(*family, *suspensions, liveness))
      for (Value reference : *family)
        references.try_emplace(reference, allocation);
}

bool LocalStorageAnalysis::isLocal(sim::SimRefAllocOp allocation,
                                   Lifetime lifetime) {
  auto function = allocation->getParentOfType<sim::SimFuncOp>();
  if (!function)
    return false;
  auto suspensions = invocationSuspensions(function, lifetime);
  if (!suspensions)
    return false;
  std::optional<SemanticValueRootAnalysis> forwarding;
  auto family = localFamily(allocation, function,
                            [&]() -> const SemanticValueRootAnalysis & {
                              if (!forwarding)
                                forwarding.emplace(function);
                              return *forwarding;
                            });
  ValueLiveness liveness;
  return family && !crossesSuspension(*family, *suspensions, liveness);
}
namespace {
using Definitions = llvm::DenseSet<Value>;
class InitializationLattice final : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  Definitions initialized;
  ChangeResult merge(const Definitions &incoming) {
    if (!reachable) {
      reachable = true;
      initialized = incoming;
      return ChangeResult::Change;
    }
    SmallVector<Value> removed;
    for (Value value : initialized)
      if (!incoming.contains(value))
        removed.push_back(value);
    for (Value value : removed)
      initialized.erase(value);
    return removed.empty() ? ChangeResult::NoChange : ChangeResult::Change;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const InitializationLattice &>(rhs);
    return other.reachable ? merge(other.initialized) : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override { os << initialized.size(); }
};
class InitializationDataflow final
    : public OrderedDenseForwardDataFlowAnalysis<InitializationLattice> {
public:
  InitializationDataflow(DataFlowSolver &solver, const Definitions &recreated,
                         const SemanticValueRootAnalysis &roots)
      : OrderedDenseForwardDataFlowAnalysis(solver), recreated(recreated),
        roots(roots) {}
  LogicalResult visitOperation(Operation *operation,
                               const InitializationLattice &before,
                               InitializationLattice *after) override {
    if (!before.reachable)
      return success();
    Definitions next = before.initialized;
    if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
      Value root = roots.lookup(store.getReference());
      if (recreated.contains(root))
        next.insert(root);
    } else if (auto allocation = dyn_cast<sim::SimRefAllocOp>(operation)) {
      // A recreated allocation's initializer has no relation to its previous
      // activation. In a loop each new allocation also starts a new lifetime.
      next.erase(allocation.getResult());
    }
    propagateIfChanged(after, after->merge(next));
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const InitializationLattice &before,
                                    InitializationLattice *after) override {
    // Closed reference families cannot be accessed by a callee.
    (void)visitOperation(call, before, after);
  }

private:
  void setToEntryState(InitializationLattice *state) override {
    propagateIfChanged(state, state->merge(Definitions{}));
  }
  const Definitions &recreated;
  const SemanticValueRootAnalysis &roots;
};

// Each bit names the memory version observed by a load. A version remains
// available only if every executable path preserves its backing storage.
// Testing availability at uses is sufficient; a write after the last use
// cannot create a read-after-write conflict and needs no snapshot.
class SnapshotLattice final : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  llvm::BitVector available;
  ChangeResult merge(const llvm::BitVector &incoming) {
    if (!reachable) {
      reachable = true;
      available = incoming;
      return ChangeResult::Change;
    }
    llvm::BitVector next = available;
    next &= incoming;
    if (next == available)
      return ChangeResult::NoChange;
    available = std::move(next);
    return ChangeResult::Change;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const SnapshotLattice &>(rhs);
    return other.reachable ? merge(other.available) : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override { os << available.count(); }
};
class SnapshotDataflow final
    : public OrderedDenseForwardDataFlowAnalysis<SnapshotLattice> {
public:
  SnapshotDataflow(DataFlowSolver &solver, ArrayRef<sim::SimRefLoadOp> loads,
                   const LocalStorageAnalysis &locals)
      : OrderedDenseForwardDataFlowAnalysis(solver), locals(locals) {
    for (auto [index, operation] : llvm::enumerate(loads)) {
      auto load = operation;
      definitions.try_emplace(load, index);
      sources.push_back(locals.lookup(load.getReference()));
    }
  }
  LogicalResult visitOperation(Operation *op, const SnapshotLattice &before,
                               SnapshotLattice *after) override {
    if (!before.reachable)
      return success();
    llvm::BitVector next = before.available;
    next.reset(getKills(op));
    if (auto definition = definitions.find(op); definition != definitions.end())
      next.set(definition->second);
    propagateIfChanged(after, after->merge(next));
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const SnapshotLattice &before,
                                    SnapshotLattice *after) override {
    (void)visitOperation(call, before, after);
  }
  void visitRegionBranchControlFlowTransfer(RegionBranchOpInterface branch,
                                            std::optional<unsigned>,
                                            std::optional<unsigned>,
                                            const SnapshotLattice &before,
                                            SnapshotLattice *after) override {
    // A region operation's own effects may occur on entry or exit. Nested
    // effects are propagated independently through the region interfaces.
    (void)visitOperation(branch, before, after);
  }
  const llvm::BitVector &getKills(Operation *op) {
    auto [entry, inserted] = kills.try_emplace(op, sources.size());
    if (!inserted)
      return entry->second;
    auto &result = entry->second;
    if (op->getNumRegions() && !isa<RegionBranchOpInterface>(op)) {
      // Without a region control-flow contract, even a private reference can
      // be captured and modified by the opaque body.
      result.set();
      return result;
    }
    auto invalidate = [&](Value reference) {
      auto target = reference ? locals.lookup(reference) : sim::SimRefAllocOp{};
      for (auto [index, source] : llvm::enumerate(sources))
        if (source ? source == target : !target)
          result.set(index);
    };
    // A class property is no variable's storage.
    if (isa<sim::SimManagedStoreOp, sim::SimManagedElementStoreOp>(op))
      return result;
    SmallVector<MemoryEffects::EffectInstance> effects;
    if (auto interface = dyn_cast<MemoryEffectOpInterface>(op)) {
      interface.getEffects(effects);
    } else if (op->hasTrait<OpTrait::HasRecursiveMemoryEffects>() &&
               isa<RegionBranchOpInterface>(op)) {
      // Region interfaces propagate the effects of the nested operations.
      return result;
    } else if (isMemoryEffectFree(op)) {
      return result;
    } else {
      // Closed private families cannot be reached by unknown callees.
      invalidate({});
      return result;
    }
    for (const auto &effect : effects) {
      if (isa<MemoryEffects::Write, MemoryEffects::Free>(effect.getEffect()))
        invalidate(effect.getValue());
      else if (isa<MemoryEffects::Allocate>(effect.getEffect())) {
        // Re-entering an allocation in a loop begins a new storage lifetime.
        if (Value value = effect.getValue(); value && locals.lookup(value))
          invalidate(value);
      }
    }
    return result;
  }

private:
  void setToEntryState(SnapshotLattice *state) override {
    propagateIfChanged(state, state->merge(llvm::BitVector(sources.size())));
  }
  const LocalStorageAnalysis &locals;
  SmallVector<sim::SimRefAllocOp> sources;
  DenseMap<Operation *, unsigned> definitions;
  DenseMap<Operation *, llvm::BitVector> kills;
};
} // namespace

DenseSet<Value> LocalStorageAnalysis::getBorrowableLoads(
    ArrayRef<sim::SimRefLoadOp> loads,
    llvm::function_ref<bool(Operation *)> isPartInPlace) const {
  DenseSet<Value> borrowed;
  if (loads.empty())
    return borrowed;
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  auto *analysis = solver.load<SnapshotDataflow>(loads, *this);
  if (failed(solver.initializeAndRun(function)))
    return borrowed;
  for (auto [index, operation] : llvm::enumerate(loads)) {
    auto load = operation;
    SmallVector<Operation *> users(load->getUsers());
    for (size_t next = 0; next != users.size(); ++next)
      if (isPartInPlace && isPartInPlace(users[next]))
        llvm::append_range(users, users[next]->getUsers());
    if (llvm::all_of(users, [&, &index = index](Operation *user) {
          // Only consumers that copy can accept borrowed memory; calls,
          // returns and SSA forwarding need a separate ownership contract.
          if (user->hasTrait<OpTrait::IsTerminator>() ||
              isa<CallOpInterface>(user) || user->getNumRegions() != 0)
            return false;
          auto *state = solver.lookupState<SnapshotLattice>(
              solver.getProgramPointBefore(user));
          // Another consumer copies the value before it has any effect.
          bool mayOverlap = isa<sim::SimRefAllocOp, sim::SimRefStoreOp>(user);
          return state &&
                 (!state->reachable ||
                  (state->available.test(index) &&
                   !(mayOverlap && analysis->getKills(user).test(index))));
        }))
      borrowed.insert(load.getResult());
  }
  return borrowed;
}

bool LocalStorageAnalysis::areResetBeforeReads(
    ArrayRef<sim::SimRefAllocOp> allocations) const {
  if (allocations.empty())
    return true;
  Definitions recreated;
  for (sim::SimRefAllocOp allocation : allocations) {
    if (!lookup(allocation.getResult()))
      return false;
    recreated.insert(allocation.getResult());
  }
  SemanticValueRootAnalysis roots(function);
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<InitializationDataflow>(recreated, roots);
  if (failed(solver.initializeAndRun(function)))
    return false;
  return !function
              ->walk([&](sim::SimRefLoadOp load) {
                auto allocation = lookup(load.getReference());
                if (!allocation || !recreated.contains(allocation.getResult()))
                  return WalkResult::advance();
                auto *state = solver.lookupState<InitializationLattice>(
                    solver.getProgramPointBefore(load));
                if (!state || (state->reachable && !state->initialized.contains(
                                                       allocation.getResult())))
                  return WalkResult::interrupt();
                return WalkResult::advance();
              })
              .wasInterrupted();
}
} // namespace talos::analysis
