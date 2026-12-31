//===- DesignBytecodeNets.cpp - Bytecode net resolution -----------------===//

#include "DesignBytecodeNets.h"
#include "ComputedWaits.h"
#include "DesignBytecodeLogic.h"
#include "NativeWriterScope.h"
#include "OverrideWords.h"
#include "ProcessObservers.h"
#include "ProcessPacking.h"
#include "ProcessShared.h"
#include "ProcessValidation.h"
#include "RuntimeInternal.h"

#include "talos/Runtime/StrengthResolution.h"
#include "talos/Runtime/TimingPathDelays.h"

#include <algorithm>
#include <cstdlib>
#include <deque>
#include <map>
#include <new>
#include <numeric>
#include <queue>
#include <unordered_map>
#include <unordered_set>

// The input of a MOS device is a separate signal (28.7). Sample it at
// the sending end, keeping the nodes of the conducting paths with it. Node
// numbers in a sample are local: two paths through the same net at different
// times can carry different values. A bidirectional channel (28.8) instead
// shares a single record for each physical node of the channel.
struct SwitchNetRecord {
  struct Device {
    uint32_t source;
    uint8_t definiteReduction;
    uint8_t possibleReduction;
    bool directed = false;
    bool operator==(const Device &other) const {
      return source == other.source &&
             definiteReduction == other.definiteReduction &&
             possibleReduction == other.possibleReduction &&
             directed == other.directed;
    }
  };
  struct Node {
    uint32_t index;
    std::vector<uint16_t> drives;
    std::vector<Device> inputs;
    bool operator==(const Node &other) const {
      return index == other.index && drives == other.drives &&
             inputs == other.inputs;
    }
  };
  using Sample = std::vector<Node>;
  // Only reciprocal links exchange records. The revision distinguishes
  // updates of that same channel node, never different forward paths.
  uint64_t version = 0;
  std::vector<Device> incoming;
  std::vector<uint32_t> contacts;
  Sample sample;
};

enum class BytecodeWordRunForm : uint8_t {
  StrongWire,
  WiredAnd,
  WiredOr,
  MultiStrength,
};

struct DriverWordMember {
  uint64_t baseOffset = 0;
  int8_t step = 1;
  bool fourState = true;
  uint64_t netBegin = 0;
  uint64_t netWidth = 0;
};

struct DriverWordContribution {
  uint64_t baseOffset = 0;
  int8_t step = 1;
  uint8_t strength0 = 6;
  uint8_t strength1 = 6;
};

struct DriverWordRun {
  uint64_t driverOffset = 0;
  uint64_t width = 0;
  uint8_t resolution = 0;
  BytecodeWordRunForm form = BytecodeWordRunForm::StrongWire;
  uint8_t activeLevels = 0;
  bool supplyDominated = false;
  std::vector<DriverWordMember> members;
  std::vector<DriverWordContribution> contributions;
};

struct DriverWordPlan {
  std::vector<DriverWordRun> runs;
};

namespace talos::designbytecode {

using talos::runtime::combineStrengthRanges;
using talos::runtime::implicitNetStrength;
using talos::runtime::strengthBit;
using talos::runtime::strengthCount;

// The strength level that remains of `level` behind one pass device.
static int reduceThroughPass(int level, bool resistive) {
  // Table 28-8.
  static constexpr std::array<int, 8> resistiveReduction = {
      0, // high impedance
      1, // small capacitor -> small capacitor
      1, // medium capacitor -> small capacitor
      2, // weak drive -> medium capacitor
      2, // large capacitor -> medium capacitor
      3, // pull drive -> weak drive
      5, // strong drive -> pull drive
      5, // supply drive -> pull drive
  };
  return resistive ? resistiveReduction[level] : std::min(level, 6);
}

// IEEE 1800-2017 28.13 and 28.14: a nonresistive bidirectional pass switch
// limits supply to strong, while a resistive switch applies Table 28-8. Apply
// the transfer pointwise because an ambiguous value is represented as a range
// on the signed strength scale.
static uint16_t propagateThroughPass(uint16_t strengths,
                                     uint8_t resistiveEdges) {
  // Four resistive crossings are enough to reach the fixed small strength for
  // every non-high-impedance input.
  uint16_t propagated = 0;
  for (int strength = -7; strength <= 7; ++strength) {
    if ((strengths & strengthBit(strength)) == 0)
      continue;
    int sign = strength < 0 ? -1 : 1;
    int magnitude = std::abs(strength);
    if (resistiveEdges == 0)
      magnitude = reduceThroughPass(magnitude, false);
    for (uint8_t edge = 0; edge != resistiveEdges; ++edge)
      magnitude = reduceThroughPass(magnitude, true);
    propagated |= strengthBit(sign * magnitude);
  }
  return propagated;
}

// A source reached through a pass component contributes the strengths that
// survive its definite path, joined with those of a possible path whose
// switch control is unknown. Reduction 5 marks a path that does not conduct.
static uint16_t propagateFromRemote(uint16_t strengths, uint8_t resistiveEdges,
                                    uint8_t possibleResistiveEdges) {
  uint16_t possible = propagateThroughPass(strengths, possibleResistiveEdges);
  if (resistiveEdges == 5)
    return possible | strengthBit(0);
  strengths = propagateThroughPass(strengths, resistiveEdges);
  if (possibleResistiveEdges < resistiveEdges)
    strengths |= possible;
  return strengths;
}

static uint8_t decodeDriverStrength(uint32_t flags, unsigned shift) {
  uint32_t encoded = (flags >> shift) & 0xf;
  // Strength metadata predates executable strength resolution. Preserve the
  // old encoding as the LRM default strong drive.
  return encoded == 0 ? 6 : static_cast<uint8_t>(encoded - 1);
}

static uint8_t decodeChargeStrength(uint32_t flags) {
  switch ((flags >> 7) & 3) {
  case 0: // Legacy/default trireg descriptors use medium charge.
  case 2:
    return 2;
  case 1:
    return 1;
  case 3:
    return 4;
  }
  return 2;
}

bool appendSignalEvent(talos_rt_context *context, uint64_t bitOffset,
                       bool oldValue, bool oldUnknown, bool newValue,
                       bool newUnknown, bool evaluateComputedObservers = true) {
  return talos_rt_append_signal_event_unlocked(context, bitOffset, oldValue,
                                               oldUnknown, newValue, newUnknown,
                                               evaluateComputedObservers);
}

static bool rebuildPassComponent(NetPassComponent &component) {
  size_t count = component.roots.size();
  if (count != 0 && count > SIZE_MAX / count)
    return false;
  size_t matrixSize = count * count;
  if (component.definiteNonresistive.size() != matrixSize ||
      component.definiteResistive.size() != matrixSize ||
      component.possibleNonresistive.size() != matrixSize ||
      component.possibleResistive.size() != matrixSize)
    return false;
  auto close = [&](const std::vector<uint32_t> &nonresistive,
                   const std::vector<uint32_t> &resistive,
                   std::vector<uint8_t> &result) {
    result.assign(matrixSize, uint8_t{5});
    for (size_t lhs = 0; lhs != count; ++lhs) {
      result[lhs * count + lhs] = 0;
      for (size_t rhs = 0; rhs != count; ++rhs) {
        size_t slot = lhs * count + rhs;
        if (nonresistive[slot] != 0)
          result[slot] = 0;
        else if (resistive[slot] != 0)
          result[slot] = 1;
      }
    }
    // Five is the unreachable sentinel; four resistive crossings already
    // reach Table 28-8's fixed point. This dense closure is intentionally
    // component-local and contains no device-list walk.
    for (size_t through = 0; through != count; ++through) {
      if (component.endsClosure(through))
        continue;
      for (size_t lhs = 0; lhs != count; ++lhs) {
        uint8_t left = result[lhs * count + through];
        if (left == 5)
          continue;
        for (size_t rhs = 0; rhs != count; ++rhs) {
          uint8_t right = result[through * count + rhs];
          if (right == 5)
            continue;
          uint8_t candidate =
              static_cast<uint8_t>(std::min<unsigned>(4, left + right));
          result[lhs * count + rhs] =
              std::min(result[lhs * count + rhs], candidate);
        }
      }
    }
  };
  close(component.definiteNonresistive, component.definiteResistive,
        component.reductions);
  close(component.possibleNonresistive, component.possibleResistive,
        component.possibleReductions);
  component.incoming.assign(count, {});
  component.conductsOut.assign(count, 0);
  for (size_t target = 0; target != count; ++target)
    for (size_t source = 0; source != count; ++source) {
      size_t slot = target * count + source;
      auto direct = [&](const std::vector<uint32_t> &nonresistive,
                        const std::vector<uint32_t> &resistive) -> uint8_t {
        return nonresistive[slot] != 0 ? 0 : resistive[slot] != 0 ? 1 : 5;
      };
      uint8_t possible =
          direct(component.possibleNonresistive, component.possibleResistive);
      if (target != source && possible != 5) {
        size_t revSlot = source * count + target;
        bool directed = component.possibleNonresistive[revSlot] == 0 &&
                        component.possibleResistive[revSlot] == 0;
        component.conductsOut[source] = 1;
        component.incoming[target].push_back(
            {static_cast<uint32_t>(source),
             direct(component.definiteNonresistive,
                    component.definiteResistive),
             possible, directed});
      }
    }
  component.reachableSources.assign(count, {});
  for (size_t target = 0; target != count; ++target)
    for (size_t source = 0; source != count; ++source) {
      size_t slot = target * count + source;
      if (component.possibleReductions[slot] == 5)
        continue;
      component.reachableSources[target].push_back(
          {static_cast<uint32_t>(source), component.reductions[slot],
           component.possibleReductions[slot]});
    }
  return true;
}

// Finds the loops of the devices of a component in which `component.delayed`
// marks a net (Tarjan's algorithm, without recursion).
static void findSwitchLoops(NetPassComponent &component) {
  const size_t count = component.roots.size();
  constexpr uint32_t unseen = UINT32_MAX;
  std::vector<uint32_t> order(count, unseen), low(count, 0), size;
  std::vector<uint32_t> open;
  std::vector<std::pair<uint32_t, uint32_t>> walk;
  component.loops.assign(count, unseen);
  uint32_t next = 0;
  auto enter = [&](uint32_t net) {
    order[net] = low[net] = next++;
    open.push_back(net);
    walk.push_back({net, 0});
  };
  for (uint32_t first = 0; first != count; ++first) {
    if (order[first] != unseen)
      continue;
    enter(first);
    while (!walk.empty()) {
      auto &[net, source] = walk.back();
      if (source != count) {
        uint32_t into = source++;
        size_t slot = size_t{net} * count + into;
        if (!component.possibleNonresistive[slot] &&
            !component.possibleResistive[slot])
          continue;
        if (order[into] == unseen)
          enter(into);
        else if (component.loops[into] == unseen)
          low[net] = std::min(low[net], order[into]);
        continue;
      }
      const uint32_t done = net;
      walk.pop_back();
      if (!walk.empty())
        low[walk.back().first] = std::min(low[walk.back().first], low[done]);
      if (low[done] != order[done])
        continue;
      uint32_t member;
      size.push_back(0);
      do {
        member = open.back();
        open.pop_back();
        component.loops[member] = static_cast<uint32_t>(size.size() - 1);
        ++size.back();
      } while (member != done);
    }
  }
  for (size_t index = 0; index != count; ++index)
    component.hasDelayedLoop |=
        component.delayed[index] && size[component.loops[index]] != 1;
}

// With one drive on the only delayed net, a signal that comes back to
// that net can only be its own drive (28.8, 28.12.1, 28.16). Check the
// entire component, including devices that are currently off.
static std::optional<uint32_t>
singleDelayedSource(const NetAliasCache &cache, const NetPassComponent &pass) {
  std::optional<uint32_t> source;
  for (uint32_t i = 0; i != pass.roots.size(); ++i) {
    uint64_t root = pass.roots[i];
    if (cache.resolutionByRoot.at(root) != 0 ||
        cache.delayedMosByDestination.count(root))
      return std::nullopt;
    auto drivers = cache.driverBits.at(root);
    if (pass.delayed[i]) {
      if (source || drivers.size() != 1)
        return std::nullopt;
      source = i;
    } else if (!drivers.empty()) {
      return std::nullopt;
    }
  }
  return source;
}

// With just one delay there is only one value in flight. The scalar
// strength suffices until another drive can reach that net and affect what
// it passes back (28.8, 28.12.1, 28.16).
static std::optional<uint32_t> drivenBoundary(const NetAliasCache &cache,
                                              const NetPassComponent &pass) {
  if (std::count(pass.delayed.begin(), pass.delayed.end(), 1) != 1)
    return std::nullopt;
  auto index = std::find(pass.delayed.begin(), pass.delayed.end(), 1) -
               pass.delayed.begin();
  uint64_t root = pass.roots[index];
  uint8_t kind = cache.resolutionByRoot.at(root);
  if (kind != 0 && kind != 9)
    return std::nullopt;
  // Another trireg in the component can share charge or out-drive a weaker
  // local driver; keep full switch-network resolution in that case (6.6.4.1).
  for (uint32_t i = 0; i != pass.roots.size(); ++i)
    if (i != index && cache.resolutionByRoot.at(pass.roots[i]) == 9)
      return std::nullopt;
  if (cache.driverBits.at(root).size() == 1 &&
      !cache.delayedMosByDestination.count(root))
    return index;
  return std::nullopt;
}

static void configureDelayedComponent(NetAliasCache &cache,
                                      NetPassComponent &pass) {
  if (pass.paths)
    return;
  findSwitchLoops(pass);
  pass.singleDelayedSource.reset();
  pass.drivenBoundary.reset();
  if (!pass.hasDelayedLoop)
    return;
  pass.singleDelayedSource = singleDelayedSource(cache, pass);
  if (pass.singleDelayedSource)
    return;
  cache.hasDelayedLoops = true;
  pass.drivenBoundary = drivenBoundary(cache, pass);
}

static std::optional<std::pair<uint64_t, uint64_t>>
portDominance(ConnectivityRecord connection, uint64_t bit) {
  constexpr uint8_t reversed = 1, hasDominance = 2, rhsDominates = 4;
  constexpr uint8_t passSwitch = 8;
  if ((connection.flags & (hasDominance | passSwitch)) != hasDominance)
    return std::nullopt;
  uint64_t lhs = connection.lhsOffset + bit;
  uint64_t rhs = (connection.flags & reversed) ? connection.rhsOffset - bit
                                               : connection.rhsOffset + bit;
  return (connection.flags & rhsDominates) ? std::pair{lhs, rhs}
                                           : std::pair{rhs, lhs};
}

NetAliasCache *getNetAliasCache(const Image &image, talos_rt_context *context) {
  if (context->netAliases.execution == context->execution)
    return &context->netAliases;
  NetAliasCache cache;
  cache.execution = context->execution;
  std::vector<CaptureRecord> nets;
  std::vector<CaptureRecord> drivers;
  std::vector<uint8_t> netResolution;
  for (uint64_t index = 0; index != image.stateDescriptorCount; ++index) {
    CaptureRecord record = captureAt(image, index);
    if (record.function == kNetStateDescriptor) {
      nets.push_back(record);
      // Only a delayed net carries per-bit delays (empty: no delay).
      std::vector<std::optional<std::array<uint64_t, 3>>> propagationDelays;
      bool bitwiseDelay = (record.argument & (uint32_t{1} << 4)) != 0;
      if ((record.argument & (uint32_t{1} << 3)) != 0) {
        propagationDelays.resize(record.planeSize);
        const uint8_t *encoded =
            image.data + image.constants + record.unknownOffset;
        for (uint64_t bit = 0; bit != record.planeSize; ++bit) {
          const uint8_t *triple = encoded + (bitwiseDelay ? bit * 24 : 0);
          uint64_t rise = read64(triple);
          if (rise == UINT64_MAX)
            continue;
          propagationDelays[bit] = std::array<uint64_t, 3>{
              rise, read64(triple + 8), read64(triple + 16)};
        }
      }
      cache.nets.push_back(
          {record.valueOffset, record.valueOffset, record.planeSize,
           (record.argument & 1) != 0, std::move(propagationDelays),
           (record.argument & runtime::userDefinedNetFlag) != 0});
      uint8_t resolution = decodeNetResolution(record.argument);
      if (resolution == 1)
        resolution = 0; // tri and wire have identical resolution.
      netResolution.push_back(resolution);
      if (resolution == 9)
        for (uint64_t bit = 0; bit != record.planeSize; ++bit) {
          cache.chargeStrengthByBit.emplace(
              record.valueOffset + bit, decodeChargeStrength(record.argument));
          if (uint32_t capacity = (record.argument >> 16) & 0x1ff)
            cache.chargeCapacityByBit.emplace(
                record.valueOffset + bit, static_cast<uint8_t>(capacity - 1));
        }
    } else if (record.function == kDriverStateDescriptor) {
      bool isHighBank = false;
      uint64_t pairedLowOffset = UINT64_MAX;
      if ((record.argument & (uint32_t{1} << 11)) != 0 && !drivers.empty()) {
        const CaptureRecord &low = drivers.back();
        cache.strengthDriverPairs.push_back(
            {low.valueOffset, record.valueOffset, record.planeSize,
             decodeDriverStrength(low.argument, 3),
             decodeDriverStrength(low.argument, 7),
             decodeDriverStrength(record.argument, 3),
             decodeDriverStrength(record.argument, 7)});
        isHighBank = true;
        pairedLowOffset = low.valueOffset;
      }
      drivers.push_back(record);
      NetAliasRange driver;
      driver.valueOffset = record.valueOffset;
      driver.targetOffset = record.unknownOffset;
      driver.width = record.planeSize;
      driver.fourState = true;
      driver.mirrorsNet =
          (record.argument & TALOS_RT_DB_DRIVER_MIRRORS_NET) != 0;
      driver.isStrengthPairHighBank = isHighBank;
      driver.pairedLowOffset = pairedLowOffset;
      cache.hasMirrorDrivers |= driver.mirrorsNet;
      cache.drivers.push_back(std::move(driver));
    }
  }

  // Net records are sorted and disjoint (validateImage), so every net bit
  // has a dense index; the component tables below are vectors over it.
  auto components = std::make_shared<NetComponentIndex>();
  const NetBitIndex *netIndex = &components->bits;
  components->bits.assign(cache.nets);
  cache.components = components;
  uint64_t netBits = netIndex->size();
  if (netBits > std::numeric_limits<size_t>::max() / sizeof(uint64_t))
    talos_rt_out_of_memory();
  std::vector<uint64_t> bitByIndex(netBits);
  std::vector<uint8_t> resolutionByIndex(netBits);
  {
    uint64_t at = 0;
    for (size_t net = 0; net != nets.size(); ++net)
      for (uint64_t bit = 0; bit != nets[net].planeSize; ++bit, ++at) {
        bitByIndex[at] = nets[net].valueOffset + bit;
        resolutionByIndex[at] = netResolution[net];
      }
  }
  // Union by smallest index, which is also the smallest bit: a component's
  // root is its lowest member bit.
  std::vector<uint64_t> parents(netBits);
  std::iota(parents.begin(), parents.end(), uint64_t{0});
  auto findIndexRoot = [&](uint64_t index) {
    uint64_t root = index;
    while (parents[root] != root)
      root = parents[root];
    while (parents[index] != index) {
      uint64_t next = parents[index];
      parents[index] = root;
      index = next;
    }
    return root;
  };
  std::vector<std::pair<uint64_t, uint64_t>> dominanceEdges;
  for (uint64_t index = 0; index != image.connectivityCount; ++index) {
    ConnectivityRecord connection = connectivityAt(image, index);
    if ((connection.flags & 8) != 0)
      continue;
    for (uint64_t bitIndex = 0; bitIndex != connection.width; ++bitIndex) {
      uint64_t lhs = connection.lhsOffset + bitIndex;
      uint64_t rhs = (connection.flags & 1) ? connection.rhsOffset - bitIndex
                                            : connection.rhsOffset + bitIndex;
      uint64_t lhsIndex = netIndex->find(lhs);
      uint64_t rhsIndex = netIndex->find(rhs);
      if (lhsIndex == UINT64_MAX || rhsIndex == UINT64_MAX)
        return nullptr;
      uint64_t lhsRoot = findIndexRoot(lhsIndex);
      uint64_t rhsRoot = findIndexRoot(rhsIndex);
      if (lhsRoot != rhsRoot)
        parents[std::max(lhsRoot, rhsRoot)] = std::min(lhsRoot, rhsRoot);
      if (auto dominance = portDominance(connection, bitIndex))
        dominanceEdges.push_back(*dominance);
    }
  }
  // The union-find root of an index is its component root's index.
  std::vector<std::pair<uint64_t, uint64_t>> memberEntries(netBits);
  std::vector<uint64_t> &rootByIndex = components->rootByIndex;
  rootByIndex.resize(netBits);
  for (uint64_t index = 0; index != netBits; ++index) {
    uint64_t rootIndex = findIndexRoot(index);
    rootByIndex[index] = bitByIndex[rootIndex];
    memberEntries[index] = {rootIndex, bitByIndex[index]};
  }
  cache.rootByBit.assign(components);
  cache.members.assign(components, memberEntries);
  memberEntries = {};
  // The dense index of `bit`'s component root.
  auto rootIndexOf = [&](uint64_t bit) {
    uint64_t index = netIndex->find(bit);
    if (index == UINT64_MAX)
      talosNetTableMissing();
    return findIndexRoot(index);
  };
  auto findRoot = [&](uint64_t bit) { return cache.rootByBit.at(bit); };
  for (uint64_t index = 0; index != image.connectivityCount; ++index) {
    ConnectivityRecord connection = connectivityAt(image, index);
    if ((connection.flags & 8) == 0)
      continue;
    for (uint64_t bitIndex = 0; bitIndex != connection.width; ++bitIndex) {
      uint64_t lhs = connection.lhsOffset + bitIndex;
      uint64_t rhs = (connection.flags & 1) ? connection.rhsOffset - bitIndex
                                            : connection.rhsOffset + bitIndex;
      uint64_t lhsRoot = cache.rootByBit.at(lhs);
      uint64_t rhsRoot = cache.rootByBit.at(rhs);
      bool resistive = (connection.flags & 16) != 0;
      bool controlled = (connection.flags & 32) != 0;
      bool directed = (connection.flags & 2) != 0;
      bool rhsToLhs = (connection.flags & 4) != 0;
      bool delayed = (connection.flags & 64) != 0;
      if (delayed) {
        uint64_t key = cache.delayedMosEdges.size();
        uint64_t sourceRoot = rhsToLhs ? rhsRoot : lhsRoot;
        uint64_t destinationRoot = rhsToLhs ? lhsRoot : rhsRoot;
        NetDelayedMosEdge edge{key,
                               connection.tailReserved,
                               sourceRoot,
                               destinationRoot,
                               resistive,
                               rhsToLhs ? lhs : rhs,
                               rhsToLhs ? rhs : lhs};
        if (!cache.delayedMosEdges.emplace(key, edge).second)
          return nullptr;
        cache.delayedMosByControl[connection.tailReserved].push_back(key);
        cache.delayedMosBySource[sourceRoot].push_back(key);
        cache.delayedMosByDestination[destinationRoot].push_back(key);
        context->delayedMosContributions.try_emplace(key, strengthBit(0));
        continue;
      }
      cache.passNeighbors[lhsRoot].push_back({rhsRoot, connection.tailReserved,
                                              resistive, controlled, directed,
                                              !directed || rhsToLhs, lhs, rhs});
      cache.passNeighbors[rhsRoot].push_back({lhsRoot, connection.tailReserved,
                                              resistive, controlled, directed,
                                              !directed || !rhsToLhs, rhs, lhs});
    }
  }
  std::unordered_map<uint64_t, uint64_t> passParents;
  auto findPassRoot = [&](uint64_t value) {
    passParents.try_emplace(value, value);
    uint64_t root = value;
    while (passParents[root] != root)
      root = passParents[root];
    while (passParents[value] != value) {
      uint64_t next = passParents[value];
      passParents[value] = root;
      value = next;
    }
    return root;
  };
  for (const auto &[root, neighbors] : cache.passNeighbors)
    for (const NetPassNeighbor &neighbor : neighbors) {
      uint64_t lhsRoot = findPassRoot(root);
      uint64_t rhsRoot = findPassRoot(neighbor.root);
      if (lhsRoot != rhsRoot)
        passParents[std::max(lhsRoot, rhsRoot)] = std::min(lhsRoot, rhsRoot);
    }
  for (const auto &[root, parent] : passParents) {
    uint64_t component = findPassRoot(root);
    cache.passComponentByRoot.emplace(root, component);
    cache.passComponents[component].roots.push_back(root);
  }
  std::unordered_set<uint64_t> delayedRoots;
  for (const NetAliasRange &net : cache.nets)
    for (uint64_t bit = 0; bit != net.propagationDelays.size(); ++bit)
      if (net.propagationDelays[bit] &&
          (*net.propagationDelays[bit] != std::array<uint64_t, 3>{} ||
           cache.chargeStrengthByBit.count(net.valueOffset + bit)))
        delayedRoots.insert(cache.rootByBit.at(net.valueOffset + bit));
  for (auto &[component, passComponent] : cache.passComponents) {
    std::vector<uint64_t> &roots = passComponent.roots;
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    if (!roots.empty() && roots.size() > SIZE_MAX / roots.size())
      return nullptr;
    size_t matrixSize = roots.size() * roots.size();
    passComponent.definiteNonresistive.assign(matrixSize, 0);
    passComponent.definiteResistive.assign(matrixSize, 0);
    passComponent.possibleNonresistive.assign(matrixSize, 0);
    passComponent.possibleResistive.assign(matrixSize, 0);
    std::unordered_map<uint64_t, size_t> rootIndex;
    for (size_t index = 0; index != roots.size(); ++index)
      rootIndex.emplace(roots[index], index);
    for (uint64_t lhsRoot : roots)
      for (const NetPassNeighbor &edge : cache.passNeighbors.at(lhsRoot)) {
        uint32_t lhs = static_cast<uint32_t>(rootIndex.at(lhsRoot));
        uint32_t rhs = static_cast<uint32_t>(rootIndex.at(edge.root));
        if ((edge.directed && !edge.receives) || (!edge.directed && lhs >= rhs))
          continue;
        size_t forward = static_cast<size_t>(lhs) * roots.size() + rhs;
        size_t reverse = static_cast<size_t>(rhs) * roots.size() + lhs;
        if (edge.controlled) {
          // State 3 is an initialization sentinel: the precomputed matrices
          // already model the IEEE x-control topology, but the roots have not
          // necessarily been resolved through it yet.
          cache.controlledPassStates.try_emplace(edge.passSwitchId, 3);
          cache.controlledPassEdges[edge.passSwitchId].push_back(
              {component, lhs, rhs, edge.resistive, edge.directed});
          auto &possible = edge.resistive ? passComponent.possibleResistive
                                          : passComponent.possibleNonresistive;
          ++possible[forward];
          if (!edge.directed)
            ++possible[reverse];
          continue;
        }
        auto &definite = edge.resistive ? passComponent.definiteResistive
                                        : passComponent.definiteNonresistive;
        auto &possible = edge.resistive ? passComponent.possibleResistive
                                        : passComponent.possibleNonresistive;
        ++definite[forward];
        if (!edge.directed)
          ++definite[reverse];
        ++possible[forward];
        if (!edge.directed)
          ++possible[reverse];
      }
    for (size_t index = 0; index != roots.size(); ++index)
      if (delayedRoots.count(roots[index])) {
        passComponent.delayed.resize(roots.size());
        passComponent.delayed[index] = 1;
        cache.delayedSwitchRoots.insert(roots[index]);
      }
  }
  // Assign a dense id to every non-user-defined root with a net delay,
  // independent of %v or VPI (IEEE 1800-2023 28.16). Designs without delayed
  // nets leave delayedRootIds empty and pay nothing.
  for (const NetAliasRange &net : cache.nets)
    for (uint64_t bit = 0; bit != net.propagationDelays.size(); ++bit)
      if (net.propagationDelays[bit] && !net.userDefined) {
        uint64_t root = cache.rootByBit.at(net.valueOffset + bit);
        if (cache.delayedRootIds.empty())
          cache.delayedRootIds.assign(netBits, UINT32_MAX);
        uint64_t at = components->rootIndex(root);
        if (at != UINT64_MAX && cache.delayedRootIds[at] == UINT32_MAX) {
          cache.delayedRootIds[at] =
              static_cast<uint32_t>(cache.delayedRootsList.size());
          cache.delayedRootsList.push_back(root);
        }
      }
  for (uint64_t root : cache.delayedRootsList)
    if (cache.delayedMosBySource.count(root))
      cache.delayedSwitchRoots.insert(root);
  {
    uint64_t driverBitCount = 0;
    for (const CaptureRecord &driver : drivers)
      driverBitCount += driver.planeSize;
    std::vector<std::pair<uint64_t, NetDriverBit>> driverEntries;
    driverEntries.reserve(driverBitCount);
    for (const CaptureRecord &driver : drivers) {
      uint8_t strength0 = decodeDriverStrength(driver.argument, 3);
      uint8_t strength1 = decodeDriverStrength(driver.argument, 7);
      bool mirrorsNet = (driver.argument & TALOS_RT_DB_DRIVER_MIRRORS_NET) != 0;
      for (uint64_t bit = 0; bit != driver.planeSize; ++bit)
        driverEntries.emplace_back(
            rootIndexOf(driver.unknownOffset + bit),
            NetDriverBit{driver.valueOffset + bit, driver.unknownOffset + bit,
                         strength0, strength1, mirrorsNet});
    }
    cache.driverBits.assign(components, driverEntries);
  }
  std::unordered_map<uint64_t, std::unordered_set<uint64_t>> dominatedByRoot;
  for (const auto &edge : dominanceEdges)
    dominatedByRoot[findRoot(edge.first)].insert(edge.first);
  auto resolutionOf = [&](uint64_t member) {
    return resolutionByIndex[netIndex->find(member)];
  };
  std::vector<uint8_t> rootResolution(netBits);
  for (uint64_t index = 0; index != netBits; ++index) {
    if (rootByIndex[index] != bitByIndex[index])
      continue;
    uint64_t root = bitByIndex[index];
    NetComponentMembers::Items component = cache.members.at(root);
    uint8_t resolution = resolutionOf(component.front());
    bool mixed =
        std::any_of(component.begin(), component.end(), [&](uint64_t member) {
          return resolutionOf(member) != resolution;
        });
    if (mixed) {
      // Legacy images omitted port dominance for their only supported mixed
      // topology. Uwire is intrinsically dominant over wire/tri.
      auto uwire = std::find_if(
          component.begin(), component.end(),
          [&](uint64_t member) { return resolutionOf(member) == 2; });
      if (uwire != component.end())
        resolution = 2;
      const auto &dominated = dominatedByRoot[root];
      auto winner = std::find_if(
          component.begin(), component.end(),
          [&](uint64_t member) { return !dominated.count(member); });
      if (!dominated.empty() && winner != component.end())
        resolution = resolutionOf(*winner);
    }
    rootResolution[index] = resolution;
  }
  cache.resolutionByRoot.assign(std::move(components), bitByIndex,
                                std::move(rootResolution));
  for (auto &[component, passComponent] : cache.passComponents) {
    const std::vector<uint64_t> &roots = passComponent.roots;
    if (!passComponent.delayed.empty())
      configureDelayedComponent(cache, passComponent);
    if (!rebuildPassComponent(passComponent))
      return nullptr;
    auto isWiredOrTrireg = [&](uint64_t root) {
      uint8_t resolution = cache.resolutionByRoot.at(root);
      return resolution == 3 || resolution == 4 || resolution == 9;
    };
    auto isResistive = [](uint32_t devices) { return devices != 0; };
    passComponent.resolvesPerNet =
        std::any_of(roots.begin(), roots.end(), isWiredOrTrireg) ||
        std::any_of(passComponent.possibleResistive.begin(),
                    passComponent.possibleResistive.end(), isResistive);
  }
  context->netAliases = std::move(cache);
  return &context->netAliases;
}

bool isComplementaryDriverPair(const Image &image, talos_rt_context *context,
                               uint64_t lowOffset, uint64_t highOffset,
                               uint64_t width) {
  if (width == 0)
    return false;
  NetAliasCache *cache = getNetAliasCache(image, context);
  if (!cache)
    return false;
  auto pair = std::upper_bound(
      cache->strengthDriverPairs.begin(), cache->strengthDriverPairs.end(),
      lowOffset, [](uint64_t offset, const NetStrengthDriverPairRange &range) {
        return offset < range.lowOffset;
      });
  if (pair == cache->strengthDriverPairs.begin())
    return false;
  --pair;
  if (lowOffset < pair->lowOffset || lowOffset - pair->lowOffset >= pair->width)
    return false;
  uint64_t local = lowOffset - pair->lowOffset;
  return width <= pair->width - local && highOffset == pair->highOffset + local;
}

static inline bool storeNetBits(talos_rt_context *context,
                                const std::vector<NetPublication> &publications,
                                bool &changed) {
  // The caller commits the whole component before any notifications.
  // A bound plan or unknown summary still needs per-bit promotion reports.
  // With a short or malformed mirror keep the exact failing write and prefix.
  uint64_t packEnd = 0;
  if (!context->nativeSchedulePlan && !context->nativeUnknownSummary) {
    if (context->nativeStateValue &&
        (context->nativeStateUnknown || context->twoState()))
      packEnd = context->nativeStateBitCount;
    else if (!context->nativeStateValue && !context->nativeStateUnknown &&
             !context->nativeStateBitCount)
      packEnd = UINT64_MAX;
  }
  for (size_t i = 0; i < publications.size();) {
    uint64_t start = publications[i].destination;
    uint64_t value = 0, unknown = 0;
    unsigned width = 0;
    do {
      const auto &bit = publications[i++];
      changed |= bit.oldValue != bit.value || bit.oldUnknown != bit.unknown;
      value |= uint64_t{bit.value} << width;
      unknown |= uint64_t{bit.unknown} << width;
      ++width;
    } while (width < 64 && i < publications.size() &&
             publications[i].destination < packEnd &&
             publications[i].destination == start + width);
    storePackedBits(context->stateValue, start, width, value);
    storePackedBits(context->stateUnknown, start, width, unknown);
    talos_rt_sync_native_state_range_unlocked(context, start, width);
    if (!storeNativeScheduleStateUnlocked(context, start, width, value,
                                          unknown))
      return false;
  }
  return true;
}

SnapshotCollection::SnapshotCollection(talos_rt_context *context, bool changed)
    : callbacks(context), context(context) {
  auto *events = context->exactEvents.get();
  if (!changed || !events || events->collectingSnapshotNotifications)
    return;
  if (events->flushingSnapshots || !events->snapshots.empty()) {
    context->schedulerStatus = TALOS_RT_INVALID_LIFECYCLE;
    return;
  }
  feature = events;
  feature->collectingSnapshotNotifications = true;
  feature->groupedExactSequence = 0;
  feature->snapshotOccurrences.clear();
}

SnapshotCollection::~SnapshotCollection() {
  if (!feature)
    return;
  feature->collectingSnapshotNotifications = false;
  feature->groupedExactSequence = 0;
  feature->snapshotOccurrences.clear();
  if (!feature->dispatchDepth && feature->registrations.empty() &&
      feature->snapshots.empty())
    context->exactEvents.reset();
}

bool SnapshotCollection::capture() {
  if (!feature || feature->snapshotOccurrences.empty())
    return true;
  auto occurrences = std::move(feature->snapshotOccurrences);
  return captureEventSnapshotsUnlocked(context, occurrences, nullptr);
}

static bool publishNetBitsImpl(talos_rt_context *context,
                               const NetAliasCache &cache,
                               std::vector<NetPublication> &publications,
                               bool &changed,
                               const std::vector<uint64_t> *quietRoots) {
  auto *feature = context->exactEvents.get();
  std::optional<SnapshotCollection> collection;
  // A callback on one alias can write another before its watch is captured.
  if ((feature && !feature->collectingSnapshotNotifications) ||
      (context->vpiState && publications.size() > 1)) {
    collection.emplace(
        context, !feature || std::any_of(publications.begin(),
                                         publications.end(), [](const auto &p) {
                                           return p.oldValue != p.value ||
                                                  p.oldUnknown != p.unknown;
                                         }));
    if (context->schedulerStatus != TALOS_RT_OK)
      return false;
  }
  std::sort(publications.begin(), publications.end(),
            [](const NetPublication &lhs, const NetPublication &rhs) {
              return lhs.destination < rhs.destination;
            });
  if (!storeNetBits(context, publications, changed))
    return false;
  // Equal stores still repair native mirrors above. There is no group to
  // notify, but an existing snapshot must still be invalidated. A destination
  // fitting a signed static offset also fits every covering registration,
  // so omitting the handle lookups cannot mask an unrepresentable offset.
  if (!changed && context->signalValueSnapshots.empty() &&
      !publications.empty() && publications.back().destination <= INT32_MAX)
    return context->schedulerStatus == TALOS_RT_OK;
  // Commit every logical alias first. Route occurrences by observer range so
  // each range is published and evaluated exactly once against the completed
  // component state.
  struct RoutedPublication {
    uint64_t observerHandle;
    uint64_t observerWidth;
    uint64_t signalHandle;
    size_t publicationIndex;
    bool changed;
  };
  std::vector<RoutedPublication> routed;
  routed.reserve(publications.size());
  for (size_t index = 0; index != publications.size(); ++index) {
    const NetPublication &publication = publications[index];
    if (quietRoots) {
      auto found = cache.rootByBit.find(publication.destination);
      if (found != cache.rootByBit.end() &&
          std::binary_search(quietRoots->begin(), quietRoots->end(),
                             found->second))
        continue;
    }
    bool different = publication.oldValue != publication.value ||
                     publication.oldUnknown != publication.unknown;
    // An equal bit cannot contribute an edge. It can still owe a snapshot
    // invalidation or an activity scope in a group that has other changes.
    if (!different && !context->saif && context->signalValueSnapshots.empty() &&
        publication.destination <= INT32_MAX)
      continue;
    uint64_t signalHandle = talos_rt_canonical_state_handle_unlocked(
        context, publication.destination, 1);
    if (signalHandle == UINT64_MAX)
      return false;
    uint64_t publicationHandle = publication.destination;
    uint64_t publicationWidth = 1;
    uint32_t staticID = 0;
    int64_t staticOffset = 0;
    if (decodeStaticHandle(signalHandle, staticID, staticOffset)) {
      auto state = context->nativeStaticStates.find(staticID);
      if (state == context->nativeStaticStates.end())
        return false;
      publicationHandle = encodeStaticHandle(staticID, 0);
      publicationWidth = state->second.bitWidth;
    } else {
      if (const NetAliasRange *net =
              cache.netContaining(publication.destination)) {
        publicationHandle = net->valueOffset;
        publicationWidth = net->width;
      }
    }
    talos_rt_invalidate_signal_snapshots_unlocked(context, signalHandle, 1);
    routed.push_back({publicationHandle, publicationWidth, signalHandle, index,
                      different});
  }
  auto before = [](const RoutedPublication &lhs, const RoutedPublication &rhs) {
    return std::tie(lhs.observerHandle, lhs.observerWidth) <
           std::tie(rhs.observerHandle, rhs.observerWidth);
  };
  if (!std::is_sorted(routed.begin(), routed.end(), before))
    std::stable_sort(routed.begin(), routed.end(), before);
  for (size_t groupBegin = 0; groupBegin != routed.size();) {
    size_t groupEnd = groupBegin + 1;
    while (groupEnd != routed.size() &&
           routed[groupEnd].observerHandle ==
               routed[groupBegin].observerHandle &&
           routed[groupEnd].observerWidth == routed[groupBegin].observerWidth)
      ++groupEnd;
    bool groupChanged = false;
    for (size_t index = groupBegin; index != groupEnd; ++index)
      groupChanged |= routed[index].changed;
    if (!groupChanged) {
      groupBegin = groupEnd;
      continue;
    }
    for (size_t index = groupBegin; index != groupEnd; ++index) {
      const RoutedPublication &route = routed[index];
      const NetPublication &publication = publications[route.publicationIndex];
      SAIFExecutionScope activity(context, publication.saifCause,
                                  SAIFExecutionScope::CurrentCause);
      if (!appendSignalEvent(context, route.signalHandle, publication.oldValue,
                             publication.oldUnknown, publication.value,
                             publication.unknown, false))
        return false;
    }
    if (!talos_rt_notify_observer_signal_unlocked(
            context, routed[groupBegin].observerHandle,
            routed[groupBegin].observerWidth))
      return false;
    groupBegin = groupEnd;
  }
  if (context->schedulerStatus != TALOS_RT_OK)
    return false;
  return !collection || collection->capture();
}

bool publishNetBits(talos_rt_context *context, const NetAliasCache &cache,
                    std::vector<NetPublication> &publications, bool &changed) {
  return publishNetBitsImpl(context, cache, publications, changed, nullptr);
}

void cancelNetBit(talos_rt_context *context, uint64_t destination) {
  // Resolution can run while the scheduler is applying a propagation-
  // delayed driver from this same vector. Marking the superseded net event
  // avoids invalidating the scheduler's current reference; barrier scans
  // ignore the tombstone and a later compaction removes it.
  if (context->schedulerApplyingNativeUpdate ||
      context->schedulerDrainingNBAQueues) {
    for (ScheduledNBA &update : context->scheduledNBAs)
      if (update.inertialNetBit == destination)
        update.cancelled = true;
  } else {
    context->scheduledNBAs.erase(
        std::remove_if(context->scheduledNBAs.begin(),
                       context->scheduledNBAs.end(),
                       [&](const ScheduledNBA &update) {
                         return update.inertialNetBit == destination;
                       }),
        context->scheduledNBAs.end());
  }
  context->inertialNetPending.erase(destination);
}

// One place decides which propagation delay applies to a net transition
// (IEEE 1800-2023 28.16 Table 28-9, 28.16.2).
static uint64_t selectNetDelay(const std::array<uint64_t, 3> &delays,
                               bool value, bool unknown, uint8_t resolution,
                               bool chargeDecay) {
  if (chargeDecay)
    return delays[2];
  if (!unknown)
    return delays[value ? 0 : 1];
  if (value)
    return delays[2];
  if (resolution == 9)
    return std::min(delays[0], delays[1]);
  return std::min({delays[0], delays[1], delays[2]});
}

// Schedules, keeps, replaces, or cancels the pending transition of a delayed
// net bit (IEEE 1800-2023 28.16, 28.16.2). Returns false only on runtime error.
// `outPending` receives the live pending entry if one remains after this call.
template <typename SampleDelay>
bool scheduleNetBit(talos_rt_context *context, uint64_t root,
                    uint64_t destination, bool currentValue,
                    bool currentUnknown, bool publishValue, bool publishUnknown,
                    bool delayValue, bool delayUnknown,
                    uint16_t targetStrengths, uint16_t deliveredStrengths,
                    uint32_t delayedId, bool compareStrength,
                    const std::array<uint64_t, 3> &defaultDelays,
                    uint8_t resolution, bool chargeDecay,
                    SampleDelay &&sampleDelay,
                    InertialNetPending **outPending = nullptr) {
  if (outPending)
    *outPending = nullptr;
  const bool valueStays =
      currentValue == publishValue && currentUnknown == publishUnknown;
  auto pending = context->inertialNetPending.find(destination);
  if (pending != context->inertialNetPending.end() &&
      pending->second.chargeDecay == chargeDecay &&
      pending->second.delayValue == delayValue &&
      pending->second.delayUnknown == delayUnknown) {
    // A value that waits arrives at the time that its own last change set
    // (10.3.3). A change of only the strength does not affect the propagation
    // delay (28.16); the value then arrives with the newest strength. On a net
    // that keeps its value the strength is what waits, and each new strength
    // takes the whole delay.
    if (chargeDecay || !compareStrength ||
        pending->second.switchStrengths == targetStrengths || !valueStays ||
        !(runtime::resolvedBit(deliveredStrengths) ==
          runtime::ResolvedBit{delayValue, delayUnknown})) {
      if (!chargeDecay && targetStrengths)
        pending->second.switchStrengths = targetStrengths;
      if (outPending)
        *outPending = &pending->second;
      return true;
    }
  }

  const bool strengthStays =
      !compareStrength || deliveredStrengths == targetStrengths;
  if (chargeDecay ? valueStays : (valueStays && strengthStays)) {
    if (context->saif && pending != context->inertialNetPending.end()) {
      uint8_t v = publishValue, u = publishUnknown;
      for (const auto &leading : context->scheduledNBAs)
        if (leading.inertialNetBit == destination && !leading.cancelled &&
            (leading.inlineValue != publishValue ||
             leading.inlineUnknown != publishUnknown))
          talos_rt_saif_reject_pulse_unlocked(context, leading, destination, 1,
                                              &v, &u);
    }
    if (pending != context->inertialNetPending.end())
      cancelNetBit(context, destination);
    return true;
  }

  const std::array<uint64_t, 3> *times = sampleDelay(defaultDelays);
  if (!times)
    return false;
  if (chargeDecay && (*times)[2] == UINT64_MAX) {
    if (pending != context->inertialNetPending.end())
      cancelNetBit(context, destination);
    return true;
  }

  if (context->nextSchedulerSequence == 0 ||
      context->nextSchedulerSequence == UINT64_MAX) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  uint64_t handle =
      talos_rt_canonical_state_handle_unlocked(context, destination, 1);
  if (handle == UINT64_MAX) {
    context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
    return false;
  }
  uint64_t delay =
      selectNetDelay(*times, delayValue, delayUnknown, resolution, chargeDecay);
  if (context->saifReferenceModel)
    delay = 0;
  ScheduledNBA update;
  if (context->saif) {
    update.saifCause = talos_rt_saif_capture_cause_unlocked(context);
    update.saifInputTime = context->schedulerTime;
  }
  update.sequence = UpdateOrder::withoutCaptures(context);
  update.dueTime = delay > UINT64_MAX - context->schedulerTime
                       ? UINT64_MAX
                       : context->schedulerTime + delay;
  if (pending != context->inertialNetPending.end())
    cancelNetBit(context, destination);
  update.execRegion = TALOS_RT_REGION_ACTIVE;
  // Native/generic execution binds compiler-emitted planes during startup.
  // Write those planes as the scheduled destination while applyNative also
  // maintains the canonical context image. Pure bytecode contexts have no
  // binding and use the canonical planes directly.
  update.valuePlane =
      context->nativeStateValue
          ? context->nativeStateValue
          : reinterpret_cast<uint8_t *>(context->stateValue.data());
  update.unknownPlane =
      context->nativeStateUnknown
          ? context->nativeStateUnknown
          : reinterpret_cast<uint8_t *>(context->stateUnknown.data());
  update.planeBitCount = context->execution->state_bit_count;
  update.bitOffset = handle;
  update.bitWidth = 1;
  update.inlinePacked = true;
  update.inlineValue = publishValue;
  update.inlineUnknown = publishUnknown;
  update.inertialNetBit = destination;
  update.inertialNetGroup = root;
  update.inertialNetChargeDecay = chargeDecay;
  if (context->saif && !valueStays)
    talos_rt_saif_event_issued_unlocked(context, update);
  uint64_t seq = update.sequence;
  context->enqueueNBA(std::move(update));
  auto [inserted, _] = context->inertialNetPending.emplace(
      destination, InertialNetPending{publishValue,
                                      publishUnknown,
                                      chargeDecay,
                                      delayValue,
                                      delayUnknown,
                                      targetStrengths,
                                      delayedId,
                                      seq,
                                      {},
                                      nullptr});
  if (outPending)
    *outPending = &inserted->second;
  return true;
}

// Queries and resolution must observe the same current state planes. A direct
// native schedule can own the published planes; dirty roots still use the
// canonical context state until their pending update is synchronized.
class DriverStateReader {
public:
  // SAIF and native formatting retain the original schedule selection
  // and bound-plane fallback. Neither needs VPI's additional validation.
  DriverStateReader(talos_rt_context *context, bool useNativeState,
                    bool useSchedulePlan)
      : context(context) {
    if (useSchedulePlan && context->nativeSchedulePlan && context->execution &&
        (context->nativeSchedulePlan->flags &
         TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE) != 0 &&
        !context->nativeScheduleDeoptimized &&
        context->nativeSchedulePlan->state_bit_count ==
            context->execution->state_bit_count &&
        context->nativeSchedulePlan->state_value &&
        context->nativeSchedulePlan->state_unknown) {
      usePlan(context->nativeSchedulePlan);
    } else if (useNativeState && context->execution &&
               context->nativeStateBitCount ==
                   context->execution->state_bit_count) {
      nativeValue = context->nativeStateValue;
      nativeUnknown = context->nativeStateUnknown;
      nativeBits = context->nativeStateBitCount;
    }
  }

  // VPI selects a validated plan at entry. It can have a null two-state
  // unknown plane and still needs the per-bit dirty checks below.
  DriverStateReader(talos_rt_context *context, bool useNativeState,
                    const talos_rt_native_schedule_plan *plan)
      : DriverStateReader(context, useNativeState, /*useSchedulePlan=*/false) {
    if (plan)
      usePlan(plan);
  }

  bool operator()(bool unknownPlane, uint64_t offset) const {
    const uint8_t *native = unknownPlane ? nativeUnknown : nativeValue;
    bool dirty = false;
    if (schedulePlanState && context->nativeScheduleDirtyRootsPresent) {
      for (const auto &[id, state] : context->nativeStaticStates) {
        if (offset < state.bitOffset ||
            offset - state.bitOffset >= state.bitWidth)
          continue;
        dirty = context->nativeScheduleTransientDirtyRoots.find(id) !=
                    context->nativeScheduleTransientDirtyRoots.end() ||
                context->nativeSchedulePersistentDirtyRoots.find(id) !=
                    context->nativeSchedulePersistentDirtyRoots.end();
        if (dirty)
          break;
      }
    }
    if (native && offset < nativeBits && !dirty)
      return (native[offset / 8] & static_cast<uint8_t>(1u << (offset % 8))) !=
             0;
    return bit(unknownPlane ? context->stateUnknown : context->stateValue,
               offset);
  }

private:
  void usePlan(const talos_rt_native_schedule_plan *plan) {
    nativeValue = plan->state_value;
    nativeUnknown = plan->state_unknown;
    nativeBits = plan->state_bit_count;
    schedulePlanState = true;
  }

  talos_rt_context *context;
  const uint8_t *nativeValue = nullptr;
  const uint8_t *nativeUnknown = nullptr;
  uint64_t nativeBits = 0;
  bool schedulePlanState = false;
};

static uint16_t driverStrengths(bool value, bool unknown, uint8_t strength0,
                                uint8_t strength1) {
  return runtime::driverBitStrengths(value, unknown, strength0, strength1);
}

// The strengths of a value stored at a trireg's declared charge magnitude.
static uint16_t storedChargeStrengths(bool value, bool unknown,
                                      uint8_t magnitude) {
  if (!unknown)
    return strengthBit(value ? magnitude : -static_cast<int>(magnitude));
  if (value)
    return strengthBit(0);
  uint16_t stored = 0;
  for (int point = -static_cast<int>(magnitude);
       point <= static_cast<int>(magnitude); ++point)
    stored |= strengthBit(point);
  return stored;
}

static uint16_t normalizeStrengthRange(uint16_t strengths) {
  unsigned first = 0;
  while (first != strengthCount && (strengths & (uint16_t{1} << first)) == 0)
    ++first;
  if (first == strengthCount)
    return strengthBit(0);
  unsigned last = strengthCount;
  while (last != first && (strengths & (uint16_t{1} << (last - 1))) == 0)
    --last;
  uint16_t range = 0;
  for (unsigned index = first; index != last; ++index)
    range |= uint16_t{1} << index;
  return range;
}

// Combines active drives with stored charge when high impedance is a possible
// active outcome (IEEE 1800-2023 6.6.4, 28.8, 28.12.2, 28.15.2).
static uint16_t combineActiveWithCharge(uint16_t active, uint16_t charge) {
  if (charge == strengthBit(0))
    return active;
  if (active == strengthBit(0))
    return charge;
  if ((active & strengthBit(0)) == 0)
    return active;
  bool hasNeg = (active & 0x007f) != 0;
  bool hasPos = (active & 0x7f00) != 0;
  // An X range (both negative and positive) already spans 0 as an interior
  // point; only an H ([0, hi]) or L ([lo, 0]) range has HiZ as an endpoint.
  if (hasNeg && hasPos)
    return active;
  int peak = 0;
  if (hasPos) {
    for (int level = 7; level != 0; --level)
      if ((active & strengthBit(level)) != 0) {
        peak = level;
        break;
      }
  } else {
    for (int level = 7; level != 0; --level)
      if ((active & strengthBit(-level)) != 0) {
        peak = -level;
        break;
      }
  }
  return normalizeStrengthRange(strengthBit(peak) | charge);
}

// Resolves one net of a network of pass devices. A pass device passes the
// resolved value of the net at its input (IEEE 1800-2023 28.7, 28.8, 28.13,
// 28.14), so a drive that a stronger one dominates there does not reach the
// output, even if both have the same strength behind the device: supply and
// strong drives are both strong behind a tran and pull behind an rtran.
//
// Unidirectional MOS switches (28.7) isolate their input from their output:
// the source cluster resolves completely (including wired logic and stored
// charge) before its resolved strength range passes across the MOS as an
// active drive. Within each bidirectional cluster, active drives settle from
// supply downwards and combine with stored charge whenever HiZ is possible.
// With `HasSides` a net can have two sides (SwitchRoutes::sameNet).
template <bool HasSides> class NetworkResolver {
public:
  NetworkResolver(const NetPassComponent &component, size_t target)
      : NetworkResolver(component.reachableSources[target].size()) {
    const auto &sources = component.reachableSources[target];
    auto localIndex = [&](uint32_t root) -> size_t {
      return std::lower_bound(
                 sources.begin(), sources.end(), root,
                 [](const NetPassComponent::ReachableSource &source,
                    uint32_t index) { return source.index < index; }) -
             sources.begin();
    };
    // The sources of a net include those of each net that conducts into it.
    for (size_t index = 0; index != sources.size(); ++index) {
      if (sources[index].index != target &&
          component.endsClosure(sources[index].index))
        continue;
      for (const NetPassComponent::ReachableSource &edge :
           component.incoming[sources[index].index])
        addDevice(localIndex(edge.index), index, edge.definiteReduction,
                  edge.possibleReduction, edge.directed);
    }
  }

  explicit NetworkResolver(size_t netCount) : nets(netCount) {}

  void addDevice(size_t source, size_t destination, uint8_t definiteReduction,
                 uint8_t possibleReduction, bool directed = false) {
    edges.push_back({static_cast<uint32_t>(destination),
                     std::exchange(nets[source].outgoing,
                                   static_cast<uint32_t>(edges.size())),
                     definiteReduction, possibleReduction, directed});
    hasDirected |= directed;
  }

  void setResolution(size_t net, uint8_t resolution) {
    nets[net].resolution = resolution;
    wiredAnd |= resolution == 3;
    wiredOr |= resolution == 4;
  }

  void addDrive(size_t net, uint16_t strengths) {
    if (strengths != strengthBit(0))
      nets[net].drives.push_back(strengths);
  }

  void addCharge(size_t net, uint16_t strengths, uint8_t level,
                 uint8_t capacity) {
    if (strengths != strengthBit(0)) {
      nets[net].charges.push_back({strengths, level, capacity});
      hasCharges = true;
    }
  }

  uint16_t resolve(size_t target, bool includeTargetChargeOnPureHiZ = false) {
    if (!hasDirected && !hasCharges) {
      for (size_t i = 0; i != nets.size(); ++i)
        for (uint16_t s : nets[i].drives)
          seedDrive(i, s);
      runActive(wiredAnd, wiredOr, nullptr);
      return activeOf(nets[target]);
    }
    return resolveLayered(target, includeTargetChargeOnPureHiZ);
  }

private:
  static constexpr uint32_t noEdge = UINT32_MAX;
  struct Edge {
    uint32_t net;
    uint32_t next;
    uint8_t definiteReduction;
    uint8_t possibleReduction;
    bool directed;
  };
  struct Charge {
    uint16_t strengths;
    uint8_t level;
    uint8_t capacity;
  };
  struct Net {
    uint32_t outgoing = noEdge;
    uint8_t resolution = 0;
    // The strongest possible and known drive of each value.
    std::array<int, 2> possible = {0, 0};
    std::array<int, 2> known = {0, 0};
    std::vector<uint16_t> drives;
    std::vector<Charge> charges;
  };

  static int pass(int level, uint8_t reduction) {
    if (HasSides && reduction == SwitchRoutes::sameNet)
      return level;
    return reduceThroughPass(level, reduction != 0);
  }

  static unsigned knownKind(int value) { return value; }
  static unsigned possibleKind(int value) { return 2 + value; }

  void push(int level, unsigned kind, size_t net) {
    if (level != 0)
      queues[level][kind].push_back(static_cast<uint32_t>(net));
  }

  void seedDrive(size_t net, uint16_t strengths) {
    bool possible[2] = {(strengths & 0x007f) != 0, (strengths & 0x7f00) != 0};
    bool known =
        (strengths & strengthBit(0)) == 0 && possible[0] != possible[1];
    for (int value = 0; value != 2; ++value) {
      if (!possible[value])
        continue;
      int lowest = 0, highest = 0;
      for (int level = 7; level != 0; --level)
        if ((strengths & strengthBit(value ? level : -level)) != 0) {
          highest = std::max(highest, level);
          lowest = level;
        }
      push(highest, possibleKind(value), net);
      if (known)
        push(lowest, knownKind(value), net);
    }
  }

  static uint16_t activeOf(const Net &net) {
    int zero = net.possible[0], one = net.possible[1];
    if (net.resolution == 3 && one == net.known[0])
      one = 0;
    if (net.resolution == 4 && zero == net.known[1])
      zero = 0;
    int first = zero ? -zero : net.known[1];
    int last = one ? one : -net.known[0];
    uint16_t strengths = 0;
    for (int strength = first; strength <= last; ++strength)
      strengths |= strengthBit(strength);
    return strengths;
  }

  void runActive(bool sccAnd, bool sccOr, const std::vector<uint8_t> *inScc) {
    // Wired logic decides between known drives of one level (28.12.4), so
    // those with the winning value settle first.
    std::array<unsigned, 4> order = {knownKind(0), knownKind(1),
                                     possibleKind(0), possibleKind(1)};
    if (sccOr)
      std::swap(order[0], order[1]);
    for (int level = 7; level != 0; --level)
      for (unsigned kind : order) {
        std::vector<uint32_t> &queue = queues[level][kind];
        for (size_t next = 0; next != queue.size(); ++next)
          settle(queue[next], level, kind, sccAnd, sccOr, inScc);
        queue.clear();
      }
  }

  void settle(uint32_t index, int level, unsigned kind, bool sccAnd, bool sccOr,
              const std::vector<uint8_t> *inScc) {
    Net &net = nets[index];
    int value = kind & 1;
    bool known = kind < 2;
    if (std::max(net.known[0], net.known[1]) > level ||
        (known ? net.known : net.possible)[value] != 0)
      return;
    // With both kinds of wired nets in one bidirectional cluster, neither
    // known value goes first; once known values at this level have settled, a
    // losing possible value is still dominated by the winning known value.
    if ((sccAnd != sccOr || !known) && net.known[!value] == level &&
        net.resolution == (value ? 3 : 4))
      return;
    if (known)
      net.known[value] = level;
    bool possible = net.possible[value] == 0;
    if (possible)
      net.possible[value] = level;
    for (uint32_t at = net.outgoing; at != noEdge; at = edges[at].next) {
      const Edge &edge = edges[at];
      if (inScc && !(*inScc)[edge.net])
        continue;
      if (possible)
        push(pass(level, edge.possibleReduction), possibleKind(value),
             edge.net);
      if (!known || edge.definiteReduction == 5)
        continue;
      int passed = pass(level, edge.definiteReduction);
      // Behind a switch a stronger drive of the other value may no longer be
      // the stronger one. Then this value is not certain there (28.12.2).
      if (net.possible[!value] > level &&
          pass(net.possible[!value], edge.possibleReduction) <= passed)
        continue;
      push(passed, knownKind(value), edge.net);
    }
  }

  uint16_t resolveLayered(size_t target, bool includeTargetChargeOnPureHiZ) {
    const size_t n = nets.size();
    std::vector<std::vector<uint32_t>> sccNodes;
    if (!hasDirected) {
      sccNodes.emplace_back(n);
      std::iota(sccNodes.back().begin(), sccNodes.back().end(), 0);
    } else {
      // Group nodes connected by bidirectional switches or sameNet links into
      // clusters; only unidirectional MOS edges separate clusters.
      std::vector<uint32_t> parent(n);
      std::iota(parent.begin(), parent.end(), 0);
      auto find = [&](uint32_t x) {
        while (parent[x] != x)
          x = parent[x] = parent[parent[x]];
        return x;
      };
      for (size_t u = 0; u != n; ++u)
        for (uint32_t e = nets[u].outgoing; e != noEdge; e = edges[e].next)
          if (!edges[e].directed) {
            uint32_t a = find(u), b = find(edges[e].net);
            if (a != b)
              parent[std::max(a, b)] = std::min(a, b);
          }
      std::vector<uint32_t> clusterOf(n), clusterId(n, noEdge);
      uint32_t clusterCount = 0;
      for (size_t u = 0; u != n; ++u) {
        uint32_t r = find(u);
        if (clusterId[r] == noEdge)
          clusterId[r] = clusterCount++;
        clusterOf[u] = clusterId[r];
      }
      std::vector<std::vector<uint32_t>> clusterMembers(clusterCount);
      std::vector<std::vector<uint32_t>> succ(clusterCount);
      for (size_t u = 0; u != n; ++u) {
        uint32_t cu = clusterOf[u];
        clusterMembers[cu].push_back(static_cast<uint32_t>(u));
        for (uint32_t e = nets[u].outgoing; e != noEdge; e = edges[e].next)
          if (edges[e].directed) {
            uint32_t cv = clusterOf[edges[e].net];
            if (cu != cv)
              succ[cu].push_back(cv);
          }
      }
      // Iterative Tarjan SCCs on the cluster graph; emitted in reverse
      // topological order (downstream before upstream).
      std::vector<uint32_t> dfn(clusterCount, noEdge), low(clusterCount, 0),
          stack;
      std::vector<uint8_t> onStack(clusterCount, 0);
      std::vector<std::pair<uint32_t, size_t>> call;
      uint32_t nextDfn = 0;
      for (uint32_t start = 0; start != clusterCount; ++start) {
        if (dfn[start] != noEdge)
          continue;
        dfn[start] = low[start] = nextDfn++;
        onStack[start] = 1;
        stack.push_back(start);
        call.push_back({start, 0});
        while (!call.empty()) {
          auto &[c, idx] = call.back();
          if (idx != succ[c].size()) {
            uint32_t w = succ[c][idx++];
            if (dfn[w] == noEdge) {
              dfn[w] = low[w] = nextDfn++;
              onStack[w] = 1;
              stack.push_back(w);
              call.push_back({w, 0});
            } else if (onStack[w]) {
              low[c] = std::min(low[c], dfn[w]);
            }
            continue;
          }
          uint32_t done = c;
          call.pop_back();
          if (!call.empty())
            low[call.back().first] =
                std::min(low[call.back().first], low[done]);
          if (low[done] != dfn[done])
            continue;
          sccNodes.emplace_back();
          while (true) {
            uint32_t w = stack.back();
            stack.pop_back();
            onStack[w] = 0;
            for (uint32_t u : clusterMembers[w])
              sccNodes.back().push_back(u);
            if (w == done)
              break;
          }
        }
      }
    }

    std::vector<uint8_t> inScc(n, 0);
    std::vector<uint32_t> localPos(n, noEdge);
    struct RevEdge {
      uint32_t source;
      uint8_t definiteReduction;
      uint8_t possibleReduction;
    };
    for (size_t s = sccNodes.size(); s != 0; --s) {
      const std::vector<uint32_t> &members = sccNodes[s - 1];
      bool sccAnd = false, sccOr = false, sccHasCharge = false;
      for (size_t i = 0; i != members.size(); ++i) {
        uint32_t u = members[i];
        inScc[u] = 1;
        localPos[u] = static_cast<uint32_t>(i);
        sccAnd |= nets[u].resolution == 3;
        sccOr |= nets[u].resolution == 4;
        sccHasCharge |= !nets[u].charges.empty();
        for (uint16_t d : nets[u].drives)
          seedDrive(u, d);
      }
      runActive(sccAnd, sccOr, sccNodes.size() > 1 ? &inScc : nullptr);

      bool revBuilt = false;
      std::vector<std::vector<RevEdge>> rev;
      auto chargeInScc = [&](uint32_t queryNode) -> uint16_t {
        if (!sccHasCharge)
          return strengthBit(0);
        if (members.size() == 1) {
          std::array<uint8_t, 8> largest{};
          for (const Charge &c : nets[queryNode].charges)
            largest[c.level] = std::max(largest[c.level], c.capacity);
          uint16_t res = strengthBit(0);
          for (const Charge &c : nets[queryNode].charges)
            if (c.capacity == largest[c.level])
              res = combineStrengthRanges(res, c.strengths);
          return res;
        }
        const size_t m = members.size();
        if (!revBuilt) {
          rev.assign(m, {});
          for (size_t i = 0; i != m; ++i) {
            uint32_t u = members[i];
            for (uint32_t e = nets[u].outgoing; e != noEdge; e = edges[e].next)
              if (inScc[edges[e].net])
                rev[localPos[edges[e].net]].push_back(
                    {static_cast<uint32_t>(i), edges[e].definiteReduction,
                     edges[e].possibleReduction});
          }
          revBuilt = true;
        }
        constexpr uint8_t unreached = 5;
        auto reach = [&](uint8_t RevEdge::*kind) {
          std::vector<uint8_t> dists(m, unreached);
          std::array<std::vector<uint32_t>, 5> buckets;
          uint32_t q = localPos[queryNode];
          dists[q] = 0;
          buckets[0].push_back(q);
          for (uint8_t dist = 0; dist != 5; ++dist)
            for (size_t i = 0; i != buckets[dist].size(); ++i) {
              uint32_t u = buckets[dist][i];
              if (dists[u] != dist)
                continue;
              for (const RevEdge &edge : rev[u]) {
                uint8_t reduction = edge.*kind;
                if (reduction == unreached)
                  continue;
                uint8_t resistive =
                    HasSides && reduction == SwitchRoutes::sameNet ? 0
                                                                   : reduction;
                uint8_t through = std::min<uint8_t>(4, dist + resistive);
                if (through < dists[edge.source]) {
                  dists[edge.source] = through;
                  buckets[through].push_back(edge.source);
                }
              }
            }
          return dists;
        };
        std::vector<uint8_t> definite = reach(&RevEdge::definiteReduction);
        std::vector<uint8_t> possible = reach(&RevEdge::possibleReduction);
        std::array<uint8_t, 8> largest{};
        for (size_t i = 0; i != m; ++i)
          if (possible[i] != unreached)
            for (const Charge &c : nets[members[i]].charges)
              largest[c.level] = std::max(largest[c.level], c.capacity);
        uint16_t res = strengthBit(0);
        for (size_t i = 0; i != m; ++i)
          if (possible[i] != unreached)
            for (const Charge &c : nets[members[i]].charges)
              if (c.capacity == largest[c.level])
                res = combineStrengthRanges(
                    res, members[i] == queryNode
                             ? c.strengths
                             : propagateFromRemote(c.strengths, definite[i],
                                                   possible[i]));
        return res;
      };

      if (inScc[target]) {
        uint16_t act = activeOf(nets[target]);
        if (!sccHasCharge)
          return act;
        if (act == strengthBit(0))
          return includeTargetChargeOnPureHiZ ? chargeInScc(target) : act;
        return combineActiveWithCharge(act, chargeInScc(target));
      }

      for (uint32_t u : members) {
        bool hasOut = false;
        for (uint32_t e = nets[u].outgoing; e != noEdge; e = edges[e].next)
          if (!inScc[edges[e].net]) {
            hasOut = true;
            break;
          }
        if (!hasOut)
          continue;
        uint16_t srcVal = activeOf(nets[u]);
        if (sccHasCharge && (srcVal & strengthBit(0)) != 0)
          srcVal = combineActiveWithCharge(srcVal, chargeInScc(u));
        if (srcVal == strengthBit(0))
          continue;
        for (uint32_t e = nets[u].outgoing; e != noEdge; e = edges[e].next) {
          const Edge &edge = edges[e];
          if (inScc[edge.net])
            continue;
          uint16_t passed =
              HasSides && edge.definiteReduction == SwitchRoutes::sameNet
                  ? srcVal
                  : propagateFromRemote(srcVal, edge.definiteReduction,
                                        edge.possibleReduction);
          if (passed != strengthBit(0))
            nets[edge.net].drives.push_back(passed);
        }
      }

      for (uint32_t u : members)
        inScc[u] = 0;
    }
    return activeOf(nets[target]);
  }

  std::vector<Net> nets;
  std::vector<Edge> edges;
  std::array<std::array<std::vector<uint32_t>, 4>, 8> queues;
  bool wiredAnd = false;
  bool wiredOr = false;
  bool hasDirected = false;
  bool hasCharges = false;
};
using PassNetworkResolver = NetworkResolver<false>;

// The X that a path shows before its first value or for a short pulse (30.7).
// It goes the way of the path.
static SwitchRoutesRef unknownRoute(uint32_t node) {
  auto routes = std::make_shared<SwitchRoutes>();
  routes->nodes.push_back(node);
  routes->drives.push_back({0, driverStrengths(false, true, 6, 6)});
  return routes;
}

// Gives the waiting changes of an output, after an update of its transitions,
// the routes that they pass on. Returns whether the output passes on something
// else now; `changed` tells whether it has a new strength.
static bool takeRoutes(PathSwitchNetwork::Output &output,
                       const ProceduralPathBit &transitions, bool changed) {
  if (transitions.empty()) {
    output.pending.clear();
    if (output.visible && *output.visible == *output.requested)
      return changed;
    output.visible = output.requested;
    return true;
  }
  decltype(output.pending) pending;
  uint64_t last = transitions.last().id;
  transitions.forEach([&](const ProceduralPathBit::Event &event) {
    auto known = std::find_if(
        output.pending.begin(), output.pending.end(),
        [&](const auto &entry) { return entry.first == event.id; });
    pending.emplace_back(event.id, event.id == last ? output.requested
                                   : known == output.pending.end()
                                       ? unknownRoute(output.node)
                                       : std::move(known->second));
  });
  output.pending = std::move(pending);
  // The only value that shows before a waiting change is the X of a pulse.
  if (changed)
    output.visible = unknownRoute(output.node);
  return changed;
}

// The waiting change with this number takes place.
static void deliverRoutes(PathSwitchNetwork::Output &output, uint64_t id) {
  auto entry =
      std::find_if(output.pending.begin(), output.pending.end(),
                   [&](const auto &entry) { return entry.first == id; });
  if (entry == output.pending.end())
    return;
  output.visible = std::move(entry->second);
  output.pending.erase(entry);
}

// Orders the outputs so that each comes after those that can reach the inside
// of it, except on a ring. Devices that are off count too.
static void orderPathOutputs(PathSwitchNetwork &network) {
  using Network = PathSwitchNetwork;
  auto dependencies = [&](const Network::Output &output) {
    std::vector<uint32_t> found, pending{output.node};
    std::vector<uint8_t> seen(network.nodes.size());
    seen[output.node] = 1;
    if (uint32_t outer = network.nodes[output.node].outer;
        outer != Network::none)
      seen[outer] = 1;
    while (!pending.empty()) {
      const Network::Node &node = network.nodes[pending.back()];
      pending.pop_back();
      found.insert(found.end(), node.outputs.begin(), node.outputs.end());
      auto add = [&](uint32_t next) {
        if (next != Network::none && !std::exchange(seen[next], 1))
          pending.push_back(next);
      };
      add(node.outer);
      for (const Network::Device &device : node.devices)
        add(device.source);
    }
    return found;
  };
  std::vector<uint32_t> order;
  std::vector<uint8_t> entered(network.outputs.size());
  std::vector<std::pair<uint32_t, std::vector<uint32_t>>> walk;
  auto enter = [&](uint32_t output) {
    if (!std::exchange(entered[output], 1))
      walk.emplace_back(output, dependencies(network.outputs[output]));
  };
  for (uint32_t first = 0; first != network.outputs.size(); ++first) {
    enter(first);
    while (!walk.empty()) {
      auto &[output, next] = walk.back();
      if (next.empty()) {
        order.push_back(output);
        walk.pop_back();
        continue;
      }
      uint32_t dependency = next.back();
      next.pop_back();
      enter(dependency);
    }
  }
  std::vector<uint32_t> place(order.size());
  std::vector<Network::Output> outputs;
  for (uint32_t output : order) {
    place[output] = outputs.size();
    outputs.push_back(std::move(network.outputs[output]));
  }
  network.outputs = std::move(outputs);
  for (Network::Node &node : network.nodes)
    for (uint32_t &output : node.outputs)
      output = place[output];
}

// Each output drives what its module drives inside. A nested instance
// contributes its published strength range to the output around it, and several
// outputs of one module on a net resolve together after their own paths. A
// drive outside the module never enters its path filter (6.6, 28.12, 30.4.1,
// 30.6). Built once, after all handles are bound.
static bool bindNetPaths(talos_rt_context *context, NetAliasCache &cache,
                         ProceduralSpecifyPathState &paths) {
  using Inputs = NetPathRoot::Inputs;
  // The control number of a switch or 0, and a driver bit or the net bit of the
  // terminal.
  using Source = std::pair<uint64_t, uint64_t>;
  struct Owner {
    std::vector<size_t> stages;
    // The nested stages that owned the source before `stages` took it.
    std::vector<size_t> nested;
  };
  constexpr size_t noStage = SIZE_MAX;
  struct RootStages {
    // The innermost stage with the terminal of a switch.
    std::map<Source, size_t> terminals;
    // For each stage the first one with the same drivers in its module.
    std::vector<size_t> sameInside;
  };
  paths.netRoots.clear();
  paths.hasSwitchNetworks = false;
  for (auto &[id, component] : cache.passComponents)
    component.paths.reset();
  std::map<Source, Owner> owners;
  std::unordered_map<uint64_t, RootStages> rootStages;
  std::set<uint64_t> networks;
  auto addOnce = [](auto &list, auto value) {
    if (std::find(list.begin(), list.end(), value) == list.end())
      list.push_back(value);
  };
  // Adds what `source` stands for at `root`. Returns whether it drives there.
  auto addSource = [&](uint64_t root, Source source, Inputs &inputs) {
    bool drives = false;
    if (!source.first) {
      auto drivers = cache.driverBits.find(root);
      if (drivers == cache.driverBits.end())
        return false;
      for (const NetDriverBit &driver : drivers->second)
        if (driver.valueOffset == source.second) {
          addOnce(inputs.drivers, size_t(&driver - drivers->second.begin()));
          drives = true;
        }
      return drives;
    }
    if (auto found = cache.passNeighbors.find(root);
        found != cache.passNeighbors.end())
      for (const NetPassNeighbor &device : found->second)
        drives |= device.receives && device.passSwitchId == source.first &&
                  device.bit == source.second;
    if (auto found = cache.delayedMosByDestination.find(root);
        found != cache.delayedMosByDestination.end())
      for (uint64_t key : found->second) {
        const NetDelayedMosEdge &device = cache.delayedMosEdges.at(key);
        if (device.control == source.first &&
            device.destinationBit == source.second) {
          addOnce(inputs.delayedDevices, key);
          drives = true;
        }
      }
    return drives;
  };
  auto moduleOf = [&](const NetPathRoot::Stage &stage) {
    uint64_t module = paths.dests[stage.dest].module;
    return module == UINT64_MAX ? UINT64_MAX - 1 - stage.dest : module;
  };
  for (size_t index = 0; index != paths.dests.size(); ++index) {
    auto &dest = paths.dests[index];
    if (dest.net.empty())
      continue;
    const NativeStaticState *output =
        findNativeStaticState(context, dest.staticID);
    if (!output || output->bitWidth < dest.width)
      return false;
    std::vector<std::vector<Source>> sources(dest.width);
    for (const talos_rt_path_source_v1 &run : dest.sources) {
      uint32_t id;
      int64_t offset;
      if (!decodeNativeStatic(run.handle, id, offset) || offset != 0)
        return false;
      auto *state = findNativeStaticState(context, id);
      if (!state || run.low > state->bitWidth ||
          run.width > state->bitWidth - run.low ||
          run.output_low > dest.width ||
          run.width > dest.width - run.output_low)
        return false;
      for (uint64_t i = 0; i != run.width; ++i)
        sources[run.output_low + i].push_back(
            {run.control, state->bitOffset + run.low + i});
    }
    for (uint64_t bit = 0; bit != dest.width; ++bit) {
      auto component = cache.rootByBit.find(output->bitOffset + bit);
      if (component == cache.rootByBit.end())
        return false;
      auto root = component->second;
      dest.net[bit].output = nullptr;
      // Without a drive in the module there is nothing to delay.
      Inputs all;
      bool drives = false;
      for (const Source &source : sources[bit])
        drives |= addSource(root, source, all);
      if (!drives)
        continue;
      auto &node = paths.netRoots[root];
      RootStages &inside = rootStages[root];
      size_t stage = node.stages.size();
      inside.sameInside.push_back(stage);
      NetPathRoot::Stage added{index, bit, {}};
      Inputs &inputs = added.inputs;
      for (const Source &source : sources[bit]) {
        Owner &owner = owners[source];
        if (source.first) {
          inside.terminals.try_emplace(source, stage);
          if (cache.passNeighbors.count(root))
            networks.insert(cache.passComponentByRoot.at(root));
        }
        if (owner.stages.empty()) {
          owner.stages.push_back(stage);
        } else if (owner.stages.back() == stage) {
          continue;
        } else if (size_t first = owner.stages.front();
                   moduleOf(node.stages[first]) == moduleOf(added)) {
          // Two outputs that are one net inside of the module.
          owner.stages.push_back(stage);
          inside.sameInside[stage] = inside.sameInside[first];
        } else {
          owner.nested = std::move(owner.stages);
          owner.stages.assign(1, stage);
        }
        if (owner.nested.empty())
          addSource(root, source, inputs);
        else
          for (size_t child : owner.nested)
            addOnce(inputs.children, child);
      }
      auto drivers = cache.driverBits.find(root);
      auto &target = dest.net[bit];
      target.root = root;
      target.visible = driverStrengths(false, !context->twoState(), 6, 6);
      // Complementary two-state banks start released. Retain the absence
      // of a drive so a pull can supply the initial value (6.6.5, 28.12).
      if (context->twoState() &&
          std::all_of(inputs.drivers.begin(), inputs.drivers.end(),
                      [&](size_t slot) {
                        const auto &driver = drivers->second.begin()[slot];
                        return !driver.strength0 || !driver.strength1;
                      }) &&
          std::all_of(inputs.children.begin(), inputs.children.end(),
                      [&](size_t slot) {
                        const auto &child = node.stages[slot];
                        return paths.dests[child.dest].net[child.bit].visible ==
                               strengthBit(0);
                      }))
        target.visible = strengthBit(0);
      node.stages.push_back(std::move(added));
    }
  }
  for (auto &entry : paths.netRoots) {
    uint64_t root = entry.first;
    NetPathRoot &node = entry.second;
    auto addOutside = [&](Source source) {
      auto owner = owners.find(source);
      if (owner == owners.end())
        addSource(root, source, node.outside);
      else
        for (size_t stage : owner->second.stages)
          addOnce(node.outside.children, stage);
    };
    if (auto found = cache.driverBits.find(root);
        found != cache.driverBits.end())
      for (const NetDriverBit &driver : found->second)
        addOutside({0, driver.valueOffset});
    if (auto found = cache.passNeighbors.find(root);
        found != cache.passNeighbors.end())
      for (const NetPassNeighbor &device : found->second)
        if (device.receives)
          addOutside({device.passSwitchId, device.bit});
    if (auto found = cache.delayedMosByDestination.find(root);
        found != cache.delayedMosByDestination.end())
      for (uint64_t key : found->second) {
        const NetDelayedMosEdge &device = cache.delayedMosEdges.at(key);
        addOutside({device.control, device.destinationBit});
      }
  }

  for (auto &[root, node] : paths.netRoots) {
    if (auto found = cache.driverBits.find(root);
        found != cache.driverBits.end())
      node.drivers = &*found->second.begin();
    uint8_t resolution = cache.resolutionByRoot.at(root);
    bool switched = cache.passComponentByRoot.count(root);
    // Under --two-state, drives of equal strength outside of a switch network
    // give their OR, except on wand, supply0 and trireg nets.
    node.resolution = context->twoState() && !switched && resolution != 3 &&
                              resolution != 7 && resolution != 9
                          ? uint8_t{4}
                          : resolution;
    const NetAliasRange *net = cache.netContaining(root);
    if (net && net->propagationDelays.empty() && !switched && resolution <= 1 &&
        cache.members.at(root).size() == 1 && node.outside.drivers.empty() &&
        node.outside.delayedDevices.empty() &&
        node.outside.children.size() == 1 &&
        !cache.delayedMosBySource.count(root)) {
      const NetPathRoot::Stage &stage =
          node.stages[node.outside.children.front()];
      node.onlyDrive = &paths.dests[stage.dest].net[stage.bit].visible;
      node.fourState = net->fourState;
    }
  }

  // Builds the networks with a switch inside an output.
  std::map<std::pair<uint64_t, size_t>, uint32_t> insides;
  auto stageOf = [&](uint64_t root, Source terminal) {
    auto found = rootStages.find(root);
    if (found == rootStages.end())
      return noStage;
    auto stage = found->second.terminals.find(terminal);
    return stage == found->second.terminals.end()
               ? noStage
               : found->second.sameInside[stage->second];
  };
  for (uint64_t id : networks) {
    using Network = PathSwitchNetwork;
    NetPassComponent &pass = cache.passComponents.at(id);
    auto network = std::make_unique<Network>();
    std::vector<Network::Node> &nodes = network->nodes;
    for (uint64_t root : pass.roots) {
      nodes.emplace_back();
      nodes.back().root = root;
      nodes.back().resolution = cache.resolutionByRoot.at(root);
    }
    network->held.resize(pass.roots.size());
    for (uint32_t index = 0; index != pass.roots.size(); ++index) {
      uint64_t root = pass.roots[index];
      auto fill = [&](uint32_t place, const Inputs &inputs) {
        nodes[place].drivers = inputs.drivers;
        nodes[place].delayedDevices = inputs.delayedDevices;
      };
      auto found = paths.netRoots.find(root);
      if (found == paths.netRoots.end()) {
        Inputs all;
        if (auto drivers = cache.driverBits.find(root);
            drivers != cache.driverBits.end())
          for (size_t slot = 0; slot != drivers->second.size(); ++slot)
            all.drivers.push_back(slot);
        if (auto delayed = cache.delayedMosByDestination.find(root);
            delayed != cache.delayedMosByDestination.end())
          all.delayedDevices = delayed->second;
        fill(index, all);
        continue;
      }
      const NetPathRoot &node = found->second;
      const std::vector<size_t> &sameInside = rootStages.at(root).sameInside;
      fill(index, node.outside);
      for (size_t stage = 0; stage != node.stages.size(); ++stage)
        if (sameInside[stage] == stage) {
          insides[{root, stage}] = nodes.size();
          Network::Node inside;
          inside.root = root;
          inside.outer = index;
          inside.resolution = nodes[index].resolution;
          nodes.push_back(std::move(inside));
          fill(nodes.size() - 1, node.stages[stage].inputs);
        }
      // Each inside reads from the visible root net so a nested child's switch
      // sees the same side of the parent's path delay as the child's path
      // timestamp (30.5.3, 30.6), while its path output still delivers into
      // the parent's inside so the parent's delay wraps it.
      std::vector<uint32_t> target(node.stages.size(), index);
      for (size_t stage = 0; stage != node.stages.size(); ++stage)
        for (size_t child : node.stages[stage].inputs.children)
          target[child] = insides.at({root, sameInside[stage]});
      for (size_t stage = 0; stage != node.stages.size(); ++stage) {
        uint32_t inside = insides.at({root, sameInside[stage]});
        nodes[target[stage]].outputs.push_back(network->outputs.size());
        network->outputs.push_back({inside,
                                    target[stage],
                                    node.stages[stage].dest,
                                    node.stages[stage].bit,
                                    nullptr,
                                    nullptr,
                                    {}});
      }
    }
    auto nodeAt = [&](uint64_t root, Source terminal) -> uint32_t {
      size_t stage = stageOf(root, terminal);
      return stage == noStage ? std::lower_bound(pass.roots.begin(),
                                                 pass.roots.end(), root) -
                                    pass.roots.begin()
                              : insides.at({root, stage});
    };
    for (uint64_t root : pass.roots)
      for (const NetPassNeighbor &device : cache.passNeighbors.at(root)) {
        if (!device.receives)
          continue;
        uint32_t here = nodeAt(root, {device.passSwitchId, device.bit});
        uint32_t there =
            nodeAt(device.root, {device.passSwitchId, device.farBit});
        if (here != there)
          nodes[here].devices.push_back({there, device.passSwitchId,
                                         device.controlled, device.resistive,
                                         device.directed});
      }
    for (uint64_t root : pass.roots)
      for (uint64_t member : cache.members.at(root))
        network->hasCharge |= cache.chargeStrengthByBit.count(member) != 0;
    orderPathOutputs(*network);
    network->innerReaders.resize(nodes.size());
    network->deviceReaders.resize(nodes.size());
    network->nodeOutputs.resize(nodes.size());
    network->rootAndInsides.resize(pass.roots.size());
    for (uint32_t i = 0; i != pass.roots.size(); ++i)
      network->rootAndInsides[i].push_back(i);
    for (uint32_t at = 0; at != nodes.size(); ++at) {
      if (nodes[at].outer != Network::none) {
        network->innerReaders[nodes[at].outer].push_back(at);
        network->rootAndInsides[nodes[at].outer].push_back(at);
      }
      for (uint32_t d = 0; d != nodes[at].devices.size(); ++d)
        network->deviceReaders[nodes[at].devices[d].source].push_back({at, d});
    }
    for (uint32_t o = 0; o != network->outputs.size(); ++o)
      network->nodeOutputs[network->outputs[o].node].push_back(o);
    network->dirtyAll = true;
    // A network without a mesh has records in proportion to its size.
    size_t size = nodes.size();
    for (const Network::Node &node : nodes)
      size += node.devices.size();
    network->mostRoutes = 10'000 + 8 * size;
    for (Network::Output &output : network->outputs)
      paths.dests[output.dest].net[output.bit].output = &output;
    pass.hasDelayedLoop = false;
    pass.singleDelayedSource.reset();
    pass.drivenBoundary.reset();
    pass.paths = std::move(network);
    if (!rebuildPassComponent(pass))
      return false;
    paths.hasSwitchNetworks = true;
  }
  // The input of a MOS switch with a delay can also be an inside.
  for (auto &[key, device] : cache.delayedMosEdges) {
    size_t stage =
        stageOf(device.sourceRoot, {device.control, device.sourceBit});
    device.sourceInside = UINT32_MAX;
    if (stage == noStage)
      continue;
    auto inside = insides.find({device.sourceRoot, stage});
    device.sourceInside = inside == insides.end() ? stage : inside->second;
    if (inside != insides.end())
      if (auto comp = cache.passComponentByRoot.find(device.sourceRoot);
          comp != cache.passComponentByRoot.end())
        if (auto &net = cache.passComponents.at(comp->second).paths)
          net->nodes[inside->second].hasDelayedMosSource = true;
  }
  paths.boundNets = true;
  return true;
}

static const NetPathRoot *findPathRoot(const talos_rt_context *context,
                                       uint64_t root) {
  const auto *paths = context->proceduralSpecifyPaths.get();
  if (!paths || paths->netRoots.empty())
    return nullptr;
  auto found = paths->netRoots.find(root);
  return found == paths->netRoots.end() ? nullptr : &found->second;
}

// Calls `add` with each drive of `inputs`.
template <typename ReadState, typename Add>
static void forEachPathDrive(const talos_rt_context *context,
                             const ProceduralSpecifyPathState &paths,
                             const NetPathRoot &node,
                             const NetPathRoot::Inputs &inputs,
                             const ReadState &read, Add add) {
  for (size_t index : inputs.drivers) {
    const NetDriverBit &driver = node.drivers[index];
    add(driverStrengths(read(false, driver.valueOffset),
                        read(true, driver.valueOffset), driver.strength0,
                        driver.strength1));
  }
  for (size_t index : inputs.children) {
    auto &child = node.stages[index];
    add(paths.dests[child.dest].net[child.bit].visible);
  }
  for (uint64_t key : inputs.delayedDevices)
    add(context->delayedMosContributions.at(key));
}

// The strengths of a net with a force on it, which no driver changes (10.6.2).
template <typename ReadState>
static std::optional<uint16_t>
forcedStrengths(const NetAliasCache &cache, const talos_rt_context *context,
                uint64_t root, const ReadState &stateBit) {
  auto members = cache.members.at(root);
  auto forcedMember =
      std::find_if(members.begin(), members.end(), [&](uint64_t member) {
        return member / 64 < context->forceMask.size() &&
               (context->forceMask[member / 64] &
                (uint64_t{1} << (member % 64))) != 0;
      });
  if (forcedMember == members.end())
    return std::nullopt;
  return driverStrengths(stateBit(false, *forcedMember),
                         stateBit(true, *forcedMember), 7, 7);
}

// Calls `add` with each driver of a net on which no module path ends.
template <typename ReadState, typename Add>
static void forEachUnstagedDrive(const NetAliasCache &cache,
                                 const talos_rt_context *context, uint64_t root,
                                 const ReadState &stateBit, bool query,
                                 Add &&add) {
  if (auto drivers = cache.driverBits.find(root);
      drivers != cache.driverBits.end())
    for (const NetDriverBit &driver : drivers->second) {
      uint64_t offset =
          query && driver.mirrorsNet ? driver.netOffset : driver.valueOffset;
      add(driverStrengths(stateBit(false, offset), stateBit(true, offset),
                          driver.strength0, driver.strength1));
    }
  if (auto delayed = cache.delayedMosByDestination.find(root);
      delayed != cache.delayedMosByDestination.end())
    for (uint64_t edge : delayed->second)
      add(context->delayedMosContributions.at(edge));
}

// Makes a record of routes as small as its use allows. Many cells side by side
// between two nets give many routes that differ only inside the cells.
class RouteReducer {
public:
  RouteReducer(const PathSwitchNetwork &network, SwitchRoutes &routes)
      : network(network), routes(routes) {}

  void run() {
    removeSilentNodes();
    if (routes.nodes.size() < 4)
      return;
    bool hasDuplicate = false;
    if (routes.nodes.size() <= network.nodes.size()) {
      std::vector<uint8_t> seen(network.nodes.size());
      for (uint32_t net : routes.nodes)
        if (std::exchange(seen[net], 1)) {
          hasDuplicate = true;
          break;
        }
    } else {
      hasDuplicate = true;
    }
    if (hasDuplicate)
      mergeCopies();
    firstLink = firstLinks(routes);
    bool hasBranchNode = false;
    for (uint32_t node = 0; node != routes.nodes.size(); ++node)
      if (firstLink[node + 1] - firstLink[node] > 2) {
        hasBranchNode = true;
        break;
      }
    if (!hasBranchNode)
      return;
    owner.assign(routes.nodes.size(), none);
    seenBy.assign(routes.nodes.size(), none);
    chainHit.assign(routes.nodes.size(), 0);
    localSource.assign(routes.nodes.size(), 0);
    for (const SwitchRoutes::Drive &drive : routes.drives)
      localSource[drive.node] = 1;
    for (const SwitchRoutes::Charge &charge : routes.charges)
      localSource[charge.node] = 1;
    bool removed = false;
    keptLinks.assign(routes.links.size(), 1);
    for (uint32_t node = 0; node != routes.nodes.size(); ++node)
      if (firstLink[node + 1] - firstLink[node] > 2 &&
          hasCandidateEqualBranches(node))
        removed |= removeEqualBranches(node);
    if (!removed)
      return;
    size_t size = 0;
    for (size_t link = 0; link != routes.links.size(); ++link)
      if (keptLinks[link])
        routes.links[size++] = routes.links[link];
    routes.links.resize(size);
    removeSilentNodes();
  }

private:
  static constexpr uint32_t none = PathSwitchNetwork::none;
  static constexpr uint32_t several = none - 1;

  // Where the links to each node begin.
  static std::vector<uint32_t> firstLinks(const SwitchRoutes &routes) {
    std::vector<uint32_t> first(routes.nodes.size() + 1);
    for (const SwitchRoutes::Link &link : routes.links)
      ++first[link.node + 1];
    std::partial_sum(first.begin(), first.end(), first.begin());
    return first;
  }

  // Keeps the nodes with a place and gives them these places, which must keep
  // the order.
  void keepNodes(const std::vector<uint32_t> &places) {
    size_t count = 0;
    for (size_t node = 0; node != places.size(); ++node)
      if (places[node] != none)
        routes.nodes[count++] = routes.nodes[node];
    if (count == places.size())
      return;
    routes.nodes.resize(count);
    auto keep = [&](auto &list, auto kept) {
      list.erase(std::remove_if(list.begin(), list.end(),
                                [&](auto &entry) { return !kept(entry); }),
                 list.end());
    };
    auto keepSource = [&](auto &entry) {
      if (places[entry.node] == none)
        return false;
      entry.node = places[entry.node];
      return true;
    };
    keep(routes.drives, keepSource);
    keep(routes.charges, keepSource);
    keep(routes.links, [&](SwitchRoutes::Link &link) {
      if (places[link.node] == none || places[link.source] == none)
        return false;
      link.node = places[link.node];
      link.source = places[link.source];
      return true;
    });
  }

  // Keeps the nodes on a way from a drive or a stored charge to the first one.
  void removeSilentNodes() {
    size_t count = routes.nodes.size();
    std::vector<uint8_t> marks(count);
    std::vector<uint32_t> revStart(count + 1);
    for (const SwitchRoutes::Link &link : routes.links)
      ++revStart[link.source + 1];
    std::partial_sum(revStart.begin(), revStart.end(), revStart.begin());
    std::vector<uint32_t> revPos = revStart;
    std::vector<uint32_t> revReader(routes.links.size());
    for (const SwitchRoutes::Link &link : routes.links)
      revReader[revPos[link.source]++] = link.node;
    std::vector<uint32_t> work;
    work.reserve(count);
    auto seed = [&](uint32_t node, uint8_t mark) {
      if ((marks[node] & mark) == 0) {
        marks[node] |= mark;
        work.push_back(node);
      }
    };
    seed(0, 1);
    for (const SwitchRoutes::Drive &drive : routes.drives)
      seed(drive.node, 1);
    for (const SwitchRoutes::Charge &charge : routes.charges)
      seed(charge.node, 1);
    for (size_t i = 0; i != work.size(); ++i) {
      uint32_t u = work[i];
      for (uint32_t e = revStart[u]; e != revStart[u + 1]; ++e)
        seed(revReader[e], 1);
    }
    std::vector<uint32_t> fwdStart = firstLinks(routes);
    work.clear();
    seed(0, 2);
    for (size_t i = 0; i != work.size(); ++i) {
      uint32_t u = work[i];
      for (uint32_t e = fwdStart[u]; e != fwdStart[u + 1]; ++e)
        if ((marks[routes.links[e].source] & 1) != 0)
          seed(routes.links[e].source, 2);
    }
    std::vector<uint32_t> places(count, none);
    uint32_t next = 0;
    for (size_t node = 0; node != count; ++node)
      if (marks[node] == 3)
        places[node] = next++;
    keepNodes(places);
  }

  // What two nodes in a record must share to be equal: their resolution rule
  // (IEEE 1800-2023 28.12.4), active drives, stored charges, and (added in
  // `refine`) their links. Sorted and deduplicated so order cannot matter.
  void appendNodeKey(uint32_t node, std::vector<uint64_t> &keys) const {
    auto forEachAt = [](const auto &list, uint32_t target, auto visit) {
      for (auto entry = std::lower_bound(
               list.begin(), list.end(), target,
               [](const auto &entry, uint32_t at) { return entry.node < at; });
           entry != list.end() && entry->node == target; ++entry)
        visit(*entry);
    };
    size_t first = keys.size();
    keys.push_back(network.nodes[routes.nodes[node]].resolution);
    forEachAt(routes.drives, node, [&](const SwitchRoutes::Drive &drive) {
      keys.push_back(uint64_t{1} << 32 | drive.strengths);
    });
    forEachAt(routes.charges, node, [&](const SwitchRoutes::Charge &charge) {
      keys.push_back(uint64_t{2} << 32 | uint64_t{charge.capacity} << 24 |
                     uint64_t{charge.level} << 16 | charge.strengths);
    });
    std::sort(keys.begin() + first, keys.end());
    keys.erase(std::unique(keys.begin() + first, keys.end()), keys.end());
  }

  // Splits the classes of `nodes` until those of one class agree in
  // `appendNodeKey` and in the classes and kinds of their links. `labels` has
  // the first classes. Other nodes keep their labels, which must not be below
  // the number of nodes.
  void refine(std::vector<uint32_t> &nodes, std::vector<uint32_t> &labels) {
    // The rest of the key of each node, from `begin` in `keys`.
    std::vector<uint64_t> keys;
    std::vector<uint32_t> begin(labels.size()), end(labels.size());
    std::vector<uint32_t> numbers(labels.size());
    auto classify = [&] {
      auto compare = [&](uint32_t a, uint32_t b) {
        if (labels[a] != labels[b])
          return labels[a] < labels[b] ? -1 : 1;
        auto [x, y] =
            std::mismatch(keys.begin() + begin[a], keys.begin() + end[a],
                          keys.begin() + begin[b], keys.begin() + end[b]);
        bool endA = x == keys.begin() + end[a],
             endB = y == keys.begin() + end[b];
        if (endA || endB)
          return endA == endB ? 0 : endA ? -1 : 1;
        return *x < *y ? -1 : 1;
      };
      std::sort(nodes.begin(), nodes.end(),
                [&](uint32_t a, uint32_t b) { return compare(a, b) < 0; });
      uint32_t classes = 0;
      for (size_t i = 0; i != nodes.size(); ++i) {
        classes += i != 0 && compare(nodes[i - 1], nodes[i]) != 0;
        numbers[nodes[i]] = classes;
      }
      for (uint32_t node : nodes)
        labels[node] = numbers[node];
      return classes;
    };
    for (uint32_t node : nodes) {
      begin[node] = keys.size();
      appendNodeKey(node, keys);
      end[node] = keys.size();
    }
    for (uint32_t classes = classify(), last = none; classes != last;) {
      last = classes;
      keys.clear();
      for (uint32_t node : nodes) {
        begin[node] = keys.size();
        for (uint32_t i = firstLink[node]; i != firstLink[node + 1]; ++i) {
          const SwitchRoutes::Link &link = routes.links[i];
          keys.push_back(uint64_t{labels[link.source]} << 17 |
                         uint64_t{link.directed} << 16 |
                         link.definiteReduction << 8 | link.possibleReduction);
        }
        std::sort(keys.begin() + begin[node], keys.end());
        keys.erase(std::unique(keys.begin() + begin[node], keys.end()),
                   keys.end());
        end[node] = keys.size();
      }
      classes = classify();
    }
  }

  // Makes one node of copies of a net that see the same.
  void mergeCopies() {
    std::vector<uint32_t> labels = routes.nodes, all(routes.nodes.size());
    std::iota(all.begin(), all.end(), 0);
    firstLink = firstLinks(routes);
    refine(all, labels);
    std::vector<uint32_t> first(labels.size(), none), places(labels.size());
    uint32_t next = 0;
    for (size_t node = 0; node != labels.size(); ++node) {
      uint32_t &kept = first[labels[node]];
      if (kept == none)
        kept = node;
      places[node] = kept == node ? next++ : none;
    }
    if (next == labels.size())
      return;
    for (SwitchRoutes::Link &link : routes.links)
      link.source = first[labels[link.source]];
    keepNodes(places);
    auto &links = routes.links;
    std::sort(links.begin(), links.end(), [](const auto &a, const auto &b) {
      return std::tie(a.node, a.source, a.definiteReduction,
                      a.possibleReduction, a.directed) <
             std::tie(b.node, b.source, b.definiteReduction,
                      b.possibleReduction, b.directed);
    });
    links.erase(std::unique(links.begin(), links.end()), links.end());
  }

  // One of the ways from a node to its sources, by the link that it begins
  // with.
  struct Branch {
    uint32_t link;
    // Its part of the list `passed`.
    uint32_t begin, end;
    // Equal branches agree in this: the kind of the link and the number of
    // nodes and links that they pass.
    std::array<size_t, 3> size;
  };

  // Fast necessary filter before full-cone BFS: any group of >= 3 reducible
  // branches from `node` must follow equal-length single-exit private chains
  // that stop at the same depth with the same link kind and either the same
  // shared node or the same local-source/exit signature.
  bool hasCandidateEqualBranches(uint32_t node) {
    struct Chain {
      uint32_t kind;
      uint32_t cur;
      uint32_t next = none;
      std::vector<uint32_t> visited;
      bool active = true;
    };
    std::vector<Chain> chains;
    chains.reserve(firstLink[node + 1] - firstLink[node]);
    touched.clear();
    auto touch = [&](uint32_t u) {
      if (chainHit[u]++ == 0)
        touched.push_back(u);
    };
    for (uint32_t link = firstLink[node]; link != firstLink[node + 1]; ++link) {
      const SwitchRoutes::Link &first = routes.links[link];
      if (first.source == node)
        continue;
      uint32_t kind = uint32_t{first.directed} << 16 |
                      uint32_t{first.definiteReduction} << 8 |
                      first.possibleReduction;
      chains.push_back({kind, first.source, none, {first.source}, true});
      touch(first.source);
    }
    if (chains.size() < 3) {
      for (uint32_t u : touched)
        chainHit[u] = 0;
      return false;
    }
    for (Chain &c : chains)
      if (chainHit[c.cur] > 1)
        c.active = false;
    std::map<std::vector<uint32_t>, uint32_t> sigCounts;
    bool found = false;
    std::vector<uint32_t> unseen;
    for (uint32_t depth = 0; !found; ++depth) {
      size_t activeCount = 0;
      for (Chain &c : chains) {
        if (!c.active)
          continue;
        unseen.clear();
        bool hitsNode = false;
        for (uint32_t i = firstLink[c.cur]; i != firstLink[c.cur + 1]; ++i) {
          uint32_t s = routes.links[i].source;
          if (s == node) {
            hitsNode = true;
            continue;
          }
          if (std::find(c.visited.begin(), c.visited.end(), s) ==
              c.visited.end())
            unseen.push_back(s);
        }
        if (hitsNode) {
          c.active = false;
          continue;
        }
        std::sort(unseen.begin(), unseen.end());
        unseen.erase(std::unique(unseen.begin(), unseen.end()), unseen.end());
        if (localSource[c.cur] || unseen.size() != 1) {
          std::vector<uint32_t> sig;
          sig.reserve(4 + unseen.size());
          sig.push_back(c.kind);
          sig.push_back(depth);
          sig.push_back(localSource[c.cur] ? 1u : 2u);
          sig.push_back(network.nodes[routes.nodes[c.cur]].resolution);
          sig.insert(sig.end(), unseen.begin(), unseen.end());
          if (++sigCounts[sig] >= 3) {
            found = true;
            break;
          }
          c.active = false;
          continue;
        }
        c.next = unseen[0];
        touch(c.next);
        ++activeCount;
      }
      if (found || activeCount == 0)
        break;
      for (Chain &c : chains) {
        if (!c.active)
          continue;
        if (chainHit[c.next] > 1) {
          std::vector<uint32_t> sig = {c.kind, depth + 1, 3u, c.next};
          if (++sigCounts[sig] >= 3) {
            found = true;
            break;
          }
          c.active = false;
          continue;
        }
        c.cur = c.next;
        c.visited.push_back(c.cur);
      }
    }
    for (uint32_t u : touched)
      chainHit[u] = 0;
    return found;
  }

  // Of all branches into `node` that are equal but for nets that only one of
  // them passes, two are enough when:
  // 1. Both start with the same link reductions and do not return to `node`.
  // 2. Their private nodes match in `appendNodeKey` (resolution rule, drives,
  //    charges) and link structure, and share the exact same non-private nodes.
  // 3. Stopping any private node of a branch stops the whole branch (no
  //    partial stop can expose another drive or charge inside a dropped copy).
  // 4. The two kept branches are in disjoint parts of the network once `node`
  //    and the shared nodes that alone dominate the branch are removed, with
  //    no private node in that cut or directly switched to `node`.
  // Then any future route either stops a dominating cut node (stopping every
  // branch in the group) or stops at most one kept branch, leaving the other.
  bool removeEqualBranches(uint32_t node) {
    branches.clear();
    passed.clear();
    for (uint32_t link = firstLink[node]; link != firstLink[node + 1]; ++link) {
      const SwitchRoutes::Link &first = routes.links[link];
      if (first.source == node)
        continue;
      size_t begin = passed.size();
      passed.push_back(first.source);
      seenBy[first.source] = link;
      size_t links = 0;
      bool returns = false;
      for (size_t next = begin; next != passed.size(); ++next) {
        uint32_t at = passed[next];
        for (uint32_t i = firstLink[at]; i != firstLink[at + 1]; ++i, ++links) {
          uint32_t source = routes.links[i].source;
          if (source == node) {
            returns = true;
            continue;
          }
          if (std::exchange(seenBy[source], link) != link)
            passed.push_back(source);
        }
      }
      // A branch that comes back here stays, with all that it passes. Mark its
      // nodes as shared so another branch does not treat them as private.
      if (returns) {
        for (size_t next = begin; next != passed.size(); ++next)
          owner[passed[next]] = several;
        continue;
      }
      size_t kind = size_t{first.directed} << 16 |
                    size_t{first.definiteReduction} << 8 |
                    first.possibleReduction;
      branches.push_back({link,
                          static_cast<uint32_t>(begin),
                          static_cast<uint32_t>(passed.size()),
                          {kind, passed.size() - begin, links}});
      for (size_t next = begin; next != passed.size(); ++next) {
        uint32_t &branch = owner[passed[next]];
        branch = branch == none ? link : several;
      }
    }
    bool removed = keepTwoOfEqual(node);
    for (uint32_t at : passed)
      owner[at] = none;
    return removed;
  }

  bool hasLocalSource(uint32_t at) const { return localSource[at] != 0; }

  // Tells whether stopping any private node of `branch` stops the whole branch.
  // This holds when the private nodes form a chain whose only drives, charges,
  // or links to non-private nodes are at its last private node `sink`.
  bool branchStopsAsWhole(const Branch &branch, uint32_t &sink) const {
    size_t privateCount = 0;
    for (uint32_t i = branch.begin; i != branch.end; ++i)
      privateCount += owner[passed[i]] == branch.link;
    std::vector<uint8_t> seen(routes.nodes.size());
    uint32_t at = routes.links[branch.link].source;
    size_t visited = 0;
    while (true) {
      seen[at] = 1;
      ++visited;
      uint32_t nextPrivate = none;
      bool multipleNext = false, leavesPrivate = false;
      for (uint32_t i = firstLink[at]; i != firstLink[at + 1]; ++i) {
        uint32_t source = routes.links[i].source;
        if (owner[source] != branch.link) {
          leavesPrivate = true;
        } else if (!seen[source]) {
          if (nextPrivate == none)
            nextPrivate = source;
          else if (nextPrivate != source)
            multipleNext = true;
        }
      }
      if (multipleNext)
        return false;
      if (hasLocalSource(at) || leavesPrivate) {
        if (nextPrivate != none || visited != privateCount)
          return false;
        sink = at;
        return true;
      }
      if (nextPrivate == none)
        return false;
      at = nextPrivate;
    }
  }

  bool keepTwoOfEqual(uint32_t node) {
    if (branches.size() < 3)
      return false;
    std::map<std::array<size_t, 3>, std::vector<const Branch *>> similar;
    for (const Branch &branch : branches)
      if (owner[routes.links[branch.link].source] == branch.link)
        similar[branch.size].push_back(&branch);
    bool removed = false;
    std::vector<uint32_t> labels;
    for (const auto &[size, candidates] : similar) {
      if (candidates.size() < 3)
        continue;
      // The nets of one branch are equal to those of another in all but their
      // number. A net of several branches is only equal to itself.
      std::vector<uint32_t> own;
      labels.resize(routes.nodes.size());
      std::iota(labels.begin(), labels.end(), routes.nodes.size());
      for (const Branch *branch : candidates)
        for (uint32_t i = branch->begin; i != branch->end; ++i)
          if (uint32_t at = passed[i]; owner[at] == branch->link) {
            labels[at] = 0;
            own.push_back(at);
          }
      refine(own, labels);
      std::map<uint32_t, std::vector<const Branch *>> groups;
      for (const Branch *branch : candidates)
        groups[labels[routes.links[branch->link].source]].push_back(branch);
      for (const auto &[label, group] : groups) {
        if (group.size() < 3)
          continue;
        uint32_t sink = none;
        if (!branchStopsAsWhole(*group[0], sink))
          continue;
        std::vector<uint8_t> cut = dominatingCut(node, *group[0], sink);
        std::vector<uint32_t> parts = partsWithout(cut);
        std::vector<std::vector<uint32_t>> branchParts;
        branchParts.reserve(group.size());
        for (const Branch *branch : group)
          branchParts.push_back(privatePartsOf(node, *branch, parts, cut));
        size_t keepA = group.size(), keepB = group.size();
        for (size_t a = 0; a != group.size() && keepA == group.size(); ++a) {
          if (branchParts[a].empty() || branchParts[a].back() == none)
            continue;
          for (size_t b = a + 1; b != group.size(); ++b) {
            if (branchParts[b].empty() || branchParts[b].back() == none)
              continue;
            if (disjointSorted(branchParts[a], branchParts[b])) {
              keepA = a;
              keepB = b;
              break;
            }
          }
        }
        if (keepA == group.size())
          continue;
        for (size_t branch = 0; branch != group.size(); ++branch)
          if (branch != keepA && branch != keepB)
            keptLinks[group[branch]->link] = 0;
        removed = true;
      }
    }
    return removed;
  }

  static bool disjointSorted(const std::vector<uint32_t> &first,
                             const std::vector<uint32_t> &second) {
    size_t i = 0, j = 0;
    while (i != first.size() && j != second.size()) {
      if (first[i] == second[j])
        return false;
      if (first[i] < second[j])
        ++i;
      else
        ++j;
    }
    return true;
  }

  // The network parts of the private nodes of `branch`, or containing `none`
  // if a private node lies in `cut` or has a switch directly to `node`.
  std::vector<uint32_t> privatePartsOf(uint32_t node, const Branch &branch,
                                       const std::vector<uint32_t> &parts,
                                       const std::vector<uint8_t> &cut) const {
    uint32_t here = routes.nodes[node];
    const std::vector<PathSwitchNetwork::Device> &devices =
        network.nodes[here].devices;
    std::vector<uint32_t> own;
    for (uint32_t i = branch.begin; i != branch.end; ++i) {
      uint32_t at = passed[i];
      if (owner[at] != branch.link)
        continue;
      uint32_t index = routes.nodes[at];
      if (cut[index]) {
        own.push_back(none);
        break;
      }
      own.push_back(parts[index]);
      // A switch to the net of `node` could make them one net with it.
      const auto &others = network.nodes[index].devices;
      if (std::any_of(
              others.begin(), others.end(),
              [&](const auto &device) { return device.source == here; }) ||
          std::any_of(devices.begin(), devices.end(), [&](const auto &device) {
            return device.source == index;
          })) {
        own.push_back(none);
        break;
      }
    }
    std::sort(own.begin(), own.end());
    return own;
  }

  // The network nodes whose stopping kills every branch in the group of
  // `branch`: `node` itself and any shared node along the single source-free
  // chain behind `sink`.
  std::vector<uint8_t> dominatingCut(uint32_t node, const Branch &branch,
                                     uint32_t sink) const {
    std::vector<uint8_t> cut(network.nodes.size());
    cut[routes.nodes[node]] = 1;
    std::vector<uint8_t> inPrefix(routes.nodes.size());
    for (uint32_t i = branch.begin; i != branch.end; ++i)
      if (uint32_t at = passed[i]; owner[at] == branch.link)
        inPrefix[at] = 1;
    for (uint32_t curr = sink; !hasLocalSource(curr);) {
      uint32_t next = none;
      bool unique = true;
      for (uint32_t i = firstLink[curr]; i != firstLink[curr + 1]; ++i) {
        uint32_t source = routes.links[i].source;
        if (inPrefix[source])
          continue;
        if (next == none)
          next = source;
        else if (next != source) {
          unique = false;
          break;
        }
      }
      if (!unique || next == none)
        break;
      cut[routes.nodes[next]] = 1;
      inPrefix[next] = 1;
      curr = next;
    }
    return cut;
  }

  // The parts into which the network falls without `cut`. Devices that are off
  // connect too.
  std::vector<uint32_t> partsWithout(const std::vector<uint8_t> &cut) const {
    std::vector<uint32_t> parts(network.nodes.size());
    std::iota(parts.begin(), parts.end(), 0);
    auto find = [&](uint32_t at) {
      while (parts[at] != at)
        at = parts[at] = parts[parts[at]];
      return at;
    };
    for (uint32_t at = 0; at != parts.size(); ++at) {
      auto connect = [&](uint32_t other) {
        if (other != none && !cut[at] && !cut[other])
          parts[find(at)] = find(other);
      };
      connect(network.nodes[at].outer);
      for (uint32_t out : network.nodes[at].outputs)
        connect(network.outputs[out].node);
      for (const PathSwitchNetwork::Device &device : network.nodes[at].devices)
        connect(device.source);
    }
    for (uint32_t at = 0; at != parts.size(); ++at)
      parts[at] = find(at);
    return parts;
  }

  const PathSwitchNetwork &network;
  SwitchRoutes &routes;
  std::vector<uint32_t> firstLink;
  std::vector<uint8_t> keptLinks;
  std::vector<uint8_t> localSource;
  std::vector<uint32_t> chainHit, touched;
  // The branch that passes a node, or `several`, and the last one that did.
  std::vector<uint32_t> owner, seenBy;
  // The branches into one node, and the nodes that they pass.
  std::vector<Branch> branches;
  std::vector<uint32_t> passed;
};

// What reaches the nodes of a PathSwitchNetwork. A drive counts at a node only
// if it can get there without passing a net twice: one that comes back over a
// ring of switches and paths is no second drive (IEEE 1800-2023 28.8, 30.6).
// Nets that two-way switches surely connect without a reduction are one net for
// this rule. So nothing holds a value on a ring but the sources themselves.
class PathNetworkView {
public:
  PathNetworkView(const NetAliasCache &cache, const talos_rt_context *context,
                  const NetPassComponent &component,
                  const DriverStateReader &read, bool query = false)
      : cache(cache), context(context), component(component),
        network(*component.paths), read(read), query(query),
        firstJoined(network.joined.empty() ? nullptr : &network.joined) {}

  uint32_t indexOf(uint64_t root) const {
    return std::lower_bound(component.roots.begin(), component.roots.end(),
                            root) -
           component.roots.begin();
  }

  // What the net or inside at `target` sees now.
  SwitchRoutes routes(uint32_t target) {
    return *collect(target, none, SIZE_MAX);
  }

  // What the module drives at an output: everything that reaches the inside,
  // but not by way of the net around it. Nothing if there are too many routes.
  std::optional<SwitchRoutes>
  routesInto(const PathSwitchNetwork::Output &output) {
    return reduced(output.node, network.nodes[output.node].outer);
  }

  // What a net with a delay passes on when it takes its value. Nothing if there
  // are too many routes.
  std::optional<SwitchRoutes> routesToHold(uint32_t target) {
    return reduced(target, none);
  }

  // Resolves the first node of `routes`, resolving upstream unidirectional MOS
  // sources completely (wired rules and stored charge) before passing their
  // strengths onward (IEEE 1800-2023 6.6.4, 28.7, 28.8, 28.12-28.15).
  uint16_t resolve(const SwitchRoutes &routes,
                   bool includeTargetChargeOnPureHiZ) const {
    if (routes.drives.empty() && routes.charges.empty())
      return strengthBit(0);
    if (routes.nodes.size() == 1 && routes.drives.size() == 1 &&
        routes.charges.empty())
      return routes.drives.front().strengths;
    NetworkResolver<true> resolver(routes.nodes.size());
    for (size_t i = 0; i != routes.nodes.size(); ++i)
      resolver.setResolution(i, network.nodes[routes.nodes[i]].resolution);
    for (const SwitchRoutes::Drive &drive : routes.drives)
      resolver.addDrive(drive.node, drive.strengths);
    for (const SwitchRoutes::Charge &charge : routes.charges)
      resolver.addCharge(charge.node, charge.strengths, charge.level,
                         charge.capacity);
    for (const SwitchRoutes::Link &link : routes.links)
      resolver.addDevice(link.source, link.node, link.definiteReduction,
                         link.possibleReduction, link.directed);
    return resolver.resolve(0, includeTargetChargeOnPureHiZ);
  }

  // The strengths of the first node of `routes` without falling back to the
  // target cluster's stored charge on pure HiZ (for trireg capacitive entry).
  uint16_t active(const SwitchRoutes &routes) const {
    return resolve(routes, /*includeTargetChargeOnPureHiZ=*/false);
  }

  uint16_t strengths(const SwitchRoutes &routes) const {
    return resolve(routes, /*includeTargetChargeOnPureHiZ=*/true);
  }

  // The strengths that decide both what the root at `index` shows and whether
  // it passes on without its delay (6.6.4, 28.16.2): active drives, falling
  // back to stored charge for non-trireg nets. A trireg keeps Z on pure HiZ so
  // it enters capacitive storage at once while keeping its decay timer.
  uint16_t netStrengths(uint32_t index, const SwitchRoutes &routes) const {
    return network.nodes[index].resolution == 9 ? active(routes)
                                                : strengths(routes);
  }

  // Calls `note` with each drive that surely conducts to the first node.
  template <typename Note>
  void forEachSureDrive(const SwitchRoutes &routes, Note note) const {
    std::vector<uint32_t> firstLink(routes.nodes.size() + 1);
    for (const SwitchRoutes::Link &link : routes.links)
      ++firstLink[link.node + 1];
    std::partial_sum(firstLink.begin(), firstLink.end(), firstLink.begin());
    std::vector<uint8_t> sure(routes.nodes.size());
    std::vector<uint32_t> work{0};
    sure[0] = 1;
    for (size_t i = 0; i != work.size(); ++i) {
      uint32_t u = work[i];
      for (uint32_t e = firstLink[u]; e != firstLink[u + 1]; ++e) {
        const SwitchRoutes::Link &link = routes.links[e];
        if (link.definiteReduction != 5 && !std::exchange(sure[link.source], 1))
          work.push_back(link.source);
      }
    }
    for (const SwitchRoutes::Drive &drive : routes.drives)
      if (sure[drive.node])
        note(drive.strengths);
  }

  // For each node the first of all nodes that are one net with it.
  std::vector<uint32_t> joinNodes() const {
    std::vector<uint32_t> first(network.nodes.size());
    std::iota(first.begin(), first.end(), 0);
    auto find = [&](uint32_t at) {
      while (first[at] != at)
        at = first[at] = first[first[at]];
      return at;
    };
    auto splits = [&](uint32_t at) {
      return isDelayed(at) || forced(at).has_value();
    };
    for (uint32_t at = 0; at != network.nodes.size(); ++at)
      for (const PathSwitchNetwork::Device &device : network.nodes[at].devices)
        if (!device.directed && !device.resistive && device.source < at &&
            stateOf(device) == 1 && !splits(at) && !splits(device.source)) {
          uint32_t a = find(at), b = find(device.source);
          first[std::max(a, b)] = std::min(a, b);
        }
    for (uint32_t at = 0; at != network.nodes.size(); ++at)
      first[at] = find(at);
    return first;
  }

private:
  static constexpr uint32_t none = PathSwitchNetwork::none;

  bool isDelayed(uint32_t node) const {
    return node < component.delayed.size() && component.delayed[node];
  }

  uint8_t stateOf(const PathSwitchNetwork::Device &device) const {
    return device.controlled
               ? cache.controlledPassStates.at(device.passSwitchId)
               : 1;
  }

  std::optional<uint16_t> forced(uint32_t node) const {
    if (context->forceBitCount == 0)
      return std::nullopt;
    return forcedStrengths(cache, context, network.nodes[node].root, read);
  }

  uint32_t joined(uint32_t node) {
    if (!firstJoined) {
      ownJoined = joinNodes();
      firstJoined = &ownJoined;
    }
    return (*firstJoined)[node];
  }

  // Adds the sources of a node itself.
  void addSources(SwitchRoutes &routes, uint32_t at) {
    const PathSwitchNetwork::Node &from = network.nodes[routes.nodes[at]];
    auto addDrive = [&](uint16_t strengths) {
      if (strengths != strengthBit(0))
        routes.drives.push_back({at, strengths});
    };
    if (from.outer == none) {
      addDrive(implicitNetStrength(from.resolution));
      if (from.resolution == 9)
        for (uint64_t member : cache.members.at(from.root))
          if (auto stored = cache.chargeStrengthByBit.find(member);
              stored != cache.chargeStrengthByBit.end()) {
            auto capacity = cache.chargeCapacityByBit.find(member);
            routes.charges.push_back(
                {at,
                 storedChargeStrengths(bit(context->stateValue, member),
                                       bit(context->stateUnknown, member),
                                       stored->second),
                 stored->second,
                 capacity == cache.chargeCapacityByBit.end()
                     ? stored->second
                     : capacity->second});
          }
    }
    if (!from.drivers.empty()) {
      auto drivers = cache.driverBits.at(from.root);
      for (size_t index : from.drivers) {
        const NetDriverBit &driver = drivers.begin()[index];
        uint64_t offset =
            query && driver.mirrorsNet ? driver.netOffset : driver.valueOffset;
        addDrive(driverStrengths(read(false, offset), read(true, offset),
                                 driver.strength0, driver.strength1));
      }
    }
    for (uint64_t key : from.delayedDevices)
      addDrive(context->delayedMosContributions.at(key));
  }

  std::optional<SwitchRoutes> reduced(uint32_t target, uint32_t without) {
    std::optional<SwitchRoutes> result =
        collect(target, without, network.mostRoutes);
    if (result)
      RouteReducer(network, *result).run();
    return result;
  }

  // The part of the network that conducts to `target` now, up to the paths and
  // the nets with a delay, and then what those pass on. Does not go to
  // `without`. Equal subgraphs are merged during collection; gives up if the
  // merged result has more than `most` nets and devices.
  std::optional<SwitchRoutes> collect(uint32_t target, uint32_t without,
                                      size_t most) {
    SwitchRoutes result;
    std::vector<uint32_t> &nodes = result.nodes;
    std::vector<uint32_t> place(network.nodes.size(), none);
    struct Entry {
      uint32_t at;
      const SwitchRoutes *routes;
      // Whether the routes begin at the net itself and not at an inside.
      bool isNet;
    };
    std::vector<Entry> entries;
    auto visit = [&](uint32_t node) {
      if (place[node] == none) {
        place[node] = nodes.size();
        nodes.push_back(node);
      }
      return place[node];
    };
    visit(target);
    for (uint32_t at = 0; at != nodes.size(); ++at) {
      uint32_t index = nodes[at];
      // A path follows its module also under a force (10.6.2).
      if (at || without == none)
        if (auto strengths = forced(index)) {
          result.drives.push_back({at, *strengths});
          continue;
        }
      if (isDelayed(index) && (at || query)) {
        if (const SwitchRoutesRef &held = network.held[index])
          entries.push_back({at, held.get(), true});
        continue;
      }
      addSources(result, at);
      const PathSwitchNetwork::Node &from = network.nodes[index];
      if (from.outer != none && from.outer != without)
        result.links.push_back({at, visit(from.outer), SwitchRoutes::sameNet,
                                SwitchRoutes::sameNet});
      for (const PathSwitchNetwork::Device &device : from.devices) {
        uint8_t state = stateOf(device);
        if (state == 0 || device.source == without)
          continue;
        // An unconditional nonresistive directed connection is an input port
        // (32.4.4). Even supply strength crosses it unchanged.
        uint8_t reduction = device.resistive ? 1
                            : (device.directed && !device.controlled)
                                ? SwitchRoutes::sameNet
                                : 0;
        result.links.push_back({at, visit(device.source),
                                state == 1 ? reduction : uint8_t{5}, reduction,
                                device.directed});
      }
      for (uint32_t output : from.outputs)
        if (const SwitchRoutesRef &visible = network.outputs[output].visible;
            visible && !(visible->drives.empty() && visible->charges.empty()))
          entries.push_back({at, visible.get(), false});
    }
    if (nodes.size() + result.links.size() > most)
      return std::nullopt;
    if (entries.empty())
      return result;

    // A net on the route of a value stops it if every way on from `at` leads
    // over that net. When the contracted `current` graph has no joined class
    // split by `without`, this is dominance in the contracted graph and every
    // stop query is O(1).
    const uint32_t current = nodes.size();
    const size_t currentLinks = result.links.size();
    std::vector<uint32_t> currentFirstLink(current + 1);
    for (size_t i = 0; i != currentLinks; ++i)
      ++currentFirstLink[result.links[i].node + 1];
    std::partial_sum(currentFirstLink.begin(), currentFirstLink.end(),
                     currentFirstLink.begin());

    bool useDom = current > 4;
    if (useDom && without != none) {
      uint32_t withoutNet = joined(without);
      for (uint32_t i = 0; i != current; ++i)
        if (joined(nodes[i]) == withoutNet) {
          useDom = false;
          break;
        }
    }
    std::vector<uint32_t> classOfNet, rpoNum, domTin, domTout;
    if (useDom) {
      classOfNet.assign(network.nodes.size(), none);
      uint32_t classCount = 0;
      for (uint32_t i = 0; i != current; ++i) {
        uint32_t net = joined(nodes[i]);
        if (classOfNet[net] == none)
          classOfNet[net] = classCount++;
      }
      std::vector<std::vector<uint32_t>> succ(classCount), pred(classCount);
      for (size_t i = 0; i != currentLinks; ++i) {
        uint32_t u = classOfNet[joined(nodes[result.links[i].node])];
        uint32_t v = classOfNet[joined(nodes[result.links[i].source])];
        if (u != v) {
          succ[u].push_back(v);
          pred[v].push_back(u);
        }
      }
      // Iterative DFS post-order from class 0.
      std::vector<uint8_t> visited(classCount);
      std::vector<uint32_t> postOrder;
      postOrder.reserve(classCount);
      std::vector<std::pair<uint32_t, size_t>> dfsStack{{0, 0}};
      visited[0] = 1;
      while (!dfsStack.empty()) {
        auto &[u, next] = dfsStack.back();
        if (next != succ[u].size()) {
          uint32_t v = succ[u][next++];
          if (!std::exchange(visited[v], 1))
            dfsStack.push_back({v, 0});
          continue;
        }
        postOrder.push_back(u);
        dfsStack.pop_back();
      }
      uint32_t R = postOrder.size();
      std::vector<uint32_t> rpo(postOrder.rbegin(), postOrder.rend());
      rpoNum.assign(classCount, none);
      for (uint32_t i = 0; i != R; ++i)
        rpoNum[rpo[i]] = i;
      std::vector<uint32_t> idom(R, none);
      idom[0] = 0;
      auto intersect = [&](uint32_t b1, uint32_t b2) {
        while (b1 != b2) {
          while (b1 > b2)
            b1 = idom[b1];
          while (b2 > b1)
            b2 = idom[b2];
        }
        return b1;
      };
      for (bool again = true; std::exchange(again, false);)
        for (uint32_t i = 1; i != R; ++i) {
          uint32_t c = rpo[i];
          uint32_t newIdom = none;
          for (uint32_t p : pred[c]) {
            uint32_t pr = rpoNum[p];
            if (pr != none && idom[pr] != none)
              newIdom = newIdom == none ? pr : intersect(pr, newIdom);
          }
          if (newIdom != none && idom[i] != newIdom) {
            idom[i] = newIdom;
            again = true;
          }
        }
      std::vector<std::vector<uint32_t>> domKids(R);
      for (uint32_t i = 1; i != R; ++i)
        if (idom[i] != none)
          domKids[idom[i]].push_back(i);
      domTin.assign(R, 0);
      domTout.assign(R, 0);
      uint32_t timer = 0;
      std::vector<std::pair<uint32_t, size_t>> tourStack{{0, 0}};
      domTin[0] = timer++;
      while (!tourStack.empty()) {
        auto &[u, next] = tourStack.back();
        if (next != domKids[u].size()) {
          uint32_t v = domKids[u][next++];
          domTin[v] = timer++;
          tourStack.push_back({v, 0});
          continue;
        }
        domTout[u] = timer;
        tourStack.pop_back();
      }
    }

    std::map<uint32_t, std::vector<uint8_t>> openWithout;
    std::vector<uint32_t> bfsWork;
    auto stops = [&](uint32_t passed, uint32_t at) {
      if (passed == without)
        return true;
      uint32_t net = joined(passed);
      if (useDom) {
        uint32_t cid = classOfNet[net];
        if (cid == none)
          return false;
        uint32_t r = rpoNum[cid];
        uint32_t atR = rpoNum[classOfNet[joined(nodes[at])]];
        return domTin[r] <= domTin[atR] && domTout[atR] <= domTout[r];
      }
      auto [found, first] = openWithout.try_emplace(net);
      std::vector<uint8_t> &open = found->second;
      if (first) {
        bool present = false;
        for (uint32_t i = 0; i != current && !present; ++i)
          present = joined(nodes[i]) == net;
        if (present) {
          open.assign(current, 0);
          bfsWork.clear();
          if (joined(nodes[0]) != net) {
            open[0] = 1;
            bfsWork.push_back(0);
          }
          for (size_t i = 0; i != bfsWork.size(); ++i) {
            uint32_t u = bfsWork[i];
            for (uint32_t e = currentFirstLink[u]; e != currentFirstLink[u + 1];
                 ++e) {
              uint32_t v = result.links[e].source;
              if (!open[v] && joined(nodes[v]) != net) {
                open[v] = 1;
                bfsWork.push_back(v);
              }
            }
          }
        }
      }
      return !open.empty() && !open[at];
    };

    // Drop entries whose root is already stopped before deciding how to splice.
    size_t liveEntries = 0;
    for (const Entry &entry : entries)
      if (entry.isNet || !stops(entry.routes->nodes[0], entry.at))
        entries[liveEntries++] = entry;
    entries.resize(liveEntries);
    if (entries.empty())
      return result;

    auto sortByNode = [&](auto &list) {
      if (list.size() <= 1)
        return;
      bool sorted = true;
      for (size_t i = 1; i != list.size(); ++i)
        if (list[i].node < list[i - 1].node) {
          sorted = false;
          break;
        }
      if (sorted)
        return;
      std::vector<uint32_t> start(nodes.size() + 1);
      for (const auto &item : list)
        ++start[item.node + 1];
      std::partial_sum(start.begin(), start.end(), start.begin());
      std::decay_t<decltype(list)> ordered(list.size());
      for (const auto &item : list)
        ordered[start[item.node]++] = item;
      list = std::move(ordered);
    };

    // Fast path for one unstopped entry that fits without merging.
    if (entries.size() == 1) {
      const Entry &entry = entries[0];
      const SwitchRoutes &from = *entry.routes;
      bool anyStopped = false;
      for (size_t i = entry.isNet ? 1 : 0; i != from.nodes.size(); ++i)
        if (stops(from.nodes[i], entry.at)) {
          anyStopped = true;
          break;
        }
      if (!anyStopped && nodes.size() + from.nodes.size() +
                                 result.links.size() + from.links.size() <=
                             most) {
        if (!entry.isNet) {
          uint32_t base = nodes.size();
          result.links.push_back(
              {entry.at, base, SwitchRoutes::sameNet, SwitchRoutes::sameNet});
          nodes.insert(nodes.end(), from.nodes.begin(), from.nodes.end());
          result.links.reserve(result.links.size() + from.links.size());
          for (SwitchRoutes::Link link : from.links) {
            link.node += base;
            link.source += base;
            result.links.push_back(link);
          }
          result.drives.reserve(result.drives.size() + from.drives.size());
          for (SwitchRoutes::Drive drive : from.drives) {
            drive.node += base;
            result.drives.push_back(drive);
          }
          result.charges.reserve(result.charges.size() + from.charges.size());
          for (SwitchRoutes::Charge charge : from.charges) {
            charge.node += base;
            result.charges.push_back(charge);
          }
        } else {
          uint32_t base = nodes.size() - 1;
          auto mapNode = [&](uint32_t k) { return k ? base + k : entry.at; };
          nodes.insert(nodes.end(), from.nodes.begin() + 1, from.nodes.end());
          result.links.reserve(result.links.size() + from.links.size());
          for (SwitchRoutes::Link link : from.links) {
            link.node = mapNode(link.node);
            link.source = mapNode(link.source);
            result.links.push_back(link);
          }
          result.drives.reserve(result.drives.size() + from.drives.size());
          for (SwitchRoutes::Drive drive : from.drives) {
            drive.node = mapNode(drive.node);
            result.drives.push_back(drive);
          }
          result.charges.reserve(result.charges.size() + from.charges.size());
          for (SwitchRoutes::Charge charge : from.charges) {
            charge.node = mapNode(charge.node);
            result.charges.push_back(charge);
          }
        }
        sortByNode(result.links);
        sortByNode(result.drives);
        sortByNode(result.charges);
        return result;
      }
    }

    // General path: compute SCCs bottom-up (iterative Tarjan), drop silent
    // subgraphs, and intern equal nodes and cycles while collecting so the
    // route limit counts the merged size.
    struct VecHash {
      size_t operator()(const std::vector<uint64_t> &key) const noexcept {
        uint64_t h = 14695981039346656037ULL;
        for (uint64_t v : key) {
          h ^= v;
          h *= 1099511628211ULL;
        }
        return static_cast<size_t>(h);
      }
    };
    std::unordered_map<std::vector<uint64_t>, uint32_t, VecHash> nodeIntern;
    std::unordered_map<std::vector<uint64_t>, std::vector<uint32_t>, VecHash>
        sccIntern;
    std::vector<uint32_t> fromFirstLink, fromFirstDrive, fromFirstCharge;
    std::vector<uint8_t> stopped, onStack, inScc;
    std::vector<uint32_t> dfn, low, tarjanStack, resId, scc, sccPos;
    struct Frame {
      uint32_t v;
      uint32_t edge;
    };
    std::vector<Frame> callStack;
    std::vector<uint64_t> key;
    std::vector<SwitchRoutes::Link> outLinks;
    std::vector<uint16_t> outDrives;
    std::vector<SwitchRoutes::Charge> outCharges;
    bool attached = false;

    for (const Entry &entry : entries) {
      const SwitchRoutes &from = *entry.routes;
      const uint32_t n = from.nodes.size();
      fromFirstLink.assign(n + 1, 0);
      for (const SwitchRoutes::Link &link : from.links)
        ++fromFirstLink[link.node + 1];
      std::partial_sum(fromFirstLink.begin(), fromFirstLink.end(),
                       fromFirstLink.begin());
      fromFirstDrive.assign(n + 1, 0);
      for (const SwitchRoutes::Drive &drive : from.drives)
        ++fromFirstDrive[drive.node + 1];
      std::partial_sum(fromFirstDrive.begin(), fromFirstDrive.end(),
                       fromFirstDrive.begin());
      fromFirstCharge.assign(n + 1, 0);
      for (const SwitchRoutes::Charge &charge : from.charges)
        ++fromFirstCharge[charge.node + 1];
      std::partial_sum(fromFirstCharge.begin(), fromFirstCharge.end(),
                       fromFirstCharge.begin());

      stopped.assign(n, 0);
      auto isStopped = [&](uint32_t v) -> bool {
        if (entry.isNet && v == 0)
          return false;
        uint8_t &s = stopped[v];
        if (!s)
          s = stops(from.nodes[v], entry.at) ? 2 : 1;
        return s == 2;
      };
      dfn.assign(n, none);
      low.assign(n, 0);
      onStack.assign(n, 0);
      inScc.assign(n, 0);
      resId.assign(n, none);
      sccPos.assign(n, 0);
      tarjanStack.clear();
      callStack.clear();
      uint32_t nextDfn = 0;

      auto pushNode = [&](uint32_t v) {
        dfn[v] = low[v] = nextDfn++;
        onStack[v] = 1;
        tarjanStack.push_back(v);
        callStack.push_back({v, fromFirstLink[v]});
      };

      auto collectLocalSources = [&](uint32_t v) {
        outDrives.clear();
        for (uint32_t i = fromFirstDrive[v]; i != fromFirstDrive[v + 1]; ++i)
          outDrives.push_back(from.drives[i].strengths);
        std::sort(outDrives.begin(), outDrives.end());
        outDrives.erase(std::unique(outDrives.begin(), outDrives.end()),
                        outDrives.end());
        outCharges.clear();
        for (uint32_t i = fromFirstCharge[v]; i != fromFirstCharge[v + 1]; ++i)
          outCharges.push_back(from.charges[i]);
        std::sort(
            outCharges.begin(), outCharges.end(),
            [](const SwitchRoutes::Charge &a, const SwitchRoutes::Charge &b) {
              return std::tie(a.capacity, a.level, a.strengths) <
                     std::tie(b.capacity, b.level, b.strengths);
            });
        outCharges.erase(std::unique(outCharges.begin(), outCharges.end(),
                                     [](const SwitchRoutes::Charge &a,
                                        const SwitchRoutes::Charge &b) {
                                       return a.capacity == b.capacity &&
                                              a.level == b.level &&
                                              a.strengths == b.strengths;
                                     }),
                         outCharges.end());
      };

      pushNode(0);
      while (!callStack.empty()) {
        Frame &frame = callStack.back();
        uint32_t v = frame.v;
        if (frame.edge != fromFirstLink[v + 1]) {
          uint32_t w = from.links[frame.edge++].source;
          if (isStopped(w))
            continue;
          if (dfn[w] == none)
            pushNode(w);
          else if (onStack[w])
            low[v] = std::min(low[v], dfn[w]);
          continue;
        }
        callStack.pop_back();
        if (!callStack.empty())
          low[callStack.back().v] = std::min(low[callStack.back().v], low[v]);
        if (low[v] != dfn[v])
          continue;

        scc.clear();
        while (true) {
          uint32_t w = tarjanStack.back();
          tarjanStack.pop_back();
          onStack[w] = 0;
          scc.push_back(w);
          if (w == v)
            break;
        }

        bool selfLoop = false;
        if (scc.size() == 1)
          for (uint32_t i = fromFirstLink[v]; i != fromFirstLink[v + 1]; ++i)
            if (from.links[i].source == v) {
              selfLoop = true;
              break;
            }

        if (scc.size() == 1 && !selfLoop) {
          collectLocalSources(v);
          outLinks.clear();
          for (uint32_t i = fromFirstLink[v]; i != fromFirstLink[v + 1]; ++i) {
            const SwitchRoutes::Link &link = from.links[i];
            if (isStopped(link.source) || resId[link.source] == none)
              continue;
            outLinks.push_back({0, resId[link.source], link.definiteReduction,
                                link.possibleReduction, link.directed});
          }
          std::sort(
              outLinks.begin(), outLinks.end(),
              [](const SwitchRoutes::Link &a, const SwitchRoutes::Link &b) {
                return std::tie(a.source, a.definiteReduction,
                                a.possibleReduction, a.directed) <
                       std::tie(b.source, b.definiteReduction,
                                b.possibleReduction, b.directed);
              });
          outLinks.erase(std::unique(outLinks.begin(), outLinks.end()),
                         outLinks.end());

          if (entry.isNet && v == 0) {
            resId[0] = entry.at;
            for (uint16_t s : outDrives)
              result.drives.push_back({entry.at, s});
            for (SwitchRoutes::Charge c : outCharges) {
              c.node = entry.at;
              result.charges.push_back(c);
            }
            for (SwitchRoutes::Link link : outLinks) {
              link.node = entry.at;
              result.links.push_back(link);
            }
            if (nodes.size() + result.links.size() > most)
              return std::nullopt;
            continue;
          }

          if (outDrives.empty() && outCharges.empty() && outLinks.empty()) {
            resId[v] = none;
            continue;
          }

          key.clear();
          key.push_back(from.nodes[v]);
          for (uint16_t s : outDrives)
            key.push_back(uint64_t{1} << 32 | s);
          for (const SwitchRoutes::Charge &c : outCharges)
            key.push_back(uint64_t{2} << 32 | uint64_t{c.capacity} << 24 |
                          uint64_t{c.level} << 16 | c.strengths);
          for (const SwitchRoutes::Link &link : outLinks)
            key.push_back(uint64_t{3} << 49 | uint64_t{link.source} << 17 |
                          uint64_t{link.directed} << 16 |
                          uint64_t{link.definiteReduction} << 8 |
                          link.possibleReduction);

          auto [it, inserted] = nodeIntern.try_emplace(key, nodes.size());
          if (!inserted) {
            resId[v] = it->second;
            continue;
          }
          uint32_t id = it->second;
          resId[v] = id;
          nodes.push_back(from.nodes[v]);
          for (uint16_t s : outDrives)
            result.drives.push_back({id, s});
          for (SwitchRoutes::Charge c : outCharges) {
            c.node = id;
            result.charges.push_back(c);
          }
          for (SwitchRoutes::Link link : outLinks) {
            link.node = id;
            result.links.push_back(link);
          }
          if (nodes.size() + result.links.size() > most)
            return std::nullopt;
          continue;
        }

        // Non-trivial SCC: keep if any node in the cycle has a source or an
        // edge to a live node outside the cycle.
        for (uint32_t w : scc)
          inScc[w] = 1;
        bool sccLive = false;
        for (uint32_t w : scc) {
          if (fromFirstDrive[w] != fromFirstDrive[w + 1] ||
              fromFirstCharge[w] != fromFirstCharge[w + 1]) {
            sccLive = true;
            break;
          }
          for (uint32_t i = fromFirstLink[w]; i != fromFirstLink[w + 1]; ++i) {
            uint32_t s = from.links[i].source;
            if (!isStopped(s) && !inScc[s] && resId[s] != none) {
              sccLive = true;
              break;
            }
          }
          if (sccLive)
            break;
        }
        if (!sccLive) {
          for (uint32_t w : scc) {
            inScc[w] = 0;
            resId[w] = none;
          }
          continue;
        }

        bool canIntern = !(entry.isNet && inScc[0]);
        if (canIntern) {
          std::sort(scc.begin(), scc.end(), [&](uint32_t a, uint32_t b) {
            return from.nodes[a] < from.nodes[b];
          });
          for (size_t i = 1; i != scc.size(); ++i)
            if (from.nodes[scc[i]] == from.nodes[scc[i - 1]]) {
              canIntern = false;
              break;
            }
        }
        if (canIntern) {
          for (size_t i = 0; i != scc.size(); ++i)
            sccPos[scc[i]] = i;
          key.clear();
          key.push_back(scc.size());
          for (uint32_t w : scc) {
            key.push_back(from.nodes[w]);
            collectLocalSources(w);
            for (uint16_t s : outDrives)
              key.push_back(uint64_t{1} << 32 | s);
            for (const SwitchRoutes::Charge &c : outCharges)
              key.push_back(uint64_t{2} << 32 | uint64_t{c.capacity} << 24 |
                            uint64_t{c.level} << 16 | c.strengths);
            size_t linkStart = key.size();
            for (uint32_t i = fromFirstLink[w]; i != fromFirstLink[w + 1];
                 ++i) {
              const SwitchRoutes::Link &link = from.links[i];
              uint32_t s = link.source;
              if (isStopped(s))
                continue;
              if (inScc[s])
                key.push_back(uint64_t{4} << 49 | uint64_t{sccPos[s]} << 17 |
                              uint64_t{link.directed} << 16 |
                              uint64_t{link.definiteReduction} << 8 |
                              link.possibleReduction);
              else if (resId[s] != none)
                key.push_back(uint64_t{3} << 49 | uint64_t{resId[s]} << 17 |
                              uint64_t{link.directed} << 16 |
                              uint64_t{link.definiteReduction} << 8 |
                              link.possibleReduction);
            }
            std::sort(key.begin() + linkStart, key.end());
            key.erase(std::unique(key.begin() + linkStart, key.end()),
                      key.end());
            key.push_back(UINT64_MAX);
          }
          auto foundScc = sccIntern.find(key);
          if (foundScc != sccIntern.end()) {
            for (size_t i = 0; i != scc.size(); ++i) {
              resId[scc[i]] = foundScc->second[i];
              inScc[scc[i]] = 0;
            }
            continue;
          }
        }

        std::vector<uint32_t> createdIds;
        if (canIntern)
          createdIds.reserve(scc.size());
        for (uint32_t w : scc) {
          if (entry.isNet && w == 0) {
            resId[w] = entry.at;
          } else {
            uint32_t id = nodes.size();
            resId[w] = id;
            nodes.push_back(from.nodes[w]);
            if (canIntern)
              createdIds.push_back(id);
          }
        }
        for (uint32_t w : scc) {
          uint32_t id = resId[w];
          collectLocalSources(w);
          for (uint16_t s : outDrives)
            result.drives.push_back({id, s});
          for (SwitchRoutes::Charge c : outCharges) {
            c.node = id;
            result.charges.push_back(c);
          }
          outLinks.clear();
          for (uint32_t i = fromFirstLink[w]; i != fromFirstLink[w + 1]; ++i) {
            const SwitchRoutes::Link &link = from.links[i];
            uint32_t s = link.source;
            if (isStopped(s) || resId[s] == none)
              continue;
            outLinks.push_back({id, resId[s], link.definiteReduction,
                                link.possibleReduction, link.directed});
          }
          std::sort(
              outLinks.begin(), outLinks.end(),
              [](const SwitchRoutes::Link &a, const SwitchRoutes::Link &b) {
                return std::tie(a.source, a.definiteReduction,
                                a.possibleReduction, a.directed) <
                       std::tie(b.source, b.definiteReduction,
                                b.possibleReduction, b.directed);
              });
          outLinks.erase(std::unique(outLinks.begin(), outLinks.end()),
                         outLinks.end());
          for (const SwitchRoutes::Link &link : outLinks)
            result.links.push_back(link);
        }
        for (uint32_t w : scc)
          inScc[w] = 0;
        if (canIntern)
          sccIntern.emplace(std::move(key), std::move(createdIds));
        if (nodes.size() + result.links.size() > most)
          return std::nullopt;
      }

      if (!entry.isNet) {
        if (resId[0] != none) {
          result.links.push_back({entry.at, resId[0], SwitchRoutes::sameNet,
                                  SwitchRoutes::sameNet});
          attached = true;
        }
      } else {
        attached = true;
      }
      if (nodes.size() + result.links.size() > most)
        return std::nullopt;
    }

    if (attached) {
      sortByNode(result.links);
      sortByNode(result.drives);
      sortByNode(result.charges);
    }
    return result;
  }

  const NetAliasCache &cache;
  const talos_rt_context *context;
  const NetPassComponent &component;
  const PathSwitchNetwork &network;
  const DriverStateReader &read;
  bool query;
  const std::vector<uint32_t> *firstJoined;
  std::vector<uint32_t> ownJoined;
};

// Group simultaneous bits of a resolved change. A second resolution in the
// same time slot gets its own sequence number, just as for a variable write.
struct NetPathBatch {
  ScheduledNBA *first = nullptr;
  std::map<std::tuple<size_t, uint64_t, bool>, ScheduledNBA *> more;

  uint64_t add(talos_rt_context *context, size_t dest, uint64_t bit,
               uint64_t due, bool recovery) {
    auto &group =
        !recovery &&
                (!first || (first->dueTime == due && first->bitOffset == dest))
            ? first
            : more[{dest, due, recovery}];
    if (!group) {
      group = allocatePathDelivery(context, due);
      if (!group)
        return 0;
      group->commitGuard = NBACommitGuard::NetDelivery;
      group->bitOffset = dest;
      group->pathStart = bit;
      group->bitWidth = bit + 1;
      if (context->saif) {
        group->saifCause = talos_rt_saif_capture_cause_unlocked(context);
        talos_rt_saif_event_issued_unlocked(context, *group);
      }
    }
    group->pathStart = std::min(group->pathStart, bit);
    group->bitWidth = std::max(group->bitWidth, bit + 1);
    ++group->livePathBits;
    return group->sequence;
  }
};

static uint8_t pathSymbol(uint16_t strengths, bool twoState) {
  auto [value, unknown] = runtime::resolvedBit(strengths);
  // A released strength pair still has a turn-off delay. Conversion to a
  // two-state net value follows resolution with the other drives (28.12).
  return unknown && !value && twoState ? 0 : value | (unknown << 1);
}

// Takes a new drive behind a path output into the transitions of the output.
// Returns whether the output changed what it drives now.
static bool updatePathOutput(talos_rt_context *context,
                             ProceduralSpecifyPathState &paths, size_t index,
                             uint64_t bit, uint16_t drive, bool reveal,
                             std::optional<uint8_t> deposited,
                             NetPathBatch &batch) {
  auto &dest = paths.dests[index];
  auto &target = dest.net[bit];
  if (!reveal && target.requested == drive)
    return false;
  target.requested = drive;
  auto &pending = dest.transitions[bit];
  uint16_t before = target.visible;
  // Release reveals the drivers immediately, including any change that took
  // place under the force (10.6.2).
  if (reveal) {
    while (!pending.empty())
      cancelPathEvent(context, pending.pop());
    target.visible = drive;
    return before != drive;
  }
  const bool two = context->twoState();
  const uint64_t now = context->schedulerTime;
  uint8_t visible = deposited.value_or(pathSymbol(target.visible, two));
  uint8_t from = pending.target(visible);
  uint8_t next = pathSymbol(drive, two);
  if (from != next) {
    auto timing = selectProceduralPath(context, dest, bit, from, next);
    if (context->schedulerStatus != TALOS_RT_OK)
      return false;
    uint64_t previous = now;
    pending.update(
        now, visible, next, timing,
        [&](auto event) {
          cancelPathEvent(context, event,
                          talos_rt_stable_handle_offset(dest.rootHandle, bit),
                          next);
        },
        [&](uint64_t due, uint8_t symbol) -> uint64_t {
          if (due == now) {
            target.visible =
                symbol == next ? drive : driverStrengths(false, !two, 6, 6);
            return 0;
          }
          bool recovery = due == previous;
          previous = due;
          return batch.add(context, index, bit, due, recovery);
        });
  }
  // A strength change within one symbol has no transition delay
  // (28.12, 30.5.1). Keep the strength with the live target, including
  // after rejection exposes a previous endpoint.
  if (pending.empty())
    target.visible = drive;
  else
    pending.last().strengths = drive;
  return target.visible != before;
}

// Whether the drives of a root show at once: at the start, and when a force
// ends (10.6.2).
static bool showsAtOnce(uint64_t root, bool initializing,
                        const std::vector<uint64_t> *released) {
  return initializing ||
         (released &&
          std::binary_search(released->begin(), released->end(), root));
}

static bool isPathSwitchRoot(const NetAliasCache &cache, uint64_t root) {
  auto component = cache.passComponentByRoot.find(root);
  return component != cache.passComponentByRoot.end() &&
         cache.passComponents.at(component->second).paths != nullptr;
}

// Takes the drives behind the path outputs of `roots` into their transitions.
// The roots of a PathSwitchNetwork take another way (settlePathNetwork).
static bool updateNetPaths(talos_rt_context *context,
                           const NetAliasCache &cache,
                           const std::vector<uint64_t> &roots,
                           bool useNativeState, bool initializing,
                           const std::vector<uint64_t> *released) {
  auto &paths = *context->proceduralSpecifyPaths;
  NetPathBatch batch;
  DriverStateReader read(context, useNativeState, false);
  for (uint64_t root : roots) {
    if (paths.hasSwitchNetworks && isPathSwitchRoot(cache, root))
      continue;
    auto found = paths.netRoots.find(root);
    if (found == paths.netRoots.end())
      continue;
    const NetPathRoot &node = found->second;
    bool reveal = showsAtOnce(root, initializing, released);
    // The next transition starts from the value that a VPI put gave the net,
    // as it does for a variable (30.5.3, 38.34).
    std::optional<uint8_t> deposited;
    if (!context->netDepositHolds.empty() &&
        context->netDepositHolds.count(root))
      deposited = bit(context->stateValue, root) |
                  (bit(context->stateUnknown, root) << 1);
    for (const auto &stage : node.stages) {
      uint16_t drive = 0;
      forEachPathDrive(
          context, paths, node, stage.inputs, read, [&](uint16_t contribution) {
            drive = drive ? combineStrengthRanges(drive, contribution,
                                                  node.resolution)
                          : contribution;
          });
      updatePathOutput(context, paths, stage.dest, stage.bit, drive, reveal,
                       deposited, batch);
      if (context->schedulerStatus != TALOS_RT_OK)
        return false;
    }
  }
  return true;
}

// Calls `add` with the strengths of each drive of `sourceRoot` itself.
// `stateBit(unknownPlane, offset)` reads the state; see below for `query`.
template <typename ReadState, typename Add>
static bool forEachRootDrive(const NetAliasCache &cache,
                             talos_rt_context *context, uint64_t sourceRoot,
                             const ReadState &stateBit, bool query, Add &&add) {
  if (cache.members.find(sourceRoot) == cache.members.end())
    return false;
  if (auto forced = forcedStrengths(cache, context, sourceRoot, stateBit)) {
    add(*forced);
    return true;
  }
  add(implicitNetStrength(cache.resolutionByRoot.at(sourceRoot)));
  if (const NetPathRoot *node = findPathRoot(context, sourceRoot)) {
    forEachPathDrive(context, *context->proceduralSpecifyPaths, *node,
                     node->outside, stateBit, add);
    return true;
  }
  forEachUnstagedDrive(cache, context, sourceRoot, stateBit, query, add);
  return true;
}

template <typename Resolver>
static void addRootCharges(const NetAliasCache &cache,
                           const talos_rt_context *context, uint64_t root,
                           Resolver &resolver, size_t local) {
  if (cache.chargeStrengthByBit.empty() || cache.resolutionByRoot.at(root) != 9)
    return;
  for (uint64_t member : cache.members.at(root))
    if (auto stored = cache.chargeStrengthByBit.find(member);
        stored != cache.chargeStrengthByBit.end()) {
      auto capacity = cache.chargeCapacityByBit.find(member);
      resolver.addCharge(
          local,
          storedChargeStrengths(bit(context->stateValue, member),
                                bit(context->stateUnknown, member),
                                stored->second),
          stored->second,
          capacity == cache.chargeCapacityByBit.end() ? stored->second
                                                      : capacity->second);
    }
}

static uint16_t ownTriregCharge(const NetAliasCache &cache, uint64_t root,
                                bool value, bool unknown) {
  for (uint64_t bitIndex : cache.members.at(root))
    if (auto charge = cache.chargeStrengthByBit.find(bitIndex);
        charge != cache.chargeStrengthByBit.end())
      return storedChargeStrengths(value, unknown, charge->second);
  return strengthBit(0);
}

// IEEE 1800-2023 6.6.4.1, 6.6.4.2: a trireg in the capacitive state shows the
// strength of the shared charge while its stored value agrees with it, and the
// strength of its own charge otherwise (such as after one trireg in a joined
// network decays).
static uint16_t effectiveTriregStrength(const NetAliasCache &cache,
                                        const talos_rt_context *context,
                                        uint64_t root, uint16_t sharedStrengths,
                                        bool value, bool unknown) {
  if (sharedStrengths != strengthBit(0)) {
    auto [sv, su] = runtime::resolvedBit(sharedStrengths);
    bool agrees = context->twoState() ? (!unknown && value == (!su && sv))
                                      : (value == sv && unknown == su);
    if (agrees)
      return sharedStrengths;
  }
  return ownTriregCharge(cache, root, value, unknown);
}

static uint16_t withStoredCharge(const NetAliasCache &cache,
                                 const talos_rt_context *context, uint64_t root,
                                 uint16_t strengths) {
  // A trireg never takes its drivers' Z. In the capacitive state (or under an
  // uncertain connection) the switch sees the stored value, including its
  // decay to X (6.6.4, 28.16.2).
  if ((strengths & strengthBit(0)) != 0 && !cache.chargeStrengthByBit.empty() &&
      cache.resolutionByRoot.at(root) == 9)
    for (uint64_t bitIndex : cache.members.at(root))
      if (auto charge = cache.chargeStrengthByBit.find(bitIndex);
          charge != cache.chargeStrengthByBit.end())
        return combineActiveWithCharge(
            strengths,
            storedChargeStrengths(bit(context->stateValue, bitIndex),
                                  bit(context->stateUnknown, bitIndex),
                                  charge->second));
  return strengths;
}

// The strengths that a net with a delay, on no loop of switches, shows and
// passes on (IEEE 1800-2023 28.16): those from when it took its value.
static uint16_t heldStrengths(const NetAliasCache &cache,
                              const talos_rt_context *context, uint64_t root) {
  uint32_t id = cache.delayedRootId(root);
  uint16_t strengths =
      (id != UINT32_MAX && id < context->deliveredNetStrengths.size() &&
       context->deliveredNetStrengths[id] != 0)
          ? context->deliveredNetStrengths[id]
          : implicitNetStrength(cache.resolutionByRoot.at(root));
  return withStoredCharge(cache, context, root, strengths);
}

static bool setDeliveredStrength(const NetAliasCache &cache,
                                 talos_rt_context *context, uint64_t root,
                                 uint16_t strengths) {
  uint32_t id = cache.delayedRootId(root);
  if (id == UINT32_MAX)
    return false;
  if (context->deliveredNetStrengths.size() <= id)
    context->deliveredNetStrengths.resize(cache.delayedRootsList.size(), 0);
  uint16_t previous =
      context->deliveredNetStrengths[id] != 0
          ? context->deliveredNetStrengths[id]
          : implicitNetStrength(cache.resolutionByRoot.at(root));
  context->deliveredNetStrengths[id] = strengths;
  return previous != strengths;
}

void setDeliveredNetStrength(talos_rt_context *context, uint64_t root,
                             uint16_t strengths) {
  if (!context || context->netAliases.execution != context->execution)
    return;
  if (setDeliveredStrength(context->netAliases, context, root, strengths))
    context->noteStrengthChange();
}

// Calls `add` with each drive that the net at `source` contributes to the one
// at `target` of a component without a delayed loop.
template <typename ReadState, typename Add>
static bool forEachSourceDrive(const NetAliasCache &cache,
                               talos_rt_context *context,
                               const NetPassComponent &component, size_t source,
                               size_t target, const ReadState &stateBit,
                               bool query, Add &&add) {
  uint64_t root = component.roots[source];
  if (source != target && component.endsClosure(source)) {
    add(heldStrengths(cache, context, root));
    return true;
  }
  return forEachRootDrive(cache, context, root, stateBit, query, add);
}

// A switch network in which a net with a delay (IEEE 1800-2023 28.16) lies on a
// loop of switches.
class DelayedSwitchNetwork {
public:
  // Null if `root` belongs to no such network.
  static std::optional<DelayedSwitchNetwork>
  find(const NetAliasCache &cache, talos_rt_context *context, uint64_t root) {
    if (!cache.hasDelayedLoops)
      return std::nullopt;
    auto component = cache.passComponentByRoot.find(root);
    if (component == cache.passComponentByRoot.end())
      return std::nullopt;
    const NetPassComponent &pass = cache.passComponents.at(component->second);
    return pass.needsDriveRecords()
               ? std::optional(DelayedSwitchNetwork(cache, context, pass))
               : std::nullopt;
  }

  const std::vector<uint64_t> &getRoots() const { return component.roots; }

  size_t indexOf(uint64_t root) const {
    const std::vector<uint64_t> &roots = getRoots();
    return std::lower_bound(roots.begin(), roots.end(), root) - roots.begin();
  }

  using Record = SwitchNetRecord;
  using Sample = Record::Sample;

  // A pair of one-way devices need not have the same drive or control.
  // Check the actual pass switch, including its control, in this direction.
  bool reciprocal(size_t target, size_t source) const {
    for (auto &device : cache.passNeighbors.at(getRoots()[target]))
      if (device.root == getRoots()[source] && !device.directed &&
          (!device.controlled ||
           cache.controlledPassStates.at(device.passSwitchId) != 0))
        return true;
    return false;
  }

  // Record the part of the conducting channel that has reached this
  // boundary, up to the next delay. A newly closed switch cannot make a
  // signal that was already in flight into a return along the new link.
  std::vector<uint32_t> contacts(uint32_t root) const {
    std::vector<uint8_t> seen(getRoots().size());
    std::vector<uint32_t> connected{root};
    seen[root] = 1;
    for (size_t i = 0; i != connected.size(); ++i) {
      uint32_t here = connected[i];
      if (i && component.delayed[here])
        continue;
      for (const auto &edge : component.incoming[here])
        if (!seen[edge.index] && reciprocal(here, edge.index)) {
          seen[edge.index] = 1;
          connected.push_back(edge.index);
        }
    }
    return connected;
  }

  template <typename ReadState>
  bool update(const ReadState &stateBit, bool &changed) {
    const auto &roots = getRoots();
    std::vector<std::vector<uint32_t>> channels(roots.size());
    std::vector<uint8_t> separate(roots.size());
    for (uint32_t i = 0; i != roots.size(); ++i) {
      if (!component.delayed[i])
        continue;
      channels[i] = contacts(i);
      auto held = context->switchNetViews.find(roots[i]);
      separate[i] = held != context->switchNetViews.end() && held->second[i] &&
                    held->second[i]->contacts != channels[i];
    }
    for (uint32_t index = 0; index != roots.size(); ++index) {
      auto now = std::make_shared<Record>();
      now->contacts = std::move(channels[index]);
      auto &sample = now->sample;
      sample.push_back({index, {}, {}});
      if (!forEachRootDrive(cache, context, roots[index], stateBit,
                            /*query=*/false, [&](uint16_t strengths) {
                              sample.front().drives.push_back(strengths);
                            }))
        return false;
      for (const auto &edge : component.incoming[index]) {
        bool isReciprocal = reciprocal(index, edge.index);
        if (!separate[edge.index] && isReciprocal) {
          now->incoming.push_back({edge.index, edge.definiteReduction,
                                   edge.possibleReduction, false});
          continue;
        }
        uint32_t first = sample.size();
        auto view = passedOn(edge.index);
        if (component.loops[edge.index] != component.loops[index]) {
          // No connection can ever bring this input back. Its resolved
          // strength is sufficient, even at the end of an undelayed tap.
          uint16_t value = resolve(
              view, edge.index, [](uint16_t) {}, /*includeCharge=*/true);
          value = withStoredCharge(cache, context, roots[edge.index], value);
          sample.push_back({edge.index, {value}, {}});
        } else {
          append(sample, view, edge.index, index);
        }
        if (first < sample.size())
          sample.front().inputs.push_back({first, edge.definiteReduction,
                                           edge.possibleReduction,
                                           !isReciprocal});
      }
      auto &record = context->switchNetRecords[roots[index]];
      if (record && record->sample == sample &&
          record->incoming == now->incoming &&
          record->contacts == now->contacts)
        continue;
      now->version = ++context->switchNetVersion;
      record = std::move(now);
      changed = true;
    }
    return true;
  }

  // What the net at `target` can know now: itself, the nets without a delay
  // that conduct into it, and what the first nets with a delay pass on.
  SwitchNetView arriving(size_t target) const {
    const std::vector<uint64_t> &roots = getRoots();
    SwitchNetView view(roots.size());
    auto learn = [&](size_t index, const auto &record) {
      if (record && (!view[index] || view[index]->version < record->version))
        view[index] = record;
    };
    auto learnFrom = [&](size_t index) {
      if (auto known = context->switchNetViews.find(roots[index]);
          known != context->switchNetViews.end())
        for (size_t other = 0; other != roots.size(); ++other)
          learn(other, known->second[other]);
    };
    // A net does not forget, or two nets could pass old news on to each other.
    learnFrom(target);
    std::vector<uint8_t> visited(roots.size(), 0);
    std::vector<size_t> pending{target};
    visited[target] = 1;
    while (!pending.empty()) {
      size_t index = pending.back();
      pending.pop_back();
      auto record = context->switchNetRecords.find(roots[index]);
      if (record == context->switchNetRecords.end())
        continue;
      learn(index, record->second);
      for (const SwitchNetRecord::Device &device : record->second->incoming) {
        if (std::exchange(visited[device.source], 1))
          continue;
        if (component.delayed[device.source])
          learnFrom(device.source);
        else
          pending.push_back(device.source);
      }
    }
    return view;
  }

  // What the net at `target` shows and passes on: for a net with a delay, what
  // it knew when it took its value.
  SwitchNetView passedOn(size_t target) const {
    if (!component.delayed[target])
      return arriving(target);
    auto known = context->switchNetViews.find(getRoots()[target]);
    return known == context->switchNetViews.end()
               ? SwitchNetView(getRoots().size())
               : known->second;
  }

  // Copy a signal's upstream graph. Only a path through the receiving
  // node itself returns a drive. Stop that path there, keeping all other
  // inputs, including paths which have a common origin (28.8, 28.16).
  static void append(Sample &out, const SwitchNetView &view, uint32_t source,
                     uint32_t receiver) {
    if (!view[source])
      return;
    struct Input {
      uint32_t channel, node;
    };
    std::vector<Input> queue;
    std::vector<std::vector<uint32_t>> copies(view.size());
    size_t start = out.size();
    auto copy = [&](Input input) -> uint32_t {
      const auto &record = view[input.channel];
      if (!record)
        return UINT32_MAX;
      const auto &node = record->sample[input.node];
      if (node.index == receiver || (input.node && node.index == source))
        return UINT32_MAX;
      auto &numbers = copies[input.channel];
      if (numbers.empty())
        numbers.resize(record->sample.size(), UINT32_MAX);
      auto &number = numbers[input.node];
      if (number == UINT32_MAX) {
        number = out.size();
        out.push_back({node.index, node.drives, {}});
        queue.push_back(input);
      }
      return number;
    };
    copy({source, 0});
    for (size_t i = 0; i != queue.size(); ++i) {
      auto [channel, node] = queue[i];
      const auto &record = *view[channel];
      auto link = [&](Record::Device edge, Input input) {
        edge.source = copy(input);
        if (edge.source != UINT32_MAX)
          out[start + i].inputs.push_back(edge);
      };
      for (auto edge : record.sample[node].inputs)
        link(edge, {channel, edge.source});
      if (!node)
        for (auto edge : record.incoming)
          link(edge, {edge.source, 0});
    }
  }

  template <typename Note>
  uint16_t resolve(const SwitchNetView &view, size_t target, Note &&note,
                   bool includeCharge = false) const {
    Sample sample;
    append(sample, view, target, UINT32_MAX);
    if (sample.empty())
      return implicitNetStrength(cache.resolutionByRoot.at(getRoots()[target]));
    std::vector<uint8_t> surely(sample.size());
    if (context->saif) {
      std::vector<uint32_t> pending{0};
      surely[0] = 1;
      while (!pending.empty()) {
        uint32_t index = pending.back();
        pending.pop_back();
        for (auto edge : sample[index].inputs)
          if (edge.definiteReduction != 5 &&
              !std::exchange(surely[edge.source], 1))
            pending.push_back(edge.source);
      }
    }
    PassNetworkResolver network(sample.size());
    for (size_t i = 0; i != sample.size(); ++i) {
      auto &node = sample[i];
      uint64_t nodeRoot = getRoots()[node.index];
      network.setResolution(i, cache.resolutionByRoot.at(nodeRoot));
      addRootCharges(cache, context, nodeRoot, network, i);
      for (uint16_t strength : node.drives) {
        network.addDrive(i, strength);
        if (surely[i])
          note(strength);
      }
      for (auto edge : node.inputs)
        network.addDevice(edge.source, i, edge.definiteReduction,
                          edge.possibleReduction, edge.directed);
    }
    return network.resolve(0, includeCharge);
  }
  uint16_t resolve(const SwitchNetView &view, size_t target,
                   bool includeCharge = false) const {
    return resolve(view, target, [](uint16_t) {}, includeCharge);
  }

  DelayedSwitchNetwork(const NetAliasCache &cache, talos_rt_context *context,
                       const NetPassComponent &component)
      : cache(cache), context(context), component(component) {}

private:
  const NetAliasCache &cache;
  talos_rt_context *context;
  const NetPassComponent &component;
};

static bool sharedCharge(const NetAliasCache &cache, talos_rt_context *context,
                         uint64_t root, uint16_t &chargeStrengths,
                         bool query = false) {
  // IEEE 1800-2023 6.6.4 and 28.16: once every active driver is Z,
  // resolve the stored charges on the component at their declared
  // small/medium/large strengths. This is charge sharing; unlike an
  // active driver, a weaker stored charge can lose to a stronger one.
  // 6.6.4.1: the charge spreads over the capacitive network, the trireg
  // nets that conducting pass switches connect to this one.
  chargeStrengths = strengthBit(0);
  // IEEE 1800-2023 E.3: within one charge strength, the larger relative
  // strength of the capacitance decides. A net with no integer has the
  // strength level itself.
  std::array<unsigned, 8> largestCapacity{};
  auto capacityOf = [&](uint64_t member, uint8_t strength) -> unsigned {
    auto capacity = cache.chargeCapacityByBit.find(member);
    return capacity == cache.chargeCapacityByBit.end() ? strength
                                                       : capacity->second;
  };
  bool comparingCapacity = !cache.chargeCapacityByBit.empty();
  auto noteCapacities = [&](uint64_t sourceRoot, uint8_t,
                            uint8_t possibleResistiveEdges) {
    auto sourceMembers = cache.members.find(sourceRoot);
    if (possibleResistiveEdges == 5 || sourceMembers == cache.members.end())
      return true;
    for (uint64_t member : sourceMembers->second) {
      auto strength = cache.chargeStrengthByBit.find(member);
      if (strength != cache.chargeStrengthByBit.end())
        largestCapacity[strength->second] =
            std::max(largestCapacity[strength->second],
                     capacityOf(member, strength->second));
    }
    return true;
  };
  auto accumulateCharges = [&](uint64_t sourceRoot, uint8_t resistiveEdges,
                               uint8_t possibleResistiveEdges) {
    if (possibleResistiveEdges == 5)
      return true;
    auto sourceMembers = cache.members.find(sourceRoot);
    if (sourceMembers == cache.members.end())
      return false;
    for (uint64_t member : sourceMembers->second) {
      auto strength = cache.chargeStrengthByBit.find(member);
      if (strength == cache.chargeStrengthByBit.end())
        continue;
      if (comparingCapacity && capacityOf(member, strength->second) <
                                   largestCapacity[strength->second])
        continue;
      uint16_t stored = storedChargeStrengths(
          bit(context->stateValue, member), bit(context->stateUnknown, member),
          strength->second);
      if (sourceRoot != root)
        stored =
            propagateFromRemote(stored, resistiveEdges, possibleResistiveEdges);
      chargeStrengths = combineStrengthRanges(chargeStrengths, stored);
    }
    return true;
  };
  if (auto component = cache.passComponentByRoot.find(root);
      component != cache.passComponentByRoot.end()) {
    const NetPassComponent &passComponent =
        cache.passComponents.at(component->second);
    const std::vector<uint64_t> &roots = passComponent.roots;
    if (passComponent.paths) {
      DriverStateReader read(context, context->nativeStateValue != nullptr,
                             /*useSchedulePlan=*/false);
      PathNetworkView view(cache, context, passComponent, read, query);
      chargeStrengths = view.strengths(view.routes(view.indexOf(root)));
      return true;
    }
    if (passComponent.needsDriveRecords()) {
      DelayedSwitchNetwork network(cache, context, passComponent);
      size_t index = network.indexOf(root);
      chargeStrengths = network.resolve(
          query ? network.passedOn(index) : network.arriving(index), index,
          /*includeCharge=*/true);
      return true;
    }
    auto target = std::lower_bound(roots.begin(), roots.end(), root);
    if (target == roots.end() || *target != root ||
        passComponent.reachableSources.size() != roots.size())
      return false;
    const auto &sources =
        passComponent.reachableSources[target - roots.begin()];
    if (comparingCapacity)
      for (const NetPassComponent::ReachableSource &source : sources)
        if (source.index < roots.size())
          noteCapacities(roots[source.index], source.definiteReduction,
                         source.possibleReduction);
    for (const NetPassComponent::ReachableSource &source : sources)
      if (source.index >= roots.size() ||
          !accumulateCharges(roots[source.index], source.definiteReduction,
                             source.possibleReduction))
        return false;
  } else {
    if (comparingCapacity)
      noteCapacities(root, 0, 0);
    if (!accumulateCharges(root, 0, 0))
      return false;
  }
  return true;
}

// `query` reads a mirror driver's contribution from its net bit: native drives
// leave that slot stale. Queries are the strength format (IEEE 1800-2023
// 21.2.1.4), VPI strength values and delayed MOS sources; resolution after a
// store reads the slot it just wrote.
template <typename Schedule>
static bool computeDrivenStrengths(const NetAliasCache &cache,
                                     talos_rt_context *context, uint64_t root,
                                     bool useNativeState, Schedule schedule,
                                     bool query, uint16_t &resolvedStrengths) {
  auto members = cache.members.find(root);
  if (members == cache.members.end())
    return false;
  DriverStateReader stateBit(context, useNativeState, schedule);
  uint8_t resolution = cache.resolutionByRoot.at(root);
  // A delayed net shows only what has arrived (or a force, 10.6.2, 28.16).
  // For non-trireg nets this also keeps remote trireg charge hidden until the
  // net's propagation delay has elapsed.
  if (query && cache.isDelayedRoot(root) && resolution != 9) {
    auto forced = forcedStrengths(cache, context, root, stateBit);
    resolvedStrengths = forced ? *forced : heldStrengths(cache, context, root);
    return true;
  }
  auto component = cache.passComponentByRoot.find(root);
  resolvedStrengths = strengthBit(0);
  bool drivenZero = false, drivenOne = false;
  auto noteDrive = [&](uint16_t strengths, bool definite = true) {
    if (query || !context->saif || !definite)
      return;
    auto symbol = runtime::resolvedBit(strengths);
    if (!symbol.unknown) {
      drivenZero |= !symbol.value;
      drivenOne |= symbol.value;
    }
  };
  const NetPassComponent *pass =
      component == cache.passComponentByRoot.end()
          ? nullptr
          : &cache.passComponents.at(component->second);
  if (pass && pass->paths) [[unlikely]] {
    if (query && resolution == 9) {
      if (auto forced = forcedStrengths(cache, context, root, stateBit)) {
        resolvedStrengths = *forced;
        return true;
      }
      if (cache.isDelayedRoot(root)) {
        resolvedStrengths = heldStrengths(cache, context, root);
        return true;
      }
    }
    PathNetworkView view(cache, context, *pass, stateBit, query);
    SwitchRoutes routes = view.routes(view.indexOf(root));
    if (resolution == 9 && query && view.active(routes) == strengthBit(0))
      resolvedStrengths =
          effectiveTriregStrength(cache, context, root, view.strengths(routes),
                                  stateBit(false, root), stateBit(true, root));
    else
      resolvedStrengths = (resolution == 9 && !query) ? view.active(routes)
                                                      : view.strengths(routes);
    if (!query && context->saif) {
      view.forEachSureDrive(routes,
                            [&](uint16_t strengths) { noteDrive(strengths); });
      for (uint64_t member : members->second)
        talos_rt_saif_contention_unlocked(context, member,
                                          drivenZero && drivenOne);
    }
    return true;
  }
  if (pass && pass->needsDriveRecords()) [[unlikely]] {
    if (query && resolution == 9) {
      if (auto forced = forcedStrengths(cache, context, root, stateBit)) {
        resolvedStrengths = *forced;
        return true;
      }
      if (cache.isDelayedRoot(root)) {
        resolvedStrengths = heldStrengths(cache, context, root);
        return true;
      }
      DelayedSwitchNetwork network(cache, context, *pass);
      size_t index = network.indexOf(root);
      SwitchNetView view = network.passedOn(index);
      if (network.resolve(view, index, /*includeCharge=*/false) ==
          strengthBit(0)) {
        uint16_t shared = network.resolve(view, index, /*includeCharge=*/true);
        resolvedStrengths = effectiveTriregStrength(
            cache, context, root, shared, stateBit(false, root),
            stateBit(true, root));
      } else {
        resolvedStrengths = withStoredCharge(
            cache, context, root,
            network.resolve(view, index, /*includeCharge=*/true));
      }
      return true;
    }
    DelayedSwitchNetwork network(cache, context, *pass);
    size_t index = network.indexOf(root);
    resolvedStrengths = network.resolve(
        query ? network.passedOn(index) : network.arriving(index), index,
        [&](uint16_t strengths) { noteDrive(strengths); },
        /*includeCharge=*/query || resolution != 9);
    if (query)
      resolvedStrengths =
          withStoredCharge(cache, context, root, resolvedStrengths);
    else if (context->saif)
      for (uint64_t member : members->second)
        talos_rt_saif_contention_unlocked(context, member,
                                          drivenZero && drivenOne);
    return true;
  }
  if (query && cache.isDelayedRoot(root)) {
    // A force takes effect at once (10.6.2).
    auto forced = forcedStrengths(cache, context, root, stateBit);
    resolvedStrengths = forced ? *forced : heldStrengths(cache, context, root);
    return true;
  }
  bool hasSupplyDrive = false;
  // Under --two-state, non-switch value resolution (not %v/VPI strength
  // queries) resolves equal-strength conflicts on non-wand/non-supply0/
  // non-trireg nets to 1 (bitwise OR). Switch networks keep their present
  // strength resolution.
  uint8_t combineResolution =
      (!query && context->twoState() && !pass && resolution != 3 &&
       resolution != 7 && resolution != 9)
          ? uint8_t{4}
          : resolution;
  auto accumulate = [&](uint16_t strengths) {
    noteDrive(strengths);
    resolvedStrengths =
        combineStrengthRanges(resolvedStrengths, strengths, combineResolution);
  };
  if (pass) {
    const NetPassComponent &passComponent = *pass;
    const std::vector<uint64_t> &roots = passComponent.roots;
    auto target = std::lower_bound(roots.begin(), roots.end(), root);
    if (target == roots.end() || *target != root ||
        passComponent.reductions.size() != roots.size() * roots.size() ||
        passComponent.possibleReductions.size() !=
            roots.size() * roots.size() ||
        passComponent.reachableSources.size() != roots.size() ||
        passComponent.incoming.size() != roots.size())
      return false;
    size_t targetIndex = static_cast<size_t>(target - roots.begin());
    if ((!context->saif && passComponent.drivenBoundary == targetIndex) ||
        passComponent.singleDelayedSource) {
      auto source = passComponent.singleDelayedSource.value_or(targetIndex);
      // The source sees the current drive. Each receiver sees only the
      // strength the source has already taken, over the best conducting
      // and possibly conducting paths. There is no competing drive.
      if (targetIndex == source) {
        const auto &driver = cache.driverBits.at(root).front();
        resolvedStrengths = driverStrengths(stateBit(false, driver.valueOffset),
                                            stateBit(true, driver.valueOffset),
                                            driver.strength0, driver.strength1);
      } else {
        size_t path = targetIndex * roots.size() + source;
        uint8_t possible = passComponent.possibleReductions[path];
        if (possible != 5)
          resolvedStrengths = normalizeStrengthRange(
              propagateFromRemote(heldStrengths(cache, context, roots[source]),
                                  passComponent.reductions[path], possible));
      }
      if (!query && context->saif)
        for (uint64_t member : members->second)
          talos_rt_saif_contention_unlocked(context, member, false);
      return true;
    }
    auto forEachDrive = [&](size_t source, auto &&add) {
      return forEachSourceDrive(cache, context, passComponent, source,
                                targetIndex, stateBit, query, add);
    };
    for (const NetPassComponent::ReachableSource &source :
         passComponent.reachableSources[targetIndex])
      if (source.index >= roots.size() ||
          !forEachDrive(source.index, [&](uint16_t strengths) {
            hasSupplyDrive |=
                (strengths & (strengthBit(-7) | strengthBit(7))) != 0;
            if (source.index != targetIndex)
              strengths = propagateFromRemote(
                  strengths, source.definiteReduction,
                  source.possibleReduction);
            noteDrive(strengths, source.definiteReduction != 5);
            resolvedStrengths = combineStrengthRanges(resolvedStrengths,
                                                      strengths, resolution);
          }))
        return false;
    // Without a supply drive or resistive device every strength passes
    // unchanged, and combining all drives at the target dominates alike. That
    // fails behind a device with an unknown control: a drive that dominates in
    // front of it is only a possible one behind it.
    const auto &sources = passComponent.reachableSources[targetIndex];
    bool mayConduct = std::any_of(
        sources.begin(), sources.end(),
        [](const NetPassComponent::ReachableSource &source) {
          return source.definiteReduction == 5 && source.possibleReduction != 5;
        });
    if ((hasSupplyDrive || mayConduct || passComponent.resolvesPerNet) &&
        sources.size() > 1) {
      PassNetworkResolver network(passComponent, targetIndex);
      size_t local = 0;
      for (size_t index = 0; index != sources.size(); ++index) {
        size_t source = sources[index].index;
        if (source == targetIndex)
          local = index;
        network.setResolution(index, cache.resolutionByRoot.at(roots[source]));
        if (!(source != targetIndex && passComponent.endsClosure(source)))
          addRootCharges(cache, context, roots[source], network, index);
        if (!forEachDrive(source, [&](uint16_t strengths) {
              network.addDrive(index, strengths);
            }))
          return false;
      }
      resolvedStrengths = network.resolve(local, query || resolution != 9);
    }
  } else if (!forEachRootDrive(cache, context, root, stateBit, query,
                               accumulate)) {
    return false;
  }
  if (!query && context->saif)
    for (uint64_t member : members->second)
      talos_rt_saif_contention_unlocked(context, member,
                                        drivenZero && drivenOne);
  return true;
}

// The strengths that a net with a delay shows once it has taken its value from
// drives that resolve to `strengths`. Where two states make the value of
// opposed drives known (see computeDrivenStrengths), the strengths still show
// x.
static uint16_t strengthsToHold(const NetAliasCache &cache,
                                talos_rt_context *context, uint64_t root,
                                bool useNativeState, uint16_t strengths) {
  if (!context->twoState() || cache.passComponentByRoot.count(root) ||
      cache.delayedMosBySource.count(root) ||
      cache.driverBits.at(root).size() <= 1)
    return strengths;
  DriverStateReader stateBit(context, useNativeState,
                             /*useSchedulePlan=*/false);
  uint8_t resolution = cache.resolutionByRoot.at(root);
  uint16_t shown = strengthBit(0);
  forEachRootDrive(cache, context, root, stateBit, /*query=*/false,
                   [&](uint16_t drive) {
                     shown = combineStrengthRanges(shown, drive, resolution);
                   });
  return shown;
}

// Charge passes through conducting devices to an undriven wire too
// (6.6.4, 28.7, 28.8, 28.15.2). Keep the Z result of pure HiZ active drivers
// for the trireg itself during net resolution: it starts or maintains its decay
// timer (28.16.2). Under an uncertain active range (H/L), combine with stored
// charge so a known charge is preserved.
template <typename Schedule>
static bool computeResolvedStrengths(const NetAliasCache &cache,
                                     talos_rt_context *context, uint64_t root,
                                     bool useNativeState, Schedule schedule,
                                     bool query, uint16_t &strengths) {
  if (!computeDrivenStrengths(cache, context, root, useNativeState, schedule,
                              query, strengths))
    return false;
  if (cache.chargeStrengthByBit.empty())
    return true;
  uint8_t resolution = cache.resolutionByRoot.at(root);
  if (strengths == strengthBit(0)) {
    if (query && cache.isDelayedRoot(root) && resolution != 9)
      return true;
    if (!query && resolution == 9)
      return true;
    // PathSwitchNetwork and DelayedSwitchNetwork already include reachable
    // charge in computeDrivenStrengths while respecting pending wire delays.
    if (auto comp = cache.passComponentByRoot.find(root);
        comp != cache.passComponentByRoot.end()) {
      const NetPassComponent &pass = cache.passComponents.at(comp->second);
      if (pass.paths || pass.needsDriveRecords())
        return true;
    }
    uint16_t shared = strengthBit(0);
    if (!sharedCharge(cache, context, root, shared, query))
      return false;
    if (query && resolution == 9) {
      DriverStateReader stateBit(context, useNativeState, schedule);
      strengths =
          effectiveTriregStrength(cache, context, root, shared,
                                  stateBit(false, root), stateBit(true, root));
    } else {
      strengths = shared;
    }
    return true;
  }
  // A standalone trireg (or one with no conducting switch neighbors) did not
  // run NetworkResolver; combine H/L active ranges with its local charge.
  if (cache.resolutionByRoot.at(root) == 9 &&
      (strengths & strengthBit(0)) != 0) {
    auto comp = cache.passComponentByRoot.find(root);
    bool ranResolver = false;
    if (comp != cache.passComponentByRoot.end()) {
      const NetPassComponent &pass = cache.passComponents.at(comp->second);
      if (pass.paths || pass.needsDriveRecords()) {
        ranResolver = true;
      } else {
        auto target =
            std::lower_bound(pass.roots.begin(), pass.roots.end(), root);
        if (target != pass.roots.end() && *target == root)
          ranResolver =
              pass.reachableSources[target - pass.roots.begin()].size() > 1;
      }
    }
    if (!ranResolver)
      strengths = withStoredCharge(cache, context, root, strengths);
  }
  return true;
}

void collectSAIFContention(talos_rt_context *context,
                           const NetAliasCache &cache, uint64_t root) {
  uint16_t ignored;
  if (!computeResolvedStrengths(cache, context, root, true, true, false,
                                ignored))
    context->schedulerStatus = TALOS_RT_INVALID_DESIGN;
}

static talos_rt_status readNetDelay(talos_rt_context *context,
                                    const talos_rt_observer_descriptor_v1 &eval,
                                    std::array<uint64_t, 3> &ticks,
                                    bool useNativeState);

// The same conversions as for a propagation delay expression. Any X or Z
// makes the delay zero. Test for a negative value before saturating (28.16).
static uint64_t readMosDelay(talos_rt_context *context,
                             const MosDelaySource &source, bool useNative) {
  useNative &=
      context->nativeStateValue &&
      context->nativeStateBitCount == context->execution->state_bit_count;
  auto read = [&](uint64_t low, unsigned width, bool unknown) {
    uint64_t at = source.offset + low;
    if (useNative) {
      auto *plane =
          unknown ? context->nativeStateUnknown : context->nativeStateValue;
      return plane ? loadPackedBytes(plane, at, width) : uint64_t{0};
    }
    return loadPackedBits(unknown ? context->stateUnknown : context->stateValue,
                          at, width);
  };
  uint64_t amount = 0;
  for (uint64_t low = 0; low < source.width; low += 64) {
    unsigned n = std::min<uint64_t>(64, source.width - low);
    if (read(low, n, true))
      return 0;
    uint64_t value = read(low, n, false);
    if (source.flags & TALOS_RT_MOS_DELAY_REAL) {
      double real;
      if (n == 32) {
        float small;
        uint32_t bits = value;
        std::memcpy(&small, &bits, sizeof(small));
        real = small;
      } else
        std::memcpy(&real, &value, sizeof(real));
      amount = timing::realDelayTicks(real, source.scale, source.quantum);
      break;
    }
    if (low + n == source.width && (source.flags & TALOS_RT_MOS_DELAY_SIGNED) &&
        (value >> (n - 1)))
      return 0;
    if (value)
      amount = low ? UINT64_MAX : timing::scaledDelayTicks(value, source.scale);
  }
  return amount && (source.flags & TALOS_RT_MOS_DELAY_UNIT) ? source.quantum
                                                            : amount;
}

static bool scheduleDelayedMosEdge(talos_rt_context *context,
                                   const NetDelayedMosEdge &edge,
                                   uint16_t sourceStrengths,
                                   const DelayedMosControl &control,
                                   bool useNativeState) {
  if (control.state > 2)
    return true;
  uint16_t target = strengthBit(0);
  if (control.state != 0) {
    target = propagateThroughPass(sourceStrengths, edge.resistive ? 1 : 0);
    if (control.state == 2)
      target = normalizeStrengthRange(target | strengthBit(0));
  }
  auto current = context->delayedMosContributions.find(edge.key);
  if (current == context->delayedMosContributions.end())
    return false;
  auto pending = context->delayedMosPending.find(edge.key);
  if (pending != context->delayedMosPending.end()) {
    if (pending->second.strengths == target)
      return true;
    auto scheduled = pending->second.event;
    if (scheduled == context->scheduledPassSwitchEvents.end() ||
        scheduled->second.delayedMosEdge != edge.key)
      return false;
    // As in scheduleNetBit, a value that waits keeps its time when only the
    // strength of the input changes (28.16).
    const runtime::ResolvedBit value = runtime::resolvedBit(target);
    if (runtime::resolvedBit(pending->second.strengths) == value &&
        !(runtime::resolvedBit(current->second) == value)) {
      pending->second.strengths = target;
      scheduled->second.strengths = target;
      return true;
    }
    context->scheduledPassSwitchEvents.erase(scheduled);
    context->delayedMosPending.erase(pending);
  }
  if (current->second == target)
    return true;

  constexpr uint16_t negativeMask = (uint16_t{1} << 7) - 1;
  constexpr uint16_t positiveMask = static_cast<uint16_t>(
      ((uint16_t{1} << strengthCount) - 1) & ~((uint16_t{1} << 8) - 1));
  bool hasZ = (target & strengthBit(0)) != 0;
  bool hasNegative = (target & negativeMask) != 0;
  bool hasPositive = (target & positiveMask) != 0;
  // A data transition need not change the control. Sample the delay
  // only when scheduling a new contribution, including a strength change
  // with no logic change (28.7, 28.9, 28.16).
  auto delays = control.delays;
  if (control.source.width)
    delays.fill(readMosDelay(context, control.source, useNativeState));
  else if (control.evaluator) {
    auto status =
        readNetDelay(context, *control.evaluator, delays, useNativeState);
    if (status != TALOS_RT_OK) {
      context->schedulerStatus = status;
      return false;
    }
  }
  uint64_t delay = 0;
  if (hasPositive && !hasNegative && !hasZ)
    delay = delays[0];
  else if (hasNegative && !hasPositive && !hasZ)
    delay = delays[1];
  else if (hasZ && !hasNegative && !hasPositive)
    delay = delays[2];
  else
    delay = std::min({delays[0], delays[1], delays[2]});
  if (context->nextSchedulerSequence == 0 ||
      context->nextSchedulerSequence == UINT64_MAX) {
    context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
    return false;
  }
  uint64_t sequence = context->nextSchedulerSequence++;
  uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                         ? UINT64_MAX
                         : context->schedulerTime + delay;
  std::pair<uint64_t, uint64_t> key{dueTime, sequence};
  ScheduledPassSwitchEvent event;
  event.delayedMosEdge = edge.key;
  event.strengths = target;
  auto scheduled = context->scheduledPassSwitchEvents.emplace(key, event);
  if (!scheduled.second)
    return false;
  TALOS_RT_TRY {
    if (!context->delayedMosPending
             .emplace(edge.key, DelayedMosPending{scheduled.first, target})
             .second) {
      context->scheduledPassSwitchEvents.erase(scheduled.first);
      return false;
    }
  }
  TALOS_RT_CATCH_ALL {
    context->scheduledPassSwitchEvents.erase(scheduled.first);
    TALOS_RT_RETHROW;
  }
  return true;
}

// The contributions of `root`'s drivers, one byte each (value | unknown << 1),
// read from the planes the resolver reads. A module path contributes what it
// has published: until its delay is over nothing on the net changes.
static std::vector<uint8_t> driverContributions(const NetAliasCache &cache,
                                                talos_rt_context *context,
                                                uint64_t root,
                                                bool useNativeState) {
  std::vector<uint8_t> contributions;
  DriverStateReader stateBit(context, useNativeState,
                             /*useSchedulePlan=*/false);
  if (const NetPathRoot *node = findPathRoot(context, root)) {
    forEachPathDrive(context, *context->proceduralSpecifyPaths, *node,
                     node->outside, stateBit, [&](uint16_t strengths) {
                       contributions.push_back(strengths & 0xff);
                       contributions.push_back(strengths >> 8);
                     });
    return contributions;
  }
  auto drivers = cache.driverBits.find(root);
  if (drivers == cache.driverBits.end())
    return contributions;
  contributions.reserve(drivers->second.size());
  for (const NetDriverBit &driver : drivers->second)
    contributions.push_back(
        static_cast<uint8_t>(stateBit(false, driver.valueOffset) |
                             stateBit(true, driver.valueOffset) << 1));
  return contributions;
}

static bool netDepositDriversUnchanged(const NetAliasCache &cache,
                                       talos_rt_context *context,
                                       uint64_t group, bool useNativeState) {
  const auto &contributions = context->netDepositGroups.at(group).contributions;
  return std::all_of(
      contributions.begin(), contributions.end(), [&](const auto &snapshot) {
        return snapshot.second == driverContributions(cache, context,
                                                      snapshot.first,
                                                      useNativeState);
      });
}

// Ends the deposit hold (IEEE 1800-2023 38.34) of each root in `roots`, which
// is about to take its drivers' value again, and appends its design bits to
// `released`. The rest of its put's group stays held.
static void endDepositHolds(const NetAliasCache &cache,
                            talos_rt_context *context,
                            const std::vector<uint64_t> &roots,
                            std::vector<uint64_t> &released) {
  for (uint64_t root : roots) {
    auto hold = context->netDepositHolds.find(root);
    if (hold == context->netDepositHolds.end())
      continue;
    uint64_t groupID = hold->second;
    auto group = context->netDepositGroups.find(groupID);
    auto &held = group->second.heldRoots;
    held.erase(std::remove(held.begin(), held.end(), root), held.end());
    if (held.empty()) {
      for (const auto &snapshot : group->second.contributions) {
        auto watch = context->netDepositWatchers.find(snapshot.first);
        auto &watchers = watch->second;
        watchers.erase(std::remove(watchers.begin(), watchers.end(), groupID),
                       watchers.end());
        if (!watchers.empty())
          continue;
        context->netDepositWatchers.erase(watch);
        for (uint64_t member : cache.members.at(snapshot.first)) {
          context->netDepositWatchMask[member / 64] &=
              ~(uint64_t{1} << (member % 64));
          released.push_back(member);
        }
      }
      context->netDepositGroups.erase(group);
    }
    context->netDepositHolds.erase(hold);
    auto members = cache.members.find(root);
    if (members == cache.members.end())
      continue;
    for (uint64_t member : members->second)
      if (member / 64 < context->netDepositMask.size())
        context->netDepositMask[member / 64] &= ~(uint64_t{1} << (member % 64));
  }
}

// Every root resolved together with `affectedRoots`: a switch network is
// resolved as one component. Sorted and unique.
static void expandResolutionRoots(const NetAliasCache &cache,
                                  std::vector<uint64_t> &affectedRoots) {
  // The component already lists each root once in sorted order.
  if (affectedRoots.size() == 1) {
    auto found = cache.passComponentByRoot.find(affectedRoots.front());
    if (found != cache.passComponentByRoot.end())
      affectedRoots = cache.passComponents.at(found->second).roots;
    return;
  }
  if (cache.passComponentByRoot.empty() &&
      std::adjacent_find(affectedRoots.begin(), affectedRoots.end(),
                         std::greater_equal<uint64_t>()) == affectedRoots.end())
    return;
  // A control update already supplies all the roots in its component.
  auto component = cache.passComponentByRoot.find(affectedRoots.front());
  if (component != cache.passComponentByRoot.end() &&
      cache.passComponents.at(component->second).roots == affectedRoots)
    return;
  std::unordered_set<uint64_t> affectedSet(affectedRoots.begin(),
                                           affectedRoots.end());
  for (size_t index = 0; index != affectedRoots.size(); ++index) {
    auto component = cache.passComponentByRoot.find(affectedRoots[index]);
    if (component == cache.passComponentByRoot.end())
      continue;
    for (uint64_t root : cache.passComponents.at(component->second).roots)
      if (affectedSet.insert(root).second)
        affectedRoots.push_back(root);
  }
  std::sort(affectedRoots.begin(), affectedRoots.end());
  affectedRoots.erase(std::unique(affectedRoots.begin(), affectedRoots.end()),
                      affectedRoots.end());
}

// Orders `roots` so that a net with a delay on no loop comes before the nets that
// it passes its strengths on to.
static void orderByDevices(const NetAliasCache &cache,
                           std::vector<uint64_t> &roots) {
  if (auto found = cache.passComponentByRoot.find(roots.front());
      found != cache.passComponentByRoot.end()) {
    const auto &pass = cache.passComponents.at(found->second);
    if ((pass.singleDelayedSource == 0 || pass.drivenBoundary == 0) &&
        roots.size() == pass.roots.size())
      return;
  }
  std::vector<std::pair<uint32_t, uint64_t>> ordered;
  ordered.reserve(roots.size());
  for (uint64_t root : roots) {
    uint32_t loop = 0;
    if (auto found = cache.passComponentByRoot.find(root);
        found != cache.passComponentByRoot.end()) {
      const NetPassComponent &component =
          cache.passComponents.at(found->second);
      if (auto source = component.singleDelayedSource)
        loop = root != component.roots[*source];
      else if (auto source = component.drivenBoundary)
        loop = root != component.roots[*source];
      else if (!component.loops.empty())
        loop = component.loops[std::lower_bound(component.roots.begin(),
                                                component.roots.end(), root) -
                               component.roots.begin()];
    }
    ordered.push_back({loop, root});
  }
  if (std::is_sorted(ordered.begin(), ordered.end()))
    return;
  std::sort(ordered.begin(), ordered.end());
  std::transform(ordered.begin(), ordered.end(), roots.begin(),
                 [](const auto &entry) { return entry.second; });
}

static talos_rt_status readNetDelay(talos_rt_context *context,
                                   const talos_rt_observer_descriptor_v1 &eval,
                                   std::array<uint64_t, 3> &ticks,
                                   bool useNativeState) {
  if (context->observerDepth >= 256)
    return TALOS_RT_OUT_OF_RESOURCES;
  // The evaluator may write static variables of the functions it calls (IEEE
  // 1800-2023 13.4.1, 13.4.2, 28.16). Keep native/canonical planes coherent
  // and defer VPI callbacks and computed waiters until net resolution finishes.
  struct ObserverGuard {
    talos_rt_context *context;
    explicit ObserverGuard(talos_rt_context *context) : context(context) {
      ++context->observerDepth;
      if (context->nativeStateSpecializationFast)
        *context->nativeStateSpecializationFast = 0;
    }
    ~ObserverGuard() {
      --context->observerDepth;
      if (context->nativeStateSpecializationFast)
        refreshNativeStaticSpecializationFastUnlocked(context);
    }
  } scope(context);
  std::array<uint64_t, 3> unknown{};
  if (useNativeState && eval.native_evaluator) {
    ManagedExecutionScope managedExecution(context);
    if (managedExecution.getStatus() != TALOS_RT_OK)
      return managedExecution.getStatus();
    NativeWriterScope writer(context, NativeWriter::Open);
    return eval.native_evaluator(context, nullptr, 0, ticks.data(),
                                 unknown.data(), ticks.size());
  }
  if (eval.bytecode_function == TALOS_RT_OBSERVER_NO_BYTECODE)
    return TALOS_RT_TIER_UNAVAILABLE;
  return talos_rt_execute_design_observer(
      *context->execution, context, eval.bytecode_function, nullptr, 0,
      ticks.data(), unknown.data(), ticks.size());
}

// Whether the nets of `root` have the value of `strengths` now.
static bool keepsValue(const NetAliasCache &cache,
                       const talos_rt_context *context, uint64_t root,
                       uint16_t strengths) {
  auto [value, unknown] = runtime::resolvedBit(strengths);
  for (uint64_t member : cache.members.at(root)) {
    const NetAliasRange *net = cache.netContaining(member);
    if (!net ||
        bit(context->stateValue, member) !=
            (value && (net->fourState || !unknown)) ||
        bit(context->stateUnknown, member) != (net->fourState && unknown))
      return false;
  }
  return true;
}

// Whether the nets of `root` already hold both the value and delivered
// strength of `strengths` (so no propagation delay is needed to keep switch
// views or routes up to date when dominated background drivers change).
static bool keepsState(const NetAliasCache &cache,
                       const talos_rt_context *context, uint64_t root,
                       uint16_t strengths) {
  return keepsValue(cache, context, root, strengths) &&
         heldStrengths(cache, context, root) == strengths;
}

// Whether a root of NetAliasCache::delayedSwitchRoots that resolves to
// `strengths` passes that on without its delay: if it is forced or enters
// charge storage (IEEE 1800-2023 10.6.2, 28.16.2), or if one of the nets that
// a port joined to it has no delay. Every delayed net applies its own
// transition delay to strength-only changes too (28.16), so drivers changing in
// one step never expose an intermediate strength to %v, $monitor, or switches.
static bool passesOnAtOnce(const NetAliasCache &cache,
                           const talos_rt_context *context, uint64_t root,
                           uint16_t strengths) {
  auto [value, unknown] = runtime::resolvedBit(strengths);
  if (cache.resolutionByRoot.at(root) == 9 && value && unknown)
    return true;
  for (uint64_t member : cache.members.at(root)) {
    const NetAliasRange *net = cache.netContaining(member);
    if (!net || net->propagationDelays.empty() ||
        !net->propagationDelays[member - net->valueOffset] ||
        context->isOverridden(/*assign=*/false, member))
      return true;
  }
  return false;
}

// A new competing drive or force can return through a switch. Until
// now the delayed net has held only its own drive, so one record describes
// everything it passes on (28.16).
static bool startSwitchRecords(NetAliasCache &cache, talos_rt_context *context,
                               uint64_t root) {
  auto found = cache.passComponentByRoot.find(root);
  if (found == cache.passComponentByRoot.end())
    return true;
  auto &pass = cache.passComponents.at(found->second);
  if (!pass.singleDelayedSource && !pass.drivenBoundary)
    return true;
  uint32_t index = pass.singleDelayedSource ? *pass.singleDelayedSource
                                            : *pass.drivenBoundary;
  uint64_t source = pass.roots[index];
  auto record = std::make_shared<SwitchNetRecord>();
  record->sample.push_back(
      {index, {heldStrengths(cache, context, source)}, {}});
  auto &view = context->switchNetViews[source];
  view.resize(pass.roots.size());
  view[index] = std::move(record);
  pass.singleDelayedSource.reset();
  pass.drivenBoundary.reset();
  cache.hasDelayedLoops = true;
  return rebuildPassComponent(pass);
}

// Check only currently conducting inputs. Unknown controls can conduct.
// If a remote drive can change the value or strength, retain its path so
// it cannot be reflected back to its source on a later change (28.8).
static bool localDriveWins(const NetAliasCache &cache,
                           talos_rt_context *context,
                           const NetPassComponent &pass,
                           const DriverStateReader &stateBit, uint32_t index,
                           uint16_t &local) {
  const auto &sources = pass.reachableSources[index];
  auto &driver = cache.driverBits.at(pass.roots[index]).front();
  local = driverStrengths(stateBit(false, driver.valueOffset),
                          stateBit(true, driver.valueOffset), driver.strength0,
                          driver.strength1);
  for (const auto &source : sources) {
    if (source.index == index)
      continue;
    bool wins = true;
    if (!forEachRootDrive(
            cache, context, pass.roots[source.index], stateBit, false,
            [&](uint16_t remote) {
              if (remote != strengthBit(0))
                wins &= !runtime::resolvedBit(local).unknown &&
                        combineStrengthRanges(local, remote, 0) == local;
            }) ||
        !wins)
      return false;
  }
  return true;
}

// Updates what the nets of the switch networks with a delayed loop among
// `roots` know, up to the nets that pass it on only after their delay.
// `atOnce(root)` tells whether the delay of a root does not apply now.
template <typename AtOnce>
static bool updateDelayedSwitchNetworks(const NetAliasCache &cache,
                                        talos_rt_context *context,
                                        const std::vector<uint64_t> &roots,
                                        bool useNativeState, AtOnce &&atOnce) {
  DriverStateReader stateBit(context, useNativeState,
                             /*useSchedulePlan=*/false);
  for (uint64_t first : roots) {
    auto where = cache.passComponentByRoot.find(first);
    if (where == cache.passComponentByRoot.end())
      continue;
    auto &pass = context->netAliases.passComponents.at(where->second);
    if (pass.roots.front() != first || !pass.hasDelayedLoop ||
        pass.singleDelayedSource)
      continue;
    uint16_t local;
    if (auto source = pass.drivenBoundary) {
      if (pass.reachableSources[*source].size() == 1 ||
          localDriveWins(cache, context, pass, stateBit, *source, local))
        continue;
      if (!startSwitchRecords(context->netAliases, context, first))
        return false;
    } else if (auto index = drivenBoundary(cache, pass);
               index && !context->overridesActive() &&
               localDriveWins(cache, context, pass, stateBit, *index, local) &&
               !runtime::resolvedBit(local).unknown &&
               (passesOnAtOnce(cache, context, pass.roots[*index], local) ||
                keepsState(cache, context, pass.roots[*index], local))) {
      // Once the only delayed net has taken its own dominant drive, no
      // earlier sample can reach another net (28.12.1, 28.16).
      uint64_t root = pass.roots[*index];
      setDeliveredStrength(cache, context, root, local);
      context->switchNetViews.erase(root);
      for (uint64_t member : pass.roots)
        context->switchNetRecords.erase(member);
      pass.drivenBoundary = index;
      if (!rebuildPassComponent(pass))
        return false;
      continue;
    }
    DelayedSwitchNetwork network(cache, context, pass);
    // Each change crosses a conducting device, ending at a delay or at
    // a node already on the path. Revisit fast paths in either net order.
    for (bool passedOn = true; std::exchange(passedOn, false);) {
      if (!network.update(stateBit, passedOn))
        return false;
      for (bool progress = true; std::exchange(progress, false);)
        for (size_t index = 0; index != network.getRoots().size(); ++index) {
          uint64_t root = network.getRoots()[index];
          if (!cache.delayedSwitchRoots.count(root))
            continue;
          SwitchNetView view = network.arriving(index);
          SwitchNetView &known =
              context->switchNetViews
                  .try_emplace(root, network.getRoots().size())
                  .first->second;
          uint16_t resolved = network.resolve(
              view, index, cache.resolutionByRoot.at(root) != 9);
          if (view == known ||
              (!atOnce(root) &&
               !passesOnAtOnce(cache, context, root, resolved) &&
               !keepsState(cache, context, root, resolved)))
            continue;
          known = std::move(view);
          progress = passedOn = true;
        }
    }
  }
  return true;
}

static bool resolveNetRootsFromDrivers(
    const NetAliasCache &cache, talos_rt_context *context,
    std::vector<uint64_t> affectedRoots, bool &changed, bool useNativeState,
    const std::vector<uint64_t> *releasedRoots, bool receiversOnly = false,
    bool pathsUpdated = false, bool initializing = false,
    bool expandRoots = true, const std::vector<uint64_t> *quietRoots = nullptr);

// Ends the simulation at a net with more routes to it than a record can hold.
static void reportTooManyRoutes(talos_rt_context *context, uint64_t root) {
  const char *name = "";
  uint64_t best = 0;
  for (uint64_t i = 0; i != context->netNameCount; ++i)
    if (uint64_t offset = context->netNameOffsets[i];
        offset >= best && offset <= root) {
      best = offset;
      name = context->netNameTexts + context->netNames[i];
    }
  std::string net = *name ? std::string("net '") + name + "'" : "a net";
  setLastErrorUnlocked(
      context,
      net + " is reached by too many routes through switches with delays");
  context->schedulerStatus = TALOS_RT_OUT_OF_RESOURCES;
}

// The routes that a net with a delay in a PathSwitchNetwork takes on with the
// value that arrives now, or null for any other net and after an error.
static SwitchRoutesRef routesOfNetwork(const NetAliasCache &cache,
                                       talos_rt_context *context, uint64_t root,
                                       bool useNativeState) {
  auto component = cache.passComponentByRoot.find(root);
  if (component == cache.passComponentByRoot.end())
    return nullptr;
  const NetPassComponent &pass = cache.passComponents.at(component->second);
  if (!pass.paths)
    return nullptr;
  DriverStateReader read(context, useNativeState, /*useSchedulePlan=*/false);
  PathNetworkView view(cache, context, pass, read);
  std::optional<SwitchRoutes> routes = view.routesToHold(view.indexOf(root));
  if (!routes) {
    reportTooManyRoutes(context, root);
    return nullptr;
  }
  return std::make_shared<SwitchRoutes>(std::move(*routes));
}

// The strengths at the input of a MOS switch with a delay that is inside of a
// path output: the module does not wait for its own path there (30.6).
static uint16_t insideStrengths(const NetAliasCache &cache,
                                talos_rt_context *context,
                                const NetDelayedMosEdge &device,
                                bool useNativeState) {
  DriverStateReader read(context, useNativeState, /*useSchedulePlan=*/false);
  uint64_t root = device.sourceRoot;
  if (auto component = cache.passComponentByRoot.find(root);
      component != cache.passComponentByRoot.end()) {
    const NetPassComponent &pass = cache.passComponents.at(component->second);
    if (pass.paths) {
      PathNetworkView view(cache, context, pass, read);
      return view.strengths(view.routes(device.sourceInside));
    }
  }
  uint8_t resolution = cache.resolutionByRoot.at(root);
  if (auto forced = forcedStrengths(cache, context, root, read))
    return *forced;
  uint16_t strengths = implicitNetStrength(resolution);
  auto combine = [&](uint16_t drive) {
    strengths = combineStrengthRanges(strengths, drive, resolution);
  };
  const auto &paths = *context->proceduralSpecifyPaths;
  const NetPathRoot &node = paths.netRoots.at(root);
  // From the inside outwards, each time without what came over the last path.
  std::vector<size_t> last;
  auto add = [&](NetPathRoot::Inputs inputs) {
    for (size_t stage : last)
      inputs.children.erase(
          std::remove(inputs.children.begin(), inputs.children.end(), stage),
          inputs.children.end());
    forEachPathDrive(context, paths, node, inputs, read, combine);
  };
  size_t stage = device.sourceInside;
  add(node.stages[stage].inputs);
  last = {stage};
  // Those with the same inside have the same inputs.
  for (size_t other = 0; other != node.stages.size(); ++other)
    if (other != stage &&
        node.stages[other].inputs.drivers ==
            node.stages[stage].inputs.drivers &&
        node.stages[other].inputs.children ==
            node.stages[stage].inputs.children &&
        node.stages[other].inputs.delayedDevices ==
            node.stages[stage].inputs.delayedDevices)
      last.push_back(other);
  add(node.outside);
  return withStoredCharge(cache, context, root, strengths);
}

enum class OutputUpdate {
  Unchanged,
  /// The output passes on something else now.
  Changed,
  /// The nets must take their values before the path selects a delay.
  NeedsNets,
  Failed,
};

// Takes what a module drives at an output now into the transitions of the path.
static OutputUpdate updateNetworkOutput(const NetAliasCache &cache,
                                        talos_rt_context *context,
                                        const NetPassComponent &pass,
                                        PathSwitchNetwork::Output &output,
                                        const DriverStateReader &read,
                                        bool reveal, bool netsChanged,
                                        NetPathBatch &batch) {
  PathNetworkView view(cache, context, pass, read);
  std::optional<SwitchRoutes> routes = view.routesInto(output);
  if (!routes) {
    reportTooManyRoutes(context, pass.paths->nodes[output.node].root);
    return OutputUpdate::Failed;
  }
  if (!reveal && output.requested && *output.requested == *routes)
    return OutputUpdate::Unchanged;
  uint16_t drive = view.strengths(*routes);
  auto &paths = *context->proceduralSpecifyPaths;
  auto &transitions = paths.dests[output.dest].transitions[output.bit];
  bool two = context->twoState();
  if (netsChanged && transitions.target(pathSymbol(
                         paths.dests[output.dest].net[output.bit].visible,
                         two)) != pathSymbol(drive, two))
    return OutputUpdate::NeedsNets;
  output.requested = std::make_shared<SwitchRoutes>(std::move(*routes));
  bool changed = updatePathOutput(context, paths, output.dest, output.bit,
                                  drive, reveal, std::nullopt, batch);
  return takeRoutes(output, transitions, changed) ? OutputUpdate::Changed
                                                  : OutputUpdate::Unchanged;
}

// Resolves a PathSwitchNetwork after a change of its sources or controls. First
// the nets take their values, so that a path whose input is one of them counts
// from this change (30.5.3). Then each dirty output takes on what its module
// drives. A path without a delay can change the nets again at once.
static bool settlePathNetwork(const NetAliasCache &cache,
                              talos_rt_context *context, NetPassComponent &pass,
                              bool &changed, bool useNativeState,
                              bool initializing,
                              const std::vector<uint64_t> *released,
                              bool preserveTriregs = false) {
  PathSwitchNetwork &network = *pass.paths;
  DriverStateReader read(context, useNativeState, /*useSchedulePlan=*/false);
  NetPathBatch batch;
  bool forceChanged =
      context->forceBitCount != 0 || network.lastForceBitCount != 0;
  bool dirtyAll =
      network.dirtyAll || initializing || released != nullptr || forceChanged;
  std::vector<PathSwitchNetwork::DirtySeed> seeds =
      std::move(network.dirtySeeds);
  network.dirtySeeds.clear();
  network.dirtyAll = false;
  network.explicitSeed = false;
  if (!dirtyAll && seeds.empty())
    dirtyAll = true;
  if (network.joined.empty() || forceChanged) {
    network.joined = PathNetworkView(cache, context, pass, read).joinNodes();
    network.lastForceBitCount = context->forceBitCount;
  }
  struct ClearJoinedIfForced {
    std::vector<uint32_t> &joined;
    bool clear;
    ~ClearJoinedIfForced() {
      if (clear)
        joined.clear();
    }
  } clearJoined{network.joined, context->forceBitCount != 0};

  const size_t rootCount = pass.roots.size();
  const size_t nodeCount = network.nodes.size();
  const size_t outputCount = network.outputs.size();
  std::vector<uint8_t> dirtyRoot(rootCount);
  std::vector<uint32_t> dirtyRoots;
  std::vector<uint8_t> dirtyDelayed(rootCount);
  std::vector<uint32_t> dirtyDelayedQueue;
  std::vector<uint8_t> dirtyOutput(outputCount);
  std::priority_queue<size_t, std::vector<size_t>, std::greater<size_t>>
      dirtyOutputs;
  std::vector<uint32_t> visited(nodeCount);
  uint32_t visitGen = 0;
  std::vector<uint32_t> walk;

  auto markRoot = [&](uint32_t index) {
    if (!std::exchange(dirtyRoot[index], 1))
      dirtyRoots.push_back(index);
    if (index < pass.delayed.size() && pass.delayed[index] &&
        !std::exchange(dirtyDelayed[index], 1))
      dirtyDelayedQueue.push_back(index);
  };
  auto markOutput = [&](uint32_t outIndex) {
    if (!std::exchange(dirtyOutput[outIndex], 1))
      dirtyOutputs.push(outIndex);
  };
  auto propagate = [&](uint32_t seedNode, uint32_t avoidNode,
                       bool passThrough) {
    if (++visitGen == 0) {
      visited.assign(nodeCount, 0);
      visitGen = 1;
    }
    uint32_t avoidJoined = avoidNode == PathSwitchNetwork::none
                               ? PathSwitchNetwork::none
                               : network.joined[avoidNode];
    walk.clear();
    visited[seedNode] = visitGen;
    walk.push_back(seedNode);
    for (size_t i = 0; i != walk.size(); ++i) {
      uint32_t u = walk[i];
      if (u < rootCount)
        markRoot(u);
      const PathSwitchNetwork::Node &node = network.nodes[u];
      if (node.hasDelayedMosSource)
        markRoot(u < rootCount ? u : node.outer);
      for (uint32_t outIdx : network.nodeOutputs[u])
        markOutput(outIdx);
      if (u < pass.delayed.size() && pass.delayed[u] &&
          !(u == seedNode && passThrough))
        continue;
      for (uint32_t next : network.innerReaders[u])
        if (visited[next] != visitGen && network.joined[next] != avoidJoined) {
          visited[next] = visitGen;
          walk.push_back(next);
        }
      for (const PathSwitchNetwork::OutDevice &edge :
           network.deviceReaders[u]) {
        const PathSwitchNetwork::Device &device =
            network.nodes[edge.target].devices[edge.deviceIndex];
        if (device.controlled &&
            cache.controlledPassStates.at(device.passSwitchId) == 0)
          continue;
        if (visited[edge.target] != visitGen &&
            network.joined[edge.target] != avoidJoined) {
          visited[edge.target] = visitGen;
          walk.push_back(edge.target);
        }
      }
    }
  };

  if (dirtyAll) {
    for (uint32_t i = 0; i != rootCount; ++i)
      markRoot(i);
    for (uint32_t i = 0; i != outputCount; ++i)
      markOutput(i);
  } else {
    for (const PathSwitchNetwork::DirtySeed &seed : seeds)
      propagate(seed.node, seed.avoid, seed.passThrough);
  }

  auto publish = [&] {
    for (bool again = true; std::exchange(again, false);) {
      // A net with a delay can pass on a value that it already has.
      if (!pass.delayed.empty()) {
        for (size_t q = 0; q != dirtyDelayedQueue.size(); ++q) {
          uint32_t index = dirtyDelayedQueue[q];
          dirtyDelayed[index] = 0;
          uint64_t root = pass.roots[index];
          PathNetworkView view(cache, context, pass, read);
          std::optional<SwitchRoutes> routes = view.routesToHold(index);
          if (!routes) {
            reportTooManyRoutes(context, root);
            return false;
          }
          SwitchRoutesRef &held = network.held[index];
          bool decayRefresh =
              preserveTriregs && network.nodes[index].resolution == 9;
          uint16_t netStr = view.netStrengths(index, *routes);
          if ((held && *held == *routes) ||
              (!decayRefresh &&
               !(showsAtOnce(root, initializing, released) ||
                 passesOnAtOnce(cache, context, root, netStr) ||
                 keepsState(cache, context, root, netStr))))
            continue;
          held = std::make_shared<SwitchRoutes>(std::move(*routes));
          propagate(index, PathSwitchNetwork::none, /*passThrough=*/true);
        }
        dirtyDelayedQueue.clear();
      }
      if (dirtyRoots.empty())
        break;
      std::sort(dirtyRoots.begin(), dirtyRoots.end());
      std::vector<uint64_t> roots;
      roots.reserve(dirtyRoots.size());
      std::vector<std::tuple<uint32_t, bool, bool>> triregBefore;
      for (uint32_t index : dirtyRoots) {
        dirtyRoot[index] = 0;
        uint64_t root = pass.roots[index];
        if (preserveTriregs && network.nodes[index].resolution == 9) {
          PathNetworkView view(cache, context, pass, read);
          SwitchRoutes routes = view.routes(index);
          if (view.active(routes) == strengthBit(0)) {
            uint16_t eff = effectiveTriregStrength(
                cache, context, root, view.strengths(routes),
                bit(context->stateValue, root),
                bit(context->stateUnknown, root));
            if (cache.isDelayedRoot(root)) {
              if (setDeliveredStrength(cache, context, root, eff))
                context->noteStrengthChange();
            } else {
              context->noteStrengthChange();
            }
          }
          continue;
        }
        roots.push_back(root);
        if (network.hasCharge && network.nodes[index].resolution == 9)
          triregBefore.emplace_back(index, bit(context->stateValue, root),
                                    bit(context->stateUnknown, root));
      }
      dirtyRoots.clear();
      if (roots.empty())
        break;
      bool different = false;
      if (!resolveNetRootsFromDrivers(cache, context, std::move(roots),
                                      different, useNativeState, released,
                                      /*receiversOnly=*/false,
                                      /*pathsUpdated=*/true, initializing,
                                      /*expandRoots=*/false))
        return false;
      changed |= different;
      // A new charge counts for the other nets of the network.
      if (different && network.hasCharge) {
        for (const auto &[index, oldV, oldU] : triregBefore) {
          uint64_t root = pass.roots[index];
          if (initializing || bit(context->stateValue, root) != oldV ||
              bit(context->stateUnknown, root) != oldU) {
            propagate(index, PathSwitchNetwork::none, /*passThrough=*/true);
            again = true;
          }
        }
      }
    }
    return true;
  };
  // Shows at once what the modules drive at the start or after a force.
  auto reveal = [&] {
    bool any = false;
    for (bool again = true; std::exchange(again, false);)
      for (PathSwitchNetwork::Output &output : network.outputs)
        if (showsAtOnce(network.nodes[output.node].root, initializing,
                        released) &&
            updateNetworkOutput(cache, context, pass, output, read,
                                /*reveal=*/true, /*netsChanged=*/false,
                                batch) == OutputUpdate::Changed) {
          again = any = true;
          propagate(output.target, output.node, /*passThrough=*/false);
        }
    return any;
  };
  if (initializing || released)
    reveal();
  if (context->schedulerStatus != TALOS_RT_OK || !publish())
    return false;
  if (initializing) {
    // The stored charges have their first values now.
    while (network.hasCharge && reveal())
      if (context->schedulerStatus != TALOS_RT_OK || !publish())
        return false;
    return context->schedulerStatus == TALOS_RT_OK;
  }
  bool netsChanged = false;
  while (!dirtyOutputs.empty()) {
    size_t index = dirtyOutputs.top();
    OutputUpdate update =
        updateNetworkOutput(cache, context, pass, network.outputs[index], read,
                            /*reveal=*/false, netsChanged, batch);
    if (context->schedulerStatus != TALOS_RT_OK)
      return false;
    if (update == OutputUpdate::NeedsNets) {
      if (!publish())
        return false;
      netsChanged = false;
      continue;
    }
    dirtyOutputs.pop();
    dirtyOutput[index] = 0;
    if (update == OutputUpdate::Changed) {
      netsChanged = true;
      const PathSwitchNetwork::Output &output = network.outputs[index];
      propagate(output.target, output.node, /*passThrough=*/false);
    }
    if (dirtyOutputs.empty() && netsChanged) {
      if (!publish())
        return false;
      netsChanged = false;
    }
  }
  if (netsChanged && !publish())
    return false;
  return true;
}

static bool resolveNetRootsFromDrivers(
    const NetAliasCache &cache, talos_rt_context *context,
    std::vector<uint64_t> affectedRoots, bool &changed, bool useNativeState,
    const std::vector<uint64_t> *releasedRoots, bool receiversOnly,
    bool pathsUpdated, bool initializing, bool expandRoots,
    const std::vector<uint64_t> *quietRoots) {
  const ScheduledProcess *active =
      !context->programTrackingSealed && context->activeNativeProcess
          ? findScheduledProcess(context, context->activeLogicalProcessToken &
                                              ~kNativeLogicalProcessTag)
          : nullptr;
  const bool rootInitializing = initializing || (active && active->rootProcess);
  if (affectedRoots.empty())
    return false;
  uint64_t soleChange = affectedRoots.size() == 1 && !rootInitializing &&
                                !releasedRoots && !context->saif
                            ? affectedRoots.front()
                            : UINT64_MAX;
  if (context->proceduralSpecifyPaths && !pathsUpdated &&
      !context->proceduralSpecifyPaths->netSites.empty()) {
    auto &paths = *context->proceduralSpecifyPaths;
    if (!paths.boundNets) {
      if (!bindNetPaths(context, context->netAliases, paths))
        return false;
      // All networks start here, also one that nothing drives.
      if (paths.hasSwitchNetworks)
        for (auto &[id, pass] : context->netAliases.passComponents)
          if (pass.paths &&
              !settlePathNetwork(cache, context, pass, changed, useNativeState,
                                 /*initializing=*/true, nullptr))
            return false;
    }
    std::vector<uint64_t> components;
    if (paths.hasSwitchNetworks) {
      auto inNetwork = [&](uint64_t root) {
        auto component = cache.passComponentByRoot.find(root);
        if (component == cache.passComponentByRoot.end())
          return false;
        NetPassComponent &pass =
            context->netAliases.passComponents.at(component->second);
        if (!pass.paths)
          return false;
        if (std::find(components.begin(), components.end(),
                      component->second) == components.end())
          components.push_back(component->second);
        if (!pass.paths->explicitSeed && !pass.paths->dirtyAll) {
          uint32_t idx =
              std::lower_bound(pass.roots.begin(), pass.roots.end(), root) -
              pass.roots.begin();
          for (uint32_t node : pass.paths->rootAndInsides[idx])
            pass.paths->dirtySeeds.push_back({node, PathSwitchNetwork::none,
                                              /*passThrough=*/false});
        }
        return true;
      };
      affectedRoots.erase(
          std::remove_if(affectedRoots.begin(), affectedRoots.end(), inNetwork),
          affectedRoots.end());
    }
    if (!affectedRoots.empty()) {
      if (!receiversOnly && expandRoots)
        expandResolutionRoots(cache, affectedRoots);
      if (!updateNetPaths(context, cache, affectedRoots, useNativeState,
                          rootInitializing, releasedRoots))
        return false;
    }
    if (!components.empty()) {
      if (!affectedRoots.empty() &&
          !resolveNetRootsFromDrivers(
              cache, context, std::move(affectedRoots), changed, useNativeState,
              releasedRoots, receiversOnly, /*pathsUpdated=*/true, initializing,
              /*expandRoots=*/false, quietRoots))
        return false;
      for (uint64_t component : components)
        if (!settlePathNetwork(cache, context,
                               context->netAliases.passComponents.at(component),
                               changed, useNativeState, rootInitializing,
                               releasedRoots))
          return false;
      return true;
    }
    if (affectedRoots.empty())
      return true;
  } else if (!receiversOnly && expandRoots) {
    expandResolutionRoots(cache, affectedRoots);
  }
  auto atOnce = [&](uint64_t root) {
    return showsAtOnce(root, rootInitializing, releasedRoots);
  };
  bool delayedSwitch =
      !receiversOnly && !cache.delayedSwitchRoots.empty() &&
      std::any_of(
          affectedRoots.begin(), affectedRoots.end(),
          [&](uint64_t root) { return cache.delayedSwitchRoots.count(root); });
  if (delayedSwitch) {
    if (cache.hasDelayedLoops &&
        !updateDelayedSwitchNetworks(cache, context, affectedRoots,
                                     useNativeState, atOnce))
      return false;
    orderByDevices(cache, affectedRoots);
  }
  std::vector<NetPublication> publications;
  std::optional<VPIChangeBatch> delayVPIChanges;
  std::optional<talos::runtime::ObserverPublications> delayPublications;
  std::optional<std::unordered_map<const talos_rt_observer_descriptor_v1 *,
                                   std::array<uint64_t, 3>>>
      sampledDelays;
  auto sampleDelay = [&](const talos_rt_observer_descriptor_v1 &evaluator,
                         const std::array<uint64_t, 3> &defaults)
      -> const std::array<uint64_t, 3> * {
    if (!sampledDelays)
      sampledDelays.emplace();
    auto [sample, first] = sampledDelays->try_emplace(&evaluator);
    if (first) {
      if (!delayVPIChanges)
        delayVPIChanges.emplace(context);
      if (!delayPublications)
        delayPublications.emplace(context);
      talos_rt_status status =
          readNetDelay(context, evaluator, sample->second, useNativeState);
      if (status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        return nullptr;
      }
      if (sample->second[2] == UINT64_MAX)
        sample->second[2] = defaults[2];
    }
    return &sample->second;
  };
  auto finishDelays = [&]() -> bool {
    if (delayPublications) {
      bool ok = delayPublications->deliver();
      delayPublications.reset();
      if (!ok)
        return false;
    }
    delayVPIChanges.reset();
    return context->schedulerStatus == TALOS_RT_OK;
  };
  const bool onlyPaths = context->proceduralSpecifyPaths &&
                         !context->proceduralSpecifyPaths->netRoots.empty() &&
                         !context->saif && !context->overridesActive() &&
                         !releasedRoots && !rootInitializing;
  for (uint64_t root : affectedRoots) {
    // A wire driven only by a module's resolved output already has its
    // final strength range (6.6.1, 28.12). While a change is pending the
    // raw slots can change without publishing the net again.
    if (onlyPaths) {
      auto found = context->proceduralSpecifyPaths->netRoots.find(root);
      if (found != context->proceduralSpecifyPaths->netRoots.end() &&
          found->second.onlyDrive) {
        auto [v, u] = runtime::resolvedBit(*found->second.onlyDrive);
        bool oldValue = bit(context->stateValue, root);
        bool oldUnknown = bit(context->stateUnknown, root);
        if (!found->second.fourState && u)
          v = u = false;
        if (v != oldValue || u != oldUnknown ||
            !context->signalValueSnapshots.empty())
          publications.push_back({root, oldValue, oldUnknown, v, u});
        continue;
      }
    }
    auto members = cache.members.find(root);
    if (members == cache.members.end())
      return false;
    // The resolution function has already combined the drivers of a
    // user-defined net. Release reveals its retained result, including
    // through collapsed ports, without applying wire strengths (6.6.7).
    if (releasedRoots && !context->continuousMask.empty()) {
      auto resolved =
          std::find_if(members->second.begin(), members->second.end(),
                       [&](uint64_t bitIndex) {
                         const auto *net = cache.netContaining(bitIndex);
                         return net && net->userDefined &&
                                bit(context->continuousMask, bitIndex);
                       });
      if (resolved != members->second.end()) {
        for (uint64_t destination : members->second)
          publications.push_back({destination,
                                  bit(context->stateValue, destination),
                                  bit(context->stateUnknown, destination),
                                  bit(context->continuousValue, *resolved),
                                  bit(context->continuousUnknown, *resolved)});
        continue;
      }
    }
    // IEEE 1800-2017 28.12 defines an ambiguous signal as a range on the
    // signed Figure 28-2 strength scale. Resolve the small, fixed 15-point
    // domain exactly, then collapse the final range to a four-state value.
    // Keeping L/H ranges until every driver participates is essential: a
    // strong L combined with a strong 0 resolves to 0, not x.
    uint8_t resolution = cache.resolutionByRoot.at(root);
    uint16_t resolvedStrengths = 0;
    if (!computeResolvedStrengths(cache, context, root, useNativeState,
                                  /*useSchedulePlan=*/false, /*query=*/false,
                                  resolvedStrengths))
      return false;
    auto [resolvedValue, resolvedUnknown] =
        runtime::resolvedBit(resolvedStrengths);
    bool resolvedZ = resolvedValue && resolvedUnknown;
    bool chargeValue = false;
    bool chargeUnknown = true;
    uint16_t chargeStrengths = strengthBit(0);
    if (resolution == 9 && resolvedZ) {
      if (!sharedCharge(cache, context, root, chargeStrengths))
        return false;
      // Only a known 0 or 1 charge survives; anything else, including no
      // charge at all, is x.
      runtime::ResolvedBit charge = runtime::resolvedBit(chargeStrengths);
      chargeUnknown = charge.unknown;
      chargeValue = !charge.unknown && charge.value;
    }
    const uint32_t delayedId = cache.delayedRootId(root);
    const bool passesOnLater = delayedId != UINT32_MAX;
    const bool onLoop = passesOnLater && cache.hasDelayedLoops &&
                        DelayedSwitchNetwork::find(cache, context, root);
    const uint16_t arrivingStrengths =
        (resolution == 9 && resolvedZ)
            ? effectiveTriregStrength(cache, context, root, chargeStrengths,
                                      chargeValue,
                                      !context->twoState() && chargeUnknown)
            : (passesOnLater
                   ? strengthsToHold(cache, context, root, useNativeState,
                                     resolvedStrengths)
                   : resolvedStrengths);
    const bool compareStrength = passesOnLater;
    uint16_t currentDelivered = 0;
    if (passesOnLater) {
      if (context->deliveredNetStrengths.size() <= delayedId)
        context->deliveredNetStrengths.resize(cache.delayedRootsList.size(), 0);
      uint16_t raw = context->deliveredNetStrengths[delayedId];
      currentDelivered =
          withStoredCharge(cache, context, root,
                           raw != 0 ? raw : implicitNetStrength(resolution));
      if (currentDelivered != arrivingStrengths) {
        bool immediate = atOnce(root);
        if (!immediate && (resolution == 9 || context->overridesActive() ||
                           members->second.size() > 1))
          immediate = passesOnAtOnce(cache, context, root, resolvedStrengths);
        if (immediate) {
          context->deliveredNetStrengths[delayedId] = arrivingStrengths;
          currentDelivered =
              withStoredCharge(cache, context, root, arrivingStrengths);
          if (!rootInitializing)
            context->noteStrengthChange();
        }
      }
    }
    if (!cache.delayedMosBySource.empty())
      if (auto outgoing = cache.delayedMosBySource.find(root);
          outgoing != cache.delayedMosBySource.end()) {
        uint16_t passedStrengths = resolvedStrengths;
        if (passesOnLater) {
          if (!computeResolvedStrengths(cache, context, root, useNativeState,
                                        /*useSchedulePlan=*/false,
                                        /*query=*/true, passedStrengths))
            return false;
        } else if (passedStrengths == strengthBit(0) && resolution == 9 &&
                   !cache.chargeStrengthByBit.empty()) {
          if (!sharedCharge(cache, context, root, passedStrengths,
                            /*query=*/false))
            return false;
        }
        for (uint64_t edgeKey : outgoing->second) {
          auto edge = cache.delayedMosEdges.find(edgeKey);
          if (edge == cache.delayedMosEdges.end())
            return false;
          auto control = context->delayedMosControls.find(edge->second.control);
          if (control == context->delayedMosControls.end())
            continue;
          uint16_t strengths = passedStrengths;
          if (edge->second.sourceInside != UINT32_MAX)
            strengths =
                insideStrengths(cache, context, edge->second, useNativeState);
          if (!scheduleDelayedMosEdge(context, edge->second, strengths,
                                      control->second, useNativeState))
            return false;
        }
      }
    bool anyPending = false;
    InertialNetPending *singlePending = nullptr;
    for (uint64_t destination : members->second) {
      const NetAliasRange *net = cache.netContaining(destination);
      if (!net)
        return false;
      bool publishUnknown = net->fourState && resolvedUnknown;
      bool publishValue = net->fourState
                              ? resolvedValue
                              : (resolvedUnknown ? false : resolvedValue);
      if (resolution == 9 && resolvedZ) {
        publishValue = chargeValue;
        publishUnknown = net->fourState && chargeUnknown;
      }
      uint64_t mask = uint64_t{1} << (destination % 64);
      bool forced = destination / 64 < context->forceMask.size() &&
                    (context->forceMask[destination / 64] & mask) != 0;
      bool assigned = destination / 64 < context->assignMask.size() &&
                      (context->assignMask[destination / 64] & mask) != 0;
      if (forced || assigned) {
        publishValue = bit(context->stateValue, destination);
        publishUnknown = bit(context->stateUnknown, destination);
      }
      NetPublication publication{destination,
                                 bit(context->stateValue, destination),
                                 bit(context->stateUnknown, destination),
                                 publishValue, publishUnknown};
      static const std::optional<std::array<uint64_t, 3>> noDelay;
      const auto &delays =
          net->propagationDelays.empty()
              ? noDelay
              : net->propagationDelays[destination - net->valueOffset];
      // Release reveals the drivers immediately (IEEE 1800-2023 10.6.2), also
      // of a trireg that one drives. Remote switch nodes and charge decay still
      // have their own delays. The root initializer sets the values that nets
      // start with.
      bool revealed = releasedRoots && !(resolution == 9 && resolvedZ) &&
                      std::binary_search(releasedRoots->begin(),
                                         releasedRoots->end(), root);
      if (delays && !rootInitializing && !revealed && !forced && !assigned) {
        const auto *dynamic = cache.dynamicDelays.get();
        const auto *evaluator = dynamic ? dynamic->forRoot(root) : nullptr;
        auto evalDelay = [&](const std::array<uint64_t, 3> &defaults)
            -> const std::array<uint64_t, 3> * {
          return evaluator ? sampleDelay(*evaluator, defaults) : &defaults;
        };
        InertialNetPending *livePending = nullptr;
        if (resolution == 9 && resolvedZ) {
          // Charge sharing takes effect on entry to the capacitive state;
          // decay is a later transition from that shared value to x.
          publications.push_back(publication);
          bool decay = !publishUnknown;
          if (decay && ((*delays)[2] != UINT64_MAX || evaluator)) {
            uint16_t decayStrengths =
                ownTriregCharge(cache, root, false, !context->twoState());
            // Two states hold the x of the lost charge as 0.
            if (!scheduleNetBit(context, root, destination, publishValue,
                                publishUnknown, false, !context->twoState(),
                                false, true, decayStrengths, currentDelivered,
                                delayedId, /*compareStrength=*/false, *delays,
                                resolution, /*chargeDecay=*/true, evalDelay,
                                &livePending))
              return false;
          } else {
            cancelNetBit(context, destination);
          }
        } else {
          // Select rise/fall/turn-off/x delay from the resolved four-state
          // value even under --two-state (IEEE 1800-2023 28.16 Table 28-9).
          if (!scheduleNetBit(context, root, destination,
                              bit(context->stateValue, destination),
                              bit(context->stateUnknown, destination),
                              publishValue, publishUnknown, resolvedValue,
                              resolvedUnknown, arrivingStrengths,
                              currentDelivered, delayedId, compareStrength,
                              *delays, resolution, /*chargeDecay=*/false,
                              evalDelay, &livePending))
            return false;
        }
        if (livePending) {
          anyPending = true;
          singlePending = livePending;
        }
      } else {
        // A change that waits is from before a force or release.
        if ((revealed || forced || assigned) &&
            !context->inertialNetPending.empty() &&
            context->inertialNetPending.count(destination))
          cancelNetBit(context, destination);
        publications.push_back(publication);
      }
    }
    if (passesOnLater && anyPending && !(resolution == 9 && resolvedZ) &&
        !cache.passComponentByRoot.empty()) {
      SwitchRoutesRef routes =
          routesOfNetwork(cache, context, root, useNativeState);
      if (context->schedulerStatus != TALOS_RT_OK)
        return false;
      SwitchNetView view;
      if (onLoop) {
        auto network = DelayedSwitchNetwork::find(cache, context, root);
        view = network->arriving(network->indexOf(root));
      }
      if (routes || !view.empty()) {
        if (members->second.size() == 1 && singlePending) {
          singlePending->switchView = std::move(view);
          singlePending->routes = std::move(routes);
        } else {
          for (uint64_t destination : members->second)
            if (auto pending = context->inertialNetPending.find(destination);
                pending != context->inertialNetPending.end()) {
              pending->second.switchView = view;
              pending->second.routes = routes;
            }
        }
      }
      // Until this drive arrives nothing else in a single-source
      // component can change. A control change supplies all its roots.
      if (root == soleChange && !onLoop && singlePending &&
          !singlePending->chargeDecay && root == affectedRoots.front() &&
          members->second.size() == 1 &&
          !cache.chargeStrengthByBit.count(members->second.front())) {
        auto component = cache.passComponentByRoot.find(root);
        if (component != cache.passComponentByRoot.end()) {
          auto &pass = cache.passComponents.at(component->second);
          if (pass.singleDelayedSource || pass.drivenBoundary)
            return finishDelays();
        }
      }
    }
  }
  if (publications.empty())
    return finishDelays();
  if (!publishNetBitsImpl(context, cache, publications, changed, quietRoots))
    return false;
  return finishDelays();
}

bool passOnDelayedNets(const NetAliasCache &cache, talos_rt_context *context,
                       const std::vector<NetPublication> &publications,
                       const std::vector<DelayedNetDelivery> &deliveries,
                       bool &changed) {
  const bool useNativeState = context->nativeStateValue != nullptr;
  std::vector<uint64_t> decayRoots, normalRoots;
  for (const DelayedNetDelivery &delivery : deliveries) {
    if (!cache.delayedSwitchRoots.count(delivery.root))
      continue;
    if (delivery.chargeDecay)
      decayRoots.push_back(delivery.root);
    else
      normalRoots.push_back(delivery.root);
  }
  auto dedup = [](std::vector<uint64_t> &list) {
    if (list.size() <= 1)
      return;
    std::sort(list.begin(), list.end());
    list.erase(std::unique(list.begin(), list.end()), list.end());
  };
  dedup(decayRoots);
  for (const NetPublication &publication : publications) {
    uint64_t root = cache.rootByBit.at(publication.destination);
    if (!cache.delayedSwitchRoots.count(root))
      continue;
    if (!decayRoots.empty() &&
        std::binary_search(decayRoots.begin(), decayRoots.end(), root))
      continue;
    normalRoots.push_back(root);
  }
  dedup(normalRoots);

  if (!decayRoots.empty()) {
    // IEEE 1800-2023 6.6.4.1, 6.6.4.2: when one trireg decays in a switch
    // network, only that trireg becomes X; joined triregs keep their stored
    // values, and non-trireg nets take whatever shared charge remains.
    if (cache.hasDelayedLoops) {
      std::vector<uint64_t> networkFirsts;
      for (uint64_t root : decayRoots) {
        auto where = cache.passComponentByRoot.find(root);
        if (where == cache.passComponentByRoot.end())
          continue;
        const auto &pass = cache.passComponents.at(where->second);
        if (!pass.paths && pass.hasDelayedLoop && !pass.singleDelayedSource)
          networkFirsts.push_back(pass.roots.front());
      }
      dedup(networkFirsts);
      if (!networkFirsts.empty() &&
          !updateDelayedSwitchNetworks(cache, context, networkFirsts,
                                       useNativeState,
                                       [](uint64_t) { return false; }))
        return false;
    }
    std::vector<uint64_t> decayReceivers;
    std::vector<uint64_t> decayPathComponents;
    std::unordered_set<uint64_t> refreshedTriregs;
    for (uint64_t root : decayRoots) {
      if (!cache.delayedMosBySource.empty())
        if (auto outgoing = cache.delayedMosBySource.find(root);
            outgoing != cache.delayedMosBySource.end()) {
          uint16_t passedStrengths = 0;
          if (!computeResolvedStrengths(cache, context, root, useNativeState,
                                        /*useSchedulePlan=*/false,
                                        /*query=*/true, passedStrengths))
            return false;
          for (uint64_t edgeKey : outgoing->second) {
            auto edge = cache.delayedMosEdges.find(edgeKey);
            if (edge == cache.delayedMosEdges.end())
              return false;
            auto control =
                context->delayedMosControls.find(edge->second.control);
            if (control == context->delayedMosControls.end())
              continue;
            uint16_t strengths = passedStrengths;
            if (edge->second.sourceInside != UINT32_MAX)
              strengths =
                  insideStrengths(cache, context, edge->second, useNativeState);
            if (!scheduleDelayedMosEdge(context, edge->second, strengths,
                                        control->second, useNativeState))
              return false;
          }
        }
      auto where = cache.passComponentByRoot.find(root);
      if (where == cache.passComponentByRoot.end())
        continue;
      auto &pass = context->netAliases.passComponents.at(where->second);
      auto index =
          std::lower_bound(pass.roots.begin(), pass.roots.end(), root) -
          pass.roots.begin();
      if (pass.paths) {
        pass.paths->dirtySeeds.push_back({static_cast<uint32_t>(index),
                                          PathSwitchNetwork::none,
                                          /*passThrough=*/true});
        pass.paths->explicitSeed = true;
        decayPathComponents.push_back(where->second);
        continue;
      }
      bool conductsOut = pass.conductsOut[index] != 0;
      for (uint64_t memberRoot : pass.roots) {
        if (cache.resolutionByRoot.at(memberRoot) == 9) {
          if (!refreshedTriregs.insert(memberRoot).second)
            continue;
          uint16_t active = strengthBit(0);
          if (memberRoot != root &&
              !computeDrivenStrengths(cache, context, memberRoot,
                                      useNativeState, /*useSchedulePlan=*/false,
                                      /*query=*/false, active))
            return false;
          if (active == strengthBit(0)) {
            uint16_t shared = strengthBit(0);
            if (!sharedCharge(cache, context, memberRoot, shared))
              return false;
            uint16_t eff =
                effectiveTriregStrength(cache, context, memberRoot, shared,
                                        bit(context->stateValue, memberRoot),
                                        bit(context->stateUnknown, memberRoot));
            if (cache.isDelayedRoot(memberRoot)) {
              if (setDeliveredStrength(cache, context, memberRoot, eff))
                context->noteStrengthChange();
            } else {
              context->noteStrengthChange();
            }
          }
        } else if (conductsOut) {
          decayReceivers.push_back(memberRoot);
        }
      }
    }
    dedup(decayReceivers);
    if (!decayReceivers.empty() &&
        !resolveNetRootsFromDrivers(cache, context, std::move(decayReceivers),
                                    changed, useNativeState, nullptr,
                                    /*receiversOnly=*/true,
                                    /*pathsUpdated=*/false,
                                    /*initializing=*/false,
                                    /*expandRoots=*/false))
      return false;
    dedup(decayPathComponents);
    for (uint64_t component : decayPathComponents)
      if (!settlePathNetwork(cache, context,
                             context->netAliases.passComponents.at(component),
                             changed, useNativeState, /*initializing=*/false,
                             nullptr, /*preserveTriregs=*/true))
        return false;
  }

  std::vector<uint64_t> roots;
  for (uint64_t root : normalRoots) {
    // A later control change will use the newly held value. Until then
    // a nonconducting switch cannot propagate it (28.8).
    if (!cache.delayedMosBySource.count(root)) {
      auto where = cache.passComponentByRoot.find(root);
      if (where == cache.passComponentByRoot.end())
        continue;
      const auto &pass = cache.passComponents.at(where->second);
      auto index = std::lower_bound(pass.roots.begin(), pass.roots.end(), root)
                   - pass.roots.begin();
      if (!pass.paths && !pass.conductsOut[index])
        continue;
      // At the only delay of this component the new value is already
      // installed. Just its receivers need to resolve again (28.16).
      if ((pass.drivenBoundary || pass.singleDelayedSource) && roots.empty() &&
          normalRoots.size() == 1 && decayRoots.empty() &&
          context->netDepositHolds.empty()) {
        roots = pass.roots;
        roots.erase(roots.begin() + index);
        return resolveNetRootsFromDrivers(cache, context, std::move(roots),
                                          changed, useNativeState, nullptr,
                                          true);
      }
    }
    roots.push_back(root);
  }
  return roots.empty() || resolveNetRoots(cache, context, std::move(roots),
                                          changed, useNativeState);
}

static bool resolveNetRootsImpl(const NetAliasCache &cache,
                                talos_rt_context *context,
                                std::vector<uint64_t> affectedRoots,
                                bool &changed, bool useNativeState,
                                const std::vector<uint64_t> *releasedRoots,
                                const std::vector<uint64_t> *quietRoots) {
  if (context->netDepositHolds.empty())
    return resolveNetRootsFromDrivers(cache, context, std::move(affectedRoots),
                                      changed, useNativeState, releasedRoots,
                                      false, false, false, true, quietRoots);
  if (affectedRoots.empty())
    return false;
  expandResolutionRoots(cache, affectedRoots);
  std::vector<uint64_t> released;
  endDepositHolds(cache, context, affectedRoots, released);
  bool resolved = resolveNetRootsFromDrivers(
      cache, context, std::move(affectedRoots), changed, useNativeState,
      releasedRoots, false, false, false, true, quietRoots);
  // As after a release, the bits return to the clean native path only once
  // their drivers' value is published.
  for (uint64_t bit : released)
    talos_rt_aot_release_range_unlocked(context, bit, 1);
  return resolved;
}

// Resolving a root from its drivers ends any deposit hold on it.
bool resolveNetRoots(const NetAliasCache &cache, talos_rt_context *context,
                     std::vector<uint64_t> affectedRoots, bool &changed,
                     bool useNativeState,
                     const std::vector<uint64_t> *releasedRoots) {
  return resolveNetRootsImpl(cache, context, std::move(affectedRoots), changed,
                             useNativeState, releasedRoots, nullptr);
}

static inline uint64_t reverseWordBits(uint64_t value, unsigned count) {
  if (count <= 1)
    return value & packedWidthMask(count);
#if defined(__has_builtin)
#if __has_builtin(__builtin_bitreverse64)
  return __builtin_bitreverse64(value) >> (64 - count);
#endif
#endif
  value = ((value >> 1) & 0x5555555555555555ULL) |
          ((value & 0x5555555555555555ULL) << 1);
  value = ((value >> 2) & 0x3333333333333333ULL) |
          ((value & 0x3333333333333333ULL) << 2);
  value = ((value >> 4) & 0x0f0f0f0f0f0f0f0fULL) |
          ((value & 0x0f0f0f0f0f0f0f0fULL) << 4);
  value = ((value >> 8) & 0x00ff00ff00ff00ffULL) |
          ((value & 0x00ff00ff00ff00ffULL) << 8);
  value = ((value >> 16) & 0x0000ffff0000ffffULL) |
          ((value & 0x0000ffff0000ffffULL) << 16);
  value = (value >> 32) | (value << 32);
  return value >> (64 - count);
}

static inline uint64_t loadContribWord(const CanonicalPlane &plane,
                                       const DriverWordContribution &contrib,
                                       uint64_t delta, unsigned count) {
  if (contrib.step > 0)
    return loadPackedBits(plane, contrib.baseOffset + delta, count);
  uint64_t low = contrib.baseOffset - delta - (count - 1);
  return reverseWordBits(loadPackedBits(plane, low, count), count);
}

static inline void wordToPackedBytes(uint64_t word, unsigned count,
                                     uint8_t (&out)[8]) {
  std::memset(out, 0, sizeof(out));
  storePackedBytes(out, 0, count, word);
}

static void classifyWordRun(DriverWordRun &run) {
  bool allUniformNonZero = !run.contributions.empty();
  uint8_t uniformStrength =
      run.contributions.empty() ? 0 : run.contributions.front().strength0;
  bool anySupplyContrib = false;
  uint8_t activeLevels = 0;
  if (run.resolution == 5 || run.resolution == 6)
    activeLevels |= uint8_t{1} << (5 - 1);
  else if (run.resolution == 7 || run.resolution == 8)
    activeLevels |= uint8_t{1} << (7 - 1);
  for (const DriverWordContribution &contrib : run.contributions) {
    if (contrib.strength0 == 0 || contrib.strength0 != contrib.strength1 ||
        contrib.strength0 != uniformStrength)
      allUniformNonZero = false;
    if (contrib.strength0 == 7 || contrib.strength1 == 7)
      anySupplyContrib = true;
    if (contrib.strength0 != 0)
      activeLevels |= uint8_t{1} << (contrib.strength0 - 1);
    if (contrib.strength1 != 0)
      activeLevels |= uint8_t{1} << (contrib.strength1 - 1);
  }
  run.activeLevels = activeLevels;
  run.supplyDominated =
      (run.resolution == 7 || run.resolution == 8) && !anySupplyContrib;
  if (run.supplyDominated) {
    run.form = BytecodeWordRunForm::StrongWire;
  } else if ((run.resolution <= 2 && allUniformNonZero) ||
             ((run.resolution == 5 || run.resolution == 6) &&
              allUniformNonZero && uniformStrength > 5)) {
    run.form = BytecodeWordRunForm::StrongWire;
  } else if (run.resolution == 3 && allUniformNonZero) {
    run.form = BytecodeWordRunForm::WiredAnd;
  } else if (run.resolution == 4 && allUniformNonZero) {
    run.form = BytecodeWordRunForm::WiredOr;
  } else {
    run.form = BytecodeWordRunForm::MultiStrength;
  }
}

// Build a 64-bit word-wise resolution plan for a driver range (IEEE 1800-2023
// 6.6.1, 6.6.3, 6.6.5, 6.6.6, 28.10, 28.12). Trireg (6.6.4), switches,
// delayed nets, overlapping net/driver storage, and duplicate-root drivers
// fall back to the scalar strength resolver.
static std::shared_ptr<const DriverWordPlan>
buildDriverWordPlan(const NetAliasCache &cache, const NetAliasRange &driver) {
  auto netSlot = firstOverlappingRange(cache.nets, driver.valueOffset);
  if (netSlot != cache.nets.end() &&
      netSlot->valueOffset < driver.valueOffset + driver.width)
    return nullptr;

  auto plan = std::make_shared<DriverWordPlan>();
  std::unordered_set<uint64_t> seenRoots;
  uint64_t prevRoot = 0;
  bool havePrevRoot = false;

  for (uint64_t bitIndex = 0; bitIndex != driver.width; ++bitIndex) {
    uint64_t targetBit = driver.targetOffset + bitIndex;
    auto rootIt = cache.rootByBit.find(targetBit);
    if (rootIt == cache.rootByBit.end())
      return nullptr;
    uint64_t root = rootIt->second;
    if (havePrevRoot) {
      if (!seenRoots.empty()) {
        if (!seenRoots.insert(root).second)
          return nullptr;
      } else if (root <= prevRoot) {
        seenRoots.reserve(static_cast<size_t>(driver.width));
        for (uint64_t prior = 0; prior != bitIndex; ++prior)
          seenRoots.insert(cache.rootByBit.at(driver.targetOffset + prior));
        if (!seenRoots.insert(root).second)
          return nullptr;
      }
    }
    prevRoot = root;
    havePrevRoot = true;

    if (cache.passComponentByRoot.count(root) ||
        cache.delayedMosBySource.count(root) ||
        cache.delayedMosByDestination.count(root))
      return nullptr;
    uint8_t resolution = cache.resolutionByRoot.at(root);
    if (resolution > 8)
      return nullptr;
    auto members = cache.members.at(root);
    if (members.empty())
      return nullptr;
    auto contribBits = cache.driverBits.at(root);

    bool extended = false;
    if (!plan->runs.empty()) {
      DriverWordRun &cur = plan->runs.back();
      if (cur.resolution == resolution &&
          cur.members.size() == members.size() &&
          cur.contributions.size() == contribBits.size()) {
        const uint64_t *memberPtr = members.begin();
        const NetDriverBit *contribPtr = contribBits.begin();
        bool matches = true;
        for (size_t i = 0; matches && i != members.size(); ++i) {
          uint64_t memberBit = memberPtr[i];
          const NetAliasRange *net = cache.netContaining(memberBit);
          const DriverWordMember &cm = cur.members[i];
          if (!net || !net->propagationDelays.empty() ||
              cm.fourState != net->fourState ||
              cm.netBegin != net->valueOffset || cm.netWidth != net->width) {
            matches = false;
            break;
          }
          uint64_t prev =
              cm.step > 0 ? cm.baseOffset + (cur.width - 1)
                          : cm.baseOffset - (cur.width - 1);
          if (cur.width == 1) {
            if (memberBit != prev + 1 && (prev == 0 || memberBit != prev - 1))
              matches = false;
          } else {
            uint64_t expected = cm.step > 0 ? prev + 1 : prev - 1;
            if ((cm.step < 0 && prev == 0) || memberBit != expected)
              matches = false;
          }
        }
        for (size_t i = 0; matches && i != contribBits.size(); ++i) {
          const NetDriverBit &db = contribPtr[i];
          const DriverWordContribution &cc = cur.contributions[i];
          if (cc.strength0 != db.strength0 || cc.strength1 != db.strength1) {
            matches = false;
            break;
          }
          uint64_t prev =
              cc.step > 0 ? cc.baseOffset + (cur.width - 1)
                          : cc.baseOffset - (cur.width - 1);
          if (cur.width == 1) {
            if (db.valueOffset != prev + 1 &&
                (prev == 0 || db.valueOffset != prev - 1))
              matches = false;
          } else {
            uint64_t expected = cc.step > 0 ? prev + 1 : prev - 1;
            if ((cc.step < 0 && prev == 0) || db.valueOffset != expected)
              matches = false;
          }
        }
        if (matches) {
          if (cur.width == 1) {
            for (size_t i = 0; i != members.size(); ++i)
              cur.members[i].step =
                  memberPtr[i] == cur.members[i].baseOffset + 1 ? 1 : -1;
            for (size_t i = 0; i != contribBits.size(); ++i)
              cur.contributions[i].step =
                  contribPtr[i].valueOffset ==
                          cur.contributions[i].baseOffset + 1
                      ? 1
                      : -1;
          }
          ++cur.width;
          extended = true;
        }
      }
    }
    if (extended)
      continue;

    DriverWordRun run;
    run.driverOffset = bitIndex;
    run.width = 1;
    run.resolution = resolution;
    run.members.reserve(members.size());
    for (uint64_t memberBit : members) {
      const NetAliasRange *net = cache.netContaining(memberBit);
      if (!net || !net->propagationDelays.empty())
        return nullptr;
      run.members.push_back(
          {memberBit, 1, net->fourState, net->valueOffset, net->width});
    }
    run.contributions.reserve(contribBits.size());
    for (const NetDriverBit &db : contribBits)
      run.contributions.push_back(
          {db.valueOffset, 1, db.strength0, db.strength1});
    plan->runs.push_back(std::move(run));
  }

  for (DriverWordRun &run : plan->runs)
    classifyWordRun(run);
  return plan;
}

static void resolveWordChunk(const talos_rt_context *context,
                             const DriverWordRun &run, uint64_t delta,
                             unsigned count, uint64_t &resV, uint64_t &resU) {
  const uint64_t mask = packedWidthMask(count);
  if (run.supplyDominated) {
    resV = run.resolution == 8 ? mask : 0;
    resU = 0;
    return;
  }
  const bool twoState = context->twoState();
  switch (run.form) {
  case BytecodeWordRunForm::StrongWire: {
    if (run.contributions.size() == 1 && run.resolution <= 2) {
      resV = loadContribWord(context->stateValue, run.contributions.front(),
                             delta, count) &
             mask;
      resU = twoState
                 ? 0
                 : (loadContribWord(context->stateUnknown,
                                    run.contributions.front(), delta, count) &
                    mask);
      return;
    }
    if (twoState) {
      uint64_t acc = 0;
      for (const DriverWordContribution &contrib : run.contributions)
        acc |= loadContribWord(context->stateValue, contrib, delta, count);
      resV = acc & mask;
      resU = 0;
      return;
    }
    uint64_t notLow = ~uint64_t{0};
    uint64_t high = 0;
    for (const DriverWordContribution &contrib : run.contributions) {
      uint64_t v =
          loadContribWord(context->stateValue, contrib, delta, count);
      uint64_t u =
          loadContribWord(context->stateUnknown, contrib, delta, count);
      notLow &= v;
      high |= (v ^ u);
    }
    if (run.resolution == 5) {
      resV = (notLow & high) & mask;
      resU = (~notLow & high) & mask;
    } else if (run.resolution == 6) {
      resV = notLow & mask;
      resU = (~notLow & high) & mask;
    } else {
      resV = notLow & mask;
      resU = (notLow ^ high) & mask;
    }
    return;
  }
  case BytecodeWordRunForm::WiredAnd: {
    if (twoState) {
      uint64_t acc = ~uint64_t{0};
      for (const DriverWordContribution &contrib : run.contributions)
        acc &= loadContribWord(context->stateValue, contrib, delta, count);
      resV = acc & mask;
      resU = 0;
      return;
    }
    uint64_t notK0 = ~uint64_t{0};
    uint64_t notP0 = ~uint64_t{0};
    uint64_t anyP1 = 0;
    for (const DriverWordContribution &contrib : run.contributions) {
      uint64_t v =
          loadContribWord(context->stateValue, contrib, delta, count);
      uint64_t u =
          loadContribWord(context->stateUnknown, contrib, delta, count);
      notK0 &= (v | u);
      notP0 &= v;
      anyP1 |= (v ^ u);
    }
    resV = notP0 & mask;
    resU = (notK0 & ~(notP0 & anyP1)) & mask;
    return;
  }
  case BytecodeWordRunForm::WiredOr: {
    if (twoState) {
      uint64_t acc = 0;
      for (const DriverWordContribution &contrib : run.contributions)
        acc |= loadContribWord(context->stateValue, contrib, delta, count);
      resV = acc & mask;
      resU = 0;
      return;
    }
    uint64_t anyK1 = 0;
    uint64_t anyP1 = 0;
    uint64_t notP0 = ~uint64_t{0};
    for (const DriverWordContribution &contrib : run.contributions) {
      uint64_t v =
          loadContribWord(context->stateValue, contrib, delta, count);
      uint64_t u =
          loadContribWord(context->stateUnknown, contrib, delta, count);
      anyK1 |= (v & ~u);
      anyP1 |= (v ^ u);
      notP0 &= v;
    }
    resV = (anyK1 | (notP0 & ~anyP1)) & mask;
    resU = (~anyK1 & (anyP1 | notP0)) & mask;
    return;
  }
  case BytecodeWordRunForm::MultiStrength: {
    uint64_t notP0[8], notK0[8], p1[8], k1[8];
    for (unsigned lvl = 1; lvl <= 7; ++lvl) {
      if ((run.activeLevels & (1u << (lvl - 1))) == 0)
        continue;
      notP0[lvl] = ~uint64_t{0};
      notK0[lvl] = ~uint64_t{0};
      p1[lvl] = 0;
      k1[lvl] = 0;
    }
    if (run.resolution == 5) {
      notP0[5] = 0;
      notK0[5] = 0;
    } else if (run.resolution == 6) {
      p1[5] = ~uint64_t{0};
      k1[5] = ~uint64_t{0};
    } else if (run.resolution == 7) {
      notP0[7] = 0;
      notK0[7] = 0;
    } else if (run.resolution == 8) {
      p1[7] = ~uint64_t{0};
      k1[7] = ~uint64_t{0};
    }
    if (twoState) {
      for (const DriverWordContribution &contrib : run.contributions) {
        uint64_t v =
            loadContribWord(context->stateValue, contrib, delta, count);
        if (contrib.strength0 != 0)
          notP0[contrib.strength0] &= v;
        if (contrib.strength1 != 0)
          p1[contrib.strength1] |= v;
      }
      for (unsigned lvl = 1; lvl <= 7; ++lvl) {
        if ((run.activeLevels & (1u << (lvl - 1))) == 0)
          continue;
        notK0[lvl] = notP0[lvl];
        k1[lvl] = p1[lvl];
      }
    } else {
      for (const DriverWordContribution &contrib : run.contributions) {
        uint64_t v =
            loadContribWord(context->stateValue, contrib, delta, count);
        uint64_t u =
            loadContribWord(context->stateUnknown, contrib, delta, count);
        if (contrib.strength0 != 0) {
          notP0[contrib.strength0] &= v;
          notK0[contrib.strength0] &= (v | u);
        }
        if (contrib.strength1 != 0) {
          p1[contrib.strength1] |= (v ^ u);
          k1[contrib.strength1] |= (v & ~u);
        }
      }
    }
    uint64_t hasNeg = 0;
    uint64_t hasPos = 0;
    uint64_t seenK0 = 0;
    uint64_t seenK1 = 0;
    const bool isWAnd = run.resolution == 3;
    const bool isWOr =
        run.resolution == 4 ||
        (twoState && run.resolution != 3 && run.resolution != 7);
    for (unsigned lvl = 7; lvl >= 1; --lvl) {
      if ((run.activeLevels & (1u << (lvl - 1))) == 0)
        continue;
      uint64_t lvP0 = ~notP0[lvl];
      uint64_t lvK0 = ~notK0[lvl];
      uint64_t blockNeg = isWOr ? (seenK1 | k1[lvl]) : seenK1;
      uint64_t blockPos = isWAnd ? (seenK0 | lvK0) : seenK0;
      hasNeg |= lvP0 & ~blockNeg;
      hasPos |= p1[lvl] & ~blockPos;
      seenK0 |= lvK0;
      seenK1 |= k1[lvl];
    }
    if (twoState) {
      resV = (hasPos & ~hasNeg) & mask;
      resU = 0;
      return;
    }
    uint64_t anyKnown = seenK0 | seenK1;
    resV = (~hasNeg & (anyKnown | ~hasPos)) & mask;
    resU = ~(anyKnown & (hasNeg ^ hasPos)) & mask;
    return;
  }
  }
}

struct WordMemberWrite {
  uint64_t destStart;
  unsigned count;
  uint64_t netBegin;
  uint64_t netWidth;
  uint64_t oldV;
  uint64_t oldU;
  uint64_t pubV;
  uint64_t pubU;
  uint64_t diffMask;
};

enum class CanonicalChunkKind : uint8_t { Uniform, Split, Invalid };

static CanonicalChunkKind resolveUniformCanonicalChunk(
    const talos_rt_context *context, const WordMemberWrite &w,
    uint64_t &signalHandle, uint64_t &observerHandle, uint64_t &observerWidth) {
  signalHandle =
      talos_rt_canonical_state_handle_unlocked(context, w.destStart, w.count);
  if (signalHandle == UINT64_MAX)
    return w.count == 1 ? CanonicalChunkKind::Invalid
                        : CanonicalChunkKind::Split;
  uint32_t staticID = 0;
  int64_t staticOffset = 0;
  const uint64_t wEnd = w.destStart + w.count;
  if (decodeStaticHandle(signalHandle, staticID, staticOffset)) {
    if (w.count > 1 &&
        staticOffset > INT32_MAX - static_cast<int64_t>(w.count - 1))
      return CanonicalChunkKind::Split;
    auto state = context->nativeStaticStates.find(staticID);
    if (state == context->nativeStaticStates.end())
      return CanonicalChunkKind::Invalid;
    if (w.count > 1) {
      if (!context->nativeStaticStateRangesValid)
        return CanonicalChunkKind::Split;
      const auto &ranges = context->nativeStaticStateRanges;
      auto upper = std::upper_bound(
          ranges.begin(), ranges.end(), wEnd - 1,
          [](uint64_t bit, const NativeStaticStateRange &range) {
            return bit < range.bitOffset;
          });
      size_t idx = static_cast<size_t>(upper - ranges.begin());
      while (idx != 0) {
        const NativeStaticStateRange &range = ranges[--idx];
        if (range.bitEnd > w.destStart && range.id < staticID)
          return CanonicalChunkKind::Split;
        if (idx == 0 || ranges[idx - 1].prefixEnd <= w.destStart)
          break;
      }
    }
    observerHandle = encodeStaticHandle(staticID, 0);
    observerWidth = state->second.bitWidth;
    return CanonicalChunkKind::Uniform;
  }
  if (w.count > 1 &&
      wEnd - 1 >= TALOS_RT_STABLE_HANDLE_DYNAMIC_EVENT_TAG)
    return CanonicalChunkKind::Split;
  if (w.count > 1 && !context->nativeStaticStates.empty()) {
    if (!context->nativeStaticStateRangesValid)
      return CanonicalChunkKind::Split;
    const auto &ranges = context->nativeStaticStateRanges;
    auto upper = std::upper_bound(
        ranges.begin(), ranges.end(), wEnd - 1,
        [](uint64_t bit, const NativeStaticStateRange &range) {
          return bit < range.bitOffset;
        });
    size_t idx = static_cast<size_t>(upper - ranges.begin());
    while (idx != 0) {
      const NativeStaticStateRange &range = ranges[--idx];
      if (range.bitEnd > w.destStart)
        return CanonicalChunkKind::Split;
      if (idx == 0 || ranges[idx - 1].prefixEnd <= w.destStart)
        break;
    }
  }
  observerHandle = w.netBegin;
  observerWidth = w.netWidth;
  return CanonicalChunkKind::Uniform;
}

static bool routeWordWritesPerBit(talos_rt_context *context,
                                  const WordMemberWrite *writes, size_t count) {
  struct RoutedBit {
    uint64_t observerHandle;
    uint64_t observerWidth;
    uint64_t signalHandle;
    bool oldV, oldU, pubV, pubU, different;
  };
  std::vector<RoutedBit> routed;
  for (size_t i = 0; i != count; ++i) {
    const WordMemberWrite &w = writes[i];
    for (unsigned b = 0; b != w.count; ++b) {
      uint64_t dest = w.destStart + b;
      bool oldV = ((w.oldV >> b) & 1) != 0;
      bool oldU = ((w.oldU >> b) & 1) != 0;
      bool pubV = ((w.pubV >> b) & 1) != 0;
      bool pubU = ((w.pubU >> b) & 1) != 0;
      bool different = oldV != pubV || oldU != pubU;
      if (!different && !context->saif &&
          context->signalValueSnapshots.empty() && dest <= INT32_MAX)
        continue;
      uint64_t signalHandle =
          talos_rt_canonical_state_handle_unlocked(context, dest, 1);
      if (signalHandle == UINT64_MAX)
        return false;
      uint64_t observerHandle = w.netBegin;
      uint64_t observerWidth = w.netWidth;
      uint32_t staticID = 0;
      int64_t staticOffset = 0;
      if (decodeStaticHandle(signalHandle, staticID, staticOffset)) {
        auto state = context->nativeStaticStates.find(staticID);
        if (state == context->nativeStaticStates.end())
          return false;
        observerHandle = encodeStaticHandle(staticID, 0);
        observerWidth = state->second.bitWidth;
      }
      talos_rt_invalidate_signal_snapshots_unlocked(context, signalHandle, 1);
      routed.push_back({observerHandle, observerWidth, signalHandle, oldV, oldU,
                        pubV, pubU, different});
    }
  }
  auto before = [](const RoutedBit &lhs, const RoutedBit &rhs) {
    return std::tie(lhs.observerHandle, lhs.observerWidth) <
           std::tie(rhs.observerHandle, rhs.observerWidth);
  };
  if (!std::is_sorted(routed.begin(), routed.end(), before))
    std::stable_sort(routed.begin(), routed.end(), before);
  for (size_t gBegin = 0; gBegin != routed.size();) {
    size_t gEnd = gBegin + 1;
    while (gEnd != routed.size() &&
           routed[gEnd].observerHandle == routed[gBegin].observerHandle &&
           routed[gEnd].observerWidth == routed[gBegin].observerWidth)
      ++gEnd;
    bool groupChanged = false;
    for (size_t i = gBegin; i != gEnd; ++i)
      groupChanged |= routed[i].different;
    if (!groupChanged) {
      gBegin = gEnd;
      continue;
    }
    for (size_t i = gBegin; i != gEnd; ++i) {
      const RoutedBit &r = routed[i];
      if (!appendSignalEvent(context, r.signalHandle, r.oldV, r.oldU, r.pubV,
                             r.pubU, false))
        return false;
    }
    if (!talos_rt_notify_observer_signal_unlocked(
            context, routed[gBegin].observerHandle,
            routed[gBegin].observerWidth))
      return false;
    gBegin = gEnd;
  }
  return context->schedulerStatus == TALOS_RT_OK;
}

static bool resolveDriverWordPlan(talos_rt_context *context,
                                  const NetAliasRange &driver,
                                  const DriverWordPlan &plan, uint64_t begin,
                                  uint64_t end, bool &changed) {
  const uint64_t relBegin = begin - driver.valueOffset;
  const uint64_t relEnd = end - driver.valueOffset;
  constexpr size_t kInlineWrites = 8;
  WordMemberWrite inlineWrites[kInlineWrites];
  std::vector<WordMemberWrite> heapWrites;
  size_t writeCount = 0;
  auto pushWrite = [&](const WordMemberWrite &w) {
    if (heapWrites.empty() && writeCount < kInlineWrites) {
      inlineWrites[writeCount++] = w;
      return;
    }
    if (heapWrites.empty()) {
      heapWrites.reserve(kInlineWrites * 2);
      heapWrites.insert(heapWrites.end(), inlineWrites,
                        inlineWrites + writeCount);
    }
    heapWrites.push_back(w);
    ++writeCount;
  };

  auto runIt = std::upper_bound(
      plan.runs.begin(), plan.runs.end(), relBegin,
      [](uint64_t bit, const DriverWordRun &run) {
        return bit < run.driverOffset + run.width;
      });
  bool anyChanged = false;
  uint64_t maxDest = 0;
  uint64_t totalBits = 0;
  const bool twoStateCtx = context->twoState();
  for (; runIt != plan.runs.end() && runIt->driverOffset < relEnd; ++runIt) {
    const DriverWordRun &run = *runIt;
    uint64_t lo = std::max(relBegin, run.driverOffset);
    uint64_t hi = std::min(relEnd, run.driverOffset + run.width);
    for (uint64_t pos = lo; pos < hi;) {
      unsigned count = static_cast<unsigned>(std::min<uint64_t>(64, hi - pos));
      uint64_t delta = pos - run.driverOffset;
      uint64_t resV = 0, resU = 0;
      resolveWordChunk(context, run, delta, count, resV, resU);
      const uint64_t mask = packedWidthMask(count);
      for (const DriverWordMember &member : run.members) {
        const bool publishFourState = member.fourState && !twoStateCtx;
        uint64_t pubV = publishFourState ? resV : (resV & ~resU);
        uint64_t pubU = publishFourState ? resU : 0;
        uint64_t destStart =
            member.step > 0 ? member.baseOffset + delta
                            : member.baseOffset - delta - (count - 1);
        if (member.step < 0) {
          pubV = reverseWordBits(pubV, count);
          pubU = reverseWordBits(pubU, count);
        }
        uint64_t oldV = loadPackedBits(context->stateValue, destStart, count);
        uint64_t oldU =
            twoStateCtx ? 0
                        : loadPackedBits(context->stateUnknown, destStart, count);
        uint64_t diffMask = ((oldV ^ pubV) | (oldU ^ pubU)) & mask;
        anyChanged |= diffMask != 0;
        maxDest = std::max(maxDest, destStart + count - 1);
        totalBits += count;
        pushWrite({destStart, count, member.netBegin, member.netWidth, oldV,
                   oldU, pubV, pubU, diffMask});
      }
      pos += count;
    }
  }
  if (writeCount == 0)
    return true;
  WordMemberWrite *writes =
      heapWrites.empty() ? inlineWrites : heapWrites.data();

  auto *feature = context->exactEvents.get();
  std::optional<SnapshotCollection> collection;
  if ((feature && !feature->collectingSnapshotNotifications) ||
      (context->vpiState && totalBits > 1)) {
    collection.emplace(context, !feature || anyChanged);
    if (context->schedulerStatus != TALOS_RT_OK)
      return false;
  }

  if (writeCount > 1)
    std::sort(writes, writes + writeCount,
              [](const WordMemberWrite &lhs, const WordMemberWrite &rhs) {
                return lhs.destStart < rhs.destStart;
              });

  uint64_t packEnd = 0;
  const bool hasMirror = context->nativeStateValue ||
                         context->nativeStateUnknown ||
                         context->nativeStateBitCount != 0;
  if (!context->nativeSchedulePlan && !context->nativeUnknownSummary) {
    if (context->nativeStateValue &&
        (context->nativeStateUnknown || twoStateCtx))
      packEnd = context->nativeStateBitCount;
    else if (!hasMirror)
      packEnd = UINT64_MAX;
  }
  for (size_t i = 0; i != writeCount; ++i) {
    const WordMemberWrite &w = writes[i];
    if (w.destStart + w.count <= packEnd) {
      if (w.diffMask != 0) {
        storePackedBits(context->stateValue, w.destStart, w.count, w.pubV);
        if (!twoStateCtx)
          storePackedBits(context->stateUnknown, w.destStart, w.count, w.pubU);
      }
      if (hasMirror) {
        talos_rt_sync_native_state_range_unlocked(context, w.destStart,
                                                  w.count);
        if (!storeNativeScheduleStateUnlocked(context, w.destStart, w.count,
                                              w.pubV, w.pubU, w.oldU))
          return false;
      }
    } else {
      for (unsigned b = 0; b != w.count; ++b) {
        uint64_t dest = w.destStart + b;
        uint64_t vBit = (w.pubV >> b) & 1;
        uint64_t uBit = (w.pubU >> b) & 1;
        uint64_t oldUBit = (w.oldU >> b) & 1;
        storePackedBits(context->stateValue, dest, 1, vBit);
        if (!twoStateCtx)
          storePackedBits(context->stateUnknown, dest, 1, uBit);
        talos_rt_sync_native_state_range_unlocked(context, dest, 1);
        if (!storeNativeScheduleStateUnlocked(context, dest, 1, vBit, uBit,
                                              oldUBit))
          return false;
      }
    }
  }
  changed |= anyChanged;
  if (!anyChanged && context->signalValueSnapshots.empty() &&
      maxDest <= INT32_MAX) {
    if (context->schedulerStatus != TALOS_RT_OK)
      return false;
    return !collection || collection->capture();
  }

  struct RoutedWord {
    uint64_t observerHandle;
    uint64_t observerWidth;
    uint64_t signalHandle;
    size_t writeIndex;
  };
  RoutedWord inlineRouted[kInlineWrites];
  std::vector<RoutedWord> heapRouted;
  size_t routedCount = 0;
  auto pushRouted = [&](const RoutedWord &r) {
    if (heapRouted.empty() && routedCount < kInlineWrites) {
      inlineRouted[routedCount++] = r;
      return;
    }
    if (heapRouted.empty()) {
      heapRouted.reserve(kInlineWrites * 2);
      heapRouted.insert(heapRouted.end(), inlineRouted,
                        inlineRouted + routedCount);
    }
    heapRouted.push_back(r);
    ++routedCount;
  };

  bool needPerBitFallback = false;
  for (size_t i = 0; i != writeCount; ++i) {
    const WordMemberWrite &w = writes[i];
    if (w.diffMask == 0 && context->signalValueSnapshots.empty() &&
        w.destStart + w.count - 1 <= INT32_MAX)
      continue;
    uint64_t signalHandle = 0, observerHandle = 0, observerWidth = 0;
    CanonicalChunkKind kind = resolveUniformCanonicalChunk(
        context, w, signalHandle, observerHandle, observerWidth);
    if (kind == CanonicalChunkKind::Invalid)
      return false;
    if (kind == CanonicalChunkKind::Split) {
      needPerBitFallback = true;
      break;
    }
    pushRouted({observerHandle, observerWidth, signalHandle, i});
  }

  if (needPerBitFallback) {
    if (!routeWordWritesPerBit(context, writes, writeCount))
      return false;
    return !collection || collection->capture();
  }

  RoutedWord *routed =
      heapRouted.empty() ? inlineRouted : heapRouted.data();
  auto before = [](const RoutedWord &lhs, const RoutedWord &rhs) {
    return std::tie(lhs.observerHandle, lhs.observerWidth) <
           std::tie(rhs.observerHandle, rhs.observerWidth);
  };
  if (routedCount > 1 && !std::is_sorted(routed, routed + routedCount, before))
    std::stable_sort(routed, routed + routedCount, before);

  for (size_t gBegin = 0; gBegin != routedCount;) {
    size_t gEnd = gBegin + 1;
    while (gEnd != routedCount &&
           routed[gEnd].observerHandle == routed[gBegin].observerHandle &&
           routed[gEnd].observerWidth == routed[gBegin].observerWidth)
      ++gEnd;
    bool groupChanged = false;
    for (size_t i = gBegin; i != gEnd; ++i) {
      const WordMemberWrite &w = writes[routed[i].writeIndex];
      if (!context->signalValueSnapshots.empty())
        talos_rt_invalidate_signal_snapshots_unlocked(
            context, routed[i].signalHandle, w.count);
      groupChanged |= w.diffMask != 0;
    }
    if (!groupChanged) {
      gBegin = gEnd;
      continue;
    }
    for (size_t i = gBegin; i != gEnd; ++i) {
      const WordMemberWrite &w = writes[routed[i].writeIndex];
      if (w.diffMask == 0)
        continue;
      const uint64_t mask = packedWidthMask(w.count);
      const uint64_t oldZero = (~w.oldU & ~w.oldV) & mask;
      const uint64_t oldOne = (~w.oldU & w.oldV) & mask;
      const uint64_t newZero = (~w.pubU & ~w.pubV) & mask;
      const uint64_t newOne = (~w.pubU & w.pubV) & mask;
      const uint64_t changedWord = w.diffMask;
      const uint64_t posedgeWord =
          changedWord & ((oldZero & ~newZero) | (w.oldU & newOne));
      const uint64_t negedgeWord =
          changedWord & ((oldOne & ~newOne) | (w.oldU & newZero));
      const uint64_t bitsChangedWord = (oldOne ^ newOne) & mask;
      uint8_t changedBuf[8], posedgeBuf[8], negedgeBuf[8], bitsChangedBuf[8];
      uint8_t oldVBuf[8], oldUBuf[8], newVBuf[8], newUBuf[8];
      wordToPackedBytes(changedWord, w.count, changedBuf);
      wordToPackedBytes(posedgeWord, w.count, posedgeBuf);
      wordToPackedBytes(negedgeWord, w.count, negedgeBuf);
      wordToPackedBytes(bitsChangedWord, w.count, bitsChangedBuf);
      wordToPackedBytes(w.oldV, w.count, oldVBuf);
      wordToPackedBytes(w.oldU, w.count, oldUBuf);
      wordToPackedBytes(w.pubV, w.count, newVBuf);
      wordToPackedBytes(w.pubU, w.count, newUBuf);
      uint64_t sequence = 0;
      if (!talos_rt_publish_signal_transition_batch_unlocked(
              context, routed[i].signalHandle, w.count, changedBuf, posedgeBuf,
              negedgeBuf, 0, &sequence, oldVBuf, oldUBuf, newVBuf, newUBuf,
              bitsChangedBuf))
        return false;
      if (talos_rt_keeps_signal_snapshots(context)) {
        uint64_t bits = changedWord;
        while (bits != 0) {
          unsigned bitIdx = static_cast<unsigned>(__builtin_ctzll(bits));
          bits &= bits - 1;
          uint64_t bitHandle = nativeHandleOffset(routed[i].signalHandle,
                                                  static_cast<int64_t>(bitIdx));
          if (bitHandle != UINT64_MAX)
            context->signalValueSnapshots[bitHandle] = {
                sequence, ((w.pubV >> bitIdx) & 1) != 0,
                ((w.pubU >> bitIdx) & 1) != 0};
        }
      }
    }
    if (!talos_rt_notify_observer_signal_unlocked(
            context, routed[gBegin].observerHandle,
            routed[gBegin].observerWidth))
      return false;
    gBegin = gEnd;
  }
  if (context->schedulerStatus != TALOS_RT_OK)
    return false;
  return !collection || collection->capture();
}

bool resolveDrivenNets(const Image &image, talos_rt_context *context,
                       int64_t changedBegin, int64_t changedEnd, bool &changed,
                       bool useNativeState) {
  if (!context || changedBegin < 0 || changedEnd < changedBegin)
    return false;
  DriverRange range{uint64_t(changedBegin), uint64_t(changedEnd)};
  return resolveDrivenNets(image, context, &range, 1, changed, useNativeState);
}

bool resolveDrivenNets(const Image &image, talos_rt_context *context,
                       const DriverRange *ranges, size_t count, bool &changed,
                       bool useNativeState) {
  context->lastDeferredDriverBegin = UINT64_MAX;
  NetAliasCache *cache = getNetAliasCache(image, context);
  if (count == 1 && !useNativeState && ranges[0].begin < ranges[0].end &&
      !context->saif && context->forceMask.empty() &&
      context->assignMask.empty() && context->netDepositHolds.empty() &&
      // Module path delays filter the value of each driver (30.4.1, 30.6).
      !(context->proceduralSpecifyPaths &&
        !context->proceduralSpecifyPaths->netSites.empty())) {
    uint64_t begin = ranges[0].begin;
    uint64_t end = ranges[0].end;
    auto driver = firstOverlappingRange(cache->drivers, begin);
    if (driver != cache->drivers.end() && begin >= driver->valueOffset &&
        end <= driver->valueOffset + driver->width) {
      if (driver->wordPlanState == WordPlanState::Unchecked) {
        driver->wordPlan = buildDriverWordPlan(*cache, *driver);
        driver->wordPlanState =
            driver->wordPlan ? WordPlanState::Ready : WordPlanState::Fallback;
      }
      if (driver->wordPlanState == WordPlanState::Ready)
        return resolveDriverWordPlan(context, *driver, *driver->wordPlan, begin,
                                     end, changed);
    }
  }
  std::vector<uint64_t> affectedRoots;
  std::unordered_set<uint64_t> seenRoots;
  auto affect = [&](uint64_t root) {
    if (seenRoots.empty() && affectedRoots.size() < 16) {
      if (std::find(affectedRoots.begin(), affectedRoots.end(), root) ==
          affectedRoots.end())
        affectedRoots.push_back(root);
      return;
    }
    if (seenRoots.empty())
      seenRoots.insert(affectedRoots.begin(), affectedRoots.end());
    if (seenRoots.insert(root).second)
      affectedRoots.push_back(root);
  };
  // IEEE 1800-2023 38.34: a put holds while every driver of the written bits
  // keeps the value it had at the put; once one changes, each bit that the put
  // wrote is resolved again, or with a module path the bit alone. A driver
  // re-evaluated to the same value changes nothing. Each put's group is decided
  // once per call.
  std::unordered_map<uint64_t, bool> heldGroups;
  bool keptDeposit = false;
  // Under a put, a changed driver behind a module path starts the delay now and
  // ends the put when the path publishes. Switch networks update routes and
  // delay queues together in settlePathNetwork, not here.
  if (!context->netDepositHolds.empty() && context->proceduralSpecifyPaths &&
      !context->proceduralSpecifyPaths->netRoots.empty()) {
    std::vector<uint64_t> pathRoots;
    for (size_t i = 0; i < count; ++i)
      visitOverlappingNetRanges(
          cache->drivers, ranges[i].begin, ranges[i].end,
          [&](const NetAliasRange &driver, uint64_t begin, uint64_t end) {
            for (uint64_t at = begin; at < end; ++at) {
              uint64_t root = cache->rootByBit.at(driver.targetOffset + at -
                                                  driver.valueOffset);
              if (context->netDepositWatchers.count(root) &&
                  (!context->proceduralSpecifyPaths->hasSwitchNetworks ||
                   !isPathSwitchRoot(*cache, root)))
                pathRoots.push_back(root);
            }
          });
    std::sort(pathRoots.begin(), pathRoots.end());
    pathRoots.erase(std::unique(pathRoots.begin(), pathRoots.end()),
                    pathRoots.end());
    if (!pathRoots.empty() &&
        !updateNetPaths(context, *cache, pathRoots, useNativeState,
                        /*initializing=*/false, nullptr))
      return false;
  }
  auto keepsDeposit = [&](uint64_t root) {
    auto watch = context->netDepositWatchers.find(root);
    if (watch == context->netDepositWatchers.end())
      return false;
    for (uint64_t group : watch->second) {
      auto [decision, fresh] = heldGroups.try_emplace(group, true);
      if (fresh &&
          !netDepositDriversUnchanged(*cache, context, group, useNativeState)) {
        decision->second = false;
        for (uint64_t held : context->netDepositGroups.at(group).heldRoots)
          affect(held);
      }
    }
    auto hold = context->netDepositHolds.find(root);
    return hold != context->netDepositHolds.end() &&
           heldGroups.at(hold->second);
  };
  // Collect every changed contribution before resolving any net.
  for (size_t i = 0; i < count; ++i) {
    auto [changedBegin, changedEnd] = ranges[i];
    // A net force release names resolved-net state rather than a driver slot.
    // Seed the same component roots from an overlapping net range so release
    // can republish from all current drivers even when no driver just changed.
    visitOverlappingNetRanges(
        cache->nets, changedBegin, changedEnd,
        [&](const NetAliasRange &, uint64_t overlapBegin, uint64_t overlapEnd) {
          for (uint64_t netBit = overlapBegin; netBit < overlapEnd; ++netBit)
            affect(cache->rootByBit.at(netBit));
        });
    visitOverlappingNetRanges(
        cache->drivers, changedBegin, changedEnd,
        [&](const NetAliasRange &driver, uint64_t overlapBegin,
            uint64_t overlapEnd) {
          for (uint64_t driverBit = overlapBegin; driverBit < overlapEnd;
               ++driverBit) {
            uint64_t root = cache->rootByBit.at(driver.targetOffset +
                                                driverBit - driver.valueOffset);
            if (!context->netDepositHolds.empty() && keepsDeposit(root)) {
              keptDeposit = true;
              continue;
            }
            affect(root);
          }
        });
  }
  if (affectedRoots.empty() && keptDeposit)
    return true;
  return resolveNetRoots(*cache, context, std::move(affectedRoots), changed,
                         useNativeState);
}

// IEEE 1800-2023 Table 6-2. A lone strong wire contribution resolves to
// itself, including X and Z, in every logical alias. No slot may overlap net
// storage: that would seed additional roots.
static DirectWire classifyDirectWire(const NetAliasCache &cache,
                                     const NetAliasRange &driver) {
  auto slot = firstOverlappingRange(cache.nets, driver.valueOffset);
  if (slot != cache.nets.end() &&
      slot->valueOffset < driver.valueOffset + driver.width)
    return DirectWire::General;
  const auto *net = cache.netContaining(driver.targetOffset);
  if (!net || !net->propagationDelays.empty())
    return DirectWire::General;
  for (uint64_t bit = 0; bit != driver.width; ++bit) {
    uint64_t root = cache.rootByBit.at(driver.targetOffset + bit);
    auto members = cache.members.at(root);
    auto drivers = cache.driverBits.at(root);
    if (drivers.size() != 1 || cache.passComponentByRoot.count(root) ||
        cache.delayedMosBySource.count(root) ||
        cache.delayedMosByDestination.count(root))
      return DirectWire::General;
    constexpr uint8_t strong = 6;
    constexpr uint8_t lastWireResolution = 1;
    if (cache.resolutionByRoot.at(root) > lastWireResolution ||
        drivers.front().strength0 != strong ||
        drivers.front().strength1 != strong)
      return DirectWire::General;
    for (uint64_t member : members) {
      const auto *alias = cache.netContaining(member);
      if (!alias || !alias->propagationDelays.empty())
        return DirectWire::General;
    }
  }
  return net->fourState ? DirectWire::FourState : DirectWire::TwoState;
}

bool resolveBytecodeDriverStore(const Image &image, talos_rt_context *context,
                                int64_t changedBegin, int64_t changedEnd,
                                bool &changed, bool driverStoreChanged) {
  uint64_t deferredBegin =
      std::exchange(context->lastDeferredDriverBegin, UINT64_MAX);
  uint64_t deferredEnd = context->lastDeferredDriverEnd;
  bool deferredChanged = context->lastDeferredDriverChanged;
  uint64_t deferredEpoch = context->lastDeferredDriverEpoch;
  auto resolve = [&] {
    return resolveDrivenNets(image, context, changedBegin, changedEnd, changed);
  };
  // Overrides, holds and activity may change between stores. Only the
  // topology of an entire driver range can be cached.
  if (changedBegin < 0 || changedBegin >= changedEnd || context->saif ||
      (context->proceduralSpecifyPaths &&
       !context->proceduralSpecifyPaths->netSites.empty()) ||
      !context->forceMask.empty() || !context->assignMask.empty() ||
      !context->netDepositHolds.empty())
    return resolve();
  NetAliasCache *cache = getNetAliasCache(image, context);
  if (!cache)
    return false;
  uint64_t begin = changedBegin, end = changedEnd;
  auto driver = firstOverlappingRange(cache->drivers, begin);
  if (driver == cache->drivers.end() || begin < driver->valueOffset ||
      end > driver->valueOffset + driver->width)
    return resolve();
  if (driver->directWire == DirectWire::Unchecked)
    driver->directWire = classifyDirectWire(*cache, *driver);
  if (driver->wordPlanState == WordPlanState::Unchecked) {
    driver->wordPlan = buildDriverWordPlan(*cache, *driver);
    driver->wordPlanState =
        driver->wordPlan ? WordPlanState::Ready : WordPlanState::Fallback;
  }
  if (driver->wordPlanState != WordPlanState::Ready)
    return resolve();

  const bool pureBytecodeNoMirrors =
      !context->nativeStateValue && !context->nativeStateUnknown &&
      context->nativeStateBitCount == 0 && !context->nativeSchedulePlan &&
      !context->nativeUnknownSummary && context->signalValueSnapshots.empty();
  if (!driverStoreChanged && driver->hasFullResolvedOnce &&
      pureBytecodeNoMirrors) {
    bool canSkip = false;
    if (!driver->isStrengthPairHighBank) {
      canSkip = true;
    } else if (driver->pairedLowOffset != UINT64_MAX) {
      uint64_t relBegin = begin - driver->valueOffset;
      uint64_t relEnd = end - driver->valueOffset;
      canSkip = deferredBegin == driver->pairedLowOffset + relBegin &&
                deferredEnd == driver->pairedLowOffset + relEnd &&
                !deferredChanged && deferredEpoch == context->schedulerEpoch;
    }
    if (canSkip)
      return context->schedulerStatus == TALOS_RT_OK;
  }

  if (!resolveDriverWordPlan(context, *driver, *driver->wordPlan, begin, end,
                             changed))
    return false;
  if (begin == driver->valueOffset &&
      end == driver->valueOffset + driver->width)
    driver->hasFullResolvedOnce = true;
  return true;
}

void refreshMirrorDriverSlots(const Image &image, talos_rt_context *context,
                              uint64_t begin, uint64_t end) {
  if (begin >= end)
    return;
  NetAliasCache *cache = getNetAliasCache(image, context);
  if (!cache || !cache->hasMirrorDrivers)
    return;
  // Driver records are sorted and disjoint (validateImage). IEEE 1800-2023
  // 6.6.1: a mirror is the lone strong contribution to bits nothing forces,
  // so the net bit is its contribution.
  const std::vector<NetAliasRange> &drivers = cache->drivers;
  auto driver = firstOverlappingRange(drivers, begin);
  for (; driver != drivers.end() && driver->valueOffset < end; ++driver) {
    if (!driver->mirrorsNet)
      continue;
    uint64_t from = std::max(begin, driver->valueOffset);
    uint64_t to = std::min(end, driver->valueOffset + driver->width);
    for (uint64_t slot = from; slot < to;) {
      uint64_t net = driver->targetOffset + (slot - driver->valueOffset);
      uint64_t count = std::min<uint64_t>(64, to - slot);
      // A source and slot can overlap in a validated image. Do not read
      // past the next bit whose source depends on a preceding write.
      if (slot > net)
        count = std::min(count, slot - net);
      for (auto *plane : {&context->stateValue, &context->stateUnknown})
        storePackedBits(*plane, slot, count,
                        loadPackedBits(*plane, net, count));
      slot += count;
    }
  }
}

bool resolveDrivenNets(const Image &image, talos_rt_context *context,
                       int64_t changedBegin, int64_t changedEnd,
                       bool &changed) {
  return resolveDrivenNets(image, context, changedBegin, changedEnd, changed,
                           false);
}

// Resolves the nets whose first value isn't that of the net alone: those with a
// driver that starts at X, and those that switches join to a tri0, tri1 or
// supply net, which drives them also where no driver changes in the whole
// simulation, or to a trireg, which holds the charge x (IEEE 1800-2023 6.6.4,
// 28.8).
static bool resolveInitialDriverNets(const Image &image,
                                     talos_rt_context *context,
                                     bool useNativeState, bool &changed) {
  NetAliasCache *cache = getNetAliasCache(image, context);
  if (!cache)
    return false;
  std::vector<uint64_t> roots;
  for (const auto &[root, component] : cache->passComponentByRoot) {
    if (cache->resolutionByRoot.at(root) >= 5)
      roots.push_back(root);
  }
  std::sort(roots.begin(), roots.end());
  std::unordered_set<uint64_t> seen(roots.begin(), roots.end());
  for (uint64_t index = 0; index != image.stateDescriptorCount; ++index) {
    CaptureRecord driver = captureAt(image, index);
    if (driver.function != kDriverStateDescriptor ||
        (driver.argument & TALOS_RT_DB_DRIVER_INITIAL_X) == 0)
      continue;
    for (uint64_t bit = 0; bit != driver.planeSize; ++bit) {
      auto found = cache->rootByBit.find(driver.unknownOffset + bit);
      if (found == cache->rootByBit.end())
        return false;
      if (seen.insert(found->second).second)
        roots.push_back(found->second);
    }
  }
  if (roots.empty())
    return true;
  return resolveNetRoots(*cache, context, std::move(roots), changed,
                         useNativeState);
}

} // namespace talos::designbytecode

using namespace talos::designbytecode;

bool holdInitialNetStrengths(talos_rt_context *context) {
  if (!context || !context->designBytecodeImageValidated)
    return true;
  NetAliasCache *cache =
      getNetAliasCache(context->designBytecodeImage, context);
  if (!cache)
    return false;
  if (cache->delayedRootsList.empty())
    return true;
  if (context->deliveredNetStrengths.size() < cache->delayedRootsList.size())
    context->deliveredNetStrengths.resize(cache->delayedRootsList.size(), 0);
  const bool useNativeState = context->nativeStateValue != nullptr;
  for (size_t id = 0; id != cache->delayedRootsList.size(); ++id) {
    uint64_t root = cache->delayedRootsList[id];
    if (cache->passComponentByRoot.count(root) ||
        context->deliveredNetStrengths[id] != 0 ||
        (!context->inertialNetPending.empty() &&
         context->inertialNetPending.count(root)))
      continue;
    uint16_t strengths;
    if (!computeResolvedStrengths(*cache, context, root, useNativeState,
                                  /*useSchedulePlan=*/false, /*query=*/false,
                                  strengths))
      return false;
    if (keepsValue(*cache, context, root, strengths))
      context->deliveredNetStrengths[id] =
          strengthsToHold(*cache, context, root, useNativeState, strengths);
  }
  return true;
}

void holdSwitchRoutes(talos_rt_context *context, uint64_t root,
                      SwitchRoutesRef routes) {
  NetAliasCache &cache = context->netAliases;
  NetPassComponent &pass =
      cache.passComponents.at(cache.passComponentByRoot.at(root));
  size_t index = std::lower_bound(pass.roots.begin(), pass.roots.end(), root) -
                 pass.roots.begin();
  pass.paths->held[index] = std::move(routes);
  pass.paths->dirtySeeds.push_back({static_cast<uint32_t>(index),
                                    PathSwitchNetwork::none,
                                    /*passThrough=*/true});
}

bool deliverNetPath(talos_rt_context *context, ScheduledNBA &event,
                    bool &changed) {
  auto &dest = context->proceduralSpecifyPaths->dests[event.bitOffset];
  std::vector<uint64_t> roots;
  roots.reserve(event.livePathBits);
  auto *cache = getNetAliasCache(context->designBytecodeImage, context);
  std::vector<PathSwitchNetwork *> seededNetworks;
  for (uint64_t bit = event.pathStart; bit < event.bitWidth; ++bit) {
    auto &pending = dest.transitions[bit];
    uint16_t drive = pending.first.strengths;
    uint8_t symbol;
    if (!pending.deliver(event.sequence, symbol))
      continue;
    auto &target = dest.net[bit];
    if (target.output) {
      deliverRoutes(*target.output, event.sequence);
      if (cache)
        if (auto comp = cache->passComponentByRoot.find(target.root);
            comp != cache->passComponentByRoot.end())
          if (auto &net = cache->passComponents.at(comp->second).paths) {
            net->dirtySeeds.push_back({target.output->target,
                                       target.output->node,
                                       /*passThrough=*/false});
            if (!net->explicitSeed) {
              net->explicitSeed = true;
              seededNetworks.push_back(net.get());
            }
          }
    }
    target.visible =
        drive ? drive : driverStrengths(false, !context->twoState(), 6, 6);
    roots.push_back(target.root);
  }
  struct ClearExplicitSeeds {
    std::vector<PathSwitchNetwork *> &nets;
    ~ClearExplicitSeeds() {
      for (PathSwitchNetwork *net : nets)
        net->explicitSeed = false;
    }
  } clearSeeds{seededNetworks};
  if (roots.empty())
    return true;
  SAIFExecutionScope activity(context, event.saifCause,
                              SAIFExecutionScope::CurrentCause);
  return cache &&
         resolveNetRoots(*cache, context, std::move(roots), changed, true);
}

bool cancelNetPathTarget(talos_rt_context *context, uint64_t start,
                         uint64_t width, std::optional<uint64_t> after) {
  auto *paths = context->proceduralSpecifyPaths.get();
  if (!paths || paths->netRoots.empty())
    return true;
  auto *cache = getNetAliasCache(context->designBytecodeImage, context);
  if (!cache)
    return false;
  for (uint64_t at = start; at != start + width; ++at) {
    auto root = cache->rootByBit.find(at);
    if (root == cache->rootByBit.end())
      return false;
    if (const NetPathRoot *node = findPathRoot(context, root->second))
      for (const auto &stage : node->stages) {
        auto &dest = paths->dests[stage.dest];
        auto &pending = dest.transitions[stage.bit];
        PathSwitchNetwork::Output *output = dest.net[stage.bit].output;
        while (!pending.empty() && (!after || pending.last().due > *after)) {
          auto event = pending.pop();
          cancelPathEvent(context, event);
          if (output)
            output->pending.erase(
                std::remove_if(
                    output->pending.begin(), output->pending.end(),
                    [&](const auto &entry) { return entry.first == event.id; }),
                output->pending.end());
        }
      }
  }
  return true;
}

static std::optional<uint64_t>
resolveSignalOffsetUnlocked(talos_rt_context *context, uint64_t handle,
                            uint32_t width = 1) {
  int64_t coordinate = 0;
  uint32_t staticID = 0;
  if (decodeNativeStatic(handle, staticID, coordinate)) {
    const NativeStaticState *state = findNativeStaticState(context, staticID);
    if (!state || coordinate < 0 ||
        static_cast<uint64_t>(coordinate) >= state->bitWidth ||
        width > state->bitWidth - static_cast<uint64_t>(coordinate))
      return std::nullopt;
    return state->bitOffset + static_cast<uint64_t>(coordinate);
  }
  if (decodeNativeGlobal(handle, coordinate) && coordinate >= 0)
    return static_cast<uint64_t>(coordinate);
  return std::nullopt;
}

extern "C" uint16_t talos_rt_v1_strength_resolve(uint16_t lhs, uint16_t rhs) {
  return combineStrengthRanges(lhs, rhs);
}

// Dispatch by caller at compile time. Only VPI needs a fully checked
// plan, selected while holding the lock that protects the strength read.
template <bool VPI>
static auto strengthSchedule(const talos_rt_context *context,
                             bool useNativeState) {
  if constexpr (VPI)
    return directStateReadPlanUnlocked(context);
  else
    return useNativeState;
}

template <bool VPI>
static talos_rt_status
designNetStrength(talos_rt_context *context, uint64_t netHandle,
                  uint16_t *outStrengths, bool useNativeState) noexcept {
  if (!context || !context->execution || !outStrengths)
    return TALOS_RT_INVALID_ARGUMENT;
  *outStrengths = 0;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);

    auto offset = resolveSignalOffsetUnlocked(context, netHandle);
    if (!offset)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t absolute = *offset;

    NetAliasCache *cache = getNetAliasCache(image, context);
    auto root = cache->rootByBit.find(absolute);
    if (root == cache->rootByBit.end())
      return TALOS_RT_INVALID_HANDLE;
    const auto schedule = strengthSchedule<VPI>(context, useNativeState);
    if (!computeResolvedStrengths(*cache, context, root->second, useNativeState,
                                  schedule,
                                  /*query=*/true, *outStrengths))
      return TALOS_RT_INVALID_HANDLE;
    // IEEE 1800-2023 28.15.2: a trireg in the charge storage state drives its
    // stored value at the declared small, medium or large strength, or at that
    // of a larger trireg to which it is connected (6.6.4.1).
    if (*outStrengths == strengthBit(0))
      if (auto charge = cache->chargeStrengthByBit.find(absolute);
          charge != cache->chargeStrengthByBit.end()) {
        DriverStateReader stateBit(context, useNativeState, schedule);
        uint16_t shared = strengthBit(0);
        if (cache->passComponentByRoot.count(root->second) &&
            !sharedCharge(*cache, context, root->second, shared,
                          /*query=*/true))
          return TALOS_RT_INVALID_HANDLE;
        *outStrengths = effectiveTriregStrength(
            *cache, context, root->second, shared, stateBit(false, absolute),
            stateBit(true, absolute));
      }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_design_net_strength(talos_rt_context *context,
                                             uint64_t netHandle,
                                             uint16_t *outStrengths,
                                             bool useNativeState) noexcept {
  return designNetStrength<false>(context, netHandle, outStrengths,
                                  useNativeState);
}

talos_rt_status talos_rt_vpi_net_strength(talos_rt_context *context,
                                          uint64_t netHandle,
                                          uint16_t *outStrengths) noexcept {
  return designNetStrength<true>(context, netHandle, outStrengths,
                                 /*useNativeState=*/false);
}

talos_rt_status talos_rt_overlay_mirror_driver_read(
    talos_rt_context *context, uint64_t stateOffset, uint64_t width,
    uint64_t *value, uint64_t *unknown) noexcept {
  if (!context || !context->execution || !value ||
      stateOffset > UINT64_MAX - width)
    return TALOS_RT_INVALID_ARGUMENT;
  if ((context->execution->flags & TALOS_RT_EXECUTION_HAS_BYTECODE) == 0)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    struct Range {
      uint64_t slot, net, width;
    };
    std::vector<Range> ranges;
    {
      talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
      Image image;
      if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
        return TALOS_RT_INVALID_BYTECODE;
      ContextTransaction transaction(context);
      std::lock_guard<TalosContextMutex> lock(context->mutex);
      NetAliasCache *cache = getNetAliasCache(image, context);
      if (!cache)
        return TALOS_RT_INVALID_BYTECODE;
      uint64_t end = stateOffset + width;
      for (const NetAliasRange &driver : cache->drivers) {
        if (!driver.mirrorsNet || driver.valueOffset >= end ||
            driver.valueOffset + driver.width <= stateOffset)
          continue;
        uint64_t from = std::max(stateOffset, driver.valueOffset);
        uint64_t to = std::min(end, driver.valueOffset + driver.width);
        ranges.push_back({from,
                          driver.targetOffset + (from - driver.valueOffset),
                          to - from});
      }
    }
    // IEEE 1800-2023 6.6.1: a mirror is the lone strong contribution to bits
    // nothing forces, so the net bits are its contribution.
    for (const Range &range : ranges)
      for (uint64_t done = 0; done < range.width; done += 64) {
        uint64_t count = std::min<uint64_t>(64, range.width - done);
        uint64_t netValue = 0, netUnknown = 0;
        talos_rt_status status = talos_rt_read_state_word(
            context, range.net + done, count, /*fourState=*/true, &netValue,
            &netUnknown);
        if (status != TALOS_RT_OK)
          return status;
        for (uint64_t bit = 0; bit != count; ++bit) {
          uint64_t at = range.slot + done + bit - stateOffset;
          uint64_t mask = uint64_t{1} << (at % 64);
          value[at / 64] = ((netValue >> bit) & 1) ? value[at / 64] | mask
                                                   : value[at / 64] & ~mask;
          if (unknown)
            unknown[at / 64] = ((netUnknown >> bit) & 1)
                                   ? unknown[at / 64] | mask
                                   : unknown[at / 64] & ~mask;
        }
      }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_design_net_drivers(
    talos_rt_context *context, uint64_t stateBit,
    std::vector<talos_rt_net_driver_bit> &drivers) noexcept {
  drivers.clear();
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    NetAliasCache *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_BYTECODE;
    auto root = cache->rootByBit.find(stateBit);
    if (root == cache->rootByBit.end())
      return TALOS_RT_INVALID_HANDLE;
    auto found = cache->driverBits.find(root->second);
    if (found != cache->driverBits.end())
      for (const NetDriverBit &driver : found->second)
        drivers.push_back(
            {driver.valueOffset,
             driver.mirrorsNet ? driver.netOffset : driver.valueOffset,
             driver.strength0, driver.strength1});
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_design_net_switches(
    talos_rt_context *context, uint64_t stateBit,
    std::vector<talos_rt_net_switch> &switches) noexcept {
  switches.clear();
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    NetAliasCache *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_BYTECODE;
    auto root = cache->rootByBit.find(stateBit);
    if (root == cache->rootByBit.end())
      return TALOS_RT_INVALID_HANDLE;
    auto add = [&](uint64_t source) {
      talos_rt_net_switch device;
      auto members = cache->members.find(source);
      if (members != cache->members.end())
        device.netBits.assign(members->second.begin(), members->second.end());
      auto drivers = cache->driverBits.find(source);
      if (drivers != cache->driverBits.end())
        for (const NetDriverBit &driver : drivers->second)
          device.driverBits.push_back(driver.valueOffset);
      switches.push_back(std::move(device));
    };
    if (auto found = cache->passNeighbors.find(root->second);
        found != cache->passNeighbors.end())
      for (const NetPassNeighbor &neighbor : found->second)
        if (!neighbor.directed || neighbor.receives)
          add(neighbor.root);
    if (auto found = cache->delayedMosByDestination.find(root->second);
        found != cache->delayedMosByDestination.end())
      for (uint64_t edge : found->second)
        add(cache->delayedMosEdges.at(edge).sourceRoot);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_design_switch_strengths(talos_rt_context *context,
                                                 uint64_t stateBit,
                                                 const uint8_t *value,
                                                 const uint8_t *unknown,
                                                 uint16_t &strengths) noexcept {
  strengths = strengthBit(0);
  if (!context || !context->execution || !value)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    NetAliasCache *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_BYTECODE;
    auto root = cache->rootByBit.find(stateBit);
    if (root == cache->rootByBit.end())
      return TALOS_RT_INVALID_HANDLE;
    auto readState = [&](bool unknownPlane, uint64_t offset) {
      const uint8_t *plane = unknownPlane ? unknown : value;
      return plane && (plane[offset / 8] >> (offset % 8) & 1) != 0;
    };
    auto combine = [&](uint16_t drive) {
      strengths = combineStrengthRanges(strengths, drive);
    };
    if (auto delayed = cache->delayedMosByDestination.find(root->second);
        delayed != cache->delayedMosByDestination.end())
      for (uint64_t edge : delayed->second)
        if (auto drive = context->delayedMosContributions.find(edge);
            drive != context->delayedMosContributions.end())
          combine(drive->second);
    auto found = cache->passComponentByRoot.find(root->second);
    if (found == cache->passComponentByRoot.end())
      return TALOS_RT_OK;
    const NetPassComponent &component = cache->passComponents.at(found->second);
    const std::vector<uint64_t> &roots = component.roots;
    auto target = std::lower_bound(roots.begin(), roots.end(), root->second);
    if (target == roots.end() || *target != root->second ||
        component.reachableSources.size() != roots.size())
      return TALOS_RT_INVALID_BYTECODE;
    for (const NetPassComponent::ReachableSource &source :
         component.reachableSources[target - roots.begin()]) {
      if (roots.at(source.index) == root->second)
        continue;
      if (!forEachSourceDrive(
              *cache, context, component, source.index,
              target - roots.begin(), readState,
              /*query=*/true, [&](uint16_t drive) {
                combine(propagateFromRemote(drive, source.definiteReduction,
                                            source.possibleReduction));
              }))
        return TALOS_RT_INVALID_BYTECODE;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

template <bool VPI>
static talos_rt_status
designDriverStrength(talos_rt_context *context, uint64_t lowOffset,
                     uint64_t highOffset, uint16_t *outStrengths,
                     bool useNativeState) noexcept {
  if (!context || !context->execution || !outStrengths)
    return TALOS_RT_INVALID_ARGUMENT;
  *outStrengths = 0;
  if ((context->execution->flags & TALOS_RT_EXECUTION_HAS_BYTECODE) == 0)
    return TALOS_RT_EOF;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);

    // Validated state descriptors contain net records followed by drivers in
    // nonoverlapping state order. Find the driver containing the selected bit.
    uint64_t first = 0, last = image.stateDescriptorCount;
    while (first < last) {
      uint64_t middle = first + (last - first) / 2;
      CaptureRecord candidate = captureAt(image, middle);
      if (candidate.function < kDriverStateDescriptor ||
          candidate.valueOffset <= lowOffset)
        first = middle + 1;
      else
        last = middle;
    }
    if (first == 0)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t lowIndex = first - 1;
    CaptureRecord low = captureAt(image, lowIndex);
    constexpr uint32_t highBank = uint32_t{1} << 11;
    if (low.function != kDriverStateDescriptor ||
        (low.argument & highBank) != 0 || lowOffset < low.valueOffset ||
        lowOffset - low.valueOffset >= low.planeSize)
      return TALOS_RT_INVALID_HANDLE;

    CaptureRecord high;
    bool paired =
        lowIndex + 1 < image.stateDescriptorCount &&
        ((high = captureAt(image, lowIndex + 1)).argument & highBank) != 0;
    if (paired != (highOffset != UINT64_MAX))
      return TALOS_RT_INVALID_HANDLE;
    if (paired &&
        (high.function != kDriverStateDescriptor ||
         highOffset != high.valueOffset + (lowOffset - low.valueOffset)))
      return TALOS_RT_INVALID_HANDLE;

    const auto schedule = strengthSchedule<VPI>(context, useNativeState);
    DriverStateReader stateBit(context, useNativeState, schedule);
    auto readStrengths = [&](const CaptureRecord &driver, uint64_t offset) {
      // Native drives leave a mirror driver's slot stale; its contribution is
      // the net bit it drives.
      if ((driver.argument & TALOS_RT_DB_DRIVER_MIRRORS_NET) != 0)
        offset = driver.unknownOffset + (offset - driver.valueOffset);
      return driverStrengths(stateBit(false, offset), stateBit(true, offset),
                             decodeDriverStrength(driver.argument, 3),
                             decodeDriverStrength(driver.argument, 7));
    };
    uint16_t strengths = readStrengths(low, lowOffset);
    if (paired)
      strengths =
          combineStrengthRanges(strengths, readStrengths(high, highOffset));
    *outStrengths = strengths;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_design_driver_strength(talos_rt_context *context,
                                                uint64_t lowOffset,
                                                uint64_t highOffset,
                                                uint16_t *outStrengths,
                                                bool useNativeState) noexcept {
  return designDriverStrength<false>(context, lowOffset, highOffset,
                                     outStrengths, useNativeState);
}

talos_rt_status talos_rt_vpi_driver_strength(talos_rt_context *context,
                                             uint64_t lowOffset,
                                             uint64_t highOffset,
                                             uint16_t *outStrengths) noexcept {
  return designDriverStrength<true>(context, lowOffset, highOffset,
                                    outStrengths, /*useNativeState=*/false);
}

talos_rt_status talos_rt_count_design_drivers(
    talos_rt_context *context, uint64_t netHandle, uint32_t *outForced,
    uint32_t *outTotal, uint32_t *outZero, uint32_t *outOne,
    uint32_t *outUnknown, bool useNativeState) noexcept {
  if (!context || !context->execution || !outForced || !outTotal || !outZero ||
      !outOne || !outUnknown)
    return TALOS_RT_INVALID_ARGUMENT;
  *outForced = *outTotal = *outZero = *outOne = *outUnknown = 0;
  // An invalid select names no net to force or drive (7.4.5, 11.5.1, D.2).
  if (netHandle == UINT64_MAX)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextTransaction transaction(context);
    std::lock_guard<TalosContextMutex> lock(context->mutex);

    auto offset = resolveSignalOffsetUnlocked(context, netHandle);
    if (!offset)
      return TALOS_RT_INVALID_HANDLE;
    uint64_t absolute = *offset;

    NetAliasCache *cache = getNetAliasCache(image, context);
    auto rootFound = cache->rootByBit.find(absolute);
    if (rootFound == cache->rootByBit.end())
      return TALOS_RT_INVALID_HANDLE;
    uint64_t root = rootFound->second;
    auto members = cache->members.find(root);
    if (members == cache->members.end())
      return TALOS_RT_INVALID_HANDLE;
    for (uint64_t member : members->second)
      if (member / 64 < context->forceMask.size() &&
          (context->forceMask[member / 64] & (uint64_t{1} << (member % 64))) !=
              0) {
        *outForced = 1;
        break;
      }

    auto contribution = [&](uint16_t strengths) {
      bool hasZ = (strengths & strengthBit(0)) != 0;
      constexpr uint16_t negative = (uint16_t{1} << 7) - 1;
      constexpr uint16_t positive = static_cast<uint16_t>(
          ((uint16_t{1} << strengthCount) - 1) & ~((uint16_t{1} << 8) - 1));
      bool hasZero = (strengths & negative) != 0;
      bool hasOne = (strengths & positive) != 0;
      if (hasZ && !hasZero && !hasOne)
        return;
      ++*outTotal;
      if (hasZero && !hasZ && !hasOne)
        ++*outZero;
      else if (hasOne && !hasZ && !hasZero)
        ++*outOne;
      else
        ++*outUnknown;
    };
    auto stateBit = [&](bool unknownPlane, uint64_t offset) {
      const uint8_t *native = unknownPlane ? context->nativeStateUnknown
                                           : context->nativeStateValue;
      if (useNativeState && native && offset < context->nativeStateBitCount)
        return (native[offset / 8] &
                static_cast<uint8_t>(1u << (offset % 8))) != 0;
      return bit(unknownPlane ? context->stateUnknown : context->stateValue,
                 offset);
    };
    auto strengthsFor = [&](uint64_t offset, uint8_t strength0,
                            uint8_t strength1) {
      bool value = stateBit(false, offset);
      bool unknown = stateBit(true, offset);
      if (!unknown)
        return strengthBit(value ? strength1 : -static_cast<int>(strength0));
      if (value)
        return strengthBit(0);
      uint16_t strengths = 0;
      for (int point = -static_cast<int>(strength0);
           point <= static_cast<int>(strength1); ++point)
        strengths |= strengthBit(point);
      return strengths;
    };
    auto containingPair =
        [&](uint64_t offset,
            bool highBank) -> const NetStrengthDriverPairRange * {
      auto pair = std::upper_bound(
          cache->strengthDriverPairs.begin(), cache->strengthDriverPairs.end(),
          offset,
          [&](uint64_t needle, const NetStrengthDriverPairRange &range) {
            return needle < (highBank ? range.highOffset : range.lowOffset);
          });
      if (pair == cache->strengthDriverPairs.begin())
        return static_cast<const NetStrengthDriverPairRange *>(nullptr);
      --pair;
      uint64_t start = highBank ? pair->highOffset : pair->lowOffset;
      if (offset < start || offset - start >= pair->width)
        return static_cast<const NetStrengthDriverPairRange *>(nullptr);
      return &*pair;
    };

    auto drivers = cache->driverBits.find(root);
    if (drivers != cache->driverBits.end()) {
      for (const NetDriverBit &driver : drivers->second) {
        if (containingPair(driver.valueOffset, true))
          continue;
        const NetStrengthDriverPairRange *pair =
            containingPair(driver.valueOffset, false);
        // IEEE 1800-2023 D.2: native drives leave a mirror driver's slot
        // stale; its contribution is the net bit it drives (never a strength
        // pair).
        uint16_t strengths = strengthsFor(
            driver.mirrorsNet ? driver.netOffset : driver.valueOffset,
            driver.strength0, driver.strength1);
        if (pair) {
          uint64_t highOffset =
              pair->highOffset + (driver.valueOffset - pair->lowOffset);
          strengths = combineStrengthRanges(
              strengths, strengthsFor(highOffset, pair->highStrength0,
                                      pair->highStrength1));
        }
        contribution(strengths);
      }
    }
    auto neighbors = cache->passNeighbors.find(root);
    if (neighbors != cache->passNeighbors.end())
      for (const NetPassNeighbor &neighbor : neighbors->second) {
        if (neighbor.directed && !neighbor.receives)
          continue;
        if (neighbor.controlled) {
          auto state = cache->controlledPassStates.find(neighbor.passSwitchId);
          if (state == cache->controlledPassStates.end())
            return TALOS_RT_INVALID_DESIGN;
          if (state->second == 0)
            continue;
        }
        auto neighborMembers = cache->members.find(neighbor.root);
        if (neighborMembers == cache->members.end() ||
            neighborMembers->second.empty())
          return TALOS_RT_INVALID_DESIGN;
        contribution(strengthsFor(neighborMembers->second.front(), 6, 6));
      }
    if (auto delayed = cache->delayedMosByDestination.find(root);
        delayed != cache->delayedMosByDestination.end())
      for (uint64_t edge : delayed->second) {
        auto strengths = context->delayedMosContributions.find(edge);
        if (strengths == context->delayedMosContributions.end())
          return TALOS_RT_INVALID_DESIGN;
        contribution(strengths->second);
      }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

extern "C" talos_rt_status
talos_rt_v1_net_count_drivers(talos_rt_context *context, uint64_t netHandle,
                              uint32_t *outForced, uint32_t *outTotal,
                              uint32_t *outZero, uint32_t *outOne,
                              uint32_t *outUnknown) {
  return talos_rt_count_design_drivers(context, netHandle, outForced, outTotal,
                                       outZero, outOne, outUnknown, true);
}

namespace talos::designbytecode {

talos_rt_status applyPassSwitchControl(talos_rt_context *context,
                                       uint32_t passSwitchId, uint8_t nextState,
                                       bool &changed) {
  if (!context || !context->designBytecodeImageValidated ||
      passSwitchId == UINT32_MAX || nextState > 2)
    return TALOS_RT_INVALID_ARGUMENT;
  NetAliasCache *cache =
      getNetAliasCache(context->designBytecodeImage, context);
  if (!cache)
    return TALOS_RT_INVALID_DESIGN;
  uint32_t encodedId = passSwitchId + 1;
  auto edges = cache->controlledPassEdges.find(encodedId);
  auto state = cache->controlledPassStates.find(encodedId);
  if (edges == cache->controlledPassEdges.end() ||
      state == cache->controlledPassStates.end())
    return TALOS_RT_INVALID_DESIGN;
  uint8_t previousState = state->second;
  if (previousState > 3)
    return TALOS_RT_INVALID_DESIGN;
  if (previousState == nextState)
    return TALOS_RT_OK;
  std::unordered_set<uint64_t> affectedComponents;
  for (const NetControlledPassEdge &edge : edges->second) {
    auto component = cache->passComponents.find(edge.component);
    if (component == cache->passComponents.end())
      return TALOS_RT_INVALID_DESIGN;
    NetPassComponent &pass = component->second;
    size_t count = pass.roots.size();
    if (edge.lhs >= count || edge.rhs >= count)
      return TALOS_RT_INVALID_DESIGN;
    size_t forward = static_cast<size_t>(edge.lhs) * count + edge.rhs;
    size_t reverse = static_cast<size_t>(edge.rhs) * count + edge.lhs;
    auto adjust = [&](std::vector<uint32_t> &counts, bool add) {
      if (add) {
        ++counts[forward];
        if (!edge.directed)
          ++counts[reverse];
      } else {
        --counts[forward];
        if (!edge.directed)
          --counts[reverse];
      }
    };
    auto &definite =
        edge.resistive ? pass.definiteResistive : pass.definiteNonresistive;
    auto &possible =
        edge.resistive ? pass.possibleResistive : pass.possibleNonresistive;
    if (previousState != 3 || nextState != 2) {
      uint8_t effectivePrevious = previousState == 3 ? 2 : previousState;
      if (effectivePrevious == 1)
        adjust(definite, false);
      if (effectivePrevious != 0)
        adjust(possible, false);
      if (nextState == 1)
        adjust(definite, true);
      if (nextState != 0)
        adjust(possible, true);
    }
    affectedComponents.insert(edge.component);
  }
  state->second = nextState;
  std::vector<uint64_t> roots;
  for (uint64_t componentId : affectedComponents) {
    NetPassComponent &component = cache->passComponents.at(componentId);
    if (!rebuildPassComponent(component))
      return TALOS_RT_INVALID_DESIGN;
    if (component.paths) {
      component.paths->joined.clear();
      component.paths->dirtyAll = true;
    }
    roots.insert(roots.end(), component.roots.begin(), component.roots.end());
  }
  if (!resolveNetRoots(*cache, context, std::move(roots), changed,
                       context->nativeStateValue != nullptr))
    return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                   : context->schedulerStatus;
  return TALOS_RT_OK;
}

talos_rt_status applyDelayedMosEvent(talos_rt_context *context,
                                     uint64_t edgeKey, uint16_t strengths,
                                     bool &changed) {
  if (!context || !context->designBytecodeImageValidated || strengths == 0 ||
      (strengths & ~uint16_t{0x7fff}) != 0)
    return TALOS_RT_INVALID_ARGUMENT;
  NetAliasCache *cache =
      getNetAliasCache(context->designBytecodeImage, context);
  if (!cache)
    return TALOS_RT_INVALID_DESIGN;
  auto edge = cache->delayedMosEdges.find(edgeKey);
  auto contribution = context->delayedMosContributions.find(edgeKey);
  if (edge == cache->delayedMosEdges.end() ||
      contribution == context->delayedMosContributions.end())
    return TALOS_RT_INVALID_DESIGN;
  if (contribution->second == strengths)
    return TALOS_RT_OK;
  contribution->second = strengths;
  if (!resolveNetRoots(*cache, context, {edge->second.destinationRoot}, changed,
                       context->nativeStateValue != nullptr))
    return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                   : context->schedulerStatus;
  return TALOS_RT_OK;
}

} // namespace talos::designbytecode

extern "C" talos_rt_status
talos_rt_v1_pass_switch_control(talos_rt_context *context,
                                uint32_t passSwitchId, uint32_t value,
                                uint32_t unknown) {
  if (!context || !context->execution || value > 1 || unknown > 1 ||
      passSwitchId == UINT32_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    talos::designbytecode::Image image;
    if (!talos::designbytecode::loadValidatedImage(entry, context, image,
                                                   /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    bool changed = false;
    talos_rt_status status = talos::designbytecode::applyPassSwitchControl(
        context, passSwitchId, unknown ? 2 : static_cast<uint8_t>(value),
        changed);
    if (status != TALOS_RT_OK)
      return status;
    if (changed && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

extern "C" talos_rt_status talos_rt_v1_pass_switch_control_delayed(
    talos_rt_context *context, uint32_t passSwitchId, uint32_t value,
    uint32_t unknown, uint64_t turnOnDelay, uint64_t turnOffDelay,
    uint64_t unknownDelay) {
  if (!context || !context->execution || value > 1 || unknown > 1 ||
      passSwitchId == UINT32_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    talos::designbytecode::Image image;
    if (!talos::designbytecode::loadValidatedImage(entry, context, image,
                                                   /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    NetAliasCache *cache =
        talos::designbytecode::getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_DESIGN;
    uint32_t encodedId = passSwitchId + 1;
    auto current = cache->controlledPassStates.find(encodedId);
    if (current == cache->controlledPassStates.end() ||
        cache->controlledPassEdges.find(encodedId) ==
            cache->controlledPassEdges.end())
      return TALOS_RT_INVALID_DESIGN;
    if (current->second == 3) {
      bool initialized = false;
      talos_rt_status status = talos::designbytecode::applyPassSwitchControl(
          context, passSwitchId, 2, initialized);
      if (status != TALOS_RT_OK)
        return status;
      if (initialized && ++context->schedulerEpoch == 0)
        context->schedulerEpoch = 1;
    }
    uint8_t nextState = unknown ? 2 : static_cast<uint8_t>(value);
    auto pending = context->delayedPassSwitchPending.find(passSwitchId);
    if (pending != context->delayedPassSwitchPending.end() &&
        pending->second.state == nextState)
      return TALOS_RT_OK;
    if (pending != context->delayedPassSwitchPending.end()) {
      auto scheduled = pending->second.event;
      if (scheduled == context->scheduledPassSwitchEvents.end() ||
          scheduled->second.passSwitchID != passSwitchId)
        return TALOS_RT_INVALID_DESIGN;
      context->scheduledPassSwitchEvents.erase(scheduled);
      context->delayedPassSwitchPending.erase(pending);
    }
    if (current->second == nextState)
      return TALOS_RT_OK;
    uint64_t delay = nextState == 1   ? turnOnDelay
                     : nextState == 0 ? turnOffDelay
                                      : unknownDelay;
    if (delay == 0) {
      bool changed = false;
      talos_rt_status status = talos::designbytecode::applyPassSwitchControl(
          context, passSwitchId, nextState, changed);
      if (status != TALOS_RT_OK)
        return status;
      if (changed && ++context->schedulerEpoch == 0)
        context->schedulerEpoch = 1;
      return TALOS_RT_OK;
    }
    if (context->nextSchedulerSequence == 0 ||
        context->nextSchedulerSequence == UINT64_MAX)
      return TALOS_RT_OUT_OF_RESOURCES;
    uint64_t sequence = context->nextSchedulerSequence++;
    uint64_t dueTime = delay > UINT64_MAX - context->schedulerTime
                           ? UINT64_MAX
                           : context->schedulerTime + delay;
    std::pair<uint64_t, uint64_t> key{dueTime, sequence};
    auto scheduled = context->scheduledPassSwitchEvents.emplace(
        key, ScheduledPassSwitchEvent{passSwitchId, nextState});
    if (!scheduled.second)
      return TALOS_RT_INVALID_DESIGN;
    TALOS_RT_TRY {
      if (!context->delayedPassSwitchPending
               .emplace(passSwitchId,
                        DelayedPassSwitchPending{scheduled.first, nextState})
               .second) {
        context->scheduledPassSwitchEvents.erase(scheduled.first);
        return TALOS_RT_INVALID_DESIGN;
      }
    }
    TALOS_RT_CATCH_ALL {
      context->scheduledPassSwitchEvents.erase(scheduled.first);
      TALOS_RT_RETHROW;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

extern "C" talos_rt_status
talos_rt_v1_mos_drive_delayed(talos_rt_context *context, uint32_t passSwitchId,
                              uint32_t value, uint32_t unknown,
                              uint64_t riseDelay, uint64_t fallDelay,
                              uint64_t turnoffDelay) {
  if (!context || !context->execution || value > 1 || unknown > 1 ||
      passSwitchId == UINT32_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    NetAliasCache *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_DESIGN;
    uint32_t encodedId = passSwitchId + 1;
    auto edges = cache->delayedMosByControl.find(encodedId);
    if (edges == cache->delayedMosByControl.end() || edges->second.empty())
      return TALOS_RT_INVALID_DESIGN;
    auto &control = context->delayedMosControls[encodedId];
    control.state = unknown ? 2 : static_cast<uint8_t>(value);
    control.delays = {riseDelay, fallDelay, turnoffDelay};
    for (uint64_t edgeKey : edges->second) {
      auto edge = cache->delayedMosEdges.find(edgeKey);
      if (edge == cache->delayedMosEdges.end())
        return TALOS_RT_INVALID_DESIGN;
      uint16_t sourceStrengths = 0;
      if (edge->second.sourceInside != UINT32_MAX)
        sourceStrengths = insideStrengths(*cache, context, edge->second,
                                          context->nativeStateValue != nullptr);
      else if (!computeResolvedStrengths(*cache, context,
                                         edge->second.sourceRoot,
                                         context->nativeStateValue != nullptr,
                                         /*useSchedulePlan=*/false,
                                         /*query=*/true, sourceStrengths))
        return TALOS_RT_INVALID_DESIGN;
      if (!scheduleDelayedMosEdge(context, edge->second, sourceStrengths,
                                  control,
                                  context->nativeStateValue != nullptr))
        return context->schedulerStatus == TALOS_RT_OK
                   ? TALOS_RT_INVALID_DESIGN
                   : context->schedulerStatus;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

extern "C" uint16_t talos_rt_v1_strength_resolve_kind(uint16_t lhs,
                                                      uint16_t rhs,
                                                      uint32_t resolution) {
  return combineStrengthRanges(lhs, rhs, static_cast<uint8_t>(resolution));
}

talos_rt_status
talos_rt_initialize_design_state(talos_rt_context *context) noexcept {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  if ((context->execution->flags & TALOS_RT_EXECUTION_HAS_BYTECODE) == 0)
    return TALOS_RT_OK;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    if (context->stateValue.size() !=
            static_cast<size_t>((image.stateBitCount + 63) / 64) ||
        context->stateUnknown.size() != context->stateValue.size())
      return TALOS_RT_INVALID_DESIGN;
    // Each validated net/driver descriptor is one contiguous fill. Keep
    // descriptor order and clip just the first and last limb. No HDL or VPI
    // observer is active while declaration defaults are installed (6.8).
    for (uint64_t index = 0; index != image.stateDescriptorCount; ++index) {
      CaptureRecord driver = captureAt(image, index);
      if (driver.function == kNetStateDescriptor) {
        bool fourState = (driver.argument & 1) != 0;
        fillPlane(context->stateValue, driver.valueOffset, driver.planeSize,
                  fourState);
        fillPlane(context->stateUnknown, driver.valueOffset, driver.planeSize,
                  fourState);
      } else if (driver.function == kDriverStateDescriptor) {
        bool initialX = (driver.argument & TALOS_RT_DB_DRIVER_INITIAL_X) != 0;
        fillPlane(context->stateValue, driver.valueOffset, driver.planeSize,
                  !context->twoState() && !initialX);
        fillPlane(context->stateUnknown, driver.valueOffset, driver.planeSize,
                  true);
      }
    }
    NetAliasCache *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_DESIGN;
    // A released integer low bank holds 1 because its one strength is highz.
    if (context->twoState())
      for (const auto &pair : cache->strengthDriverPairs)
        fillPlane(context->stateValue, pair.lowOffset, pair.width, true);
    // Two states have no Z for a contribution that nothing has driven yet,
    // such as a clocking output's (IEEE 1800-2023 14.16.2). On a tri1 bit it
    // starts at the value of the pull (6.6.5), so that a first drive of 0 is a
    // change and the bits beside it keep the pull.
    constexpr uint8_t tri1 = 6;
    // A delayed driver starts at X and the high bank of a pair released at 0.
    constexpr uint32_t otherStart =
        TALOS_RT_DB_DRIVER_INITIAL_X | (uint32_t{1} << 11);
    bool hasTri1 = false;
    if (context->twoState())
      for (const auto &[root, resolution] : cache->resolutionByRoot)
        hasTri1 |= resolution == tri1;
    for (uint64_t index = 0; hasTri1 && index != image.stateDescriptorCount;
         ++index) {
      CaptureRecord driver = captureAt(image, index);
      if (driver.function != kDriverStateDescriptor ||
          (driver.argument & otherStart) != 0)
        continue;
      for (uint64_t bit = 0; bit != driver.planeSize; ++bit) {
        auto root = cache->rootByBit.find(driver.unknownOffset + bit);
        if (root != cache->rootByBit.end() &&
            cache->resolutionByRoot.at(root->second) == tri1)
          setBit(context->stateValue, driver.valueOffset + bit, true);
      }
    }
    for (const auto &[root, resolution] : cache->resolutionByRoot) {
      if (resolution < 5)
        continue;
      for (uint64_t destination : cache->members.at(root)) {
        if (resolution == 9) {
          setBit(context->stateValue, destination, false);
          continue;
        }
        setBit(context->stateValue, destination,
               resolution == 6 || resolution == 8);
        setBit(context->stateUnknown, destination, false);
      }
    }
    bool changed = false;
    if (!resolveInitialDriverNets(image, context, false, changed))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                     : context->schedulerStatus;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_resolve_design_drivers(talos_rt_context *context,
                                                uint64_t begin,
                                                uint64_t end) noexcept {
  if (!context || !context->execution || begin > end ||
      end > uint64_t{INT64_MAX})
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    bool changed = false;
    if (!resolveDrivenNets(image, context, static_cast<int64_t>(begin),
                           static_cast<int64_t>(end), changed, true))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_HANDLE
                                                     : context->schedulerStatus;
    if (changed && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_resolve_drivers(talos_rt_context *context, uint64_t begin,
                                      uint64_t end) {
  return talos_rt_resolve_design_drivers(context, begin, end);
}

extern "C" talos_rt_status talos_rt_v1_mos_attach_delay_source(
    talos_rt_context *context, uint32_t passSwitchId, uint64_t source,
    uint32_t width, uint32_t flags, uint64_t scale, uint64_t quantum) {
  if (!context || !context->execution || passSwitchId == UINT32_MAX || !width ||
      !scale || !quantum || scale % quantum ||
      (flags & ~(TALOS_RT_MOS_DELAY_UNIT | TALOS_RT_MOS_DELAY_REAL |
                 TALOS_RT_MOS_DELAY_SIGNED)) ||
      ((flags & TALOS_RT_MOS_DELAY_REAL) && width != 32 && width != 64))
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto *cache = getNetAliasCache(image, context);
    if (!cache || !cache->delayedMosByControl.count(passSwitchId + 1))
      return TALOS_RT_INVALID_DESIGN;
    auto at = resolveSignalOffsetUnlocked(context, source, width);
    uint64_t bits = context->execution->state_bit_count;
    if (!at || *at >= bits || width > bits - *at)
      return TALOS_RT_INVALID_HANDLE;
    auto &control = context->delayedMosControls[passSwitchId + 1];
    if (control.evaluator || control.source.width)
      return TALOS_RT_INVALID_DESIGN;
    control.source = {*at, width, flags, scale, quantum};
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status talos_rt_v1_mos_attach_delay_evaluator(
    talos_rt_context *context, uint32_t passSwitchId, uint64_t codeUnitID) {
  if (!context || !context->execution || passSwitchId == UINT32_MAX)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto *cache = getNetAliasCache(image, context);
    if (!cache || !cache->delayedMosByControl.count(passSwitchId + 1))
      return TALOS_RT_INVALID_DESIGN;
    const auto *evaluator =
        talos::process::findObserverDescriptor(context->execution, codeUnitID);
    if (!evaluator || evaluator->capture_count ||
        evaluator->result_width != 3 * 64 ||
        (evaluator->flags & TALOS_RT_OBSERVER_FOUR_STATE))
      return TALOS_RT_INVALID_DESIGN;
    auto &control = context->delayedMosControls[passSwitchId + 1];
    if (control.source.width ||
        (control.evaluator && control.evaluator != evaluator))
      return TALOS_RT_INVALID_DESIGN;
    control.evaluator = evaluator;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status talos_rt_v1_net_attach_delay_evaluator(
    talos_rt_context *context, uint64_t netHandle, uint64_t codeUnitID) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    auto offset = resolveSignalOffsetUnlocked(context, netHandle);
    if (!offset)
      return TALOS_RT_INVALID_HANDLE;
    auto *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_DESIGN;
    auto net = std::lower_bound(
        cache->nets.begin(), cache->nets.end(), *offset,
        [](const NetAliasRange &range, uint64_t coordinate) {
          return range.valueOffset < coordinate;
        });
    if (net == cache->nets.end() || net->valueOffset != *offset)
      return TALOS_RT_INVALID_HANDLE;
    const auto *evaluator =
        talos::process::findObserverDescriptor(context->execution, codeUnitID);
    if (!evaluator || evaluator->capture_count ||
        evaluator->result_width != 3 * 64 ||
        (evaluator->flags & TALOS_RT_OBSERVER_FOUR_STATE))
      return TALOS_RT_INVALID_DESIGN;

    if (!cache->dynamicDelays) {
      auto delays = std::make_unique<DynamicNetDelays>();
      for (uint64_t index = 0; index != image.connectivityCount; ++index) {
        auto connection = connectivityAt(image, index);
        if (!portDominance(connection, 0))
          continue;
        for (uint64_t bit = 0; bit != connection.width; ++bit)
          delays->dominatedBits.insert(portDominance(connection, bit)->first);
      }
      cache->dynamicDelays = std::move(delays);
    }
    auto &delays = *cache->dynamicDelays;
    for (uint64_t bit = 0; bit != net->width; ++bit) {
      uint64_t coordinate = net->valueOffset + bit;
      if (delays.dominatedBits.count(coordinate))
        continue;
      if (net->propagationDelays.empty() || !net->propagationDelays[bit])
        return TALOS_RT_INVALID_DESIGN;
      // IEEE 1800-2023 23.3.3.7 (lrm-2023.txt:49295): each collapsed
      // component takes the dominant declaration's delay. Bind by electrical
      // root so every view gets that evaluator, including a vector with a
      // different owner for each slice.
      uint64_t root = cache->rootByBit.at(coordinate);
      // A dynamic delay has zero placeholders in the image. Unlike a
      // fixed #0 it can hold a drive for a later time step (28.16).
      auto where = cache->passComponentByRoot.find(root);
      if (where != cache->passComponentByRoot.end() &&
          cache->delayedSwitchRoots.insert(root).second) {
        auto &pass = cache->passComponents.at(where->second);
        pass.delayed.resize(pass.roots.size());
        auto index =
            std::lower_bound(pass.roots.begin(), pass.roots.end(), root);
        pass.delayed[index - pass.roots.begin()] = 1;
        configureDelayedComponent(*cache, pass);
        if (!rebuildPassComponent(pass))
          return TALOS_RT_INVALID_DESIGN;
      }
      if (cache->delayedMosBySource.count(root))
        cache->delayedSwitchRoots.insert(root);
      auto [existing, inserted] = delays.evaluatorsByRoot.emplace(
          root, evaluator);
      if (!inserted && existing->second != evaluator)
        return TALOS_RT_INVALID_DESIGN;
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_DESIGN; }
}

extern "C" talos_rt_status
talos_rt_v1_scheduler_resolve_initial_drivers(talos_rt_context *context) {
  if (!context || !context->execution)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    bool changed = false;
    bool useNativeState = context->nativeStateValue != nullptr &&
                          context->nativeStateUnknown != nullptr;
    if (!resolveInitialDriverNets(image, context, useNativeState, changed))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_DESIGN
                                                     : context->schedulerStatus;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

// A VPI mutation can arrive inside a native fragment, before a scheduler
// handoff imports its clean driver stores. Net release must resolve those
// current contributions (IEEE 1800-2023 10.6.2), not the previous runtime
// snapshot. Preserve already dirty roots before importing the clean planes.
static bool
synchronizeNativeNetOverrideStateUnlocked(talos_rt_context *context) {
  const auto *plan = context->nativeSchedulePlan;
  if (!plan || !(plan->flags & TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE) ||
      context->nativeScheduleDeoptimized || !plan->state_bit_count)
    return true;
  return reconcileNativeDirtyRootsToPlanesUnlocked(context, plan) &&
         importNativeStatePlanesUnlocked(context, plan->state_value,
                                         plan->state_unknown,
                                         plan->state_bit_count);
}

talos_rt_status talos_rt_force_design_nets(talos_rt_context *context,
                                           uint64_t begin, uint64_t width,
                                           const uint8_t *value,
                                           const uint8_t *unknown) noexcept {
  if (!context || !context->execution || !value || width == 0 ||
      begin > UINT64_MAX - width)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!synchronizeNativeNetOverrideStateUnlocked(context))
      return TALOS_RT_INVALID_DESIGN;
    NetAliasCache *cache = getNetAliasCache(image, context);
    std::map<uint64_t, std::pair<bool, bool>> forcedRoots;
    for (uint64_t index = 0; index != width; ++index) {
      auto found = cache->rootByBit.find(begin + index);
      if (found == cache->rootByBit.end())
        return TALOS_RT_INVALID_HANDLE;
      bool nextValue =
          (value[index / 8] & static_cast<uint8_t>(1u << (index % 8))) != 0;
      bool nextUnknown =
          unknown &&
          (unknown[index / 8] & static_cast<uint8_t>(1u << (index % 8))) != 0;
      forcedRoots[found->second] = {nextValue, nextUnknown};
    }
    if (context->forceMask.empty())
      context->forceMask.assign(context->stateValue.size(), 0);
    std::vector<NetPublication> publications;
    talos::runtime::NetForceWords<true> masks(context);
    for (const auto &[root, forced] : forcedRoots) {
      // A switch may read a previously forced source.
      if (!cache->passComponents.empty())
        masks.flush();
      if (!startSwitchRecords(*cache, context, root))
        return TALOS_RT_INVALID_DESIGN;
      auto members = cache->members.find(root);
      if (members == cache->members.end())
        return TALOS_RT_INVALID_HANDLE;
      for (uint64_t destination : members->second) {
        const NetAliasRange *net = cache->netContaining(destination);
        bool fourState = net && net->fourState;
        bool nextValue = forced.first;
        bool nextUnknown = fourState && forced.second;
        if (!fourState && forced.second)
          nextValue = false;
        publications.push_back(
            {destination, bit(context->stateValue, destination),
             bit(context->stateUnknown, destination), nextValue, nextUnknown});
        masks.add(destination);
        // Every alias of a forced net must leave the clean native path, even
        // when forcing the value already present produces no transition.
        talos_rt_aot_external_write_range_unlocked(context, destination, 1,
                                                   true);
      }
    }
    masks.flush();
    context->noteStrengthChange();
    bool changed = false;
    if (!publishNetBits(context, *cache, publications, changed))
      return context->schedulerStatus;
    // A force is visible before it propagates to distinct switch nodes
    // (IEEE 1800-2023 4.9.5). Finish that source publication before resolving
    // the pass network, whose remote transitions form the next publication.
    auto *feature = context->exactEvents.get();
    if (feature && !feature->snapshots.empty()) {
      auto flush = feature->snapshotFlush;
      talos_rt_status status = flush ? flush(context) : TALOS_RT_INVALID_DESIGN;
      if (status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        return status;
      }
    }
    std::vector<uint64_t> roots;
    roots.reserve(forcedRoots.size());
    for (const auto &[root, ignored] : forcedRoots) {
      roots.push_back(root);
      if (auto comp = cache->passComponentByRoot.find(root);
          comp != cache->passComponentByRoot.end())
        if (auto &net = cache->passComponents.at(comp->second).paths) {
          net->joined.clear();
          net->dirtyAll = true;
        }
    }
    // Generic native fragments also update driver planes directly. Driver
    // writes have no signal publication to mirror them into bytecode storage;
    // resolve from the bound authoritative planes at this foreign boundary.
    if (!resolveNetRoots(*cache, context, std::move(roots), changed,
                         /*useNativeState=*/context->nativeStateValue !=
                                 nullptr ||
                             !cache->passComponents.empty()))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_HANDLE
                                                     : context->schedulerStatus;
    if (changed && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

static talos_rt_status validateNetDepositRoot(const NetAliasCache &cache,
                                              uint64_t root) {
  auto members = cache.members.find(root);
  if (members == cache.members.end())
    return TALOS_RT_INVALID_HANDLE;
  // Switch networks, net delays and charge storage change how and when a
  // net takes its drivers' value; a held put is not modeled for them.
  if (cache.passComponentByRoot.count(root) ||
      cache.delayedMosBySource.count(root) ||
      cache.delayedMosByDestination.count(root) ||
      cache.resolutionByRoot.at(root) == 9 /* trireg */)
    return TALOS_RT_PERMISSION_DENIED;
  for (uint64_t member : members->second) {
    const NetAliasRange *net = cache.netContaining(member);
    if (net && !net->propagationDelays.empty() &&
        net->propagationDelays[member - net->valueOffset])
      return TALOS_RT_PERMISSION_DENIED;
  }
  return TALOS_RT_OK;
}

talos_rt_status talos_rt_validate_net_array_deposit(talos_rt_context *context,
                                                    uint64_t begin,
                                                    uint64_t stride,
                                                    uint64_t elementWidth,
                                                    uint32_t count) noexcept {
  if (!context || !context->execution || !count || !elementWidth ||
      elementWidth > stride || elementWidth > UINT64_MAX - begin ||
      count - 1 > (UINT64_MAX - begin - elementWidth) / stride)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    ContextMutexLock lock(context);
    const NetAliasCache *cache = getNetAliasCache(image, context);
    if (!cache)
      return TALOS_RT_INVALID_HANDLE;
    if (count > UINT64_MAX - context->nextNetDepositGroup)
      return TALOS_RT_OUT_OF_RESOURCES;
    std::unordered_set<uint64_t> checkedRoots;
    for (uint32_t element = 0; element < count; ++element)
      for (uint64_t bit = 0; bit < elementWidth; ++bit) {
        auto found = cache->rootByBit.find(begin + element * stride + bit);
        if (found == cache->rootByBit.end())
          return TALOS_RT_INVALID_HANDLE;
        if (!checkedRoots.insert(found->second).second)
          continue;
        talos_rt_status status = validateNetDepositRoot(*cache, found->second);
        if (status != TALOS_RT_OK)
          return status;
      }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_deposit_design_nets(
    talos_rt_context *context, uint64_t begin, uint64_t width, uint64_t offset,
    uint64_t selectedWidth, const uint8_t *value, const uint8_t *unknown,
    DesignWritePropagation propagation) noexcept {
  if (!context || !context->execution || !value || selectedWidth == 0 ||
      begin > UINT64_MAX - width || offset > width ||
      selectedWidth > width - offset)
    return TALOS_RT_INVALID_ARGUMENT;
  bool installing = false;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!synchronizeNativeNetOverrideStateUnlocked(context))
      return TALOS_RT_INVALID_DESIGN;
    NetAliasCache *cache = getNetAliasCache(image, context);
    std::map<uint64_t, std::pair<bool, bool>> depositedRoots;
    for (uint64_t index = 0; index != selectedWidth; ++index) {
      auto found = cache->rootByBit.find(begin + offset + index);
      if (found == cache->rootByBit.end())
        return TALOS_RT_INVALID_HANDLE;
      bool nextValue =
          (value[index / 8] & static_cast<uint8_t>(1u << (index % 8))) != 0;
      bool nextUnknown =
          unknown &&
          (unknown[index / 8] & static_cast<uint8_t>(1u << (index % 8))) != 0;
      depositedRoots[found->second] = {nextValue, nextUnknown};
    }
    for (const auto &[root, ignored] : depositedRoots) {
      talos_rt_status status = validateNetDepositRoot(*cache, root);
      if (status != TALOS_RT_OK)
        return status;
    }
    const bool useNativeState = context->nativeStateValue != nullptr;
    std::vector<uint64_t> heldRoots;
    std::vector<NetPublication> publications;
    for (const auto &[root, deposited] : depositedRoots) {
      const auto &members = cache->members.find(root)->second;
      // IEEE 1800-2023 10.6.2: a forced net ignores the put; its release
      // resolves the drivers.
      if (std::any_of(members.begin(), members.end(), [&](uint64_t member) {
            return member / 64 < context->forceMask.size() &&
                   (context->forceMask[member / 64] &
                    (uint64_t{1} << (member % 64))) != 0;
          }))
        continue;
      for (uint64_t destination : members) {
        const NetAliasRange *net = cache->netContaining(destination);
        bool fourState = net && net->fourState;
        bool nextValue = deposited.first;
        bool nextUnknown = fourState && deposited.second;
        if (!fourState && deposited.second)
          nextValue = false;
        publications.push_back(
            {destination, bit(context->stateValue, destination),
             bit(context->stateUnknown, destination), nextValue, nextUnknown});
      }
      heldRoots.push_back(root);
    }
    if (heldRoots.empty())
      return TALOS_RT_OK;

    // The put ends as a whole when a driver of a written bit changes. Behind
    // module paths the bits of one assignment can arrive at different times, so
    // there each bit ends on its own, and none shows its old value again.
    bool bitByBit =
        std::any_of(heldRoots.begin(), heldRoots.end(), [&](uint64_t root) {
          return findPathRoot(context, root) != nullptr;
        });
    std::vector<talos_rt_context::NetDepositGroup> deposits(
        bitByBit ? heldRoots.size() : 1);
    for (size_t i = 0; i != heldRoots.size(); ++i) {
      auto &deposit = deposits[bitByBit ? i : 0];
      deposit.heldRoots.push_back(heldRoots[i]);
      deposit.contributions.emplace_back(
          heldRoots[i],
          driverContributions(*cache, context, heldRoots[i], useNativeState));
    }

    // A new put replaces earlier holds on the selected roots. Separate
    // selections and aliases keep their own release condition.
    std::vector<uint64_t> replaced;
    if (context->netDepositMask.empty())
      context->netDepositMask.assign(context->stateValue.size(), 0);
    if (context->netDepositWatchMask.empty())
      context->netDepositWatchMask.assign(context->stateValue.size(), 0);
    // Like a force, a held put uses the override-aware store and publication.
    if (context->forceMask.empty())
      context->forceMask.assign(context->stateValue.size(), 0);
    if (deposits.size() > UINT64_MAX - context->nextNetDepositGroup)
      return TALOS_RT_OUT_OF_RESOURCES;

    installing = true;
    endDepositHolds(*cache, context, heldRoots, replaced);
    for (const auto &publication : publications)
      context->netDepositMask[publication.destination / 64] |=
          uint64_t{1} << (publication.destination % 64);
    for (auto &deposit : deposits) {
      const uint64_t group = ++context->nextNetDepositGroup;
      for (uint64_t root : deposit.heldRoots)
        context->netDepositHolds[root] = group;
      for (const auto &snapshot : deposit.contributions) {
        auto &watchers = context->netDepositWatchers[snapshot.first];
        if (watchers.empty())
          for (uint64_t bit : cache->members.at(snapshot.first)) {
            context->netDepositWatchMask[bit / 64] |= uint64_t{1} << (bit % 64);
            // Even a store to one driver of the bit must check for release.
            talos_rt_aot_external_write_range_unlocked(context, bit, 1, true);
          }
        watchers.push_back(group);
      }
      context->netDepositGroups.emplace(group, std::move(deposit));
    }
    bool changed = false;
    const bool notify = propagation == DesignWritePropagation::Notify;
    if (notify) {
      if (!publishNetBits(context, *cache, publications, changed))
        return context->schedulerStatus;
    } else {
      // vpiPropagateOff changes every alias without notifying the fanout
      // (lrm-2023.txt:73865–73871).
      if (!storeNetBits(context, publications, changed))
        return TALOS_RT_INVALID_DESIGN;
      for (const NetPublication &publication : publications) {
        auto status = talos_rt_vpi_sync_quiet_change_unlocked(
            context, publication.destination, 1);
        if (status != TALOS_RT_OK)
          return status;
        uint64_t handle = talos_rt_canonical_state_handle_unlocked(
            context, publication.destination, 1);
        if (handle == UINT64_MAX)
          return TALOS_RT_INVALID_HANDLE;
        talos_rt_invalidate_signal_snapshots_unlocked(context, handle, 1);
      }
    }
    for (uint64_t bit : replaced)
      talos_rt_aot_release_range_unlocked(context, bit, 1);
    auto *feature = context->exactEvents.get();
    if (notify && feature && !feature->snapshots.empty()) {
      auto flush = feature->snapshotFlush;
      talos_rt_status status = flush ? flush(context) : TALOS_RT_INVALID_DESIGN;
      if (status != TALOS_RT_OK) {
        context->schedulerStatus = status;
        return status;
      }
    }
    if (changed && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) {
    if (installing)
      talos_rt_v1_scheduler_fail(context, TALOS_RT_OUT_OF_MEMORY);
    return TALOS_RT_OUT_OF_MEMORY;
  }
  TALOS_RT_CATCH_ALL {
    if (installing)
      talos_rt_v1_scheduler_fail(context, TALOS_RT_INVALID_BYTECODE);
    return TALOS_RT_INVALID_BYTECODE;
  }
}

bool talos_rt_net_deposit_holds_unlocked(talos_rt_context *context,
                                         uint64_t bit, uint64_t storeBegin,
                                         uint64_t storeEnd) noexcept {
  if (!context || context->netDepositHolds.empty() ||
      bit / 64 >= context->netDepositWatchMask.size() ||
      (context->netDepositWatchMask[bit / 64] & (uint64_t{1} << (bit % 64))) ==
          0 ||
      context->netAliases.execution != context->execution)
    return false;
  TALOS_RT_TRY {
    const NetAliasCache &cache = context->netAliases;
    auto root = cache.rootByBit.find(bit);
    if (root == cache.rootByBit.end())
      return false;
    const bool useNativeState = context->nativeStateValue != nullptr;
    // The store publishes its own roots; resolving them here too would
    // announce the same transition twice. When other roots of the same put
    // also release now, commit the stored roots' resolved bits before
    // notifying those other roots so callbacks and observers never read a
    // torn mix of resolved and deposited bits (IEEE 1800-2023 38.34, 38.36.1).
    std::vector<uint64_t> stored, others;
    for (uint64_t group : context->netDepositWatchers.at(root->second))
      if (!netDepositDriversUnchanged(cache, context, group, useNativeState))
        for (uint64_t held : context->netDepositGroups.at(group).heldRoots) {
          const auto &members = cache.members.at(held);
          bool inStore =
              std::any_of(members.begin(), members.end(), [&](uint64_t member) {
                return storeBegin <= member && member < storeEnd;
              });
          (inStore ? stored : others).push_back(held);
        }
    if (stored.empty() && others.empty())
      return context->netDepositHolds.count(root->second) != 0;
    if (others.empty()) {
      std::vector<uint64_t> released;
      endDepositHolds(cache, context, stored, released);
      for (uint64_t releasedBit : released)
        talos_rt_aot_release_range_unlocked(context, releasedBit, 1);
      return context->netDepositHolds.count(root->second) != 0;
    }
    std::sort(stored.begin(), stored.end());
    stored.erase(std::unique(stored.begin(), stored.end()), stored.end());
    std::vector<uint64_t> all = stored;
    all.insert(all.end(), others.begin(), others.end());
    bool changed = false;
    if (!resolveNetRootsImpl(cache, context, std::move(all), changed,
                             useNativeState, nullptr, &stored) &&
        context->schedulerStatus == TALOS_RT_OK)
      context->schedulerStatus = TALOS_RT_INVALID_HANDLE;
    if (changed && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    return context->netDepositHolds.count(root->second) != 0;
  }
  TALOS_RT_CATCH_ALL {
    if (context->schedulerStatus == TALOS_RT_OK)
      context->schedulerStatus = TALOS_RT_OUT_OF_MEMORY;
    return false;
  }
}

uint64_t talos_rt_canonical_net_bit_unlocked(const talos_rt_context *context,
                                             uint64_t bit) noexcept {
  auto found = context->netAliases.rootByBit.find(bit);
  return found == context->netAliases.rootByBit.end() ? bit : found->second;
}

talos_rt_status talos_rt_release_design_nets(talos_rt_context *context,
                                             uint64_t begin,
                                             uint64_t width) noexcept {
  if (!context || !context->execution || width == 0 ||
      begin > UINT64_MAX - width)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    ContextTransaction transaction(context);
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    if (!synchronizeNativeNetOverrideStateUnlocked(context))
      return TALOS_RT_INVALID_DESIGN;
    NetAliasCache *cache = getNetAliasCache(image, context);
    std::vector<uint64_t> roots;
    for (uint64_t index = 0; index != width; ++index) {
      auto found = cache->rootByBit.find(begin + index);
      if (found == cache->rootByBit.end())
        return TALOS_RT_INVALID_HANDLE;
      roots.push_back(found->second);
    }
    std::sort(roots.begin(), roots.end());
    roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
    std::vector<uint64_t> releasedBits;
    std::vector<uint64_t> resolvedRoots, releasedRoots;
    talos::runtime::NetForceWords<false> masks(context);
    for (uint64_t root : roots) {
      auto members = cache->members.find(root);
      if (members == cache->members.end())
        return TALOS_RT_INVALID_HANDLE;
      bool forced = false;
      for (uint64_t destination : members->second)
        if (destination / 64 < context->forceMask.size()) {
          uint64_t mask = uint64_t{1} << (destination % 64);
          forced |= (context->forceMask[destination / 64] & mask) != 0;
          masks.add(destination);
          releasedBits.push_back(destination);
        }
      // IEEE 1800-2023 38.34: a release frees a net from a forced value; a
      // put held on a net that was not forced stays until a driver changes.
      if (forced)
        releasedRoots.push_back(root);
      if (forced || !context->netDepositHolds.count(root))
        resolvedRoots.push_back(root);
    }
    masks.flush();
    for (uint64_t root : releasedRoots)
      if (auto comp = cache->passComponentByRoot.find(root);
          comp != cache->passComponentByRoot.end())
        if (auto &net = cache->passComponents.at(comp->second).paths) {
          net->joined.clear();
          net->dirtyAll = true;
        }
    if (!releasedRoots.empty())
      context->noteStrengthChange();
    bool changed = false;
    if (!resolvedRoots.empty() &&
        !resolveNetRoots(*cache, context, std::move(resolvedRoots), changed,
                         /*useNativeState=*/context->nativeStateValue !=
                                 nullptr ||
                             !cache->passComponents.empty(),
                         &releasedRoots))
      return context->schedulerStatus == TALOS_RT_OK ? TALOS_RT_INVALID_HANDLE
                                                     : context->schedulerStatus;
    if (changed && ++context->schedulerEpoch == 0)
      context->schedulerEpoch = 1;
    // Resolve first: re-promotion must see the released driver's value, not
    // the previous forced value. Clear all aliases before checking each root.
    for (uint64_t destination : releasedBits)
      talos_rt_aot_release_range_unlocked(context, destination, 1);
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}

talos_rt_status talos_rt_design_net_is_connected(talos_rt_context *context,
                                                 uint64_t begin, uint64_t end,
                                                 bool *outConnected) noexcept {
  if (!context || !context->execution || !outConnected || begin > end)
    return TALOS_RT_INVALID_ARGUMENT;
  TALOS_RT_TRY {
    talos_rt_design_bytecode_entry_v1 entry{context->execution, 0, 0};
    Image image;
    if (!loadValidatedImage(entry, context, image, /*inventoryOnly=*/true))
      return TALOS_RT_INVALID_BYTECODE;
    std::lock_guard<TalosContextMutex> lock(context->mutex);
    NetAliasCache *cache = getNetAliasCache(image, context);
    *outConnected = false;
    for (uint64_t bitIndex = begin; bitIndex != end; ++bitIndex) {
      auto root = cache->rootByBit.find(bitIndex);
      if (root != cache->rootByBit.end()) {
        auto members = cache->members.find(root->second);
        if (members != cache->members.end() && members->second.size() > 1) {
          *outConnected = true;
          break;
        }
      }
      auto drivers = root == cache->rootByBit.end()
                         ? cache->driverBits.end()
                         : cache->driverBits.find(root->second);
      if (drivers != cache->driverBits.end() && !drivers->second.empty()) {
        *outConnected = true;
        break;
      }
    }
    return TALOS_RT_OK;
  }
  TALOS_RT_CATCH(const std::bad_alloc &) { return TALOS_RT_OUT_OF_MEMORY; }
  TALOS_RT_CATCH_ALL { return TALOS_RT_INVALID_BYTECODE; }
}
