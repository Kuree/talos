//===- NBAConditionAnalysis.cpp - Conditions over NBA targets -------------===//

#include "talos/Analysis/NBAConditionAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include <algorithm>
#include <optional>

using namespace mlir;

namespace talos::analysis {
namespace {

using Effect = schedule::ComputeEffectKind;
using Resource = schedule::ComputeResourceKind;

/// A variable, net or named event. Class properties and elements of dynamic
/// containers have no declaration of their own; all of them are one root, since
/// the runtime alone assigns them, in order.
using Root = std::pair<Resource, uint64_t>;
constexpr Root objects{Resource::Object, 0};

/// Every bit that an effect may reach. Unless `exact` is set, it reaches some
/// of them only, as with a variable index.
struct Bits {
  uint64_t low = 0, end = UINT64_MAX;
  bool exact = false;

  bool mayMeet(Bits other) const { return low < other.end && other.low < end; }
  bool mustCover(Bits other) const {
    return exact && low <= other.low && end >= other.end;
  }
};
/// All that either may reach.
Bits join(Bits a, Bits b) {
  return {std::min(a.low, b.low), std::max(a.end, b.end)};
}

/// Nothing if the effect does not say what it reaches.
std::optional<std::pair<Root, Bits>>
locate(schedule::ComputeEffectAttr effect) {
  if (effect.getResource() == Resource::Object)
    return std::pair(objects, Bits{});
  if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
      (effect.getResource() != Resource::Storage &&
       effect.getResource() != Resource::Net &&
       effect.getResource() != Resource::Event))
    return std::nullopt;
  Bits bits;
  if (!effect.getDynamic() && effect.getWidth() &&
      effect.getWidth() <= UINT64_MAX - effect.getLow())
    bits = {effect.getLow(), effect.getLow() + effect.getWidth(),
            /*exact=*/true};
  return std::pair(Root(effect.getResource(), effect.getDescriptor()), bits);
}

bool isNonblocking(schedule::ComputeEffectAttr effect) {
  return effect.getEffect() == Effect::NBA ||
         (effect.getEffect() == Effect::Trigger && effect.getDeferred());
}

class ConditionTargets {
public:
  ConditionTargets(sim::SimDesignOp design, ArrayAttr nodes) {
    for (Attribute fragment : nodes)
      if (auto node = dyn_cast<schedule::ComputeFragmentAttr>(fragment))
        for (auto effect :
             node.getEffects().getAsRange<schedule::ComputeEffectAttr>())
          if (isNonblocking(effect)) {
            any = true;
            if (auto target = locate(effect))
              assigned[target->first].push_back(target->second);
            else if (effect.getEffect() == Effect::Trigger)
              unknownTrigger = true;
            else
              unknownTarget = true;
          }
    sim::forEachDesignOp(
        design, [&](sim::SimFuncOp function) { recordCopy(function); });
  }

  /// Whether the condition of the wait with these effects depends on two
  /// nonblocking assignments. The reads of the condition and of the event
  /// expression have the trigger `event`; other reads of the block took place
  /// before the wait.
  bool dependOnTwo(ArrayAttr effects) const {
    if (!any)
      return false;
    llvm::MapVector<Root, SmallVector<Bits, 2>> reads;
    bool tests = false, unknown = false;
    for (auto effect : effects.getAsRange<schedule::ComputeEffectAttr>()) {
      const bool condition =
          effect.getEffect() == Effect::Read &&
          effect.getTrigger() == schedule::ComputeTriggerKind::Event;
      if (!condition && effect.getEffect() != Effect::Watch)
        continue;
      tests |= condition;
      // An automatic variable is never the target (IEEE 1800-2023 10.4.2).
      if (effect.getResource() == Resource::Local)
        continue;
      auto read = locate(effect);
      unknown |= !read || !addSources(read->first, read->second, reads);
    }
    if (!tests || unknown)
      return tests;
    unsigned targets = 0;
    for (const auto &[root, bits] : reads)
      targets += countTargets(root, bits);
    return targets > 1;
  }

private:
  /// A port connection or continuous assignment with one source. One with
  /// several is a process of its own, which may run after the last update
  /// (IEEE 1800-2023 4.7). A place that has no name may be the only source, or
  /// any variable at all as the destination.
  void recordCopy(sim::SimFuncOp function) {
    const sim::EntryKind kind = function.getEntryKind();
    ArrayAttr summary = function.getEffectSummaryAttr();
    if (!summary || (kind != sim::EntryKind::PortInput &&
                     kind != sim::EntryKind::PortOutput &&
                     kind != sim::EntryKind::Continuous))
      return;
    std::optional<Root> staticSource;
    llvm::MapVector<Root, Bits> sources;
    bool unknownSource = false, unknownDestination = false;
    llvm::SmallSetVector<Root, 2> destinations;
    for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
      const bool reads = effect.getEffect() == Effect::Read;
      const bool writes = effect.getEffect() == Effect::Write ||
                          effect.getEffect() == Effect::Drive;
      if ((!reads && !writes) || effect.getResource() == Resource::Local)
        continue;
      auto place = locate(effect);
      if (!place)
        (writes ? unknownDestination : unknownSource) = true;
      else if (writes)
        destinations.insert(place->first);
      else {
        if (!effect.getDynamic()) {
          if (staticSource && *staticSource != place->first)
            return;
          staticSource = place->first;
        }
        auto [it, inserted] = sources.try_emplace(place->first, place->second);
        if (!inserted)
          it->second = join(it->second, place->second);
      }
    }
    if (sources.empty() && !unknownSource)
      return;
    unknownCopy |= unknownDestination;
    for (Root destination : destinations) {
      if (unknownSource)
        unknownSources.insert(destination);
      else
        for (const auto &source : sources)
          copies[destination].push_back(source);
    }
  }

  /// Adds `root` and what it is a copy of, of that all bits that are copied.
  /// Fails if it may be a copy of something without a name.
  bool addSources(Root root, Bits bits,
                  llvm::MapVector<Root, SmallVector<Bits, 2>> &reads) const {
    reads[root].push_back(bits);
    llvm::SmallDenseSet<Root, 4> visited{root};
    SmallVector<Root, 4> pending{root};
    while (!pending.empty()) {
      const Root copy = pending.pop_back_val();
      if (unknownCopy || unknownSources.contains(copy))
        return false;
      auto sources = copies.find(copy);
      if (sources == copies.end())
        continue;
      for (const auto &[source, copied] : sources->second) {
        reads[source].push_back(copied);
        if (visited.insert(source).second)
          pending.push_back(source);
      }
    }
    return true;
  }

  /// How many updates the read can tell apart: 0, 1, or 2 for more than one.
  /// Two assignments to parts of one variable are two updates as well, but not
  /// two assignments that both write all that is read.
  unsigned countTargets(Root root, ArrayRef<Bits> reads) const {
    Bits read = reads.front();
    for (Bits bits : reads.drop_front())
      read = join(read, bits);
    const bool event = root.first == Resource::Event;
    const bool hasParts = !event && root != objects && read.end - read.low > 1;
    unsigned count = 0;
    // The event may be a property of an object as well.
    if ((!event && unknownTarget) ||
        ((event || root == objects) && unknownTrigger)) {
      if (hasParts)
        return 2;
      count = 1;
    }
    auto writes = assigned.find(root);
    if (writes == assigned.end())
      return count;
    for (Bits write : writes->second) {
      if (!write.mayMeet(read))
        continue;
      if (hasParts && !write.mustCover(read))
        return 2;
      count = 1;
    }
    return count;
  }

  bool any = false, unknownTarget = false, unknownTrigger = false;
  /// Whether some variable, not known which, is a copy of another.
  bool unknownCopy = false;
  DenseMap<Root, SmallVector<Bits, 2>> assigned;
  DenseMap<Root, SmallVector<std::pair<Root, Bits>, 1>> copies;
  /// Copies of something that has no name.
  DenseSet<Root> unknownSources;
};

} // namespace

NBAConditionAnalysis::NBAConditionAnalysis(sim::SimDesignOp design) {
  auto graph =
      design ? schedule::getComputeGraph(design) : schedule::ComputeGraphAttr{};
  if (!graph)
    return;
  graphKnown = true;
  const ConditionTargets targets(design, graph.getNodes());
  for (Attribute attribute : graph.getNodes())
    if (auto node = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
        node && targets.dependOnTwo(node.getEffects()))
      conditions.push_back({node.getFunction().getValue(), node.getBlock()});
}

} // namespace talos::analysis
