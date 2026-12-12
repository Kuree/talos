//===- SimulationAOTMaterializationEvalBodies.cpp - Eval bodies -----------===//
//
// Selecting the generated eval bodies and normalizing them under clock kernels:
// wide transitions, generated transition ranges, the generic NBA queue
// windows, and the proof that each dynamic eval NBA can run in generated code.
// Also defines the shared helpers constantU64, isGeneratedEvalBody,
// collectGeneratedEvalCallClosure and loadByteSlice.
//
//===----------------------------------------------------------------------===//

#include "NativeEvalPlanBuilder.h"

#include "NativeHandleChain.h"
#include "NativeRuntimeCalls.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/CallInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/IR/DataLayout.h"
#include <functional>

using namespace mlir;

namespace talos::detail {

using GeneratedTransitionRange =
    std::tuple<uint32_t, uint64_t, uint64_t, unsigned>;

std::optional<uint64_t> constantU64(Value value) {
  IntegerAttr integer;
  if (auto constant = value.getDefiningOp<LLVM::ConstantOp>())
    integer = dyn_cast<IntegerAttr>(constant.getValue());
  else if (auto constant = value.getDefiningOp<arith::ConstantOp>())
    integer = dyn_cast<IntegerAttr>(constant.getValue());
  return integer ? std::optional<uint64_t>{integer.getValue().getZExtValue()}
                 : std::nullopt;
}

bool isGeneratedEvalBody(sim::SimFuncOp function,
                         const llvm::StringSet<> *selectedRawBodies) {
  if (selectedRawBodies && !selectedRawBodies->contains(function.getSymName()))
    return false;
  return !::talos::schedule::has<evalRuntimeNBARequiredAttr>(function) &&
         (::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
              function) ||
          ::talos::schedule::has<
              ::talos::schedule::Field::EvalPathKnownPredicate>(function) ||
          ::talos::schedule::has<
              ::talos::schedule::Field::EvalSelectedTwoState>(function));
}

SmallVector<sim::SimFuncOp>
collectGeneratedEvalCallClosure(ModuleOp module,
                                const llvm::StringSet<> *selectedRawBodies) {
  // This walk does not mutate symbols. Index each owning design once instead
  // of scanning all code units for every edge of the generated call graph.
  SymbolTableCollection symbolTables;
  SmallVector<sim::SimFuncOp> closure;
  SmallVector<sim::SimFuncOp> pending;
  llvm::SmallPtrSet<Operation *, 16> visited;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        if (isGeneratedEvalBody(function, selectedRawBodies))
          pending.push_back(function);
      });
  while (!pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!visited.insert(function.getOperation()).second)
      continue;
    closure.push_back(function);
    sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
    function.walk([&](Operation *operation) {
      if (!design)
        return;
      StringRef calleeName;
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        calleeName = call.getCallee();
      else if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
        if (!call.getCallee())
          return;
        calleeName = *call.getCallee();
      } else {
        return;
      }
      if (sim::SimFuncOp callee = symbolTables.lookupSymbolIn<sim::SimFuncOp>(
              design, StringAttr::get(module.getContext(), calleeName)))
        pending.push_back(callee);
    });
  }
  return closure;
}

static FailureOr<SmallVector<GeneratedTransitionRange>>
collectGeneratedTransitionRanges(ModuleOp module,
                                 ArrayRef<NativeDirectFragment> fragments,
                                 const NativeStateLayout &stateLayout,
                                 const llvm::StringSet<> *selectedRawBodies) {
  SmallVector<GeneratedTransitionRange> ranges;
  LogicalResult valid = success();
  for (sim::SimFuncOp function :
       collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
    if (failed(valid))
      break;
    unsigned directFragment = UINT_MAX;
    if (auto identity = ::talos::schedule::get<
            ::talos::schedule::Field::EvalDirectFragment>(function);
        identity && identity.getInt() >= 0 &&
        static_cast<uint64_t>(identity.getInt()) < fragments.size())
      directFragment = static_cast<unsigned>(identity.getUInt());
    function.walk([&](schedule::NativeTransitionOp call) {
      if (failed(valid))
        return;
      uint64_t staticState = call.getStaticState();
      std::optional<uint64_t> lowBit = constantU64(call.getOffset());
      uint64_t bitWidth = call.getWidth();
      if (lowBit)
        ranges.emplace_back(static_cast<uint32_t>(staticState), *lowBit,
                            bitWidth, directFragment);
      else {
        const auto *bound = stateLayout.findBound(staticState);
        if (!bound) {
          valid = call.emitError("eval dynamic transition has no root bounds");
          return;
        }
        ranges.emplace_back(static_cast<uint32_t>(staticState), 0, bound->width,
                            directFragment);
      }
    });
  }
  if (failed(valid))
    return failure();
  return ranges;
}

struct DynamicEvalNBAProofContext {
  const NativeStateLayout &stateLayout;
  const NativeStaticNBAPlan &staticNBAPlan;
  ArrayRef<talos_rt_static_fanout_entry> fanoutEntries;
  ArrayRef<NativeDirectFragment> directFragments;
  ArrayRef<std::string> mergedExecutors;
  ArrayRef<unsigned> periodicEntryRecords;
  ArrayRef<uint32_t> periodicOwnerBits;
  ArrayRef<NativePeriodicClock> periodicClocks;
  ArrayRef<NativePeriodicAlias> periodicAliases;
  ArrayRef<GeneratedTransitionRange> generatedTransitionRanges;
  schedule::ComputeGraphAttr computeGraph;
  ArrayRef<uint8_t> orderedRootClosed;
  const DenseMap<std::pair<Operation *, uint64_t>, uint32_t> &sourceRegions;
};

// The native pipeline owns one immutable proof inventory after fanout and
// generated transitions are frozen. Compute record, root and semantic-site
// summaries once, before any NBA call is rewritten. This preserves the ingress
// checks and source order required by IEEE 1800-2023 4.6 and 10.4.2 without
// rescanning the whole design for each enqueue.
struct DynamicEvalNBAProofAnalysis {
  struct RootSites {
    size_t count = 0, semanticCount = 0;
    uint64_t first = UINT64_MAX, last = UINT64_MAX;
  };
  DynamicEvalNBAProofAnalysis(const DynamicEvalNBAProofContext &proofContext,
                              ArrayRef<sim::SimFuncOp> functions) {
    const auto &stateLayout = proofContext.stateLayout;
    const auto &plan = proofContext.staticNBAPlan;
    auto semanticOrigin = [&](uint64_t site) {
      auto origin = plan.siteSemanticOrigins.find(site);
      return origin == plan.siteSemanticOrigins.end() ? site : origin->second;
    };
    for (auto [record, name] : llvm::enumerate(proofContext.mergedExecutors))
      executorRecords.try_emplace(name, record);
    DenseMap<uint32_t, llvm::SmallDenseSet<uint64_t, 4>> rootOrigins;
    for (const auto &site : plan.sites) {
      auto &summary = rootSites[site.root];
      ++summary.count;
      if (summary.first == UINT64_MAX)
        summary.first = site.site;
      summary.last = site.site;
      rootOrigins[site.root].insert(semanticOrigin(site.site));
    }
    for (const auto &[root, origins] : rootOrigins)
      rootSites[root].semanticCount = origins.size();
    for (auto function : functions)
      function.walk([&](schedule::NativeNBAStageOp stage) {
        ++semanticSiteCalls[{function.getOperation(),
                             semanticOrigin(stage.getSite())}];
      });

    // A route can enter its ordinary merged record and its periodic owner.
    // Keep each bucket in table order, including early rejection diagnostics.
    DenseMap<uint32_t, SmallVector<size_t>> recordFanouts;
    for (auto [index, fanout] : llvm::enumerate(proofContext.fanoutEntries)) {
      uint32_t periodicOwner =
          index < proofContext.periodicOwnerBits.size() &&
                  proofContext.periodicOwnerBits[index] != UINT32_MAX
              ? proofContext.periodicOwnerBits[index]
              : fanout.merged_bit;
      bool generic = fanoutRoute(fanout) != TALOS_RT_FANOUT_RUNTIME;
      if (generic)
        recordFanouts[fanout.merged_bit].push_back(index);
      if (!generic || periodicOwner != fanout.merged_bit)
        recordFanouts[periodicOwner].push_back(index);
    }
    auto periodicLocalBit =
        [&](uint32_t staticState,
            uint64_t physicalBit) -> std::optional<uint64_t> {
      const auto *bound = stateLayout.findBound(staticState);
      if (!bound || physicalBit < bound->offset ||
          physicalBit - bound->offset >= bound->width)
        return std::nullopt;
      return physicalBit - bound->offset;
    };
    auto isExactPeriodicIngress = [&](const auto &fanout) {
      if (fanout.bit_width == 0 ||
          fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
          fanoutRoute(fanout) == TALOS_RT_FANOUT_PERIODIC_ALIAS)
        return false;
      const auto *bound = stateLayout.findBound(fanout.static_state);
      if (bound && fanout.bit_width == 1 &&
          stateLayout.hasClockTickBound(fanout.static_state,
                                        bound->offset + fanout.low_bit))
        return true;
      auto periodicBitTouches = [&](uint64_t bit) {
        if (fanout.low_bit > bit || bit - fanout.low_bit >= fanout.bit_width)
          return false;
        return fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
               fanout.low_bit == bit;
      };
      bool clockIngress = llvm::any_of(
          proofContext.periodicClocks, [&](const NativePeriodicClock &clock) {
            std::optional<uint64_t> bit =
                periodicLocalBit(clock.getStaticState(), clock.getBitOffset());
            return bit && fanout.static_state == clock.getStaticState() &&
                   periodicBitTouches(*bit);
          });
      bool aliasIngress = llvm::any_of(
          proofContext.periodicAliases, [&](const NativePeriodicAlias &alias) {
            std::optional<uint64_t> bit = periodicLocalBit(
                alias.getTargetStaticState(), alias.getTargetBitOffset());
            return bit && fanout.static_state == alias.getTargetStaticState() &&
                   periodicBitTouches(*bit);
          });
      return clockIngress || aliasIngress;
    };
    for (const auto &[record, fanouts] : recordFanouts) {
      auto &proof = periodicIngressProofs[record];
      bool sawIngress = false;
      proof.exclusivePeriodicIngress =
          llvm::all_of(fanouts, [&, &record = record](size_t fanoutIndex) {
            const auto &fanout = proofContext.fanoutEntries[fanoutIndex];
            uint32_t periodicOwner =
                fanoutIndex < proofContext.periodicOwnerBits.size() &&
                        proofContext.periodicOwnerBits[fanoutIndex] !=
                            UINT32_MAX
                    ? proofContext.periodicOwnerBits[fanoutIndex]
                    : fanout.merged_bit;
            bool exactPeriodic = isExactPeriodicIngress(fanout);
            // Runtime routes do not own a merged model bit. Their default bit
            // field can equal this record (especially record zero), but a
            // separate procedural clock waiter is not ingress to this writer.
            bool genericIngress =
                fanoutRoute(fanout) != TALOS_RT_FANOUT_RUNTIME &&
                fanout.merged_bit == record;
            bool periodicIngress = exactPeriodic && periodicOwner == record;
            if (!genericIngress && !periodicIngress)
              return true;
            sawIngress = true;
            if (genericIngress && !exactPeriodic) {
              ++proof.nonPeriodicIngressCount;
              return false;
            }
            ++proof.periodicIngressCount;
            uint64_t end = fanout.low_bit + fanout.bit_width;
            const auto *inferredBound =
                stateLayout.findBound(fanout.static_state);
            bool inferredTickBound =
                inferredBound && fanout.bit_width == 1 &&
                stateLayout.hasClockTickBound(fanout.static_state,
                                              inferredBound->offset +
                                                  fanout.low_bit);
            bool conflict = llvm::any_of(
                proofContext.generatedTransitionRanges, [&](const auto &range) {
                  // The inference result already covers every physical writer,
                  // including generated port forwarding and NBA clock outputs.
                  // Those writers implement the proved cadence; their presence
                  // is not an additional asynchronous disturbance.
                  if (inferredTickBound)
                    return false;
                  auto [state, low, rangeWidth, sourceIndex] = range;
                  bool periodicKernelSource = false;
                  if (sourceIndex < proofContext.directFragments.size()) {
                    const NativeDirectFragment &source =
                        proofContext.directFragments[sourceIndex];
                    periodicKernelSource = llvm::any_of(
                        proofContext.periodicClocks,
                        [&](const NativePeriodicClock &clock) {
                          return source.actorSlot == clock.getActorSlot() &&
                                 source.continuation == clock.getContinuation();
                        });
                    periodicKernelSource |= llvm::any_of(
                        proofContext.periodicAliases,
                        [&](const NativePeriodicAlias &alias) {
                          return source.actorSlot ==
                                     alias.getForwardingActorSlot() &&
                                 source.continuation ==
                                     alias.getForwardingContinuation();
                        });
                  }
                  if (periodicKernelSource)
                    return false;
                  return state == fanout.static_state && low < end &&
                         fanout.low_bit < low + rangeWidth;
                });
            proof.periodicIngressTransitionConflicts += conflict;
            return !conflict;
          });
      proof.exclusivePeriodicIngress &= sawIngress;
    }
  }
  llvm::StringMap<unsigned> executorRecords;
  DenseMap<uint32_t, DynamicEvalNBAProof> periodicIngressProofs;
  DenseMap<uint32_t, RootSites> rootSites;
  DenseMap<std::pair<Operation *, uint64_t>, unsigned> semanticSiteCalls;
};

static uint32_t
getDynamicNBACommitRegion(sim::SimFuncOp function,
                          const DynamicEvalNBAProofContext &proofContext) {
  if (auto identity =
          ::talos::schedule::get<::talos::schedule::Field::EvalDirectFragment>(
              function);
      identity && identity.getInt() >= 0 &&
      static_cast<uint64_t>(identity.getInt()) <
          proofContext.directFragments.size() &&
      proofContext.computeGraph) {
    uint32_t graphRegion = UINT32_MAX;
    const NativeDirectFragment &direct =
        proofContext.directFragments[identity.getUInt()];
    for (uint32_t fragmentID : direct.fragmentIDs) {
      if (fragmentID >= proofContext.computeGraph.getNodes().size())
        return UINT32_MAX;
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
          proofContext.computeGraph.getNodes()[fragmentID]);
      if (!fragment)
        continue;
      uint32_t region = UINT32_MAX;
      if (fragment.getRegion() == schedule::ComputeRegionKind::Active)
        region = TALOS_RT_REGION_ACTIVE;
      else if (fragment.getRegion() == schedule::ComputeRegionKind::Reactive)
        region = TALOS_RT_REGION_REACTIVE;
      if (region == UINT32_MAX)
        return UINT32_MAX;
      if (graphRegion != UINT32_MAX && graphRegion != region)
        return UINT32_MAX;
      graphRegion = region;
    }
    if (graphRegion != UINT32_MAX)
      return graphRegion + 2;
  }

  uint32_t homeRegion = getRuntimeEventRegion(function.getHomeRegion());
  ArrayAttr owners =
      ::talos::schedule::get<::talos::schedule::Field::EvalSourceOwners>(
          function);
  sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
  if (!owners || !design)
    return homeRegion == TALOS_RT_REGION_ACTIVE ||
                   homeRegion == TALOS_RT_REGION_REACTIVE
               ? homeRegion + 2
               : UINT32_MAX;

  uint32_t semanticRegion = UINT32_MAX;
  for (Attribute attribute : owners) {
    auto owner = dyn_cast<schedule::SourceOwnerAttr>(attribute);
    auto codeUnit = owner ? owner.getCodeUnit() : IntegerAttr{};
    if (!codeUnit || codeUnit.getInt() < 0)
      return UINT32_MAX;
    auto source = proofContext.sourceRegions.find({design, codeUnit.getUInt()});
    uint32_t sourceRegion = source == proofContext.sourceRegions.end()
                                ? UINT32_MAX
                                : source->second;
    if (sourceRegion != TALOS_RT_REGION_ACTIVE &&
        sourceRegion != TALOS_RT_REGION_REACTIVE)
      return UINT32_MAX;
    sourceRegion += 2;
    if (semanticRegion != UINT32_MAX && semanticRegion != sourceRegion)
      return UINT32_MAX;
    semanticRegion = sourceRegion;
  }
  return semanticRegion;
}

static FailureOr<DynamicEvalNBAProof>
proveDynamicEvalNBA(schedule::NativeNBAStageOp stage,
                    const DynamicEvalNBAProofContext &proofContext,
                    const DynamicEvalNBAProofAnalysis &proofAnalysis,
                    bool enclosingExecutesAtMostOnce,
                    const analysis::WriteExecutionBounds &execution) {
  const NativeStaticNBAPlan &staticNBAPlan = proofContext.staticNBAPlan;
  std::optional<uint64_t> site = stage.getSite();
  std::optional<uint64_t> width = stage.getWidth();
  auto root = staticNBAPlan.siteRoots.find(*site);
  Value handle = stage.getHandle();
  // The destination is a dynamic offset of its root, possibly guarded.
  std::optional<NativeHandleGuard> guard = matchNativeHandleGuard(handle);
  bool dynamicRoot =
      matchNativeHandleOffset(guard ? guard->handle : handle).has_value();

  DynamicEvalNBAProof proof;
  sim::SimFuncOp enclosing = stage->getParentOfType<sim::SimFuncOp>();
  proof.commitRegion = enclosing
                           ? getDynamicNBACommitRegion(enclosing, proofContext)
                           : UINT32_MAX;
  if (enclosing)
    if (auto identity = ::talos::schedule::get<
            ::talos::schedule::Field::EvalDirectFragment>(enclosing);
        identity && identity.getInt() >= 0 &&
        static_cast<uint64_t>(identity.getInt()) <
            proofContext.directFragments.size()) {
      const NativeDirectFragment &direct =
          proofContext.directFragments[identity.getUInt()];
      // The periodic entry may be the complete instance coordinator, while
      // this body retains an exact owner for disturbance/fallback ingress.
      // Resolve that exact identity too. The fanout proof below still requires
      // every ingress to be an unmodified periodic clock; being nested in a
      // periodic coordinator alone is not an at-most-once certificate.
      auto record = proofAnalysis.executorRecords.find(direct.wrapper);
      if (record != proofAnalysis.executorRecords.end())
        proof.periodicRecord = record->second;
    }

  if (proof.periodicRecord) {
    const auto &ingress =
        proofAnalysis.periodicIngressProofs.lookup(*proof.periodicRecord);
    proof.exclusivePeriodicIngress = ingress.exclusivePeriodicIngress;
    proof.periodicIngressCount = ingress.periodicIngressCount;
    proof.nonPeriodicIngressCount = ingress.nonPeriodicIngressCount;
    proof.periodicIngressTransitionConflicts =
        ingress.periodicIngressTransitionConflicts;
  }

  unsigned matchingSiteCalls = 0;
  if (site && enclosing) {
    auto origin = staticNBAPlan.siteSemanticOrigins.find(*site);
    uint64_t semanticSite = origin == staticNBAPlan.siteSemanticOrigins.end()
                                ? *site
                                : origin->second;
    matchingSiteCalls = proofAnalysis.semanticSiteCalls.lookup(
        {enclosing.getOperation(), semanticSite});
  }
  proof.siteExecutesAtMostOnce =
      matchingSiteCalls == 1 && enclosingExecutesAtMostOnce &&
      execution.executesAtMostOnce(stage.getOperation());

  auto fixedHandle = constantU64(handle);
  if (!fixedHandle)
    fixedHandle = resolveCFGConstantInteger(handle);
  talos_rt_stable_handle_v1 fixedDestination{};
  bool fixedRoot =
      fixedHandle && root != staticNBAPlan.siteRoots.end() &&
      root->second < staticNBAPlan.roots.size() &&
      talos_rt_stable_handle_decode(*fixedHandle, &fixedDestination) &&
      fixedDestination.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
      fixedDestination.id == staticNBAPlan.roots[root->second].static_state &&
      fixedDestination.offset >= 0 && width &&
      static_cast<uint64_t>(fixedDestination.offset) <=
          staticNBAPlan.roots[root->second].bit_width &&
      *width <= staticNBAPlan.roots[root->second].bit_width -
                    static_cast<uint64_t>(fixedDestination.offset);
  bool commonDynamicRoot =
      site && width && *width != 0 && *width <= 64 &&
      root != staticNBAPlan.siteRoots.end() &&
      root->second < staticNBAPlan.roots.size() &&
      *width <= staticNBAPlan.roots[root->second].bit_width &&
      root->second < staticNBAPlan.generatedOffsets.size() &&
      (fixedRoot || dynamicRoot) &&
      (staticNBAPlan.generatedOffsets[root->second] & 7) == 0 &&
      proof.commitRegion != UINT32_MAX;
  // A payload wider than one ordered-queue record is staged as consecutive
  // records of at most 64 bits (evalNBAChunkSite). The drain performs them in
  // bit order before any process runs, and it publishes each bit's change and
  // edges separately (IEEE 1800-2023 9.4.2), so every bit sees the same single
  // old-to-new transition as one update would give it (4.6(b), 10.4.2).
  bool chunkedPayload =
      site && *site <= evalNBASourceMask && width && *width > 64 &&
      (*width + 63) / 64 <= evalNBAChunkIndexMask &&
      root != staticNBAPlan.siteRoots.end() &&
      root->second < staticNBAPlan.roots.size() &&
      *width <= staticNBAPlan.roots[root->second].bit_width &&
      root->second < staticNBAPlan.generatedOffsets.size() &&
      (fixedRoot || dynamicRoot) &&
      (staticNBAPlan.generatedOffsets[root->second] & 7) == 0 &&
      proof.commitRegion != UINT32_MAX;
  bool directAccumulatorCandidate =
      commonDynamicRoot &&
      root->second < staticNBAPlan.generatedAccumulators.size() &&
      !staticNBAPlan.generatedAccumulators[root->second].empty() &&
      staticNBAPlan.roots[root->second].bit_width <= 64;
  if (root != staticNBAPlan.siteRoots.end()) {
    const auto &sites = proofAnalysis.rootSites.lookup(root->second);
    proof.rootSiteCount = sites.count;
    proof.firstRootSite = sites.first;
    proof.lastRootSite = sites.last;
    proof.semanticRootSiteCount = sites.semanticCount;
    proof.uniqueSemanticRootSite = site && sites.semanticCount == 1;
  }
  // A root accumulator stores only the final value and publishes one
  // old-to-final transition at the NBA barrier. Each staged write merges into
  // it under its bit mask in execution order, so the final value is the one
  // IEEE 1800-2023 4.6(b) and 10.4.2 require. What the accumulator drops is
  // every intermediate update event, for example 0 -> 1 -> 0. A merge-safe
  // root is one whose intermediate values no process can observe, or whose
  // only observers wait for any change and are served by the accumulator's
  // transient mask (9.4.2). For such a root any number of statements and
  // executions may merge; any other root keeps the ordered queue below.
  bool mergeSafe = root != staticNBAPlan.siteRoots.end() &&
                   root->second < staticNBAPlan.mergeSafeRoots.size() &&
                   staticNBAPlan.mergeSafeRoots[root->second];
  bool directAccumulator = directAccumulatorCandidate && mergeSafe;
  // The periodic fast loop owns the design-side NBA handoff only. Reactive
  // owners require the later Re-NBA phase, which remains runtime scheduled.
  // Disjoint site masks do not make separate update events interchangeable:
  // a change or edge expression can span those lanes (LRM 9.4.2). Only a
  // merge-safe root may give each independent site its own final-value
  // latch; otherwise use the ordered queue below.
  bool independentSites =
      proof.uniqueSemanticRootSite ||
      (root != staticNBAPlan.siteRoots.end() &&
       root->second < staticNBAPlan.independentSiteWrites.size() &&
       staticNBAPlan.independentSiteWrites[root->second]);
  bool latchSafe =
      mergeSafe || (root != staticNBAPlan.siteRoots.end() &&
                    root->second < staticNBAPlan.changeWatchedRoots.size() &&
                    staticNBAPlan.changeWatchedRoots[root->second]);
  proof.periodicWideLatch =
      (commonDynamicRoot || chunkedPayload) && latchSafe && independentSites &&
      proof.exclusivePeriodicIngress && proof.siteExecutesAtMostOnce &&
      proof.commitRegion == TALOS_RT_REGION_NBA &&
      staticNBAPlan.roots[root->second].bit_width > 64;
  // IEEE 1800-2023 4.3, 4.6(b), 4.9.4 and 10.4.2: the same merge certificate
  // used by scalar accumulators also permits repeated whole-root captures.
  // With one semantic writer, the last captured value is the final value of
  // every bit; keep that value in fixed slots instead of queueing each update.
  // Wide slots have no transient mask, so change-sequence observers still
  // require the queue. Partial targets cannot replace an earlier whole value.
  // A shared runtime calendar can have queued cold captures to interleave;
  // retain its existing staging paths rather than introducing another owner.
  proof.coalescedWholeRoot =
      chunkedPayload && fixedRoot && fixedDestination.offset == 0 &&
      *width == staticNBAPlan.roots[root->second].bit_width &&
      proof.uniqueSemanticRootSite && mergeSafe &&
      root->second < staticNBAPlan.privateInfluenceRoots.size() &&
      staticNBAPlan.privateInfluenceRoots[root->second] &&
      root->second < staticNBAPlan.changeWatchedRoots.size() &&
      !staticNBAPlan.changeWatchedRoots[root->second] &&
      root->second < proofContext.orderedRootClosed.size() &&
      proofContext.orderedRootClosed[root->second] &&
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(
          stage->getParentOfType<ModuleOp>()) &&
      proof.commitRegion == TALOS_RT_REGION_NBA;
  // The generated queue records every enqueue and drains in execution order,
  // including overlapping sites and repeated executions of the same site.
  // Those cases cannot use a final-value latch, but do not need the runtime
  // NBA scheduler when the root and commit region are otherwise certified.
  proof.canUseOrderedQueue =
      (commonDynamicRoot || chunkedPayload) &&
      root->second < proofContext.orderedRootClosed.size() &&
      proofContext.orderedRootClosed[root->second] &&
      proof.commitRegion == TALOS_RT_REGION_NBA &&
      (!mergeSafe || staticNBAPlan.roots[root->second].bit_width > 64) &&
      !directAccumulator;
  proof.orderedWide = proof.canUseOrderedQueue && !proof.periodicWideLatch &&
                      !proof.coalescedWholeRoot;
  proof.eligible = directAccumulator || proof.periodicWideLatch ||
                   proof.coalescedWholeRoot || proof.orderedWide;
  return proof;
}

// The ordinary queue's storage is stable through a non-suspending eval
// function. Ask for its authority once. Enqueues can change any membership
// word between two captures, so each equal-value check reloads both words.
static void
materializeGenericNBAQueueWindows(ModuleOp module,
                                  const NativeStaticFanoutPlan &fanout,
                                  const llvm::StringSet<> *selectedRawBodies) {
  if (!schedule::has<schedule::Field::ForceGenericNBA>(module) ||
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    return;
  MLIRContext *context = module.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  for (auto function :
       collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
    if (!isGeneratedEvalBody(function, selectedRawBodies) ||
        function.getEntryKind() != sim::EntryKind::Function ||
        function.isExternal())
      continue;
    SmallVector<std::pair<LLVM::CallOp, uint32_t>> queries;
    uint32_t maximum = 0;
    function.walk([&](LLVM::CallOp call) {
      if (!callsNativeRuntime(call,
                              NativeRuntimeEntry::SchedulerGenericNbaPending) ||
          call.getArgOperands().size() != 2)
        return;
      auto root = constantU64(call.getArgOperands()[1]);
      if (!root || *root > UINT32_MAX)
        return;
      queries.emplace_back(call, uint32_t(*root));
      maximum = std::max(maximum, uint32_t(*root));
    });
    if (queries.empty())
      continue;
    // A foreign call, scheduler handoff or runtime-observed publication can
    // change the binding or introduce another writer between captures.
    // Recheck authority at each original query in such a body.
    WalkResult window = function.walk([&](Operation *op) {
      if (isa<LLVM::CallOp, schedule::NativeNBAStageOp,
              schedule::NativeHandleOffsetOp>(op) ||
          isNativeStateHandleAccess(op) || isNativeHandleTransition(op))
        return hasNativeRuntimeEffect(op, native_runtime::QueueStable)
                   ? WalkResult::advance()
                   : WalkResult::interrupt();
      if (auto transition = dyn_cast<schedule::NativeTransitionOp>(op))
        if (fanout.runtimeTransitionStates.contains(
                transition.getStaticState()))
          return WalkResult::interrupt();
      if (isa<CallOpInterface, LLVM::InlineAsmOp>(op) ||
          sim::isSuspensionOp(op))
        return WalkResult::interrupt();
      if (op->getDialect() == function->getDialect() &&
          !isa<sim::SimFuncOp, sim::SimReturnOp, sim::SimRefLoadOp>(op) &&
          !isMemoryEffectFree(op))
        return WalkResult::interrupt();
      return WalkResult::advance();
    });
    if (window.wasInterrupted())
      continue;
    OpBuilder b = OpBuilder::atBlockBegin(&function.getBody().front());
    Location at = function.getLoc();
    Value current = LLVM::LoadOp::create(
        b, at, pointer,
        LLVM::AddressOfOp::create(b, at, pointer, "__talos_current_context"));
    Value words =
        LLVM::CallOp::create(
            b, at, TypeRange{pointer},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerGenericNbaWords),
            ValueRange{current, llvmConstant(b, at, b.getI32Type(), maximum)})
            .getResult();
    Value valid = LLVM::ICmpOp::create(b, at, LLVM::ICmpPredicate::ne, words,
                                       LLVM::ZeroOp::create(b, at, pointer));
    for (auto [call, root] : queries) {
      Location loc = call.getLoc();
      Block *head = call->getBlock();
      Block *join = head->splitBlock(Block::iterator(call));
      Block *read = b.createBlock(head->getParent(), join->getIterator());
      auto result = join->addArgument(b.getI32Type(), loc);
      b.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(
          b, loc, valid, read, ValueRange{}, join,
          ValueRange{llvmConstant(b, loc, b.getI32Type(), 1)});
      b.setInsertionPointToEnd(read);
      Value all = LLVM::LoadOp::create(b, loc, b.getI64Type(), words, 8);
      Value bits = LLVM::LoadOp::create(
          b, loc, b.getI64Type(),
          byteGEP(b, loc, words, uint64_t{1 + root / 64} * 8), 8);
      Value mask =
          llvmConstant(b, loc, b.getI64Type(), uint64_t{1} << (root % 64));
      Value any = arith::OrIOp::create(
          b, loc, all, arith::AndIOp::create(b, loc, bits, mask));
      Value pending =
          arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne, any,
                                llvmConstant(b, loc, b.getI64Type(), 0));
      cf::BranchOp::create(
          b, loc, join,
          ValueRange{arith::ExtUIOp::create(b, loc, b.getI32Type(), pending)});
      call.getResult().replaceAllUsesWith(result);
      call.erase();
    }
  }
}

/// The `bits`-bit integer at `address`, a slice of the bytes of a wider value
/// in memory, zero-extended to i64. A load of an integer type that is not a
/// whole number of bytes reads an undefined value unless a store of that type
/// wrote the memory (LLVM LangRef, load), which a slice's bytes never are: the
/// slice loads its whole bytes and truncates them.
Value loadByteSlice(OpBuilder &builder, Location location, Value address,
                    unsigned bits) {
  unsigned loadBits = llvm::alignTo(bits, 8);
  Value value = LLVM::LoadOp::create(
      builder, location, builder.getIntegerType(loadBits), address, 1);
  if (loadBits != bits)
    value = LLVM::TruncOp::create(builder, location,
                                  builder.getIntegerType(bits), value);
  return bits == 64 ? value
                    : LLVM::ZExtOp::create(builder, location,
                                           builder.getI64Type(), value)
                          .getResult();
}

// Wide port/storage copies publish a handle-addressed transition during state
// lowering. On a clean, fully owned generated route, publish its machine-word
// slices through the same exact fanout logic as narrow stores. All state bytes
// have already been written; no actor executes between these publications.
static void normalizeGeneratedWideTransitions(
    ModuleOp module, const llvm::DataLayout &dataLayout,
    const NativeStateLayout &layout, const NativeStaticFanoutPlan &fanout,
    ArrayRef<NativeDirectFragment> directFragments,
    const llvm::StringSet<> *selectedRawBodies,
    DenseMap<Operation *, Operation *> &wholePublications) {
  llvm::StringSet<> ownedBodies;
  if (schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    for (const auto &direct : directFragments)
      if (!direct.instanceCoordinator && !direct.runtimeCheckpoint) {
        ownedBodies.insert(direct.body);
        if (!direct.twoStateBody.empty())
          ownedBodies.insert(direct.twoStateBody);
      }
  NativeStateLayout clean = makeCleanEvalStateLayout(layout);
  SmallVector<Operation *> transitions;
  for (auto function :
       collectGeneratedEvalCallClosure(module, selectedRawBodies))
    function.walk([&](Operation *op) {
      if (isNativeHandleTransition(op))
        transitions.push_back(op);
    });
  auto normalize = [&](auto wide) {
    uint64_t width = wide.getWidth();
    if (width <= 64 || width > UINT_MAX)
      return;
    auto range = resolveDirectStaticStateRange(wide.getHandle(), width, &clean);
    if (!range)
      return;
    bool whole = fanout.runtimeTransitionStates.contains(range->staticID);
    if (whole && !ownedBodies.contains(
                     wide->template getParentOfType<sim::SimFuncOp>()
                         .getSymName()))
      return;
    OpBuilder builder(wide);
    Location location = wide.getLoc();
    auto i64 = builder.getI64Type();
    Value planes[] = {wide.getOldValue(), wide.getOldUnknown(),
                      wide.getNewValue(), wide.getNewUnknown()};
    // A plane wider than 4096 bits is read word by word through a temporary.
    // LLVM legalizes integers that wide slowly; finalization splits closed
    // bitwise components of them into words (lowerWideNativeBitwiseIntegers),
    // and a shift would leave the plane's component whole.
    SmallVector<Value, 4> temporaries;
    if (width > 4096)
      for (Value &plane : planes)
        if (plane && isa<IntegerType>(plane.getType())) {
          Value storage = beginTemporary(builder, location, plane.getType(), 1);
          LLVM::StoreOp::create(builder, location, plane, storage, 1);
          temporaries.push_back(storage);
          plane = storage;
        }
    for (uint64_t low = 0; low < width; low += 64) {
      unsigned bits = std::min<uint64_t>(64, width - low);
      uint64_t byteOffset = dataLayout.isLittleEndian()
                                ? low / 8
                                : (width + 7) / 8 - low / 8 - (bits + 7) / 8;
      // The word of a plane value is a shift; that of a snapshot (bytes the
      // runtime, a copy or a store of the whole plane wrote), a load.
      auto word = [&](Value plane) -> Value {
        // A missing unknown plane has no X/Z bits.
        if (!plane)
          return llvmConstant(builder, location, i64, 0);
        if (isa<IntegerType>(plane.getType())) {
          if (low)
            plane = LLVM::LShrOp::create(
                builder, location, plane,
                llvmConstant(builder, location, plane.getType(), low));
          return LLVM::TruncOp::create(builder, location, i64, plane);
        }
        return loadByteSlice(builder, location,
                             byteGEP(builder, location, plane, byteOffset),
                             bits);
      };
      Value offset =
          llvmConstant(builder, location, i64, range->localOffset + low);
      SmallVector<Value, 4> words = llvm::map_to_vector(planes, word);
      auto transition = schedule::NativeTransitionOp::create(
          builder, location, wide.getRuntimeContext(), offset, words[0],
          words[1], words[2], words[3],
          builder.getI64IntegerAttr(range->staticID),
          builder.getI64IntegerAttr(bits), wide.getSourceOwnerAttr());
      if (whole)
        wholePublications.try_emplace(transition, wide);
      if (wide.getNbaEquivalent())
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalNbaEquivalentStore>(
            transition, builder.getUnitAttr());
    }
    for (Value storage : temporaries)
      endTemporary(builder, location, storage);
    if (!whole)
      wide.erase();
  };
  for (Operation *transition : transitions)
    llvm::TypeSwitch<Operation *>(transition)
        .Case<schedule::NativeHandleTransitionOp,
              schedule::NativeHandleTransitionBytesOp>(normalize);
}

LogicalResult NativeEvalPlanBuilder::selectGeneratedEvalBodies() {
  if (actorCount == 0 || executableNodes.empty())
    return module.emitError("AOT schedule has no executable actor nodes"),
           failure();
  pointer = LLVM::LLVMPointerType::get(context);
  i32 = builder.getI32Type();
  i64 = builder.getI64Type();
  for (const NativeDirectFragment &direct : directFragments) {
    if (!direct.body.empty())
      selectedEvalBodies.insert(direct.body);
    if (!direct.twoStateBody.empty())
      selectedEvalBodies.insert(direct.twoStateBody);
  }
  {
    SymbolTableCollection symbols;
    SmallVector<sim::SimFuncOp> pending;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (isGeneratedEvalBody(function, &selectedEvalBodies))
            pending.push_back(function);
        });
    llvm::SmallPtrSet<Operation *, 16> visited;
    auto select = [&](sim::SimDesignOp design, StringRef name) {
      auto function = symbols.lookupSymbolIn<sim::SimFuncOp>(
          design, StringAttr::get(context, name));
      if (function && selectedEvalBodies.insert(name).second)
        pending.push_back(function);
    };
    ArrayAttr probeRoutes =
        ::talos::schedule::get<::talos::schedule::Field::EvalPathProbeRoutes>(
            module);
    while (!pending.empty()) {
      sim::SimFuncOp function = pending.pop_back_val();
      if (!visited.insert(function.getOperation()).second)
        continue;
      sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
      function.walk(
          [&](sim::SimCallOp call) { select(design, call.getCallee()); });
      if (probeRoutes)
        for (Attribute attribute : probeRoutes) {
          auto route = cast<schedule::PathProbeRouteAttr>(attribute);
          if (route.getTwoState().getValue() != function.getSymName())
            continue;
          select(design, route.getProbe().getValue());
          select(design, route.getCheckpointProbe().getValue());
        }
    }
  }
  selectedRawBodies = &selectedEvalBodies;

  // Route shells and runtime checkpoint wrappers can both reference this
  // tuple, including across a conservative late Eval handoff.
  if (failed(materializeEvalCheckpointHandoffGlobals(module)))
    return failure();

  resolved = &resolvedPlan;
  return success();
}

FailureOr<bool> NativeEvalPlanBuilder::normalizeClockKernelEvalBodies() {
  // All input executors exist before plan materialization. Only their bodies
  // and attributes change below; newly emitted plan helpers are not executors.
  // Keep this snapshot in the builder rather than retaining a table across IR
  // phases.
  executorSymbols.emplace(module);
  SmallVector<GeneratedTransitionRange> generatedTransitionRanges;
  if (!resolved->clockKernels.empty()) {
    // Normalize before the ingress/NBA proof so wide clock disturbances are
    // visible to the same range analysis as ordinary narrow publications.
    materializeGenericNBAQueueWindows(module, staticFanoutPlan,
                                      selectedRawBodies);
    normalizeGeneratedWideTransitions(module, dataLayout, stateLayout,
                                      staticFanoutPlan, directFragments,
                                      selectedRawBodies, wholePublications);
    FailureOr<SmallVector<GeneratedTransitionRange>> transitionRanges =
        collectGeneratedTransitionRanges(module, directFragments, stateLayout,
                                         selectedRawBodies);
    if (failed(transitionRanges))
      return failure();
    generatedTransitionRanges = std::move(*transitionRanges);
    // An ordinary helper has no single logical-process identity. Most of its
    // fixed transitions can still publish directly into generated ingress,
    // but an active-self-suppressed route needs the runtime's exact current
    // actor check. Reject only that overlap; all other helper transitions are
    // rewritten with the rest of the generated call closure below.
    bool unownedTransitionNeedsActiveSelfCheck =
        llvm::any_of(generatedTransitionRanges, [&](const auto &range) {
          auto [state, low, width, sourceIndex] = range;
          if (sourceIndex != UINT_MAX)
            return false;
          uint64_t end = low + width;
          return llvm::any_of(resolved->fanoutEntries, [&, &state = state,
                                                        &low = low](
                                                           const auto &entry) {
            return entry.static_state == state && entry.low_bit < end &&
                   low < entry.low_bit + entry.bit_width &&
                   (entry.reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) != 0;
          });
        });
    if (unownedTransitionNeedsActiveSelfCheck) {
      if (native::has<native::DebugTiming>(module))
        llvm::errs() << "eval LLVM rejection: unowned active-self transition\n";
      return false;
    }
    SmallVector<sim::SimFuncOp> evalClosure =
        collectGeneratedEvalCallClosure(module, selectedRawBodies);
    // The generated queue can order every execution of its own sites, but it
    // cannot interleave a runtime-owned NBA to the same overlapping root.
    // Original coroutine bodies and generated clones share semantic origins;
    // require each origin on an ordered root to have a generated owner.
    SmallVector<llvm::SmallDenseSet<uint64_t, 4>> generatedOrigins(
        staticNBAPlan.roots.size());
    auto semanticOrigin = [&](uint64_t site) {
      auto origin = staticNBAPlan.siteSemanticOrigins.find(site);
      return origin == staticNBAPlan.siteSemanticOrigins.end() ? site
                                                               : origin->second;
    };
    for (sim::SimFuncOp function : evalClosure) {
      if (!::talos::schedule::has<::talos::schedule::Field::EvalDirectFragment>(
              function))
        continue;
      function.walk([&](schedule::NativeNBAStageOp stage) {
        auto root = staticNBAPlan.siteRoots.find(stage.getSite());
        if (root != staticNBAPlan.siteRoots.end() &&
            root->second < generatedOrigins.size())
          generatedOrigins[root->second].insert(
              semanticOrigin(stage.getSite()));
      });
    }
    // A startup origin commits through the runtime barrier before the
    // coordinator's queue, in execution order, unless the shared calendar
    // queues it (LRM 4.6(b), 10.4.2; NativeStaticNBAPlan::startupOrigins).
    bool sharedCalendar =
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
    SmallVector<uint8_t> orderedRootClosed(staticNBAPlan.roots.size(), 1);
    for (const talos_rt_static_nba_site &site : staticNBAPlan.sites)
      if (site.root >= orderedRootClosed.size() ||
          (!generatedOrigins[site.root].contains(semanticOrigin(site.site)) &&
           (sharedCalendar || !staticNBAPlan.startupOrigins.contains(
                                  semanticOrigin(site.site))))) {
        if (site.root < orderedRootClosed.size())
          orderedRootClosed[site.root] = 0;
      }
    // The shared queue also captures the original runtime implementations,
    // including initializers and VPI fallback (LRM 4.6(b), 10.4.2, 38.34).
    for (uint32_t root = 0; root != orderedRootClosed.size(); ++root)
      if (root < staticNBAPlan.runtimeQueueRoots.size() &&
          staticNBAPlan.runtimeQueueRoots[root])
        orderedRootClosed[root] = 1;
    DenseMap<std::pair<Operation *, uint64_t>, uint32_t> sourceRegions;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          auto design = function->getParentOfType<sim::SimDesignOp>();
          if (design && function.getCodeUnitIdAttr())
            sourceRegions.try_emplace(
                {design, function.getCodeUnitIdAttr().getUInt()},
                getRuntimeEventRegion(function.getHomeRegion()));
        });
    DynamicEvalNBAProofContext proofContext{
        stateLayout,
        staticNBAPlan,
        resolved->fanoutEntries,
        directFragments,
        resolved->mergedExecutors,
        resolved->periodicEntryRecords,
        resolved->periodicOwnerBits,
        periodicClocks,
        vpi.requiresPublicationGuards() && !vpi.allowsWrite()
            ? ArrayRef<NativePeriodicAlias>{}
            : periodicAliases,
        generatedTransitionRanges,
        computeGraph,
        orderedRootClosed,
        sourceRegions};
    const DynamicEvalNBAProofAnalysis proofAnalysis(proofContext, evalClosure);
    llvm::SmallPtrSet<Operation *, 16> evalClosureSet;
    for (sim::SimFuncOp function : evalClosure)
      evalClosureSet.insert(function.getOperation());
    DenseMap<Operation *, SmallVector<Operation *, 2>> incomingEvalCalls;
    SymbolTableCollection callSymbols;
    for (sim::SimFuncOp caller : evalClosure) {
      sim::SimDesignOp design = caller->getParentOfType<sim::SimDesignOp>();
      if (!design)
        continue;
      caller.walk([&](Operation *operation) {
        StringRef calleeName;
        if (auto call = dyn_cast<sim::SimCallOp>(operation))
          calleeName = call.getCallee();
        else if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
          if (!call.getCallee())
            return;
          calleeName = *call.getCallee();
        } else {
          return;
        }
        sim::SimFuncOp callee = callSymbols.lookupSymbolIn<sim::SimFuncOp>(
            design, StringAttr::get(context, calleeName));
        if (callee && evalClosureSet.contains(callee.getOperation()))
          incomingEvalCalls[callee.getOperation()].push_back(operation);
      });
    }
    DenseMap<Operation *, std::unique_ptr<analysis::WriteExecutionBounds>>
        executionBounds;
    auto solveBounds = [&](sim::SimFuncOp function,
                           SymbolTableCollection &symbols) {
      auto design = function->getParentOfType<sim::SimDesignOp>();
      SmallVector<Operation *> calls;
      function.walk([&](Operation *op) {
        if (isa<schedule::NativeNBAStageOp>(op)) {
          calls.push_back(op);
          return;
        }
        StringRef calleeName;
        if (auto call = dyn_cast<sim::SimCallOp>(op))
          calleeName = call.getCallee();
        else if (auto call = dyn_cast<LLVM::CallOp>(op)) {
          if (!call.getCallee())
            return;
          calleeName = *call.getCallee();
        } else
          return;
        auto callee = design
                          ? symbols.lookupSymbolIn<sim::SimFuncOp>(
                                design, StringAttr::get(context, calleeName))
                          : sim::SimFuncOp{};
        if (callee && evalClosureSet.contains(callee))
          calls.push_back(op);
      });
      // The call closure below checks re-entry and multiplicity. This local
      // lattice counts the explicit call instructions after conversion.
      return std::make_unique<analysis::WriteExecutionBounds>(function, calls,
                                                              false);
    };
    auto boundsFor =
        [&](sim::SimFuncOp function) -> analysis::WriteExecutionBounds & {
      auto &bounds = executionBounds[function.getOperation()];
      if (!bounds)
        bounds = solveBounds(function, callSymbols);
      return *bounds;
    };
    // The proofs below ask for the bounds of every direct body with a dynamic
    // NBA. A worker's constant propagation folds only within its own function.
    if (analysis::walksConcurrently(module, evalClosure.size())) {
      std::vector<std::unique_ptr<analysis::WriteExecutionBounds>> solved(
          evalClosure.size());
      LockedSymbolTableCollection symbols(callSymbols);
      analysis::parallelForChunked(context, evalClosure.size(), [&](size_t i) {
        sim::SimFuncOp function = evalClosure[i];
        if (!::talos::schedule::has<
                ::talos::schedule::Field::EvalDirectFragment>(function))
          return;
        bool hasDynamicNBA = function
                                 .walk([](schedule::NativeNBAStageOp) {
                                   return WalkResult::interrupt();
                                 })
                                 .wasInterrupted();
        if (hasDynamicNBA)
          solved[i] = solveBounds(function, symbols);
      });
      for (auto [function, bounds] : llvm::zip_equal(evalClosure, solved))
        if (bounds)
          executionBounds[function.getOperation()] = std::move(bounds);
    }
    DenseMap<Operation *, bool> closureOnceMemo;
    llvm::SmallPtrSet<Operation *, 16> closureOnceVisiting;
    std::function<bool(sim::SimFuncOp)> closureExecutesAtMostOnce =
        [&](sim::SimFuncOp function) {
          auto memo = closureOnceMemo.find(function.getOperation());
          if (memo != closureOnceMemo.end())
            return memo->second;
          if (!closureOnceVisiting.insert(function.getOperation()).second)
            return false;
          ArrayRef<Operation *> incoming =
              incomingEvalCalls[function.getOperation()];
          bool once = incoming.empty();
          if (incoming.size() == 1) {
            Operation *call = incoming.front();
            sim::SimFuncOp caller = call->getParentOfType<sim::SimFuncOp>();
            once = caller && boundsFor(caller).executesAtMostOnce(call) &&
                   closureExecutesAtMostOnce(caller);
          }
          closureOnceVisiting.erase(function.getOperation());
          closureOnceMemo[function.getOperation()] = once;
          return once;
        };
    LogicalResult valid = success();
    bool needsRuntimeFallback = false;
    // A shared four-state barrier may already need the sparse ordered FIFO.
    // Count the additional per-site lanes a separate unrolled commit would
    // have to visit. A four-field slot needs an address and access for each
    // field at staging and at commit, in addition to its two-plane update.
    const bool sharedFourState =
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
        !native::has<native::TwoState>(module);
    llvm::DenseSet<uint64_t> fixedSites;
    uint64_t fixedLanes = 0;
    bool needsOrderedWide = false;
    for (sim::SimFuncOp function : evalClosure) {
      if (failed(valid))
        break;
      bool directBody =
          ::talos::schedule::has<::talos::schedule::Field::EvalDirectFragment>(
              function);
      function.walk([&](schedule::NativeNBAStageOp stage) {
        if (failed(valid))
          return;
        if (!directBody) {
          // Shared helpers may execute through multiple call sites or the
          // ordinary coroutine fallback. Keep their ordered NBA staging in
          // the runtime scheduler until an interprocedural path/count proof
          // and a private Eval clone both exist.
          needsRuntimeFallback = true;
          if (native::has<native::DebugTiming>(module))
            llvm::errs() << "eval LLVM rejection: NBA helper "
                         << function.getSymName() << '\n';
          return;
        }
        FailureOr<DynamicEvalNBAProof> proof = proveDynamicEvalNBA(
            stage, proofContext, proofAnalysis,
            closureExecutesAtMostOnce(function), boundsFor(function));
        if (failed(proof)) {
          valid = failure();
          return;
        }
        if (!proof->eligible) {
          stage.emitRemark("dynamic NBA is ineligible for generated eval")
              << " (commit-region=" << proof->commitRegion
              << ", periodic-entry=" << static_cast<bool>(proof->periodicRecord)
              << ", exclusive-periodic-ingress="
              << proof->exclusivePeriodicIngress
              << ", periodic-ingress-count=" << proof->periodicIngressCount
              << ", non-periodic-ingress-count="
              << proof->nonPeriodicIngressCount
              << ", periodic-ingress-transition-conflicts="
              << proof->periodicIngressTransitionConflicts
              << ", unique-semantic-root-site=" << proof->uniqueSemanticRootSite
              << ", site-once=" << proof->siteExecutesAtMostOnce << ")";
          if (native::has<native::DebugTiming>(module)) {
            auto root = staticNBAPlan.siteRoots.find(stage.getSite());
            llvm::errs() << "eval LLVM rejection: NBA function="
                         << function.getSymName() << " site=" << stage.getSite()
                         << " root="
                         << (root == staticNBAPlan.siteRoots.end()
                                 ? UINT32_MAX
                                 : root->second)
                         << " periodic=" << bool(proof->periodicRecord)
                         << " exclusive=" << proof->exclusivePeriodicIngress
                         << " once=" << proof->siteExecutesAtMostOnce << "\n";
          }
        }
        needsRuntimeFallback |= !proof->eligible;
        needsOrderedWide |= proof->orderedWide;
        if (sharedFourState && proof->periodicWideLatch &&
            proof->canUseOrderedQueue &&
            fixedSites.insert(stage.getSite()).second)
          fixedLanes += llvm::divideCeil(stage.getWidth(), 64);
        dynamicNBAProofs.try_emplace(stage.getOperation(), std::move(*proof));
      });
    }
    if (failed(valid))
      return failure();
    if (needsRuntimeFallback)
      return false;
    constexpr unsigned fourStateSlotCost = 32;
    if (needsOrderedWide && sharedFourState &&
        fixedLanes >
            schedule::getMaxInlineOperations(module) / fourStateSlotCost) {
      unsigned selected = 0;
      for (auto &entry : dynamicNBAProofs) {
        auto &proof = entry.second;
        if (proof.periodicWideLatch && proof.canUseOrderedQueue) {
          // Same target and RHS sampling. The queue is closed over every
          // writer and retains execution order, including intermediate X/Z
          // transitions (IEEE 1800-2023 4.6(b), 4.9.4, 10.4.2).
          proof.periodicWideLatch = false;
          proof.orderedWide = true;
          ++selected;
        }
      }
      if (selected && native::has<native::DebugTiming>(module))
        llvm::errs() << "talos four-state NBA slots: ordered-sites=" << selected
                     << " candidate-lanes=" << fixedLanes << '\n';
    }
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalGenerated>(
      module, UnitAttr::get(module.getContext()));
  return true;
}

} // namespace talos::detail
