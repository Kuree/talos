//===- SpecializeStaticStateNBA.cpp - Plan static state/NBA specialization ===//

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Analysis/StaticSpecializationAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"

#include "llvm/ADT/DenseSet.h"

#include <map>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMSPECIALIZESTATICSTATENBAPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"

namespace {

struct Dependency {
  bool read = false;
  bool write = false;
};

static bool realSpansOverlapRange(ArrayRef<sim::RealFieldSpan> spans,
                                  uint64_t baseOffset, uint64_t low,
                                  uint64_t width) {
  if (width == 0)
    return true;
  uint64_t rangeEnd = low <= UINT64_MAX - width ? low + width : UINT64_MAX;
  for (size_t index = 0; index < spans.size();) {
    const sim::RealFieldSpan &span = spans[index];
    if (span.bitWidth == 0) {
      size_t childCount = static_cast<size_t>(span.bitOffset);
      if (childCount == 0 || childCount > spans.size() - (index + 1))
        return true;
      ArrayRef<sim::RealFieldSpan> children =
          spans.slice(index + 1, childCount);
      index += 1 + childCount;
      if (span.repeatCount == 0 || rangeEnd <= baseOffset)
        continue;
      if (span.repeatCount == 1 || span.bitStride == 0) {
        if (realSpansOverlapRange(children, baseOffset, low, width))
          return true;
        continue;
      }
      uint64_t first = low > baseOffset ? (low - baseOffset) / span.bitStride
                                        : 0;
      if (first >= span.repeatCount)
        continue;
      uint64_t startK = first > 0 ? first - 1 : 0;
      uint64_t maxK = std::min<uint64_t>(span.repeatCount - 1, first + 1);
      for (uint64_t k = startK; k <= maxK; ++k) {
        if (k > (UINT64_MAX - baseOffset) / span.bitStride)
          return true;
        if (realSpansOverlapRange(children, baseOffset + k * span.bitStride,
                                  low, width))
          return true;
      }
      continue;
    }
    ++index;
    if (span.repeatCount == 0)
      continue;
    if (span.bitOffset > UINT64_MAX - baseOffset)
      return true;
    uint64_t start = baseOffset + span.bitOffset;
    if (span.bitWidth > UINT64_MAX - start)
      return true;
    if (span.repeatCount == 1 || span.bitStride == 0) {
      if (start < rangeEnd && low < start + span.bitWidth)
        return true;
      continue;
    }
    uint64_t leafEnd0 = start + span.bitWidth;
    uint64_t iteration =
        leafEnd0 <= low ? (low - leafEnd0) / span.bitStride + 1 : 0;
    if (iteration >= span.repeatCount)
      continue;
    if (iteration > (UINT64_MAX - start) / span.bitStride)
      continue;
    if (start + iteration * span.bitStride < rangeEnd)
      return true;
  }
  return false;
}

class TalosSimSpecializeStaticStateNBAPass
    : public impl::TalosSimSpecializeStaticStateNBAPassBase<
          TalosSimSpecializeStaticStateNBAPass> {
public:
  using Base::Base;
  void runOnOperation() override;
};

void TalosSimSpecializeStaticStateNBAPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
  if (!graph) {
    design.emitOpError(
        "static specialization requires a verified compute graph");
    return signalPassFailure();
  }
  if (maxPackedWidth == 0 ||
      maxPackedWidth > schedule::metadata::maxDirectStaticStateBits) {
    design.emitOpError("max-packed-width must be in the range 1 through 64");
    return signalPassFailure();
  }
  analysis::SimulationVPIAnalysis vpi =
      analysis::SimulationVPIAnalysis::compute(design);

  Builder builder(design.getContext());
  llvm::SmallDenseSet<uint64_t, 8> overrideRoots;
  bool guardAllRoots = false;
  auto resolveStorageRoot = [&](Value value) -> std::optional<uint64_t> {
    llvm::SmallDenseSet<Value, 8> visited;
    while (value && visited.insert(value).second) {
      if (auto argument = dyn_cast<BlockArgument>(value)) {
        auto function =
            dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
        if (!function || argument.getOwner() != &function.getBody().front())
          return std::nullopt;
        auto descriptor = function.getArgAttrOfType<IntegerAttr>(
            argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
        if (!descriptor || descriptor.getValue().isNegative() ||
            descriptor.getValue().getBitWidth() > 64)
          return std::nullopt;
        return descriptor.getValue().getZExtValue();
      }
      Operation *definition = value.getDefiningOp();
      if (auto storage = dyn_cast_or_null<sim::SimContextStorageOp>(definition))
        return storage.getId();
      if (auto view = dyn_cast_or_null<sim::SimRefExtractOp>(definition))
        value = view.getInput();
      else if (auto view =
                   dyn_cast_or_null<sim::SimRefDynExtractOp>(definition))
        value = view.getInput();
      else if (auto view =
                   dyn_cast_or_null<sim::SimRefSubelementOp>(definition))
        value = view.getInput();
      else if (auto view =
                   dyn_cast_or_null<sim::SimRefArrayElementOp>(definition))
        value = view.getInput();
      else
        return std::nullopt;
    }
    return std::nullopt;
  };
  design.walk([&](Operation *operation) {
    Value target;
    if (auto override = dyn_cast<sim::SimOverrideOp>(operation))
      target = override.getTarget();
    else if (auto release = dyn_cast<sim::SimReleaseOverrideOp>(operation))
      target = release.getTarget();
    else
      return;
    if (!isa<sim::RefType>(target.getType()))
      return;
    if (std::optional<uint64_t> descriptor = resolveStorageRoot(target))
      overrideRoots.insert(*descriptor);
    else
      guardAllRoots = true;
  });

  // IEEE 1800-2023 4.6(b), 10.4.2 (Example 6): delayed and immediate
  // NBAs due in the same slot must retain their execution order, including
  // assignments from different processes. Static accumulators commit before
  // the runtime queue and have no sequence relative to an older delayed NBA.
  // Keep every writer of such a root in the ordered runtime queue. Excluding
  // the root here also covers bytecode's static-site specialization.
  llvm::SmallDenseSet<uint64_t, 8> delayedNBARoots;
  bool unknownDelayedNBARoot = false;
  // IEEE 1800-2023 6.12, 9.4.2: a real/shortreal NBA compares values
  // numerically at commit. Keep roots on the ordered runtime queue when a
  // real-bearing NBA writes them and any real bit of that root may be observed
  // (by a watch, force/override, dump/monitor, or VPI), so overlapping
  // whole/partial writes stay ordered (4.6(b), 10.4.2), while unwatched real
  // roots and structs whose only watched sibling is non-real retain static NBA
  // specialization.
  llvm::SmallDenseSet<uint64_t, 8> realNBAWrittenRoots;
  llvm::SmallDenseSet<uint64_t, 8> realNBARoots;
  bool unknownRealNBARoot = false;
  bool observeAllReal = vpi.allowsRead() || vpi.requiresPublicationGuards() ||
                        guardAllRoots;
  design.walk([&](Operation *operation) {
    if (isa<sim::SimDumpVarsOp, sim::SimDumpPortsOp, sim::SimDynamicOverrideOp,
            sim::SimMonitorRegisterOp, sim::SimPowerNBAOp,
            sim::SimPowerNBAViewOp, sim::SimProceduralPathRegisterOp>(
            operation)) {
      observeAllReal = true;
      return;
    }
    auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation);
    if (!enqueue || !isa<sim::RefType>(enqueue.getDestination().getType()))
      return;
    bool delayed = static_cast<bool>(enqueue.getDelay());
    bool hasReal = sim::containsRealType(enqueue.getValue().getType());
    if (!delayed && !hasReal)
      return;
    auto descriptor = resolveStorageRoot(enqueue.getDestination());
    if (delayed) {
      if (descriptor)
        delayedNBARoots.insert(*descriptor);
      else
        unknownDelayedNBARoot = true;
    }
    if (hasReal) {
      if (!descriptor)
        unknownRealNBARoot = true;
      else if (enqueue.getClockingOutputAttr())
        realNBARoots.insert(*descriptor);
      else
        realNBAWrittenRoots.insert(*descriptor);
    }
  });
  // The delay of a module path has the same effect (30.4, 30.5).
  design.walk([&](sim::SimRefStoreInertialPathOp store) {
    if (!store.getNonblocking())
      return;
    if (auto descriptor = resolveStorageRoot(store.getReference()))
      delayedNBARoots.insert(*descriptor);
    else
      unknownDelayedNBARoot = true;
  });

  llvm::SmallDenseSet<uint64_t, 16> stateEligible;
  // Roots that hold a managed handle (a string, container or class object),
  // or whose handles are unknown. A staged NBA value of one would be no
  // collector root until its commit; the runtime NBA queue roots it.
  llvm::SmallDenseSet<uint64_t, 16> managedStorage;
  DenseMap<uint64_t, unsigned> storageRootWidths;
  DenseMap<uint64_t, Type> storageRootTypes;
  SmallVector<sim::SimStorageDeclOp> storages;
  for (sim::SimStorageDeclOp storage :
       design.getBody().front().getOps<sim::SimStorageDeclOp>()) {
    storages.push_back(storage);
    storageRootTypes.try_emplace(storage.getId(), storage.getType());
    std::optional<unsigned> storageWidth =
        analysis::getSimulationStorageBitWidth(storage.getType());
    if (storageWidth)
      storageRootWidths.try_emplace(storage.getId(), *storageWidth);
    // The policy limits one generated packed access, not the containing
    // storage root.  Fixed slices of a wide register file still have constant
    // offsets and are independently eligible for direct plane access.
    SmallVector<uint64_t, 2> managedRoots;
    bool unmanaged =
        sim::getManagedHandleOffsets(storage.getType(), managedRoots) &&
        managedRoots.empty();
    if (!unmanaged)
      managedStorage.insert(storage.getId());
    bool supported = storageWidth && *storageWidth != 0 && unmanaged &&
                     !isa<FloatType>(storage.getType());
    if (supported)
      stateEligible.insert(storage.getId());
    else if (missedRemarks)
      storage.emitRemark("direct static state specialization requires a fixed "
                         "packed integer or logic root");
  }

  if (!realNBAWrittenRoots.empty()) {
    DenseMap<uint64_t, SmallVector<std::pair<uint64_t, uint64_t>, 4>>
        watchedRanges;
    if (!observeAllReal) {
      for (Attribute node : graph.getNodes()) {
        auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
        if (!fragment)
          continue;
        for (Attribute effectAttribute : fragment.getEffects()) {
          auto effect = cast<schedule::ComputeEffectAttr>(effectAttribute);
          if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
            continue;
          if (effect.getResource() == schedule::ComputeResourceKind::Unknown) {
            observeAllReal = true;
            break;
          }
          if (effect.getResource() != schedule::ComputeResourceKind::Storage)
            continue;
          if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
              effect.getDynamic() || effect.getDeferred()) {
            observeAllReal = true;
            break;
          }
          watchedRanges[effect.getDescriptor()].push_back(
              {effect.getLow(), effect.getWidth()});
        }
        if (observeAllReal)
          break;
      }
    }
    for (uint64_t descriptor : realNBAWrittenRoots) {
      if (observeAllReal || overrideRoots.contains(descriptor)) {
        realNBARoots.insert(descriptor);
        continue;
      }
      auto watched = watchedRanges.find(descriptor);
      if (watched == watchedRanges.end())
        continue;
      Type type = storageRootTypes.lookup(descriptor);
      SmallVector<sim::RealFieldSpan, 4> spans;
      if (!type || !sim::collectRealFieldSpans(type, spans) || spans.empty() ||
          llvm::any_of(watched->second, [&](auto range) {
            return realSpansOverlapRange(spans, 0, range.first, range.second);
          }))
        realNBARoots.insert(descriptor);
    }
  }

  // A commit with no single root other than a clocking-block drive may write
  // any root out of order, so no root is planned beside it.
  llvm::DenseSet<int64_t> clockingDriveSites =
      analysis::collectClockingDriveSites(design);
  bool unrootedNBACommit = llvm::any_of(graph.getNodes(), [&](Attribute node) {
    auto commit = dyn_cast<schedule::ComputeNBACommitAttr>(node);
    return commit && analysis::isUnrootedNBACommit(commit, clockingDriveSites);
  });
  llvm::SmallDenseSet<uint64_t, 16> nbaEligible;
  SmallVector<int64_t> nbaRoots;
  for (Attribute node : graph.getNodes()) {
    auto commit = dyn_cast<schedule::ComputeNBACommitAttr>(node);
    if (!commit)
      continue;
    schedule::ComputeEffectAttr effect = commit.getEffect();
    if (effect.getResource() != schedule::ComputeResourceKind::Storage ||
        effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
        effect.getDynamic() || effect.getDeferred() || unknownDelayedNBARoot ||
        unknownRealNBARoot || unrootedNBACommit ||
        delayedNBARoots.contains(effect.getDescriptor()) ||
        realNBARoots.contains(effect.getDescriptor()) ||
        managedStorage.contains(effect.getDescriptor()) ||
        !storageRootWidths.contains(effect.getDescriptor()) ||
        !commit.getFrontierSites().empty()) {
      if (missedRemarks)
        design.emitRemark("NBA commit root remains on the generic frontier");
      continue;
    }
    if (!nbaEligible.insert(effect.getDescriptor()).second) {
      design.emitOpError(
          "verified compute graph contains duplicate static NBA roots");
      return signalPassFailure();
    }
    if (effect.getDescriptor() > static_cast<uint64_t>(INT64_MAX)) {
      design.emitOpError(
          "static NBA root identity exceeds the metadata representation");
      return signalPassFailure();
    }
    nbaRoots.push_back(static_cast<int64_t>(effect.getDescriptor()));
  }

  // IEEE 1800-2023 38.32: the only writer of a delay cell, vpi_put_delays,
  // stores the runtime and the generated planes together, and no SystemVerilog
  // or VPI name reaches a cell, so no put, force or release (38.34, 10.6.2)
  // leaves its generated plane stale: its loads need no publication guard.
  llvm::DenseSet<uint64_t> delayCells = sim::collectVPIDelayCellStorages(design);
  SmallVector<Attribute> roots;
  for (sim::SimStorageDeclOp storage : storages) {
    bool stateSpecialized = stateEligible.contains(storage.getId());
    auto width = storageRootWidths.find(storage.getId());
    bool guarded = stateSpecialized && !delayCells.contains(storage.getId()) &&
                   !sim::has<sim::metadata::SdfDelayCell>(storage) &&
                   (vpi.requiresPublicationGuards() || guardAllRoots ||
                    overrideRoots.contains(storage.getId()));
    roots.push_back(schedule::StaticStateRootAttr::get(
        design.getContext(), storage.getId(),
        width == storageRootWidths.end() ? 0 : width->second,
        stateSpecialized && !guarded, guarded,
        nbaEligible.contains(storage.getId())));
  }

  using DependencyKey = std::pair<std::string, uint64_t>;
  std::map<DependencyKey, Dependency> dependencies;
  for (Attribute node : graph.getNodes()) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    for (Attribute effectAttribute : fragment.getEffects()) {
      auto effect = cast<schedule::ComputeEffectAttr>(effectAttribute);
      if (effect.getResource() != schedule::ComputeResourceKind::Storage ||
          effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
          effect.getDynamic() || effect.getDeferred() ||
          !stateEligible.contains(effect.getDescriptor()))
        continue;
      Dependency &dependency = dependencies[{
          fragment.getFunction().getValue().str(), effect.getDescriptor()}];
      switch (effect.getEffect()) {
      case schedule::ComputeEffectKind::Read:
      case schedule::ComputeEffectKind::Watch:
        dependency.read = true;
        break;
      case schedule::ComputeEffectKind::Write:
      case schedule::ComputeEffectKind::NBA:
        dependency.write = true;
        break;
      default:
        break;
      }
    }
  }

  SmallVector<Attribute> actorRoots;
  for (auto &[key, dependency] : dependencies)
    actorRoots.push_back(schedule::StaticActorRootAttr::get(
        design.getContext(),
        FlatSymbolRefAttr::get(design.getContext(), key.first), key.second,
        dependency.read, dependency.write));

  auto plan = schedule::StaticSpecializationAttr::get(
      design.getContext(), schedule::metadata::schemaVersion, maxPackedWidth,
      graph, builder.getArrayAttr(roots), builder.getArrayAttr(actorRoots),
      builder.getDenseI64ArrayAttr(nbaRoots));
  ::talos::schedule::set<schedule::metadata::staticSpecialization>(design,
                                                                   plan);
}

} // namespace
} // namespace talos
