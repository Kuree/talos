//===- FuseComputeFragments.cpp - Plan static AOT execution batches ------===//

#include "ComputeFusion.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationSwitches.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/StringMap.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMFUSECOMPUTEFRAGMENTSPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"

namespace {

class TalosSimFuseComputeFragmentsPass final
    : public impl::TalosSimFuseComputeFragmentsPassBase<
          TalosSimFuseComputeFragmentsPass> {
public:
  using Base = impl::TalosSimFuseComputeFragmentsPassBase<
      TalosSimFuseComputeFragmentsPass>;
  using Base::Base;
  TalosSimFuseComputeFragmentsPass(
      const TalosSimFuseComputeFragmentsPass &other)
      : Base(other) {}

  void runOnOperation() override;

private:
  Statistic plannedFusions{this, "planned-fusions",
                           "certified process-body fusions planned"};
  Statistic rejectedActors{
      this, "rejected-actors",
      "native direct-wait actors rejected by body eligibility"};
};

struct FusionCandidate {
  int64_t fragment;
  int64_t resumeTarget;
  uint32_t order;
  uint32_t entryOrder;
  Operation *function;
  uint64_t instanceScope;
};

using Sensitivities = DenseMap<StringAttr, SmallVector<StringAttr>>;
using FusionLevels = SmallVector<SmallVector<int64_t>>;

/// A switch can wake a chain of continuous assignments. A straight-line
/// kernel runs all of them on any input change and retains the watches on
/// its own intermediate results. Splitting at every dependency also costs
/// a kernel per level. Do so when the chains can run in parallel from one
/// wake and at least half the work is behind those intermediate watches.
FusionLevels splitSwitchLoads(ArrayRef<int64_t> chunk, ArrayAttr nodes,
                              const DenseSet<StringAttr> &readers,
                              const DenseMap<StringAttr, Attribute> &wakes,
                              const Sensitivities &targets) {
  Attribute common;
  bool hasReader = false;
  llvm::SmallDenseMap<StringAttr, unsigned> positions;
  for (auto [index, member] : llvm::enumerate(chunk)) {
    auto fragment = cast<schedule::ComputeFragmentAttr>(nodes[member]);
    auto name = fragment.getFunction().getAttr();
    positions.try_emplace(name, index);
    if (!readers.contains(name))
      continue;
    // With independent inputs the cost of extra kernels is paid even
    // when only one chain changes. Prefer a single compact body there.
    Attribute wake = wakes.lookup(name);
    if (hasReader && (!wake || wake != common))
      return {};
    hasReader = true;
    common = wake;
  }
  if (!hasReader)
    return {};

  // The straight-line candidates are in acyclic schedule order. Count
  // each body once and charge one suspend for each internal sensitivity.
  SmallVector<unsigned> depth(chunk.size());
  uint64_t direct = 0, downstream = 0;
  unsigned last = 0;
  for (auto [index, member] : llvm::enumerate(chunk)) {
    auto fragment = cast<schedule::ComputeFragmentAttr>(nodes[member]);
    auto name = fragment.getFunction().getAttr();
    unsigned level = depth[index];
    last = std::max(last, level);
    (level ? downstream : direct) += fragment.getCost();
    auto found = targets.find(name);
    if (found == targets.end())
      continue;
    for (StringAttr target : found->second) {
      auto next = positions.find(target);
      if (next == positions.end())
        continue;
      if (next->second <= index)
        return {};
      ++downstream;
      auto &dest = depth[next->second];
      dest = std::max(dest, level + 1);
    }
  }
  if (!last || downstream < direct)
    return {};

  FusionLevels levels(last + 1);
  for (auto [index, member] : llvm::enumerate(chunk))
    levels[depth[index]].push_back(member);
  return levels;
}

bool isStraightLineContinuous(
    sim::SimFuncOp function, bool eligible, bool primitiveDriverOps,
    const analysis::HandleDataflowAnalysis &provenance) {
  if (!function || function.getEntryKind() != sim::EntryKind::Continuous ||
      function.getBody().getBlocks().size() != 2 || !eligible)
    return false;
  Block &entry = function.getBody().front();
  Block &body = function.getBody().back();
  auto branch = dyn_cast<cf::BranchOp>(entry.getTerminator());
  if (!branch || branch.getDest() != &body ||
      branch.getDestOperands().size() != body.getNumArguments())
    return false;
  if (!primitiveDriverOps &&
      (!branch.getDestOperands().empty() || body.getNumArguments() != 0))
    return false;
  // A stateless straight-line kernel re-executes every member on any wake in
  // its union wait; each member must therefore depend solely on its own waits
  // and have no time or repeatable side-effect operations.
  if (branch.getDestOperands().empty())
    return isRepeatableStraightLineContinuous(function, provenance,
                                              primitiveDriverOps);
  auto hasCompatibleState = [&](Operation *suspend) {
    auto branch = cast<BranchOpInterface>(suspend);
    OperandRange forwarded =
        branch.getSuccessorOperands(0).getForwardedOperands();
    return forwarded.size() == body.getNumArguments() &&
           llvm::all_of(llvm::zip_equal(body.getArguments(), forwarded),
                        [](auto pair) {
                          return std::get<0>(pair).getType() ==
                                 std::get<1>(pair).getType();
                        });
  };
  Operation *terminator = body.getTerminator();
  if (auto change = dyn_cast<sim::SimSuspendChangeOp>(terminator))
    return change.getContinuation() == &body && hasCompatibleState(change);
  if (auto any = dyn_cast<sim::SimSuspendAnyOp>(terminator))
    return any.getContinuation() == &body && hasCompatibleState(any) &&
           llvm::all_of(any.getEdges(), sim::isChangeWait);
  return false;
}

void TalosSimFuseComputeFragmentsPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  if (bodyFusion &&
      (maxStraightLineMembers < 2 || maxStraightLineMembers > 64)) {
    design.emitOpError(
        "straight-line fusion member limit must be between 2 and 64");
    return signalPassFailure();
  }
  ModuleOp module = design->getParentOfType<ModuleOp>();
  auto scheduler =
      ::talos::schedule::get<::talos::schedule::Field::NativeScheduler>(module);
  bool evalBodyFusion =
      bodyFusion && scheduler &&
      scheduler.getValue() == schedule::NativeSchedulerMode::Eval;
  auto metadataName = bodyFusion ? schedule::metadata::staticBodyFusion
                                 : schedule::metadata::staticFusion;
  schedule::remove(design, metadataName);
  schedule::ComputeGraphAttr graph = schedule::getComputeGraph(design);
  if (!graph || graph.getWorkers() != 1)
    return;

  ArrayAttr nodes = graph.getNodes();
  llvm::StringMap<sim::SimFuncOp> functions;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    functions.try_emplace(function.getSymName(), function);
  auto lookupFunction = [&](FlatSymbolRefAttr reference) {
    auto found = functions.find(reference.getValue());
    return found == functions.end() ? sim::SimFuncOp{} : found->second;
  };
  DenseMap<Operation *, bool> bodyEligibility;
  DenseMap<Operation *, bool> primitiveBodyEligibility;
  analysis::HandleDataflowAnalysis provenance(design);
  provenance.prepare(design);
  auto isBodyEligible = [&](sim::SimFuncOp function, bool primitive) {
    if (!function)
      return false;
    auto &cache = primitive ? primitiveBodyEligibility : bodyEligibility;
    auto found = cache.find(function.getOperation());
    if (found != cache.end())
      return found->second;
    bool eligible =
        primitive ? isPrimitiveComputeBodyFusionEligible(function, provenance)
                  : isComputeBodyFusionEligible(function, provenance);
    cache.try_emplace(function.getOperation(), eligible);
    return eligible;
  };
  // Partition planning may assign different blocks of one process body to
  // different tiers. Physical body fusion removes the entire original
  // function, so primitive-only fusion is legal only when every fragment of
  // that actor remains native.
  DenseMap<Operation *, bool> entirelyNative;
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    if (!fragment)
      continue;
    sim::SimFuncOp function = lookupFunction(fragment.getFunction());
    if (!function)
      continue;
    auto entry =
        entirelyNative.try_emplace(function.getOperation(), true).first;
    if (fragment.getTier() != schedule::ComputeTierKind::Native)
      entry->second = false;
  }
  llvm::SmallDenseSet<int64_t> acyclicActive;
  DenseMap<int64_t, uint32_t> scheduleOrder;
  DenseMap<int64_t, int64_t> resumeTargets;
  uint32_t nextOrder = 0;
  for (Attribute regionAttribute : graph.getRegions()) {
    auto region = cast<schedule::ComputeRegionAttr>(regionAttribute);
    if (region.getKind() != schedule::ComputeRegionKind::Active)
      continue;
    for (Attribute groupAttribute : region.getGroups()) {
      auto group = cast<schedule::ComputeGroupAttr>(groupAttribute);
      for (int64_t member : group.getFragments().asArrayRef()) {
        scheduleOrder.try_emplace(member, nextOrder++);
        if (group.getSchedule() == schedule::ComputeScheduleKind::Acyclic)
          acyclicActive.insert(member);
      }
    }
  }
  for (Attribute edgeAttribute : graph.getEdges()) {
    auto edge = cast<schedule::ComputeEdgeAttr>(edgeAttribute);
    if (edge.getKind() == schedule::ComputeEdgeKind::Resume)
      resumeTargets.try_emplace(edge.getSource(), edge.getTarget());
  }
  SmallVector<int64_t> entryTargets;
  for (Attribute edgeAttribute : graph.getEdges()) {
    auto edge = cast<schedule::ComputeEdgeAttr>(edgeAttribute);
    if (edge.getKind() == schedule::ComputeEdgeKind::Spawn &&
        scheduleOrder.contains(edge.getTarget()))
      entryTargets.push_back(edge.getTarget());
  }
  llvm::sort(entryTargets, [&](int64_t lhs, int64_t rhs) {
    return scheduleOrder.at(lhs) < scheduleOrder.at(rhs);
  });
  entryTargets.erase(std::unique(entryTargets.begin(), entryTargets.end()),
                     entryTargets.end());
  DenseMap<Operation *, uint32_t> entryOrder;
  for (auto [order, target] : llvm::enumerate(entryTargets)) {
    auto fragment = target >= 0 && static_cast<uint64_t>(target) < nodes.size()
                        ? dyn_cast<schedule::ComputeFragmentAttr>(
                              nodes[static_cast<size_t>(target)])
                        : schedule::ComputeFragmentAttr{};
    sim::SimFuncOp function =
        fragment ? lookupFunction(fragment.getFunction()) : sim::SimFuncOp{};
    if (function)
      entryOrder.try_emplace(function.getOperation(),
                             static_cast<uint32_t>(order));
  }

  DenseMap<uint64_t, uint64_t> codeUnitScopes;
  for (sim::SimCodeUnitDeclOp declaration :
       design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
    codeUnitScopes.try_emplace(declaration.getId(), declaration.getScopeId());
  auto getInstanceScope =
      [&](sim::SimFuncOp function) -> std::optional<uint64_t> {
    std::optional<uint64_t> codeUnit = function.getCodeUnitId();
    if (!codeUnit)
      return std::nullopt;
    auto scope = codeUnitScopes.find(*codeUnit);
    if (scope == codeUnitScopes.end())
      return std::nullopt;
    return scope->second;
  };

  // A cohort shares the watched edge, the instance scope when bodies fuse,
  // and the region its waiters resume in (IEEE 1800-2023 4.5, 14.10): a wait
  // on an edge that resumes after the Observed region, such as on a clocking
  // block event, or in Inactive, wakes its process in another region than an
  // Active waiter of the same edge. No resume region means the home region,
  // which is Active for every candidate.
  using FusionKey = std::tuple<Attribute, uint64_t, uint32_t>;
  llvm::MapVector<FusionKey, SmallVector<FusionCandidate>> bySensitivity;
  analysis::ComputeGraphBlockIndex graphBlocks;
  for (auto [index, attribute] : llvm::enumerate(nodes)) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    if (!fragment || fragment.getId() != index ||
        !acyclicActive.contains(static_cast<int64_t>(index)) ||
        fragment.getTier() != schedule::ComputeTierKind::Native ||
        fragment.getRegion() != schedule::ComputeRegionKind::Active ||
        (fragment.getAction() != schedule::ComputeActionKind::SuspendChange &&
         fragment.getAction() != schedule::ComputeActionKind::SuspendEdge))
      continue;

    schedule::ComputeEffectAttr sensitivity;
    bool unsupported = false;
    for (Attribute effectAttribute : fragment.getEffects()) {
      auto effect = cast<schedule::ComputeEffectAttr>(effectAttribute);
      if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
        continue;
      if (sensitivity) {
        unsupported = true;
        break;
      }
      sensitivity = effect;
    }
    if (unsupported || !sensitivity ||
        sensitivity.getTarget() != schedule::ComputeTargetKind::Descriptor ||
        (sensitivity.getResource() != schedule::ComputeResourceKind::Storage &&
         sensitivity.getResource() != schedule::ComputeResourceKind::Net) ||
        sensitivity.getDynamic() || sensitivity.getDeferred() ||
        sensitivity.getWidth() == 0)
      continue;

    sim::SimFuncOp function = lookupFunction(fragment.getFunction());
    auto resumeRegion = static_cast<uint32_t>(sim::EventRegion::Active);
    if (Block *block = function ? graphBlocks.lookup(function,
                                                     fragment.getBlock())
                                : nullptr)
      if (auto region = block->getTerminator()->getAttrOfType<
                        sim::EventRegionAttr>("resume_region"))
        resumeRegion = static_cast<uint32_t>(region.getValue());
    if (primitiveOnly &&
        (!function || function.getEntryKind() != sim::EntryKind::Continuous ||
         !::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
             function) ||
         !entirelyNative.lookup(function.getOperation())))
      continue;
    // Straight-line continuous actors have their own union-wait kernel
    // planner below.  Emitting them here as well when several share an exact
    // sensitivity would create overlapping fusion records for one actor.
    if (bodyFusion && primitiveOnly &&
        function.getEntryKind() == sim::EntryKind::Continuous)
      continue;
    if (!function || (bodyFusion && !isBodyEligible(function, false))) {
      if (function)
        ++rejectedActors;
      continue;
    }
    auto resume = resumeTargets.find(static_cast<int64_t>(index));
    if (resume == resumeTargets.end())
      continue;
    auto functionEntry = entryOrder.find(function.getOperation());
    if (functionEntry == entryOrder.end())
      continue;
    std::optional<uint64_t> instanceScope = getInstanceScope(function);
    if (bodyFusion && !instanceScope) {
      ++rejectedActors;
      continue;
    }

    bySensitivity[{sensitivity, bodyFusion ? *instanceScope : 0, resumeRegion}]
        .push_back(
        {static_cast<int64_t>(index), resume->second, 0, functionEntry->second,
         function.getOperation(), bodyFusion ? *instanceScope : 0});
  }

  SmallVector<Attribute> fusions;
  uint32_t id = 0;
  for (auto &[key, candidates] : bySensitivity) {
    Attribute sensitivity = std::get<0>(key);
    // A fusion takes one wait of each process, so the waits of a process that
    // waits twice on the key would fall in two fusions, and its actor would
    // own fanout in both. It joins no fusion under this key.
    DenseMap<Operation *, unsigned> waitsPerFunction;
    for (const FusionCandidate &candidate : candidates)
      ++waitsPerFunction[candidate.function];
    llvm::erase_if(candidates, [&](const FusionCandidate &candidate) {
      return waitsPerFunction.lookup(candidate.function) > 1;
    });
    if (candidates.size() < 2)
      continue;
    // Body fusion chooses a stable, legal Active ordering for this cohort;
    // unrelated ready actors need not remain between its members. Keep the
    // adjacency inventory only for fragment batches, which retain the old
    // dispatch order. The materializer certifies the indivisible activation.
    SmallVector<uint32_t> readyTargets;
    if (!bodyFusion)
      readyTargets = getComputeFusionReadyTargets(
          graph, cast<schedule::ComputeEffectAttr>(sensitivity));
    llvm::erase_if(readyTargets, [&](uint32_t target) {
      return !scheduleOrder.contains(target);
    });
    llvm::sort(readyTargets, [&](uint32_t lhs, uint32_t rhs) {
      return scheduleOrder.at(lhs) < scheduleOrder.at(rhs);
    });
    readyTargets.erase(std::unique(readyTargets.begin(), readyTargets.end()),
                       readyTargets.end());
    DenseMap<int64_t, uint32_t> readyOrder;
    for (auto [order, target] : llvm::enumerate(readyTargets))
      readyOrder.try_emplace(target, static_cast<uint32_t>(order));
    llvm::erase_if(candidates, [&](FusionCandidate &candidate) {
      if (bodyFusion) {
        auto order = scheduleOrder.find(candidate.resumeTarget);
        if (order == scheduleOrder.end())
          return true;
        candidate.order = order->second;
        return false;
      }
      auto order = readyOrder.find(candidate.resumeTarget);
      if (order == readyOrder.end())
        return true;
      candidate.order = order->second;
      return false;
    });
    if (candidates.size() < 2)
      continue;
    llvm::sort(candidates,
               [](const FusionCandidate &lhs, const FusionCandidate &rhs) {
                 return std::tie(lhs.order, lhs.fragment) <
                        std::tie(rhs.order, rhs.fragment);
               });
    SmallVector<int64_t> fragments;
    llvm::SmallDenseSet<Operation *> functions;
    auto flush = [&] {
      if (fragments.size() >= 2) {
        fusions.push_back(schedule::ComputeFusionAttr::get(
            design.getContext(), id++,
            DenseI64ArrayAttr::get(design.getContext(), fragments), false,
            false, {}));
        ++plannedFusions;
      }
      fragments.clear();
      functions.clear();
    };
    std::optional<uint32_t> previousOrder;
    std::optional<uint32_t> previousEntryOrder;
    for (const FusionCandidate &candidate : candidates) {
      bool adjacent =
          previousOrder && previousEntryOrder &&
          candidate.order == static_cast<uint64_t>(*previousOrder) + 1 &&
          (bodyFusion || candidate.entryOrder ==
                             static_cast<uint64_t>(*previousEntryOrder) + 1);
      if ((!fragments.empty() && !adjacent && !bodyFusion) ||
          functions.contains(candidate.function))
        flush();
      fragments.push_back(candidate.fragment);
      functions.insert(candidate.function);
      previousOrder = candidate.order;
      previousEntryOrder = candidate.entryOrder;
    }
    flush();
  }
  if (bodyFusion) {
    CombinationalFusionAnalysis combinational(design, provenance,
                                              /*symbols=*/nullptr);
    using CohortKey = std::pair<uint64_t, Attribute>;
    llvm::MapVector<CohortKey, SmallVector<int64_t>> continuousByScope;
    llvm::SmallDenseSet<Operation *> seen;
    for (auto [index, attribute] : llvm::enumerate(nodes)) {
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
      if (!fragment ||
          fragment.getTier() != schedule::ComputeTierKind::Native ||
          (fragment.getAction() != schedule::ComputeActionKind::SuspendChange &&
           fragment.getAction() != schedule::ComputeActionKind::SuspendAny))
        continue;
      sim::SimFuncOp function = lookupFunction(fragment.getFunction());
      bool combinationalBody =
          !primitiveOnly && function &&
          function.getEntryKind() == sim::EntryKind::AlwaysComb &&
          entirelyNative.lookup(function.getOperation()) &&
          combinational.analyze(function, provenance).has_value();
      if (!function || seen.contains(function.getOperation()) ||
          (!combinationalBody &&
           !isStraightLineContinuous(function,
                                     isBodyEligible(function, primitiveOnly),
                                     primitiveOnly, provenance)) ||
          (primitiveOnly &&
           (!::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
                function) ||
            !entirelyNative.lookup(function.getOperation()))))
        continue;
      seen.insert(function.getOperation());
      std::optional<uint64_t> instanceScope = getInstanceScope(function);
      if ((evalBodyFusion || primitiveOnly || combinationalBody) &&
          !instanceScope) {
        ++rejectedActors;
        continue;
      }
      auto resume = resumeTargets.find(static_cast<int64_t>(index));
      // Primitive cohorts may share a conservative convergence group solely
      // because bit-sliced drivers touch one packed descriptor. The generated
      // kernel runs its members in order (a stateful one through its dirty
      // mask), so every forward sensitivity edge is met within one activation;
      // materialization rejects every backward edge, and therefore any
      // internal cycle, while cross-chunk edges remain visible to the outer
      // convergence schedule. Keep the older acyclic-only profitability rule
      // for general actors.
      if (resume == resumeTargets.end() ||
          (!primitiveOnly && !combinationalBody &&
           !acyclicActive.contains(resume->second)))
        continue;
      Attribute primitive =
          primitiveOnly
              ? ::talos::schedule::get<::talos::schedule::Field::PrimitiveName>(
                    function)
              : Attribute{};
      if (combinationalBody)
        primitive = function.getEntryKindAttr();
      continuousByScope[{evalBodyFusion || primitiveOnly || combinationalBody
                             ? *instanceScope
                             : 0,
                         primitive}]
          .push_back(static_cast<int64_t>(index));
    }
    // A straight-line kernel keeps the union of its waits. A switch
    // output can change from its control independently of the data driver
    // (28.7-9), so its watch must stay live. Keep a driver and a reader
    // of that output in separate kernels to avoid a self-waking kernel.
    // A component has just one set of sensitivity edges, so the source of
    // an edge need not be the driver in this kernel. Check the actual ranges
    // of the kernel's drives and watches, including reversed port aliases.
    DenseSet<StringAttr> switchWriters, switchReaders;
    if (!design.getOps<sim::SimPassSwitchDeclOp>().empty()) {
      analysis::NetConnectivityAnalysis ports(design);
      struct Terminals {
        DenseMap<uint64_t, analysis::Ranges> ranges;
        DenseSet<std::pair<uint64_t, uint64_t>> visited;

        void add(const analysis::NetConnectivityAnalysis &ports, uint64_t net,
                 uint64_t low, uint64_t width) {
          ranges[net].push_back({net, low, width});
          auto bits = ports.getConnectedBits();
          auto first = llvm::lower_bound(bits, analysis::NetBit{net, low});
          for (auto it = first;
               it != bits.end() && it->net == net && it->offset - low < width;
               ++it) {
            auto aliases = ports.getComponent(*it);
            auto root = aliases.front();
            if (visited.insert({root.net, root.offset}).second)
              for (auto bit : aliases)
                ranges[bit.net].push_back({bit.net, bit.offset, 1});
          }
        }

        bool overlaps(schedule::ComputeEffectAttr effect) const {
          if (effect.getResource() == schedule::ComputeResourceKind::Unknown)
            return true;
          if (effect.getResource() != schedule::ComputeResourceKind::Net)
            return false;
          if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
            return true;
          auto found = ranges.find(effect.getDescriptor());
          if (found == ranges.end())
            return false;
          if (effect.getDynamic() || !effect.getWidth())
            return true;
          auto run = llvm::upper_bound(found->second, effect.getLow(),
                                       [](uint64_t low, analysis::Range r) {
                                         return low < r.low + r.width;
                                       });
          return run != found->second.end() &&
                 (run->low <= effect.getLow() ||
                  run->low - effect.getLow() < effect.getWidth());
        }
      } inputs, outputs;
      for (auto pass : design.getOps<sim::SimPassSwitchDeclOp>()) {
        auto &rhs = sim::isDirectedSwitch(pass) ? inputs : outputs;
        uint64_t low = pass.getRhsOffset();
        if (pass.getRhsReversed())
          low -= pass.getWidth() - 1;
        outputs.add(ports, pass.getLhsNetId(), pass.getLhsOffset(),
                    pass.getWidth());
        rhs.add(ports, pass.getRhsNetId(), low, pass.getWidth());
      }
      for (auto *terminals : {&inputs, &outputs})
        for (auto &ranges : llvm::make_second_range(terminals->ranges))
          analysis::normalize(ranges);
      for (Attribute attribute : nodes) {
        auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
        if (!fragment)
          continue;
        auto name = fragment.getFunction().getAttr();
        for (auto effect :
             fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
          using Kind = schedule::ComputeEffectKind;
          if (effect.getEffect() == Kind::Watch && outputs.overlaps(effect))
            switchReaders.insert(name);
          if ((effect.getEffect() == Kind::Drive ||
               effect.getEffect() == Kind::Write) &&
              (outputs.overlaps(effect) || inputs.overlaps(effect)))
            switchWriters.insert(name);
        }
      }
    }
    Sensitivities sensitivityTargets;
    bool costSwitchLoads = !primitiveOnly && !switchReaders.empty();
    DenseMap<StringAttr, Attribute> wakes;
    bool haveRankedCohort =
        llvm::any_of(continuousByScope, [](const auto &entry) {
          return isa_and_nonnull<sim::EntryKindAttr>(entry.first.second) &&
                 entry.second.size() >= 2;
        });
    if (haveRankedCohort || costSwitchLoads)
      for (Attribute attribute : graph.getEdges()) {
        auto edge = cast<schedule::ComputeEdgeAttr>(attribute);
        if (edge.getKind() != schedule::ComputeEdgeKind::Sensitivity)
          continue;
        auto source =
            cast<schedule::ComputeFragmentAttr>(nodes[edge.getSource()]);
        auto target =
            cast<schedule::ComputeFragmentAttr>(nodes[edge.getTarget()]);
        sensitivityTargets[source.getFunction().getAttr()].push_back(
            target.getFunction().getAttr());
      }
    // The exact-sensitivity cohorts tell us which switch drivers wake
    // together. This is only a cost estimate: keep every original watch.
    if (costSwitchLoads)
      for (const auto &[key, candidates] : bySensitivity) {
        for (const auto &candidate : candidates) {
          auto fragment =
              cast<schedule::ComputeFragmentAttr>(nodes[candidate.fragment]);
          auto name = fragment.getFunction().getAttr();
          if (!switchWriters.contains(name))
            continue;
          auto found = sensitivityTargets.find(name);
          if (found == sensitivityTargets.end())
            continue;
          for (StringAttr target : found->second)
            if (switchReaders.contains(target)) {
              auto [it, inserted] = wakes.try_emplace(target, std::get<0>(key));
              if (!inserted && it->second != std::get<0>(key))
                it->second = {};
            }
        }
      }
    auto addGroup = [&](ArrayRef<int64_t> group) {
      if (group.size() < 2)
        return;
      fusions.push_back(schedule::ComputeFusionAttr::get(
          design.getContext(), id++,
          DenseI64ArrayAttr::get(design.getContext(), group), false, false,
          {}));
      ++plannedFusions;
    };
    for (auto &[key, continuous] : continuousByScope) {
      llvm::sort(continuous, [&](int64_t lhs, int64_t rhs) {
        return std::tie(scheduleOrder[resumeTargets.lookup(lhs)], lhs) <
               std::tie(scheduleOrder[resumeTargets.lookup(rhs)], rhs);
      });
      auto inlineLimit =
          ::talos::schedule::get<::talos::schedule::Field::MaxInlineOps>(
              module);
      uint64_t budget = inlineLimit ? inlineLimit.getUInt() : 5000;
      bool rankedCombinational =
          isa_and_nonnull<sim::EntryKindAttr>(key.second);
      DenseMap<StringAttr, size_t> order;
      if (rankedCombinational)
        for (auto [index, member] : llvm::enumerate(continuous))
          order[cast<schedule::ComputeFragmentAttr>(nodes[member])
                    .getFunction()
                    .getAttr()] = index;
      for (size_t offset = 0; offset < continuous.size();) {
        size_t count = std::min<size_t>(maxStraightLineMembers,
                                        continuous.size() - offset);
        if (!switchReaders.empty() && !switchWriters.empty()) {
          bool reads = false, writes = false;
          for (size_t i = 0; i < count; ++i) {
            auto name = cast<schedule::ComputeFragmentAttr>(
                            nodes[continuous[offset + i]])
                            .getFunction()
                            .getAttr();
            bool reader = switchReaders.contains(name);
            bool writer = switchWriters.contains(name);
            if ((reads && writer) || (writes && reader)) {
              count = i;
              break;
            }
            reads |= reader;
            writes |= writer;
          }
        }
        if (rankedCombinational) {
          uint64_t cost = 0;
          for (size_t index = 0; index < count; ++index) {
            auto fragment = cast<schedule::ComputeFragmentAttr>(
                nodes[continuous[offset + index]]);
            // Cut a backward edge at a shared-loop boundary instead of
            // excluding every actor in a conservative SCC. Each resulting
            // kernel is forward-only; inter-kernel feedback remains ordinary
            // publication/reactivation under the same event loop.
            bool backward = false;
            for (StringAttr target :
                 sensitivityTargets[fragment.getFunction().getAttr()]) {
              auto found = order.find(target);
              backward |= found != order.end() && found->second >= offset &&
                          found->second <= offset + index;
            }
            uint64_t next = analysis::getSimulationOperationCost(
                lookupFunction(fragment.getFunction()).getOperation());
            if (backward || (budget && next > budget - cost)) {
              count = std::max<size_t>(1, index);
              break;
            }
            if (budget)
              cost += next;
          }
        }
        ArrayRef<int64_t> chunk =
            ArrayRef<int64_t>(continuous).slice(offset, count);
        offset += count;
        if (chunk.size() < 2)
          continue;
        if (costSwitchLoads && !rankedCombinational) {
          auto levels = splitSwitchLoads(chunk, nodes, switchReaders, wakes,
                                         sensitivityTargets);
          if (!levels.empty()) {
            for (auto &level : levels)
              addGroup(level);
            continue;
          }
        }
        addGroup(chunk);
      }
    }
  }
  if (!fusions.empty())
    schedule::set(design, metadataName,
                  ArrayAttr::get(design.getContext(), fusions));
  // Local cohort fusion is the only Tier-1 coarsening that does not require
  // whole-design admission, so its planned membership is the figure that
  // decides whether a design is losing Tier-1 work to admission or to fusion.
  // Report the distribution, not just the pass timing.
  if (native::has<native::DebugTiming>(module)) {
    uint64_t members = 0;
    size_t largest = 0;
    for (Attribute attribute : fusions) {
      size_t size =
          cast<schedule::ComputeFusionAttr>(attribute).getFragments().size();
      members += size;
      largest = std::max(largest, size);
    }
    llvm::errs() << "talos fusion planning:" << " body=" << bodyFusion
                 << " primitive=" << primitiveOnly
                 << " eval_body=" << evalBodyFusion
                 << " groups=" << fusions.size() << " members=" << members
                 << " largest=" << largest
                 << " rejected_actors=" << rejectedActors.getValue() << '\n';
  }
}

} // namespace
} // namespace talos
