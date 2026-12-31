//===- ProcessWriteAnalysis.cpp - Which process writes what ---------------===//

#include "talos/Analysis/ProcessWriteAnalysis.h"
#include "talos/Analysis/SymbolUses.h"
#include "talos/Dialect/DPI/DPIDialect.h"

#include "mlir/Analysis/DataFlowFramework.h"

using namespace mlir;

namespace talos::analysis {
namespace {
using Resource = schedule::ComputeResourceKind;

/// No caller known yet, one process, or several (null).
class Runner final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  std::optional<Operation *> process;

  ChangeResult merge(std::optional<Operation *> other) {
    if (!other || process == other || (process && !*process))
      return ChangeResult::NoChange;
    process = process ? nullptr : *other;
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override {
    if (!process)
      os << "none";
    else if (*process)
      os << cast<sim::SimFuncOp>(*process).getSymName();
    else
      os << "several";
  }
};

/// Hands the process of each caller on to the functions it calls, forks and
/// evaluates.
class RunnerFlow final : public DataFlowAnalysis {
public:
  RunnerFlow(DataFlowSolver &solver, const SymbolUsers &users,
             DenseMap<Operation *, sim::SimSpawnOp> &spawns)
      : DataFlowAnalysis(solver), users(users), spawns(spawns) {}

  LogicalResult initialize(Operation *top) override {
    for (auto function : cast<sim::SimDesignOp>(top).getOps<sim::SimFuncOp>())
      if (!function.isExternal())
        update(getEntry(function));
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    update(point);
    return success();
  }

private:
  ProgramPoint *getEntry(sim::SimFuncOp function) {
    return getProgramPointBefore(&function.getBody().front());
  }
  void update(ProgramPoint *point) {
    auto function = cast<sim::SimFuncOp>(point->getBlock()->getParentOp());
    auto *state = getOrCreate<Runner>(point);
    ChangeResult changed = ChangeResult::NoChange;
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      changed = state->merge(function.getOperation());
    // Foreign code can call it from anywhere (35.7).
    else if (!function.isPrivate() || dpi::has<dpi::Export>(function) ||
             dpi::has<dpi::ExportBody>(function))
      changed = state->merge(nullptr);
    else
      for (Operation *user : users.getUsers(function))
        changed |= state->merge(getProcess(point, function, user));
    propagateIfChanged(state, changed);
  }
  /// The process that runs `function` because of `user`.
  std::optional<Operation *>
  getProcess(ProgramPoint *point, sim::SimFuncOp function, Operation *user) {
    auto caller = user->getParentOfType<sim::SimFuncOp>();
    if (!caller)
      return nullptr;
    StringRef name = function.getSymName();
    if (auto spawn = dyn_cast<sim::SimSpawnOp>(user);
        spawn && spawn.getCallee() == name) {
      if (caller.getEntryKind() == sim::EntryKind::RootInitializer) {
        Block *block = spawn->getBlock();
        bool repeats = llvm::any_of(block->getSuccessors(), [&](Block *next) {
          return next == block || next->isReachable(block);
        });
        if (repeats || users.getUsers(function).size() != 1)
          return nullptr;
        spawns[function] = spawn;
        return function.getOperation();
      }
      // What an initializer forks runs next to the processes (9.3.2).
      auto process = getOrCreateFor<Runner>(point, getEntry(caller))->process;
      if (process && *process &&
          cast<sim::SimFuncOp>(*process).getEntryKind() ==
              sim::EntryKind::RootInitializer)
        return nullptr;
      return process;
    }
    auto call = dyn_cast<sim::SimCallOp>(user);
    auto task = dyn_cast<sim::SimTaskCallOp>(user);
    auto bind = dyn_cast<sim::SimObserverBindOp>(user);
    if ((call && call.getCallee() == name) ||
        (task && task.getCallee() == name) ||
        (bind && bind.getEvaluator() == name))
      return getOrCreateFor<Runner>(point, getEntry(caller))->process;
    return nullptr;
  }

  const SymbolUsers &users;
  DenseMap<Operation *, sim::SimSpawnOp> &spawns;
};

/// Whether the operation assigns to a variable at once.
bool isBlockingAssignment(Operation *op) {
  return isa<sim::SimRefStoreOp, sim::SimRefCopyOp>(op);
}

/// Whether the operation is an assignment whose update the runtime counts for
/// the process that executes it. The update of a clocking drive belongs to the
/// clocking block (14.16).
bool isPlainAssignment(Operation *op) {
  auto nonblocking = dyn_cast<sim::SimNBAEnqueueOp>(op);
  return isBlockingAssignment(op) ||
         (nonblocking && !nonblocking.getClockingOutputAttr());
}
} // namespace

ProcessWriteAnalysis::ProcessWriteAnalysis(
    sim::SimDesignOp design, const HandleDataflowAnalysis &handles)
    : handles(handles), symbols(design), references(symbols) {
  SymbolTableCollection tables;
  SymbolUsers users;
  bool known = succeeded(users.build(tables, design));
  DataFlowSolver solver;
  if (known) {
    solver.load<RunnerFlow>(users, spawns);
    known = succeeded(solver.initializeAndRun(design));
  }
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    if (function.isExternal())
      continue;
    Operation *process = nullptr;
    if (known)
      if (auto *state = solver.lookupState<Runner>(
              solver.getProgramPointBefore(&function.getBody().front())))
        process = state->process.value_or(nullptr);
    processes[function] = process;
    bodies[process].push_back(function);
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      root = function;
    for (BlockArgument argument : function.getArguments())
      if (isa<sim::RefType>(argument.getType()))
        if (auto id =
                sim::getCapturedDescriptor(function, argument.getArgNumber()))
          variables[*id].push_back(argument);
    function.walk([&](Operation *op) {
      if (auto storage = dyn_cast<sim::SimContextStorageOp>(op)) {
        variables[storage.getId()].push_back(storage);
        return;
      }
      // These references name an object, an element of a container or a local
      // variable, and not a variable of the design.
      if (isa<sim::SimRefNullOp, sim::SimRefAllocOp,
              sim::SimArgumentRefFromManagedOp, sim::SimReferencePathIndexOp,
              sim::SimCovergroupOptionReferenceOp>(op))
        return;
      unknownReference |=
          llvm::any_of(op->getResultTypes(),
                       llvm::IsaPred<sim::RefType, sim::ArgumentRefType,
                                     sim::ReferencePathType>) &&
          llvm::none_of(op->getOperandTypes(), isReferenceType);
    });
  }
  forEachWriteWithoutReference(
      design, [&](Operation *, Resource resource, uint64_t descriptor) {
        if (resource == Resource::Storage)
          opaque.insert(descriptor);
      });
  if (root)
    for (sim::SimFuncOp function : bodies[root])
      function.walk(
          [&](Operation *op) { rootWaits |= sim::isSuspensionOp(op); });
}

ProcessWriteAnalysis::~ProcessWriteAnalysis() = default;

sim::SimFuncOp ProcessWriteAnalysis::getProcess(sim::SimFuncOp function) const {
  return cast_or_null<sim::SimFuncOp>(processes.lookup(function));
}

const HandleFacts &ProcessWriteAnalysis::getFacts(sim::SimFuncOp function) {
  auto [entry, inserted] = facts.try_emplace(function);
  if (inserted)
    entry->second = handles.derive(function);
  return entry->second;
}

const OverlapIndex<ProcessWriteAnalysis::Write> &
ProcessWriteAnalysis::getWrites(uint64_t descriptor) {
  auto [entry, inserted] = writes.try_emplace(descriptor);
  OverlapIndex<Write> &index = entry->second;
  if (!inserted)
    return index;
  if (unknownReference || opaque.contains(descriptor))
    index.add(0, UINT64_MAX, {nullptr, nullptr});
  SmallVector<Value> pending = variables.lookup(descriptor);
  DenseSet<Value> seen(pending.begin(), pending.end());
  while (!pending.empty()) {
    Value reference = pending.pop_back_val();
    auto function =
        reference.getParentRegion()->getParentOfType<sim::SimFuncOp>();
    for (OpOperand &use : reference.getUses()) {
      Operation *op = use.getOwner();
      bool write = references.visitUse(use, [&](Value next) {
        if (seen.insert(next).second)
          pending.push_back(next);
      });
      // A managed reference can be kept and written later.
      write |= llvm::any_of(op->getResultTypes(),
                            llvm::IsaPred<sim::ManagedRefType>);
      if (!write)
        continue;
      const HandleFacts &known = getFacts(function);
      auto fact = known.find(reference);
      // A formal that is not bound to the variable can name any part of it.
      if (fact != known.end() && fact->second.resource == Resource::Storage &&
          fact->second.descriptor == descriptor && fact->second.width)
        index.add(fact->second.low, fact->second.width,
                  {op, getProcess(function)});
      else
        index.add(0, UINT64_MAX, {op, getProcess(function)});
    }
  }
  index.finish();
  return index;
}

bool ProcessWriteAnalysis::precedes(const Write &write,
                                    sim::SimFuncOp process) {
  sim::SimFuncOp writer = write.process;
  if (!writer || !isBlockingAssignment(write.op) || !root || rootWaits)
    return false;
  // The initial values of variables (6.8, 10.5).
  if (writer == root)
    return true;
  // always_comb and always_latch run for the first time after all initial
  // procedures have started (9.2.2.2, 9.2.2.3). The root starts the processes
  // in this order, and each runs until it waits.
  if (writer.getEntryKind() != sim::EntryKind::Initial ||
      writer.getHomeRegion() != sim::EventRegion::Active ||
      (process.getEntryKind() != sim::EntryKind::AlwaysComb &&
       process.getEntryKind() != sim::EntryKind::AlwaysLatch) ||
      write.op->getParentOfType<sim::SimFuncOp>() != writer)
    return false;
  sim::SimSpawnOp first = spawns.lookup(writer);
  sim::SimSpawnOp second = spawns.lookup(process);
  if (!first || !second || first->getBlock() != second->getBlock() ||
      !first->isBeforeInBlock(second))
    return false;
  auto &firstRun = firstRuns[writer];
  if (!firstRun)
    firstRun = std::make_unique<NoBarrierAnalysis>(
        writer, [](Operation *op) { return sim::isSuspensionOp(op); });
  return firstRun->isSafeBefore(write.op);
}

ProcessWriteAnalysis::Updates
ProcessWriteAnalysis::getUpdates(uint64_t descriptor, uint64_t low,
                                 uint64_t width, sim::SimFuncOp process) {
  Updates updates;
  getWrites(descriptor)
      .any(low, width, [&](uint64_t first, uint64_t count, const Write &write) {
        bool own = write.process == process;
        // Code of no one process may also run in this one.
        if (own || !write.process)
          updates.own.push_back({descriptor, first, count});
        if (own ? !isPlainAssignment(write.op) : !precedes(write, process))
          updates.others.push_back({descriptor, first, count});
        return false;
      });
  normalize(updates.own);
  normalize(updates.others);
  return updates;
}

bool ProcessWriteAnalysis::mayDriveNet(sim::SimFuncOp process) {
  return drivesNet(process) || drivesNet(nullptr);
}

bool ProcessWriteAnalysis::drivesNet(Operation *process) {
  auto found = drivesNets.find(process);
  if (found != drivesNets.end())
    return found->second;
  bool drives = false;
  for (sim::SimFuncOp function : bodies.lookup(process))
    function.walk([&](Operation *op) {
      for (OpOperand &use : op->getOpOperands())
        if (isa<sim::NetType, sim::DriverType>(use.get().getType()))
          drives |= references.visitUse(use, [](Value) {});
    });
  drivesNets[process] = drives;
  return drives;
}

} // namespace talos::analysis
