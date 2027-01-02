//===- NativeNBAPlanning.cpp - Plan native static NBA updates -------===//

#include "../SimulationToLLVMCoroutine/SimulationNBALowering.h"
#include "../SimulationToLLVMCoroutine/SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "talos/Analysis/GraphAlgorithms.h"
#include "talos/Analysis/NBAConditionAnalysis.h"
#include "talos/Analysis/NBAInfluenceAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Analysis/StaticSpecializationAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/LoopLikeInterface.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/Twine.h"

#include <limits>

using namespace mlir;

#include "NativeNBAUtils.h"
namespace talos::detail {
/// Return true when `enqueue` cannot execute more than once between two NBA
/// barriers. Its statement must occur once in this call closure, sit
/// in a function no call can re-enter. Dense dataflow proves the execution
/// bound through loops and branches, resetting only on a positive delay.
static bool nbaEnqueueExecutesAtMostOnce(
    sim::SimNBAEnqueueOp enqueue, const NativeStaticNBAPlan &plan,
    const llvm::DenseMap<uint64_t, unsigned> &closureSiteOps,
    const llvm::SmallPtrSetImpl<Operation *> &callees,
    const analysis::StorageWriteAnalysis &writes) {
  schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
  if (!site)
    return false;
  auto origin = plan.siteSemanticOrigins.find(site.getId());
  uint64_t semanticSite =
      origin == plan.siteSemanticOrigins.end() ? site.getId() : origin->second;
  // Count only within this activation's call closure. Two-state, four-state
  // and Eval clones of one body are alternative implementations of the same
  // statement, not additional executions, so a module-wide count would reject
  // every cloned actor.
  if (closureSiteOps.lookup(semanticSite) != 1)
    return false;
  sim::SimFuncOp function = enqueue->getParentOfType<sim::SimFuncOp>();
  if (!function || callees.contains(function.getOperation()))
    return false;
  return writes.executesAtMostOnce(enqueue);
}

FailureOr<NativeStaticNBAPlan> buildNativeStaticNBAPlan(
    ModuleOp module, const NativeStateLayout &stateLayout,
    ArrayRef<schedule::ComputeNBACommitAttr> orderedCommits, bool enabled) {
  NativeStaticNBAPlan plan;
  if (!enabled)
    return plan;
  llvm::DenseSet<int64_t> clockingDriveSites =
      analysis::collectClockingDriveSites(module);
  for (schedule::ComputeNBACommitAttr commit : orderedCommits) {
    schedule::ComputeEffectAttr effect = commit.getEffect();
    // A commit with no single root stays on the generic frontier when every
    // site is a clocking-block drive, which updates in the Re-NBA region (IEEE
    // 1800-2023 14.16). Static specialization plans no root beside any other
    // such commit, which could write a planned root out of order (4.6(b),
    // 10.4.2).
    if (analysis::isUnrootedNBACommit(commit, clockingDriveSites))
      return module.emitError(
                 "static NBA commit does not identify one fixed storage root"),
             failure();
    if (effect.getResource() != schedule::ComputeResourceKind::Storage ||
        effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
      continue;
    // A dynamic or deferred commit of one root was never specialized for that
    // root and writes no other: it stays on the generic frontier, as an
    // unplanned root does below.
    if (effect.getDynamic() || effect.getDeferred())
      continue;
    auto handle = stateLayout.storage.find(effect.getDescriptor());
    if (handle == stateLayout.storage.end())
      return module.emitError(
                 "static NBA commit references an unknown storage descriptor"),
             failure();
    talos_rt_stable_handle_v1 decoded{};
    if (!talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset != 0)
      return module.emitError(
                 "static NBA commit has an invalid native state root"),
             failure();
    const auto *bound = stateLayout.findBound(decoded.id);
    if (!bound)
      return module.emitError(
                 "static NBA commit root is absent from native state layout"),
             failure();
    if (!stateLayout.nbaHandles.contains(decoded.id) ||
        !commit.getFrontierSites().empty())
      continue;
    uint32_t root = static_cast<uint32_t>(plan.roots.size());
    plan.roots.push_back({commit.getId(), decoded.id,
                          static_cast<uint64_t>(bound->width), nullptr, nullptr,
                          0});
    plan.rootDescriptors.push_back(effect.getDescriptor());
    plan.generatedAccumulators.emplace_back();
    plan.generatedOffsets.push_back(bound->offset);
    plan.generatedCommitRegions.push_back(UINT32_MAX);
    plan.generatedCompactStages.push_back(false);
    plan.generatedFullRootStages.push_back(false);
    plan.generatedFixedWriteMasks.push_back(0);
    if (bound->width <= TALOS_RT_GENERATED_NBA_MAX_BITS)
      plan.generatedAccumulators.back() =
          ("__talos_aot_nba_accumulator_" + Twine(root)).str();
    auto appendSites = [&](DenseI64ArrayAttr ids, uint32_t storage) {
      for (int64_t id : ids.asArrayRef()) {
        if (id < 0)
          return failure();
        plan.sites.push_back({static_cast<uint64_t>(id), root, storage});
      }
      return success();
    };
    if (failed(
            appendSites(commit.getSlots(), TALOS_RT_STATIC_NBA_FIXED_SLOT)) ||
        failed(appendSites(commit.getAccumulatorSites(),
                           TALOS_RT_STATIC_NBA_ROOT_ACCUMULATOR)))
      return module.emitError("static NBA site identity is negative"),
             failure();
  }
  llvm::sort(plan.sites, [](const auto &left, const auto &right) {
    return left.site < right.site;
  });
  if (std::adjacent_find(plan.sites.begin(), plan.sites.end(),
                         [](const auto &left, const auto &right) {
                           return left.site == right.site;
                         }) != plan.sites.end())
    return module.emitError("static NBA site identity is duplicated"),
           failure();
  for (const talos_rt_static_nba_site &site : plan.sites)
    plan.siteRoots.try_emplace(site.site, site.root);
  llvm::DenseSet<uint64_t> steadySites;
  module.walk([&](sim::SimNBAEnqueueOp enqueue) {
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    if (!site)
      return;
    (::talos::schedule::has<::talos::schedule::Field::PreArmingNba>(enqueue)
         ? plan.preArmingSites
         : steadySites)
        .insert(site.getId());
    auto origin =
        ::talos::schedule::get<::talos::schedule::Field::EvalOriginNbaSite>(
            enqueue);
    plan.siteSemanticOrigins.try_emplace(
        site.getId(), origin ? origin.getValue().getZExtValue() : site.getId());
    if (auto width = nativeStateWidth(enqueue.getValue().getType()))
      plan.siteWidths.try_emplace(site.getId(), *width);
  });
  for (uint64_t site : steadySites)
    plan.preArmingSites.erase(site);

  sim::SimDesignOp design;
  sim::forEachDesignOp(module, [&](sim::SimDesignOp candidate) {
    design = candidate;
    return WalkResult::interrupt();
  });
  plan.recordSourceRegions(design);
  analysis::HandleDataflowAnalysis handleAnalysis(design);
  DenseMap<Operation *, std::unique_ptr<analysis::StorageWriteAnalysis>> writes;
  auto writesFor =
      [&](sim::SimFuncOp function) -> analysis::StorageWriteAnalysis & {
    auto &entry = writes[function.getOperation()];
    if (!entry)
      entry = std::make_unique<analysis::StorageWriteAnalysis>(function,
                                                               handleAnalysis);
    return *entry;
  };
  struct Lane {
    uint64_t stride;
    uint64_t low;
    uint64_t width;
  };
  SmallVector<DenseMap<uint64_t, Lane>> lanes(plan.roots.size());
  DenseMap<uint64_t, SmallVector<sim::SimNBAEnqueueOp>> originEnqueues;
  SmallVector<bool> conflictingLanes(plan.roots.size(), false);
  SmallVector<sim::SimNBAEnqueueOp> enqueues =
      analysis::collectInWalkOrder<sim::SimNBAEnqueueOp>(module);
  auto recordEnqueueLane = [&](sim::SimNBAEnqueueOp enqueue) {
    auto function = enqueue->getParentOfType<sim::SimFuncOp>();
    if (!function ||
        !::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
            function))
      return;
    auto site = schedule::getNBASite(enqueue);
    auto mapped =
        site ? plan.siteRoots.find(site.getId()) : plan.siteRoots.end();
    if (mapped == plan.siteRoots.end())
      return;
    uint32_t rootIndex = mapped->second;
    const auto &root = plan.roots[rootIndex];
    if (root.bit_width <= 64)
      return;
    auto reject = [&] { conflictingLanes[rootIndex] = true; };
    if (enqueue.getDelay() || site.getTiming())
      return reject();
    Value reference = enqueue.getDestination();
    auto width = nativeStateWidth(enqueue.getValue().getType());
    uint64_t origin = plan.siteSemanticOrigins.lookup(site.getId());
    originEnqueues[origin].push_back(enqueue);
    auto recordLane = [&](Lane lane) {
      auto [previous, inserted] = lanes[rootIndex].try_emplace(origin, lane);
      if (!inserted && (previous->second.stride != lane.stride ||
                        previous->second.low != lane.low ||
                        previous->second.width != lane.width))
        reject();
    };
    auto target = writesFor(function).lookup(reference);
    auto handle = target.hasRoot() ? stateLayout.storage.find(target.descriptor)
                                   : stateLayout.storage.end();
    talos_rt_stable_handle_v1 decoded{};
    if (!target.hasLane() || target.clipped || !width || !*width ||
        *width > 64 || *width != target.width ||
        handle == stateLayout.storage.end() ||
        !talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
        decoded.id != root.static_state || decoded.offset != 0 ||
        target.rootWidth != root.bit_width)
      return reject();
    uint64_t stride = target.dynamic ? target.stride : target.rootWidth;
    if (!stride || target.low > stride || target.width > stride - target.low)
      return reject();
    recordLane({stride, target.low, target.width});
  };
  for (sim::SimNBAEnqueueOp enqueue : enqueues)
    recordEnqueueLane(enqueue);
  // Overlapping slots are also independent if their statements cannot both
  // execute. Require one occurrence of each origin in the same outlined
  // activation and no CFG path in either direction. Helpers, separate owners,
  // compiler copies, nested regions and repeated sites remain conservative.
  // The later periodic-ingress and at-most-once proofs still apply: this only
  // proves mutual exclusion within one activation (LRM 4.6 and 10.4.2).
  auto mutuallyExclusive = [&](uint64_t left, uint64_t right) {
    ArrayRef<sim::SimNBAEnqueueOp> a = originEnqueues[left];
    ArrayRef<sim::SimNBAEnqueueOp> b = originEnqueues[right];
    if (a.size() != 1 || b.size() != 1)
      return false;
    auto function = a.front()->getParentOfType<sim::SimFuncOp>();
    if (!function || function != b.front()->getParentOfType<sim::SimFuncOp>())
      return false;
    return writesFor(function).mutuallyExclusive(a.front(), b.front());
  };
  plan.independentSiteWrites.assign(plan.roots.size(), false);
  for (uint32_t root = 0; root != plan.roots.size(); ++root) {
    if (conflictingLanes[root] || lanes[root].size() < 2)
      continue;
    bool complete = llvm::all_of(plan.sites, [&](const auto &site) {
      return site.root != root ||
             lanes[root].contains(plan.siteSemanticOrigins.lookup(site.site));
    });
    if (!complete)
      continue;
    bool disjoint = true;
    for (const auto &left : lanes[root])
      for (const auto &right : lanes[root]) {
        if (left.first >= right.first)
          continue;
        const Lane &a = left.second;
        const Lane &b = right.second;
        disjoint &= (a.stride == b.stride &&
                     (a.low + a.width <= b.low || b.low + b.width <= a.low)) ||
                    mutuallyExclusive(left.first, right.first);
      }
    plan.independentSiteWrites[root] = disjoint;
  }

  // Prove which roots the barrier may merge to one last write per bit. This
  // is a property of the root's own sites, so it holds no matter which tier or
  // body later owns them.
  llvm::SmallVector<llvm::SmallDenseSet<uint64_t, 4>> originsByRoot(
      plan.roots.size());
  for (const talos_rt_static_nba_site &entry : plan.sites) {
    auto root = plan.siteRoots.find(entry.site);
    if (root == plan.siteRoots.end() || root->second >= plan.roots.size())
      continue;
    auto origin = plan.siteSemanticOrigins.find(entry.site);
    originsByRoot[root->second].insert(
        origin == plan.siteSemanticOrigins.end() ? entry.site : origin->second);
  }
  // The call closure is read-only. Inventory each function's sites and
  // callees concurrently through one prebuilt table per design, then record
  // them in walk order.
  llvm::SmallPtrSet<Operation *, 8> callees;
  struct FunctionSites {
    SmallVector<sim::SimFuncOp> callees;
    llvm::DenseMap<uint64_t, unsigned> sites;
    // A call this call closure cannot follow: DPI imports, class methods, or
    // an unresolved callee.
    bool foreignCalls = false;
  };
  llvm::DenseMap<Operation *, FunctionSites> functionSites;
  SmallVector<sim::SimFuncOp> siteFunctions =
      analysis::collectInWalkOrder<sim::SimFuncOp>(module);
  llvm::DenseMap<Operation *, std::unique_ptr<SymbolTable>> designSymbols;
  for (sim::SimFuncOp function : siteFunctions)
    if (auto design = function->getParentOfType<sim::SimDesignOp>();
        design && !designSymbols.count(design))
      designSymbols.try_emplace(design, std::make_unique<SymbolTable>(design));
  SmallVector<FunctionSites> siteFacts(siteFunctions.size());
  analysis::parallelForChunked(
      module.getContext(), siteFunctions.size(), [&](size_t index) {
        sim::SimFuncOp function = siteFunctions[index];
        FunctionSites &facts = siteFacts[index];
        auto design = function->getParentOfType<sim::SimDesignOp>();
        const SymbolTable *symbols =
            design ? designSymbols.find(design)->second.get() : nullptr;
        function.walk([&](Operation *operation) {
          if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation))
            if (schedule::NBASiteAttr site = schedule::getNBASite(enqueue)) {
              auto origin = plan.siteSemanticOrigins.find(site.getId());
              ++facts.sites[origin == plan.siteSemanticOrigins.end()
                                ? site.getId()
                                : origin->second];
            }
          if (auto call = dyn_cast<sim::SimCallOp>(operation)) {
            auto callee = symbols ? symbols->lookup<sim::SimFuncOp>(
                                        call.getCalleeAttr().getAttr())
                                  : sim::SimFuncOp();
            if (callee)
              facts.callees.push_back(callee);
            else
              facts.foreignCalls = true;
          }
          if (analysis::mayRunForeignDesignCode(operation) ||
              isa<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp>(
                  operation))
            facts.foreignCalls = true;
        });
      });
  for (auto [function, facts] : llvm::zip_equal(siteFunctions, siteFacts)) {
    for (sim::SimFuncOp callee : facts.callees)
      callees.insert(callee.getOperation());
    functionSites[function.getOperation()] = std::move(facts);
  }
  llvm::DenseMap<Operation *, llvm::DenseMap<uint64_t, unsigned>> closureOps;
  auto closureSiteOpsFor = [&](sim::SimFuncOp function) -> auto & {
    auto [entry, inserted] = closureOps.try_emplace(function.getOperation());
    if (!inserted)
      return entry->second;
    SmallVector<sim::SimFuncOp> pending{function};
    llvm::SmallPtrSet<Operation *, 8> visited;
    while (!pending.empty()) {
      sim::SimFuncOp current = pending.pop_back_val();
      if (!visited.insert(current.getOperation()).second)
        continue;
      const auto &facts = functionSites.at(current.getOperation());
      for (auto [site, count] : facts.sites)
        entry->second[site] += count;
      llvm::append_range(pending, facts.callees);
    }
    return entry->second;
  };
  plan.mergeSafeRoots.assign(plan.roots.size(), true);
  // Distinct disjoint writes are still distinct update events. An expression
  // spanning their bits can observe an intermediate value (LRM 9.4.2), so
  // a root needs one semantic NBA site unless an observer-specific proof is
  // available. The independent-lane proof alone is insufficient here.
  for (uint32_t root = 0; root != plan.roots.size(); ++root)
    if (originsByRoot[root].size() != 1)
      plan.mergeSafeRoots[root] = false;
  llvm::DenseMap<StringRef, unsigned> spawnCounts;
  llvm::SmallDenseSet<StringRef, 8> potentiallyRepeatedSpawns;
  // Every spawn in a region shares the same CFG cycle certificate. Include
  // nested regions, since a spawn can sit in a CFG below the function body.
  llvm::DenseMap<Region *, llvm::DenseSet<Block *>> cyclicBlocks;
  auto isCyclic = [&](Block *origin) {
    auto [entry, inserted] = cyclicBlocks.try_emplace(origin->getParent());
    if (inserted) {
      SmallVector<Block *> blocks;
      llvm::DenseMap<Block *, SmallVector<Block *>> successors;
      for (Block &block : *origin->getParent()) {
        blocks.push_back(&block);
        llvm::append_range(successors[&block], block.getSuccessors());
      }
      for (auto &component :
           analysis::computeStronglyConnectedComponents<Block *>(blocks,
                                                                 successors))
        if (component.size() > 1 ||
            llvm::is_contained(successors.lookup(component.front()),
                               component.front()))
          entry->second.insert(component.begin(), component.end());
    }
    return entry->second.contains(origin);
  };
  for (sim::SimSpawnOp spawn :
       analysis::collectInWalkOrder<sim::SimSpawnOp>(module)) {
    StringRef callee = spawn.getCallee();
    ++spawnCounts[callee];
    sim::SimFuncOp owner = spawn->getParentOfType<sim::SimFuncOp>();
    if (!owner || owner.getEntryKind() != sim::EntryKind::RootInitializer)
      potentiallyRepeatedSpawns.insert(callee);
    Operation *ownerOp = owner ? owner.getOperation() : nullptr;
    for (Operation *ancestor = spawn->getParentOp();
         ancestor && ancestor != ownerOp; ancestor = ancestor->getParentOp())
      if (isa<LoopLikeOpInterface>(ancestor))
        potentiallyRepeatedSpawns.insert(callee);
    if (isCyclic(spawn->getBlock()))
      potentiallyRepeatedSpawns.insert(callee);
  }
  for (sim::SimNBAEnqueueOp enqueue : enqueues) {
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    auto mapped =
        site ? plan.siteRoots.find(site.getId()) : plan.siteRoots.end();
    if (mapped == plan.siteRoots.end() || mapped->second >= plan.roots.size())
      continue;
    sim::SimFuncOp function = enqueue->getParentOfType<sim::SimFuncOp>();
    bool uniqueProcess =
        function &&
        (function.getEntryKind() == sim::EntryKind::RootInitializer ||
         (spawnCounts.lookup(function.getSymName()) == 1 &&
          !potentiallyRepeatedSpawns.contains(function.getSymName())));
    if (!uniqueProcess || !nbaEnqueueExecutesAtMostOnce(
                              enqueue, plan, closureSiteOpsFor(function),
                              callees, writesFor(function)))
      plan.mergeSafeRoots[mapped->second] = false;
  }
  // IEEE 1800-2023 9.2.1: "An initial procedure shall execute only once"; it
  // is enabled at the beginning of a simulation (9.2), in the time zero slot
  // (4.5), where the root initializer starts it. The runtime gives every
  // never-started process its first activation before the eval coordinator
  // first runs, a legal Active order (initial and always procedures have no
  // implied order, 9.2). An NBA that activation reaches without suspending
  // therefore executes before every generated staging, and the runtime
  // barrier commits its updates before the coordinator commits its own:
  // execution order (4.6(b)). The proof is lost by anything that can run the
  // NBA later or leave the activation first: a suspension or task call on
  // some path to it (#0 resumes after the coordinator ran), intra-assignment
  // timing, a reactive home region (a program's NBAs commit in Re-NBA,
  // 24.3.1), a call outside the resolved call closure, or a start other than
  // the root initializer's.
  llvm::DenseMap<Operation *, bool> foreignClosures;
  auto reachesForeignCall = [&](sim::SimFuncOp function) {
    auto known = foreignClosures.find(function.getOperation());
    if (known != foreignClosures.end())
      return known->second;
    SmallVector<sim::SimFuncOp> pending{function};
    llvm::SmallPtrSet<Operation *, 8> visited;
    bool foreign = false;
    while (!foreign && !pending.empty()) {
      sim::SimFuncOp current = pending.pop_back_val();
      if (!visited.insert(current.getOperation()).second)
        continue;
      const FunctionSites &facts = functionSites.at(current.getOperation());
      foreign = facts.foreignCalls;
      llvm::append_range(pending, facts.callees);
    }
    foreignClosures[function.getOperation()] = foreign;
    return foreign;
  };
  // Blocks only the first activation runs: reachable from the entry without
  // crossing a suspension, and unreachable from any resumption.
  llvm::DenseMap<Operation *, llvm::SmallPtrSet<Block *, 8>> startupBlocks;
  auto startupBlocksOf =
      [&](sim::SimFuncOp function) -> const llvm::SmallPtrSet<Block *, 8> & {
    auto [entry, inserted] = startupBlocks.try_emplace(function.getOperation());
    if (!inserted || function.getBody().empty())
      return entry->second;
    auto suspends = [](Block *block) {
      return block->empty() || sim::isSuspensionOp(&block->back());
    };
    llvm::SmallPtrSet<Block *, 8> first, later;
    SmallVector<Block *> pending{&function.getBody().front()};
    SmallVector<Block *> resumed;
    while (!pending.empty()) {
      Block *block = pending.pop_back_val();
      if (!first.insert(block).second)
        continue;
      if (suspends(block))
        llvm::append_range(resumed, block->getSuccessors());
      else
        llvm::append_range(pending, block->getSuccessors());
    }
    while (!resumed.empty()) {
      Block *block = resumed.pop_back_val();
      if (later.insert(block).second)
        llvm::append_range(resumed, block->getSuccessors());
    }
    for (Block *block : first)
      if (!later.contains(block))
        entry->second.insert(block);
    return entry->second;
  };
  auto startupOnly = [&](sim::SimNBAEnqueueOp enqueue) {
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    auto function = enqueue->getParentOfType<sim::SimFuncOp>();
    if (!site || site.getTiming() || enqueue.getDelay() || !function ||
        function.getEntryKind() != sim::EntryKind::Initial ||
        function.getHomeRegion() != sim::EventRegion::Active ||
        !spawnCounts.lookup(function.getSymName()) ||
        potentiallyRepeatedSpawns.contains(function.getSymName()) ||
        callees.contains(function.getOperation()) ||
        reachesForeignCall(function))
      return false;
    Operation *top = function.getBody().findAncestorOpInRegion(*enqueue);
    if (!top || !startupBlocksOf(function).contains(top->getBlock()))
      return false;
    // A suspension is a block terminator; check the prefix all the same.
    return llvm::none_of(
        llvm::make_range(top->getBlock()->begin(), top->getIterator()),
        [](Operation &prior) {
          return prior
              .walk([](Operation *op) {
                return sim::isSuspensionOp(op) ? WalkResult::interrupt()
                                               : WalkResult::advance();
              })
              .wasInterrupted();
        });
  };
  llvm::DenseSet<uint64_t> laterOrigins;
  plan.generatedWideRoots.assign(plan.roots.size(), false);
  for (sim::SimNBAEnqueueOp enqueue : enqueues) {
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    if (!site || !plan.siteRoots.count(site.getId()))
      continue;
    const uint32_t root = plan.siteRoots.lookup(site.getId());
    auto function = enqueue->getParentOfType<sim::SimFuncOp>();
    if (function && root < plan.roots.size() &&
        plan.roots[root].bit_width > 64 &&
        schedule::has<schedule::Field::EvalRawCaptures>(function))
      plan.generatedWideRoots[root] = true;
    auto origin = plan.siteSemanticOrigins.find(site.getId());
    uint64_t semantic = origin == plan.siteSemanticOrigins.end()
                            ? site.getId()
                            : origin->second;
    (startupOnly(enqueue) ? plan.startupOrigins : laterOrigins)
        .insert(semantic);
  }
  for (uint64_t origin : laterOrigins)
    plan.startupOrigins.erase(origin);

  // A root whose intermediate NBA values nothing observes may merge any
  // number of updates, in any order relative to other roots.

  analysis::NBAMergeSafety mergeSafety(design);
  analysis::NBAInfluenceAnalysis readerProof(design, {});
  llvm::DenseMap<uint32_t, uint64_t> commitStorage;
  for (auto commit : orderedCommits)
    commitStorage[commit.getId()] = commit.getEffect().getDescriptor();
  SmallVector<bool> unobservable(plan.roots.size());
  plan.unreadRoots.assign(plan.roots.size(), false);
  plan.privateInfluenceRoots.assign(plan.roots.size(), false);
  plan.guardedMergeRoots.assign(plan.roots.size(), false);
  // LRM 4.6(b), 4.9.4, 38.36.1: an observer attached after capture still
  // sees commits in enqueue order. The private scalar interface carries no
  // global sequence number, so dormant writable observation is insufficient
  // to batch it alongside other source sites. Require one semantic site in
  // the entire design as well as the per-window execution bound below.
  auto guardedPrivate =
      native::has<native::ClosedExecutable>(module)
          ? schedule::get<schedule::Field::NbaGuardedPrivateInfluence>(design)
          : DenseI64ArrayAttr{};
  if (guardedPrivate) {
    llvm::SmallDenseSet<uint64_t, 4> guardedOrigins;
    bool guardedOrderComplete = true;
    for (sim::SimNBAEnqueueOp enqueue : enqueues) {
      auto site = schedule::getNBASite(enqueue);
      if (!site || !plan.siteRoots.contains(site.getId()) ||
          enqueue.getClockingOutputAttr() || enqueue.getDelay() ||
          site.getTiming() ||
          site.getStorage() ==
              schedule::ComputeNBAStorageKind::DynamicFrontier ||
          isa<sim::DriverType>(enqueue.getDestination().getType())) {
        guardedOrderComplete = false;
        continue;
      }
      guardedOrigins.insert(plan.siteSemanticOrigins.lookup(site.getId()));
    }
    if (!guardedOrderComplete || guardedOrigins.size() != 1)
      guardedPrivate = {};
  }
  plan.trackTransients.assign(plan.roots.size(), false);
  plan.barrierChangeRoots.assign(plan.roots.size(), false);
  plan.changeWatchedRoots.assign(plan.roots.size(), false);
  plan.perRootOrderedRoots.assign(plan.roots.size(), false);
  plan.mergeExemptRoots.assign(plan.roots.size(), false);
  for (auto [index, root] : llvm::enumerate(plan.roots)) {
    plan.privateInfluenceRoots[index] =
        mergeSafety.commitHasPrivateInfluence(root.commit_node);
    plan.guardedMergeRoots[index] =
        guardedPrivate && root.bit_width <= 64 && plan.mergeSafeRoots[index] &&
        llvm::is_contained(guardedPrivate.asArrayRef(),
                           commitStorage.lookup(root.commit_node));
    plan.privateInfluenceRoots[index] =
        plan.privateInfluenceRoots[index] || plan.guardedMergeRoots[index];
    plan.unreadRoots[index] =
        native::has<native::ClosedExecutable>(module) &&
        plan.privateInfluenceRoots[index] &&
        readerProof.isNeverRead({schedule::ComputeResourceKind::Storage,
                                 commitStorage.lookup(root.commit_node)});
    plan.mergeExemptRoots[index] =
        mergeSafety.commitIsMergeExempt(root.commit_node);
    plan.changeWatchedRoots[index] =
        mergeSafety.commitNeedsTransients(root.commit_node);
    plan.perRootOrderedRoots[index] =
        mergeSafety.commitPerRootOrdered(root.commit_node);
    // A root seen only by change waits merges with a transient mask. Every
    // generated and runtime merge of a scalar root maintains that mask.
    plan.trackTransients[index] =
        root.bit_width <= TALOS_RT_SCALAR_NBA_MAX_BITS &&
        mergeSafety.commitNeedsTransients(root.commit_node);
    plan.barrierChangeRoots[index] =
        mergeSafety.commitMayMerge(root.commit_node) ||
        plan.trackTransients[index];
    unobservable[index] =
        plan.barrierChangeRoots[index] || plan.guardedMergeRoots[index];
  }
  // The generated commit scans roots in layout order, while the runtime NBA
  // queue performs updates in enqueue order across all roots (LRM 4.6(b)).
  // Until generated replay has a global sequence, static staging of an
  // observable root is sound only when the design has one semantic NBA site
  // on an observable root. A generic site mixed with that root would likewise
  // lose the global order. Unobservable roots cannot reveal that order.
  llvm::SmallDenseSet<uint64_t, 4> globalOrigins;
  bool hasUnmappedEnqueue = false;
  module.walk([&](sim::SimNBAEnqueueOp enqueue) {
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    auto mapped =
        site ? plan.siteRoots.find(site.getId()) : plan.siteRoots.end();
    if (mapped != plan.siteRoots.end() && mapped->second < plan.roots.size() &&
        unobservable[mapped->second] && !enqueue.getClockingOutputAttr() &&
        !enqueue.getDelay() && !site.getTiming() &&
        site.getStorage() != schedule::ComputeNBAStorageKind::DynamicFrontier)
      return;
    if (!site || !plan.siteRoots.contains(site.getId()) ||
        enqueue.getClockingOutputAttr() ||
        static_cast<bool>(enqueue.getDelay()) || site.getTiming() ||
        site.getStorage() == schedule::ComputeNBAStorageKind::DynamicFrontier ||
        isa<sim::DriverType>(enqueue.getDestination().getType())) {
      hasUnmappedEnqueue = true;
      return;
    }
    auto origin = plan.siteSemanticOrigins.find(site.getId());
    globalOrigins.insert(origin == plan.siteSemanticOrigins.end()
                             ? site.getId()
                             : origin->second);
  });
  unsigned strictRoots = 0;
  for (uint32_t root = 0; root != plan.roots.size(); ++root)
    strictRoots += plan.mergeSafeRoots[root] && !unobservable[root];
  if (hasUnmappedEnqueue || globalOrigins.size() != 1 || strictRoots != 1)
    llvm::fill(plan.mergeSafeRoots, false);
  for (uint32_t root = 0; root != plan.roots.size(); ++root)
    plan.mergeSafeRoots[root] = plan.mergeSafeRoots[root] || unobservable[root];

  if (native::has<native::DebugTiming>(module))
    for (uint32_t root = 0; root != plan.roots.size(); ++root)
      if (!plan.mergeSafeRoots[root])
        llvm::errs() << "talos NBA root keeps ordered commits: root=" << root
                     << " width=" << plan.roots[root].bit_width
                     << " semantic-sites=" << originsByRoot[root].size()
                     << " independent-lanes="
                     << plan.independentSiteWrites[root] << '\n';
  // Prove the subset for which a dirty bit is also a complete generated-stage
  // validity proof. Fixed part-selects retain a write mask; roots shared
  // between event regions keep the existing accumulator field checks.
  SmallVector<bool> eligible(plan.roots.size(), true);
  SmallVector<bool> fullRoot(plan.roots.size(), true);
  SmallVector<bool> fixedMask(plan.roots.size(), true);
  SmallVector<uint64_t> writeMasks(plan.roots.size(), 0);
  SmallVector<bool> seen(plan.roots.size(), false);
  SmallVector<bool> immediateOnly(plan.roots.size(), true);
  llvm::SmallDenseSet<uint64_t, 8> nonFixedSites;
  module.walk([&](sim::SimNBAEnqueueOp enqueue) {
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    auto mapped =
        site ? plan.siteRoots.find(site.getId()) : plan.siteRoots.end();
    if (mapped == plan.siteRoots.end())
      return;
    uint32_t rootIndex = mapped->second;
    const talos_rt_static_nba_root &root = plan.roots[rootIndex];
    seen[rootIndex] = true;
    std::optional<unsigned> width =
        nativeStateWidth(enqueue.getValue().getType());
    sim::SimFuncOp function = enqueue->getParentOfType<sim::SimFuncOp>();
    std::optional<StaticNBADestination> destination;
    if (function)
      destination = getStaticNBAReference(enqueue.getDestination(), stateLayout,
                                          writesFor(function).getHandles());
    // Carry the existing handle dataflow certificate through wide fixed-slot
    // staging. This proves the target captured at enqueue (LRM 4.9.4), not
    // merely the root or a dynamic reference's possible range.
    bool fixedTarget = width && destination &&
                       destination->staticID == root.static_state &&
                       destination->offset <= root.bit_width &&
                       *width <= root.bit_width - destination->offset;
    if (fixedTarget && !nonFixedSites.contains(site.getId())) {
      auto [previous, inserted] =
          plan.siteFixedOffsets.try_emplace(site.getId(), destination->offset);
      fixedTarget = inserted || previous->second == destination->offset;
    }
    if (!fixedTarget) {
      plan.siteFixedOffsets.erase(site.getId());
      nonFixedSites.insert(site.getId());
    }
    uint32_t commitRegion = plan.getStaticNBACommitRegion(function);
    // A whole fixed unpacked array/struct of plain bits also captures both
    // planes by value (1800-2023 7.4, 7.6, 4.9.4). Its captured width is the
    // native storage span, including every element. Managed elements keep
    // their assignment, lifetime and reference-copy paths.
    bool byValue =
        sim::getPackedWidth(enqueue.getValue().getType()).has_value() ||
        (width && analysis::isPlainValueType(enqueue.getValue().getType()));
    immediateOnly[rootIndex] =
        immediateOnly[rootIndex] && !enqueue.getDelay() && !site.getTiming() &&
        !enqueue.getClockingOutputAttr() &&
        isa<sim::RefType>(enqueue.getDestination().getType()) && byValue &&
        site.getStorage() != schedule::ComputeNBAStorageKind::DynamicFrontier &&
        commitRegion == TALOS_RT_REGION_NBA;
    bool direct =
        width && root.bit_width <= 64 && destination &&
        *width <= root.bit_width && destination->offset <= root.bit_width &&
        *width <= root.bit_width - destination->offset &&
        destination->staticID == root.static_state && !enqueue.getDelay() &&
        site && !site.getTiming() &&
        site.getStorage() != schedule::ComputeNBAStorageKind::DynamicFrontier &&
        commitRegion != UINT32_MAX;
    if (!direct) {
      eligible[rootIndex] = false;
      fullRoot[rootIndex] = false;
      return;
    }
    if (*width != root.bit_width || destination->offset != 0)
      fullRoot[rootIndex] = false;
    uint64_t sourceMask =
        *width == 64 ? UINT64_MAX : (uint64_t{1} << *width) - 1;
    uint64_t writeMask = sourceMask << destination->offset;
    if (writeMasks[rootIndex] == 0)
      writeMasks[rootIndex] = writeMask;
    else if (writeMasks[rootIndex] != writeMask)
      fixedMask[rootIndex] = false;
    uint32_t &plannedRegion = plan.generatedCommitRegions[rootIndex];
    if (plannedRegion == UINT32_MAX)
      plannedRegion = commitRegion;
    else if (plannedRegion != commitRegion)
      eligible[rootIndex] = false;
  });
  for (uint32_t root = 0; root != plan.roots.size(); ++root)
    if (!eligible[root] || !seen[root]) {
      plan.generatedCommitRegions[root] = UINT32_MAX;
      plan.generatedFullRootStages[root] = false;
      plan.generatedFixedWriteMasks[root] = 0;
    } else {
      plan.generatedFullRootStages[root] = fullRoot[root];
      plan.generatedFixedWriteMasks[root] =
          fixedMask[root] ? writeMasks[root] : 0;
    }
  for (uint32_t root = 0; root != plan.roots.size(); ++root)
    plan.generatedCompactStages[root] =
        eligible[root] && seen[root] && !hasUnmappedEnqueue &&
        plan.mergeSafeRoots[root] &&
        stateLayout.directHandles.contains(plan.roots[root].static_state);
  // LRM 4.3 permits an inert update to disappear, but equality at enqueue is
  // insufficient when a blocking writer can intervene before NBA replay.
  // Use instantiated process effects, including called tasks and aliases, to
  // exclude every physical root with an immediate writer. Declaration
  // initialization precedes all processes (6.8); it cannot intervene here.
  llvm::DenseSet<uint32_t> immediateWriters;
  llvm::DenseMap<uint32_t, uint64_t> writerDescriptors;
  bool completeWriters = bool(design);
  unsigned explainedIncompleteWriters = 0;
  auto incompleteWriter = [&](sim::SimFuncOp function, StringRef reason) {
    completeWriters = false;
    if (native::has<native::DebugTiming>(module) &&
        explainedIncompleteWriters++ < 3)
      llvm::errs() << "talos NBA writer proof: " << function.getSymName()
                   << " reason=" << reason << '\n';
  };
  auto recordDescriptor = [&](uint64_t descriptor) {
    auto handle = stateLayout.storage.find(descriptor);
    talos_rt_stable_handle_v1 decoded{};
    if (handle == stateLayout.storage.end() ||
        !talos_rt_stable_handle_decode(handle->second, &decoded) ||
        decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
      return false;
    immediateWriters.insert(decoded.id);
    auto [writer, inserted] =
        writerDescriptors.try_emplace(decoded.id, descriptor);
    if (!inserted && writer->second != descriptor)
      writer->second = UINT64_MAX;
    return true;
  };
  auto sourceWriters =
      design ? schedule::get<schedule::Field::NbaImmediateWriters>(design)
             : DenseI64ArrayAttr{};
  // This logical-root certificate was captured before fusion. Generated
  // scratch writes do not add source writers (4.3); unknown source effects
  // leave it absent. Revalidate every root against the final native layout.
  if (sourceWriters)
    for (int64_t descriptor : sourceWriters.asArrayRef())
      completeWriters &= descriptor >= 0 && recordDescriptor(descriptor);
  if (design && !sourceWriters)
    sim::forEachDesignOp(design, [&](sim::SimFuncOp function) {
      if (function.getEntryKind() == sim::EntryKind::Function ||
          function.getEntryKind() == sim::EntryKind::RootInitializer)
        return;
      auto summary = function.getEffectSummaryAttr();
      if (!summary) {
        incompleteWriter(function, "missing instantiated effects");
        return;
      }
      bool unknownWrites = llvm::any_of(
          summary.getAsRange<schedule::ComputeEffectAttr>(), [](auto effect) {
            return effect.getResource() ==
                       schedule::ComputeResourceKind::Unknown &&
                   (effect.getEffect() == schedule::ComputeEffectKind::Write ||
                    effect.getEffect() == schedule::ComputeEffectKind::Drive);
          });
      if (unknownWrites)
        incompleteWriter(function, "unknown immediate writer effects");
      for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
        if (effect.getResource() != schedule::ComputeResourceKind::Storage ||
            (effect.getEffect() != schedule::ComputeEffectKind::Write &&
             effect.getEffect() != schedule::ComputeEffectKind::Drive))
          continue;
        auto handle = stateLayout.storage.find(effect.getDescriptor());
        talos_rt_stable_handle_v1 decoded{};
        if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
            handle == stateLayout.storage.end() ||
            !talos_rt_stable_handle_decode(handle->second, &decoded) ||
            decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC) {
          incompleteWriter(function, "unmapped immediate storage writer");
          continue;
        }
        immediateWriters.insert(decoded.id);
      }
    });
  plan.unchangedSafeRoots.assign(plan.roots.size(), false);
  plan.completeSourceWriters = completeWriters;
  // A value-change observer is sensitive to a transition, including X/Z,
  // even on an externally visible root (1800-2023 4.3, 9.4.2). An equal
  // capture with no earlier pending update cannot cause such a transition
  // when no immediate writer can intervene (4.6(b), 10.4.2). Use the closed
  // source writer inventory. Forces and power-loss cancellation have their
  // own write ordering and retain the ordinary path.
  bool sharedCalendar =
      schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  // A client that watches a variable, or a condition that is tested in the
  // middle of the region, asks for the order of all assignments while the
  // coordinator goes on.
  const bool vpi = !design || !design.getComputeGraphAttr() ||
                   schedule::getComputeGraph(design).getVpi() !=
                       schedule::ComputeVPIMode::Off;
  plan.orderSeenByConditions =
      analysis::NBAConditionAnalysis(design).maySeeOrder();
  plan.generatedBesideOrderedQueue = vpi || plan.orderSeenByConditions;
  plan.contextImports = vpi &&
                        module
                            .walk([](sim::SimDPICallOp call) {
                              return call.getIsContext()
                                         ? WalkResult::interrupt()
                                         : WalkResult::advance();
                            })
                            .wasInterrupted();
  bool readFIFO =
      !sharedCalendar && native::has<native::ReadableEvalState>(module);
  bool closedWriters =
      sourceWriters && design.getComputeGraphAttr() &&
      schedule::getComputeGraph(design).getVpi() !=
          schedule::ComputeVPIMode::Full &&
      (sharedCalendar || readFIFO) &&
      !design
           .walk([](Operation *op) {
             return isa<sim::SimOverrideOp, sim::SimReleaseOverrideOp,
                        sim::SimDynamicOverrideOp, sim::SimPowerNBAOp,
                        sim::SimPowerNBAViewOp>(op)
                        ? WalkResult::interrupt()
                        : WalkResult::advance();
           })
           .wasInterrupted();
  if (closedWriters && readFIFO)
    plan.readOrderedHoldRoots.resize(plan.roots.size());
  for (auto [index, root] : llvm::enumerate(plan.roots)) {
    bool stable = completeWriters &&
                  native::has<native::ClosedExecutable>(module) &&
                  seen[index] && immediateOnly[index] &&
                  !immediateWriters.contains(root.static_state);
    plan.unchangedSafeRoots[index] =
        stable && (plan.privateInfluenceRoots[index] ||
                   (closedWriters && sharedCalendar));
    if (!plan.readOrderedHoldRoots.empty() && stable)
      plan.readOrderedHoldRoots.set(index);
  }
  auto ranges = design ? schedule::get<schedule::Field::NbaHoldRanges>(design)
                       : DenseI64ArrayAttr{};
  if (closedWriters && sharedCalendar && completeWriters && ranges &&
      ranges.size() % 3 == 0 && native::has<native::ClosedExecutable>(module)) {
    // A source slice is a certificate for one descriptor. If separate
    // immediately written descriptors alias its native root, keep the
    // ordinary capture. Revalidate each range against the native bounds.
    DenseMap<uint32_t, SmallVector<std::pair<uint64_t, uint64_t>>> byState;
    auto data = ranges.asArrayRef();
    for (size_t i = 0; i < data.size(); i += 3) {
      if (data[i] < 0 || data[i + 1] < 0 || data[i + 2] <= 0)
        continue;
      auto mapped = stateLayout.storage.find(data[i]);
      talos_rt_stable_handle_v1 handle{};
      if (mapped == stateLayout.storage.end() ||
          !talos_rt_stable_handle_decode(mapped->second, &handle) ||
          handle.kind != TALOS_RT_STABLE_HANDLE_STATIC || handle.offset < 0)
        continue;
      auto writer = writerDescriptors.find(handle.id);
      auto *bound = stateLayout.findBound(handle.id);
      uint64_t low = uint64_t(handle.offset) + uint64_t(data[i + 1]);
      uint64_t width = uint64_t(data[i + 2]);
      if (writer != writerDescriptors.end() &&
          writer->second == uint64_t(data[i]) && bound && low <= bound->width &&
          width <= bound->width - low)
        byState[handle.id].emplace_back(low, low + width);
    }
    for (auto [site, offset] : plan.siteFixedOffsets) {
      uint32_t index = plan.siteRoots.at(site);
      if (!seen[index] || !immediateOnly[index])
        continue;
      auto partial = byState.find(plan.roots[index].static_state);
      if (partial == byState.end())
        continue;
      uint64_t width = plan.siteWidths.lookup(site);
      for (auto [low, end] : partial->second)
        if (width && low <= offset && offset < end && width <= end - offset) {
          plan.unchangedSiteWidths.try_emplace(site, end - offset);
          break;
        }
    }
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos native unchanged NBA roots: "
                 << llvm::count(plan.unchangedSafeRoots, true) << "/"
                 << plan.roots.size() << " complete-writers=" << completeWriters
                 << " immediate-only=" << llvm::count(immediateOnly, true)
                 << " immediate-writers=" << immediateWriters.size()
                 << " disjoint-writer-sites=" << plan.unchangedSiteWidths.size()
                 << " closed-executable="
                 << native::has<native::ClosedExecutable>(module)
                 << " exclusive-fifo=" << plan.readOrderedHoldRoots.count()
                 << '\n';
  // Wide slots can retain the complete next image and every overwritten
  // change. Admit only an immediate whole-variable update at every source
  // site, including startup and all execution-domain copies. The ordinary
  // accumulator consumes the same change mask for runtime writers.
  plan.wholeChangeBanks.assign(plan.roots.size(), false);
  if (closedWriters && completeWriters &&
      schedule::getComputeGraph(design).getVpi() ==
          schedule::ComputeVPIMode::Off &&
      native::has<native::ClosedExecutable>(module) &&
      !schedule::has<schedule::Field::ForceGenericNBA>(module) &&
      !sim::has<sim::metadata::SnapshotPublications>(module)) {
    for (unsigned i = 0; i != plan.roots.size(); ++i)
      plan.wholeChangeBanks[i] =
          plan.changeWatchedRoots[i] && seen[i] && immediateOnly[i] &&
          !plan.mergeSafeRoots[i] &&
          plan.roots[i].bit_width > TALOS_RT_SCALAR_NBA_MAX_BITS;
    for (const auto &site : plan.sites) {
      auto fixed = plan.siteFixedOffsets.find(site.site);
      if (fixed == plan.siteFixedOffsets.end() || fixed->second ||
          plan.siteWidths.lookup(site.site) != plan.roots[site.root].bit_width)
        plan.wholeChangeBanks[site.root] = false;
    }
    // For a root already served by the packed accumulator, the change bank
    // amortizes its publication when a producer can overwrite its capture.
    // Two mutually exclusive assignment sites (e.g. reset and data) alone
    // do not provide that reuse. A larger root otherwise needs chunk replay.
    DenseMap<std::pair<Operation *, uint32_t>,
             SmallVector<sim::SimNBAEnqueueOp>>
        previousCaptures;
    llvm::SmallDenseSet<uint32_t, 8> overwrites;
    for (sim::SimNBAEnqueueOp enqueue : enqueues) {
      auto site = schedule::getNBASite(enqueue);
      auto target =
          site ? plan.siteRoots.find(site.getId()) : plan.siteRoots.end();
      if (target == plan.siteRoots.end())
        continue;
      uint32_t root = target->second;
      if (!plan.wholeChangeBanks[root] || overwrites.contains(root) ||
          plan.roots[root].bit_width > TALOS_RT_GENERATED_NBA_MAX_BITS)
        continue;
      auto function = enqueue->getParentOfType<sim::SimFuncOp>();
      if (!function ||
          !schedule::has<schedule::Field::EvalRawCaptures>(function))
        continue;
      auto &previous = previousCaptures[{function.getOperation(), root}];
      if ((isCyclic(enqueue->getBlock()) &&
           !writesFor(function).executesAtMostOnce(enqueue)) ||
          llvm::any_of(previous, [&](sim::SimNBAEnqueueOp other) {
            return !writesFor(function).mutuallyExclusive(other, enqueue);
          }))
        overwrites.insert(root);
      previous.push_back(enqueue);
    }
    for (unsigned i = 0; i != plan.roots.size(); ++i) {
      if (plan.roots[i].bit_width <= TALOS_RT_GENERATED_NBA_MAX_BITS &&
          !overwrites.contains(i))
        plan.wholeChangeBanks[i] = false;
      if (!plan.wholeChangeBanks[i])
        continue;
      // A root has one pending representation. The fixed 256-bit
      // accumulator does not preserve repeated wide captures. Select the
      // whole-value slot here so all native variants and cold writers agree.
      plan.generatedAccumulators[i].clear();
      plan.mergeSafeRoots[i] = true;
    }
  }
  // Native code stages a root that may not merge outside its accumulator. The
  // bytecode tier passes the site instead, so the runtime needs the same
  // fact (IEEE 1800-2023 4.6(b), 9.4.2).
  for (talos_rt_static_nba_site &site : plan.sites)
    if (!plan.mergeSafeRoots[site.root])
      site.storage = TALOS_RT_STATIC_NBA_SEPARATE_EVENTS;
  return plan;
}

} // namespace talos::detail
