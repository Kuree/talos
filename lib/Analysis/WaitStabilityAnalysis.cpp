//===- WaitStabilityAnalysis.cpp - Stable wait receivers ------------------===//

#include "talos/Analysis/WaitStabilityAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/IR/SymbolTable.h"

using namespace mlir;

namespace talos::analysis {
namespace {

/// No path yet, one launching process, or several (null). A fork inherits
/// its launcher's identity, but neither side is still in serial setup.
struct Phase {
  std::optional<Operation *> origin;
  bool late = false;

  void merge(Phase other) {
    if (!origin)
      origin = other.origin;
    else if (other.origin && origin != other.origin)
      origin = nullptr;
    late |= other.late;
  }
};

class Incoming final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  Phase phase;
  void print(raw_ostream &os) const override { os << "late=" << phase.late; }
};

/// A spawn inside even an ordinary function can end its caller's setup
/// (IEEE 1800-2023 9.3.2, 13.4.4). This summary is independent of the caller.
class MayInterrupt final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  bool interrupts = false;
  void print(raw_ostream &os) const override { os << interrupts; }
};

struct Calls {
  DenseMap<Operation *, SmallVector<Block *, 1>> targets;
  DenseMap<Block *, Phase> seeds;

  void build(sim::SimDesignOp design, SymbolTable &table, SymbolUsers &users) {
    ClassDispatchAnalysis dispatch(design);
    for (auto fn : design.getOps<sim::SimFuncOp>()) {
      if (fn.isExternal())
        continue;
      Block *entry = &fn.getBody().front();
      auto kind = fn.getEntryKind();
      auto uses = users.getUsers(fn);
      if (kind == sim::EntryKind::RootInitializer)
        seeds[entry] = {fn, false};
      else if (kind == sim::EntryKind::Initial && uses.empty())
        seeds[entry] = {fn, false};
      else if ((!fn.isPrivate() && kind != sim::EntryKind::Initial) ||
               dpi::has<dpi::Export>(fn) || dpi::has<dpi::ExportBody>(fn) ||
               kind == sim::EntryKind::Observer)
        seeds[entry] = {nullptr, true};

      for (Operation *user : uses) {
        if (isa<sim::SimClassDeclOp, sim::SimClassMethodDeclOp,
                sim::SimClassDispatchTargetsOp>(user))
          continue;
        if (isa<sim::SimSpawnOp>(user) && kind == sim::EntryKind::Initial) {
          auto parent = user->getParentOfType<sim::SimFuncOp>();
          bool once =
              uses.size() == 1 && parent &&
              parent.getEntryKind() == sim::EntryKind::RootInitializer &&
              user->getBlock()->isEntryBlock();
          seeds[entry] = once ? Phase{fn, false} : Phase{nullptr, true};
          continue;
        }
        if (isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp,
                sim::SimSpawnOp>(user) &&
            user->getAttrOfType<FlatSymbolRefAttr>("callee") ==
                FlatSymbolRefAttr::get(fn))
          targets[user].push_back(entry);
        else
          seeds[entry] = {nullptr, true};
      }
      // Include every override, also in other specializations (8.20, 8.25).
      auto addVirtual = [&](auto call, bool task) {
        auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
        for (auto method : dispatch.compatibleImplementations(
                 dispatch.lookup(type), call.getSlot(), call.getSignatureId(),
                 task)) {
          auto target =
              table.lookup<sim::SimFuncOp>(*method.getImplementation());
          if (target && !target.isExternal())
            targets[call].push_back(&target.getBody().front());
        }
      };
      fn.walk(
          [&](sim::SimClassVirtualCallOp call) { addVirtual(call, false); });
      fn.walk(
          [&](sim::SimClassVirtualTaskCallOp call) { addVirtual(call, true); });
    }
  }
};

class SetupFlow final : public DataFlowAnalysis {
public:
  SetupFlow(DataFlowSolver &solver, const Calls &calls,
            DenseMap<Operation *, Phase> &before)
      : DataFlowAnalysis(solver), calls(calls), before(before) {}

  LogicalResult initialize(Operation *top) override {
    for (auto [entry, phase] : calls.seeds)
      send(entry, phase);
    for (auto fn : cast<sim::SimDesignOp>(top).getOps<sim::SimFuncOp>())
      for (Block &block : fn.getBody())
        transfer(getProgramPointBefore(&block));
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    transfer(point);
    return success();
  }

private:
  void send(Block *block, Phase phase) {
    auto *state = getOrCreate<Incoming>(getProgramPointBefore(block));
    Phase old = state->phase;
    state->phase.merge(phase);
    if (state->phase.origin != old.origin || state->phase.late != old.late)
      propagateIfChanged(state, ChangeResult::Change);
  }

  void transfer(ProgramPoint *point) {
    Block *block = point->getBlock();
    Phase phase = getOrCreateFor<Incoming>(point, point)->phase;
    bool interrupts = false;
    for (Operation &op : *block) {
      if (isa<sim::SimRefStoreOp, sim::SimManagedStoreOp,
              sim::SimArgumentRefStoreOp, sim::SimVirtualInterfaceScopeOp>(op))
        before[&op] = phase;
      bool spawn = isa<sim::SimSpawnOp>(op);
      bool barrier =
          spawn || sim::isSuspensionOp(&op) ||
          isa<sim::SimDPICallOp, sim::SimProcessControlOp, sim::SimCallOp,
              sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp>(op);
      if (auto it = calls.targets.find(&op); it != calls.targets.end()) {
        barrier = spawn;
        for (Block *target : it->second) {
          Phase next = phase;
          next.late |= spawn;
          send(target, next);
          barrier |=
              getOrCreateFor<MayInterrupt>(point, getProgramPointBefore(target))
                  ->interrupts;
        }
      }
      interrupts |= barrier;
      phase.late |= barrier;
    }
    if (interrupts) {
      Block *entry = &block->getParent()->front();
      auto *summary = getOrCreate<MayInterrupt>(getProgramPointBefore(entry));
      if (!summary->interrupts) {
        summary->interrupts = true;
        propagateIfChanged(summary, ChangeResult::Change);
      }
    }
    for (Block *successor : block->getSuccessors())
      send(successor, phase);
  }

  const Calls &calls;
  DenseMap<Operation *, Phase> &before;
};

/// Index the roots from which aliases can be made. Inherited statics use the
/// declaring storage descriptor. Instance properties share a field symbol
/// across all objects, including ones constructed later (8.9, 8.13, 8.25).
class Cells {
public:
  Cells(sim::SimDesignOp design, SymbolTable &table, SymbolUsers &users,
        const DenseMap<Operation *, Phase> &before)
      : table(table), users(users), before(before), writes(table) {
    for (auto fn : design.getOps<sim::SimFuncOp>()) {
      if (fn.isExternal())
        continue;
      for (auto arg : fn.getArguments())
        if (auto id = sim::getCapturedDescriptor(fn, arg.getArgNumber()))
          if (isa<sim::RefType>(arg.getType()))
            storage[*id].push_back(arg);
      fn.walk([&](sim::SimContextStorageOp op) {
        storage[op.getId()].push_back(op);
      });
      fn.walk([&](sim::SimClassFieldRefOp op) {
        fields[op.getField()].push_back(op);
      });
    }
    forEachWriteWithoutReference(
        design, [&](Operation *, auto kind, uint64_t id) {
          if (kind == schedule::ComputeResourceKind::Storage)
            opaque.insert(id);
        });
  }

  bool stable(sim::SimVirtualInterfaceScopeOp scope) {
    Operation *origin = before.lookup(scope).origin.value_or(nullptr);
    Value receiver = scope.getInput();
    while (true) {
      if (auto load = receiver.getDefiningOp<sim::SimManagedLoadOp>()) {
        auto field =
            load.getReference().getDefiningOp<sim::SimClassFieldRefOp>();
        if (!field)
          return false;
        auto decl = table.lookup<sim::SimClassFieldDeclOp>(field.getField());
        if (!decl || decl.getIsWeak() ||
            !stableUses(fields[field.getField()], origin))
          return false;
        receiver = field.getObject();
        continue;
      }
      if (auto load = receiver.getDefiningOp<sim::SimRefLoadOp>()) {
        Value ref = load.getReference();
        if (ref.getDefiningOp<sim::SimRefAllocOp>())
          return stableUses({ref}, origin);
        auto id = descriptor(ref);
        return id && !opaque.contains(*id) && stableUses(storage[*id], origin);
      }
      // A by-value SSA capture cannot be assigned. A writable copy has
      // storage and must pass the alias check above (13.5.1).
      if (auto arg = dyn_cast<BlockArgument>(receiver))
        return arg.getOwner()->isEntryBlock() &&
               isa<sim::SimFuncOp>(arg.getOwner()->getParentOp());
      return receiver.getDefiningOp<sim::SimVirtualInterfaceBindOp>() ||
             receiver.getDefiningOp<sim::SimClassAllocOp>();
    }
  }

private:
  std::optional<uint64_t> descriptor(Value ref) {
    if (auto storage = ref.getDefiningOp<sim::SimContextStorageOp>())
      return storage.getId();
    auto arg = dyn_cast<BlockArgument>(ref);
    if (!arg || !arg.getOwner()->isEntryBlock())
      return std::nullopt;
    auto fn = dyn_cast<sim::SimFuncOp>(arg.getOwner()->getParentOp());
    if (!fn)
      return std::nullopt;
    unsigned i = arg.getArgNumber();
    auto id = sim::getCapturedDescriptor(fn, i);
    // Metadata alone doesn't prove that the caller passed this cell.
    for (Operation *user : users.getUsers(fn)) {
      if (!isa<sim::SimSpawnOp, sim::SimCallOp, sim::SimTaskCallOp>(user) ||
          i >= user->getNumOperands())
        return std::nullopt;
      auto actual =
          user->getOperand(i).getDefiningOp<sim::SimContextStorageOp>();
      if (!actual || actual.getId() != id)
        return std::nullopt;
    }
    return id;
  }

  bool stableUses(ArrayRef<Value> roots, Operation *origin) {
    DenseSet<Value> seen;
    SmallVector<Value> pending(roots);
    while (!pending.empty()) {
      Value current = pending.pop_back_val();
      if (!seen.insert(current).second)
        continue;
      for (OpOperand &use : current.getUses()) {
        Operation *op = use.getOwner();
        if (isa<sim::SimManagedWatchOp, sim::SimManagedLoadOp>(op))
          continue;
        if (isa<sim::SimRefStoreOp, sim::SimManagedStoreOp,
                sim::SimArgumentRefStoreOp>(op) &&
            use.getOperandNumber() == 1) {
          Phase phase = before.lookup(op);
          Operation *writer = phase.origin.value_or(nullptr);
          if (!writer || phase.late ||
              (writer != origin &&
               cast<sim::SimFuncOp>(writer).getEntryKind() !=
                   sim::EntryKind::RootInitializer))
            return false;
          continue;
        }
        // Follow ref bindings even at a bound formal (13.5.2). A queued
        // assignment can commit after the prefix ends (10.4.2). Only the
        // blocking stores above have a known completion point.
        if (llvm::any_of(op->getResultTypes(),
                         llvm::IsaPred<sim::ManagedRefType>))
          return false;
        if (writes.visitUse(use, [&](Value next) { pending.push_back(next); }))
          return false;
      }
    }
    return true;
  }

  SymbolTable &table;
  SymbolUsers &users;
  const DenseMap<Operation *, Phase> &before;
  ReferenceWriteAnalysis writes;
  DenseMap<uint64_t, SmallVector<Value>> storage;
  llvm::StringMap<SmallVector<Value>> fields;
  DenseSet<uint64_t> opaque;
};
} // namespace

WaitStabilityAnalysis::WaitStabilityAnalysis(sim::SimDesignOp design) {
  SymbolTableCollection tables;
  SymbolUsers users;
  if (failed(users.build(tables, design)))
    return;
  auto &table = tables.getSymbolTable(design);
  Calls calls;
  calls.build(design, table, users);
  DenseMap<Operation *, Phase> before;
  DataFlowSolver solver;
  solver.load<SetupFlow>(calls, before);
  if (failed(solver.initializeAndRun(design)))
    return;
  Cells cells(design, table, users, before);
  design.walk([&](sim::SimVirtualInterfaceScopeOp scope) {
    if (cells.stable(scope))
      stable.insert(scope.getInput());
  });
}

} // namespace talos::analysis
