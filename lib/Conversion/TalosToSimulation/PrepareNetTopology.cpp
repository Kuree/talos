//===- PrepareNetTopology.cpp - Net connection and driver planning -------===//
//
// Freezes static net equivalences and the driver inventory shared by native
// and bytecode execution.
//
//===----------------------------------------------------------------------===//

#include "PrepareNetTopology.h"
#include "PrepareCaptures.h"

#include "Detail.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/EquivalenceClasses.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"

#include <functional>
#include <map>

using namespace mlir;

namespace talos::simlowering {

static sim::Strength lowerDriveStrength(semantic::SVDriveStrength strength) {
  switch (strength) {
  case semantic::SVDriveStrength::Supply:
    return sim::Strength::Supply;
  case semantic::SVDriveStrength::Strong:
    return sim::Strength::Strong;
  case semantic::SVDriveStrength::Pull:
    return sim::Strength::Pull;
  case semantic::SVDriveStrength::Weak:
    return sim::Strength::Weak;
  case semantic::SVDriveStrength::HighZ:
    return sim::Strength::HighZ;
  }
  llvm_unreachable("unknown SystemVerilog drive strength");
}

static std::pair<sim::Strength, sim::Strength>
getDriverStrengths(Operation *unit) {
  // IEEE 1800-2023 10.3.4 and 28.3.2 specify strong as the default for
  // continuous assignments and ordinary gates. Pull sources instead default
  // to pull strength (28.10).
  sim::Strength defaultStrength = sim::Strength::Strong;
  bool pullup = false;
  bool pulldown = false;
  bool resistiveMos = false;
  if (auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
    auto name = primitive->getAttrOfType<StringAttr>("primitive_name");
    pullup = name && name.getValue() == "pullup";
    pulldown = name && name.getValue() == "pulldown";
    resistiveMos =
        name && (name.getValue() == "rnmos" || name.getValue() == "rpmos" ||
                 name.getValue() == "rcmos");
    if (pullup || pulldown)
      defaultStrength = sim::Strength::Pull;
    // A resistive MOS device reduces the ordinary strong source level to the
    // pull level for its static output driver.
    if (resistiveMos)
      defaultStrength = sim::Strength::Pull;
  }
  sim::Strength strength0 = defaultStrength;
  sim::Strength strength1 = defaultStrength;
  std::optional<semantic::SVDriveStrength> semanticStrength0;
  std::optional<semantic::SVDriveStrength> semanticStrength1;
  auto readStrengths = [&](auto op) {
    semanticStrength0 = op.getDriveStrength0();
    semanticStrength1 = op.getDriveStrength1();
  };
  if (auto assignment = dyn_cast<semantic::SVContinuousAssignSymbolOp>(unit))
    readStrengths(assignment);
  else if (auto primitive =
               dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit))
    readStrengths(primitive);
  else if (auto net = dyn_cast<semantic::SVNetSymbolOp>(unit))
    readStrengths(net);
  else if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit))
    readStrengths(connection);
  if (semanticStrength0)
    strength0 = lowerDriveStrength(*semanticStrength0);
  if (semanticStrength1)
    strength1 = lowerDriveStrength(*semanticStrength1);
  // IEEE 1800-2023 28.10: only the strength1 of a pullup and strength0 of a
  // pulldown has meaning. Canonicalize the ignored polarity instead of
  // retaining source metadata that must never become observable.
  if (pullup)
    strength0 = sim::Strength::Pull;
  if (pulldown)
    strength1 = sim::Strength::Pull;
  return {strength0, strength1};
}

static bool usesStrengthBanks(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name && (name.getValue() == "bufif0" || name.getValue() == "bufif1" ||
                  name.getValue() == "notif0" || name.getValue() == "notif1" ||
                  name.getValue() == "nmos" || name.getValue() == "pmos" ||
                  name.getValue() == "cmos" || name.getValue() == "rnmos" ||
                  name.getValue() == "rpmos" || name.getValue() == "rcmos");
}

static bool isControlledPassSwitch(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name &&
         (name.getValue() == "tranif0" || name.getValue() == "tranif1" ||
          name.getValue() == "rtranif0" || name.getValue() == "rtranif1");
}

// Whether two expressions of the source are the same but for the identity of
// their nodes.
static bool isSameSourceExpression(Operation *left, Operation *right) {
  if (left->getName() != right->getName())
    return false;
  NamedAttrList leftAttrs(left->getAttrDictionary());
  NamedAttrList rightAttrs(right->getAttrDictionary());
  leftAttrs.erase("node_id");
  rightAttrs.erase("node_id");
  if (leftAttrs.getDictionary(left->getContext()) !=
      rightAttrs.getDictionary(right->getContext()))
    return false;
  SmallVector<Operation *> leftChildren = getChildren(left);
  SmallVector<Operation *> rightChildren = getChildren(right);
  return leftChildren.size() == rightChildren.size() &&
         llvm::all_of(llvm::zip_equal(leftChildren, rightChildren),
                      [](auto pair) {
                        return isSameSourceExpression(std::get<0>(pair),
                                                      std::get<1>(pair));
                      });
}

bool isPassSwitch(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name &&
         (name.getValue() == "tran" || name.getValue() == "rtran" ||
          name.getValue() == "tranif0" || name.getValue() == "tranif1" ||
          name.getValue() == "rtranif0" || name.getValue() == "rtranif1");
}

bool isMosSwitch(Operation *unit) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name && (name.getValue() == "nmos" || name.getValue() == "pmos" ||
                  name.getValue() == "cmos" || name.getValue() == "rnmos" ||
                  name.getValue() == "rpmos" || name.getValue() == "rcmos");
}

/// The clocking variable of which a synchronous drive selects bits, elements or
/// members (IEEE 1800-2023 14.16).
static Operation *peelClockingOutputSelects(Operation *destination) {
  while (isa<semantic::SVElementSelectExpressionOp,
             semantic::SVRangeSelectExpressionOp>(destination) ||
         (isa<semantic::SVMemberAccessExpressionOp>(destination) &&
          destination->hasAttr("field_ordinal"))) {
    SmallVector<Operation *> children = getChildren(destination);
    if (children.empty())
      return nullptr;
    destination = children.front();
  }
  return destination;
}

enum class TwoStateNetRule : uint8_t {
  Plain = 0,
  Shared,
  TriReg,
  WiredAnd,
  Pulled,
};

static TwoStateNetRule mergeTwoStateNetRule(TwoStateNetRule lhs,
                                            TwoStateNetRule rhs) {
  return static_cast<uint8_t>(lhs) >= static_cast<uint8_t>(rhs) ? lhs : rhs;
}

static StringRef describeTwoStateNet(TwoStateNetRule rule) {
  switch (rule) {
  case TwoStateNetRule::Pulled:
    return "this pulled net";
  case TwoStateNetRule::WiredAnd:
    return "this wired-and net";
  case TwoStateNetRule::TriReg:
    return "this trireg net";
  case TwoStateNetRule::Shared:
  case TwoStateNetRule::Plain:
    return "this shared net";
  }
  llvm_unreachable("unknown two-state net rule");
}

static bool isPullPrimitive(Operation *unit, StringRef kind) {
  auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
  auto name = primitive ? primitive->getAttrOfType<StringAttr>("primitive_name")
                        : StringAttr{};
  return name && name.getValue() == kind;
}

namespace {
/// Net kind and topology flags aggregated per electrically connected group.
enum NetGroupFlag : uint16_t {
  GroupTri1 = 1 << 0,
  GroupTriReg = 1 << 1,
  GroupWAnd = 1 << 2,
  GroupTri0 = 1 << 3,
  GroupSupply = 1 << 4,
  GroupSwitch = 1 << 5,
  GroupUser = 1 << 6,
  GroupConnected = 1 << 7,
  GroupTimingPath = 1 << 8,
  GroupTurnoffNet = 1 << 9,
};

static uint16_t netKindFlag(sim::NetResolutionKind kind) {
  switch (kind) {
  case sim::NetResolutionKind::Tri1:
    return GroupTri1;
  case sim::NetResolutionKind::TriReg:
    return GroupTriReg;
  case sim::NetResolutionKind::WAnd:
    return GroupWAnd;
  case sim::NetResolutionKind::Tri0:
    return GroupTri0;
  case sim::NetResolutionKind::Supply0:
  case sim::NetResolutionKind::Supply1:
    return GroupSupply;
  default:
    return 0;
  }
}

struct NetGroups {
  explicit NetGroups(
      Block &inventory,
      const llvm::DenseSet<uint64_t> *timingPathOutputNets = nullptr,
      const llvm::DenseSet<uint64_t> *runtimeDelays = nullptr) {
    SmallVector<std::pair<uint64_t, uint16_t>> tagged;
    for (Operation &decl : inventory) {
      if (auto net = dyn_cast<sim::SimNetDeclOp>(decl)) {
        uint64_t id = net.getId();
        groups.insert(id);
        netKinds[id] = net.getResolutionKind();
        uint16_t flags = netKindFlag(net.getResolutionKind());
        if (sim::has<sim::metadata::ResolutionFunctionSymbol>(net) ||
            sim::has<sim::metadata::ResolutionFunctionPath>(net)) {
          userNets.insert(id);
          flags |= GroupUser;
        }
        if (timingPathOutputNets && timingPathOutputNets->contains(id))
          flags |= GroupTimingPath;
        if (net.getResolutionKind() != sim::NetResolutionKind::TriReg) {
          if (runtimeDelays && runtimeDelays->contains(id))
            flags |= GroupTurnoffNet;
          else if (auto d = net.getPropagationDelays();
                   d && d->size() == 3 && (*d)[2] != (*d)[1])
            flags |= GroupTurnoffNet;
        }
        if (flags)
          tagged.push_back({id, flags});
      } else if (auto conn = dyn_cast<sim::SimNetConnectDeclOp>(decl)) {
        groups.unionSets(conn.getLhsNetId(), conn.getRhsNetId());
        tagged.push_back({conn.getLhsNetId(), GroupConnected});
      } else if (auto pass = dyn_cast<sim::SimPassSwitchDeclOp>(decl)) {
        groups.unionSets(pass.getLhsNetId(), pass.getRhsNetId());
        tagged.push_back({pass.getLhsNetId(), GroupSwitch});
      }
    }
    for (auto [net, flags] : tagged)
      groupFlags[getGroup(net)] |= flags;
  }

  uint64_t getGroup(uint64_t net) const { return groups.getLeaderValue(net); }
  bool has(uint64_t group, uint16_t flag) const {
    return (groupFlags.lookup(group) & flag) != 0;
  }

  llvm::EquivalenceClasses<uint64_t> groups;
  llvm::DenseMap<uint64_t, sim::NetResolutionKind> netKinds;
  llvm::DenseMap<uint64_t, uint16_t> groupFlags;
  llvm::DenseSet<uint64_t> userNets;
};

using BitRun = std::tuple<uint64_t, uint64_t, uint64_t>;

/// Per-bit electrical connected components over static port connections and,
/// when requested, all pass and MOS switches (including directed MOS edges).
/// Only nets participating in connections or switches are indexed.
struct BitComponents {
  BitComponents(Block &inventory, bool includeSwitches,
                const llvm::DenseMap<uint64_t, sim::NetResolutionKind>
                    *netKinds = nullptr) {
    llvm::DenseSet<uint64_t> relevant;
    auto recordEndpoints = [&](auto op) {
      relevant.insert(op.getLhsNetId());
      relevant.insert(op.getRhsNetId());
    };
    for (Operation &decl : inventory) {
      if (auto conn = dyn_cast<sim::SimNetConnectDeclOp>(decl))
        recordEndpoints(conn);
      else if (includeSwitches)
        if (auto pass = dyn_cast<sim::SimPassSwitchDeclOp>(decl))
          recordEndpoints(pass);
    }
    uint64_t total = 0;
    for (auto net : inventory.getOps<sim::SimNetDeclOp>()) {
      if (!relevant.contains(net.getId()))
        continue;
      std::optional<unsigned> w =
          analysis::getSimulationStorageBitWidth(net.getType());
      if (!w || total > UINT64_MAX - *w)
        continue;
      netBases[net.getId()] = total;
      netWidths[net.getId()] = *w;
      total += *w;
    }
    auto find = [&](uint64_t v) {
      parents.try_emplace(v, v);
      uint64_t root = v;
      while (parents.lookup(root) != root)
        root = parents.lookup(root);
      while (parents.lookup(v) != v) {
        uint64_t next = parents.lookup(v);
        parents[v] = root;
        v = next;
      }
      return root;
    };
    llvm::DenseSet<uint64_t> indexedFlat;
    auto connectOp = [&](auto op) {
      auto lhsBase = netBases.find(op.getLhsNetId());
      auto rhsBase = netBases.find(op.getRhsNetId());
      if (lhsBase == netBases.end() || rhsBase == netBases.end())
        return;
      uint64_t lhsW = netWidths.lookup(op.getLhsNetId());
      uint64_t rhsW = netWidths.lookup(op.getRhsNetId());
      for (uint64_t i = 0; i != op.getWidth(); ++i) {
        uint64_t lo = op.getLhsOffset() + i;
        uint64_t ro =
            op.getRhsReversed() ? op.getRhsOffset() - i : op.getRhsOffset() + i;
        if (lo >= lhsW || ro >= rhsW)
          continue;
        uint64_t lf = lhsBase->second + lo;
        uint64_t rf = rhsBase->second + ro;
        if (indexedFlat.insert(lf).second)
          connectedBits.push_back({op.getLhsNetId(), lo});
        if (indexedFlat.insert(rf).second)
          connectedBits.push_back({op.getRhsNetId(), ro});
        uint64_t lr = find(lf), rr = find(rf);
        if (lr != rr)
          parents[std::max(lr, rr)] = std::min(lr, rr);
      }
    };
    for (Operation &decl : inventory) {
      if (auto conn = dyn_cast<sim::SimNetConnectDeclOp>(decl))
        connectOp(conn);
      else if (includeSwitches)
        if (auto pass = dyn_cast<sim::SimPassSwitchDeclOp>(decl))
          connectOp(pass);
    }
    llvm::sort(connectedBits);
    if (netKinds) {
      for (auto [netId, offset] : connectedBits) {
        auto kind = netKinds->lookup(netId);
        if (kind == sim::NetResolutionKind::Supply0 ||
            kind == sim::NetResolutionKind::Supply1)
          if (auto root = getRoot(netId, offset))
            supplyRoots.insert(*root);
      }
    }
  }

  /// True iff every bit in `runs` is statically connected to a supply0/supply1
  /// net (or belongs directly to one).
  bool allBitsSupplyDominated(
      ArrayRef<BitRun> runs,
      const llvm::DenseMap<uint64_t, sim::NetResolutionKind> &netKinds) const {
    for (auto [netId, offset, width] : runs) {
      auto kind = netKinds.lookup(netId);
      if (kind == sim::NetResolutionKind::Supply0 ||
          kind == sim::NetResolutionKind::Supply1)
        continue;
      if (!netBases.contains(netId))
        return false;
      for (uint64_t i = 0; i != width; ++i) {
        auto root = getRoot(netId, offset + i);
        if (!root || !supplyRoots.contains(*root))
          return false;
      }
    }
    return true;
  }

  std::optional<uint64_t> getRoot(uint64_t netId, uint64_t offset) const {
    auto base = netBases.find(netId);
    if (base == netBases.end() || offset >= netWidths.lookup(netId))
      return std::nullopt;
    uint64_t v = base->second + offset;
    auto it = parents.find(v);
    if (it == parents.end())
      return std::nullopt;
    while (it->second != v) {
      v = it->second;
      it = parents.find(v);
    }
    return v;
  }

  void collectRoots(BitRun run, llvm::DenseSet<uint64_t> &roots) const {
    auto [net, offset, width] = run;
    auto it = llvm::lower_bound(connectedBits,
                                std::pair<uint64_t, uint64_t>(net, offset));
    for (; it != connectedBits.end() && it->first == net &&
           it->second < offset + width;
         ++it)
      if (auto root = getRoot(it->first, it->second))
        roots.insert(*root);
  }

  /// True iff any connected component is hit more than once across `runs`
  /// (including two bits of the same run) or by both `runs` and `other`.
  bool hasOverlap(ArrayRef<BitRun> runs, ArrayRef<BitRun> other = {}) const {
    llvm::DenseSet<uint64_t> seen;
    auto visitRange = [&](BitRun run, bool insert) {
      auto [net, offset, width] = run;
      auto it = llvm::lower_bound(connectedBits,
                                  std::pair<uint64_t, uint64_t>(net, offset));
      for (; it != connectedBits.end() && it->first == net &&
             it->second < offset + width;
           ++it) {
        if (auto root = getRoot(it->first, it->second)) {
          if (insert) {
            if (!seen.insert(*root).second)
              return true;
          } else if (seen.contains(*root)) {
            return true;
          }
        }
      }
      return false;
    };
    for (BitRun run : runs)
      if (visitRange(run, /*insert=*/true))
        return true;
    for (BitRun run : other)
      if (visitRange(run, /*insert=*/false))
        return true;
    return false;
  }

  bool sharesComponent(BitRun a, BitRun b) const {
    llvm::DenseSet<uint64_t> roots;
    collectRoots(a, roots);
    if (roots.empty())
      return false;
    auto [net, offset, width] = b;
    auto it = llvm::lower_bound(connectedBits,
                                std::pair<uint64_t, uint64_t>(net, offset));
    for (; it != connectedBits.end() && it->first == net &&
           it->second < offset + width;
         ++it)
      if (auto root = getRoot(it->first, it->second);
          root && roots.contains(*root))
        return true;
    return false;
  }

  llvm::DenseMap<uint64_t, uint64_t> netBases;
  llvm::DenseMap<uint64_t, uint64_t> netWidths;
  llvm::DenseMap<uint64_t, uint64_t> parents;
  SmallVector<std::pair<uint64_t, uint64_t>> connectedBits;
  llvm::DenseSet<uint64_t> supplyRoots;
};
} // namespace

/// A clocking output gives z until it is driven, and where it is driven with z
/// (IEEE 1800-2023 14.16). On plain two-state nets that z reads 0 without a
/// warning; warn on pulled, wired-and, trireg, mixed-strength, switch-joined,
/// or user-defined nets.
static void warnAboutSharedClockingOutputs(Block &inventory) {
  SmallVector<sim::SimDriverDeclOp> outputs;
  for (auto driver : inventory.getOps<sim::SimDriverDeclOp>())
    if (driver.getDebugName().value_or("").ends_with("clocking output"))
      outputs.push_back(driver);
  if (outputs.empty())
    return;
  NetGroups nets(inventory);
  std::optional<BitComponents> bitComponents;
  llvm::DenseMap<uint64_t, SmallVector<sim::SimDriverDeclOp, 2>> drivers;
  for (auto driver : inventory.getOps<sim::SimDriverDeclOp>())
    drivers[nets.getGroup(driver.getNetId())].push_back(driver);
  for (sim::SimDriverDeclOp output : outputs) {
    uint64_t netId = output.getNetId();
    uint64_t group = nets.getGroup(netId);
    if (nets.userNets.contains(netId) || nets.has(group, GroupUser)) {
      emitWarning(output.getLoc())
          << "with --two-state, the resolution function of this net gets 0 "
             "for z";
      continue;
    }
    auto from = output.getDrivenLow(), count = output.getDrivenWidth();
    bool hasTopo = nets.has(group, GroupConnected | GroupSwitch);
    if (hasTopo && !bitComponents)
      bitComponents.emplace(inventory, /*includeSwitches=*/true);
    bool overlaps = hasTopo && from && count &&
                    bitComponents->hasOverlap({BitRun{netId, *from, *count}});
    bool hasDifferentStrength = false, hasPull = false;
    for (sim::SimDriverDeclOp driver : drivers.lookup(group)) {
      if (driver == output)
        continue;
      auto low = driver.getDrivenLow(), width = driver.getDrivenWidth();
      bool hits = !low || !width || !from || !count ||
                  (driver.getNetId() == netId &&
                   (*low < *from + *count && *from < *low + *width)) ||
                  (hasTopo && bitComponents->sharesComponent(
                                  BitRun{netId, *from, *count},
                                  BitRun{driver.getNetId(), *low, *width}));
      if (!hits)
        continue;
      overlaps = true;
      sim::Strength s0 = driver.getStrength0(), s1 = driver.getStrength1();
      if (s0 != sim::Strength::Strong || s1 != sim::Strength::Strong) {
        hasDifferentStrength = true;
        if ((s0 == sim::Strength::HighZ && s1 == sim::Strength::Pull) ||
            (s0 == sim::Strength::Pull && s1 == sim::Strength::HighZ))
          hasPull = true;
      }
    }
    TwoStateNetRule rule = TwoStateNetRule::Plain;
    if (nets.has(group, GroupTri1) || hasPull)
      rule = TwoStateNetRule::Pulled;
    else if (nets.has(group, GroupTriReg))
      rule = TwoStateNetRule::TriReg;
    else if (nets.has(group, GroupWAnd) &&
             (overlaps || nets.has(group, GroupSwitch)))
      rule = TwoStateNetRule::WiredAnd;
    else if (hasDifferentStrength ||
             (nets.has(group, GroupSwitch) && overlaps))
      rule = TwoStateNetRule::Shared;
    if (rule != TwoStateNetRule::Plain)
      emitWarning(output.getLoc())
          << "with --two-state, this clocking output drives "
          << describeTwoStateNet(rule) << " to 0 where it gives z";
  }
}

FailureOr<ContinuousDriverMap> materializeNetTopology(
    SmallVectorImpl<Operation *> &sourceUnits, const PreparedPortAliases &ports,
    ArrayRef<semantic::SVSystemTimingCheckSymbolOp> delayedSignalCopies,
    const llvm::StringMap<Operation *> &semanticSymbols,
    llvm::StringMap<DescriptorInfo> &descriptors,
    const PreparedScopeDeclarations &scopes, HighZMasks &highZMasks,
    OpBuilder &builder, NetNameTopology *names,
    const llvm::DenseSet<uint64_t> *timingPathOutputNets) {
  struct NetRun {
    DescriptorInfo descriptor;
    uint64_t offset;
    uint64_t width;
    std::string path;
    std::optional<uint64_t> nodeId;
    Operation *primitiveTerminalSource = nullptr;
    /// The bits that are driven, as offset and width; null when not known.
    std::optional<std::pair<uint64_t, uint64_t>> reachable =
        std::pair(offset, width);
    /// The expression converts these bits to two states.
    bool toBits = false;
  };
  // The bits of a net, or of the part of one that a modport expression names
  // (IEEE 1800-2023 25.5.4), as a run of bits of the whole net.
  auto appendNetRun = [&](const DescriptorInfo &descriptor, StringRef path,
                          std::optional<uint64_t> nodeId,
                          SmallVectorImpl<NetRun> &runs) {
    std::optional<unsigned> width =
        analysis::getSimulationStorageBitWidth(descriptor.type);
    if (width)
      runs.push_back(
          {descriptor, descriptor.viewOffset, *width, path.str(), nodeId});
    return width.has_value();
  };
  auto appendInterconnectLeaves = [&](StringRef root,
                                      SmallVectorImpl<NetRun> &runs) {
    auto symbol = semanticSymbols.find(root);
    auto net = symbol == semanticSymbols.end()
                   ? semantic::SVNetSymbolOp{}
                   : dyn_cast<semantic::SVNetSymbolOp>(symbol->second);
    auto definitions =
        net ? sim::get<sim::metadata::InterconnectLeaves>(net) : ArrayAttr{};
    if (!definitions) {
      std::string prefix = (root + Twine("[")).str();
      SmallVector<std::pair<StringRef, const DescriptorInfo *>> matches;
      for (const auto &entry : descriptors)
        if (entry.getKey().starts_with(prefix) &&
            entry.second.kind == DescriptorInfo::Kind::Net)
          matches.push_back({entry.getKey(), &entry.second});
      llvm::sort(matches, [](const auto &lhs, const auto &rhs) {
        return lhs.second->id < rhs.second->id;
      });
      for (const auto &[path, descriptor] : matches)
        if (!appendNetRun(*descriptor, path, std::nullopt, runs))
          return false;
      return !matches.empty();
    }
    for (auto definition :
         definitions.getAsRange<sim::InterconnectLeafAttr>()) {
      StringAttr path = definition.getPath();
      auto descriptor = descriptors.find(path.getValue());
      if (descriptor == descriptors.end() ||
          descriptor->second.kind != DescriptorInfo::Kind::Net)
        return false;
      if (!appendNetRun(descriptor->second, path.getValue(), std::nullopt,
                        runs))
        return false;
    }
    return !runs.empty();
  };
  auto constantIndex = [&](Operation *node) -> std::optional<APInt> {
    // Elaboration folds generate-time index arithmetic such as `chain[i+1]`,
    // so a folded spelling names the driven bits as exactly as a literal.
    std::optional<StringRef> spelling = getElaboratedConstantSpelling(node);
    if (!spelling)
      if (auto reference =
              node->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
        if (auto symbol = semanticSymbols.find(reference.getLeafReference());
            symbol != semanticSymbols.end())
          if (auto constant =
                  symbol->second->getAttrOfType<StringAttr>("constant_value"))
            spelling = constant.getValue();
    if (!spelling)
      return std::nullopt;
    auto value = parseConstantIndex(node, *spelling, getSemanticLocation(node));
    return succeeded(value) ? *value : std::nullopt;
  };
  auto totalWidth = [](ArrayRef<NetRun> runs) {
    uint64_t width = 0;
    for (const NetRun &run : runs)
      width += run.width;
    return width;
  };
  // Appends the bits [low, low + width) of `runs`, which start at the LSB, and
  // returns whether all of them exist.
  auto sliceRuns = [](ArrayRef<NetRun> runs, uint64_t low, uint64_t width,
                      SmallVectorImpl<NetRun> &result) {
    size_t before = result.size();
    uint64_t cursor = 0;
    for (const NetRun &run : runs) {
      if (width == 0)
        break;
      if (cursor + run.width <= low) {
        cursor += run.width;
        continue;
      }
      uint64_t inside = low > cursor ? low - cursor : 0;
      uint64_t selected = std::min(width, run.width - inside);
      NetRun &part = result.emplace_back(run);
      part.offset += inside;
      part.width = selected;
      part.reachable = std::pair(part.offset, selected);
      low += selected;
      width -= selected;
      cursor += run.width;
    }
    if (width != 0)
      result.truncate(before);
    return width == 0;
  };
  // An input port in `valueInputPorts` has a variable in place of its net. With
  // `valuePort`, it counts as a net, and is reported there.
  auto isNet = [&](const DescriptorInfo &descriptor, StringRef path,
                   bool *valuePort) {
    if (descriptor.kind == DescriptorInfo::Kind::Net)
      return true;
    if (!valuePort || !ports.valueInputPorts.contains(path))
      return false;
    *valuePort = true;
    return true;
  };
  auto appendLeaf = [&](Operation *expression, SmallVectorImpl<NetRun> &runs,
                        bool *valuePort) {
    auto path = sim::get<sim::metadata::InterconnectLeafPath>(expression);
    if (!path && isa<semantic::SVNamedValueExpressionOp,
                     semantic::SVHierarchicalValueExpressionOp>(expression))
      path = expression->getAttrOfType<StringAttr>("referenced_path");
    if (!path)
      return false;
    auto descriptor = descriptors.find(path.getValue());
    if (descriptor == descriptors.end())
      return appendInterconnectLeaves(path.getValue(), runs);
    if (!isNet(descriptor->second, path.getValue(), valuePort))
      return false;
    std::optional<uint64_t> nodeId;
    if (auto id = expression->getAttrOfType<IntegerAttr>("node_id"))
      nodeId = id.getValue().getZExtValue();
    return appendNetRun(descriptor->second, path.getValue(), nodeId, runs);
  };
  // A connection between nets must map every bit. A driver can also have
  // variables and missing bits among its destinations (11.5.1, 25.5.4).
  auto flattenNetExpr = [&](Operation *expression,
                            SmallVectorImpl<NetRun> &runs, bool driver = false,
                            bool *valuePort = nullptr) -> bool {
    if (!expression)
      return false;
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp>(expression) ||
        sim::has<sim::metadata::InterconnectLeafPath>(expression))
      return appendLeaf(expression, runs, valuePort);
    // Collapsing a port connection would skip evaluation of its index
    // on every change of the source (4.9.1, 23.3.3).
    if (!driver && hasObservableIndexCall(expression))
      return false;
    auto pieces =
        mapExpressionBits(expression, constantIndex, /*storage=*/true);
    if (pieces.empty())
      return false;
    llvm::stable_sort(pieces, [](const BitPiece &lhs, const BitPiece &rhs) {
      return lhs.resultLow < rhs.resultLow;
    });
    for (const BitPiece &piece : pieces) {
      if (!piece.width)
        continue;
      if (piece.kind != BitPiece::Kind::Mapped && !driver)
        return false;
      if (piece.kind == BitPiece::Kind::Missing)
        continue;
      SmallVector<NetRun> operand;
      if (!appendLeaf(piece.operand, operand, valuePort)) {
        if (driver &&
            isa<semantic::SVNamedValueExpressionOp,
                semantic::SVHierarchicalValueExpressionOp>(piece.operand))
          continue;
        return false;
      }
      if (piece.toBits)
        for (NetRun &run : operand)
          run.toBits = true;
      // Interconnect leaves are in declaration order, not packed bit order.
      if (operand.size() > 1 && !operand.front().nodeId) {
        if (piece.low || piece.width != totalWidth(operand))
          return false;
        for (uint64_t copy = 0; copy != piece.count; ++copy)
          llvm::append_range(runs, operand);
        continue;
      }
      for (uint64_t copy = 0; copy != piece.count; ++copy)
        if (!sliceRuns(operand, piece.low, piece.width, runs))
          return false;
    }
    return true;
  };

  std::function<bool(Operation *)> referencesUWireNet;
  referencesUWireNet = [&](Operation *expression) {
    if (!expression)
      return false;
    if (isa<semantic::SVNamedValueExpressionOp,
            semantic::SVHierarchicalValueExpressionOp>(expression)) {
      auto path = expression->getAttrOfType<StringAttr>("referenced_path");
      auto descriptor =
          path ? descriptors.find(path.getValue()) : descriptors.end();
      return descriptor != descriptors.end() &&
             descriptor->second.kind == DescriptorInfo::Kind::Net &&
             descriptor->second.netKind == sim::NetResolutionKind::UWire;
    }
    SmallVector<Operation *> children = getChildren(expression);
    if (isa<semantic::SVAssignmentExpressionOp,
            semantic::SVMemberAccessExpressionOp,
            semantic::SVElementSelectExpressionOp,
            semantic::SVRangeSelectExpressionOp>(expression))
      return !children.empty() && referencesUWireNet(children.front());
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVStreamingConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(expression))
      return llvm::any_of(children, referencesUWireNet);
    return false;
  };

  bool invalid = false;
  auto design =
      dyn_cast<sim::SimDesignOp>(builder.getInsertionBlock()->getParentOp());
  if (!design)
    return failure();
  DenseMap<uint64_t, sim::SimNetDeclOp> netDeclarations;
  for (sim::SimNetDeclOp net : design.getBody().getOps<sim::SimNetDeclOp>())
    netDeclarations[net.getId()] = net;

  // A collapsed port can leave the same pair of bits connected in both
  // directions. Either end gives the same simulated net if its resolution,
  // delay and charge agree (23.3.3.7, Table 23-1).
  auto equivalentEnds = [&](uint64_t lhs, uint64_t rhs) {
    if (lhs == rhs)
      return true;
    auto a = netDeclarations.lookup(lhs);
    auto b = netDeclarations.lookup(rhs);
    auto resolution = [](sim::SimNetDeclOp net) {
      auto kind = net.getResolutionKind();
      return kind == sim::NetResolutionKind::Tri ? sim::NetResolutionKind::Wire
                                                 : kind;
    };
    return a && b && resolution(a) == resolution(b) &&
           a.getNettypeAttr() == b.getNettypeAttr() &&
           a.getChargeStrengthAttr() == b.getChargeStrengthAttr() &&
           a.getPropagationDelaysAttr() == b.getPropagationDelaysAttr() &&
           !sim::has<sim::metadata::RuntimePropagationUnitDelay>(a) &&
           !sim::has<sim::metadata::RuntimePropagationUnitDelay>(b);
  };
  // Keep the net pair ahead of offsets in the sort key. This lets a wide port
  // collapse become one run even when the same declaration connects to
  // several other declarations; sorting by the lhs bit first would interleave
  // those peers and expand every real/vector connection into scalar records.
  using StaticEdgeKey = std::tuple<uint64_t, uint64_t, uint64_t, uint64_t>;
  struct StaticEdgeMetadata {
    uint64_t scopeId;
    std::string provenance;
    Location location;
    bool rhsDominates;
  };
  std::map<StaticEdgeKey, StaticEdgeMetadata> staticEdges;
  auto portDominance = [&](sim::NetResolutionKind internal,
                           sim::NetResolutionKind external) {
    // IEEE 1800-2023 Table 23-1. `tri`, `triand`, and `trior` have already
    // been canonicalized to their functionally identical resolution kinds.
    bool internalDominates = false;
    bool warn = false;
    switch (internal) {
    case sim::NetResolutionKind::Wire:
    case sim::NetResolutionKind::Tri:
      break;
    case sim::NetResolutionKind::WAnd:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri;
      warn = external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::TriReg ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::Tri1 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::WOr:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::TriReg ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::Tri1 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::Tri0:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri ||
                          external == sim::NetResolutionKind::TriReg;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::Tri1 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::Tri1:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri ||
                          external == sim::NetResolutionKind::TriReg;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::UWire;
      break;
    case sim::NetResolutionKind::UWire:
      internalDominates = external != sim::NetResolutionKind::UWire &&
                          external != sim::NetResolutionKind::Supply0 &&
                          external != sim::NetResolutionKind::Supply1;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::TriReg ||
             external == sim::NetResolutionKind::Tri0 ||
             external == sim::NetResolutionKind::Tri1;
      break;
    case sim::NetResolutionKind::Supply0:
      internalDominates = external != sim::NetResolutionKind::Supply0 &&
                          external != sim::NetResolutionKind::Supply1;
      warn = external == sim::NetResolutionKind::Supply1;
      break;
    case sim::NetResolutionKind::Supply1:
      internalDominates = external != sim::NetResolutionKind::Supply0 &&
                          external != sim::NetResolutionKind::Supply1;
      warn = external == sim::NetResolutionKind::Supply0;
      break;
    case sim::NetResolutionKind::TriReg:
      internalDominates = external == sim::NetResolutionKind::Wire ||
                          external == sim::NetResolutionKind::Tri;
      warn = external == sim::NetResolutionKind::WAnd ||
             external == sim::NetResolutionKind::WOr ||
             external == sim::NetResolutionKind::UWire;
      break;
    }
    return std::pair(!internalDominates, warn);
  };
  // `source` is the port connection or alias that joins `lhs` to `rhs`; only
  // an inout port may leave bits of either side unjoined.
  auto appendStaticConnections =
      [&](Operation *source, StringRef provenance, bool allowPartial,
          ArrayRef<NetRun> lhs, ArrayRef<NetRun> rhs) -> std::optional<bool> {
    size_t lhsIndex = 0, rhsIndex = 0;
    uint64_t lhsConsumed = 0, rhsConsumed = 0;
    bool emittedNetTypeWarning = false;
    while (lhsIndex != lhs.size() && rhsIndex != rhs.size()) {
      const NetRun &left = lhs[lhsIndex];
      const NetRun &right = rhs[rhsIndex];
      uint64_t width =
          std::min(left.width - lhsConsumed, right.width - rhsConsumed);
      uint64_t leftOffset = left.offset + lhsConsumed;
      uint64_t rightOffset = right.offset + rhsConsumed;
      if (names)
        names->joins.push_back(
            {{left.path, leftOffset}, {right.path, rightOffset}, width});
      for (uint64_t bit = 0; bit != width; ++bit) {
        StaticEdgeKey edge{left.descriptor.id, right.descriptor.id,
                           leftOffset + bit, rightOffset + bit};
        StaticEdgeKey reverse{right.descriptor.id, left.descriptor.id,
                              rightOffset + bit, leftOffset + bit};
        // IEEE 1800-2023 Table 23-1. `left` is the internal endpoint and
        // `right` is the external actual here.
        auto [rhsDominates, warn] =
            portDominance(left.descriptor.netKind, right.descriptor.netKind);
        if (warn && !emittedNetTypeWarning) {
          emitWarning(getSemanticLocation(source))
              << "port connects dissimilar net types (IEEE 1800-2023 23.3.3.7)";
          emittedNetTypeWarning = true;
        }
        if (reverse < edge) {
          edge = reverse;
          rhsDominates = !rhsDominates;
        }
        if (std::get<0>(edge) == std::get<1>(edge) &&
            std::get<2>(edge) == std::get<3>(edge))
          continue;
        StaticEdgeMetadata metadata{scopes.lookup(source), provenance.str(),
                                    getSemanticLocation(source), rhsDominates};
        auto [found, inserted] = staticEdges.try_emplace(edge, metadata);
        if (!inserted && found->second.rhsDominates != metadata.rhsDominates &&
            !equivalentEnds(left.descriptor.id, right.descriptor.id)) {
          emitError(getSemanticLocation(source))
              << "static net connection has conflicting dominating sides";
          invalid = true;
          return std::nullopt;
        }
        if (!inserted &&
            std::tie(metadata.scopeId, metadata.provenance, rhsDominates) <
                std::tie(found->second.scopeId, found->second.provenance,
                         found->second.rhsDominates))
          found->second = std::move(metadata);
      }
      lhsConsumed += width;
      rhsConsumed += width;
      if (lhsConsumed == left.width) {
        ++lhsIndex;
        lhsConsumed = 0;
      }
      if (rhsConsumed == right.width) {
        ++rhsIndex;
        rhsConsumed = 0;
      }
    }
    bool fullyMerged = lhsIndex == lhs.size() && rhsIndex == rhs.size();
    if (!fullyMerged && !allowPartial) {
      emitError(getSemanticLocation(source))
          << "static net connection has incompatible endpoint widths";
      invalid = true;
      return std::nullopt;
    }
    return fullyMerged;
  };

  // The leaves of an interconnect array are separate nets (IEEE 1800-2023
  // 6.6.8), so an unpacked-array net connected to them pairs element by
  // element (23.3.3) instead of across its padded storage.
  std::function<void(const NetRun &, Type, uint64_t, SmallVectorImpl<NetRun> &)>
      appendElementRuns;
  appendElementRuns = [&](const NetRun &run, Type type, uint64_t offset,
                          SmallVectorImpl<NetRun> &runs) {
    if (auto array = dyn_cast<sim::UnpackedArrayType>(type)) {
      for (unsigned ordinal = 0, count = sim::getAggregateNumElements(array);
           ordinal != count; ++ordinal)
        if (auto subelement =
                sim::getAggregateProvenanceSubelement(array, ordinal))
          appendElementRuns(run, sim::getAggregateElementType(array, ordinal),
                            offset + subelement->first, runs);
      return;
    }
    NetRun element = run;
    element.offset = offset;
    element.width = analysis::getSimulationStorageBitWidth(type).value_or(0);
    runs.push_back(std::move(element));
  };
  auto splitUnpackedArrayRuns = [&](SmallVectorImpl<NetRun> &runs) {
    SmallVector<NetRun> split;
    for (const NetRun &run : runs) {
      std::optional<unsigned> width =
          analysis::getSimulationStorageBitWidth(run.descriptor.type);
      if (isa<sim::UnpackedArrayType>(run.descriptor.type) &&
          run.offset == run.descriptor.viewOffset && width &&
          run.width == *width)
        appendElementRuns(run, run.descriptor.type, run.offset, split);
      else
        split.push_back(run);
    }
    runs.assign(split.begin(), split.end());
  };

  // Static connections share the bits of the two nets. An input assignment
  // must convert between two and four states, including an intermediate
  // cast to bit that turns X and Z into zero (6.11.2, 23.3.3).
  auto convertsInput = [](ArrayRef<NetRun> lhs, ArrayRef<NetRun> rhs) {
    uint64_t leftStart = 0, rightStart = 0;
    while (!lhs.empty() && !rhs.empty()) {
      const auto &left = lhs.front();
      const auto &right = rhs.front();
      Type a = left.descriptor.rootType, b = right.descriptor.rootType;
      if (left.toBits || right.toBits ||
          (a != b &&
           sim::containsFourStateLeaf(a) != sim::containsFourStateLeaf(b)))
        return true;
      uint64_t leftEnd = leftStart + left.width;
      uint64_t rightEnd = rightStart + right.width;
      if (leftEnd <= rightEnd) {
        leftStart = leftEnd;
        lhs = lhs.drop_front();
      }
      if (rightEnd <= leftEnd) {
        rightStart = rightEnd;
        rhs = rhs.drop_front();
      }
    }
    return false;
  };

  uint64_t nextPassSwitchId = 0;
  for (auto connection : ports.connections) {
    StringRef internalPath = connection.getInternalPath().value_or(StringRef{});
    // The port is the variable it connects to.
    if (connection.getDirection() == semantic::SVArgumentDirection::Ref ||
        ports.refViews.contains(internalPath))
      continue;
    auto internalDescriptor = descriptors.find(internalPath);
    SmallVector<NetRun> implicitInternalLeaves;
    bool hasImplicitInternalLeaves =
        internalDescriptor == descriptors.end() &&
        appendInterconnectLeaves(internalPath, implicitInternalLeaves);
    if (internalDescriptor == descriptors.end() && !hasImplicitInternalLeaves) {
      if (connection.getInterfaceInstanceSymbol() ||
          isa<semantic::UntypedType, semantic::VoidType>(
              connection.getFormalType()))
        continue;
      emitError(getSemanticLocation(connection))
          << "port internal endpoint has no flattened descriptor";
      invalid = true;
      continue;
    }
    Operation *actual = getPortActualLValue(connection);
    if (!actual) {
      if (connection.getUnconnectedDriveValue())
        sourceUnits.push_back(connection);
      continue;
    }

    SmallVector<NetRun> lhs, rhs;
    Operation *internalExpression =
        getSingleRegionRoot(connection.getInternal());
    bool internalNet = false, valuePort = false;
    if (internalExpression) {
      internalNet =
          flattenNetExpr(internalExpression, lhs, /*driver=*/false, &valuePort);
    } else if (hasImplicitInternalLeaves) {
      lhs = std::move(implicitInternalLeaves);
      internalNet = true;
    } else if (internalDescriptor != descriptors.end() &&
               isNet(internalDescriptor->second, internalPath, &valuePort)) {
      internalNet = appendNetRun(internalDescriptor->second, internalPath,
                                 std::nullopt, lhs);
    }
    Operation *staticActual = actual;
    if (connection.getDirection() == semantic::SVArgumentDirection::InOut) {
      auto conversion = dyn_cast<semantic::SVConversionExpressionOp>(actual);
      auto implicit = conversion
                          ? conversion->getAttrOfType<BoolAttr>("is_implicit")
                          : BoolAttr{};
      if (conversion && implicit && implicit.getValue()) {
        SmallVector<Operation *> converted = getChildren(conversion);
        if (converted.size() == 1) {
          FailureOr<Type> source =
              queryNormalizedSemanticType(converted.front());
          FailureOr<Type> target = queryNormalizedSemanticType(conversion);
          Type sourceScalar =
              succeeded(source) ? sim::getPackedScalarType(*source) : Type{};
          Type targetScalar =
              succeeded(target) ? sim::getPackedScalarType(*target) : Type{};
          // Port coercion can leave an assignment-sized wrapper around an
          // otherwise direct net actual. For the non-strength-reducing
          // transistor connection required by 23.3.3, only the overlapping
          // low bits are merged; an extension or truncation is not an
          // executable conversion. Limit this peel to representation-equal
          // two-state or four-state packed scalars.
          if ((isa<IntegerType>(sourceScalar) &&
               isa<IntegerType>(targetScalar)) ||
              (isa<sim::LogicType>(sourceScalar) &&
               isa<sim::LogicType>(targetScalar)))
            staticActual = converted.front();
        }
      }
    }
    bool actualNet =
        flattenNetExpr(staticActual, rhs, /*driver=*/false, &valuePort);
    bool hasUWireSide =
        (internalDescriptor != descriptors.end() &&
         internalDescriptor->second.kind == DescriptorInfo::Kind::Net &&
         internalDescriptor->second.netKind == sim::NetResolutionKind::UWire) ||
        referencesUWireNet(actual);
    // IEEE 1800-2023 32.4.4: an interconnect delay separates the load port's net
    // from the net that drives it, so the connection drives the port's net and
    // does not collapse with it (23.3.3.7).
    // A selected isolation connection retains an executable output actor
    // even if both endpoints are nets (IEEE 1801-2018 9.8).
    bool isolated = ports.isolationConnections.contains(connection);
    const bool interconnect = connection->hasAttr("sdf_interconnect");
    // Two nets that are connected can be one net (23.3.3.7), and then their
    // connection has no process. In some modes it has one, since a net is a
    // variable here or a value needs a conversion. That process takes no seed,
    // so that the others draw the same values in all modes (18.14.1).
    if (internalNet && actualNet && !isolated && !interconnect)
      schedule::set<schedule::Field::DetachedRandom>(connection,
                                                     builder.getUnitAttr());
    if (valuePort)
      internalNet = actualNet = false;
    if (interconnect && names && actualNet) {
      uint64_t low = 0;
      for (const NetRun &run : rhs) {
        names->loads.push_back(
            {connection, low, {run.path, run.offset}, run.width});
        low += run.width;
      }
    }
    if (internalNet && actualNet && !isolated) {
      if (!interconnect && totalWidth(lhs) != totalWidth(rhs)) {
        splitUnpackedArrayRuns(lhs);
        splitUnpackedArrayRuns(rhs);
      }
      if (connection.getDirection() == semantic::SVArgumentDirection::In &&
          convertsInput(lhs, rhs))
        actualNet = false;
    }
    // A connection between nets carries the resolved strength, including
    // changes of strength alone. Put a directed edge inside the load's path
    // so its delay can change without adding a strong driver (32.3, 32.4.4).
    if (interconnect && names && internalNet && actualNet && !isolated &&
        lhs.size() == 1 && totalWidth(lhs) == totalWidth(rhs) &&
        sim::getPackedWidth(lhs.front().descriptor.type) &&
        llvm::all_of(rhs, [&](const NetRun &run) {
          Type source = sim::getPackedScalarType(run.descriptor.type);
          Type target = sim::getPackedScalarType(lhs.front().descriptor.type);
          return source && target &&
                 isa<sim::LogicType>(source) == isa<sim::LogicType>(target);
        })) {
      const NetRun &load = lhs.front();
      uint64_t offset = load.offset;
      for (const NetRun &run : rhs) {
        uint64_t id = nextPassSwitchId++;
        auto pass = sim::SimPassSwitchDeclOp::create(
            builder, getSemanticLocation(connection), id,
            scopes.lookup(connection), load.descriptor.id, offset,
            run.descriptor.id, run.offset, run.width, false);
        pass->setAttr("directed", builder.getBoolAttr(true));
        names->terminals.push_back({{load.path, offset},
                                    run.width,
                                    id + 1,
                                    /*drives=*/true,
                                    /*reads=*/false,
                                    /*module=*/nullptr,
                                    connection});
        offset += run.width;
      }
      continue;
    }
    if (internalNet && actualNet && !isolated && !interconnect) {
      std::optional<bool> fullyMerged = appendStaticConnections(
          connection,
          semantic::stringifySVPortConnectionKind(connection.getProvenance()),
          connection.getDirection() == semantic::SVArgumentDirection::InOut,
          lhs, rhs);
      if (fullyMerged && !*fullyMerged && hasUWireSide)
        emitWarning(getSemanticLocation(connection))
            << "uwire port connection was not fully merged into a single "
               "simulated net";
      continue;
    }
    if (connection.getDirection() == semantic::SVArgumentDirection::InOut) {
      emitError(getSemanticLocation(connection))
          << "inout port requires a representation-compatible static net "
             "connection";
      invalid = true;
      continue;
    }
    if (hasUWireSide && !isolated)
      emitWarning(getSemanticLocation(connection))
          << "uwire port connection was not fully merged into a single "
             "simulated net";
    sourceUnits.push_back(connection);
  }

  if (names)
    for (const auto &[lhs, rhs] : ports.wholeNetAliases)
      if (auto net = descriptors.find(lhs); net != descriptors.end())
        if (auto width =
                analysis::getSimulationStorageBitWidth(net->second.type))
          names->joins.push_back({{lhs, 0}, {rhs, 0}, *width});

  // IEEE 1800-2023 10.11: the members of an alias share the physical nets of
  // their bits. Join every member to the first one bit by bit; the overlay
  // follows packed-union rules, so both sides count from their LSB.
  for (auto alias : ports.partialNetAliases) {
    SmallVector<Operation *> members = getChildren(alias);
    SmallVector<NetRun> first;
    if (members.size() < 2 || !flattenNetExpr(members.front(), first)) {
      emitError(getSemanticLocation(alias))
          << "net alias member is not a static net selection";
      invalid = true;
      continue;
    }
    for (Operation *member : ArrayRef(members).drop_front()) {
      SmallVector<NetRun> runs;
      if (!flattenNetExpr(member, runs) ||
          totalWidth(runs) != totalWidth(first)) {
        emitError(getSemanticLocation(member))
            << "net alias member is not a static net selection of the same "
               "width";
        invalid = true;
        break;
      }
      if (!appendStaticConnections(alias, "alias", /*allowPartial=*/false,
                                   first, runs))
        break;
    }
  }

  // IEEE 1800-2023 31.9.4: a delayed reference or data signal that carries no
  // delay is a copy of the original, so it shares that signal's net.
  for (semantic::SVSystemTimingCheckSymbolOp check : delayedSignalCopies) {
    auto children = check->getAttrOfType<DenseI64ArrayAttr>(
        "timing_check_arg_expression_children");
    SmallVector<Operation *> roots = getChildren(check);
    for (auto [original, delayed] : {std::pair{0u, 7u}, std::pair{1u, 8u}}) {
      if (!children || delayed >= children.size() ||
          children[original] < 0 || children[delayed] < 0)
        continue;
      SmallVector<NetRun> first, copy;
      // Slang binds a delayed signal as the output of the check, so it arrives
      // as the left side of an assignment.
      Operation *delayedRoot = roots[children[delayed]];
      if (isa<semantic::SVAssignmentExpressionOp>(delayedRoot))
        delayedRoot = getChildren(delayedRoot).front();
      bool a = flattenNetExpr(roots[children[original]], first);
      bool b = flattenNetExpr(delayedRoot, copy);
      if (!a || !b ||
          totalWidth(first) != totalWidth(copy)) {
        emitError(getSemanticLocation(check))
            << "IEEE 1800-2023 31.9.4 delayed signal must be a net of the "
               "same width as its original";
        invalid = true;
        break;
      }
      if (!appendStaticConnections(check, "alias", /*allowPartial=*/false,
                                   first, copy))
        break;
    }
  }

  // IEEE 1800-2023 28.8 and 28.12: a tran-family channel is
  // electrical topology, not two continuously evaluated feedback processes.
  // Preserve the terminal nets as distinct nodes so terminal-local strength
  // and driver introspection remain observable.
  llvm::DenseMap<Operation *, SmallVector<Operation *>> passArrayMembers;
  for (Operation *unit : sourceUnits)
    if (isPassSwitch(unit))
      if (Operation *parent = unit->getParentOp();
          isa_and_nonnull<semantic::SVInstanceArraySymbolOp>(parent))
        passArrayMembers[parent].push_back(unit);
  // IEEE 1800-2023 28.3.6: a control of one bit controls every element of an
  // array, and one of a bit per element gives each its own.
  llvm::DenseMap<Operation *, bool> sharedArrayControls;
  auto hasSharedArrayControl = [&](Operation *array,
                                   ArrayRef<Operation *> members) {
    auto [entry, inserted] = sharedArrayControls.try_emplace(array, false);
    if (inserted) {
      auto control = [](Operation *member) -> Operation * {
        SmallVector<Operation *> roots = getChildren(member);
        llvm::erase_if(roots, [](Operation *root) {
          return isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
              root);
        });
        return roots.size() == 3 ? roots.back() : nullptr;
      };
      Operation *first = control(members.front());
      entry->second =
          first && llvm::all_of(members.drop_front(), [&](Operation *member) {
            Operation *other = control(member);
            return other && isSameSourceExpression(first, other);
          });
    }
    return entry->second;
  };
  llvm::DenseMap<Operation *, uint64_t> sharedArrayControlGroups;
  std::set<
      std::tuple<Operation *, uint64_t, uint64_t, uint64_t, uint64_t, uint64_t>>
      sharedArrayEdges;
  SmallVector<Operation *> executableUnits;
  executableUnits.reserve(sourceUnits.size());
  for (Operation *unit : sourceUnits) {
    auto primitive = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
    auto isDelay = [](Operation *operation) {
      return isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
          operation);
    };
    auto getTerminals = [&]() {
      SmallVector<Operation *> terminals = getChildren(unit);
      llvm::erase_if(terminals, isDelay);
      return terminals;
    };
    bool runtimeDelay = primitive && getRuntimePropagationDelay(unit);
    auto name = primitive
                    ? primitive->getAttrOfType<StringAttr>("primitive_name")
                    : StringAttr{};
    bool controlled = isControlledPassSwitch(unit);
    bool topologyMos = false;
    if (isMosSwitch(unit)) {
      SmallVector<Operation *> roots = getTerminals();
      bool complementary =
          name && (name.getValue() == "cmos" || name.getValue() == "rcmos");
      if (roots.size() == (complementary ? 4u : 3u)) {
        auto output = dyn_cast<semantic::SVAssignmentExpressionOp>(roots[0]);
        SmallVector<Operation *> outputChildren =
            output ? getChildren(output) : SmallVector<Operation *>{};
        SmallVector<NetRun> outputRuns, sourceRuns;
        topologyMos = !outputChildren.empty() &&
                      flattenNetExpr(outputChildren.front(), outputRuns) &&
                      flattenNetExpr(roots[1], sourceRuns);
      }
    }
    controlled |= topologyMos;
    bool resistive =
        name && (name.getValue() == "rtran" || name.getValue() == "rtranif0" ||
                 name.getValue() == "rtranif1" ||
                 (topologyMos &&
                  (name.getValue() == "rnmos" || name.getValue() == "rpmos" ||
                   name.getValue() == "rcmos")));
    if (!name || (name.getValue() != "tran" && !resistive && !controlled &&
                  !topologyMos)) {
      executableUnits.push_back(unit);
      continue;
    }
    if (auto delays = primitive.getDelayFs()) {
      if (topologyMos) {
        if (delays->empty() || delays->size() > 3) {
          emitError(getSemanticLocation(unit))
              << "MOS/CMOS propagation delay must contain one to three values";
          invalid = true;
          continue;
        }
      }
      if (!topologyMos && !controlled) {
        emitError(getSemanticLocation(unit))
            << "tran and rtran primitives cannot have delays";
        invalid = true;
        continue;
      }
      if (!topologyMos && (delays->empty() || delays->size() > 2)) {
        emitError(getSemanticLocation(unit))
            << "controlled pass-switch delay must contain one or two values";
        invalid = true;
        continue;
      }
    }
    SmallVector<Operation *> roots = getTerminals();
    SmallVector<NetRun> terminals[2];
    bool invalidTerminal = false;
    bool complementaryMos = topologyMos && (name.getValue() == "cmos" ||
                                            name.getValue() == "rcmos");
    if (roots.size() !=
        (topologyMos ? (complementaryMos ? 4u : 3u) : (controlled ? 3u : 2u))) {
      emitError(getSemanticLocation(unit))
          << "tran-family primitive requires two terminals"
          << (controlled ? " and one control" : "");
      invalid = true;
      continue;
    }
    for (unsigned terminal = 0; terminal != 2; ++terminal) {
      Operation *expression = roots[terminal];
      // Slang represents every bidirectional tran-family connection as an
      // assignment-shaped port expression with an empty RHS.  Older imports
      // wrapped only the first terminal, so accepting the wrapper on one side
      // alone makes otherwise ordinary `tran(a, b)` depend on frontend
      // version and terminal order.
      if (auto assignment =
              dyn_cast<semantic::SVAssignmentExpressionOp>(expression)) {
        SmallVector<Operation *> children = getChildren(assignment);
        expression = children.empty() ? nullptr : children.front();
      }
      if (!expression || !flattenNetExpr(expression, terminals[terminal])) {
        emitError(getSemanticLocation(roots[terminal]))
            << (topologyMos ? "MOS source and output terminals"
                            : "tran/rtran terminal")
            << " must be a statically selected net";
        invalid = true;
        invalidTerminal = true;
        break;
      }
    }
    if (invalidTerminal)
      continue;

    // IEEE 1800-2023 28.2 primitive arrays arrive from Slang as one elaborated
    // child per element, with a vector control already reduced to the bit of
    // the element. Preserve every child edge (a scalar terminal may
    // intentionally make parallel devices), but publish a control that all
    // elements share as one frozen runtime group and one executable process.
    ArrayRef<Operation *> arrayMembers;
    size_t arrayOrdinal = 0;
    Operation *arrayParent = nullptr;
    if (Operation *parent = unit->getParentOp()) {
      auto array = passArrayMembers.find(parent);
      if (array != passArrayMembers.end()) {
        arrayParent = parent;
        arrayMembers = array->second;
        auto member = llvm::find(arrayMembers, unit);
        if (member != arrayMembers.end())
          arrayOrdinal = static_cast<size_t>(member - arrayMembers.begin());
      }
    }
    bool sharedArrayControl = controlled && !topologyMos && arrayParent &&
                              hasSharedArrayControl(arrayParent, arrayMembers);

    // Some Slang primitive-array forms expose an already-selected scalar
    // terminal on each child, while controlled forms can retain the complete
    // vector expression.  Normalize the latter to this child's distributed
    // slice.  A scalar remains repeated on every array element.
    if (!arrayMembers.empty()) {
      // The members come from the lowest index on. The element of the right
      // index of the range takes the least significant bit (28.3.6).
      auto range = cast<semantic::SVInstanceArraySymbolOp>(arrayParent)
                       .getArrayRangeAttr();
      const bool ascending = range && range.size() == 2 && range[0] < range[1];
      const size_t position =
          ascending ? arrayMembers.size() - 1 - arrayOrdinal : arrayOrdinal;
      for (unsigned terminal = 0; terminal != 2; ++terminal) {
        uint64_t width = totalWidth(terminals[terminal]);
        if (width == 1)
          continue;
        if (width != arrayMembers.size()) {
          emitError(getSemanticLocation(roots[terminal]))
              << "tran/rtran terminal width differs from its instance-array "
                 "size";
          invalid = true;
          invalidTerminal = true;
          break;
        }
        SmallVector<NetRun> selected;
        if (!sliceRuns(terminals[terminal], position, 1, selected)) {
          emitError(getSemanticLocation(roots[terminal]))
              << "could not distribute tran/rtran array terminal";
          invalid = true;
          invalidTerminal = true;
          break;
        }
        terminals[terminal] = std::move(selected);
      }
      if (invalidTerminal)
        continue;
    }
    // A switch that cannot conduct contributes no competing source to
    // an INTERCONNECT (28.8, 32.4.4). Its runtime control is unchanged.
    bool canConduct = true;
    if (names && controlled && !topologyMos && arrayMembers.empty())
      if (auto enable = getConstantIndex(roots.back()))
        canConduct = (*enable)[0] == name.getValue().ends_with("1");
    std::optional<uint64_t> controlGroup;
    if (sharedArrayControl)
      if (auto group = sharedArrayControlGroups.find(arrayParent);
          group != sharedArrayControlGroups.end())
        controlGroup = group->second;

    size_t lhsIndex = 0, rhsIndex = 0;
    uint64_t lhsConsumed = 0, rhsConsumed = 0;
    SmallVector<int64_t> passSwitchIds;
    while (lhsIndex != terminals[0].size() && rhsIndex != terminals[1].size()) {
      const NetRun &lhs = terminals[0][lhsIndex];
      const NetRun &rhs = terminals[1][rhsIndex];
      uint64_t width =
          std::min(lhs.width - lhsConsumed, rhs.width - rhsConsumed);
      if (sharedArrayControl) {
        auto edge = std::make_tuple(arrayParent, lhs.descriptor.id,
                                    lhs.offset + lhsConsumed, rhs.descriptor.id,
                                    rhs.offset + rhsConsumed, width);
        if (!sharedArrayEdges.insert(edge).second)
          // Parallel scalar-terminal array elements must retain distinct
          // pass IDs for validation and driver introspection.  Their one
          // executable control process publishes each ID; the common vector
          // case still takes the single grouped fast path.
          controlGroup.reset();
      }
      uint64_t passSwitchId = nextPassSwitchId++;
      if (!controlGroup)
        controlGroup = passSwitchId;
      auto pass = sim::SimPassSwitchDeclOp::create(
          builder, getSemanticLocation(unit), passSwitchId, scopes.lookup(unit),
          lhs.descriptor.id, lhs.offset + lhsConsumed, rhs.descriptor.id,
          rhs.offset + rhsConsumed, width, false);
      if (resistive)
        pass->setAttr("resistive", builder.getBoolAttr(true));
      if (topologyMos)
        pass->setAttr("directed", builder.getBoolAttr(true));
      if (topologyMos)
        if (auto delays = primitive.getDelayFs();
            runtimeDelay || (delays && llvm::any_of(*delays, [](int64_t delay) {
              return delay != 0;
            })))
          pass->setAttr("delayed", builder.getBoolAttr(true));
      if (controlled) {
        pass->setAttr("controlled", builder.getBoolAttr(true));
        pass->setAttr("control_group",
                      builder.getI64IntegerAttr(*controlGroup));
      }
      if (names) {
        Operation *module =
            unit->getParentOfType<semantic::SVInstanceBodySymbolOp>();
        uint64_t control = (controlled ? *controlGroup : passSwitchId) + 1;
        names->terminals.push_back({{lhs.path, lhs.offset + lhsConsumed},
                                    width,
                                    control,
                                    /*drives=*/canConduct,
                                    /*reads=*/!topologyMos,
                                    module});
        // A MOS switch has its output on the left.
        names->terminals.push_back({{rhs.path, rhs.offset + rhsConsumed},
                                    width,
                                    control,
                                    /*drives=*/canConduct && !topologyMos,
                                    /*reads=*/true,
                                    module});
      }
      lhsConsumed += width;
      rhsConsumed += width;
      if (lhsConsumed == lhs.width) {
        ++lhsIndex;
        lhsConsumed = 0;
      }
      if (rhsConsumed == rhs.width) {
        ++rhsIndex;
        rhsConsumed = 0;
      }
    }
    if (lhsIndex != terminals[0].size() || rhsIndex != terminals[1].size()) {
      emitError(getSemanticLocation(unit))
          << "tran/rtran terminals have incompatible widths";
      invalid = true;
    }
    if (controlled) {
      if (controlGroup) {
        if (sharedArrayControl)
          sharedArrayControlGroups.try_emplace(arrayParent, *controlGroup);
        passSwitchIds.push_back(static_cast<int64_t>(*controlGroup));
      }
      if (sharedArrayControl) {
        Operation *representative = arrayMembers.front();
        SmallVector<int64_t> representativeIds;
        if (auto existing =
                sim::get<sim::metadata::PassSwitchIds>(representative))
          llvm::append_range(representativeIds, existing.asArrayRef());
        for (int64_t id : passSwitchIds)
          if (!llvm::is_contained(representativeIds, id))
            representativeIds.push_back(id);
        sim::set<sim::metadata::PassSwitchIds>(
            representative, builder.getDenseI64ArrayAttr(representativeIds));
        if (arrayOrdinal == 0)
          executableUnits.push_back(representative);
      } else {
        DenseI64ArrayAttr ids = builder.getDenseI64ArrayAttr(passSwitchIds);
        if (topologyMos)
          sim::set<sim::metadata::MosTopologyIds>(unit, ids);
        else
          sim::set<sim::metadata::PassSwitchIds>(unit, ids);
        executableUnits.push_back(unit);
      }
    }
  }
  sourceUnits.clear();
  llvm::append_range(sourceUnits, executableUnits);
  if (invalid)
    return failure();

  uint64_t nextConnectionId = 0;
  for (auto edge = staticEdges.begin(); edge != staticEdges.end();) {
    auto [lhsNet, rhsNet, lhsOffset, rhsOffset] = edge->first;
    const StaticEdgeMetadata metadata = edge->second;
    uint64_t width = 1;
    int direction = 0;
    auto next = std::next(edge);
    while (next != staticEdges.end()) {
      auto [nextLhsNet, nextRhsNet, nextLhsOffset, nextRhsOffset] = next->first;
      if (next->second.scopeId != metadata.scopeId ||
          next->second.provenance != metadata.provenance ||
          next->second.rhsDominates != metadata.rhsDominates ||
          nextLhsNet != lhsNet || nextRhsNet != rhsNet ||
          nextLhsOffset != lhsOffset + width)
        break;
      int candidateDirection = 0;
      if (nextRhsOffset == rhsOffset + width)
        candidateDirection = 1;
      else if (rhsOffset >= width && nextRhsOffset == rhsOffset - width)
        candidateDirection = -1;
      if (candidateDirection == 0 ||
          (direction != 0 && candidateDirection != direction))
        break;
      direction = candidateDirection;
      ++width;
      ++next;
    }
    sim::SimNetConnectDeclOp::create(
        builder, metadata.location, nextConnectionId++, metadata.scopeId,
        lhsNet, lhsOffset, rhsNet, rhsOffset, width, direction < 0,
        builder.getStringAttr(metadata.provenance),
        builder.getBoolAttr(metadata.rhsDominates));
    edge = next;
  }

  // Preserve the external/internal direction long enough to apply the LRM
  // 23.3.3.7 dominating net's delay to every declaration participating in
  // the collapsed simulated net. Mixed vector components use one encoded
  // triple per bit; an all--1 triple denotes a bit with no net delay.
  analysis::NetConnectivityAnalysis connectivity(design);
  using DelayTriple = std::array<int64_t, 3>;
  auto declaredDelay = [&](analysis::NetBit bit) -> std::optional<DelayTriple> {
    auto found = netDeclarations.find(bit.net);
    if (found == netDeclarations.end())
      return std::nullopt;
    auto delays =
        found->second->getAttrOfType<DenseI64ArrayAttr>("propagation_delays");
    if (!delays)
      return std::nullopt;
    ArrayRef<int64_t> values = delays.asArrayRef();
    size_t index = values.size() == 3 ? 0 : static_cast<size_t>(bit.offset) * 3;
    if (index + 3 > values.size() || values[index] == -1)
      return std::nullopt;
    return DelayTriple{values[index], values[index + 1], values[index + 2]};
  };
  auto delayEvaluator = [&](analysis::NetBit bit) -> std::optional<uint64_t> {
    auto found = netDeclarations.find(bit.net);
    if (found != netDeclarations.end() &&
        sim::has<sim::metadata::RuntimePropagationUnitDelay>(found->second))
      return bit.net;
    return std::nullopt;
  };
  // An unpacked array of nets has a delay on every bit of its elements too
  // (10.3.3). It can be large, so look at its bits only if there are delays.
  bool delayedNets = llvm::any_of(netDeclarations, [](const auto &entry) {
    return static_cast<bool>(
        sim::SimNetDeclOp(entry.second).getPropagationDelays());
  });
  DenseMap<uint64_t, SmallVector<std::optional<DelayTriple>>> effectiveDelays;
  llvm::DenseSet<uint64_t> runtimeDelays;
  SmallVector<uint64_t> orderedNetIds;
  orderedNetIds.reserve(netDeclarations.size());
  for (const auto &entry : netDeclarations)
    orderedNetIds.push_back(entry.first);
  llvm::sort(orderedNetIds);
  for (uint64_t netId : orderedNetIds) {
    sim::SimNetDeclOp declaration = netDeclarations.lookup(netId);
    std::optional<unsigned> width = sim::getPackedWidth(declaration.getType());
    if (!width && delayedNets &&
        isa<sim::UnpackedArrayType, sim::UnpackedStructType>(
            declaration.getType()))
      width = analysis::getSimulationStorageBitWidth(declaration.getType());
    if (!width)
      continue;
    effectiveDelays[netId].resize(*width);
    for (uint64_t bit = 0; bit != *width; ++bit) {
      ArrayRef<analysis::NetBit> component =
          connectivity.getComponent({netId, bit});
      bool componentHasDelay =
          llvm::any_of(component, [&](analysis::NetBit member) {
            return declaredDelay(member).has_value();
          });
      analysis::NetDominance dominance =
          connectivity.getDominance({netId, bit});
      ArrayRef<analysis::NetBit> dominatingBits =
          connectivity.getDominatingBits({netId, bit});
      if (componentHasDelay &&
          (dominance.kind == analysis::NetDominanceKind::Incomplete ||
           dominatingBits.empty())) {
        declaration.emitError(
            dominance.kind == analysis::NetDominanceKind::Incomplete
                ? "delayed collapsed net is missing port-dominance direction"
                : "delayed collapsed net has ambiguous port dominance");
        return failure();
      }
      if (componentHasDelay &&
          llvm::any_of(dominatingBits, [&](analysis::NetBit member) {
            analysis::NetBit first = dominatingBits.front();
            return declaredDelay(member) != declaredDelay(first) ||
                   delayEvaluator(member) != delayEvaluator(first);
          })) {
        declaration.emitError(
            "delayed collapsed net has ambiguous dominating delays");
        return failure();
      }
      analysis::NetBit effective =
          dominatingBits.empty() ? dominance.bit : dominatingBits.front();
      effectiveDelays[netId][bit] = declaredDelay(effective);
      if (delayEvaluator(effective))
        runtimeDelays.insert(netId);
    }
  }
  for (uint64_t netId : orderedNetIds) {
    sim::SimNetDeclOp declaration = netDeclarations.lookup(netId);
    sim::remove<sim::metadata::RuntimePropagationUnitDelay>(declaration);
    auto foundDelays = effectiveDelays.find(netId);
    if (foundDelays == effectiveDelays.end())
      continue;
    ArrayRef<std::optional<DelayTriple>> delays = foundDelays->second;
    bool anyDelay = llvm::any_of(
        delays, [](const auto &delay) { return delay.has_value(); });
    if (!anyDelay) {
      declaration->removeAttr("propagation_delays");
      continue;
    }
    bool uniform = llvm::all_of(
        delays, [&](const auto &delay) { return delay == delays.front(); });
    SmallVector<int64_t> encoded;
    if (uniform) {
      llvm::append_range(encoded, *delays.front());
    } else {
      for (const auto &delay : delays) {
        if (delay)
          llvm::append_range(encoded, *delay);
        else
          encoded.append(3, -1);
      }
    }
    declaration->setAttr("propagation_delays",
                         builder.getDenseI64ArrayAttr(encoded));
  }
  for (auto &[path, descriptor] : descriptors)
    if (descriptor.kind == DescriptorInfo::Kind::Net) {
      auto found = effectiveDelays.find(descriptor.id);
      if (found != effectiveDelays.end())
        descriptor.delayedNet = llvm::any_of(
            found->second, [](const auto &delay) { return delay.has_value(); });
    }

  ContinuousDriverMap continuousDrivers;
  uint64_t nextDriverId = 0;
  // A driver of a net, or of the same part of it that `net` names.
  auto makeDriver = [](const DescriptorInfo &net, uint64_t id,
                       uint64_t scopeId) {
    DescriptorInfo driver{DescriptorInfo::Kind::Driver, id, scopeId, net.type,
                          net.netKind};
    driver.rootType = net.rootType;
    driver.viewOffset = net.viewOffset;
    driver.packedViewOffset = net.packedViewOffset;
    driver.viewIndices = net.viewIndices;
    driver.aggregateViewType = net.aggregateViewType;
    driver.delayedNet = net.delayedNet;
    return driver;
  };
  // Every target has a driver. One that names no bit of its nets has drivers
  // that drive nothing.
  std::function<void(Operation *, SmallVectorImpl<NetRun> &)> appendEmptyRuns;
  appendEmptyRuns = [&](Operation *expression, SmallVectorImpl<NetRun> &runs) {
    while (isa<semantic::SVMemberAccessExpressionOp,
               semantic::SVElementSelectExpressionOp,
               semantic::SVRangeSelectExpressionOp>(expression))
      expression = getChildren(expression).front();
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(expression)) {
      for (Operation *child : getChildren(expression))
        appendEmptyRuns(getPatternOperand(child), runs);
      return;
    }
    SmallVector<NetRun> operand;
    if (!flattenNetExpr(expression, operand))
      return;
    for (NetRun &run : operand) {
      run.width = 0;
      run.reachable = std::pair(run.offset, uint64_t(0));
      runs.push_back(run);
    }
  };
  std::function<void(Operation *, SmallVectorImpl<NetRun> &)> collectDriverRuns;
  collectDriverRuns = [&](Operation *expression,
                          SmallVectorImpl<NetRun> &runs) {
    if (!expression)
      return;
    // Every member of a concatenation or of a left-hand assignment pattern
    // (IEEE 1800-2023 10.9) is driven.
    if (isa<semantic::SVConcatenationExpressionOp,
            semantic::SVSimpleAssignmentPatternExpressionOp>(expression)) {
      for (Operation *child : getChildren(expression))
        collectDriverRuns(child, runs);
      return;
    }
    // So is every operand of a streaming concatenation (11.4.14). One with a
    // `with` range is followed by the selection of that range.
    if (auto streaming =
            dyn_cast<semantic::SVStreamingConcatenationExpressionOp>(
                expression)) {
      SmallVector<Operation *> children = getChildren(expression);
      size_t next = 0;
      for (int64_t hasRange : streaming.getStreamWithFlags()) {
        next += hasRange ? 1 : 0;
        if (next < children.size())
          collectDriverRuns(children[next], runs);
        ++next;
      }
      return;
    }
    size_t first = runs.size();
    if (flattenNetExpr(expression, runs, /*driver=*/true)) {
      // A plain out-of-range net select still needs a binding for its
      // reference. A selection of operands captures only existing pieces.
      if (runs.size() == first && !getSelectedAggregate(expression))
        appendEmptyRuns(expression, runs);
      return;
    }
    runs.truncate(first);
    for (Operation *child : getChildren(expression)) {
      size_t before = runs.size();
      collectDriverRuns(child, runs);
      if (runs.size() == before)
        continue;
      // It is not known which of the bits this select of them drives.
      for (NetRun &run : MutableArrayRef<NetRun>(runs).drop_front(before))
        if (run.width != 0)
          run.reachable = std::nullopt;
      return;
    }
  };
  // The driver units, and the runs of net bits that each drives. Returns false
  // after an error.
  auto isDriverUnit = [&](Operation *unit) {
    return !isControlledPassSwitch(unit) &&
           !sim::has<sim::metadata::MosTopologyIds>(unit) &&
           isa<semantic::SVContinuousAssignSymbolOp,
               semantic::SVPrimitiveInstanceSymbolOp, semantic::SVNetSymbolOp,
               semantic::SVPortConnectionOp>(unit);
  };
  auto collectSinks = [&](Operation *unit, SmallVectorImpl<NetRun> &sinks) {
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit);
    if (connection &&
        connection.getDirection() == semantic::SVArgumentDirection::In) {
      Operation *internal = getSingleRegionRoot(connection.getInternal());
      if (internal) {
        collectDriverRuns(internal, sinks);
      } else {
        StringRef path = connection.getInternalPath().value_or(StringRef{});
        auto target = descriptors.find(path);
        if (target == descriptors.end()) {
          emitError(getSemanticLocation(unit))
              << "connection target is not a flattened design object: " << path;
          return false;
        }
        if (target->second.kind == DescriptorInfo::Kind::Net &&
            !appendNetRun(target->second, path, std::nullopt, sinks)) {
          emitError(getSemanticLocation(unit))
              << "net connection target has no fixed storage width";
          return false;
        }
      }
    } else if (auto net = dyn_cast<semantic::SVNetSymbolOp>(unit)) {
      auto target = descriptors.find(getHierarchyName(net));
      if (target == descriptors.end() ||
          target->second.kind != DescriptorInfo::Kind::Net) {
        emitError(getSemanticLocation(unit))
            << "net initializer target has no flattened net descriptor";
        return false;
      }
      std::optional<unsigned> width =
          analysis::getSimulationStorageBitWidth(target->second.type);
      if (!width) {
        emitError(getSemanticLocation(unit))
            << "net initializer target has no fixed storage width";
        return false;
      }
      sinks.push_back({target->second, 0, *width, getHierarchyName(net).str(),
                       std::nullopt});
    } else if (isa<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
      for (Operation *root : getChildren(unit)) {
        auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(root);
        if (!assignment)
          break;
        SmallVector<Operation *> children = getChildren(assignment);
        if (children.empty()) {
          emitError(getSemanticLocation(unit))
              << "primitive output has no resolved assignment lvalue";
          return false;
        }
        size_t first = sinks.size();
        collectDriverRuns(children.front(), sinks);
        for (NetRun &sink : MutableArrayRef<NetRun>(sinks).drop_front(first))
          sink.primitiveTerminalSource = root;
      }
    } else {
      Operation *assignmentRoot = nullptr;
      if (connection) {
        assignmentRoot = getSingleRegionRoot(connection.getActual());
      } else {
        SmallVector<Operation *> roots = getChildren(unit);
        if (!roots.empty())
          assignmentRoot = roots.front();
      }
      auto assignment =
          dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(assignmentRoot);
      SmallVector<Operation *> children =
          assignment ? getChildren(assignment) : SmallVector<Operation *>{};
      if (!assignment || children.size() != 2) {
        emitError(getSemanticLocation(unit))
            << "connection source has no resolved assignment lvalue";
        return false;
      }
      collectDriverRuns(children.front(), sinks);
    }
    return true;
  };

  // With --two-state, plain nets (wire, tri, tri0, wor, trior without pullup,
  // switches, or differing strengths) resolve as the OR of their drivers and
  // need no masks or strength banks. Pulled, wired-and, trireg, mixed-strength,
  // and switch-joined nets keep masks and strength banks.
  llvm::DenseSet<Operation *> highZDrivers;
  llvm::DenseSet<Operation *> twoStateBankPrimitives;
  llvm::MapVector<Operation *, SmallVector<NetRun>> cachedDriverSinks;
  bool hasCachedDriverSinks = false;
  if (highZMasks.hasTwoStates()) {
    NetGroups nets(*builder.getInsertionBlock(), timingPathOutputNets,
                   &runtimeDelays);
    auto hasGateDelayOrVPI = [&](Operation *unit) {
      auto prim = dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit);
      if (!prim)
        return false;
      if (auto d = prim.getDelayFs();
          d && llvm::any_of(*d, [](int64_t v) { return v != 0; }))
        return true;
      if (sim::has<sim::metadata::RuntimePropagationUnitDelay>(unit))
        return true;
      return highZMasks.hasVPIWrites() &&
             unit->hasAttr("vpi_primitive_enable_delay_writes");
    };
    auto hasDistinctTurnoffDelay = [](Operation *unit) {
      if (sim::has<sim::metadata::RuntimePropagationUnitDelay>(unit))
        return true;
      if (auto d = unit->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
          d && d.size() >= 2 && d.size() <= 3) {
        auto [rise, fall, turnoff] =
            timing::expandGateDelays(d.asArrayRef().data(), d.size());
        return turnoff != fall;
      }
      return false;
    };
    struct GroupSummary {
      SmallVector<BitRun, 2> runs;
      SmallVector<BitRun, 1> clockedRuns;
      std::optional<sim::Strength> firstStrength;
      bool hasPullup = false, hasPulldown = false;
      bool hasNonUniformStrength = false, hasMultipleStrengths = false;
      bool hasSupplyDriver = false, hasWeakForTri0 = false;
      bool hasUnsizedClocked = false;
    };
    llvm::DenseMap<uint64_t, GroupSummary> groupSummaries;
    llvm::DenseMap<Operation *, std::pair<sim::Strength, sim::Strength>>
        unitStrengths;
    SmallVector<HighZNetDriverSpan> allSpans;
    bool hasAnyDelayedDriver = false;
    for (Operation *unit : sourceUnits) {
      if (!isDriverUnit(unit))
        continue;
      SmallVector<NetRun> &sinks = cachedDriverSinks[unit];
      if (!collectSinks(unit, sinks))
        return failure();
      auto [s0, s1] = getDriverStrengths(unit);
      unitStrengths[unit] = {s0, s1};
      if ((usesStrengthBanks(unit) && hasGateDelayOrVPI(unit)) ||
          (!isa<semantic::SVPrimitiveInstanceSymbolOp>(unit) &&
           hasDistinctTurnoffDelay(unit)))
        hasAnyDelayedDriver = true;
      bool isPullup = isPullPrimitive(unit, "pullup");
      bool isPulldown = isPullPrimitive(unit, "pulldown");
      bool nonUniform =
          s0 != s1 || s0 == sim::Strength::HighZ || s1 == sim::Strength::HighZ;
      for (const NetRun &sink : sinks) {
        if (!sink.width)
          continue;
        allSpans.push_back({sink.descriptor.id, s0, s1, sink.reachable});
        uint64_t g = nets.getGroup(sink.descriptor.id);
        GroupSummary &s = groupSummaries[g];
        s.runs.push_back({sink.descriptor.id, sink.offset, sink.width});
        s.hasPullup |= isPullup;
        s.hasPulldown |= isPulldown;
        s.hasNonUniformStrength |= nonUniform;
        if (!s.firstStrength)
          s.firstStrength = s0;
        else if (*s.firstStrength != s0 || *s.firstStrength != s1)
          s.hasMultipleStrengths = true;
        if (s0 == sim::Strength::Supply || s1 == sim::Strength::Supply)
          s.hasSupplyDriver = true;
        if (nets.has(g, GroupTri0) &&
            (static_cast<unsigned>(s0) <
                 static_cast<unsigned>(sim::Strength::Pull) ||
             static_cast<unsigned>(s1) <
                 static_cast<unsigned>(sim::Strength::Pull)))
          s.hasWeakForTri0 = true;
      }
    }
    hasCachedDriverSinks = true;

    for (const auto &symbol : semanticSymbols)
      if (auto variable =
              dyn_cast<semantic::SVClockVarSymbolOp>(symbol.second);
          variable &&
          variable.getDirection() != semantic::SVArgumentDirection::In)
        variable.walk([&](Operation *op) {
          auto path = op->getAttrOfType<StringAttr>("referenced_path");
          auto target =
              path ? descriptors.find(path.getValue()) : descriptors.end();
          if (target != descriptors.end() &&
              target->second.kind == DescriptorInfo::Kind::Net) {
            if (auto it = groupSummaries.find(nets.getGroup(target->second.id));
                it != groupSummaries.end()) {
              if (auto w = analysis::getSimulationStorageBitWidth(
                      target->second.type);
                  w && *w)
                it->second.clockedRuns.push_back(
                    {target->second.id, target->second.viewOffset, *w});
              else
                it->second.hasUnsizedClocked = true;
              if (it->second.firstStrength &&
                  *it->second.firstStrength != sim::Strength::Strong)
                it->second.hasMultipleStrengths = true;
            }
          }
        });

    // Behind a delay a switch network can still have an older value of its only
    // driver, which must not meet a 0 where the driver gives z (28.16, 30.6).
    bool hasDelays =
        names ||
        llvm::any_of(sourceUnits,
                     [](Operation *unit) {
                       return sim::has<sim::metadata::MosTopologyIds>(unit) &&
                              (unit->hasAttr("delay_fs") ||
                               getRuntimePropagationDelay(unit));
                     }) ||
        llvm::any_of(semanticSymbols, [](const auto &symbol) {
          auto net = dyn_cast<semantic::SVNetSymbolOp>(symbol.second);
          return net && (net.getDelayFs() || getRuntimeNetDelay(net));
        });

    // Classify each electrically connected group under Rules 1, 2, and 3.
    // Designs with only plain shared nets exit immediately here.
    std::optional<BitComponents> bitComponents;
    std::optional<BitComponents> staticComponents;
    llvm::DenseMap<uint64_t, TwoStateNetRule> groupRules;
    bool hasAnyActive = hasAnyDelayedDriver;
    for (const auto &[g, s] : groupSummaries) {
      uint16_t flags = nets.groupFlags.lookup(g);
      if (flags & (GroupUser | GroupTimingPath | GroupTurnoffNet))
        hasAnyActive = true;
      // A supply net dominates only the bits statically connected to it
      // (IEEE 1800-2023 6.6.4, 23.3.3.7). Skip a group only when every driven
      // bit is supply-dominated with no competing supply driver or switch.
      if ((flags & GroupSupply) && !s.hasSupplyDriver &&
          !(flags & GroupSwitch) && !s.hasUnsizedClocked) {
        if (!staticComponents)
          staticComponents.emplace(*builder.getInsertionBlock(),
                                   /*includeSwitches=*/false, &nets.netKinds);
        if (staticComponents->allBitsSupplyDominated(s.runs, nets.netKinds) &&
            staticComponents->allBitsSupplyDominated(s.clockedRuns,
                                                     nets.netKinds))
          continue;
      }
      auto runsOverlap = [](BitRun a, BitRun b) {
        auto [n1, o1, w1] = a;
        auto [n2, o2, w2] = b;
        return n1 == n2 && o1 < o2 + w2 && o2 < o1 + w1;
      };
      bool overlaps = s.hasUnsizedClocked && !s.runs.empty();
      for (size_t i = 0; i < s.runs.size() && !overlaps; ++i) {
        for (size_t j = i + 1; j < s.runs.size() && !overlaps; ++j)
          if (runsOverlap(s.runs[i], s.runs[j]))
            overlaps = true;
        for (BitRun c : s.clockedRuns)
          if (runsOverlap(s.runs[i], c)) {
            overlaps = true;
            break;
          }
      }
      if (!overlaps && (flags & (GroupConnected | GroupSwitch))) {
        if (!bitComponents)
          bitComponents.emplace(*builder.getInsertionBlock(),
                                /*includeSwitches=*/true);
        overlaps = bitComponents->hasOverlap(s.runs, s.clockedRuns);
      }
      bool isSwitch = (flags & GroupSwitch) != 0;
      TwoStateNetRule rule = TwoStateNetRule::Plain;
      if ((flags & GroupTri1) || s.hasPullup)
        rule = TwoStateNetRule::Pulled;
      else if (flags & GroupTriReg)
        rule = TwoStateNetRule::TriReg;
      else if ((flags & GroupWAnd) && (overlaps || isSwitch))
        rule = TwoStateNetRule::WiredAnd;
      else if ((s.hasNonUniformStrength || s.hasMultipleStrengths ||
                s.hasWeakForTri0 || ((flags & GroupSupply) && s.hasSupplyDriver)) &&
               (overlaps || isSwitch || (flags & (GroupTri0 | GroupSupply))))
        rule = s.hasPulldown ? TwoStateNetRule::Pulled
                             : TwoStateNetRule::Shared;
      else if (isSwitch && (overlaps || hasDelays))
        rule = TwoStateNetRule::Shared;
      if (rule != TwoStateNetRule::Plain) {
        groupRules[g] = rule;
        hasAnyActive = true;
      }
    }

    if (hasAnyActive) {
      highZMasks.setNetTopology({design, allSpans});
      for (auto &[unit, sinks] : cachedDriverSinks) {
        bool user = false;
        bool delayTarget = false;
        TwoStateNetRule rule = TwoStateNetRule::Plain;
        for (const NetRun &sink : sinks) {
          if (!sink.width)
            continue;
          uint64_t g = nets.getGroup(sink.descriptor.id);
          if (staticComponents && nets.has(g, GroupSupply) &&
              !nets.has(g, GroupSwitch) && !groupSummaries[g].hasSupplyDriver &&
              staticComponents->allBitsSupplyDominated(
                  {BitRun{sink.descriptor.id, sink.offset, sink.width}},
                  nets.netKinds))
            continue;
          user |= nets.userNets.contains(sink.descriptor.id);
          delayTarget |= nets.has(g, GroupTimingPath | GroupTurnoffNet);
          rule = mergeTwoStateNetRule(rule, groupRules.lookup(g));
        }
        if (usesStrengthBanks(unit)) {
          auto [s0, s1] = unitStrengths[unit];
          bool nonUniform = s0 != s1 || s0 == sim::Strength::HighZ ||
                            s1 == sim::Strength::HighZ;
          // Delayed gates, VPI-delay-writable gates, and gates feeding a
          // specify path or turn-off-delayed net keep both strength banks so
          // propagation delay selection observes the 4-state transition
          // (IEEE 1800-2023 28.16 Table 28-9, 30.5.1 Table 30-2, 38.32).
          if (rule != TwoStateNetRule::Plain || nonUniform || delayTarget ||
              hasGateDelayOrVPI(unit)) {
            twoStateBankPrimitives.insert(unit);
            // A conducting MOS switch passes a released data source on
            // (28.7). Attach an exact release mask when visible in the source
            // expression, or warn once on active nets for an opaque source.
            if (isMosSwitch(unit)) {
              Operation *dataSource = nullptr;
              for (Operation *child : getChildren(unit)) {
                if (isa<semantic::SVAssignmentExpressionOp,
                        semantic::SVDelayControlOp,
                        semantic::SVDelay3ControlOp>(child))
                  continue;
                dataSource = child;
                break;
              }
              if (dataSource) {
                HighZMaskResult maskResult =
                    highZMasks.analyzeExpression(dataSource);
                if (maskResult.isExact()) {
                  highZMasks.attachMaskToValue(dataSource, maskResult.mask);
                } else if (maskResult.isUnknown() &&
                           rule != TwoStateNetRule::Plain) {
                  emitWarning(getSemanticLocation(unit))
                      << "with --two-state, a z from " << maskResult.source
                      << " drives " << describeTwoStateNet(rule) << " to 0";
                }
              }
            }
          }
          continue;
        }
        if (isa<semantic::SVPrimitiveInstanceSymbolOp>(unit))
          continue;
        if (user) {
          if (!highZMasks.analyzeDriver(unit).isNoZ())
            emitWarning(getSemanticLocation(unit))
                << "with --two-state, the resolution function of this net gets "
                   "0 for z";
          continue;
        }
        if (rule == TwoStateNetRule::Plain) {
          // A plain-wire driver with a distinct turn-off delay or driving a
          // specify path output keeps its exact release mask for delay
          // selection (10.3.3, 30.5.1), without warning on opaque sources.
          if (delayTarget || hasDistinctTurnoffDelay(unit)) {
            HighZMaskResult maskResult = highZMasks.analyzeDriver(unit);
            if (maskResult.isExact()) {
              highZMasks.attachMask(unit, maskResult.mask);
              highZDrivers.insert(unit);
            }
          }
          continue;
        }
        HighZMaskResult maskResult = highZMasks.analyzeDriver(unit);
        if (maskResult.isExact()) {
          highZMasks.attachMask(unit, maskResult.mask);
          highZDrivers.insert(unit);
        } else if (maskResult.isUnknown()) {
          emitWarning(getSemanticLocation(unit))
              << "with --two-state, a z from " << maskResult.source
              << " drives " << describeTwoStateNet(rule) << " to 0";
        }
      }
    }
  }

  for (Operation *unit : sourceUnits) {
    if (!isDriverUnit(unit))
      continue;
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit);
    auto [strength0, strength1] = getDriverStrengths(unit);
    SmallVector<NetRun> localSinks;
    ArrayRef<NetRun> sinks;
    if (hasCachedDriverSinks) {
      sinks = cachedDriverSinks[unit];
    } else {
      if (!collectSinks(unit, localSinks)) {
        invalid = true;
        continue;
      }
      sinks = localSinks;
    }

    // Static-source MOS devices were converted to topology edges above. The
    // remaining MOS devices and conditional gates use polarity strength banks
    // in four-state compiles and on two-state nets that need z release; plain
    // two-state nets resolve by OR without banks.
    bool strengthBanks =
        highZMasks.hasTwoStates()
            ? (twoStateBankPrimitives.contains(unit) ||
               highZDrivers.contains(unit))
            : usesStrengthBanks(unit);
    for (const NetRun &sink : sinks) {
      unsigned bankCount = strengthBanks ? 2 : 1;
      uint64_t strengthGroup = nextDriverId;
      for (unsigned bank = 0; bank != bankCount; ++bank) {
        uint64_t id = nextDriverId++;
        uint64_t scopeId = scopes.lookup(unit);
        DescriptorInfo info = makeDriver(sink.descriptor, id, scopeId);
        info.runtimeNetDelay = runtimeDelays.contains(sink.descriptor.id);
        continuousDrivers[unit].push_back(
            {sink.path, info, sink.nodeId, sink.offset, sink.width,
             strengthBanks ? std::optional<unsigned>(bank) : std::nullopt,
             sink.primitiveTerminalSource, sink.reachable});
        auto driver = sim::SimDriverDeclOp::create(
            builder, getSemanticLocation(unit), id, scopeId, sink.descriptor.id,
            sink.descriptor.rootType, sim::Lifetime::Design,
            builder.getStringAttr(sink.path),
            builder.getStringAttr(connection ? "port connection"
                                  : isa<semantic::SVNetSymbolOp>(unit)
                                      ? "net initializer"
                                      : "continuous"),
            builder.getI64IntegerAttr(sink.offset),
            builder.getI64IntegerAttr(sink.width));
        sim::Strength driverStrength0 =
            strengthBanks && bank == 1 ? sim::Strength::HighZ : strength0;
        sim::Strength driverStrength1 =
            strengthBanks && bank == 0 ? sim::Strength::HighZ : strength1;
        driver->setAttr(
            "strength0",
            sim::StrengthAttr::get(builder.getContext(), driverStrength0));
        driver->setAttr(
            "strength1",
            sim::StrengthAttr::get(builder.getContext(), driverStrength1));
        if (strengthBanks) {
          sim::set<sim::metadata::StrengthGroup>(
              driver, builder.getI64IntegerAttr(strengthGroup));
          sim::set<sim::metadata::StrengthBank>(
              driver, builder.getI32IntegerAttr(bank));
        }
      }
    }
  }

  // A clocking output that names a net contributes one procedural driver per
  // clocking-block output. Every syntactic drive site captures that shared
  // driver by its own lvalue node ID, while ordinary reads remain bound to the
  // resolved net itself.
  llvm::DenseSet<Operation *> sourceUnitSet(sourceUnits.begin(),
                                            sourceUnits.end());
  // Visits what `unit` executes: its own operations without those of a nested
  // unit, and the productions of its randsequence statements, which are
  // declared beside the statement (IEEE 1800-2023 18.17).
  auto walkUnit = [&](Operation *unit,
                      function_ref<WalkResult(Operation *)> visit) {
    llvm::SmallPtrSet<Operation *, 4> visited;
    SmallVector<Operation *> roots{unit};
    while (!roots.empty()) {
      Operation *root = roots.pop_back_val();
      WalkResult result =
          root->walk<WalkOrder::PreOrder>([&](Operation *nested) -> WalkResult {
            if (nested != root && sourceUnitSet.contains(nested))
              return WalkResult::skip();
            if (isa<semantic::SVRandSeqProductionSymbolOp>(nested) &&
                !visited.insert(nested).second)
              return WalkResult::skip();
            if (isa<semantic::SVRandSequenceStatementOp>(nested))
              if (auto first =
                      nested->getAttrOfType<SymbolRefAttr>("first_production"))
                if (Operation *production =
                        semanticSymbols.lookup(first.getLeafReference()))
                  for (Operation *child :
                       getChildren(production->getParentOp()))
                    if (isa<semantic::SVRandSeqProductionSymbolOp>(child))
                      roots.push_back(child);
            return visit(nested);
          });
      if (result.wasInterrupted())
        return;
    }
  };
  llvm::StringMap<DescriptorInfo> staticClockingDrivers;
  llvm::StringMap<sim::SimDriverDeclOp> staticClockingDriverDecls;
  for (Operation *unit : sourceUnits) {
    walkUnit(unit, [&](Operation *nested) -> WalkResult {
      auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(nested);
      if (!assignment)
        return WalkResult::advance();
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1 : 0;
      if (children.size() <= destinationIndex)
        return WalkResult::advance();
      Operation *destination =
          peelClockingOutputSelects(children[destinationIndex]);
      if (!destination)
        return WalkResult::advance();
      auto direction =
          destination->getAttrOfType<semantic::SVArgumentDirectionAttr>(
              clockingAccessDirectionAttrName);
      if (!destination->hasAttr(clockingVariableAttrName) || !direction ||
          direction.getValue() == semantic::SVArgumentDirection::In)
        return WalkResult::advance();
      auto path =
          destination->getAttrOfType<StringAttr>(clockingSourcePathAttrName);
      auto clockingPath =
          destination->getAttrOfType<StringAttr>("referenced_path");
      auto node = destination->getAttrOfType<IntegerAttr>("node_id");
      if (!clockingPath || !node)
        return WalkResult::advance();
      SmallVector<std::pair<StringAttr, uint64_t>> netLeaves;
      // IEEE 1800-2023 14.16: the created driver is updated as if by a
      // continuous assignment to the output expression, so it drives only
      // the bits that expression selects. A net leaf with one exact run keeps
      // that run; any other leaf drives its whole net.
      DenseMap<uint64_t, std::optional<NetRun>> leafRuns;
      if (path) {
        netLeaves.emplace_back(path, node.getValue().getZExtValue());
      } else {
        auto reference =
            destination->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        semantic::SVClockVarSymbolOp declaration;
        if (reference)
          destination->getParentOfType<ModuleOp>().walk(
              [&](semantic::SVClockVarSymbolOp candidate) {
                if (!declaration && candidate.getSymName() ==
                                        reference.getLeafReference().getValue())
                  declaration = candidate;
              });
        SmallVector<Operation *> declarationChildren =
            declaration ? getChildren(declaration) : SmallVector<Operation *>{};
        // An explicit skew is a delay control beside the output expression.
        llvm::erase_if(declarationChildren, [](Operation *child) {
          return !child->getAttrOfType<TypeAttr>("semantic_type");
        });
        if (declarationChildren.size() == 1) {
          SmallVector<NetRun> runs;
          collectDriverRuns(declarationChildren.front(), runs);
          for (NetRun &run : runs)
            if (run.nodeId) {
              auto [entry, inserted] = leafRuns.try_emplace(*run.nodeId, run);
              if (!inserted)
                entry->second.reset();
            }
          declarationChildren.front()->walk([&](Operation *expression) {
            auto leafPath =
                expression->getAttrOfType<StringAttr>("referenced_path");
            auto leafNode = expression->getAttrOfType<IntegerAttr>("node_id");
            if (!leafPath || !leafNode)
              return;
            auto descriptor = descriptors.find(leafPath.getValue());
            if (descriptor != descriptors.end() &&
                descriptor->second.kind == DescriptorInfo::Kind::Net)
              netLeaves.emplace_back(leafPath,
                                     leafNode.getValue().getZExtValue());
          });
        }
      }
      for (auto [leafPath, leafNode] : netLeaves) {
        auto sink = descriptors.find(leafPath.getValue());
        if (sink == descriptors.end() ||
            sink->second.kind != DescriptorInfo::Kind::Net)
          continue;
        std::optional<unsigned> width =
            analysis::getSimulationStorageBitWidth(sink->second.type);
        if (!width) {
          emitError(getSemanticLocation(destination))
              << "clocking output net has no fixed storage width";
          invalid = true;
          return WalkResult::interrupt();
        }
        uint64_t drivenLow = sink->second.viewOffset;
        uint64_t drivenWidth = *width;
        auto leafRun = leafRuns.find(leafNode);
        if (leafRun != leafRuns.end() && leafRun->second &&
            leafRun->second->path == leafPath.getValue()) {
          drivenLow = leafRun->second->offset;
          drivenWidth = leafRun->second->width;
        }
        std::string driverKey =
            (Twine(clockingPath.getValue()) + "\n" + leafPath.getValue() +
             "\n" + Twine(drivenLow) + "\n" + Twine(drivenWidth))
                .str();
        auto shared = staticClockingDrivers.find(driverKey);
        if (shared == staticClockingDrivers.end()) {
          uint64_t id = nextDriverId++;
          DescriptorInfo info =
              makeDriver(sink->second, id, sink->second.scopeId);
          shared = staticClockingDrivers.try_emplace(driverKey, info).first;
          staticClockingDriverDecls[driverKey] = sim::SimDriverDeclOp::create(
              builder, getSemanticLocation(destination), id,
              sink->second.scopeId, sink->second.id, sink->second.rootType,
              sim::Lifetime::Design, leafPath,
              builder.getStringAttr("clocking output"),
              builder.getI64IntegerAttr(drivenLow),
              builder.getI64IntegerAttr(drivenWidth));
        } else if (shared->second.type != sink->second.type ||
                   shared->second.scopeId != sink->second.scopeId) {
          emitError(getSemanticLocation(destination))
              << "clocking output net resolves to inconsistent targets";
          invalid = true;
          return WalkResult::interrupt();
        }
        continuousDrivers[unit].push_back({leafPath.getValue().str(),
                                           shared->second, leafNode, drivenLow,
                                           drivenWidth});
      }
      return WalkResult::advance();
    });
    if (invalid)
      break;
  }
  if (invalid)
    return failure();

  // A virtual-interface clocking output can select any elaborated interface
  // instance at runtime. Give each syntactic output site one driver in every
  // matching instance; unit lowering selects the driver by the handle's scope.
  DenseMap<uint64_t, StringAttr> interfaceScopes;
  DenseMap<uint64_t, StringRef> interfaceScopePaths;
  // A net member of one interface instance, under the name it has there. A
  // port connection may merge it with a net of another scope.
  struct InterfaceNet {
    uint64_t scopeID;
    StringRef path;
    sim::SimNetDeclOp net;
  };
  llvm::StringMap<SmallVector<InterfaceNet>> interfaceNets;
  Block *inventory = builder.getInsertionBlock();
  for (Operation &operation : *inventory)
    if (auto scope = dyn_cast<sim::SimScopeDeclOp>(operation))
      if (StringAttr identity = scope.getInterfaceTypeAttr()) {
        interfaceScopes[scope.getId()] = identity;
        interfaceScopePaths[scope.getId()] =
            scope.getHierarchicalName().value_or(StringRef{});
      }
  DenseMap<uint64_t, sim::SimNetDeclOp> netsByID;
  auto addInterfaceNet = [&](Operation *declaration, uint64_t scopeID,
                             std::optional<StringRef> path,
                             sim::SimNetDeclOp net) {
    auto scope = interfaceScopes.find(scopeID);
    StringAttr member =
        sim::get<sim::metadata::VirtualInterfaceMember>(declaration);
    if (scope == interfaceScopes.end() || !member || !net)
      return;
    std::string key =
        (Twine(scope->second.getValue()) + "\n" + member.getValue()).str();
    interfaceNets[key].push_back({scopeID, path.value_or(StringRef{}), net});
  };
  for (Operation &operation : *inventory)
    if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      netsByID[net.getId()] = net;
      addInterfaceNet(net, net.getScopeId(), net.getHierarchicalName(), net);
    }
  for (Operation &operation : *inventory)
    if (auto alias = dyn_cast<sim::SimVPINetIdentityDeclOp>(operation))
      addInterfaceNet(alias, alias.getScopeId(), alias.getHierarchicalName(),
                      netsByID.lookup(alias.getBackingNetId()));

  struct VirtualClockingDriver {
    DescriptorInfo descriptor;
    uint64_t netID;
  };
  llvm::StringMap<VirtualClockingDriver> virtualClockingDrivers;
  for (Operation *unit : sourceUnits) {
    walkUnit(unit, [&](Operation *nested) -> WalkResult {
      auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(nested);
      if (!assignment)
        return WalkResult::advance();
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1 : 0;
      if (children.size() <= destinationIndex)
        return WalkResult::advance();
      auto destination = dyn_cast_or_null<semantic::SVMemberAccessExpressionOp>(
          peelClockingOutputSelects(children[destinationIndex]));
      if (!destination || !destination->hasAttr("virtual_interface_clocking"))
        return WalkResult::advance();
      auto direction =
          destination->getAttrOfType<semantic::SVArgumentDirectionAttr>(
              "virtual_interface_access_direction");
      auto member = destination->getAttrOfType<StringAttr>("member_name");
      if (auto source = destination->getAttrOfType<StringAttr>(
              "virtual_interface_clocking_signal_member"))
        member = source;
      // An output that names bits of a net drives only those (14.16).
      std::optional<uint64_t> outputLow;
      if (auto source = destination->getAttrOfType<StringAttr>(
              "virtual_interface_clocking_output_member")) {
        member = source;
        outputLow = destination
                        ->getAttrOfType<IntegerAttr>(
                            "virtual_interface_clocking_output_low")
                        .getValue()
                        .getZExtValue();
      }
      auto node = destination->getAttrOfType<IntegerAttr>("node_id");
      auto block = destination->getAttrOfType<StringAttr>(
          "virtual_interface_clocking_block");
      auto clockvar = destination->getAttrOfType<StringAttr>("member_name");
      SmallVector<Operation *> receiver = getChildren(destination);
      size_t expectedReceiverChildren =
          (destination->hasAttr("virtual_interface_clock_event_has_iff") ? 3
                                                                         : 1) +
          size_t(destination->hasAttr(
              "virtual_interface_clocking_source_expression"));
      FailureOr<Type> receiverType =
          receiver.size() == expectedReceiverChildren
              ? getNormalizedSemanticType(receiver.front())
              : FailureOr<Type>(failure());
      auto interfaceType =
          succeeded(receiverType)
              ? dyn_cast<sim::VirtualInterfaceType>(*receiverType)
              : sim::VirtualInterfaceType{};
      if (!direction ||
          direction.getValue() == semantic::SVArgumentDirection::In ||
          !member || !node || !block || !clockvar || !interfaceType)
        return WalkResult::advance();
      // Every handle that selects an instance names the same output of it.
      StringAttr output =
          builder.getStringAttr(block.getValue() + "." + clockvar.getValue());
      freezeVirtualInterfaceReceiverMembers(destination, receiver.front(),
                                            destination.getReferencedSymbol(),
                                            semanticSymbols, builder);
      std::optional<std::string> key =
          getVirtualInterfaceKey(destination, member.getValue());
      if (!key)
        return WalkResult::advance();
      auto targets = interfaceNets.find(*key);
      if (targets == interfaceNets.end())
        return WalkResult::advance();
      for (auto [scopeID, path, net] : targets->second) {
        std::optional<unsigned> width =
            analysis::getSimulationStorageBitWidth(net.getType());
        if (!width) {
          emitError(getSemanticLocation(destination))
              << "virtual clocking output net has no fixed storage width";
          invalid = true;
          return WalkResult::interrupt();
        }
        uint64_t drivenLow = outputLow.value_or(0);
        uint64_t drivenWidth = *width;
        if (outputLow) {
          FailureOr<Type> bits = queryNormalizedSemanticType(destination);
          std::optional<unsigned> bitWidth =
              succeeded(bits) ? sim::getPackedWidth(*bits) : std::nullopt;
          if (!bitWidth || drivenLow > *width ||
              *bitWidth > *width - drivenLow) {
            emitError(getSemanticLocation(destination))
                << "virtual clocking output selects bits outside its net";
            invalid = true;
            return WalkResult::interrupt();
          }
          drivenWidth = *bitWidth;
        }
        // IEEE 1800-2023 14.16.2: a clocking output drives one value, the
        // last one driven, whether the drive names the instance's block or
        // reaches it through a virtual interface.
        StringRef scopePath = interfaceScopePaths.lookup(scopeID);
        if (!scopePath.empty()) {
          std::string staticKey =
              (Twine(scopePath) + "." + block.getValue() + "." +
               clockvar.getValue() + "\n" + path + "\n" + Twine(drivenLow) +
               "\n" + Twine(drivenWidth))
                  .str();
          auto declared = staticClockingDrivers.find(staticKey);
          sim::SimDriverDeclOp decl =
              staticClockingDriverDecls.lookup(staticKey);
          if (declared != staticClockingDrivers.end() && decl) {
            // Unit lowering finds the driver of a virtual clocking output
            // by these marks and the scope of the interface.
            decl.setScopeId(scopeID);
            sim::set<sim::metadata::VirtualInterfaceMember>(decl, member);
            sim::set<sim::metadata::VirtualInterfaceClockingOutput>(decl,
                                                                    output);
            continuousDrivers[destination].push_back(
                {path.str(), declared->second, std::nullopt, drivenLow,
                 drivenWidth});
            continue;
          }
        }
        std::string driverKey =
            (Twine(output.getValue()) + "\n" + Twine(scopeID)).str();
        auto shared = virtualClockingDrivers.find(driverKey);
        if (shared == virtualClockingDrivers.end()) {
          uint64_t id = nextDriverId++;
          DescriptorInfo info{DescriptorInfo::Kind::Driver, id, scopeID,
                              net.getType(), net.getResolutionKind()};
          info.rootType = net.getType();
          info.delayedNet = static_cast<bool>(net.getPropagationDelays());
          shared = virtualClockingDrivers
                       .try_emplace(driverKey,
                                    VirtualClockingDriver{info, net.getId()})
                       .first;
          std::string hierarchy =
              (Twine(path) + ".$clocking_output." + output.getValue()).str();
          auto driver = sim::SimDriverDeclOp::create(
              builder, getSemanticLocation(destination), id, scopeID,
              net.getId(), net.getType(), sim::Lifetime::Design,
              builder.getStringAttr(hierarchy),
              builder.getStringAttr("virtual clocking output"),
              builder.getI64IntegerAttr(drivenLow),
              builder.getI64IntegerAttr(drivenWidth));
          sim::set<sim::metadata::VirtualInterfaceMember>(driver, member);
          sim::set<sim::metadata::VirtualInterfaceClockingOutput>(driver,
                                                                  output);
        } else if (shared->second.netID != net.getId() ||
                   shared->second.descriptor.type != net.getType()) {
          emitError(getSemanticLocation(destination))
              << "virtual clocking output resolves to inconsistent targets";
          invalid = true;
          return WalkResult::interrupt();
        }
        continuousDrivers[destination].push_back(
            {path.str(), shared->second.descriptor, std::nullopt, drivenLow,
             drivenWidth});
      }
      return WalkResult::advance();
    });
    if (invalid)
      break;
  }
  if (invalid)
    return failure();
  if (highZMasks.hasTwoStates())
    warnAboutSharedClockingOutputs(*builder.getInsertionBlock());
  return continuousDrivers;
}

} // namespace talos::simlowering
