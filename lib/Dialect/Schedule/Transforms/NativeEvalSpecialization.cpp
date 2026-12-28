// Native activation specialization preserves canonical fallback bodies.
#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationAOTPlanning.h"
#include "../../../Conversion/SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "NativeConditionalPromotion.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/Mem2Reg.h"
#include "mlir/Transforms/RegionUtils.h"
#include "talos/Analysis/AccessFootprintAnalysis.h"
#include "talos/Analysis/GuardedCover.h"
#include "talos/Analysis/LocalStorageAnalysis.h"
#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/StateDomainAnalysis.h"
#include "talos/Analysis/StaticSpecializationAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Conversion/SimulationToSchedule/Utils.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Schedule/Transforms/NativeTransforms.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/StableHandle.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
using namespace mlir;
namespace talos::detail {
namespace {

/// The managed root instrumentation of an activation (polled collection and
/// its root range: SimulationManagedRootInstrumentation): a polled collection,
/// the root range push and the conversion of its status. None reads or writes
/// design state, so none affects a route, a two-state variant or a probe.
bool isManagedRootInstrumentation(Operation *operation) {
  if (isa<sim::SimGCSafepointOp, schedule::NativeManagedRootPushOp>(operation))
    return true;
  if (auto status = dyn_cast<runtime::RTStatusFromBitsOp>(operation))
    return status->getOperand(0)
        .getDefiningOp<schedule::NativeManagedRootPushOp>() != nullptr;
  if (auto check = dyn_cast<sim::SimStatusCheckOp>(operation))
    return check.getRootRangePush();
  return false;
}

using analysis::isDirectOutput;

// A private implementation has its own executable code-unit identity. The
// canonical operation and its frozen source call descriptor remain paired.
void retargetPrivateCall(sim::SimCallOp call, FlatSymbolRefAttr target) {
  sim::remove<sim::metadata::VpiCallSite>(call);
  sim::remove<sim::metadata::VpiResolutionNet>(call);
  call.setCalleeAttr(target);
}

// Assertion control (IEEE 1800-2023 20.11) changes only through a control
// task, which a dry-run probe never admits, so a probe reads the enablement
// the attempt itself sees.
bool isAssertionControlRead(Operation *operation) {
  return isa<sim::SimAssertionEnabledOp, sim::SimAssertionActionStateOp>(
      operation);
}

struct OptionalPromotion {
  sim::SimFuncOp source;
  uint64_t cost;
  uint64_t benefit;
};

OptionalPromotion estimateOptionalPromotion(sim::SimFuncOp source,
                                            size_t rangeCount) {
  // Count the clone and charge one access per word of the four-word
  // reverse-index record. The benefit is the existing packed lowering's
  // estimate of removable unknown-plane work, in scalar operations.
  OptionalPromotion result{source, 4 * rangeCount, 0};
  source.walk([&](Operation *op) {
    ++result.cost;
    if (llvm::any_of(op->getOperandTypes(), detail::containsLogic))
      result.benefit += getUnknownPlaneWork(op);
  });
  return result;
}

/// Gives each two-state copy the list of the state its guard tests.
///
/// A copy with its own guard gets the ranges of that guard, or, where a path
/// predicate admits it, every range it reads or stores: the predicate tests
/// each of these accesses that the taken path executes. A copy that others
/// call without a new test gets only what the guard of every caller covers.
void recordGuardedCovers(ArrayRef<sim::SimFuncOp> variants,
                         SymbolTable &symbols,
                         const detail::NativeStateLayout &layout,
                         const analysis::HandleDataflowAnalysis &handles) {
  using analysis::GuardedCover;
  // Guards name physical bits. The bounds of different roots are disjoint.
  struct Root {
    uint64_t offset, width;
    schedule::ComputeResourceKind resource;
    uint64_t descriptor;
  };
  SmallVector<Root> roots;
  auto addRoots = [&](const DenseMap<uint64_t, uint64_t> &descriptors,
                      schedule::ComputeResourceKind resource) {
    for (auto [descriptor, handle] : descriptors) {
      talos_rt_stable_handle_v1 decoded{};
      if (!talos_rt_stable_handle_decode(handle, &decoded))
        continue;
      if (const auto *bound = layout.findBound(decoded.id);
          bound && bound->fourState)
        roots.push_back({bound->offset, bound->width, resource, descriptor});
    }
  };
  addRoots(layout.storage, schedule::ComputeResourceKind::Storage);
  addRoots(layout.nets, schedule::ComputeResourceKind::Net);
  llvm::sort(roots, [](const Root &lhs, const Root &rhs) {
    return lhs.offset < rhs.offset;
  });
  auto getTested = [&](sim::SimFuncOp source) {
    SmallVector<GuardedCover::Range> tested;
    auto ranges =
        schedule::get<schedule::Field::EvalLocalPromotionRanges>(source);
    for (int64_t index = 0; ranges && index + 1 < ranges.size(); index += 2) {
      uint64_t low = ranges[index], end = low + uint64_t(ranges[index + 1]);
      const Root *root = llvm::partition_point(roots, [&](const Root &root) {
        return root.offset + root.width <= low;
      });
      for (; root != roots.end() && root->offset < end; ++root) {
        uint64_t first = std::max(low, root->offset);
        uint64_t last = std::min(end, root->offset + root->width);
        tested.push_back({root->resource, root->descriptor,
                          first - root->offset, last - first});
      }
    }
    return GuardedCover(tested);
  };
  auto getAccessed = [&](sim::SimFuncOp function) {
    SmallVector<GuardedCover::Range> accessed;
    auto facts = handles.analyze(function).facts;
    function.walk([&](Operation *operation) {
      Value reference;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
        reference = load.getReference();
      else if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
        reference = read.getNet();
      else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
        reference = store.getReference();
      else
        return;
      auto fact = facts.find(reference);
      if (fact != facts.end() && fact->second.descriptor)
        accessed.push_back(
            {fact->second.resource, *fact->second.descriptor, fact->second.low,
             fact->second.width ? fact->second.width : fact->second.rootWidth});
    });
    return GuardedCover(accessed);
  };

  DenseMap<Operation *, std::optional<GuardedCover>> covers;
  DenseMap<Operation *, SmallVector<sim::SimFuncOp>> callees;
  SmallVector<sim::SimFuncOp> pending;
  for (sim::SimFuncOp variant : variants) {
    variant.walk([&](sim::SimCallOp call) {
      if (auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
          callee &&
          schedule::has<schedule::Field::EvalInductiveTwoState>(callee))
        callees[variant].push_back(callee);
    });
    auto &cover = covers[variant];
    auto source = symbols.lookup<sim::SimFuncOp>(
        schedule::get<schedule::Field::EvalFourStateSource>(variant)
            .getValue());
    if (schedule::has<schedule::Field::EvalPathKnownProbe>(variant)) {
      cover.emplace();
      GuardedCover::setPathState(variant, getAccessed(source));
    } else if (schedule::has<schedule::Field::EvalRawCaptures>(variant)) {
      cover = getTested(source);
    }
    if (cover)
      pending.push_back(variant);
  }
  // An unvisited callee is unconstrained; each caller can only narrow it.
  while (!pending.empty()) {
    sim::SimFuncOp caller = pending.pop_back_val();
    GuardedCover known = *covers[caller];
    for (sim::SimFuncOp callee : callees.lookup(caller)) {
      if (schedule::has<schedule::Field::EvalPathKnownProbe>(callee))
        continue;
      auto &cover = covers[callee];
      GuardedCover next = cover ? *cover : known;
      next.intersect(known);
      if (cover && *cover == next)
        continue;
      cover = std::move(next);
      pending.push_back(callee);
    }
  }
  for (sim::SimFuncOp variant : variants)
    if (auto &cover = covers[variant])
      GuardedCover::setState(variant, *cover);
}

void limitOptionalPromotions(ModuleOp module,
                             SmallVectorImpl<OptionalPromotion> &candidates,
                             llvm::SmallPtrSetImpl<Operation *> &eligible,
                             unsigned inductiveOwners) {
  uint64_t budget = schedule::getMaxInlineOperations(module);
  uint64_t total = 0;
  for (const auto &candidate : candidates)
    total += candidate.cost;
  if (total <= budget)
    return;

  // Keep the highest estimated savings per unit of growth; equal ratios
  // retain source order. Each independent raw activation can always run its
  // canonical four-state body and specialize narrower SSA regions locally.
  llvm::stable_sort(candidates, [](const auto &lhs, const auto &rhs) {
    return double(lhs.benefit) / lhs.cost > double(rhs.benefit) / rhs.cost;
  });
  unsigned local = 0;
  for (auto candidate : candidates) {
    if (candidate.benefit && candidate.cost <= budget) {
      budget -= candidate.cost;
      continue;
    }
    eligible.erase(candidate.source);
    schedule::remove<schedule::Field::EvalConditionallyTwoState>(
        candidate.source);
    schedule::remove<schedule::Field::EvalLocalPromotionRanges>(
        candidate.source);
    ++local;
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos four-state promotion: local=" << local
                 << " candidates=" << candidates.size() << " cost=" << total
                 << " inductive=" << inductiveOwners << '\n';
}

} // namespace
/// Preserve the compact-NBA conversion proof on the operation that consumes
/// it. Function and NBA conversion patterns may run in either order, so the
/// NBA lowering must not depend on its parent function still being present.
void annotateCompactNBAMetadata(ModuleOp module) {
  MLIRContext *context = module.getContext();
  sim::forEachDesignOp(module, [&](sim::SimFuncOp function) {
    if (!::talos::schedule::has<::talos::schedule::Field::EvalSelectedTwoState>(
            function))
      return;
    function.walk([&](sim::SimNBAEnqueueOp nba) {
      ::talos::schedule::set<schedule::metadata::evalCompactNBAMetadata>(
          nba, UnitAttr::get(context));
    });
  });
}

static void eraseEvalDiscardableStores(sim::SimFuncOp function) {
  SmallVector<sim::SimRefStoreOp> stores;
  function.walk([&](sim::SimRefStoreOp store) {
    if (::talos::schedule::has<schedule::metadata::evalDiscardableStore>(store))
      stores.push_back(store);
  });
  for (sim::SimRefStoreOp store : stores)
    store.erase();

  bool changed = true;
  while (changed) {
    changed = false;
    SmallVector<Operation *> deadViews;
    function.walk([&](Operation *operation) {
      if (isa<sim::SimContextStorageOp, sim::SimRefExtractOp,
              sim::SimRefDynExtractOp, sim::SimRefSubelementOp,
              sim::SimRefArrayElementOp>(operation) &&
          operation->getNumResults() == 1 && operation->use_empty())
        deadViews.push_back(operation);
    });
    for (Operation *operation : deadViews) {
      operation->erase();
      changed = true;
    }
  }
}

LogicalResult materializeEvalTwoStateVariants(
    ModuleOp module, sim::SimDesignOp design,
    const detail::NativeStateLayout &stateLayout, bool enabled,
    const DenseMap<uint64_t, uint32_t> &actorSlots) {
  // MaterializeComputeFusion may have prepared dormant-Tier1 helper proofs
  // before late AOT eligibility is known. No success or failure path may leak
  // those pass-only markers into bytecode or LLVM lowering.
  llvm::scope_exit discardPromotionProofs([&] {
    if (!design)
      return;
    design.walk([&](sim::SimRefStoreOp store) {
      ::talos::schedule::remove<schedule::metadata::evalDiscardableStore>(
          store);
    });
  });
  if (!enabled || !design)
    return success();
  // Variant materialization rewrites function bodies only, so one driver
  // index serves every source.
  analysis::HandleDataflowAnalysis designHandles(design);
  // Selecting the Eval architecture does not change the language's state
  // domain. Two-state variants still require the same inductive closure proof
  // as Auto and are selected only after their canonical unknown plane clears.
  constexpr bool forceTwoState = false;
  const bool specializeTwoState = isTwoStateSpecializationEnabled(module);
  auto domainProofs = StateDomainAnalysis::computeForSpecialization(design);
  if (failed(domainProofs))
    return failure();
  StateDomainAnalysis *domains = &domainProofs->first;
  StateDomainAnalysis *knownStateDomains = &domainProofs->second;

  // Proof propagation only changes attributes and bodies. Keep the symbol
  // inventory across those walks and maintain it for every generated or
  // rejected function below, rather than rescanning declarations per call
  // and rebuilding the complete table per variant.
  SymbolTable variantSymbols(design);
  // Whether an activation's call closure holds a cold leaf: a runtime
  // checkpoint that is no direct output. The canonical body would execute such
  // a leaf inline, so its activation needs a route that intercepts it.
  auto closureHasColdLeaf = [&](sim::SimFuncOp root) {
    SmallVector<sim::SimFuncOp> pending{root};
    llvm::SmallPtrSet<Operation *, 8> seen;
    while (!pending.empty()) {
      sim::SimFuncOp function = pending.pop_back_val();
      if (!seen.insert(function.getOperation()).second)
        continue;
      bool cold =
          function
              .walk([&](Operation *operation) {
                if (auto call = dyn_cast<sim::SimCallOp>(operation))
                  if (auto callee = variantSymbols.lookup<sim::SimFuncOp>(
                          call.getCallee());
                      callee && !callee.isExternal())
                    pending.push_back(callee);
                return sim::isColdRuntimeCheckpoint(operation) &&
                               !isDirectOutput(operation)
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted();
      if (cold)
        return true;
    }
    return false;
  };
  // Freeze source invocation edges before creating variants. Every closure
  // propagation below uses this index instead of repeatedly walking bodies.
  DenseMap<Operation *, SmallVector<Operation *>> sourceCallees, sourceCallers;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    function.walk([&](sim::SimCallOp call) {
      if (sim::SimFuncOp callee =
              variantSymbols.lookup<sim::SimFuncOp>(call.getCallee())) {
        sourceCallees[function].push_back(callee);
        sourceCallers[callee].push_back(function);
      }
    });
  // With frontend two-state semantics, integer computation needs no second
  // copy, readiness scan or promotion latch. Runtime checkpoints/output still
  // need the variant's hot/cold split, independently of state domain. Propagate
  // both requirements to callers.
  DenseSet<Operation *> needsVariant;
  SmallVector<Operation *> variantWorklist;
  const bool frontendTwoState = native::has<native::TwoState>(module);
  for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>()) {
    if (!frontendTwoState) {
      needsVariant.insert(function);
      continue;
    }
    bool needsOwnVariant = detail::containsLogic(function.getFunctionType());
    function.walk([&](Operation *op) {
      needsOwnVariant |=
          isDirectOutput(op) || sim::isColdRuntimeCheckpoint(op) ||
          llvm::any_of(op->getOperandTypes(), detail::containsLogic) ||
          llvm::any_of(op->getResultTypes(), detail::containsLogic);
      for (Region &region : op->getRegions())
        for (Block &block : region)
          needsOwnVariant |=
              llvm::any_of(block.getArgumentTypes(), detail::containsLogic);
    });
    if (needsOwnVariant && needsVariant.insert(function).second)
      variantWorklist.push_back(function);
  }
  while (!variantWorklist.empty())
    for (Operation *caller :
         sourceCallers.lookup(variantWorklist.pop_back_val()))
      if (needsVariant.insert(caller).second)
        variantWorklist.push_back(caller);
  SmallVector<sim::SimFuncOp> roots;
  llvm::SmallPtrSet<Operation *, 16> rootSet;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    IntegerAttr codeUnit = function.getCodeUnitIdAttr();
    if (!codeUnit || !actorSlots.contains(codeUnit.getUInt()))
      continue;
    // An actor's eval bodies: its activation entry and the continuations of
    // its Active handoffs, which execute under owners of their own.
    SmallVector<FlatSymbolRefAttr> bodies;
    if (auto body =
            ::talos::schedule::get<::talos::schedule::Field::EvalBody>(function))
      bodies.push_back(body);
    if (auto handoffs = ::talos::schedule::get<
            ::talos::schedule::Field::EvalHandoffBodies>(function))
      for (Attribute handoff : handoffs)
        bodies.push_back(cast<FlatSymbolRefAttr>(handoff));
    for (FlatSymbolRefAttr body : bodies) {
      sim::SimFuncOp target =
          variantSymbols.lookup<sim::SimFuncOp>(body.getValue());
      // Observer entry points are invoked independently by the runtime,
      // outside the generated eval coordinator's Tier-2 handoff. Keep their
      // canonical four-state body instead of manufacturing a coordinator-owned
      // route that has no valid initialization boundary.
      if (!target ||
          !::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
              target) ||
          ::talos::schedule::has<
              ::talos::schedule::Field::EvalInductiveTwoState>(target) ||
          target.getEntryKind() == sim::EntryKind::Observer)
        continue;
      if (rootSet.insert(target.getOperation()).second)
        roots.push_back(target);
    }
  }

  SmallVector<sim::SimFuncOp> sources;
  llvm::SmallPtrSet<Operation *, 32> sourceSet;
  if (forceTwoState)
    for (sim::SimFuncOp root : roots)
      if (sourceSet.insert(root.getOperation()).second)
        sources.push_back(root);
  for (sim::SimFuncOp root : roots) {
    if (forceTwoState)
      continue;
    SmallVector<sim::SimFuncOp> closure{root};
    llvm::SmallPtrSet<Operation *, 16> closureSet;
    for (size_t index = 0; index != closure.size(); ++index) {
      sim::SimFuncOp function = closure[index];
      if (!closureSet.insert(function.getOperation()).second)
        continue;
      function.walk([&](sim::SimCallOp call) {
        sim::SimFuncOp callee =
            variantSymbols.lookup<sim::SimFuncOp>(call.getCallee());
        if (!callee || callee.isExternal())
          return;
        closure.push_back(callee);
      });
    }
    for (sim::SimFuncOp function : closure)
      if (sourceSet.insert(function.getOperation()).second)
        sources.push_back(function);

    // Delayed-net drives own calendar and charge-storage behavior in the
    // runtime. Pass-connected nets likewise require component-wide resolution
    // after every publication (IEEE 1800-2017 28.8 and 28.13). Neither can
    // execute inside the closed Tier-1 evaluator, whose calls must be
    // scheduler-free. Reject the complete owner transitively while the
    // Simulation call graph is still available so Auto can retain the
    // ordinary Tier-2/runtime route instead of discovering the runtime call
    // only after irreversible LLVM conversion.
    bool hasRuntimeDriverResolution = false;
    bool hasRuntimeCheckpoint = false;
    for (sim::SimFuncOp function : closure)
      function.walk([&](Operation *operation) {
        hasRuntimeCheckpoint |= sim::isColdRuntimeCheckpoint(operation) &&
                                !isDirectOutput(operation);
        hasRuntimeDriverResolution |=
            isa<sim::SimDriverDriveDelayedNetOp>(operation) ||
            (stateLayout.hasPassSwitch &&
             isa<sim::SimDriverDriveOp, sim::SimDriverDriveInertialOp,
                 sim::SimDriverDriveInertialPathOp,
                 sim::SimDriverDriveInertialStrengthPairOp,
                 sim::SimDriverDriveInertialPathStrengthPairOp,
                 sim::SimDriverDriveChangedOp>(operation));
      });
    if (hasRuntimeDriverResolution)
      ::talos::schedule::set<
          schedule::metadata::evalUnsupportedCheckpointOwner>(
          root, StringAttr::get(module.getContext(), root.getSymName()));
    // Without optional path variants, a cold leaf executes through the whole
    // canonical activation. Preserve the edge qualification and any preceding
    // NBA staging instead of admitting a runtime call to the eval hot closure.
    if (!specializeTwoState && hasRuntimeCheckpoint)
      ::talos::schedule::set<schedule::Field::EvalCheckpointOnly>(
          root, UnitAttr::get(module.getContext()));
  }

  if (sources.empty())
    return success();
  // Only mark private activation roots, not shared canonical helpers or
  // independently scheduled monitor/observer callbacks.
  for (sim::SimFuncOp root : roots)
    root.walk([&](Operation *operation) {
      if (isDirectOutput(operation))
        ::talos::schedule::set<schedule::Field::EvalDirectOutput>(
            operation, UnitAttr::get(module.getContext()));
    });
  llvm::SmallPtrSet<Operation *, 32> variantEligibleSources;
  llvm::SmallPtrSet<Operation *, 16> knownOnlyPathSources;
  llvm::SmallPtrSet<Operation *, 16> resetPathSources;
  // Private four-state helper isolation and direct-output classification are
  // required by the eval call closure even when state specialization is off.
  // Disable only promotion analysis and variant selection below; the empty
  // eligible set also prevents the later two-state clone/probe materialization.
  if (!forceTwoState && specializeTwoState) {
    // A transient two-state route need not be globally two-state.  It is
    // sufficient that (1) every canonical input/output slice is known at the
    // quiescent handoff and (2) the complete instance body is known-input
    // preserving.  Asynchronous writes invalidate all routes before another
    // generated activation.  This is the generalized form of the useful
    // startup behavior: four-state work reaches a safe boundary once, while
    // the steady-state instance body does not carry unknown-plane traffic.
    using PhysicalRange = std::pair<uint64_t, uint64_t>;
    llvm::SmallDenseSet<PhysicalRange, 32> selectedRanges;
    DenseMap<Operation *, SmallVector<PhysicalRange>> localRangeMap;
    DenseMap<Operation *, SmallVector<PhysicalRange>> inductiveRangeMap;
    DenseMap<Operation *, bool> locallyKnownPreserving;
    DenseMap<Operation *, bool> locallyRuntimeFree;
    DenseMap<Operation *, bool> locallyCheckpointSafe;
    llvm::SmallPtrSet<Operation *, 16> routeEligibleSources;
    bool invalidRange = false;
    auto selectRange =
        [&](Operation *access, Value handle,
            const analysis::HandleDataflowResult &handles,
            const analysis::AccessFootprintAnalysis &footprints,
            llvm::SmallDenseSet<PhysicalRange, 8> &localRanges) -> bool {
      const auto &provenance = handles.facts;
      auto found = provenance.find(handle);
      // A dynamic selection's range is the hull of every storage it can
      // address, and an invalid index addresses none: reads yield the element
      // default and writes do nothing (IEEE 1800-2023 7.4.5, 11.5.1). The
      // value-domain proofs reject reads that may be invalid. A hull too wide
      // to scan on every readiness check is not guarded.
      if (found == provenance.end() || !found->second.descriptor)
        return false;
      uint64_t width = found->second.width != 0 ? found->second.width
                                                : found->second.rootWidth;
      if (width == 0 || found->second.low > found->second.rootWidth ||
          width > found->second.rootWidth - found->second.low ||
          (found->second.dynamic && width > maximumGuardedRootBits))
        return false;
      auto insertRange = [&](uint64_t offset, uint64_t rangeWidth) {
        PhysicalRange range{offset, rangeWidth};
        localRanges.insert(range);
      };
      const auto *stateHandles =
          found->second.resource == schedule::ComputeResourceKind::Storage
              ? &stateLayout.storage
          : found->second.resource == schedule::ComputeResourceKind::Net
              ? &stateLayout.nets
              : nullptr;
      if (!stateHandles)
        return false;
      auto handleValue = stateHandles->find(*found->second.descriptor);
      talos_rt_stable_handle_v1 decoded{};
      if (handleValue == stateHandles->end() ||
          !talos_rt_stable_handle_decode(handleValue->second, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
          decoded.offset != 0) {
        invalidRange = true;
        return false;
      }
      const auto *bound = stateLayout.findBound(decoded.id);
      if (!bound || found->second.low > bound->width ||
          width > bound->width - found->second.low) {
        invalidRange = true;
        return false;
      }
      if (!bound->fourState)
        return true;
      if (const auto *ranges = footprints.lookup(access, handle)) {
        // The access-local proof refines a may range; it never changes root
        // identity, validity, or the known-state preservation requirement.
        if (llvm::all_of(*ranges, [&](const auto &range) {
              auto [low, accessWidth] = range;
              return low >= found->second.low &&
                     low - found->second.low <= width &&
                     accessWidth <= width - (low - found->second.low);
            })) {
          for (auto [low, accessWidth] : *ranges)
            insertRange(bound->offset + low, accessWidth);
          return true;
        }
      }
      insertRange(bound->offset + found->second.low, width);
      return true;
    };
    for (sim::SimFuncOp source : sources) {
      auto handles = designHandles.analyze(source);
      analysis::AccessFootprintAnalysis footprints(source, handles);
      const auto &provenance = handles.facts;
      llvm::SmallDenseSet<PhysicalRange, 8> localRanges;
      llvm::SmallDenseSet<PhysicalRange, 8> inductiveRanges;
      bool preserving = true;
      bool runtimeFree = true;
      bool checkpointSafe = true;
      // A checkpoint probe intercepts the activation before the original body
      // executes any operation in a block containing an unconditional cold
      // exit. State touched solely in that block belongs to the Tier-3
      // transaction and must not pollute the generated path's promotion
      // closure. Branch predicates leading to the block remain in their
      // predecessor and are still analyzed normally.
      llvm::SmallPtrSet<Block *, 4> coldCheckpointBlocks;
      source.walk([&](Operation *operation) {
        if (isDirectOutput(operation))
          return;
        if (sim::isColdRuntimeCheckpoint(operation))
          coldCheckpointBlocks.insert(operation->getBlock());
      });
      source.walk([&](Operation *operation) {
        // The status of a cut path is a constant defensive return.
        // Its block is replaced with the checkpoint answer in the probe.
        if (isa<runtime::RTStatusFromBitsOp>(operation) &&
            coldCheckpointBlocks.contains(operation->getBlock()))
          return;
        if (isManagedRootInstrumentation(operation))
          return;
        if (isDirectOutput(operation)) {
          // IEEE 1800-2023 20.2, 20.10: $finish and $fatal run inline on every
          // route. With four-state semantics their owner still gets the
          // path-local probe, which selects the two-state variant whenever the
          // activation's path is known; with frontend two-state semantics
          // every path is known and the owner needs no probe.
          if (!frontendTwoState &&
              isa<sim::SimFinishOp, sim::SimFatalOp>(operation))
            runtimeFree = false;
          return;
        }
        // Pass-connected nets require component-wide resolution after every
        // driver publication (IEEE 1800-2017 28.8 and 28.13). The native
        // lowering performs that resolution through the scheduler runtime,
        // so this operation cannot enter a runtime-free eval closure.
        if (stateLayout.hasPassSwitch &&
            isa<sim::SimDriverDriveOp, sim::SimDriverDriveInertialOp,
                sim::SimDriverDriveInertialPathOp,
                sim::SimDriverDriveInertialStrengthPairOp,
                sim::SimDriverDriveInertialPathStrengthPairOp,
                sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp>(
                operation)) {
          runtimeFree = false;
          checkpointSafe = false;
        }
        if (isa_and_nonnull<runtime::TalosRuntimeDialect>(
                operation->getDialect())) {
          preserving = false;
          runtimeFree = false;
          checkpointSafe = false;
          return;
        }
        // Foreign code may return X/Z for fully known arguments and may have
        // side effects. Execute the canonical four-state activation exactly
        // once. Never copy the call into a promotion or checkpoint predicate.
        if (!frontendTwoState &&
            schedule::has<schedule::Field::EvalInlineWordImport>(operation)) {
          preserving = runtimeFree = checkpointSafe = false;
          return;
        }
        if (sim::isColdRuntimeCheckpoint(operation)) {
          // These operations are cold checkpoint exits.  They do not create
          // or consume persistent four-state data in the generated body, so
          // the surrounding module-instance logic can still have a two-state
          // variant.  The coordinator retains the status/termination edge and
          // executes the runtime call only when the branch is taken.
          runtimeFree = false;
          return;
        }
        if (isa<sim::SimEventSnapshotRegisterOp, sim::SimEventSnapshotMaskOp,
                sim::SimEventSnapshotFlushOp, sim::SimFileOpenMCDOp,
                sim::SimFileOpenOp, sim::SimFileCloseOp, sim::SimFileGetcOp,
                sim::SimFileUngetcOp, sim::SimFileGetlineOp,
                sim::SimFileReadPackedOp, sim::SimFileEofOp, sim::SimFileSeekOp,
                sim::SimFileTellOp, sim::SimFileRewindOp,
                sim::SimPublicationBatchBeginOp, sim::SimPublicationBatchEndOp,
                sim::SimDumpOpenOp, sim::SimDumpOpenStringOp,
                sim::SimDumpTimescaleOp, sim::SimDumpVarsOp, sim::SimDumpAllOp,
                sim::SimDumpControlOp, sim::SimDumpLimitOp, sim::SimDumpFlushOp,
                sim::SimDumpPortsOp, sim::SimDumpPortsControlOp>(operation)) {
          preserving = false;
          runtimeFree = false;
          checkpointSafe = false;
          return;
        }
        if (coldCheckpointBlocks.contains(operation->getBlock()))
          return;
        if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
          if (domains->isTwoStateWithInductiveRoots(load.getResult())) {
            auto found = provenance.find(load.getReference());
            if (found != provenance.end() && found->second.descriptor &&
                domains->isInductivelyTwoState(found->second.resource,
                                               *found->second.descriptor))
              (void)selectRange(operation, load.getReference(), handles,
                                footprints, inductiveRanges);
          }
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            load.getResult()) &&
                        selectRange(operation, load.getReference(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto read = dyn_cast<sim::SimNetReadOp>(operation)) {
          if (domains->isTwoStateWithInductiveRoots(read.getResult())) {
            auto found = provenance.find(read.getNet());
            if (found != provenance.end() && found->second.descriptor &&
                domains->isInductivelyTwoState(found->second.resource,
                                               *found->second.descriptor))
              (void)selectRange(operation, read.getNet(), handles, footprints,
                                inductiveRanges);
          }
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            read.getResult()) &&
                        selectRange(operation, read.getNet(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto write = dyn_cast<sim::SimNetWriteOp>(operation)) {
          auto found = provenance.find(write.getNet());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, write.getNet(), handles, footprints,
                              inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            write.getValue()) &&
                        selectRange(operation, write.getNet(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
          auto found = provenance.find(store.getReference());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, store.getReference(), handles,
                              footprints, inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            store.getValue()) &&
                        selectRange(operation, store.getReference(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
          // IEEE 1800-2023 4.9.4, 10.4.2: staging captures the RHS and target,
          // not the target's previous contents. Reads used to compute either
          // are inventoried separately. Do not make a write-only NBA range an
          // activation input: untouched memory elements may remain X forever.
          // Staging still overwrites captured unknown bits (4.6(b)); the NBA
          // commit has its own destination certificate and clears canonical
          // X/Z whenever that destination is not already known.
          bool known =
              knownStateDomains->isTwoStateWithInductiveRoots(nba.getValue());
          // Keep the conservative closure for shared runtime-calendar
          // handoffs. Input-only certificates are profitable with the fully
          // generated barrier's independently latched destination proofs;
          // changing the shared path also changes its partition/inlining cost.
          if (::talos::schedule::has<
                  ::talos::schedule::Field::EvalRuntimeCalendar>(module)) {
            auto found = provenance.find(nba.getDestination());
            if (found != provenance.end() && found->second.descriptor &&
                domains->isInductivelyTwoState(found->second.resource,
                                               *found->second.descriptor))
              (void)selectRange(operation, nba.getDestination(), handles,
                                footprints, inductiveRanges);
            preserving &=
                known && selectRange(operation, nba.getDestination(), handles,
                                     footprints, localRanges);
          } else
            preserving &= known;
          return;
        }
        if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation)) {
          auto found = provenance.find(drive.getDriver());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, drive.getDriver(), handles, footprints,
                              inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            drive.getValue()) &&
                        selectRange(operation, drive.getDriver(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto drive = dyn_cast<sim::SimDriverDriveInertialOp>(operation)) {
          auto found = provenance.find(drive.getDriver());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, drive.getDriver(), handles, footprints,
                              inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            drive.getValue()) &&
                        selectRange(operation, drive.getDriver(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto drive =
                dyn_cast<sim::SimDriverDriveInertialPathOp>(operation)) {
          auto found = provenance.find(drive.getDriver());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, drive.getDriver(), handles, footprints,
                              inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            drive.getValue()) &&
                        selectRange(operation, drive.getDriver(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto pair = dyn_cast<sim::SimDriverDriveInertialStrengthPairOp>(
                operation)) {
          auto inspect = [&](Value driver, Value value) {
            auto found = provenance.find(driver);
            if (found != provenance.end() && found->second.descriptor &&
                domains->isInductivelyTwoState(found->second.resource,
                                               *found->second.descriptor))
              (void)selectRange(operation, driver, handles, footprints,
                                inductiveRanges);
            preserving &=
                knownStateDomains->isTwoStateWithInductiveRoots(value) &&
                selectRange(operation, driver, handles, footprints,
                            localRanges);
          };
          inspect(pair.getLowDriver(), pair.getLowValue());
          inspect(pair.getHighDriver(), pair.getHighValue());
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
              pair.getTransitionValue());
          return;
        }
        if (auto pair = dyn_cast<sim::SimDriverDriveInertialPathStrengthPairOp>(
                operation)) {
          auto inspect = [&](Value driver, Value value) {
            auto found = provenance.find(driver);
            if (found != provenance.end() && found->second.descriptor &&
                domains->isInductivelyTwoState(found->second.resource,
                                               *found->second.descriptor))
              (void)selectRange(operation, driver, handles, footprints,
                                inductiveRanges);
            preserving &=
                knownStateDomains->isTwoStateWithInductiveRoots(value) &&
                selectRange(operation, driver, handles, footprints,
                            localRanges);
          };
          inspect(pair.getLowDriver(), pair.getLowValue());
          inspect(pair.getHighDriver(), pair.getHighValue());
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
              pair.getTransitionValue());
          return;
        }
        if (auto drive = dyn_cast<sim::SimDriverDriveDelayedNetOp>(operation)) {
          auto found = provenance.find(drive.getDriver());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, drive.getDriver(), handles, footprints,
                              inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            drive.getValue()) &&
                        selectRange(operation, drive.getDriver(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(operation)) {
          auto found = provenance.find(drive.getDriver());
          if (found != provenance.end() && found->second.descriptor &&
              domains->isInductivelyTwoState(found->second.resource,
                                             *found->second.descriptor))
            (void)selectRange(operation, drive.getDriver(), handles, footprints,
                              inductiveRanges);
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
                            drive.getValue()) &&
                        selectRange(operation, drive.getDriver(), handles,
                                    footprints, localRanges);
          return;
        }
        if (auto branch = dyn_cast<cf::CondBranchOp>(operation))
          preserving &= knownStateDomains->isTwoStateWithInductiveRoots(
              branch.getCondition());
        if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
          sim::SimFuncOp callee =
              variantSymbols.lookup<sim::SimFuncOp>(call.getCallee());
          preserving &= callee && !callee.isExternal();
        }
      });
      SmallVector<PhysicalRange> orderedRanges(localRanges.begin(),
                                               localRanges.end());
      llvm::sort(orderedRanges);
      localRangeMap[source.getOperation()] = std::move(orderedRanges);
      SmallVector<PhysicalRange> orderedInductiveRanges(inductiveRanges.begin(),
                                                        inductiveRanges.end());
      llvm::sort(orderedInductiveRanges);
      inductiveRangeMap[source.getOperation()] =
          std::move(orderedInductiveRanges);
      locallyKnownPreserving[source.getOperation()] = preserving;
      locallyRuntimeFree[source.getOperation()] = runtimeFree;
      locallyCheckpointSafe[source.getOperation()] = checkpointSafe;
    }
    // A shared runtime calendar can settle many independent computations per
    // slot. Their cached variants compete for the same hot code and every
    // dependency adds work to its writers even while its consumer is idle.
    const bool budgetIndependentOwners =
        !frontendTwoState && native::has<native::ClosedExecutable>(module) &&
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
        design.getComputeGraphAttr().getVpi() == schedule::ComputeVPIMode::Off;
    SmallVector<OptionalPromotion> optional;
    unsigned inductiveOwners = 0;
    for (sim::SimFuncOp source : sources) {
      if (!::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
              source))
        continue;
      llvm::SmallDenseSet<PhysicalRange, 16> closureRanges;
      llvm::SmallDenseSet<PhysicalRange, 16> inductiveClosureRanges;
      SmallVector<sim::SimFuncOp> closure{source};
      llvm::SmallPtrSet<Operation *, 16> seen;
      bool closureKnownPreserving = true;
      bool closureRuntimeFree = true;
      bool closureCheckpointSafe = true;
      bool alwaysUnknownNBA = false;
      for (size_t index = 0; index != closure.size(); ++index) {
        sim::SimFuncOp function = closure[index];
        if (!seen.insert(function.getOperation()).second)
          continue;
        closureKnownPreserving &=
            locallyKnownPreserving.lookup(function.getOperation());
        closureRuntimeFree &=
            locallyRuntimeFree.lookup(function.getOperation());
        closureCheckpointSafe &=
            locallyCheckpointSafe.lookup(function.getOperation());
        for (PhysicalRange range : localRangeMap[function.getOperation()])
          closureRanges.insert(range);
        for (PhysicalRange range : inductiveRangeMap[function.getOperation()])
          inductiveClosureRanges.insert(range);
        function.walk([&](sim::SimNBAEnqueueOp nba) {
          if (knownStateDomains->getWithInductiveRoots(nba.getValue()).reason ==
              StateDomainReason::UnknownConstant) {
            DominanceInfo dominance(function);
            bool dominatesReturns = true;
            bool hasReturn = false;
            function.walk([&](sim::SimReturnOp returnOp) {
              hasReturn = true;
              dominatesReturns &= dominance.dominates(nba, returnOp);
            });
            alwaysUnknownNBA |= hasReturn && dominatesReturns;
          }
        });
        function.walk([&](sim::SimCallOp call) {
          sim::SimFuncOp callee =
              variantSymbols.lookup<sim::SimFuncOp>(call.getCallee());
          if (!callee || callee.isExternal())
            return;
          // Raw-capture eval bodies retain independently selected routes.
          // Ordinary value helpers remain in this body's boundary because
          // their direct logic results cannot be routed independently.
          if (callee != source &&
              ::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
                  callee))
            return;
          closure.push_back(callee);
        });
      }
      for (BlockArgument argument : source.getBody().front().getArguments())
        if (detail::containsLogic(argument.getType()))
          closureKnownPreserving &= domains->isTwoState(argument);
      if (!closureRuntimeFree && !closureCheckpointSafe) {
        // Without a variant a cold leaf would execute through the canonical
        // activation, as without two-state specialization above. Keep an
        // activation root that has one on the checkpoint route.
        bool coldLeaf = closureHasColdLeaf(source);
        if (coldLeaf && rootSet.contains(source) &&
            !sourceCallers.count(source)) {
          ::talos::schedule::set<::talos::schedule::Field::EvalCheckpointOnly>(
              source, UnitAttr::get(module.getContext()));
          native::reportFallback(module, {"checkpoint",
                                          "checkpoint-only-activation",
                                          source.getSymName(),
                                          source.getLoc(),
                                          std::nullopt,
                                          {}});
        } else if (coldLeaf) {
          schedule::set<schedule::metadata::evalUnsupportedCheckpointOwner>(
              source, StringAttr::get(module.getContext(), source.getSymName()));
        }
        continue;
      }
      // A value-domain predicate cannot admit an activation whose unknown
      // NBA payload dominates every return. Keep its four-state executor;
      // path-local predicates remain useful for conditional X/Z writes.
      if (alwaysUnknownNBA)
        continue;
      // A copy of a body that can make X/Z from known inputs would prove its
      // inductive roots alone and compute the rest in four states.
      // VersionKnownActivations gives the canonical body a copy that tests
      // every root it reads, which leaves less four-state work and has no
      // guard for writers to publish. It copies only some segments of a
      // clocked kernel, so a kernel keeps its inductive copy.
      if (budgetIndependentOwners && closureRuntimeFree &&
          !closureKnownPreserving && !sourceCallers.count(source) &&
          !schedule::hasEvalRoles(source, schedule::EvalRole::ClockedKernel))
        continue;
      if (closureRuntimeFree)
        for (PhysicalRange range : inductiveClosureRanges)
          selectedRanges.insert(range);
      // Whether every range a copy would check is an inductive root. Without
      // a known-preserving closure the copy checks the inductive roots alone.
      bool inductiveGuard =
          !closureKnownPreserving ||
          llvm::all_of(closureRanges, [&](PhysicalRange range) {
            return inductiveClosureRanges.contains(range);
          });
      if (!closureKnownPreserving)
        closureRanges.clear();
      if (!closureKnownPreserving)
        closureRanges = std::move(inductiveClosureRanges);
      SmallVector<PhysicalRange> orderedRanges(closureRanges.begin(),
                                               closureRanges.end());
      llvm::sort(orderedRanges);
      // A checkpoint-safe body can still contribute a whole-owner promotion
      // proof when all of its generated paths preserve known state. Keep the
      // union of its persistent ranges for that proof; the runtime leaf is
      // fractured before generated execution and is not part of the state
      // closure. Owners without this inductive fact retain path-local probes.
      if (!closureRuntimeFree && !closureKnownPreserving)
        orderedRanges.clear();
      SmallVector<int64_t> encoded;
      for (auto [offset, width] : orderedRanges) {
        encoded.push_back(static_cast<int64_t>(offset));
        encoded.push_back(static_cast<int64_t>(width));
      }
      ::talos::schedule::set<
          ::talos::schedule::Field::EvalLocalPromotionRanges>(
          source, DenseI64ArrayAttr::get(module.getContext(), encoded));
      if (closureKnownPreserving) {
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalConditionallyTwoState>(
            source, UnitAttr::get(module.getContext()));
      }
      // A pure activation can stage X/Z through an NBA (IEEE 1800-2023
      // 10.4.2) and read that register on another. Its staging site sends
      // that step to the four-state NBA commit, whose unknown-plane store
      // publishes promotion invalidation for the root's range, so no path
      // predicate is needed on each activation.
      bool knownOnlyPath = false;
      // A reset can stage known NBA values without reading the old state on
      // that path. Admit that activation before the whole owner's range is
      // known, using the executable SSA/CFG probe rather than a signal name or
      // edge heuristic. Blocking publications still require the entry proof:
      // their two-state lowering elides canonical unknown-plane stores.
      if (closureRuntimeFree && closureKnownPreserving) {
        bool conditionalRead = false, hasNBA = false, hasBranch = false;
        bool blockingWrite = false;
        source.walk([&](Operation *op) {
          if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op))
            conditionalRead |= op->getBlock() != &source.getBody().front();
          hasNBA |= isa<sim::SimNBAEnqueueOp>(op);
          hasBranch |= isa<cf::CondBranchOp>(op);
          blockingWrite |=
              isa<sim::SimRefStoreOp, sim::SimNetWriteOp, sim::SimDriverDriveOp,
                  sim::SimDriverDriveChangedOp, sim::SimDriverDriveDelayedNetOp,
                  sim::SimCallOp>(op);
        });
        if (conditionalRead && hasBranch && hasNBA && !blockingWrite) {
          knownOnlyPath = true;
          resetPathSources.insert(source.getOperation());
        }
      }
      if (!closureRuntimeFree || knownOnlyPath)
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
            source, UnitAttr::get(module.getContext()));
      if (knownOnlyPath)
        knownOnlyPathSources.insert(source.getOperation());
      if (!closureRuntimeFree && closureKnownPreserving)
        ::talos::schedule::set<
            schedule::metadata::evalPathGuardedKnownPreserving>(
            source, UnitAttr::get(module.getContext()));
      if (needsVariant.contains(source) &&
          (closureKnownPreserving || !orderedRanges.empty() ||
           !closureRuntimeFree || knownOnlyPath)) {
        routeEligibleSources.insert(source.getOperation());
        // A copy that checks inductive roots alone is kept outside the budget,
        // whatever its size: once every inductive root is known, none becomes
        // X/Z again, so after reset its check usually stops failing and its
        // writers have no flips to publish. A root fed by state that never
        // becomes known can still flip and keep such a copy cold.
        bool optionalOwner = budgetIndependentOwners && closureRuntimeFree &&
                             !knownOnlyPath && !orderedRanges.empty() &&
                             !sourceCallers.count(source);
        if (optionalOwner && inductiveGuard)
          ++inductiveOwners;
        else if (optionalOwner)
          optional.push_back(
              estimateOptionalPromotion(source, orderedRanges.size()));
      }
    }
    limitOptionalPromotions(module, optional, routeEligibleSources,
                            inductiveOwners);
    // Do not build a nominal two-state owner that can retain a permanently
    // four-state raw-capture leaf.  Such a leaf could stage X/Z into the shared
    // NBA accumulator while the promoted coordinator selects its two-state
    // commit.  Reject these closures transitively instead of relying on a
    // top-level fallback bit that cannot see the indirect route.
    SmallVector<Operation *> rejected;
    for (Operation *operation : routeEligibleSources)
      for (Operation *callee : sourceCallees.lookup(operation))
        if (::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
                callee) &&
            needsVariant.contains(callee) &&
            !routeEligibleSources.contains(callee)) {
          rejected.push_back(operation);
          break;
        }
    while (!rejected.empty()) {
      Operation *operation = rejected.pop_back_val();
      if (!routeEligibleSources.erase(operation))
        continue;
      ::talos::schedule::remove<
          ::talos::schedule::Field::EvalConditionallyTwoState>(operation);
      for (Operation *caller : sourceCallers.lookup(operation))
        if (routeEligibleSources.contains(caller))
          rejected.push_back(caller);
    }

    // A generated owner may call another raw-capture owner (for example, a
    // parent module instance calling an outlined child instance).  Its entry
    // boundary must cover the complete selected call closure: once the outer
    // wrapper takes its two-state edge, those calls are rewritten directly to
    // their two-state variants and cannot perform a second boundary check.
    DenseMap<Operation *, llvm::SmallDenseSet<PhysicalRange, 16>>
        routeClosureRanges;
    for (Operation *operation : routeEligibleSources) {
      auto source = cast<sim::SimFuncOp>(operation);
      auto encoded = ::talos::schedule::get<
          ::talos::schedule::Field::EvalLocalPromotionRanges>(source);
      if (!encoded || (encoded.size() & 1) != 0)
        return source.emitError("has malformed local promotion ranges"),
               failure();
      ArrayRef<int64_t> values = encoded.asArrayRef();
      for (size_t index = 0; index != values.size(); index += 2)
        routeClosureRanges[operation].insert(
            {static_cast<uint64_t>(values[index]),
             static_cast<uint64_t>(values[index + 1])});
    }
    SmallVector<Operation *> rangeWorklist(routeEligibleSources.begin(),
                                           routeEligibleSources.end());
    DenseSet<Operation *> rangeQueued(routeEligibleSources.begin(),
                                      routeEligibleSources.end());
    while (!rangeWorklist.empty()) {
      Operation *callee = rangeWorklist.pop_back_val();
      rangeQueued.erase(callee);
      // Checkpoint callees own independent guarded promotion closures.
      if (::talos::schedule::has<
              ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
              callee))
        continue;
      SmallVector<PhysicalRange> contribution(
          routeClosureRanges[callee].begin(), routeClosureRanges[callee].end());
      for (Operation *caller : sourceCallers.lookup(callee)) {
        if (!routeEligibleSources.contains(caller))
          continue;
        bool changed = false;
        for (PhysicalRange range : contribution)
          changed |= routeClosureRanges[caller].insert(range).second;
        if (changed && rangeQueued.insert(caller).second)
          rangeWorklist.push_back(caller);
      }
    }

    for (Operation *operation : routeEligibleSources) {
      SmallVector<PhysicalRange> orderedRanges(
          routeClosureRanges[operation].begin(),
          routeClosureRanges[operation].end());
      llvm::sort(orderedRanges);
      SmallVector<int64_t> encoded;
      for (auto [offset, width] : orderedRanges) {
        encoded.push_back(static_cast<int64_t>(offset));
        encoded.push_back(static_cast<int64_t>(width));
        if (!::talos::schedule::has<
                ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
                operation))
          selectedRanges.insert({offset, width});
      }
      ::talos::schedule::set<
          ::talos::schedule::Field::EvalLocalPromotionRanges>(
          operation, DenseI64ArrayAttr::get(module.getContext(), encoded));
    }

    SmallVector<sim::SimFuncOp> eligibleClosure;
    for (Operation *operation : routeEligibleSources)
      eligibleClosure.push_back(cast<sim::SimFuncOp>(operation));
    for (size_t index = 0; index != eligibleClosure.size(); ++index) {
      sim::SimFuncOp function = eligibleClosure[index];
      if (!needsVariant.contains(function))
        continue;
      if (!variantEligibleSources.insert(function.getOperation()).second)
        continue;
      function.walk([&](sim::SimCallOp call) {
        sim::SimFuncOp callee =
            variantSymbols.lookup<sim::SimFuncOp>(call.getCallee());
        if (!callee || callee.isExternal())
          return;
        if (::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
                callee) &&
            !routeEligibleSources.contains(callee.getOperation()))
          return;
        eligibleClosure.push_back(callee);
      });
    }
    if (invalidRange)
      return design.emitOpError(
          "cannot map an eval promotion slice to native state");
  }

  OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
  llvm::SmallDenseSet<uint64_t, 32> usedCodeUnits;
  llvm::DenseMap<uint64_t, uint64_t> codeUnitScopes;
  for (sim::SimCodeUnitDeclOp declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
    usedCodeUnits.insert(declaration.getId());
    codeUnitScopes.try_emplace(declaration.getId(), declaration.getScopeId());
  }
  uint64_t nextCodeUnit = 1;
  llvm::StringMap<std::string> variantNames;
  SmallVector<sim::SimFuncOp> variants;
  DenseMap<Operation *, Operation *> variantDeclarations;
  llvm::StringSet<> unsupportedVariantSources;
  SmallVector<Attribute> pathProbeRoutes;
  auto allocateCodeUnit = [&] {
    while (usedCodeUnits.contains(nextCodeUnit))
      ++nextCodeUnit;
    usedCodeUnits.insert(nextCodeUnit);
    return nextCodeUnit++;
  };

  // Follow source short-circuiting so X/Z on an untaken branch does not
  // reject the two-state route. Probes support reads, fixed NBA staging, and
  // cold checkpoints; fallback rejoins the same slot coordinator and barrier.
  // Nets must be directly addressable. A VPI-observable or overridden net
  // requires a runtime accessor, so its owner keeps the canonical route.
  bool netsDirectlyAddressable =
      llvm::all_of(stateLayout.nets, [&](const auto &entry) {
        talos_rt_stable_handle_v1 decoded{};
        return talos_rt_stable_handle_decode(entry.second, &decoded) &&
               stateLayout.directHandles.contains(decoded.id);
      });
  // A dry-run predicate may evaluate a value helper only when its complete
  // body is context-free. In particular, an empty effect summary alone is
  // insufficient: reject state reads, foreign calls, escaping allocations and
  // recursive cycles. Such calls need neither a state overlay nor a runtime
  // checkpoint.
  DenseMap<Operation *, bool> pureValueHelpers;
  SmallVector<Operation *> helperNodes, impureWorklist;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    helperNodes.push_back(function);
    analysis::LocalStorageAnalysis locals(function);
    bool pure =
        !function.isExternal() &&
        !function
             .walk([&](Operation *op) {
               if (op == function.getOperation() || isa<sim::SimReturnOp>(op))
                 return WalkResult::advance();
               if (locals.isLocalAccess(op))
                 return WalkResult::advance();
               if (auto call = dyn_cast<sim::SimCallOp>(op))
                 return variantSymbols.lookup<sim::SimFuncOp>(call.getCallee())
                            ? WalkResult::advance()
                            : WalkResult::interrupt();
               return isMemoryEffectFree(op) ? WalkResult::advance()
                                             : WalkResult::interrupt();
             })
             .wasInterrupted();
    pureValueHelpers[function] = pure;
    if (!pure)
      impureWorklist.push_back(function);
  }
  // Recursive invocation SCCs cannot be speculatively dry-run. Reject each
  // component, then propagate effects only along reverse invocation edges.
  for (ArrayRef<Operation *> component :
       simlowering::computeStronglyConnectedComponents<Operation *>(
           helperNodes, sourceCallees))
    if (component.size() > 1 ||
        llvm::is_contained(sourceCallees.lookup(component.front()),
                           component.front()))
      for (Operation *function : component)
        if (pureValueHelpers[function]) {
          pureValueHelpers[function] = false;
          impureWorklist.push_back(function);
        }
  while (!impureWorklist.empty()) {
    Operation *callee = impureWorklist.pop_back_val();
    for (Operation *caller : sourceCallers.lookup(callee))
      if (pureValueHelpers[caller]) {
        pureValueHelpers[caller] = false;
        impureWorklist.push_back(caller);
      }
  }
  auto isPureValueHelper = [&](auto &&, sim::SimFuncOp function) {
    return function && pureValueHelpers.lookup(function);
  };
  auto materializePathKnownProbe =
      [&](sim::SimFuncOp source, StringRef name, uint64_t codeUnit,
          bool trackKnownState = true) -> FailureOr<sim::SimFuncOp> {
    auto traceRejection = [&](StringRef reason,
                              Operation *operation = nullptr) {
      if (!native::has<native::DebugTiming>(module))
        return;
      llvm::errs() << "talos eval probe rejected: " << source.getSymName()
                   << ": " << reason;
      if (operation)
        llvm::errs() << " (" << operation->getName() << ")";
      llvm::errs() << "\n";
    };
    llvm::SmallPtrSet<Block *, 4> coldCheckpointBlocks;
    source.walk([&](Operation *operation) {
      if (isDirectOutput(operation))
        return;
      if (sim::isColdRuntimeCheckpoint(operation))
        coldCheckpointBlocks.insert(operation->getBlock());
    });
    if (coldCheckpointBlocks.contains(&source.getBody().front())) {
      // No speculative state is needed when the activation immediately
      // checkpoints. In particular, do not create entry shadow cells that
      // would be destroyed while replacing this entire block below.
      ::talos::schedule::set<::talos::schedule::Field::EvalCheckpointOnly>(
          source, builder.getUnitAttr());
      return sim::SimFuncOp{};
    }
    // A checkpoint returns to the runtime at the beginning of its block.
    // Its original successors are not probe paths unless another hot edge
    // reaches them. Do not let their local temporaries poison alias proofs.
    llvm::SmallPtrSet<Block *, 32> hotProbeBlocks;
    SmallVector<Block *> hotPending{&source.getBody().front()};
    while (!hotPending.empty()) {
      Block *block = hotPending.pop_back_val();
      if (coldCheckpointBlocks.contains(block) ||
          !hotProbeBlocks.insert(block).second)
        continue;
      llvm::append_range(hotPending, block->getSuccessors());
    }

    // A dry run can discard publications that no subsequent read can observe.
    // Resolve exact physical ranges, not just descriptor names: distinct
    // captures can alias the same storage. Unknown/dynamic references remain
    // conservatively aliasing. No speculative state overlay is needed when
    // all reads are disjoint, or when the publication is terminal.
    analysis::LocalStorageAnalysis sourceLocals(source);
    auto provenance = designHandles.derive(source);
    using ProbeRange = std::pair<uint64_t, uint64_t>;
    DenseMap<Value, std::optional<ProbeRange>> probeRanges;
    DenseMap<Value, std::optional<ProbeRange>> boundedProbeRanges;
    auto rangeFor = [&](Value reference,
                        bool boundDynamic =
                            false) -> std::optional<ProbeRange> {
      auto &cache = boundDynamic ? boundedProbeRanges : probeRanges;
      auto [cached, inserted] = cache.try_emplace(reference, std::nullopt);
      if (!inserted)
        return cached->second;
      auto found = provenance.find(reference);
      if (found == provenance.end() || !found->second.descriptor ||
          (found->second.dynamic && !boundDynamic))
        return std::nullopt;
      const auto &origin = found->second;
      const auto *handles =
          origin.resource == schedule::ComputeResourceKind::Storage
              ? &stateLayout.storage
          : origin.resource == schedule::ComputeResourceKind::Net
              ? &stateLayout.nets
              : nullptr;
      if (!handles)
        return std::nullopt;
      auto handle = handles->find(*origin.descriptor);
      talos_rt_stable_handle_v1 decoded{};
      if (handle == handles->end() ||
          !talos_rt_stable_handle_decode(handle->second, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
        return std::nullopt;
      const auto *bound = stateLayout.findBound(decoded.id);
      // An unknown selection within a fixed root cannot alias another root.
      // Use the entire physical allocation only for a may-access bound; it
      // must never be mistaken for an exact cell when forwarding writes.
      if (origin.dynamic && bound)
        return cached->second = ProbeRange{bound->offset, bound->width};
      uint64_t width = origin.width ? origin.width : origin.rootWidth;
      if (!width || !bound || origin.low > bound->width ||
          width > bound->width - origin.low)
        return std::nullopt;
      return cached->second = ProbeRange{bound->offset + origin.low, width};
    };
    SmallVector<std::optional<ProbeRange>> readRanges;
    source.walk([&](Operation *operation) {
      if (!hotProbeBlocks.contains(operation->getBlock()) ||
          sourceLocals.isLocalAccess(operation))
        return;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
        readRanges.push_back(rangeFor(load.getReference(), true));
      else if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
        readRanges.push_back(rangeFor(read.getNet(), true));
    });
    llvm::SmallPtrSet<Block *, 32> reachesRead;
    SmallVector<Block *> readWorklist;
    for (Block &block : source.getBody()) {
      if (!hotProbeBlocks.contains(&block))
        continue;
      if (llvm::any_of(block, [&](Operation &op) {
            return isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op) &&
                   !sourceLocals.isLocalAccess(&op);
          }))
        readWorklist.push_back(&block);
    }
    while (!readWorklist.empty()) {
      Block *block = readWorklist.pop_back_val();
      if (!hotProbeBlocks.contains(block) || !reachesRead.insert(block).second)
        continue;
      for (Block *predecessor : block->getPredecessors())
        readWorklist.push_back(predecessor);
    }
    llvm::SmallPtrSet<Operation *, 16> terminalStores;
    source.walk([&](sim::SimRefStoreOp store) {
      if (!hotProbeBlocks.contains(store->getBlock()) ||
          sourceLocals.isLocalAccess(store))
        return;
      auto written = rangeFor(store.getReference(), true);
      bool independent =
          written && llvm::all_of(readRanges, [&](auto read) {
            if (!read)
              return false;
            return written->first <= read->first
                       ? written->second <= read->first - written->first
                       : read->second <= written->first - read->first;
          });
      bool readsAfter = false;
      for (Operation *next = store->getNextNode(); next;
           next = next->getNextNode())
        readsAfter |= isa<sim::SimRefLoadOp, sim::SimNetReadOp>(next) &&
                      !sourceLocals.isLocalAccess(next);
      for (Block *successor : store->getBlock()->getSuccessors())
        readsAfter |= reachesRead.contains(successor);
      if (!readsAfter || independent)
        terminalStores.insert(store.getOperation());
    });

    // For exact captured cells, model blocking writes in private SSA state.
    // The real activation still publishes every store; only its dry run uses
    // this overlay. Fixed slices wholly contained in a cell use packed
    // insert/extract operations; dynamic aliases and mixed state domains are
    // deliberately excluded. Promotion below must eliminate all shadow
    // allocations before the predicate is admitted to the native closure.
    struct ProbeCell {
      ProbeRange range;
      Value reference;
      Type type;
    };
    SmallVector<ProbeCell> cells;
    auto overlaps = [](ProbeRange lhs, ProbeRange rhs) {
      return lhs.first <= rhs.first ? lhs.second > rhs.first - lhs.first
                                    : rhs.second > lhs.first - rhs.first;
    };
    auto contains = [](ProbeRange outer, ProbeRange inner) {
      return inner.first >= outer.first &&
             inner.first - outer.first <= outer.second &&
             inner.second <= outer.second - (inner.first - outer.first);
    };
    source.walk([&](sim::SimRefStoreOp store) {
      if (!hotProbeBlocks.contains(store->getBlock()) ||
          sourceLocals.isLocalAccess(store) ||
          terminalStores.contains(store.getOperation()))
        return;
      Value reference = store.getReference();
      for (unsigned depth = 0; depth != 16; ++depth) {
        if (auto slice = reference.getDefiningOp<sim::SimRefExtractOp>())
          reference = slice.getInput();
        else if (auto field =
                     reference.getDefiningOp<sim::SimRefSubelementOp>())
          reference = field.getInput();
        else
          break;
      }
      auto argument = dyn_cast<BlockArgument>(reference);
      auto storage = reference.getDefiningOp<sim::SimContextStorageOp>();
      auto context = storage ? dyn_cast<BlockArgument>(storage.getExecutionContext())
                             : BlockArgument{};
      auto written = rangeFor(reference);
      Type cellType = cast<sim::RefType>(reference.getType()).getElementType();
      bool entryAvailable =
          (argument && argument.getOwner() == &source.getBody().front()) ||
          (context && context.getOwner() == &source.getBody().front());
      if (!entryAvailable || !written || !rangeFor(store.getReference()) ||
          !sim::getPackedWidth(cellType) ||
          llvm::any_of(cells, [&](const ProbeCell &cell) {
            return cell.range == *written;
          }))
        return;
      bool exact = true;
      source.walk([&](Operation *operation) {
        if (!exact || !hotProbeBlocks.contains(operation->getBlock()) ||
            sourceLocals.isLocalAccess(operation) ||
            terminalStores.contains(operation))
          return;
        Value reference;
        Type valueType;
        if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
          reference = load.getReference();
          valueType = load.getResult().getType();
        } else if (auto other = dyn_cast<sim::SimRefStoreOp>(operation)) {
          reference = other.getReference();
          valueType = other.getValue().getType();
        } else if (auto read = dyn_cast<sim::SimNetReadOp>(operation)) {
          reference = read.getNet();
          valueType = read.getResult().getType();
        } else {
          return;
        }
        auto accessed = rangeFor(reference, true);
        auto range = rangeFor(reference);
        Type scalar = sim::getPackedScalarType(valueType);
        Type cellScalar = sim::getPackedScalarType(cellType);
        if (!accessed ||
            (overlaps(*written, *accessed) &&
             (!range || !contains(*written, *range) || !scalar ||
              isa<sim::LogicType>(scalar) != isa<sim::LogicType>(cellScalar) ||
              !isa<sim::RefType>(reference.getType()))))
          exact = false;
      });
      if (exact)
        cells.push_back({*written, reference, cellType});
    });
    auto cellFor = [&](Value reference) -> std::optional<unsigned> {
      auto range = rangeFor(reference);
      if (!range)
        return std::nullopt;
      for (auto [index, cell] : llvm::enumerate(cells))
        if (contains(cell.range, *range))
          return index;
      return std::nullopt;
    };

    bool supported = true;
    source.walk([&](Operation *operation) {
      if (!supported)
        return;
      if (operation == source.getOperation())
        return;
      // The probe replaces a cold checkpoint block at its entry and never
      // executes any operation from that block. The Tier-3 callback executes
      // the original block exactly once, including scheduler reads and state
      // publications, so those operations neither require a dry-run overlay
      // nor belong to the generated evaluator's call closure.
      if (!hotProbeBlocks.contains(operation->getBlock()))
        return;
      // A direct output (an inline report, display or queued deferred report)
      // has no effect a dry run must model: the probe skips it below and the
      // selected body executes it once.
      if (isa<sim::SimCoveragePointHitOp>(operation) ||
          isDirectOutput(operation) || isManagedRootInstrumentation(operation))
        return;
      if (terminalStores.contains(operation))
        return;
      if (sourceLocals.isLocalAccess(operation))
        return;
      if (auto store = dyn_cast<sim::SimRefStoreOp>(operation);
          store && cellFor(store.getReference()))
        return;
      if (!netsDirectlyAddressable && isa<sim::SimNetReadOp>(operation)) {
        traceRejection("runtime net read", operation);
        supported = false;
        return;
      }
      if (isa<sim::SimRefStoreOp, sim::SimDriverDriveOp,
              sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp>(
              operation)) {
        traceRejection("publication may be observed by a later read",
                       operation);
        supported = false;
        return;
      }
      // The current time (IEEE 1800-2023 20.3.1) cannot change within one
      // activation, so a dry run reads the value the activation itself sees.
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimReturnOp,
              sim::SimNBAEnqueueOp, sim::SimDisplayOp, sim::SimFinishOp,
              sim::SimStopOp, sim::SimFatalOp, sim::SimErrorOp,
              sim::SimProgramExitOp, sim::SimTerminationRequestedOp,
              sim::SimStatusCheckOp, sim::SimTimeNowOp, cf::BranchOp,
              cf::CondBranchOp>(operation))
        return;
      if (isAssertionControlRead(operation))
        return;
      if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        if (isPureValueHelper(
                isPureValueHelper,
                variantSymbols.lookup<sim::SimFuncOp>(call.getCallee())))
          return;
      }
      if (isa<sim::SimCallOp>(operation) || !isMemoryEffectFree(operation)) {
        traceRejection("unsupported effect", operation);
        supported = false;
      }
    });
    if (!supported)
      return sim::SimFuncOp{};

    SmallVector<DictionaryAttr> argumentAttrs;
    for (BlockArgument argument : source.getBody().front().getArguments())
      argumentAttrs.push_back(source.getArgAttrDict(argument.getArgNumber()));
    SmallVector<NamedAttribute> attributes{builder.getNamedAttr(
        "code_unit_id", builder.getI64IntegerAttr(codeUnit))};
    builder.setInsertionPointToEnd(&design.getBody().front());
    sim::SimFuncOp probe = sim::SimFuncOp::create(
        builder, source.getLoc(), name,
        FunctionType::get(module.getContext(),
                          source.getFunctionType().getInputs(),
                          TypeRange{builder.getI8Type()}),
        sim::EntryKind::Function, attributes, argumentAttrs);
    variantSymbols.insert(probe);
    detail::copyNativePartition(source, probe);
    schedule::inheritEvalRoles(source, probe);
    ::talos::schedule::set<::talos::schedule::Field::EvalBorrowedCaptures>(
        probe, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::EvalPathKnownPredicate>(
        probe, builder.getUnitAttr());
    if (::talos::schedule::has<detail::cleanEvalBodyAttr>(source))
      ::talos::schedule::set<detail::cleanEvalBodyAttr>(probe,
                                                        builder.getUnitAttr());
    SymbolTable::setSymbolVisibility(probe, SymbolTable::Visibility::Private);

    IRMapping mapping;
    Block &sourceEntry = source.getBody().front();
    Block &probeEntry = probe.getBody().front();
    mapping.map(&sourceEntry, &probeEntry);
    for (auto [from, to] :
         llvm::zip_equal(sourceEntry.getArguments(), probeEntry.getArguments()))
      mapping.map(from, to);
    for (Block &sourceBlock : llvm::drop_begin(source.getBody())) {
      Block *probeBlock = new Block;
      probe.getBody().push_back(probeBlock);
      mapping.map(&sourceBlock, probeBlock);
      for (BlockArgument argument : sourceBlock.getArguments())
        mapping.map(argument, probeBlock->addArgument(argument.getType(),
                                                      argument.getLoc()));
    }
    builder.setInsertionPointToStart(&probeEntry);
    SmallVector<sim::SimRefAllocOp> shadowCells;
    SmallVector<sim::SimRefLoadOp> shadowInitializers;
    for (const ProbeCell &cell : cells) {
      // Fixed captures may already have been replaced by context lookups.
      // Recreate this pure handle lookup before the speculative initial load.
      if (auto storage =
              cell.reference.getDefiningOp<sim::SimContextStorageOp>())
        builder.clone(*storage.getOperation(), mapping);
      auto initial = sim::SimRefLoadOp::create(
          builder, source.getLoc(), cell.type, mapping.lookup(cell.reference));
      shadowInitializers.push_back(initial);
      shadowCells.push_back(sim::SimRefAllocOp::create(
          builder, source.getLoc(),
          sim::RefType::get(module.getContext(), cell.type),
          initial.getResult()));
    }
    auto flatten = [&](Value value, Location location) -> Value {
      Type scalar = sim::getPackedScalarType(value.getType());
      if (scalar == value.getType())
        return value;
      return sim::SimPackedFlattenOp::create(builder, location, scalar, value);
    };
    auto unflatten = [&](Value value, Type type, Location location) -> Value {
      if (type == value.getType())
        return value;
      return sim::SimPackedUnflattenOp::create(builder, location, type, value);
    };
    for (Block &sourceBlock : source.getBody()) {
      builder.setInsertionPointToEnd(mapping.lookup(&sourceBlock));
      for (Operation &operation : sourceBlock) {
        // The two-state copy stores only the value plane of a blocking write,
        // so the unknown plane it leaves behind must already be zero. A path
        // guard replaces the owner's entry proof; read each target it writes,
        // which may still hold X (IEEE 1800-2023 6.8, Table 6-7: a 4-state
        // variable starts at 'x), so the known path below covers it.
        if (auto store = dyn_cast<sim::SimRefStoreOp>(operation);
            store && trackKnownState && hotProbeBlocks.contains(&sourceBlock) &&
            !sourceLocals.isLocalAccess(store) &&
            detail::containsLogic(store.getValue().getType()))
          sim::SimRefLoadOp::create(builder, store.getLoc(),
                                    store.getValue().getType(),
                                    mapping.lookup(store.getReference()));
        // Probes observe control flow without executing source statements.
        // Count a line only in the selected body or its cold callback.
        if (isa<sim::SimCoveragePointHitOp>(operation) ||
            isDirectOutput(&operation) || terminalStores.contains(&operation) ||
            isManagedRootInstrumentation(&operation))
          continue;
        Location location = operation.getLoc();
        if (hotProbeBlocks.contains(&sourceBlock)) {
          if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
            if (auto index = cellFor(load.getReference())) {
              const ProbeCell &cell = cells[*index];
              ProbeRange range = *rangeFor(load.getReference());
              Value value =
                  sim::SimRefLoadOp::create(builder, location, cell.type,
                                            shadowCells[*index].getResult());
              if (range != cell.range || load.getType() != cell.type) {
                value = flatten(value, location);
                Type scalar = sim::getPackedScalarType(load.getType());
                if (range != cell.range) {
                  uint64_t low = range.first - cell.range.first;
                  if (isa<sim::LogicType>(scalar))
                    value = sim::SimLogicExtractOp::create(
                        builder, location, scalar, value,
                        builder.getI64IntegerAttr(low));
                  else {
                    Value offset = arith::ConstantIntOp::create(
                        builder, location, low, 64);
                    value = sim::SimBitsDynExtractOp::create(
                        builder, location, scalar, value, offset);
                  }
                }
                value = unflatten(value, load.getType(), location);
              }
              mapping.map(load.getResult(), value);
              continue;
            }
          } else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation)) {
            if (auto index = cellFor(store.getReference())) {
              const ProbeCell &cell = cells[*index];
              ProbeRange range = *rangeFor(store.getReference());
              Value value = mapping.lookup(store.getValue());
              if (range != cell.range || value.getType() != cell.type) {
                value = flatten(value, location);
                if (range != cell.range) {
                  Value previous = sim::SimRefLoadOp::create(
                      builder, location, cell.type,
                      shadowCells[*index].getResult());
                  previous = flatten(previous, location);
                  uint64_t low = range.first - cell.range.first;
                  if (isa<sim::LogicType>(previous.getType()))
                    value = sim::SimLogicInsertOp::create(
                        builder, location, previous.getType(), previous, value,
                        builder.getI64IntegerAttr(low));
                  else {
                    Value offset = arith::ConstantIntOp::create(
                        builder, location, low, 64);
                    value = sim::SimBitsDynInsertOp::create(
                        builder, location, previous.getType(), previous, value,
                        offset);
                  }
                }
                value = unflatten(value, cell.type, location);
              }
              sim::SimRefStoreOp::create(builder, location, value,
                                         shadowCells[*index].getResult());
              continue;
            }
          }
        }
        builder.clone(operation, mapping);
      }
    }

    llvm::SmallPtrSet<Block *, 4> checkpointBlocks;
    llvm::MapVector<Block *, Location> checkpoints;
    probe.walk([&](Operation *operation) {
      if (sim::isColdRuntimeCheckpoint(operation)) {
        Block *block = operation->getBlock();
        checkpoints.try_emplace(block, operation->getLoc());
      }
    });
    for (auto [block, location] : checkpoints) {
      checkpointBlocks.insert(block);
    }

    llvm::SmallPtrSet<Block *, 16> reachable;
    SmallVector<Block *> pending{&probe.getBody().front()};
    while (!pending.empty()) {
      Block *block = pending.pop_back_val();
      if (!reachable.insert(block).second || block->empty())
        continue;
      // A checkpoint is replaced by a return below. Do not make its original
      // successors reachable through an edge that the replacement removes.
      if (checkpointBlocks.contains(block))
        continue;
      for (Block *successor : block->getTerminator()->getSuccessors())
        pending.push_back(successor);
    }
    SmallVector<Block *> unreachable;
    for (Block &block : probe.getBody())
      if (!reachable.contains(&block))
        unreachable.push_back(&block);

    // Detach the complete removed subgraph before destroying any operation.
    // A checkpoint can define values used in a now-unreachable successor, and
    // unreachable blocks can reference one another cyclically. Clearing or
    // erasing one block at a time would leave dangling SSA use-list links.
    for (Block *block : checkpointBlocks)
      if (reachable.contains(block))
        block->dropAllReferences();
    for (Block *block : unreachable)
      block->dropAllReferences();
    for (Block *block : unreachable)
      block->erase();
    for (auto [block, location] : checkpoints) {
      if (!reachable.contains(block))
        continue;
      block->clear();
      builder.setInsertionPointToEnd(block);
      Value checkpoint = arith::ConstantOp::create(
          builder, location, builder.getI8Type(), builder.getI8IntegerAttr(2));
      sim::SimReturnOp::create(builder, location, checkpoint);
    }

    if (!shadowCells.empty()) {
      SmallVector<PromotableAllocationOpInterface> allocations;
      for (auto cell : shadowCells)
        allocations.push_back(
            cast<PromotableAllocationOpInterface>(cell.getOperation()));
      DominanceInfo dominance(probe);
      mlir::DataLayout probeLayout = mlir::DataLayout::closest(probe);
      if (failed(tryToPromoteMemorySlots(allocations, builder, probeLayout,
                                         dominance))) {
        traceRejection("shadow cell promotion failed");
        variantSymbols.erase(probe);
        return sim::SimFuncOp{};
      }
      // A cell overwritten on every path does not read canonical state at
      // all. Do not let its unused initial value poison the known-state proof.
      for (auto initial : shadowInitializers)
        if (initial.getResult().use_empty())
          initial.erase();
    }

    // Validate the executable dry-run overlay, not the unpruned source body.
    // A checkpoint block is replaced above by a constant Tier-3 return, so
    // operations used only to prepare that cold leaf (for example the
    // simulation-time read required by a $finish diagnostic) are not part of
    // the generated Tier-1 closure. Rejecting the source before this pruning
    // lets one cold runtime leaf disable the complete periodic eval group.
    analysis::LocalStorageAnalysis probeLocals(probe);
    bool probeSupported = true;
    probe.walk([&](Operation *operation) {
      if (!probeSupported || operation == probe.getOperation())
        return;
      if (probeLocals.isLocalAccess(operation))
        return;
      if (!netsDirectlyAddressable && isa<sim::SimNetReadOp>(operation)) {
        probeSupported = false;
        return;
      }
      if (isa<sim::SimRefStoreOp, sim::SimDriverDriveOp,
              sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp>(
              operation)) {
        probeSupported = false;
        return;
      }
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimReturnOp,
              sim::SimNBAEnqueueOp, sim::SimTerminationRequestedOp,
              sim::SimTimeNowOp, cf::BranchOp, cf::CondBranchOp>(operation) ||
          isAssertionControlRead(operation))
        return;
      if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
        if (isPureValueHelper(
                isPureValueHelper,
                variantSymbols.lookup<sim::SimFuncOp>(call.getCallee())))
          return;
      }
      if (isa<sim::SimCallOp>(operation) || !isMemoryEffectFree(operation))
        probeSupported = false;
    });
    if (!probeSupported) {
      traceRejection("unsupported pruned predicate");
      variantSymbols.erase(probe);
      return sim::SimFuncOp{};
    }

    // A path-guarded route is only meaningful when some activation stays in
    // the generated closure. If every reachable exit is a checkpoint block,
    // the probe degenerates to the constant checkpoint answer: the dispatcher
    // would replace the whole activation with a bare checkpoint publication,
    // dropping the NBA staging that precedes the cold leaf and the edge
    // qualification that selected the activation. Decline the owner so it
    // keeps its canonical four-state route.
    bool hasGeneratedExit = false;
    probe.walk([&](sim::SimReturnOp returnOp) {
      if (!checkpointBlocks.contains(returnOp->getBlock()))
        hasGeneratedExit = true;
    });
    if (!hasGeneratedExit) {
      traceRejection("all exits are checkpoints");
      // Resume the canonical actor for this activation. Unlike restarting an
      // outlined body, that preserves the selected edge and any NBA prefix.
      ::talos::schedule::set<::talos::schedule::Field::EvalCheckpointOnly>(
          source, builder.getUnitAttr());
      variantSymbols.erase(probe);
      return sim::SimFuncOp{};
    }

    // The check above leaves two kinds of writes. An NBA has no effect within
    // the activation (IEEE 1800-2023 10.4.2), so the probe does not stage it.
    // A store to an automatic variable (6.21) publishes nothing, but later
    // reads and branches of the probe depend on it: keep it, or the probe can
    // answer for another path than the one that the body takes.
    SmallVector<sim::SimNBAEnqueueOp> publications;
    probe.walk(
        [&](sim::SimNBAEnqueueOp nba) { publications.push_back(nba); });
    if (!trackKnownState) {
      for (sim::SimNBAEnqueueOp publication : publications)
        publication->erase();
      SmallVector<sim::SimReturnOp> returns;
      probe.walk([&](sim::SimReturnOp returnOp) {
        if (!checkpointBlocks.contains(returnOp->getBlock()))
          returns.push_back(returnOp);
      });
      for (sim::SimReturnOp returnOp : returns) {
        builder.setInsertionPoint(returnOp);
        Value direct = arith::ConstantOp::create(builder, returnOp.getLoc(),
                                                 builder.getI8Type(),
                                                 builder.getI8IntegerAttr(1));
        sim::SimReturnOp::create(builder, returnOp.getLoc(), direct);
        returnOp.erase();
      }
      return probe;
    }

    SmallVector<Value> loadedValues;
    probe.walk([&](Operation *operation) {
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
        loadedValues.push_back(load.getResult());
      else if (auto read = dyn_cast<sim::SimNetReadOp>(operation))
        loadedValues.push_back(read.getResult());
    });

    // The probe must classify the complete four-state path, even after it
    // observes an unknown value. Returning at the first X/Z load conflates a
    // four-state body with a later Tier-3 checkpoint and can execute a native
    // prefix before restarting the runtime body. Thread path-knownness through
    // the CFG as an SSA block argument; introducing a late automatic reference
    // here would bypass the process lifetime analysis.
    builder.setInsertionPointToStart(&probeEntry);
    Value initiallyKnown =
        arith::ConstantOp::create(builder, source.getLoc(), builder.getI1Type(),
                                  builder.getBoolAttr(true));
    DenseMap<Block *, Value> incomingKnown;
    incomingKnown[&probeEntry] = initiallyKnown;
    for (Block &block : llvm::drop_begin(probe.getBody()))
      incomingKnown[&block] =
          block.addArgument(builder.getI1Type(), source.getLoc());

    llvm::SmallDenseSet<Value, 32> stateLoads(loadedValues.begin(),
                                              loadedValues.end());
    DenseMap<Block *, Value> outgoingKnown;
    for (Block &block : probe.getBody()) {
      Value knownSoFar = incomingKnown.lookup(&block);
      SmallVector<std::pair<Operation *, Value>> blockValues;
      for (Operation &operation : block) {
        for (Value result : operation.getResults())
          if (stateLoads.contains(result))
            blockValues.emplace_back(&operation, result);
        if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation))
          blockValues.emplace_back(&operation, nba.getValue());
      }
      for (auto [operation, loaded] : blockValues) {
        // Only four-state data has an unknown plane to inspect. Integer
        // control storage and two-state language types, including packed
        // bit vectors and their aggregates, cannot hold X/Z (IEEE 1800-2023
        // 6.11.2), so they never constrain the known path.
        if (!detail::containsLogic(loaded.getType()))
          continue;
        std::optional<unsigned> width =
            detail::nativeStateWidth(loaded.getType());
        // A load whose type has no native logic width cannot be probed for
        // known state. That is a limit of this predicate, not an invalid
        // design: decline the owner so it keeps its canonical four-state
        // route instead of failing an otherwise legal compilation.
        if (!width || isa<sim::UnpackedUnionType>(loaded.getType())) {
          traceRejection("load has no native logic width",
                         loaded.getDefiningOp());
          variantSymbols.erase(probe);
          return sim::SimFuncOp{};
        }
        Operation *load = operation;
        if (isa<sim::SimNBAEnqueueOp>(operation))
          builder.setInsertionPoint(operation);
        else
          builder.setInsertionPointAfter(operation);
        Value flattened = loaded;
        if (isa<sim::UnpackedArrayType, sim::UnpackedStructType>(
                loaded.getType())) {
          if (!sim::getFixedBitStreamPlan(loaded.getType())) {
            traceRejection("aggregate has no bounded fixed knownness plan",
                           load);
            variantSymbols.erase(probe);
            return sim::SimFuncOp{};
          }
          Value loadKnown = schedule::NativeKnownValueOp::create(
              builder, load->getLoc(), builder.getI1Type(), loaded);
          knownSoFar = arith::AndIOp::create(builder, load->getLoc(),
                                             knownSoFar, loadKnown);
          continue;
        }
        auto logicType = sim::LogicType::get(module.getContext(), *width);
        if (flattened.getType() != logicType)
          flattened = sim::SimPackedFlattenOp::create(builder, load->getLoc(),
                                                      logicType, flattened);
        Type bitsType = builder.getIntegerType(*width);
        Value bits = sim::SimLogicToBitsOp::create(builder, load->getLoc(),
                                                   bitsType, flattened);
        Value roundTrip = sim::SimLogicFromBitsOp::create(
            builder, load->getLoc(), logicType, bits);
        Value loadKnown = sim::SimLogicCompareOp::create(
            builder, load->getLoc(), builder.getI1Type(),
            sim::CompareKind::CaseEq, flattened, roundTrip);
        knownSoFar = arith::AndIOp::create(builder, load->getLoc(), knownSoFar,
                                           loadKnown);
      }
      outgoingKnown[&block] = knownSoFar;
    }
    for (sim::SimNBAEnqueueOp publication : publications)
      publication->erase();

    SmallVector<Operation *> branches;
    probe.walk([&](Operation *operation) {
      if (isa<cf::BranchOp, cf::CondBranchOp>(operation))
        branches.push_back(operation);
    });
    for (Operation *operation : branches) {
      Value known = outgoingKnown.lookup(operation->getBlock());
      builder.setInsertionPoint(operation);
      if (auto branch = dyn_cast<cf::BranchOp>(operation)) {
        SmallVector<Value> operands(branch.getDestOperands());
        operands.push_back(known);
        cf::BranchOp::create(builder, branch.getLoc(), branch.getDest(),
                             operands);
      } else {
        auto conditional = cast<cf::CondBranchOp>(operation);
        SmallVector<Value> trueOperands(conditional.getTrueDestOperands());
        SmallVector<Value> falseOperands(conditional.getFalseDestOperands());
        trueOperands.push_back(known);
        falseOperands.push_back(known);
        cf::CondBranchOp::create(builder, conditional.getLoc(),
                                 conditional.getCondition(),
                                 conditional.getTrueDest(), trueOperands,
                                 conditional.getFalseDest(), falseOperands);
      }
      operation->erase();
    }

    SmallVector<sim::SimReturnOp> returns;
    probe.walk([&](sim::SimReturnOp returnOp) {
      if (!checkpointBlocks.contains(returnOp->getBlock()))
        returns.push_back(returnOp);
    });
    for (sim::SimReturnOp returnOp : returns) {
      builder.setInsertionPoint(returnOp);
      Value known = outgoingKnown.lookup(returnOp->getBlock());
      Value twoState = arith::ConstantOp::create(builder, returnOp.getLoc(),
                                                 builder.getI8Type(),
                                                 builder.getI8IntegerAttr(1));
      Value fourState = arith::ConstantOp::create(builder, returnOp.getLoc(),
                                                  builder.getI8Type(),
                                                  builder.getI8IntegerAttr(0));
      Value route = arith::SelectOp::create(builder, returnOp.getLoc(), known,
                                            twoState, fourState);
      sim::SimReturnOp::create(builder, returnOp.getLoc(), route);
      returnOp.erase();
    }
    return probe;
  };

  for (sim::SimFuncOp source : sources) {
    if (!forceTwoState &&
        !variantEligibleSources.contains(source.getOperation()))
      continue;
    {
      auto probeName =
          (source.getSymName() + ".__talos_conditional_known").str();
      if (!variantSymbols.lookup(probeName)) {
        uint64_t probeUnit = nextCodeUnit;
        while (usedCodeUnits.contains(probeUnit))
          ++probeUnit;
        auto probe = materializeConditionalPromotionProbe(
            source, stateLayout, designHandles, variantSymbols, probeName,
            probeUnit);
        if (probe) {
          usedCodeUnits.insert(probeUnit);
          nextCodeUnit = probeUnit + 1;
          uint64_t scope =
              source.getCodeUnitIdAttr()
                  ? codeUnitScopes.lookup(source.getCodeUnitIdAttr().getUInt())
                  : 0;
          builder.setInsertionPointToEnd(&design.getBody().front());
          sim::SimCodeUnitDeclOp::create(
              builder, source.getLoc(), probeUnit, scope,
              sim::EntryKind::Function, builder.getStringAttr(probeName),
              builder.getStringAttr("activation-local conditional input proof"),
              builder.getUnitAttr());
        }
      }
    }
    builder.setInsertionPointToEnd(&design.getBody().front());
    SmallString<96> base;
    (source.getSymName() + ".__talos_two_state").toVector(base);
    unsigned counter = 0;
    SmallString<96> name = SymbolTable::generateSymbolName<96>(
        base,
        [&](StringRef candidate) {
          return variantSymbols.lookup(candidate) != nullptr;
        },
        counter);
    uint64_t codeUnit = allocateCodeUnit();
    uint64_t sourceScope = 0;
    if (auto sourceCodeUnit = source.getCodeUnitIdAttr()) {
      auto scope = codeUnitScopes.find(sourceCodeUnit.getUInt());
      if (scope == codeUnitScopes.end())
        return source.emitError(
                   "two-state eval source has no code-unit declaration"),
               failure();
      sourceScope = scope->second;
    }
    sim::SimCodeUnitDeclOp variantDeclaration = sim::SimCodeUnitDeclOp::create(
        builder, source.getLoc(), codeUnit, sourceScope,
        sim::EntryKind::Function, builder.getStringAttr(name),
        builder.getStringAttr("inductively two-state native eval body"),
        builder.getUnitAttr());
    Operation *cloned = source->clone();
    auto variant = cast<sim::SimFuncOp>(cloned);
    variant.setSymName(name);
    variant.setCodeUnitIdAttr(builder.getI64IntegerAttr(codeUnit));
    ::talos::schedule::set<::talos::schedule::Field::EvalInductiveTwoState>(
        variant, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::EvalFourStateSource>(
        variant,
        FlatSymbolRefAttr::get(module.getContext(), source.getSymName()));
    if (knownOnlyPathSources.contains(source.getOperation()))
      ::talos::schedule::set<schedule::Field::EvalInfallible>(
          variant, builder.getUnitAttr());
    variant.walk([&](sim::SimNBAEnqueueOp nba) {
      ::talos::schedule::set<schedule::metadata::evalCompactNBAMetadata>(
          nba, UnitAttr::get(module.getContext()));
    });
    SymbolTable::setSymbolVisibility(variant, SymbolTable::Visibility::Private);
    variantSymbols.insert(cloned, design.getBody().front().end());
    ::talos::schedule::set<schedule::metadata::evalTwoStateVariant>(
        source, FlatSymbolRefAttr::get(module.getContext(), name));
    if (::talos::schedule::has<
            ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
            source)) {
      SmallString<112> probeName;
      (source.getSymName() + ".__talos_path_known").toVector(probeName);
      unsigned probeCounter = 0;
      probeName = SymbolTable::generateSymbolName<112>(
          probeName,
          [&](StringRef candidate) {
            return variantSymbols.lookup(candidate) != nullptr;
          },
          probeCounter);
      uint64_t probeCodeUnit = allocateCodeUnit();
      FailureOr<sim::SimFuncOp> probe =
          materializePathKnownProbe(source, probeName, probeCodeUnit);
      if (failed(probe))
        return failure();
      if (!*probe) {
        if (resetPathSources.contains(source.getOperation())) {
          // This optional early-entry proof may fail on an unsupported
          // overlay. Retain the valid whole-owner range certificate.
          ::talos::schedule::remove<
              ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
              source);
          ::talos::schedule::remove<
              ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
              variant);
          ::talos::schedule::remove<schedule::Field::EvalInfallible>(variant);
          variantNames[source.getSymName()] = name.str().str();
          variants.push_back(variant);
          variantDeclarations[variant.getOperation()] =
              variantDeclaration.getOperation();
          continue;
        }
        // An empty owner-level range is sound only when a path predicate
        // guards every activation.  If that predicate needs an unsupported
        // dry-run overlay, or if it proves that no activation stays in the
        // generated closure, retain the canonical four-state route.
        unsupportedVariantSources.insert(source.getSymName());
        ::talos::schedule::remove<schedule::metadata::evalTwoStateVariant>(
            source);
        ::talos::schedule::remove<
            ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(source);
        // Without a cold leaf an activation root's canonical route needs no
        // interception: every activation runs its canonical body, whose direct
        // outputs (an inline $finish or $fatal among them) execute in place.
        if (rootSet.contains(source) && !sourceCallers.count(source) &&
            !closureHasColdLeaf(source)) {
          variantSymbols.erase(variant);
          variantDeclaration.erase();
          continue;
        }
        // The wrapper resumes the original activation, preserving preceding
        // NBAs and DPI copy-out, so an activation root keeps that route for
        // every activation, as when all its exits are checkpoints, rather than
        // leaving its leaves unguarded: each activation runs once, in source
        // order, and its NBAs keep their order on the runtime queue (IEEE
        // 1800-2023 4.6). Calls to a shared helper do not pass through that
        // wrapper, so they still need the unguarded-leaf check.
        if (rootSet.contains(source) && !sourceCallers.count(source)) {
          ::talos::schedule::set<::talos::schedule::Field::EvalCheckpointOnly>(
              source, builder.getUnitAttr());
          native::reportFallback(module, {"checkpoint",
                                          "checkpoint-only-activation",
                                          source.getSymName(),
                                          source.getLoc(),
                                          std::nullopt,
                                          {}});
        } else {
          schedule::set<schedule::metadata::evalUnsupportedCheckpointOwner>(
              source, builder.getStringAttr(source.getSymName()));
        }
        variantSymbols.erase(variant);
        variantDeclaration.erase();
        continue;
      } else {
        SmallString<112> checkpointProbeName;
        (source.getSymName() + ".__talos_checkpoint_path")
            .toVector(checkpointProbeName);
        unsigned checkpointProbeCounter = 0;
        checkpointProbeName = SymbolTable::generateSymbolName<112>(
            checkpointProbeName,
            [&](StringRef candidate) {
              return variantSymbols.lookup(candidate) != nullptr;
            },
            checkpointProbeCounter);
        uint64_t checkpointProbeCodeUnit = allocateCodeUnit();
        FailureOr<sim::SimFuncOp> checkpointProbe = materializePathKnownProbe(
            source, checkpointProbeName, checkpointProbeCodeUnit,
            /*trackKnownState=*/false);
        if (failed(checkpointProbe) || !*checkpointProbe)
          return failure();
        builder.setInsertionPointToEnd(&design.getBody().front());
        sim::SimCodeUnitDeclOp::create(
            builder, source.getLoc(), probeCodeUnit, sourceScope,
            sim::EntryKind::Function, builder.getStringAttr(probeName),
            builder.getStringAttr("path-sensitive two-state entry predicate"),
            builder.getUnitAttr());
        sim::SimCodeUnitDeclOp::create(
            builder, source.getLoc(), checkpointProbeCodeUnit, sourceScope,
            sim::EntryKind::Function,
            builder.getStringAttr(checkpointProbeName),
            builder.getStringAttr("known-state checkpoint path predicate"),
            builder.getUnitAttr());
        ::talos::schedule::set<::talos::schedule::Field::EvalPathKnownProbe>(
            variant, FlatSymbolRefAttr::get(module.getContext(), probeName));
        ::talos::schedule::set<schedule::metadata::evalPathGuardedTwoState>(
            variant, builder.getUnitAttr());
        pathProbeRoutes.push_back(schedule::PathProbeRouteAttr::get(
            builder.getContext(),
            FlatSymbolRefAttr::get(module.getContext(), name),
            FlatSymbolRefAttr::get(module.getContext(), probeName),
            FlatSymbolRefAttr::get(module.getContext(), checkpointProbeName)));
      }
    }
    variantNames[source.getSymName()] = name.str().str();
    variants.push_back(variant);
    variantDeclarations[variant.getOperation()] =
        variantDeclaration.getOperation();
  }

  // Reject callers transitively as well.  Their cloned calls would otherwise
  // remain bound to an unsupported four-state checkpoint leaf after the
  // caller itself had entered a nominally two-state closure.
  SmallVector<Operation *> unsupportedWorklist;
  DenseSet<Operation *> unsupportedSources;
  for (const auto &name : unsupportedVariantSources)
    if (auto function = variantSymbols.lookup<sim::SimFuncOp>(name.getKey())) {
      unsupportedSources.insert(function);
      unsupportedWorklist.push_back(function);
    }
  while (!unsupportedWorklist.empty()) {
    Operation *callee = unsupportedWorklist.pop_back_val();
    for (Operation *caller : sourceCallers.lookup(callee))
      if (unsupportedSources.insert(caller).second)
        unsupportedWorklist.push_back(caller);
  }
  SmallVector<sim::SimFuncOp> retained;
  for (sim::SimFuncOp variant : variants) {
    auto sourceRef =
        ::talos::schedule::get<::talos::schedule::Field::EvalFourStateSource>(
            variant);
    sim::SimFuncOp source =
        sourceRef ? variantSymbols.lookup<sim::SimFuncOp>(sourceRef.getValue())
                  : sim::SimFuncOp{};
    if (source && !unsupportedSources.contains(source)) {
      retained.push_back(variant);
      continue;
    }
    if (source) {
      unsupportedVariantSources.insert(source.getSymName());
      ::talos::schedule::remove<schedule::metadata::evalTwoStateVariant>(
          source);
      variantNames.erase(source.getSymName());
    }
    if (Operation *declaration = variantDeclarations.lookup(variant))
      declaration->erase();
    variantDeclarations.erase(variant);
    variantSymbols.erase(variant);
  }
  variants = std::move(retained);

  // A cut activation is executable only through a retained probe. This
  // also covers a rejected promotion or an unsupported dry-run prefix.
  for (sim::SimFuncOp root : roots)
    if (discardable::has<schedule::ProcessCheckpoint>(root) &&
        (!schedule::has<schedule::metadata::evalTwoStateVariant>(root) ||
         !schedule::has<schedule::Field::EvalInheritedTwoStateCheckpoint>(
             root)))
      schedule::set<schedule::Field::EvalCheckpointOnly>(root,
                                                         builder.getUnitAttr());

  for (sim::SimFuncOp variant : variants)
    variant.walk([&](sim::SimCallOp call) {
      auto replacement = variantNames.find(call.getCallee());
      if (replacement != variantNames.end())
        retargetPrivateCall(call, FlatSymbolRefAttr::get(module.getContext(),
                                                         replacement->second));
    });

  recordGuardedCovers(variants, variantSymbols, stateLayout, designHandles);

  // Four-state Eval bodies and ordinary coroutines initially share value
  // helpers. Later transition materialization replaces runtime publication
  // inside the generated call closure with direct ingress stores, so mutating
  // a shared definition would make the coroutine publish to the wrong queue
  // after external disturbance. Give the four-state Eval roots a private
  // helper graph. The independently generated two-state roots already call
  // their private inductive variants and need no second clone here.
  SmallVector<sim::SimFuncOp> helperSources;
  llvm::SmallPtrSet<Operation *, 16> helperSet;
  SmallVector<sim::SimFuncOp> pending(roots.begin(), roots.end());
  llvm::SmallPtrSet<Operation *, 16> visitedHelpers;
  while (!pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!visitedHelpers.insert(function.getOperation()).second)
      continue;
    function.walk([&](sim::SimCallOp call) {
      sim::SimFuncOp callee =
          variantSymbols.lookup<sim::SimFuncOp>(call.getCallee());
      if (!callee || callee.isExternal() ||
          ::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
              callee))
        return;
      if (helperSet.insert(callee.getOperation()).second)
        helperSources.push_back(callee);
      pending.push_back(callee);
    });
  }
  llvm::SmallPtrSet<Operation *, 16> privateHelperSet;
  for (sim::SimFuncOp helper : helperSources)
    helper.walk([&](Operation *operation) {
      // Every immediate source update below may publish a static scheduler
      // transition when it is lowered.  Transition materialization rewrites
      // that publication to Eval ingress, so keep shared coroutine helpers
      // out of the rewrite closure for all source kinds, not just variables.
      if (isDirectOutput(operation) ||
          isa<sim::SimRefStoreOp, sim::SimNetWriteOp, sim::SimDriverDriveOp,
              sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp>(
              operation))
        privateHelperSet.insert(helper.getOperation());
    });
  SmallVector<Operation *> privateWorklist(privateHelperSet.begin(),
                                           privateHelperSet.end());
  while (!privateWorklist.empty()) {
    Operation *callee = privateWorklist.pop_back_val();
    for (Operation *caller : sourceCallers.lookup(callee))
      if (helperSet.contains(caller) && privateHelperSet.insert(caller).second)
        privateWorklist.push_back(caller);
  }

  llvm::StringMap<std::string> privateHelperNames;
  SmallVector<sim::SimFuncOp> privateHelpers;
  for (sim::SimFuncOp source : helperSources) {
    if (!privateHelperSet.contains(source.getOperation()))
      continue;
    builder.setInsertionPointToEnd(&design.getBody().front());
    SmallString<112> base;
    (source.getSymName() + ".__talos_eval_private").toVector(base);
    unsigned counter = 0;
    SmallString<112> name = SymbolTable::generateSymbolName<112>(
        base,
        [&](StringRef candidate) {
          return variantSymbols.lookup(candidate) != nullptr;
        },
        counter);
    uint64_t codeUnit = allocateCodeUnit();
    uint64_t sourceScope = 0;
    if (auto sourceCodeUnit = source.getCodeUnitIdAttr()) {
      auto scope = codeUnitScopes.find(sourceCodeUnit.getUInt());
      if (scope == codeUnitScopes.end())
        return source.emitError(
                   "Eval helper source has no code-unit declaration"),
               failure();
      sourceScope = scope->second;
    }
    sim::SimCodeUnitDeclOp::create(
        builder, source.getLoc(), codeUnit, sourceScope,
        sim::EntryKind::Function, builder.getStringAttr(name),
        builder.getStringAttr("private four-state native eval helper"),
        builder.getUnitAttr());
    Operation *detached = source->clone();
    auto clone = cast<sim::SimFuncOp>(detached);
    clone.setSymName(name);
    clone.setCodeUnitIdAttr(builder.getI64IntegerAttr(codeUnit));
    ::talos::schedule::set<::talos::schedule::Field::EvalPrivateHelper>(
        clone, builder.getUnitAttr());
    ::talos::schedule::remove<schedule::metadata::evalTwoStateVariant>(clone);
    ::talos::schedule::remove<
        ::talos::schedule::Field::EvalConditionallyTwoState>(clone);
    ::talos::schedule::remove<
        ::talos::schedule::Field::EvalLocalPromotionRanges>(clone);
    SymbolTable::setSymbolVisibility(clone, SymbolTable::Visibility::Private);
    variantSymbols.insert(detached, design.getBody().front().end());
    privateHelperNames[source.getSymName()] = name.str().str();
    privateHelpers.push_back(clone);
  }
  auto redirectPrivateHelpers = [&](sim::SimFuncOp function) {
    function.walk([&](sim::SimCallOp call) {
      auto replacement = privateHelperNames.find(call.getCallee());
      if (replacement != privateHelperNames.end())
        retargetPrivateCall(call, FlatSymbolRefAttr::get(module.getContext(),
                                                         replacement->second));
    });
  };
  for (sim::SimFuncOp root : roots)
    redirectPrivateHelpers(root);
  for (sim::SimFuncOp helper : privateHelpers)
    redirectPrivateHelpers(helper);

  // Classify helpers without marking their shared canonical definitions.
  // Only private generated copies may bypass monitor bookkeeping and format
  // their supplied snapshots directly, including diagnostics on stderr.
  // Epoch-armed deferred reports likewise stay inline in private copies.
  auto markDirectOutput = [&](sim::SimFuncOp function) {
    function.walk([&](Operation *operation) {
      if (isa<sim::SimDisplayOp, sim::SimDeferredEnqueueOp, sim::SimSpawnOp>(
              operation) &&
          isDirectOutput(operation))
        ::talos::schedule::set<schedule::Field::EvalDirectOutput>(
            operation, builder.getUnitAttr());
    });
  };
  for (sim::SimFuncOp helper : privateHelpers)
    markDirectOutput(helper);
  for (sim::SimFuncOp variant : variants)
    markDirectOutput(variant);

  // Promotion tagged private helper stores before activation cloning. Consume
  // that proof only in the eval-specialized helper graphs; canonical helpers
  // keep publishing for Tier 2/3 and merely lose the transient marker before
  // dialect conversion. Two-state helper variants are a separate generated
  // closure and need the same treatment as four-state private helpers.
  for (sim::SimFuncOp variant : variants)
    eraseEvalDiscardableStores(variant);
  for (sim::SimFuncOp helper : privateHelpers)
    eraseEvalDiscardableStores(helper);
  if (!pathProbeRoutes.empty())
    ::talos::schedule::set<::talos::schedule::Field::EvalPathProbeRoutes>(
        module, builder.getArrayAttr(pathProbeRoutes));
  return success();
}

// A writable interface does not authorize a writer to interleave with the
// runtime-free evaluator. Clone its call closure so the boundary-checked clean
// version can use direct planes without weakening canonical fallback bodies.
void materializeCleanEvalBodies(sim::SimDesignOp design) {
  SymbolTable symbols(design);
  SmallVector<std::pair<sim::SimFuncOp, sim::SimFuncOp>> roots;
  SmallVector<sim::SimFuncOp> sources;
  DenseSet<Operation *> seen;
  DenseMap<uint64_t, uint64_t> codeUnitScopes;
  uint64_t nextCodeUnit = 1;
  for (auto declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>()) {
    nextCodeUnit = std::max(nextCodeUnit, declaration.getId() + 1);
    codeUnitScopes.try_emplace(declaration.getId(), declaration.getScopeId());
  }
  for (auto actor : design.getBody().front().getOps<sim::SimFuncOp>()) {
    auto body =
        ::talos::schedule::get<::talos::schedule::Field::EvalBody>(actor);
    auto source = body ? symbols.lookup<sim::SimFuncOp>(body.getValue())
                       : sim::SimFuncOp{};
    if (!source || source.getEntryKind() == sim::EntryKind::Observer)
      continue;
    roots.emplace_back(actor, source);
    if (seen.insert(source).second)
      sources.push_back(source);
  }
  for (size_t index = 0; index != sources.size(); ++index) {
    sim::SimFuncOp source = sources[index];
    source.walk([&](sim::SimCallOp call) {
      auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      if (callee && !callee.isExternal() && seen.insert(callee).second)
        sources.push_back(callee);
    });
  }
  DenseMap<Operation *, sim::SimFuncOp> clones;
  OpBuilder builder(design.getContext());
  for (sim::SimFuncOp source : sources) {
    auto clone = cast<sim::SimFuncOp>(source->clone());
    clone.setSymName((source.getSymName() + ".__talos_clean").str());
    ::talos::schedule::set<detail::cleanEvalBodyAttr>(clone,
                                                      builder.getUnitAttr());
    clone.setCodeUnitIdAttr(builder.getI64IntegerAttr(nextCodeUnit));
    symbols.insert(clone, design.getBody().front().end());
    builder.setInsertionPoint(clone);
    uint64_t scope = 0;
    if (auto codeUnit = source.getCodeUnitId())
      scope = codeUnitScopes.lookup(*codeUnit);
    codeUnitScopes.try_emplace(nextCodeUnit, scope);
    sim::SimCodeUnitDeclOp::create(
        builder, source.getLoc(), nextCodeUnit++, scope,
        sim::EntryKind::Function, builder.getStringAttr(clone.getSymName()),
        builder.getStringAttr("boundary-guarded clean native eval body"),
        builder.getUnitAttr());
    clones[source] = clone;
  }
  for (sim::SimFuncOp source : sources)
    clones.lookup(source).walk([&](sim::SimCallOp call) {
      auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      if (auto clone = clones.lookup(callee))
        retargetPrivateCall(call, FlatSymbolRefAttr::get(clone));
    });
  for (auto [actor, source] : roots)
    ::talos::schedule::set<::talos::schedule::Field::EvalBody>(
        actor, FlatSymbolRefAttr::get(clones.lookup(source).getSymNameAttr()));
  // The canonical copies are no longer generated-evaluator roots. Keeping
  // their raw marker would pull guarded runtime loads back into the closure.
  for (sim::SimFuncOp source : sources)
    ::talos::schedule::remove<::talos::schedule::Field::EvalRawCaptures>(
        source);
}

} // namespace talos::detail
