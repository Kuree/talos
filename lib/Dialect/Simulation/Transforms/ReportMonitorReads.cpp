//===- ReportMonitorReads.cpp - What a $monitor waits for --------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/OutputFormat.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/Matchers.h"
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

/// A variable, net, or event of the design. Each kind has numbers of its own.
using Signal = std::pair<ComputeResourceKind, uint64_t>;

/// The signals that `handle` can name, or none when they are not known. A
/// handle can also name nothing, as with an index that selects no net.
SmallVector<Signal, 1> getSignals(const HandleDataflowResult &handles,
                                  Value handle) {
  SmallVector<Signal, 1> signals;
  auto add = [&](const analysis::HandleFact &fact) {
    const bool known =
        fact.descriptor && (fact.resource == ComputeResourceKind::Storage ||
                            fact.resource == ComputeResourceKind::Net ||
                            fact.resource == ComputeResourceKind::Event);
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

/// Whether `handle` projects directly from local storage allocated by this
/// activation (IEEE 1800-2023 21.2.3: never trace through non-view operands
/// such as an `arith.select` condition or a loaded handle).
bool isOwnStorage(Value handle) {
  while (Operation *view = handle.getDefiningOp()) {
    if (isa<sim::SimRefAllocOp>(view))
      return true;
    if (isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
            sim::SimRefArrayElementOp, sim::SimRefSubelementOp,
            sim::SimArgumentRefFromRefOp, sim::SimArgumentRefRetypeOp>(view)) {
      handle = view->getOperand(0);
      continue;
    }
    return false;
  }
  return false;
}

/// Whether `op` only selects a part of the signal that its operand names.
bool isView(Operation *op) {
  return isPure(op) && op->getNumResults() == 1 &&
         isa<sim::RefType, sim::NetType>(op->getResult(0).getType());
}

/// Whether `type` is a dynamic container or an unpacked aggregate holding one.
bool holdsContainer(Type type) {
  if (isa<sim::QueueType, sim::DynamicArrayType, sim::AssocArrayType>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return holdsContainer(array.getElementType());
  if (auto record = dyn_cast<sim::UnpackedStructType>(type))
    for (unsigned index = 0, count = sim::getAggregateNumElements(record);
         index != count; ++index)
      if (holdsContainer(sim::getAggregateElementType(record, index)))
        return true;
  if (auto record = dyn_cast<sim::UnpackedUnionType>(type);
      record && record.getIsTagged())
    for (unsigned index = 0, count = sim::getAggregateNumElements(record);
         index != count; ++index)
      if (holdsContainer(sim::getAggregateElementType(record, index)))
        return true;
  return false;
}

/// Emits managed watches on the live containers held by `ref` so in-place
/// mutations notify the monitor (IEEE 1800-2023 16.5.1, 21.2.3).
void emitLiveContainerWatches(OpBuilder &builder, Location location,
                              Value context, Value ref) {
  auto refType = dyn_cast<sim::RefType>(ref.getType());
  if (!refType)
    return;
  Type element = refType.getElementType();
  if (isa<sim::QueueType, sim::DynamicArrayType, sim::AssocArrayType>(
          element)) {
    Value live = sim::SimRefLoadOp::create(builder, location, element, ref);
    Value watch = sim::SimManagedWatchOp::create(
        builder, location, sim::ManagedWatchType::get(builder.getContext()),
        live, sim::ManagedWatchKind::ContainerSize);
    sim::SimObserverManagedReadOp::create(builder, location, context, watch);
    return;
  }
  if (auto record = dyn_cast<sim::UnpackedUnionType>(element);
      record && !record.getIsTagged())
    return;
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType,
           sim::UnpackedUnionType>(element))
    return;
  for (unsigned index = 0, count = sim::getAggregateNumElements(element);
       index != count; ++index) {
    Type member = sim::getAggregateElementType(element, index);
    if (!holdsContainer(member))
      continue;
    Value sub = sim::SimRefSubelementOp::create(
        builder, location, sim::RefType::get(builder.getContext(), member), ref,
        builder.getDenseI64ArrayAttr({static_cast<int64_t>(index)}));
    emitLiveContainerWatches(builder, location, context, sub);
  }
}

/// A checked interface access (25.9) reads the member on the matching
/// edge, or passes its value along that edge. Keep the receiver of that
/// access. Two handles of the same type may select different members.
using Selection = std::pair<Signal, uint64_t>;
std::optional<Selection> sampledSelection(sim::SimSampledReadOp read,
                                          const HandleDataflowResult &handles) {
  Block *block = read->getBlock();
  auto branch = dyn_cast<cf::CondBranchOp>(block->getTerminator());
  // A read before the test may be shared by both edges, another receiver,
  // or an unguarded expression. Only the true edge selects this instance.
  auto onlyOnTrueEdge = [&] {
    OperandRange args = branch.getTrueDestOperands();
    if (args.empty() || read->use_empty())
      return false;
    unsigned first = args.getBeginOperandIndex();
    return llvm::all_of(read->getUses(), [&](OpOperand &use) {
      return use.getOwner() == branch && use.getOperandNumber() >= first &&
             use.getOperandNumber() < first + args.size();
    });
  };
  if (!branch || !onlyOnTrueEdge()) {
    Block *prev = block->getSinglePredecessor();
    if (!prev)
      return std::nullopt;
    branch = dyn_cast<cf::CondBranchOp>(prev->getTerminator());
    if (!branch || branch.getTrueDest() != block)
      return std::nullopt;
  }
  auto cmp = branch.getCondition().getDefiningOp<arith::CmpIOp>();
  if (!cmp || cmp.getPredicate() != arith::CmpIPredicate::eq)
    return std::nullopt;
  for (unsigned i : {0u, 1u}) {
    auto scope =
        cmp->getOperand(i).getDefiningOp<sim::SimVirtualInterfaceScopeOp>();
    APInt id;
    if (!scope || !matchPattern(cmp->getOperand(1 - i), m_ConstantInt(&id)))
      continue;
    auto receiver = scope.getInput().getDefiningOp<sim::SimSampledReadOp>();
    if (!receiver)
      continue;
    auto signals = getSignals(handles, receiver.getSource());
    if (signals.size() == 1)
      return Selection{signals.front(), id.getZExtValue()};
  }
  return std::nullopt;
}

using Selections = DenseMap<Signal, SmallVector<std::optional<Selection>, 1>>;

/// What one function reads, across all branches and callees.
struct Reads {
  llvm::SetVector<Signal> signals;
  llvm::SetVector<Signal> sampledSignals;
  llvm::SetVector<Signal> sampledContainerSignals;
  llvm::SetVector<int64_t> sampledDynamicSites;
  Selections selections;
  SmallVector<Operation *> callees;
  bool managed = false;
  bool sampledManaged = false;
};

/// Materializes a handle for `signal` in `context`.
Value materializeSignal(OpBuilder &builder, Location location, Value context,
                        const Signal &signal, Type type) {
  if (signal.first == ComputeResourceKind::Net)
    return sim::SimContextNetOp::create(builder, location, type, context,
                                        signal.second);
  if (signal.first == ComputeResourceKind::Event)
    return sim::SimContextEventOp::create(builder, location, type, context,
                                          signal.second);
  return sim::SimContextStorageOp::create(builder, location, type, context,
                                          signal.second);
}

/// The wait subscribes to every possible instance. Report the targets of
/// the live handles even when their branch did not run (16.5.1, 21.2.3).
void reportSelectedSamples(
    OpBuilder &builder, sim::SimMonitorChangedOp compares, Value context,
    const llvm::MapVector<Selection, llvm::SetVector<Signal>> &targets,
    const llvm::SetVector<Signal> &sampledContainerSignals,
    const DenseMap<Signal, Type> &types) {
  Location loc = compares.getLoc();
  DenseMap<Signal, Value> selectors;
  for (const auto &[selection, members] : targets) {
    const auto &[handle, scope] = selection;
    Value &selector = selectors[handle];
    if (!selector) {
      auto ref = cast<sim::RefType>(types.lookup(handle));
      Value source = materializeSignal(builder, loc, context, handle, ref);
      Value live =
          sim::SimRefLoadOp::create(builder, loc, ref.getElementType(), source);
      selector = sim::SimVirtualInterfaceScopeOp::create(
          builder, loc, builder.getI64Type(), live);
    }
    Value id = arith::ConstantIntOp::create(builder, loc, scope, 64);
    Value match = arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::eq,
                                        selector, id);
    Block *before = compares->getBlock();
    Block *next = before->splitBlock(compares);
    Block *report = builder.createBlock(next);
    builder.setInsertionPointToEnd(before);
    cf::CondBranchOp::create(builder, loc, match, report, next);
    builder.setInsertionPointToEnd(report);
    for (const Signal &signal : members) {
      Value source = materializeSignal(builder, loc, context, signal,
                                       types.lookup(signal));
      sim::SimMonitorReadOp::create(builder, loc, sim::MonitorReadKind::Sampled,
                                    source);
      if (sampledContainerSignals.contains(signal))
        emitLiveContainerWatches(builder, loc, context, source);
    }
    cf::BranchOp::create(builder, loc, next);
    builder.setInsertionPoint(compares);
  }
}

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
    if (monitors.empty()) {
      markAllAnalysesPreserved();
      return;
    }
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

    const DenseSet<int64_t> sampledDynamicSites =
        collectSampledDynamicSites(design);

    llvm::MapVector<Operation *, Reads> functions;
    auto getReads = [&](sim::SimFuncOp function) -> const Reads & {
      auto [entry, added] = functions.insert({function, Reads()});
      if (added)
        entry->second = collectReads(function, handles.analyze(function),
                                     symbols, classes, sampledDynamicSites);
      return entry->second;
    };

    // Per function, the virtual-interface target signals whose reads must be
    // reported at run time because a reaching monitor selects among them
    // (IEEE 1800-2023 25.9).
    DenseMap<Operation *, DenseSet<Signal>> selectedForFunction;
    DenseSet<Operation *> directSampledReads;

    for (sim::SimFuncOp monitor : monitors) {
      sim::SimMonitorChangedOp compares;
      monitor.walk([&](sim::SimMonitorChangedOp op) { compares = op; });
      llvm::SetVector<Operation *> reached;
      reached.insert(monitor);
      llvm::SetVector<Signal> allSignals;
      llvm::SetVector<Signal> sampledSignals;
      llvm::SetVector<Signal> sampledContainerSignals;
      Selections selections;
      llvm::SetVector<int64_t> dynamicSites;
      bool managed = false;
      bool sampledManaged = false;
      for (unsigned index = 0; index != reached.size(); ++index) {
        Operation *funcOp = reached[index];
        const Reads &own = getReads(cast<sim::SimFuncOp>(funcOp));
        allSignals.insert_range(own.signals);
        sampledContainerSignals.insert_range(own.sampledContainerSignals);
        for (const auto &[member, choices] : own.selections)
          llvm::append_range(selections[member], choices);
        dynamicSites.insert_range(own.sampledDynamicSites);
        managed |= own.managed;
        sampledManaged |= own.sampledManaged;
        if (funcOp != monitor)
          sampledSignals.insert_range(own.sampledSignals);
        reached.insert_range(own.callees);
      }

      const HandleDataflowResult monitorHandles = handles.analyze(monitor);
      if (managed)
        ensureObserverReadsBegin(monitor, compares);
      DenseSet<Signal> monitorSelected;
      monitor.walk([&](sim::SimSuspendObserveOp wait) {
        if (managed)
          sim::mark<sim::metadata::ReportsManagedReads>(wait);
        nameReads(wait, monitorHandles, types, allSignals, managed,
                  monitorSelected);
      });
      if (!monitorSelected.empty())
        for (Operation *funcOp : reached)
          selectedForFunction[funcOp].insert_range(monitorSelected);

      // Sampled reads in the monitor that execute on every evaluation report
      // their narrower source directly; reads in conditional blocks or callees
      // report their live signal unconditionally before `compares` (16.5.1).
      if (compares) {
        DominanceInfo dominance(monitor);
        monitor.walk([&](sim::SimSampledReadOp sampled) {
          SmallVector<Signal, 1> sigs =
              getSignals(monitorHandles, sampled.getSource());
          bool isDynamicView = false;
          for (Value view = sampled.getSource();
               Operation *def = view.getDefiningOp();
               view = def->getOperand(0)) {
            if (isa<sim::SimRefArrayElementOp, sim::SimRefDynExtractOp>(def)) {
              isDynamicView = true;
              break;
            }
            if (!isView(def) || def->getNumOperands() == 0)
              break;
          }
          if (!sigs.empty() && !isDynamicView &&
              llvm::none_of(sigs,
                            [&](const Signal &signal) {
                              return monitorSelected.contains(signal);
                            }) &&
              dominance.dominates(sampled->getBlock(), compares->getBlock()))
            directSampledReads.insert(sampled);
          else
            sampledSignals.insert_range(sigs);
        });
      }

      if (compares) {
        OpBuilder builder(compares);
        Location loc = compares.getLoc();
        Value context = monitor.getArgument(0);
        if (activations.has(monitor, Analysis::FollowsTime))
          sim::SimMonitorReadOp::create(builder, loc,
                                        sim::MonitorReadKind::Time, Value{});
        llvm::MapVector<Selection, llvm::SetVector<Signal>> targets;
        DenseSet<Signal> guarded;
        for (const Signal &signal : sampledSignals) {
          // An unresolved receiver or an unguarded access requires the
          // whole signal. Never drop a source for lack of a selector.
          if (monitorSelected.contains(signal)) {
            const auto &choices = selections[signal];
            if (!choices.empty() && llvm::all_of(choices, [&](auto choice) {
                  if (!choice)
                    return false;
                  auto ref = dyn_cast_or_null<sim::RefType>(
                      types.lookup(choice->first));
                  return ref &&
                         isa<sim::VirtualInterfaceType>(ref.getElementType());
                })) {
              for (auto choice : choices)
                targets[*choice].insert(signal);
              guarded.insert(signal);
              continue;
            }
          }
          Type type = types.lookup(signal);
          if (!type)
            continue;
          Value source = materializeSignal(builder, loc, context, signal, type);
          sim::SimMonitorReadOp::create(builder, loc,
                                        sim::MonitorReadKind::Sampled, source);
        }
        if (!targets.empty())
          reportSelectedSamples(builder, compares, context, targets,
                                sampledContainerSignals, types);
        for (const Signal &signal : sampledContainerSignals) {
          if (guarded.contains(signal))
            continue;
          Type type = types.lookup(signal);
          if (!type)
            continue;
          Value source = materializeSignal(builder, loc, context, signal, type);
          emitLiveContainerWatches(builder, loc, context, source);
        }
        for (int64_t siteID : dynamicSites) {
          Value id = arith::ConstantIntOp::create(builder, loc, siteID, 64);
          sim::SimMonitorReadOp::create(builder, loc,
                                        sim::MonitorReadKind::Sampled, id);
        }
        if (sampledManaged) {
          Value marker = arith::ConstantIntOp::create(builder, loc, 0, 64);
          sim::SimMonitorReadOp::create(builder, loc,
                                        sim::MonitorReadKind::Sampled, marker);
        }
      }
    }

    for (auto &[operation, reads] : functions) {
      auto function = cast<sim::SimFuncOp>(operation);
      const HandleDataflowResult handle = handles.analyze(function);
      const llvm::SetVector<int64_t> &dynamicSites = reads.sampledDynamicSites;
      auto foundSelected = selectedForFunction.find(operation);
      const DenseSet<Signal> *selected =
          foundSelected != selectedForFunction.end() ? &foundSelected->second
                                                     : nullptr;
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
        auto isSelected = [&](Value source) {
          if (!selected || selected->empty())
            return false;
          SmallVector<Signal, 1> signals = getSignals(handle, source);
          return signals.empty()
                     ? !isOwnStorage(source)
                     : llvm::any_of(signals, [&](const Signal &signal) {
                         return selected->contains(signal);
                       });
        };
        if (auto format = dyn_cast<sim::SimStringOutputFormatOp>(read)) {
          for (auto [_, net] : sim::collectOutputStrengthReads(
                                   format.getItems(), format.getItemFlags())
                                   .staticNets)
            if (!isDecided(net))
              report(sim::MonitorReadKind::Strength, net);
        } else if (auto display = dyn_cast<sim::SimDisplayOp>(read)) {
          for (auto [_, net] : sim::collectOutputStrengthReads(
                                   display.getItems(), display.getItemFlags())
                                   .staticNets)
            if (!isDecided(net))
              report(sim::MonitorReadKind::Strength, net);
        } else if (auto sampled = dyn_cast<sim::SimSampledReadOp>(read)) {
          Value source = sampled.getSource();
          SmallVector<Signal, 1> signals = getSignals(handle, source);
          bool dynamic = signals.empty();
          if (directSampledReads.contains(read) || dynamic)
            report(sim::MonitorReadKind::Sampled, source);
          if (dynamic && holdsContainer(sampled.getResult().getType())) {
            OpBuilder builder(read);
            emitLiveContainerWatches(builder, read->getLoc(),
                                     sampled.getExecutionContext(), source);
          }
        } else if (auto random = dyn_cast<sim::SimProcessRandomStateOp>(read)) {
          report(sim::MonitorReadKind::Random, random.getProcess());
        } else if (auto clocked = dyn_cast<sim::SimClockedSampleReadOp>(read)) {
          // The reports before `compares` name the rings of dynamic samplers.
          if (dynamicSites.contains(clocked.getId()))
            return;
          OpBuilder builder(read);
          Value ring = arith::ConstantIntOp::create(builder, read->getLoc(),
                                                    clocked.getId(), 64);
          sim::SimMonitorReadOp::create(builder, read->getLoc(),
                                        clocked.getStrictlyPrior()
                                            ? sim::MonitorReadKind::Past
                                            : sim::MonitorReadKind::Clocked,
                                        ring, clocked.getAge());
        } else if (isa<sim::SimRefLoadOp, sim::SimRefCopyOp, sim::SimNetReadOp,
                       sim::SimNetCountDriversOp, sim::SimArgumentRefFromRefOp>(
                       read)) {
          Value source = read->getOperand(0);
          if (isSelected(source))
            report(sim::MonitorReadKind::Signal, source);
        }
      });
    }
    markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }

private:
  /// Clocked-sample site IDs produced by a Preponed dynamic sampler
  /// (IEEE 1800-2023 16.5.1).
  static DenseSet<int64_t> collectSampledDynamicSites(sim::SimDesignOp design) {
    DenseSet<int64_t> sites;
    for (sim::SimFuncOp sampler : design.getOps<sim::SimFuncOp>()) {
      if (sampler.getBody().empty())
        continue;
      DenseSet<int64_t> initialized;
      for (Operation &operation : sampler.getBody().front())
        if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(operation);
            update && update.getDepth() == 1)
          initialized.insert(update.getId());
      if (initialized.empty())
        continue;
      sampler.walk([&](sim::SimSuspendObserveOp wait) {
        if (!wait.getConditions().empty() || wait.getPrimaries().size() != 1)
          return;
        auto region = wait.getResumeRegion();
        if (!region || *region != sim::EventRegion::Postponed)
          return;
        for (Operation &operation : *wait.getContinuation())
          if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(operation);
              update && update.getDepth() == 1 &&
              initialized.contains(update.getId()))
            sites.insert(update.getId());
      });
    }
    return sites;
  }

  static void ensureObserverReadsBegin(sim::SimFuncOp monitor,
                                       sim::SimMonitorChangedOp compares) {
    bool hasBegin = false;
    monitor.walk([&](sim::SimObserverReadsBeginOp) { hasBegin = true; });
    if (hasBegin)
      return;
    Block *evalBlock = nullptr;
    monitor.walk([&](sim::SimMonitorCurrentOp current) {
      for (Operation *user : current->getUsers())
        if (auto branch = dyn_cast<cf::CondBranchOp>(user))
          evalBlock = branch.getTrueDest();
    });
    if (!evalBlock && compares)
      evalBlock = compares->getBlock();
    if (!evalBlock)
      return;
    OpBuilder builder = OpBuilder::atBlockBegin(evalBlock);
    sim::SimObserverReadsBeginOp::create(builder, evalBlock->front().getLoc(),
                                         monitor.getArgument(0));
  }

  static Reads collectReads(sim::SimFuncOp function,
                            const HandleDataflowResult &handles,
                            SymbolTable &symbols,
                            const analysis::ClassDispatchAnalysis &classes,
                            const DenseSet<int64_t> &sampledDynamicSites) {
    Reads reads;
    if (function.getBody().empty())
      return reads;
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
      if (auto sampled = dyn_cast<sim::SimSampledReadOp>(op)) {
        SmallVector<Signal, 1> sigs = getSignals(handles, sampled.getSource());
        reads.signals.insert_range(sigs);
        reads.sampledSignals.insert_range(sigs);
        for (const Signal &signal : sigs)
          reads.selections[signal].push_back(
              sampledSelection(sampled, handles));
        if (holdsContainer(sampled.getResult().getType())) {
          reads.managed = true;
          reads.sampledManaged = true;
          reads.sampledContainerSignals.insert_range(sigs);
        }
        return;
      }
      if (auto clocked = dyn_cast<sim::SimClockedSampleReadOp>(op)) {
        if (clocked.getStrictlyPrior() && clocked.getDepth() == 1 &&
            clocked.getAge() == 0 &&
            sampledDynamicSites.contains(clocked.getId()))
          reads.sampledDynamicSites.insert(clocked.getId());
        return;
      }
      if (isa<sim::SimClassSampledOp>(op)) {
        reads.managed = true;
        reads.sampledManaged = true;
        return;
      }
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
  /// evaluation reports. Adds to `selected` the virtual-interface targets of
  /// this wait's secondary observers (IEEE 1800-2023 25.9).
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
    DenseSet<Signal> waitSelected;
    for (Value observer : wait.getPrimaries().drop_front())
      for (Value dependency : getBinding(observer).getDependencies())
        for (const Signal &signal : getSignals(handles, dependency))
          if (!named.contains(signal))
            waitSelected.insert(signal);
    selected.insert_range(waitSelected);
    OpBuilder builder(binding);
    Value context = wait->getParentOfType<sim::SimFuncOp>().getArgument(0);
    SmallVector<Value> added;
    for (const Signal &signal : reads) {
      if (named.contains(signal) || waitSelected.contains(signal))
        continue;
      Type type = signal.first == ComputeResourceKind::Event
                      ? Type(sim::EventType::get(builder.getContext()))
                      : types.lookup(signal);
      if (!type)
        continue;
      added.push_back(
          materializeSignal(builder, binding.getLoc(), context, signal, type));
      named.insert(signal);
    }
    if (managed)
      added.push_back(
          sim::SimManagedWatchNullOp::create(builder, binding.getLoc()));
    binding.getValuesMutable().append(added);
  }
};
} // namespace
} // namespace talos
