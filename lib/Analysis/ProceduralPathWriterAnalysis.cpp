//===- ProceduralPathWriterAnalysis.cpp - Specify path writers ------------===//

#include "talos/Analysis/ProceduralPathWriterAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/SmallSet.h"

using namespace mlir;

namespace talos::analysis {
namespace {
using Resource = schedule::ComputeResourceKind;

// A write through a formal depends on the caller's actual. Keep it separate
// from writes that can reach a path regardless of the caller (30.5.3).
struct Writes {
  bool path = false;
  llvm::SmallSet<unsigned, 2> formals;

  bool any() const { return path || !formals.empty(); }

  void record(HandleFact root, const DenseSet<uint64_t> &destinations) {
    if (root.resource == Resource::Local || root.resource == Resource::Object)
      return;
    if (root.formal)
      formals.insert(*root.formal);
    else if (root.resource == Resource::Storage && root.descriptor)
      path |= destinations.contains(*root.descriptor);
    else
      path = true;
  }
};

class WriterState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  Writes writes;

  ChangeResult join(const Writes &other) {
    if (writes.path)
      return ChangeResult::NoChange;
    writes.path = other.path;
    size_t oldSize = writes.formals.size();
    writes.formals.insert(other.formals.begin(), other.formals.end());
    return writes.path || oldSize != writes.formals.size()
               ? ChangeResult::Change
               : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    os << (writes.any() ? "may-write" : "no-write");
  }
};

struct Call {
  Operation *callee;
  ValueRange actuals;
  unsigned firstFormal;
};

struct Function {
  Writes direct;
  SmallVector<Call, 2> calls;
  HandleFacts roots;
};

class WriterFlow final : public DataFlowAnalysis {
public:
  WriterFlow(DataFlowSolver &solver, const DenseSet<uint64_t> &destinations)
      : DataFlowAnalysis(solver), destinations(destinations) {}

  LogicalResult initialize(Operation *root) override {
    auto design = cast<sim::SimDesignOp>(root);
    SymbolTable symbols(design);
    std::optional<ClassDispatchAnalysis> classes;
    SmallVector<sim::SimFuncOp> exports;
    for (auto fn : design.getOps<sim::SimFuncOp>())
      if (dpi::has<dpi::Export>(fn))
        exports.push_back(fn);

    HandleDataflowAnalysis handles(design);
    for (auto fn : design.getOps<sim::SimFuncOp>()) {
      Function &info = functions[fn];
      if (fn.isExternal()) {
        info.direct.path = true;
        continue;
      }
      info.roots = handles.derive(fn);
      auto addCall = [&](sim::SimFuncOp target, ValueRange actuals,
                         unsigned firstFormal = 0) {
        if (target)
          info.calls.push_back({target, actuals, firstFormal});
        else
          info.direct.path = true;
      };
      auto dispatch = [&](auto call, bool task) {
        if (!classes)
          classes.emplace(design);
        auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
        bool incomplete = false;
        auto methods = classes->compatibleImplementations(
            classes->lookup(type), call.getSlot(), call.getSignatureId(), task,
            &incomplete);
        info.direct.path |= incomplete || methods.empty();
        for (auto method : methods)
          addCall(symbols.lookup<sim::SimFuncOp>(*method.getImplementation()),
                  call.getArguments(), 2);
      };
      fn.walk([&](Operation *op) {
        auto record = [&](Value ref) {
          info.direct.record(info.roots.lookup(ref), destinations);
        };
        if (auto store = dyn_cast<sim::SimRefStoreProceduralPathOp>(op))
          record(store.getReference());
        else if (auto store = dyn_cast<sim::SimArgumentRefStoreOp>(op))
          record(store.getReference());
        else if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
          record(store.getReference());
        else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op))
          record(nba.getDestination());
        else if (auto call = dyn_cast<sim::SimCallOp>(op))
          addCall(symbols.lookup<sim::SimFuncOp>(call.getCallee()),
                  call.getOperands());
        else if (auto call = dyn_cast<sim::SimTaskCallOp>(op))
          addCall(symbols.lookup<sim::SimFuncOp>(call.getCallee()),
                  call.getArguments());
        else if (auto spawn = dyn_cast<sim::SimSpawnOp>(op))
          addCall(symbols.lookup<sim::SimFuncOp>(spawn.getCallee()),
                  spawn.getOperands());
        else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(op))
          addCall(symbols.lookup<sim::SimFuncOp>(call.getCallee()),
                  call.getArguments(), 2);
        else if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op))
          dispatch(call, false);
        else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op))
          dispatch(call, true);
        else if (auto call = dyn_cast<sim::SimDPICallOp>(op)) {
          if (!call.getIsPure())
            for (auto target : exports)
              addCall(target, {});
        } else if (auto bind = dyn_cast<sim::SimObserverBindOp>(op)) {
          if (llvm::all_of(bind->getUsers(), [](Operation *user) {
                return isa<sim::SimCovergroupBlockEventRegisterOp,
                           sim::SimCovergroupClockEventRegisterOp,
                           sim::SimProceduralPathRegisterOp>(user);
              }))
            return;
          addCall(symbols.lookup<sim::SimFuncOp>(bind.getEvaluator()),
                  bind.getCaptures(), 1);
        }
      });
    }
    for (auto &entry : functions)
      if (failed(visit(getProgramPointBefore(entry.first))))
        return failure();
    return success();
  }

  LogicalResult visit(ProgramPoint *point) override {
    const Function &caller = functions.find(point->getNextOp())->second;
    Writes result = caller.direct;
    for (const Call &call : caller.calls) {
      if (result.path)
        break;
      const Writes &callee =
          getOrCreateFor<WriterState>(point, getProgramPointBefore(call.callee))
              ->writes;
      result.path |= callee.path;
      for (unsigned index : callee.formals) {
        if (index < call.firstFormal ||
            index - call.firstFormal >= call.actuals.size()) {
          result.path = true;
          break;
        }
        Value actual = call.actuals[index - call.firstFormal];
        result.record(caller.roots.lookup(actual), destinations);
      }
    }
    auto *state = getOrCreate<WriterState>(point);
    propagateIfChanged(state, state->join(result));
    return success();
  }

private:
  const DenseSet<uint64_t> &destinations;
  DenseMap<Operation *, Function> functions;
};
} // namespace

ProceduralPathWriterAnalysis::ProceduralPathWriterAnalysis(
    sim::SimDesignOp design) {
  // The site identifies a rule group. The reference identifies the output.
  // If any registration has an unknown root, keep all activation marks.
  DenseSet<uint64_t> destinations;
  auto result = design.walk([&](sim::SimProceduralPathRegisterOp reg) {
    Value ref = reg.getDestination();
    if (auto storage = ref.getDefiningOp<sim::SimContextStorageOp>()) {
      destinations.insert(storage.getId());
    } else {
      auto fn = reg->getParentOfType<sim::SimFuncOp>();
      if (!fn)
        return WalkResult::interrupt();
      auto root = HandleDataflowAnalysis(fn).derive(fn).lookup(ref);
      if (root.resource != Resource::Storage || !root.descriptor)
        return WalkResult::interrupt();
      destinations.insert(*root.descriptor);
    }
    return WalkResult::advance();
  });
  if (result.wasInterrupted())
    return;
  if (destinations.empty()) {
    for (auto fn : design.getOps<sim::SimFuncOp>())
      nonWriters.insert(fn);
    return;
  }
  DataFlowSolver solver;
  solver.load<WriterFlow>(destinations);
  if (failed(solver.initializeAndRun(design)))
    return;
  for (auto fn : design.getOps<sim::SimFuncOp>()) {
    auto *state =
        solver.lookupState<WriterState>(solver.getProgramPointBefore(fn));
    if (state && !state->writes.any())
      nonWriters.insert(fn);
  }
}

bool ProceduralPathWriterAnalysis::mayWrite(sim::SimFuncOp function) const {
  return !nonWriters.contains(function);
}
} // namespace talos::analysis
