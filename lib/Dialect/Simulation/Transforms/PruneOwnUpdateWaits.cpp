//===- PruneOwnUpdateWaits.cpp - Waits without the process's own updates --===//
//
// An always_comb or always_latch procedure does not wait for what it writes
// itself (IEEE 1800-2023 9.2.2.2.1). A <= takes effect when the procedure
// already waits again, so where it may write what the wait watches, the wait
// carries `schedule.own_updates_ignored_wait`, and the runtime compares the
// process of each update with the one that waits. That keeps the process and
// the clocks of the whole design out of the compiled schedule. If nothing else
// writes a variable, no update of it can wake the process, and the wait can
// leave the variable out instead. An application that puts a value there does
// not change that: the block does not wait for an expression that it writes,
// whoever else writes it (9.2.2.2.1 b).
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/ProcessWriteAnalysis.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPRUNEOWNUPDATEWAITSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
using analysis::HandleFacts;
using analysis::ProcessWriteAnalysis;
using analysis::Ranges;

/// The most views that take the place of one watched variable.
constexpr unsigned maxViews = 16;

/// Whether a variable of this type changes only where an operation refers to
/// it. The elements of a container also change behind its handle. A wait for a
/// class handle, an event or a virtual interface watches only the handle.
bool changesByReference(Type type) {
  if (analysis::isPlainValueType(type) ||
      isa<FloatType, sim::StringType, sim::ClassHandleType, sim::EventType,
          sim::VirtualInterfaceType>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return changesByReference(array.getElementType());
  if (!isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type))
    return false;
  return llvm::all_of(
      llvm::seq<unsigned>(0, sim::getAggregateNumElements(type)),
      [&](unsigned index) {
        return changesByReference(sim::getAggregateElementType(type, index));
      });
}

bool containsUnpackedUnion(Type type) {
  return type
      .walk([](sim::UnpackedUnionType) { return WalkResult::interrupt(); })
      .wasInterrupted();
}

class TalosSimPruneOwnUpdateWaitsPass final
    : public impl::TalosSimPruneOwnUpdateWaitsPassBase<
          TalosSimPruneOwnUpdateWaitsPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    SmallVector<Operation *> waits;
    bool changed = false;
    for (auto function : design.getOps<sim::SimFuncOp>()) {
      if (function.getEntryKind() != sim::EntryKind::AlwaysComb &&
          function.getEntryKind() != sim::EntryKind::AlwaysLatch)
        continue;
      for (Block &block : function.getBody()) {
        Operation *wait = block.getTerminator();
        if (!isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp>(wait))
          continue;
        if (vpi == "full" &&
            schedule::has<schedule::metadata::proceduralEventWait>(wait)) {
          schedule::set<schedule::metadata::takesClientChanges>(
              wait, UnitAttr::get(&getContext()));
          changed = true;
        }
        if (schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(wait))
          waits.push_back(wait);
      }
    }
    if (waits.empty()) {
      if (!changed)
        markAllAnalysesPreserved();
      return;
    }
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      variables.try_emplace(storage.getId(), storage);
    analysis::HandleDataflowAnalysis handles(design);
    ProcessWriteAnalysis writes(design, handles);
    // Every plan is made before the first wait changes, as both analyses
    // describe the design as it is now.
    llvm::DenseMap<Operation *, HandleFacts> facts;
    llvm::DenseMap<Operation *, SmallVector<Operation *>> taskScopes;
    SmallVector<Plan> plans;
    for (Operation *wait : waits) {
      auto process = wait->getParentOfType<sim::SimFuncOp>();
      if (writes.getProcess(process) != process)
        continue;
      auto [entry, inserted] = facts.try_emplace(process);
      if (inserted) {
        entry->second = handles.derive(process);
        process.walk([&](sim::SimProcessOwnUpdatesOp scope) {
          taskScopes[process].push_back(scope);
        });
      }
      auto scopes = taskScopes.find(process);
      const bool callsTask = scopes != taskScopes.end();
      plans.push_back(plan(wait, process, entry->second, writes, callsTask));
      if (callsTask && plans.back().ignoresOwnUpdates)
        scopes->second.clear();
    }
    for (const Plan &plan : plans)
      apply(plan);
    // No wait asks any more whose the updates are.
    for (auto &[process, scopes] : taskScopes)
      for (Operation *scope : scopes)
        scope->erase();
    variables.clear();
  }

private:
  /// What takes the place of a watched operand: the views, or the operand
  /// itself if there are none.
  struct Watch {
    Value value;
    int32_t edge;
    SmallVector<sim::StorageView> views;
  };
  struct Plan {
    Operation *wait;
    SmallVector<Watch> watches;
    bool changed = false;
    /// Whether an own update can still reach a watched bit.
    bool ignoresOwnUpdates = false;
  };

  /// `callsTask`: some of the writes of the process are those of a task. They
  /// wake the block (9.2.2.2.1), so it still watches what they change.
  Plan plan(Operation *wait, sim::SimFuncOp process, const HandleFacts &facts,
            ProcessWriteAnalysis &writes, bool callsTask) {
    Plan plan{wait, {}};
    auto keep = [&](Value value, int32_t edge, bool ownUpdates) {
      plan.watches.push_back({value, edge, {}});
      plan.ignoresOwnUpdates |= ownUpdates;
    };
    auto visit = [&](Value value, int32_t edge) {
      if (isa<sim::NetType>(value.getType()))
        return keep(value, edge, writes.mayDriveNet(process));
      auto reference = dyn_cast<sim::RefType>(value.getType());
      auto fact = facts.find(value);
      if (!reference || !sim::isChangeWait(edge) || fact == facts.end() ||
          fact->second.resource != schedule::ComputeResourceKind::Storage ||
          !fact->second.descriptor || !fact->second.width)
        return keep(value, edge, true);
      uint64_t id = *fact->second.descriptor;
      sim::SimStorageDeclOp variable = variables.lookup(id);
      Type type = reference.getElementType();
      if (!variable || variable.getLifetime() != sim::Lifetime::Design ||
          !changesByReference(type))
        return keep(value, edge, true);
      Ranges watched{{id, fact->second.low, fact->second.width}};
      auto updates =
          writes.getUpdates(id, fact->second.low, fact->second.width, process);
      Ranges alone = analysis::subtract(updates.own, updates.others);
      Ranges rest = analysis::subtract(watched, alone);
      if (callsTask || rest == watched)
        return keep(value, edge,
                    !analysis::intersect(watched, updates.own).empty());
      // The bits of a union belong to several members, and those of an element
      // that an index selects are not known.
      SmallVector<sim::StorageView> views;
      if (!rest.empty() &&
          (fact->second.dynamic || containsUnpackedUnion(type)))
        return keep(value, edge, true);
      for (const analysis::Range &range : rest)
        if (!sim::planStorageViews(type, range.low - fact->second.low,
                                   range.width, maxViews, views) ||
            views.size() > maxViews)
          return keep(value, edge, true);
      plan.changed = true;
      // Only padding is left, which nothing changes.
      if (views.empty())
        return;
      plan.watches.push_back({value, edge, std::move(views)});
      plan.ignoresOwnUpdates |= !analysis::intersect(rest, updates.own).empty();
    };
    if (auto change = dyn_cast<sim::SimSuspendChangeOp>(wait))
      visit(change.getWatched(), static_cast<int32_t>(sim::EdgeKind::Change));
    else
      for (auto [value, edge] :
           llvm::zip_equal(cast<sim::SimSuspendAnyOp>(wait).getWatched(),
                           cast<sim::SimSuspendAnyOp>(wait).getEdges()))
        visit(value, edge);
    return plan;
  }

  void apply(const Plan &plan) {
    Operation *wait = plan.wait;
    if (!plan.ignoresOwnUpdates) {
      schedule::remove<schedule::metadata::ownUpdatesIgnoredWait>(wait);
      ++numStaticWaits;
    }
    if (!plan.changed)
      return;
    OpBuilder builder(wait);
    Location location = wait->getLoc();
    SmallVector<Value> values;
    SmallVector<int32_t> edges;
    for (const Watch &watch : plan.watches) {
      if (watch.views.empty())
        values.push_back(watch.value);
      for (const sim::StorageView &view : watch.views)
        values.push_back(
            sim::createStorageView(builder, location, watch.value, view));
      edges.resize(values.size(), watch.edge);
    }
    // Nothing can wake the process again (9.2.2.2.1).
    if (values.empty()) {
      sim::SimReturnOp::create(builder, location, ValueRange{});
      wait->erase();
      return;
    }
    auto change = dyn_cast<sim::SimSuspendChangeOp>(wait);
    auto any = dyn_cast<sim::SimSuspendAnyOp>(wait);
    ValueRange continuation = change
                                  ? ValueRange(change.getContinuationOperands())
                                  : ValueRange(any.getContinuationOperands());
    auto site = change ? change.getSiteAttr() : any.getSiteAttr();
    auto region =
        change ? change.getResumeRegionAttr() : any.getResumeRegionAttr();
    Block *next = wait->getSuccessor(0);
    Operation *replacement;
    if (values.size() == 1 &&
        edges.front() == static_cast<int32_t>(sim::EdgeKind::Change)) {
      replacement = sim::SimSuspendChangeOp::create(
          builder, location, values.front(), continuation, site, region, next);
    } else {
      llvm::append_range(values, continuation);
      replacement = sim::SimSuspendAnyOp::create(
          builder, location, values, builder.getDenseI32ArrayAttr(edges), site,
          region, next);
    }
    replacement->setDiscardableAttrs(wait->getDiscardableAttrDictionary());
    wait->erase();
  }

  llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> variables;
};
} // namespace
} // namespace talos
