//===- ReportMonitorReads.cpp - What a $monitor waits for --------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Runtime/OutputItemFlags.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringExtras.h"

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

/// The formal parameter indices of the enclosing function that `handle` can
/// name.
SmallVector<unsigned, 1> getFormals(const HandleDataflowResult &handles,
                                    Value handle) {
  SmallVector<unsigned, 1> formals;
  auto add = [&](const analysis::HandleFact &fact) {
    if (fact.formal)
      formals.push_back(*fact.formal);
    return fact.formal.has_value();
  };
  if (auto fact = handles.facts.find(handle);
      fact != handles.facts.end() && add(fact->second))
    return formals;
  if (auto candidates = handles.candidates.find(handle);
      candidates != handles.candidates.end())
    for (const analysis::HandleFact &fact : candidates->second)
      add(fact);
  return formals;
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

/// One direct call to a defined function and the signals or caller formals
/// passed in each argument position.
struct DirectCall {
  Operation *callee = nullptr;
  bool unconditional = false;
  SmallVector<SmallVector<Signal, 1>> argSignals;
  SmallVector<SmallVector<unsigned, 1>> argFormals;
};

/// What one function reads, split between reads executed on every call and
/// reads that depend on a branch or virtual dispatch.
struct Reads {
  llvm::SetVector<Signal> unconditionalSignals;
  llvm::SetVector<Signal> conditionalSignals;
  llvm::SetVector<unsigned> unconditionalFormals;
  llvm::SetVector<unsigned> conditionalFormals;
  SmallVector<DirectCall> directCalls;
  SmallVector<Operation *> conditionalCallees;
  bool managed = false;
};

/// A Preponed dynamic sampler (IEEE 1800-2023 16.5.1) for a `$sampled`
/// expression over a dynamic container or string.
struct SampledDynamicSite {
  Operation *sampler = nullptr;
  sim::SimFuncOp evaluator;
  SmallVector<std::pair<Signal, Type>> captures;
  llvm::SetVector<Signal> dependencies;
  bool allCapturesResolved = true;
  bool managed = false;
};

/// Appends the net operands of a formatted output operation that a static `%v`
/// conversion reads the strength of (IEEE 1800-2023 21.2.1.4, 21.3.3). A
/// run-time format reports strength reads during formatting only when `%v`
/// executes.
void collectStaticStrengthNets(ValueRange items, ArrayRef<int32_t> itemFlags,
                               SmallVectorImpl<Value> &strengthNets) {
  SmallVector<char, 8> pending;
  size_t nextPending = 0;
  bool unknownFormat = false;
  unsigned itemIndex = 0;
  for (int32_t flags : itemFlags) {
    const unsigned operands = talos_rt_output_item_operands(flags);
    if (operands > items.size() - itemIndex)
      break;
    if (operands == 0) {
      if (nextPending < pending.size())
        ++nextPending;
      continue;
    }
    Value first = items[itemIndex];
    if (operands == 1 && isa<sim::StringType>(first.getType()) &&
        (flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0)
      return;
    if (operands == 1 && isa<sim::BytesType>(first.getType())) {
      pending.clear();
      nextPending = 0;
      unknownFormat = false;
      if (auto constant = first.getDefiningOp<sim::SimBytesConstantOp>()) {
        StringRef format = constant.getValue();
        for (size_t pos = 0; (pos = format.find('%', pos)) != StringRef::npos;) {
          ++pos;
          if (pos == format.size())
            break;
          if (format[pos] == '%') {
            ++pos;
            continue;
          }
          for (; pos != format.size(); ++pos) {
            char ch = format[pos];
            if (llvm::isAlpha(ch)) {
              char lower = llvm::toLower(ch);
              if (lower != 'm' && lower != 'l')
                pending.push_back(lower);
              ++pos;
              break;
            }
          }
        }
      } else {
        unknownFormat = true;
      }
      itemIndex += operands;
      continue;
    }
    char spec = nextPending < pending.size() ? pending[nextPending++] : 0;
    if ((flags & TALOS_RT_OUTPUT_ITEM_NET) != 0 &&
        (spec == 'v' || unknownFormat)) {
      Value net = items[itemIndex + operands - 1];
      if (isa<sim::NetType>(net.getType()))
        strengthNets.push_back(net);
    }
    itemIndex += operands;
  }
}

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

    DenseMap<int64_t, SampledDynamicSite> sampledDynamicSites =
        collectSampledDynamicSites(design, handles, symbols);

    llvm::MapVector<Operation *, Reads> functions;
    auto getReads = [&](sim::SimFuncOp function) -> const Reads & {
      auto [entry, added] = functions.insert({function, Reads()});
      if (added)
        entry->second = collectReads(function, handles.analyze(function),
                                     symbols, classes, sampledDynamicSites);
      return entry->second;
    };
    // Complete each dynamic sampler's dependency set with what its evaluator
    // and its callees read.
    for (auto &[siteID, site] : sampledDynamicSites) {
      if (!site.evaluator || site.evaluator.isExternal())
        continue;
      llvm::SetVector<Operation *> evalReached;
      evalReached.insert(site.evaluator);
      for (unsigned index = 0; index != evalReached.size(); ++index) {
        auto current = cast<sim::SimFuncOp>(evalReached[index]);
        Reads own = collectReads(current, handles.analyze(current), symbols,
                                 classes, sampledDynamicSites);
        site.dependencies.insert_range(own.unconditionalSignals);
        site.dependencies.insert_range(own.conditionalSignals);
        for (const DirectCall &call : own.directCalls) {
          evalReached.insert(call.callee);
          for (const auto &sigs : call.argSignals)
            site.dependencies.insert_range(sigs);
        }
        evalReached.insert_range(own.conditionalCallees);
        site.managed |= own.managed;
      }
    }
    // Per function, the signals whose reads must be reported at run time
    // because a reaching monitor reads them through a virtual interface (25.9),
    // a virtual method override (8.20), or a conditional branch.
    DenseMap<Operation *, DenseSet<Signal>> selectedForFunction;
    for (sim::SimFuncOp monitor : monitors) {
      sim::SimMonitorChangedOp compares;
      monitor.walk([&](sim::SimMonitorChangedOp op) { compares = op; });
      if (compares && activations.has(monitor, Analysis::FollowsTime)) {
        OpBuilder builder(compares);
        sim::SimMonitorReadOp::create(builder, compares.getLoc(),
                                      sim::MonitorReadKind::Time, Value{});
      }
      struct ReachState {
        bool uncond = false;
        bool cond = false;
        DenseMap<unsigned, llvm::SetVector<Signal>> uncondArgs;
        DenseMap<unsigned, llvm::SetVector<Signal>> condArgs;
      };
      llvm::MapVector<Operation *, ReachState> reach;
      reach[monitor].uncond = true;
      bool changed = true;
      while (changed) {
        changed = false;
        for (unsigned index = 0; index != reach.size(); ++index) {
          Operation *funcOp = reach.begin()[index].first;
          const Reads &own = getReads(cast<sim::SimFuncOp>(funcOp));
          const bool funcUncond = reach[funcOp].uncond;
          const bool funcCond = reach[funcOp].cond;
          for (Operation *callee : own.conditionalCallees) {
            ReachState &dst = reach[callee];
            if (!dst.cond) {
              dst.cond = true;
              changed = true;
            }
          }
          for (const DirectCall &call : own.directCalls) {
            const bool callUncond = funcUncond && call.unconditional;
            ReachState &dst = reach[call.callee];
            if (callUncond ? !dst.uncond : !dst.cond) {
              (callUncond ? dst.uncond : dst.cond) = true;
              changed = true;
            }
            for (unsigned arg = 0; arg != call.argSignals.size(); ++arg) {
              SmallVector<Signal, 4> uncondPassed;
              SmallVector<Signal, 4> condPassed;
              auto &destUncond = callUncond ? uncondPassed : condPassed;
              llvm::append_range(destUncond, call.argSignals[arg]);
              const auto &src = reach[funcOp];
              for (unsigned formal : call.argFormals[arg]) {
                if (auto found = src.uncondArgs.find(formal);
                    found != src.uncondArgs.end())
                  llvm::append_range(destUncond, found->second);
                if (funcCond || !call.unconditional)
                  if (auto found = src.condArgs.find(formal);
                      found != src.condArgs.end())
                    llvm::append_range(condPassed, found->second);
              }
              for (const Signal &signal : uncondPassed)
                if (dst.uncondArgs[arg].insert(signal))
                  changed = true;
              for (const Signal &signal : condPassed)
                if (dst.condArgs[arg].insert(signal))
                  changed = true;
            }
          }
        }
      }
      llvm::SetVector<Signal> unconditionalReads;
      llvm::SetVector<Signal> conditionalReads;
      bool managed = false;
      for (const auto &[funcOp, state] : reach) {
        const Reads &own = getReads(cast<sim::SimFuncOp>(funcOp));
        managed |= own.managed;
        conditionalReads.insert_range(own.conditionalSignals);
        if (state.uncond) {
          unconditionalReads.insert_range(own.unconditionalSignals);
          for (unsigned formal : own.unconditionalFormals)
            if (auto found = state.uncondArgs.find(formal);
                found != state.uncondArgs.end())
              unconditionalReads.insert_range(found->second);
          for (unsigned formal : own.conditionalFormals)
            if (auto found = state.uncondArgs.find(formal);
                found != state.uncondArgs.end())
              conditionalReads.insert_range(found->second);
        }
        if (state.cond)
          conditionalReads.insert_range(own.unconditionalSignals);
        for (unsigned formal : own.unconditionalFormals)
          if (auto found = state.condArgs.find(formal);
              found != state.condArgs.end())
            conditionalReads.insert_range(found->second);
        for (unsigned formal : own.conditionalFormals)
          if (auto found = state.condArgs.find(formal);
              found != state.condArgs.end())
            conditionalReads.insert_range(found->second);
      }
      // Events are not reported through monitor.read signal, so keep them in
      // the primary observer.
      llvm::SetVector<Signal> conditionalOnly;
      for (const Signal &signal : conditionalReads) {
        if (signal.first == ComputeResourceKind::Event)
          unconditionalReads.insert(signal);
        else if (!unconditionalReads.contains(signal))
          conditionalOnly.insert(signal);
      }
      if (managed)
        ensureObserverReadsBegin(monitor, compares);
      const HandleDataflowResult signals = handles.analyze(monitor);
      DenseSet<Signal> monitorSelected;
      monitor.walk([&](sim::SimSuspendObserveOp wait) {
        nameReads(design, symbols, wait, signals, types, unconditionalReads,
                  conditionalOnly, managed, monitorSelected);
      });
      if (!monitorSelected.empty())
        for (const auto &[funcOp, state] : reach)
          selectedForFunction[funcOp].insert_range(monitorSelected);
    }

    for (auto &[operation, reads] : functions) {
      auto function = cast<sim::SimFuncOp>(operation);
      const HandleDataflowResult handle = handles.analyze(function);
      auto foundSelected = selectedForFunction.find(operation);
      const DenseSet<Signal> *selected =
          foundSelected != selectedForFunction.end() ? &foundSelected->second
                                                     : nullptr;
      DenseSet<std::pair<Block *, Operation *>> watchedSamplers;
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
        auto reportSelected = [&](Value source) {
          if (!selected || selected->empty())
            return;
          SmallVector<Signal, 1> signals = getSignals(handle, source);
          if (signals.empty()
                  ? !isOwnStorage(source)
                  : llvm::any_of(signals, [&](const Signal &signal) {
                      return selected->contains(signal);
                    }))
            report(sim::MonitorReadKind::Signal, source);
        };
        if (auto format = dyn_cast<sim::SimStringOutputFormatOp>(read)) {
          SmallVector<Value, 2> nets;
          collectStaticStrengthNets(format.getItems(), format.getItemFlags(),
                                    nets);
          for (Value net : nets)
            if (!isDecided(net))
              report(sim::MonitorReadKind::Strength, net);
        } else if (auto display = dyn_cast<sim::SimDisplayOp>(read)) {
          SmallVector<Value, 2> nets;
          collectStaticStrengthNets(display.getItems(), display.getItemFlags(),
                                    nets);
          for (Value net : nets)
            if (!isDecided(net))
              report(sim::MonitorReadKind::Strength, net);
        } else if (auto sampled = dyn_cast<sim::SimSampledReadOp>(read)) {
          report(sim::MonitorReadKind::Sampled, sampled.getSource());
          reportSelected(sampled.getSource());
        } else if (auto clocked = dyn_cast<sim::SimClockedSampleReadOp>(read)) {
          if (!clocked.getStrictlyPrior() || clocked.getDepth() != 1 ||
              clocked.getAge() != 0)
            return;
          auto found = sampledDynamicSites.find(clocked.getId());
          if (found == sampledDynamicSites.end())
            return;
          OpBuilder builder(clocked);
          Location loc = clocked.getLoc();
          Value siteId =
              arith::ConstantIntOp::create(builder, loc, clocked.getId(), 64);
          sim::SimMonitorReadOp::create(builder, loc,
                                        sim::MonitorReadKind::Sampled, siteId);
          const SampledDynamicSite &site = found->second;
          if (!site.managed ||
              !watchedSamplers.insert({clocked->getBlock(), site.sampler})
                   .second)
            return;
          Value context = clocked.getExecutionContext();
          sim::SimFuncOp evaluator = site.evaluator;
          if (evaluator && site.allCapturesResolved &&
              !activations.has(evaluator, Analysis::Writes)) {
            SmallVector<Value> operands{context};
            for (const auto &[signal, type] : site.captures)
              operands.push_back(
                  materializeSignal(builder, loc, context, signal, type));
            sim::SimCallOp::create(
                builder, loc, evaluator.getFunctionType().getResults(),
                evaluator.getSymNameAttr(), operands, ArrayAttr{},
                ArrayAttr{});
          } else {
            for (const Signal &signal : site.dependencies) {
              auto ref = dyn_cast_or_null<sim::RefType>(types.lookup(signal));
              if (!ref || !isa<sim::QueueType, sim::DynamicArrayType,
                               sim::AssocArrayType>(ref.getElementType()))
                continue;
              Value storage =
                  materializeSignal(builder, loc, context, signal, ref);
              Value container = sim::SimRefLoadOp::create(
                  builder, loc, ref.getElementType(), storage);
              Value watch = sim::SimManagedWatchOp::create(
                  builder, loc, sim::ManagedWatchType::get(&getContext()),
                  container, sim::ManagedWatchKind::ContainerSize);
              sim::SimObserverManagedReadOp::create(builder, loc, context,
                                                    watch);
            }
          }
        } else if (isa<sim::SimRefLoadOp, sim::SimRefCopyOp, sim::SimNetReadOp,
                       sim::SimNetCountDriversOp, sim::SimArgumentRefFromRefOp>(
                       read)) {
          reportSelected(read->getOperand(0));
        }
      });
    }
  }

private:
  static DenseMap<int64_t, SampledDynamicSite>
  collectSampledDynamicSites(sim::SimDesignOp design,
                             const analysis::HandleDataflowAnalysis &handles,
                             SymbolTable &symbols) {
    DenseMap<int64_t, SampledDynamicSite> sites;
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
        SmallVector<int64_t, 2> ids;
        for (Operation &operation : *wait.getContinuation())
          if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(operation);
              update && update.getDepth() == 1 &&
              initialized.contains(update.getId()))
            ids.push_back(update.getId());
        if (ids.empty())
          return;
        auto binding =
            wait.getPrimaries().front().getDefiningOp<sim::SimObserverBindOp>();
        if (!binding)
          return;
        const HandleDataflowResult samplerHandles = handles.analyze(sampler);
        SampledDynamicSite site;
        site.sampler = sampler;
        site.evaluator = symbols.lookup<sim::SimFuncOp>(binding.getEvaluator());
        for (Value capture : binding.getCaptures()) {
          SmallVector<Signal, 1> resolved = getSignals(samplerHandles, capture);
          if (resolved.size() == 1)
            site.captures.emplace_back(resolved.front(), capture.getType());
          else
            site.allCapturesResolved = false;
        }
        for (Value dependency : binding.getDependencies())
          site.dependencies.insert_range(
              getSignals(samplerHandles, dependency));
        for (int64_t id : ids)
          sites.try_emplace(id, site);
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

  static Reads
  collectReads(sim::SimFuncOp function, const HandleDataflowResult &handles,
               SymbolTable &symbols,
               const analysis::ClassDispatchAnalysis &classes,
               const DenseMap<int64_t, SampledDynamicSite> &sampledSites) {
    Reads reads;
    if (function.getBody().empty())
      return reads;
    DominanceInfo dominance(function);
    const bool isMonitor = sim::has<sim::metadata::PersistentMonitor>(function);
    sim::SimMonitorChangedOp compares;
    Block *evalBlock = nullptr;
    SmallVector<Block *, 4> returnBlocks;
    if (isMonitor) {
      function.walk([&](sim::SimMonitorChangedOp op) { compares = op; });
      function.walk([&](sim::SimMonitorCurrentOp current) {
        for (Operation *user : current->getUsers())
          if (auto branch = dyn_cast<cf::CondBranchOp>(user))
            evalBlock = branch.getTrueDest();
      });
      if (!evalBlock && compares)
        evalBlock = compares->getBlock();
    } else {
      function.walk([&](sim::SimReturnOp ret) {
        if (dominance.isReachableFromEntry(ret->getBlock()))
          returnBlocks.push_back(ret->getBlock());
      });
    }
    auto isUnconditionalBlock = [&](Block *block) -> bool {
      if (isMonitor)
        return !compares || (dominance.dominates(evalBlock, block) &&
                             dominance.dominates(block, compares->getBlock()));
      if (block == &function.getBody().front())
        return true;
      return !returnBlocks.empty() &&
             llvm::all_of(returnBlocks, [&](Block *ret) {
               return dominance.dominates(block, ret);
             });
    };
    auto lookupCallee = [&](Attribute callee) -> sim::SimFuncOp {
      auto symbol = dyn_cast_or_null<SymbolRefAttr>(callee);
      auto target =
          symbol ? symbols.lookup<sim::SimFuncOp>(symbol.getLeafReference())
                 : sim::SimFuncOp{};
      return (target && !target.isExternal()) ? target : sim::SimFuncOp{};
    };
    function.walk([&](Operation *op) {
      const bool unconditional = isUnconditionalBlock(op->getBlock());
      reads.managed |= isa<sim::SimObserverManagedReadOp>(op);
      if (auto clocked = dyn_cast<sim::SimClockedSampleReadOp>(op);
          clocked && clocked.getStrictlyPrior() && clocked.getDepth() == 1 &&
          clocked.getAge() == 0) {
        if (auto found = sampledSites.find(clocked.getId());
            found != sampledSites.end()) {
          reads.unconditionalSignals.insert_range(found->second.dependencies);
          reads.managed |= found->second.managed;
        }
      }
      if (auto method = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
        auto handle =
            cast<sim::ClassHandleType>(method.getReceiver().getType());
        for (auto target : classes.compatibleImplementations(
                 classes.lookup(handle), method.getSlot(),
                 method.getSignatureId(), /*isTask=*/false))
          if (sim::SimFuncOp impl = lookupCallee(target.getImplementationAttr()))
            reads.conditionalCallees.push_back(impl);
        for (Value operand : op->getOperands()) {
          reads.conditionalSignals.insert_range(getSignals(handles, operand));
          reads.conditionalFormals.insert_range(getFormals(handles, operand));
        }
        return;
      }
      if (auto direct = dyn_cast<CallOpInterface>(op)) {
        if (sim::SimFuncOp target = lookupCallee(
                dyn_cast<SymbolRefAttr>(direct.getCallableForCallee()))) {
          DirectCall call;
          call.callee = target;
          call.unconditional = unconditional;
          for (Value operand : direct.getArgOperands()) {
            call.argSignals.push_back(getSignals(handles, operand));
            call.argFormals.push_back(getFormals(handles, operand));
          }
          reads.directCalls.push_back(std::move(call));
          return;
        }
      }
      if (isView(op) || isa<sim::SimObserverBindOp>(op))
        return;
      auto &signalSet = unconditional ? reads.unconditionalSignals
                                      : reads.conditionalSignals;
      auto &formalSet = unconditional ? reads.unconditionalFormals
                                      : reads.conditionalFormals;
      for (Value operand : op->getOperands()) {
        signalSet.insert_range(getSignals(handles, operand));
        formalSet.insert_range(getFormals(handles, operand));
      }
    });
    return reads;
  }

  static FlatSymbolRefAttr
  getConditionalEvaluator(sim::SimDesignOp design, SymbolTable &symbols,
                          sim::SimObserverBindOp firstBinding) {
    if (firstBinding.getCaptureCount() == 0)
      return firstBinding.getEvaluatorAttr();
    auto monitor = firstBinding->getParentOfType<sim::SimFuncOp>();
    std::string baseName = (monitor.getSymName() + ".$monitor_conditional").str();
    std::string name = baseName;
    for (unsigned suffix = 1; symbols.lookup(name); ++suffix)
      name = baseName + "." + std::to_string(suffix);
    uint64_t nextCodeUnitID = 1;
    uint64_t scopeID = 0;
    auto firstEval =
        symbols.lookup<sim::SimFuncOp>(firstBinding.getEvaluator());
    for (auto decl : design.getOps<sim::SimCodeUnitDeclOp>()) {
      if (decl.getId() >= nextCodeUnitID)
        nextCodeUnitID = decl.getId() + 1;
      if (firstEval && firstEval.getCodeUnitId() &&
          decl.getId() == *firstEval.getCodeUnitId())
        scopeID = decl.getScopeId();
    }
    MLIRContext *context = design.getContext();
    Location loc = monitor.getLoc();
    OpBuilder designBuilder(monitor);
    sim::SimCodeUnitDeclOp::create(
        designBuilder, loc, nextCodeUnitID, scopeID, sim::EntryKind::Observer,
        designBuilder.getStringAttr(name),
        designBuilder.getStringAttr("sensitivity"),
        designBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attrs{
        designBuilder.getNamedAttr(
            "code_unit_id", designBuilder.getI64IntegerAttr(nextCodeUnitID)),
        designBuilder.getNamedAttr("internal", designBuilder.getUnitAttr()),
        designBuilder.getNamedAttr("home_region", monitor.getHomeRegionAttr()),
        designBuilder.getNamedAttr("domain", monitor.getDomainAttr()),
        sim::named<sim::metadata::HierarchicalName>(
            designBuilder.getStringAttr(name)),
        sim::named<sim::metadata::ObserverResult>(
            designBuilder.getI32IntegerAttr(1)),
        ::talos::schedule::named<::talos::schedule::Field::ObserverWidth>(
            designBuilder.getI32IntegerAttr(1)),
        ::talos::schedule::named<::talos::schedule::Field::ObserverFourState>(
            designBuilder.getBoolAttr(false))};
    auto funcType = FunctionType::get(context, {sim::ContextType::get(context)},
                                      {designBuilder.getI1Type()});
    auto evaluator = sim::SimFuncOp::create(
        designBuilder, loc, designBuilder.getStringAttr(name), funcType,
        sim::EntryKind::Observer, attrs);
    evaluator.setPrivate();
    evaluator.setArgAttr(
        0, "simulation.capture_kind",
        designBuilder.getI32IntegerAttr(
            static_cast<int32_t>(sim::CaptureKind::Context)));
    Block *entry = evaluator.getBody().empty() ? evaluator.addEntryBlock()
                                               : &evaluator.getBody().front();
    OpBuilder body = OpBuilder::atBlockEnd(entry);
    Value one = arith::ConstantIntOp::create(body, loc, 1, 1);
    sim::SimReturnOp::create(body, loc, ValueRange{one});
    sim::mark<sim::metadata::Lowered>(evaluator);
    symbols.insert(evaluator);
    return FlatSymbolRefAttr::get(context, name);
  }

  /// Adds to the first observer of `wait` what it does not name yet of the
  /// unconditional signals that the monitor reads, and a place for the objects
  /// that the evaluation reports. Moves or places conditional-only signals into
  /// a secondary observer and adds them (along with virtual-interface targets)
  /// to `selected` so only the reads executed at run time enter the wait set.
  static void nameReads(sim::SimDesignOp design, SymbolTable &symbols,
                        sim::SimSuspendObserveOp wait,
                        const HandleDataflowResult &handles,
                        const DenseMap<Signal, Type> &types,
                        const llvm::SetVector<Signal> &unconditionalReads,
                        const llvm::SetVector<Signal> &conditionalOnly,
                        bool managed, DenseSet<Signal> &selected) {
    auto getBinding = [](Value observer) {
      return observer.getDefiningOp<sim::SimObserverBindOp>();
    };
    sim::SimObserverBindOp binding = getBinding(wait.getPrimaries().front());
    DenseSet<Signal> named;
    SmallVector<Value> movedToConditional;
    SmallVector<unsigned> eraseFromPrimary;
    for (unsigned index = binding.getCaptureCount();
         index != binding.getValues().size(); ++index) {
      Value dependency = binding.getValues()[index];
      managed &= !isa<sim::ManagedWatchType>(dependency.getType());
      SmallVector<Signal, 1> depSignals = getSignals(handles, dependency);
      if (isa<sim::RefType, sim::NetType>(dependency.getType()) &&
          !depSignals.empty() &&
          llvm::all_of(depSignals, [&](const Signal &signal) {
            return conditionalOnly.contains(signal);
          })) {
        movedToConditional.push_back(dependency);
        eraseFromPrimary.push_back(index);
      } else {
        named.insert_range(depSignals);
      }
    }
    for (unsigned index : llvm::reverse(eraseFromPrimary))
      binding->eraseOperand(index);
    DenseSet<Signal> waitSelected;
    for (Value observer : wait.getPrimaries().drop_front())
      for (Value dependency : getBinding(observer).getDependencies())
        for (const Signal &signal : getSignals(handles, dependency))
          if (!named.contains(signal))
            waitSelected.insert(signal);
    OpBuilder builder(binding);
    Value context = wait->getParentOfType<sim::SimFuncOp>().getArgument(0);
    SmallVector<Value> added;
    for (const Signal &signal : unconditionalReads) {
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

    SmallVector<Value> conditionalDeps(movedToConditional.begin(),
                                       movedToConditional.end());
    DenseSet<Signal> movedSignals;
    for (Value dep : movedToConditional)
      movedSignals.insert_range(getSignals(handles, dep));
    for (const Signal &signal : conditionalOnly) {
      if (named.contains(signal) || waitSelected.contains(signal) ||
          movedSignals.contains(signal))
        continue;
      Type type = types.lookup(signal);
      if (!type)
        continue;
      conditionalDeps.push_back(
          materializeSignal(builder, binding.getLoc(), context, signal, type));
      movedSignals.insert(signal);
    }
    waitSelected.insert_range(movedSignals);
    selected.insert_range(waitSelected);
    if (conditionalDeps.empty())
      return;
    if (wait.getPrimaries().size() > 1) {
      sim::SimObserverBindOp secondary = getBinding(wait.getPrimaries()[1]);
      if (secondary->hasOneUse()) {
        secondary->moveBefore(wait);
        secondary.getValuesMutable().append(conditionalDeps);
        return;
      }
    }
    OpBuilder waitBuilder(wait);
    FlatSymbolRefAttr evaluator =
        getConditionalEvaluator(design, symbols, binding);
    Value secondary = sim::SimObserverBindOp::create(
        waitBuilder, wait.getLoc(),
        sim::ObserverType::get(waitBuilder.getContext(),
                               waitBuilder.getI1Type()),
        evaluator, conditionalDeps, waitBuilder.getI32IntegerAttr(0));
    Value initial = arith::ConstantIntOp::create(waitBuilder, wait.getLoc(), 0,
                                                 1);
    SmallVector<Value> newValues;
    llvm::append_range(newValues, wait.getPrimaries());
    newValues.push_back(secondary);
    llvm::append_range(newValues, wait.getInitialValues());
    newValues.push_back(initial);
    llvm::append_range(newValues, wait.getConditions());
    llvm::append_range(newValues, wait.getContinuationOperands());
    wait.getValuesMutable().assign(newValues);
    SmallVector<int32_t> edges(wait.getEdges().begin(), wait.getEdges().end());
    edges.push_back(static_cast<int32_t>(sim::EdgeKind::Change));
    wait.setEdgesAttr(waitBuilder.getDenseI32ArrayAttr(edges));
    SmallVector<int32_t> condIndices(wait.getConditionIndices().begin(),
                                     wait.getConditionIndices().end());
    condIndices.push_back(-1);
    wait.setConditionIndicesAttr(waitBuilder.getDenseI32ArrayAttr(condIndices));
  }
};
} // namespace
} // namespace talos
