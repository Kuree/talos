//===- WaitStabilityAnalysis.cpp - Stable wait receivers ------------------===//

#include "talos/Analysis/WaitStabilityAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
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

  Operation *root() const { return origin.value_or(nullptr); }

  bool initializes() const {
    return !late && root() &&
           cast<sim::SimFuncOp>(root()).getEntryKind() ==
               sim::EntryKind::RootInitializer;
  }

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
  DenseMap<Operation *, SmallVector<Operation *, 1>> callers;

  void build(sim::SimDesignOp design, SymbolTable &table, SymbolUsers &users,
             const ClassDispatchAnalysis &dispatch) {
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
    for (auto &[call, entries] : targets)
      for (Block *entry : entries)
        callers[entry->getParentOp()].push_back(call);
  }

  static bool repeats(Block *block) {
    return llvm::any_of(block->getSuccessors(), [&](Block *next) {
      return next == block || next->isReachable(block);
    });
  }

  /// One invocation from a single initial, also through calls and spawns.
  bool once(Operation *op, Operation *initial) const {
    if (!initial)
      return false;
    DenseSet<Operation *> seen;
    while (seen.insert(op).second) {
      if (repeats(op->getBlock()))
        return false;
      auto fn = op->getParentOfType<sim::SimFuncOp>();
      if (fn == initial)
        return true;
      auto it = callers.find(fn);
      if (it == callers.end() || it->second.size() != 1)
        return false;
      op = it->second.front();
    }
    return false;
  }

  /// Project all paths to the operations in the launching initial. For a
  /// writer, return the point by which the write has completed. Each spawn
  /// on its path must be joined, even in a synchronous call (9.3.2, 13.4.4).
  SmallVector<Operation *> sites(Operation *op, Operation *initial,
                                 bool writer) const {
    SmallVector<Operation *> result, pending{op};
    DenseSet<Operation *> seen;
    while (!pending.empty()) {
      Operation *site = pending.pop_back_val();
      if (!seen.insert(site).second)
        continue;
      if (writer)
        if (auto spawn = dyn_cast<sim::SimSpawnOp>(site)) {
          auto join = dyn_cast<sim::SimSuspendJoinOp>(
              site->getBlock()->getTerminator());
          if (!join || join.getKind() != sim::JoinKind::All ||
              !llvm::is_contained(join.getProcesses(), spawn.getProcess()))
            return {};
          site = join;
        }
      auto fn = site->getParentOfType<sim::SimFuncOp>();
      if (fn == initial)
        result.push_back(site);
      else {
        auto it = callers.find(fn);
        if (it == callers.end())
          return {};
        llvm::append_range(pending, it->second);
      }
    }
    return result;
  }

  /// The reader can outlive its launch. Even a second iteration of the
  /// launching loop must not be able to write the cell afterwards.
  bool ordered(Operation *store, Operation *read, Operation *initial) const {
    auto writers = sites(store, initial, true);
    auto readers = sites(read, initial, false);
    if (writers.empty() || readers.empty())
      return false;
    // Both phases can live in a task called once by the initial. Compare
    // them there only if no other invocation can reach either site.
    if (writers.size() == 1 && writers == readers) {
      Operation *call = writers.front();
      auto it = targets.find(call);
      if (it == targets.end() || it->second.size() != 1 ||
          repeats(call->getBlock()))
        return false;
      Operation *callee = it->second.front()->getParentOp();
      return callers.at(callee).size() == 1 && ordered(store, read, callee);
    }
    for (Operation *launch : readers)
      for (Operation *done : writers) {
        // This proof orders distinct activations. The serial rule handles
        // a store and a selection local to the same process.
        if (launch == read && done == store)
          return false;
        Block *block = launch->getBlock();
        if (block == done->getBlock()) {
          if (!done->isBeforeInBlock(launch) || repeats(block))
            return false;
        } else if (block->isReachable(done->getBlock()))
          return false;
      }
    return true;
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
        const Calls &calls, const DenseMap<Operation *, Phase> &before)
      : table(table), users(users), calls(calls), before(before),
        writes(table) {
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
    Value receiver = scope.getInput();
    while (true) {
      if (auto load = receiver.getDefiningOp<sim::SimManagedLoadOp>()) {
        auto field =
            load.getReference().getDefiningOp<sim::SimClassFieldRefOp>();
        if (!field)
          return false;
        auto decl = table.lookup<sim::SimClassFieldDeclOp>(field.getField());
        if (!decl || decl.getIsWeak() ||
            !stableUses(fields[field.getField()], scope, true))
          return false;
        receiver = field.getObject();
        continue;
      }
      if (auto load = receiver.getDefiningOp<sim::SimRefLoadOp>()) {
        Value ref = load.getReference();
        if (ref.getDefiningOp<sim::SimRefAllocOp>())
          return stableUses({ref}, scope);
        auto id = descriptor(ref);
        return id && !opaque.contains(*id) && stableUses(storage[*id], scope);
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

  bool stableUses(ArrayRef<Value> roots, Operation *scope, bool field = false) {
    Operation *origin = before.lookup(scope).root();
    SmallVector<Operation *> stores;
    DenseSet<Value> seen;
    SmallVector<Value> pending(roots);
    while (!pending.empty()) {
      Value current = pending.pop_back_val();
      if (!seen.insert(current).second)
        continue;
      for (OpOperand &use : current.getUses()) {
        Operation *op = use.getOwner();
        if (isa<sim::SimManagedWatchOp, sim::SimManagedLoadOp,
                sim::SimContainerNotifyOwnerOp>(op))
          continue;
        if (isa<sim::SimRefStoreOp, sim::SimManagedStoreOp,
                sim::SimArgumentRefStoreOp>(op) &&
            use.getOperandNumber() == 1) {
          // Default construction can explicitly write null before any
          // initial starts (6.8). Such a store cannot supply a binding.
          if (before.lookup(op).initializes() &&
              isa_and_nonnull<sim::SimVirtualInterfaceNullOp,
                              sim::SimClassNullOp>(
                  op->getOperand(0).getDefiningOp()))
            continue;
          stores.push_back(op);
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
    // A class property starts null. Even a shallow copy cannot contain
    // a non-null link before the sole assignment in the entire design.
    // The original scope check still diagnoses a premature read (25.9).
    if (field && stores.size() == 1 &&
        calls.once(stores.front(), before.lookup(stores.front()).root()))
      return true;
    return llvm::all_of(stores, [&](Operation *op) {
      Phase phase = before.lookup(op);
      return phase.initializes() ||
             (origin && phase.root() == origin &&
              (!phase.late || calls.ordered(op, scope, origin)));
    });
  }

  SymbolTable &table;
  SymbolUsers &users;
  const Calls &calls;
  const DenseMap<Operation *, Phase> &before;
  ReferenceWriteAnalysis writes;
  DenseMap<uint64_t, SmallVector<Value>> storage;
  llvm::StringMap<SmallVector<Value>> fields;
  DenseSet<uint64_t> opaque;
};

/// A captured class handle lives in a retained frame cell when every spawn
/// supplies an automatic allocation, possibly through other forks (6.21).
/// A capture attribute alone says nothing about the actual storage.
class AutomaticCell final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  bool proved = false;
  void print(raw_ostream &os) const override { os << proved; }
};

class CaptureFlow final : public DataFlowAnalysis {
public:
  CaptureFlow(DataFlowSolver &solver, const SymbolUsers &users)
      : DataFlowAnalysis(solver), users(users) {}

  LogicalResult initialize(Operation *top) override {
    for (auto fn : cast<sim::SimDesignOp>(top).getOps<sim::SimFuncOp>())
      if (fn.getEntryKind() == sim::EntryKind::Fork && fn.isPrivate() &&
          !fn.isExternal() && !dpi::has<dpi::Export>(fn) &&
          !dpi::has<dpi::ExportBody>(fn))
        if (failed(visit(getProgramPointBefore(&fn.getBody().front()))))
          return failure();
    return success();
  }

  LogicalResult visit(ProgramPoint *point) override {
    auto fn = cast<sim::SimFuncOp>(point->getBlock()->getParentOp());
    auto sites = users.getUsers(fn);
    if (sites.empty())
      return success();
    for (BlockArgument arg : fn.getArguments()) {
      auto ref = dyn_cast<sim::RefType>(arg.getType());
      if (!ref || !isa<sim::ClassHandleType>(ref.getElementType()))
        continue;
      auto *cell = getOrCreate<AutomaticCell>(arg);
      if (!cell->proved && llvm::all_of(sites, [&](Operation *site) {
            return automaticActual(point, fn, arg, site);
          })) {
        cell->proved = true;
        propagateIfChanged(cell, ChangeResult::Change);
      }
    }
    return success();
  }

private:
  bool automaticActual(ProgramPoint *point, sim::SimFuncOp fn,
                       BlockArgument arg, Operation *site) {
    auto spawn = dyn_cast<sim::SimSpawnOp>(site);
    auto caller = site->getParentOfType<sim::SimFuncOp>();
    if (!spawn || !caller || spawn.getCallee() != fn.getSymName() ||
        arg.getArgNumber() >= spawn.getNumOperands())
      return false;
    Value actual = spawn.getOperand(arg.getArgNumber());
    auto cached = facts.try_emplace(caller);
    if (cached.second)
      cached.first->second = deriveHandleFacts(caller);
    auto fact = cached.first->second.lookup(actual);
    if (fact.dynamic || fact.low || fact.width != fact.rootWidth ||
        actual.getType() != arg.getType())
      return false;
    if (fact.resource == schedule::ComputeResourceKind::Local)
      return true;
    if (!fact.formal || *fact.formal >= caller.getNumArguments())
      return false;
    Value forwarded = caller.getArgument(*fact.formal);
    return forwarded.getType() == arg.getType() &&
           getOrCreateFor<AutomaticCell>(point, forwarded)->proved;
  }

  const SymbolUsers &users;
  DenseMap<Operation *, HandleFacts> facts;
};
} // namespace

AutomaticCaptureAnalysis::AutomaticCaptureAnalysis(sim::SimDesignOp design) {
  SymbolTableCollection tables;
  SymbolUsers users;
  if (failed(users.build(tables, design)))
    return;
  DataFlowSolver solver;
  solver.load<CaptureFlow>(users);
  if (failed(solver.initializeAndRun(design)))
    return;
  for (auto fn : design.getOps<sim::SimFuncOp>())
    if (fn.getEntryKind() == sim::EntryKind::Fork && !fn.isExternal())
      for (Value arg : fn.getArguments())
        if (auto *state = solver.lookupState<AutomaticCell>(arg);
            state && state->proved)
          cells.insert(arg);
}

WaitStabilityAnalysis::WaitStabilityAnalysis(sim::SimDesignOp design) {
  ClassDispatchAnalysis dispatch(design);
  analyze(design, dispatch);
}

WaitStabilityAnalysis::WaitStabilityAnalysis(sim::SimDesignOp design,
                                             AnalysisManager &am) {
  analyze(design, am.getAnalysis<ClassDispatchAnalysis, sim::SimDesignOp>());
}

bool WaitStabilityAnalysis::isInvalidated(
    const AnalysisManager::PreservedAnalyses &pa) const {
  return !pa.isPreserved<WaitStabilityAnalysis>() ||
         !pa.isPreserved<ClassDispatchAnalysis>();
}

void WaitStabilityAnalysis::analyze(sim::SimDesignOp design,
                                    const ClassDispatchAnalysis &dispatch) {
  SymbolTableCollection tables;
  SymbolUsers users;
  if (failed(users.build(tables, design)))
    return;
  auto &table = tables.getSymbolTable(design);
  Calls calls;
  calls.build(design, table, users, dispatch);
  DenseMap<Operation *, Phase> before;
  DataFlowSolver solver;
  solver.load<SetupFlow>(calls, before);
  if (failed(solver.initializeAndRun(design)))
    return;
  Cells cells(design, table, users, calls, before);
  design.walk([&](sim::SimVirtualInterfaceScopeOp scope) {
    if (cells.stable(scope))
      stable.insert(scope.getInput());
  });
}

} // namespace talos::analysis
