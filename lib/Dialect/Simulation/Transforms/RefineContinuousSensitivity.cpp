//===- RefineContinuousSensitivity.cpp - Exact wakeup ranges ------------===//
//
// IEEE 1800-2023 10.3.2 updates a continuous assignment when its RHS changes.
// Sparse handle provenance bounds every load, including dynamic selections.
// A pure, stateless activation with one unconditional, exclusively owned store
// cannot publish a change when none of those ranges changed. An always_comb or
// always_latch procedure (9.2.2.2.1, 11.5.3) and a continuous assignment with
// branches need the proof of RedundantWakeupAnalysis instead.
// Analysis and view planning finish before any executable IR is rewritten.
//===----------------------------------------------------------------------===//

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/RedundantWakeupAnalysis.h"
#include "talos/Analysis/StorageAccessInventory.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Analysis/WaitCoverage.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "llvm/ADT/DenseMap.h"

using namespace mlir;
namespace talos {
#define GEN_PASS_DEF_TALOSSIMREFINECONTINUOUSSENSITIVITYPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"
namespace {
using analysis::HandleFact;

bool overlaps(const HandleFact &a, const HandleFact &b) {
  return a.descriptor == b.descriptor && a.width && b.width &&
         (a.low <= b.low ? b.low - a.low < a.width : a.low - b.low < b.width);
}

// The most separate members of an aggregate that are told from its padding.
constexpr size_t maxRuns = 1024;

struct TalosSimRefineContinuousSensitivityPass
    : impl::TalosSimRefineContinuousSensitivityPassBase<
          TalosSimRefineContinuousSensitivityPass> {
  using Base::Base;
  void runOnOperation() override {
    auto design = getOperation();
    if (vpi != "off" && vpi != "read" && vpi != "full") {
      design.emitError("invalid VPI sensitivity contract");
      return signalPassFailure();
    }
    if (vpi == "full" ||
        (vpi == "read" &&
         (!native::has<native::ReadableEvalState>(
              design->getParentOfType<ModuleOp>()) ||
          !analysis::DPIEffectAnalysis(design).exportsAreTransparent())))
      return;
    analysis::HandleDataflowAnalysis handles(design);
    analysis::StorageAccessInventory inventory(design, handles);
    if (!inventory.isValid())
      return;
    // The proofs need the waits as the inventory found them, so this is first.
    unsigned narrowed = narrowProcedures(design, handles, inventory);
    unsigned refined = refineSingleAssignments(design, inventory);
    numRefined += refined;
    numNarrowed += narrowed;
    if (native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))
      emitRemark(design.getLoc())
          << "talos continuous sensitivity: refined=" << uint64_t(refined)
          << " narrowed=" << uint64_t(narrowed);
  }

  unsigned
  refineSingleAssignments(sim::SimDesignOp design,
                          const analysis::StorageAccessInventory &inventory) {
    // External mutation can restore a destination independently of its RHS.
    // Overrides also invalidate the ordinary continuous-assignment contract.
    if (design
            .walk([](Operation *op) {
              return analysis::mayRunForeignDesignCode(op) ||
                             isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                                 sim::SimReleaseOverrideOp>(op)
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted())
      return 0;
    unsigned refined = 0;
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
      // Port-copy cohorts currently rely on shared whole-root watches for
      // body fusion. Narrowing them fragments native dispatch, so keep that
      // representation until the cohort planner can preserve those groups.
      if (function.getEntryKind() != sim::EntryKind::Continuous)
        continue;
      auto instance = inventory.getInstance(function);
      if (!instance || function.getHomeRegion() != sim::EventRegion::Active ||
          !inventory.hasMatchingBindings(function))
        continue;
      auto &derived = inventory.getFacts(function);
      sim::SimDriverDriveOp drive;
      SmallVector<sim::SimRefStoreOp> stores;
      SmallVector<sim::SimRefLoadOp> loads;
      bool safe = true;
      function.walk([&](Operation *op) {
        if (op == function)
          return;
        if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
          stores.push_back(store);
        else if (auto update = dyn_cast<sim::SimDriverDriveOp>(op)) {
          safe &= !drive;
          drive = update;
        } else if (auto load = dyn_cast<sim::SimRefLoadOp>(op))
          loads.push_back(load);
        else if (!isMemoryEffectFree(op) && !sim::isSuspensionOp(op) &&
                 !isa<cf::BranchOp>(op))
          safe = false;
      });
      // One unconditional RHS evaluation per activation. General procedural
      // bodies need a separate idempotence and source-sensitivity proof.
      auto changeWait = analysis::getChangeWait(function);
      if (!safe || !changeWait)
        continue;
      Operation *wait = changeWait->op;
      if (drive) {
        // Folding a quiet event can leave a constant contribution with
        // no inputs. Drive it once at startup (10.3.2, 15.5.3).
        auto arg = dyn_cast<BlockArgument>(drive.getDriver());
        if (!arg || arg.getOwner() != &function.getBody().front() ||
            !arg.hasOneUse() || !stores.empty() || !loads.empty() ||
            drive->getBlock() != wait->getBlock() ||
            wait->getSuccessor(0) != drive->getBlock() ||
            analysis::carriesState(*changeWait) ||
            !matchPattern(drive.getValue(), m_Constant()))
          continue;
        auto handle = instance.getOperand(arg.getArgNumber())
                          .getDefiningOp<sim::SimContextDriverOp>();
        if (handle && handle->hasOneUse() &&
            inventory.getDriverHandleCount(handle.getId()) == 1) {
          OpBuilder b(wait);
          sim::SimReturnOp::create(b, wait->getLoc(), ValueRange{});
          wait->erase();
          ++refined;
        }
        continue;
      }
      if (stores.size() != 1 || loads.empty())
        continue;
      auto store = stores.front();
      if (store->getBlock() != wait->getBlock() ||
          wait->getSuccessor(0) != store->getBlock() ||
          analysis::carriesState(*changeWait))
        continue;
      auto output = derived.find(store.getReference());
      if (output == derived.end() || !output->second.descriptor ||
          output->second.dynamic)
        continue;
      auto destination = inventory.getDeclaration(*output->second.descriptor);
      if (!destination || destination.getLifetime() != sim::Lifetime::Design ||
          destination.getObservability() ==
              schedule::ComputeObservabilityKind::ExternallyWritable)
        continue;
      if (inventory.hasOtherWriter(
              *output->second.descriptor, output->second.low,
              output->second.width,
              [&](Operation *writer) { return writer == store; }))
        safe = false;
      analysis::MustDefinitionAnalysis must(
          function, {store},
          [](Operation *op) { return sim::isSuspensionOp(op); });
      if (!safe || !must.containsBefore(store, wait))
        continue;
      analysis::Ranges reads;
      for (auto load : loads) {
        // Sparse handle provenance retains the static parent of a dynamic
        // selection. Never watch just its currently selected element.
        auto range = analysis::getHandleRange(derived, load.getReference());
        if (!range || overlaps(output->second,
                               derived.find(load.getReference())->second)) {
          safe = false;
          break;
        }
        reads.push_back(*range);
      }
      safe &= llvm::all_of(changeWait->watched, [](Value value) {
        return isa<sim::RefType>(value.getType());
      });
      analysis::normalize(reads);
      if (!safe)
        continue;
      // Lowering may have left out bits that a load has but nothing uses.
      auto used = analysis::getDemandedReads(function, derived);
      if (!used ||
          !analysis::coversReads(derived, changeWait->watched, *used) ||
          !narrowWait(inventory, derived, *changeWait, reads))
        continue;
      ++refined;
    }
    return refined;
  }

  /// The bits that a wait watches, without those between the members of an
  /// unpacked aggregate. None if they are not known.
  static analysis::Ranges getWatchedBits(const analysis::HandleFacts &facts,
                                         Value watched) {
    auto range = analysis::getHandleRange(facts, watched);
    if (!range || facts.find(watched)->second.dynamic)
      return {};
    Type type = getElementType(watched);
    if (!sim::getPackedWidth(type))
      if (auto runs = analysis::getLogicalStorageRuns(type, maxRuns)) {
        analysis::Ranges bits;
        for (auto [low, width] : *runs)
          bits.push_back({range->root, range->low + low, width});
        return bits;
      }
    return {*range};
  }

  static Type getElementType(Value handle) {
    if (auto net = dyn_cast<sim::NetType>(handle.getType()))
      return net.getElementType();
    return cast<sim::RefType>(handle.getType()).getElementType();
  }

  /// Drops the bits that a combinational process waits for but never reads,
  /// where nothing can see whether the process runs after they change.
  unsigned narrowProcedures(sim::SimDesignOp design,
                            const analysis::HandleDataflowAnalysis &handles,
                            const analysis::StorageAccessInventory &inventory) {
    struct Candidate {
      sim::SimFuncOp function;
      analysis::ChangeWait wait;
    };
    SmallVector<sim::SimFuncOp> processes;
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>())
      if (!function.isExternal() &&
          (function.getEntryKind() == sim::EntryKind::AlwaysComb ||
           function.getEntryKind() == sim::EntryKind::AlwaysLatch ||
           function.getEntryKind() == sim::EntryKind::Continuous))
        processes.push_back(function);
    // Most processes use all that they wait for. They need no proof.
    std::vector<std::optional<Candidate>> found(processes.size());
    analysis::parallelForChunked(
        &getContext(), processes.size(), [&](size_t index) {
          sim::SimFuncOp function = processes[index];
          auto wait = analysis::getChangeWait(function);
          if (!wait || !llvm::all_of(wait->watched, [](Value watched) {
                return isa<sim::RefType, sim::NetType>(watched.getType());
              }))
            return;
          // refineSingleAssignments has a simpler proof for one assignment.
          if (function.getEntryKind() == sim::EntryKind::Continuous &&
              wait->op->getSuccessor(0) == wait->op->getBlock())
            return;
          const analysis::HandleFacts &facts = inventory.getFacts(function);
          auto reads = analysis::getDemandedReads(function, facts);
          if (!reads || llvm::any_of(wait->watched, [&](Value watched) {
                return !analysis::subtract(getWatchedBits(facts, watched),
                                           *reads)
                            .empty();
              }))
            found[index] = Candidate{function, std::move(*wait)};
        });
    SmallVector<Candidate> candidates;
    SmallVector<sim::SimFuncOp> functions;
    for (auto &candidate : found)
      if (candidate) {
        functions.push_back(candidate->function);
        candidates.push_back(std::move(*candidate));
      }
    if (candidates.empty())
      return 0;
    analysis::RedundantWakeupAnalysis wakeups(design, handles, inventory,
                                              /*valuesObserved=*/vpi != "off");
    wakeups.analyze(functions);
    unsigned narrowed = 0;
    for (Candidate &candidate : candidates)
      if (const analysis::Ranges *inputs =
              wakeups.getInputs(candidate.function))
        narrowed +=
            narrowWait(inventory, inventory.getFacts(candidate.function),
                       candidate.wait, *inputs);
    return narrowed;
  }

  /// The views of `watched`, a handle with the given bits, that have all of the
  /// needed bits. None if the whole object is best.
  static SmallVector<sim::StorageView>
  planViews(const analysis::StorageAccessInventory &inventory,
            const analysis::HandleFacts &facts, Value watched,
            const analysis::Ranges &bits, const analysis::Ranges &needed) {
    if (analysis::subtract(bits, needed).empty())
      return {};
    const HandleFact &fact = facts.find(watched)->second;
    Type type = getElementType(watched);
    auto getView = [&](uint64_t low, uint64_t end) {
      return sim::getCoveringView(type, low - fact.low, end - low);
    };
    // A view for each needed part would cost a subscription and a wakeup for
    // each part when the whole object changes, while a change between two parts
    // costs one run that nothing can see. So there is one view, except where
    // the design writes the parts, and what is between them, separately.
    SmallVector<sim::StorageView> views;
    uint64_t low = needed.front().low, end = low;
    for (const analysis::Range &part : needed) {
      if (part.low > end &&
          fact.resource == schedule::ComputeResourceKind::Storage &&
          inventory.isWrittenApart(*fact.descriptor, end, part.low - end)) {
        auto view = getView(low, end);
        // The view of parts of several members can have the gap too.
        if (view && view->width == end - low) {
          views.push_back(std::move(*view));
          low = part.low;
        }
      }
      end = part.low + part.width;
    }
    auto last = getView(low, end);
    if (last && (views.empty() || last->width == end - low)) {
      views.push_back(std::move(*last));
    } else if (!views.empty()) {
      auto all = getView(needed.front().low, end);
      views.clear();
      if (all)
        views.push_back(std::move(*all));
    }
    if (views.size() == 1 && views.front().path.empty() &&
        views.front().width == sim::getProvenanceSpan(type))
      views.clear();
    return views;
  }

  /// Lets the wait watch only the parts of each object that have all of
  /// `inputs`. Returns whether the wait changed.
  static bool narrowWait(const analysis::StorageAccessInventory &inventory,
                         const analysis::HandleFacts &facts,
                         const analysis::ChangeWait &wait,
                         const analysis::Ranges &inputs) {
    struct Part {
      Value watched;
      SmallVector<sim::StorageView> views;
    };
    SmallVector<Part> parts;
    bool changed = false;
    for (Value value : wait.watched) {
      analysis::Ranges bits = getWatchedBits(facts, value);
      analysis::Ranges needed = analysis::intersect(bits, inputs);
      if (needed.empty() && !bits.empty()) {
        changed = true;
        continue;
      }
      parts.push_back(
          {value, planViews(inventory, facts, value, bits, needed)});
      changed |= !parts.back().views.empty();
    }
    // A process without inputs keeps its wait: it must not end.
    if (!changed || parts.empty())
      return false;
    OpBuilder builder(wait.op);
    Location loc = wait.op->getLoc();
    SmallVector<Value> values;
    for (Part &part : parts) {
      if (part.views.empty())
        values.push_back(part.watched);
      for (const sim::StorageView &view : part.views)
        values.push_back(
            sim::createStorageView(builder, loc, part.watched, view));
    }
    SmallVector<int32_t> edges(values.size(),
                               static_cast<int32_t>(sim::EdgeKind::Change));
    if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait.op)) {
      llvm::append_range(values, any.getContinuationOperands());
      any.getValuesMutable().assign(values);
      any.setEdgesAttr(builder.getDenseI32ArrayAttr(edges));
      return true;
    }
    auto change = cast<sim::SimSuspendChangeOp>(wait.op);
    if (values.size() == 1) {
      change.getWatchedMutable().assign(values.front());
      return true;
    }
    llvm::append_range(values, change.getContinuationOperands());
    auto any = sim::SimSuspendAnyOp::create(
        builder, loc, values, builder.getDenseI32ArrayAttr(edges),
        change.getSiteAttr(), change.getResumeRegionAttr(),
        change.getContinuation());
    any->setDiscardableAttrs(change->getDiscardableAttrDictionary());
    change.erase();
    return true;
  }
};
} // namespace
} // namespace talos
