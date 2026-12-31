//===- ReportMonitorReads.cpp - What a $monitor waits for --------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMREPORTMONITORREADSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

using analysis::HandleDataflowResult;
using schedule::ComputeResourceKind;

/// A variable or net of the design. Each kind has numbers of its own.
using Signal = std::pair<ComputeResourceKind, uint64_t>;

/// The signals that `handle` can name, or none when they are not known. A
/// handle can also name nothing, as with an index that selects no net.
SmallVector<Signal, 1> getSignals(const HandleDataflowResult &handles,
                                  Value handle) {
  SmallVector<Signal, 1> signals;
  auto add = [&](const analysis::HandleFact &fact) {
    const bool known =
        fact.descriptor && (fact.resource == ComputeResourceKind::Storage ||
                            fact.resource == ComputeResourceKind::Net);
    if (known)
      signals.emplace_back(fact.resource, *fact.descriptor);
    return known;
  };
  if (auto fact = handles.facts.find(handle);
      fact != handles.facts.end() && add(fact->second))
    return signals;
  auto candidates = handles.candidates.find(handle);
  if (candidates != handles.candidates.end() &&
      !llvm::all_of(candidates->second, add))
    signals.clear();
  return signals;
}

/// Whether `handle` selects from storage that this activation allocated.
bool isOwnStorage(Value handle) {
  while (Operation *view = handle.getDefiningOp()) {
    if (isa<sim::SimRefAllocOp>(view))
      return true;
    if (view->getNumOperands() == 0)
      return false;
    handle = view->getOperand(0);
  }
  return false;
}

/// Whether `op` only selects a part of the signal that its operand names.
bool isView(Operation *op) {
  return isPure(op) && op->getNumResults() == 1 &&
         isa<sim::RefType, sim::NetType>(op->getResult(0).getType());
}

/// What one function reads, and the functions that it calls.
struct Reads {
  llvm::SetVector<Signal> signals;
  SmallVector<Operation *> callees;
  bool managed = false;
};

class TalosSimReportMonitorReadsPass final
    : public impl::TalosSimReportMonitorReadsPassBase<
          TalosSimReportMonitorReadsPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SmallVector<sim::SimFuncOp> monitors;
    for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
      if (sim::has<sim::metadata::PersistentMonitor>(function))
        monitors.push_back(function);
    if (monitors.empty())
      return;
    const analysis::HandleDataflowAnalysis handles(design);
    // What a DPI call reads outside the design is not known. A monitor compares
    // its result when the design state that it depends on changes.
    using Analysis = analysis::TaskActivationAnalysis;
    const Analysis activations(design, [](sim::SimDPICallOp) { return false; });
    const auto &classes = getAnalysis<analysis::ClassDispatchAnalysis>();
    SymbolTable symbols(design);
    DenseMap<Signal, Type> types;
    for (auto variable : design.getOps<sim::SimStorageDeclOp>())
      types[{ComputeResourceKind::Storage, variable.getId()}] =
          sim::RefType::get(&getContext(), variable.getType());
    DenseSet<Signal> valueSetsStrength;
    for (auto net : design.getOps<sim::SimNetDeclOp>()) {
      const Signal signal(ComputeResourceKind::Net, net.getId());
      types[signal] = sim::NetType::get(&getContext(), net.getType());
      if (sim::has<sim::metadata::ValueSetsStrength>(net))
        valueSetsStrength.insert(signal);
    }

    llvm::MapVector<Operation *, Reads> functions;
    auto getReads = [&](sim::SimFuncOp function) -> const Reads & {
      auto [entry, added] = functions.insert({function, Reads()});
      if (added)
        entry->second =
            collectReads(function, handles.analyze(function), symbols, classes);
      return entry->second;
    };
    // The signals of all instances that a virtual interface may select. Only
    // the evaluation knows which of them it reads (25.9).
    DenseSet<Signal> selected;
    for (sim::SimFuncOp monitor : monitors) {
      sim::SimMonitorChangedOp compares;
      monitor.walk([&](sim::SimMonitorChangedOp op) { compares = op; });
      if (compares && activations.has(monitor, Analysis::FollowsTime)) {
        OpBuilder builder(compares);
        sim::SimMonitorReadOp::create(builder, compares.getLoc(),
                                      sim::MonitorReadKind::Time, Value{});
      }
      llvm::SetVector<Signal> reads;
      bool managed = false;
      llvm::SetVector<Operation *> reached;
      reached.insert(monitor);
      for (unsigned index = 0; index != reached.size(); ++index) {
        const Reads &own = getReads(cast<sim::SimFuncOp>(reached[index]));
        reads.insert_range(own.signals);
        reached.insert_range(own.callees);
        managed |= own.managed;
      }
      const HandleDataflowResult signals = handles.analyze(monitor);
      monitor.walk([&](sim::SimSuspendObserveOp wait) {
        nameReads(wait, signals, types, reads, managed, selected);
      });
    }

    for (auto &[operation, reads] : functions) {
      auto function = cast<sim::SimFuncOp>(operation);
      const HandleDataflowResult handle = handles.analyze(function);
      // Whether the value of `net` decides the strength that %v shows. An index
      // that selects no bit shows StX in each case.
      auto isDecided = [&](Value net) {
        SmallVector<Signal, 1> nets = getSignals(handle, net);
        return !nets.empty() && llvm::all_of(nets, [&](const Signal &signal) {
          return valueSetsStrength.contains(signal);
        });
      };
      function.walk([&](Operation *read) {
        auto report = [&](sim::MonitorReadKind kind, Value source) {
          OpBuilder builder(read);
          sim::SimMonitorReadOp::create(builder, read->getLoc(), kind, source);
        };
        if (auto format = dyn_cast<sim::SimStringOutputFormatOp>(read)) {
          for (Value item : format.getItems())
            if (isa<sim::NetType>(item.getType()) && !isDecided(item))
              report(sim::MonitorReadKind::Strength, item);
        } else if (auto sampled = dyn_cast<sim::SimSampledReadOp>(read)) {
          report(sim::MonitorReadKind::Sampled, sampled.getSource());
        } else if (!selected.empty() &&
                   isa<sim::SimRefLoadOp, sim::SimNetReadOp,
                       sim::SimArgumentRefFromRefOp>(read)) {
          Value source = read->getOperand(0);
          SmallVector<Signal, 1> signals = getSignals(handle, source);
          if (signals.empty()
                  ? !isOwnStorage(source)
                  : llvm::any_of(signals, [&](const Signal &signal) {
                      return selected.contains(signal);
                    }))
            report(sim::MonitorReadKind::Signal, source);
        }
      });
    }
  }

private:
  static Reads collectReads(sim::SimFuncOp function,
                            const HandleDataflowResult &handles,
                            SymbolTable &symbols,
                            const analysis::ClassDispatchAnalysis &classes) {
    Reads reads;
    auto call = [&](Attribute callee) {
      auto symbol = dyn_cast_or_null<SymbolRefAttr>(callee);
      auto target =
          symbol ? symbols.lookup<sim::SimFuncOp>(symbol.getLeafReference())
                 : sim::SimFuncOp{};
      if (target && !target.isExternal())
        reads.callees.push_back(target);
    };
    function.walk([&](Operation *op) {
      reads.managed |= isa<sim::SimObserverManagedReadOp>(op);
      if (auto method = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
        auto handle =
            cast<sim::ClassHandleType>(method.getReceiver().getType());
        for (auto target : classes.compatibleImplementations(
                 classes.lookup(handle), method.getSlot(),
                 method.getSignatureId(), /*isTask=*/false))
          call(target.getImplementationAttr());
      } else if (auto direct = dyn_cast<CallOpInterface>(op)) {
        call(dyn_cast<SymbolRefAttr>(direct.getCallableForCallee()));
      }
      if (isView(op) || isa<sim::SimObserverBindOp>(op))
        return;
      for (Value operand : op->getOperands())
        reads.signals.insert_range(getSignals(handles, operand));
    });
    return reads;
  }

  /// Adds to the first observer of `wait` what it does not name yet of the
  /// signals that the monitor reads, and a place for the objects that the
  /// evaluation reports. Adds to `selected` what the other observer names.
  static void nameReads(sim::SimSuspendObserveOp wait,
                        const HandleDataflowResult &handles,
                        const DenseMap<Signal, Type> &types,
                        const llvm::SetVector<Signal> &reads, bool managed,
                        DenseSet<Signal> &selected) {
    auto getBinding = [](Value observer) {
      return observer.getDefiningOp<sim::SimObserverBindOp>();
    };
    sim::SimObserverBindOp binding = getBinding(wait.getPrimaries().front());
    DenseSet<Signal> named;
    for (Value dependency : binding.getDependencies()) {
      managed &= !isa<sim::ManagedWatchType>(dependency.getType());
      named.insert_range(getSignals(handles, dependency));
    }
    for (Value observer : wait.getPrimaries().drop_front())
      for (Value dependency : getBinding(observer).getDependencies())
        for (const Signal &signal : getSignals(handles, dependency))
          if (!named.contains(signal))
            selected.insert(signal);
    OpBuilder builder(binding);
    Value context = wait->getParentOfType<sim::SimFuncOp>().getArgument(0);
    SmallVector<Value> added;
    for (const Signal &signal : reads) {
      if (named.contains(signal) || selected.contains(signal))
        continue;
      Type type = types.lookup(signal);
      if (!type)
        continue;
      if (signal.first == ComputeResourceKind::Net)
        added.push_back(sim::SimContextNetOp::create(
            builder, binding.getLoc(), type, context, signal.second));
      else
        added.push_back(sim::SimContextStorageOp::create(
            builder, binding.getLoc(), type, context, signal.second));
    }
    if (managed)
      added.push_back(
          sim::SimManagedWatchNullOp::create(builder, binding.getLoc()));
    binding.getValuesMutable().append(added);
  }
};
} // namespace
} // namespace talos
