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
      SmallVector<Operation *> waits;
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
        else if (isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp>(op))
          waits.push_back(op);
        else if (!isMemoryEffectFree(op) && !isa<cf::BranchOp>(op))
          safe = false;
      });
      // One unconditional RHS evaluation per activation. General procedural
      // bodies need a separate idempotence and source-sensitivity proof.
      if (!safe || waits.size() != 1)
        continue;
      Operation *wait = waits.front();
      if (drive) {
        // Folding a quiet event can leave a constant contribution with
        // no inputs. Drive it once at startup (10.3.2, 15.5.3).
        auto arg = dyn_cast<BlockArgument>(drive.getDriver());
        if (!arg || arg.getOwner() != &function.getBody().front() ||
            !arg.hasOneUse() || !stores.empty() || !loads.empty() ||
            drive->getBlock() != wait->getBlock() ||
            wait->getSuccessor(0) != drive->getBlock() ||
            wait->getSuccessor(0)->getNumArguments() != 0 ||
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
          wait->getSuccessor(0)->getNumArguments() != 0)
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
        auto found = derived.find(load.getReference());
        if (found == derived.end() || !found->second.descriptor ||
            !found->second.width || overlaps(output->second, found->second)) {
          safe = false;
          break;
        }
        // Sparse handle provenance retains the static parent of a dynamic
        // selection. Never watch just its currently selected element.
        auto root = analysis::ActivationMemoryAnalysis::getRoot(
            found->second.resource, *found->second.descriptor);
        safe &= root.has_value();
        if (root)
          reads.push_back({*root, found->second.low, found->second.width});
      }
      SmallVector<Value> watched;
      if (auto change = dyn_cast<sim::SimSuspendChangeOp>(wait))
        watched.push_back(change.getWatched());
      else {
        auto any = cast<sim::SimSuspendAnyOp>(wait);
        llvm::append_range(watched, any.getWatched());
        safe &= llvm::all_of(any.getEdges(), [](int32_t edge) {
          return edge == static_cast<int32_t>(sim::EdgeKind::Change);
        });
      }
      safe &= llvm::all_of(watched, [](Value value) {
        return isa<sim::RefType>(value.getType());
      });
      analysis::normalize(reads);
      if (!safe || !narrowWait(derived, wait, watched, reads))
        continue;
      ++refined;
    }
    return refined;
  }

  /// The bits that a wait watches, without those between the members of an
  /// unpacked aggregate. None if they are not known.
  static analysis::Ranges getWatchedBits(const analysis::HandleFacts &facts,
                                         Value watched) {
    auto fact = facts.find(watched);
    if (fact == facts.end() || !fact->second.descriptor || fact->second.dynamic)
      return {};
    auto root = analysis::ActivationMemoryAnalysis::getRoot(
        fact->second.resource, *fact->second.descriptor);
    if (!root)
      return {};
    Type type = getElementType(watched);
    if (!sim::getPackedWidth(type))
      if (auto runs = analysis::getLogicalStorageRuns(type, maxRuns)) {
        analysis::Ranges bits;
        for (auto [low, width] : *runs)
          bits.push_back({*root, fact->second.low + low, width});
        return bits;
      }
    return {{*root, fact->second.low, fact->second.width}};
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
      Operation *wait;
      SmallVector<Value> watched;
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
          Candidate candidate{function, nullptr, {}};
          bool single = true;
          function.walk([&](Operation *op) {
            if (sim::isSuspensionOp(op)) {
              single &= !candidate.wait;
              candidate.wait = op;
            }
          });
          if (auto change =
                  dyn_cast_or_null<sim::SimSuspendChangeOp>(candidate.wait))
            candidate.watched.push_back(change.getWatched());
          else if (auto any =
                       dyn_cast_or_null<sim::SimSuspendAnyOp>(candidate.wait))
            llvm::append_range(candidate.watched, any.getWatched());
          if (!single || candidate.watched.empty() ||
              !llvm::all_of(candidate.watched, [](Value watched) {
                return isa<sim::RefType, sim::NetType>(watched.getType());
              }))
            return;
          // refineSingleAssignments has a simpler proof for one assignment.
          if (function.getEntryKind() == sim::EntryKind::Continuous &&
              candidate.wait->getSuccessor(0) == candidate.wait->getBlock())
            return;
          const analysis::HandleFacts &facts = inventory.getFacts(function);
          auto reads = analysis::getDemandedReads(function, facts);
          if (!reads || llvm::any_of(candidate.watched, [&](Value watched) {
                return !analysis::subtract(getWatchedBits(facts, watched),
                                           *reads)
                            .empty();
              }))
            found[index] = std::move(candidate);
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
        narrowed += narrowWait(inventory.getFacts(candidate.function),
                               candidate.wait, candidate.watched, *inputs);
    return narrowed;
  }

  /// Lets the wait watch only the smallest view of each object that has all of
  /// `inputs`. Returns whether the wait changed.
  static bool narrowWait(const analysis::HandleFacts &facts, Operation *wait,
                         ArrayRef<Value> watched,
                         const analysis::Ranges &inputs) {
    struct Part {
      Value watched;
      std::optional<sim::StorageView> view;
    };
    SmallVector<Part> parts;
    bool changed = false;
    for (Value value : watched) {
      analysis::Ranges bits = getWatchedBits(facts, value);
      analysis::Ranges needed = analysis::intersect(bits, inputs);
      if (needed.empty() && !bits.empty()) {
        changed = true;
        continue;
      }
      Part part{value, {}};
      if (!analysis::subtract(bits, needed).empty()) {
        // A view for each needed part would cost a subscription and a wakeup
        // for each part when the whole object changes, while a change between
        // two parts costs one run that nothing can see. So the wait never has
        // more views than before.
        uint64_t base = facts.find(value)->second.low;
        uint64_t low = needed.front().low - base;
        uint64_t end = needed.back().low + needed.back().width - base;
        Type type = getElementType(value);
        part.view = sim::getCoveringView(type, low, end - low);
        if (part.view && part.view->path.empty() &&
            part.view->width == sim::getProvenanceSpan(type))
          part.view.reset();
        changed |= part.view.has_value();
      }
      parts.push_back(std::move(part));
    }
    // A process without inputs keeps its wait: it must not end.
    if (!changed || parts.empty())
      return false;
    OpBuilder builder(wait);
    SmallVector<Value> values;
    for (Part &part : parts)
      values.push_back(part.view
                           ? sim::createStorageView(builder, wait->getLoc(),
                                                    part.watched, *part.view)
                           : part.watched);
    if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait)) {
      unsigned count = values.size();
      llvm::append_range(values, any.getContinuationOperands());
      any.getValuesMutable().assign(values);
      any.setEdgesAttr(
          builder.getDenseI32ArrayAttr(SmallVector<int32_t>(count, 0)));
    } else
      cast<sim::SimSuspendChangeOp>(wait).getWatchedMutable().assign(
          values.front());
    return true;
  }
};
} // namespace
} // namespace talos
