//===- VPIGateExposureAnalysis.cpp - State published before a gate site --===//

#include "talos/Analysis/VPIGateExposureAnalysis.h"

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Analysis/CallGraph.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/DenseAnalysis.h"
#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/SCCIterator.h"

using namespace mlir;

namespace talos::analysis {
namespace {

bool isSiteDrive(Operation *op) {
  return sim::has<sim::metadata::VpiDelaySite>(op);
}

/// An update the NBA region applies, after the activation (IEEE 1800-2023
/// 4.5): it publishes nothing while the activation runs.
bool isDeferredUpdate(Operation *op) {
  return isa<sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
             sim::SimManagedNBAEnqueueMaskedOp,
             sim::SimReferencePathNBAEnqueueOp, sim::SimPowerNBAOp,
             sim::SimPowerNBAViewOp, sim::SimPowerCancelNBAOp>(op);
}

/// Add to `exposure` the design state `op` itself may publish before it
/// returns. A simulation.call publishes what its callee does, which the
/// caller judges from the callee's summary.
void collectPublication(Operation *op, const HandleFacts &facts,
                        VPIGateExposure &exposure) {
  if (isMemoryEffectFree(op) || isDeferredUpdate(op) ||
      isa<sim::SimSpawnOp>(op))
    return;
  // A bank store that leaves its net unresolved publishes nothing; the store
  // that completes the logical update publishes the net
  // (TALOS_RT_DB_STORE_STATE_DEFER_NET_RESOLUTION).
  if (schedule::has<schedule::Field::DeferNetResolution>(op))
    return;
  if (auto drive = dyn_cast<sim::SimDriverDriveDelayedNetOp>(op);
      drive && drive.getDeferResolution())
    return;
  // A named event's trigger runs its value change callbacks (38.36.1).
  if (auto trigger = dyn_cast<sim::SimEventTriggerOp>(op)) {
    if (!trigger.getNonblocking() && !trigger.getDelay())
      exposure.unknown = true;
    return;
  }
  auto effects = dyn_cast<MemoryEffectOpInterface>(op);
  if (!effects) {
    exposure.unknown |= !op->hasTrait<OpTrait::HasRecursiveMemoryEffects>();
    return;
  }
  SmallVector<MemoryEffects::EffectInstance> instances;
  effects.getEffects(instances);
  auto targets = [&](SmallVectorImpl<Value> &values) {
    for (Value operand : op->getOperands())
      if (isa<sim::RefType, sim::DriverType, sim::NetType>(operand.getType()))
        values.push_back(operand);
  };
  for (const MemoryEffects::EffectInstance &instance : instances) {
    if (!isa<MemoryEffects::Write>(instance.getEffect()) ||
        !isa<sim::StorageResource, sim::NetResource>(instance.getResource()))
      continue;
    SmallVector<Value, 2> values;
    if (Value value = instance.getValue())
      values.push_back(value);
    else
      targets(values);
    if (values.empty()) {
      exposure.unknown = true;
      continue;
    }
    for (Value value : values) {
      auto fact = facts.find(value);
      if (fact == facts.end()) {
        exposure.unknown = true;
        continue;
      }
      const HandleFact &handle = fact->second;
      using Resource = schedule::ComputeResourceKind;
      if (handle.resource == Resource::Local)
        continue;
      if ((handle.resource != Resource::Net &&
           handle.resource != Resource::Storage) ||
          !handle.descriptor) {
        exposure.unknown = true;
        continue;
      }
      // A dynamic selection may write any bit of its root.
      uint64_t low = handle.dynamic ? 0 : handle.low;
      uint64_t width = handle.dynamic ? handle.rootWidth : handle.width;
      if (!width) {
        exposure.unknown = true;
        continue;
      }
      exposure.ranges.push_back(
          {handle.resource, *handle.descriptor, low, width});
    }
  }
}

/// Whether `function`, with its callees, may write design state that a
/// value change callback watches, by its compute-graph effect summary. A
/// write through a formal writes the caller's actual argument. A function
/// without a summary may write anything.
bool publishesDesignState(sim::SimFuncOp function) {
  ArrayAttr summary = function.getEffectSummaryAttr();
  if (!summary)
    return true;
  return llvm::any_of(summary, [](Attribute attribute) {
    auto effect = dyn_cast<schedule::ComputeEffectAttr>(attribute);
    if (!effect)
      return true;
    using Kind = schedule::ComputeEffectKind;
    return (effect.getEffect() == Kind::Write ||
            effect.getEffect() == Kind::Drive ||
            effect.getEffect() == Kind::Trigger) &&
           effect.getTarget() != schedule::ComputeTargetKind::Local;
  });
}

/// Whether a site drive may run at or after a program point before the
/// activation suspends or returns.
class SiteDriveAhead final : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool ahead = false;

  ChangeResult raise(bool value) {
    if (!value || ahead)
      return ChangeResult::NoChange;
    ahead = true;
    return ChangeResult::Change;
  }
  ChangeResult meet(const AbstractDenseLattice &rhs) override {
    return raise(static_cast<const SiteDriveAhead &>(rhs).ahead);
  }
  void print(raw_ostream &os) const override {
    os << (ahead ? "site drive ahead" : "no site drive ahead");
  }
};

class SiteDriveAheadAnalysis final
    : public dataflow::DenseBackwardDataFlowAnalysis<SiteDriveAhead> {
public:
  SiteDriveAheadAnalysis(DataFlowSolver &solver, SymbolTableCollection &symbols,
                         const VPIGateExposureAnalysis &calls)
      : DenseBackwardDataFlowAnalysis(solver, symbols), calls(calls) {}

  LogicalResult visitOperation(Operation *op, const SiteDriveAhead &after,
                               SiteDriveAhead *before) override {
    bool ahead = isSiteDrive(op);
    if (auto summary = calls.calleeSummary(op))
      ahead |= summary->siteDrive;
    // A suspension ends the activation: the site drives after it run in a
    // later one, after the runtime has moved the code (VPIGateDelays.cpp).
    if (!sim::isSuspensionOp(op))
      ahead |= after.ahead;
    propagateIfChanged(before, before->raise(ahead));
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const SiteDriveAhead &after,
                                    SiteDriveAhead *before) override {
    (void)visitOperation(call, after, before);
  }

private:
  void setToExitState(SiteDriveAhead *) override {}
  const VPIGateExposureAnalysis &calls;
};

} // namespace

VPIGateExposureAnalysis::VPIGateExposureAnalysis(sim::SimDesignOp design)
    : handles(design) {
  for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
    functions[function.getSymNameAttr()] = function;
  // Callees first: the call graph's strongly connected components come in
  // post-order. The functions of one component may each run all of it.
  CallGraph graph(design);
  for (auto scc = llvm::scc_begin(static_cast<const CallGraph *>(&graph));
       !scc.isAtEnd(); ++scc) {
    Summary combined;
    SmallVector<Operation *, 1> members;
    for (CallGraphNode *node : *scc) {
      if (node->isExternal())
        continue;
      auto function =
          dyn_cast<sim::SimFuncOp>(node->getCallableRegion()->getParentOp());
      if (!function)
        continue;
      members.push_back(function);
      combined.publishes |= publishesDesignState(function);
      function.walk([&](Operation *op) {
        combined.siteDrive |= isSiteDrive(op);
        combined.foreign |= mayRunForeignDesignCode(op, /*contextOnly=*/true);
        auto call = dyn_cast<sim::SimCallOp>(op);
        if (!call)
          return;
        auto callee = functions.find(call.getCalleeAttr().getAttr());
        if (callee == functions.end()) {
          combined.publishes = true;
          return;
        }
        // A member of this component has no summary yet; the union covers it.
        if (auto summary = summaries.find(callee->second);
            summary != summaries.end()) {
          combined.siteDrive |= summary->second.siteDrive;
          combined.foreign |= summary->second.foreign;
          combined.publishes |= summary->second.publishes;
        }
      });
    }
    for (Operation *member : members)
      summaries[member] = combined;
  }
}

std::optional<VPIGateExposureAnalysis::Summary>
VPIGateExposureAnalysis::calleeSummary(Operation *op) const {
  auto call = dyn_cast<sim::SimCallOp>(op);
  if (!call)
    return std::nullopt;
  auto callee = functions.find(call.getCalleeAttr().getAttr());
  if (callee == functions.end())
    return std::nullopt;
  auto summary = summaries.find(callee->second);
  return summary == summaries.end() ? std::nullopt
                                    : std::optional(summary->second);
}

bool VPIGateExposureAnalysis::holdsSiteDrive(sim::SimFuncOp function) const {
  auto summary = summaries.find(function);
  return summary != summaries.end() && summary->second.siteDrive;
}

FailureOr<VPIGateExposure>
VPIGateExposureAnalysis::analyze(sim::SimFuncOp function) const {
  VPIGateExposure exposure;
  if (!holdsSiteDrive(function))
    return exposure;
  SymbolTableCollection symbols;
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<SiteDriveAheadAnalysis>(symbols, *this);
  if (failed(solver.initializeAndRun(function)))
    return function.emitError("could not analyze the design state published "
                              "before VPI delay site drives");
  HandleDataflowResult facts = handles.analyze(function);
  bool invalid = false;
  function.walk([&](Operation *op) {
    if (op == function.getOperation())
      return;
    auto *executable = solver.lookupState<dataflow::Executable>(
        solver.getProgramPointBefore(op->getBlock()));
    if (executable && !executable->isLive())
      return;
    // A missing state is no proof that no site drive lies ahead.
    auto *after =
        solver.lookupState<SiteDriveAhead>(solver.getProgramPointAfter(op));
    if (after && !after->ahead)
      return;
    std::optional<Summary> summary = calleeSummary(op);
    if (mayRunForeignDesignCode(op, /*contextOnly=*/true) ||
        (summary && summary->foreign)) {
      op->emitError("internal error: foreign code may run before a VPI delay "
                    "site drive in one activation, whose gate needs delay "
                    "cells");
      invalid = true;
      return;
    }
    // A suspension's own effects happen as the activation ends.
    if (sim::isSuspensionOp(op))
      return;
    if (isa<sim::SimCallOp>(op)) {
      exposure.unknown |= !summary || summary->publishes;
      return;
    }
    // A class method or task may write any state its class can reach, not
    // only its handle operands.
    if (isa<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
            sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(op)) {
      exposure.unknown = true;
      return;
    }
    collectPublication(op, facts.facts, exposure);
  });
  if (invalid)
    return failure();
  return exposure;
}

} // namespace talos::analysis
