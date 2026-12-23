//===- PrepareDriverDelays.cpp - Module path delays on driver actors ------===//
//
// Freezes each module path onto the continuous driver actors of its output: the
// path delay rules that lowering expands into straight-line selects, the SDF
// delay cells that runtime annotation writes, and the monitor rules of
// procedural paths.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareNetTopology.h"
#include "PrepareTopology.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Runtime/TimingPathDelays.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <functional>
#include <optional>
#include <set>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {

namespace {

static SmallVector<Operation *> getDriverDependencyRoots(Operation *unit) {
  SmallVector<Operation *> dependencyRoots;
  if (isa<semantic::SVContinuousAssignSymbolOp>(unit)) {
    SmallVector<Operation *> roots = getChildren(unit);
    auto assignment =
        roots.empty()
            ? semantic::SVAssignmentExpressionOp{}
            : dyn_cast<semantic::SVAssignmentExpressionOp>(roots.front());
    SmallVector<Operation *> children =
        assignment ? getChildren(assignment) : SmallVector<Operation *>{};
    if (children.size() == 2)
      dependencyRoots.push_back(children.back());
  } else if (isa<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
    bool sawInput = false;
    for (Operation *root : getChildren(unit)) {
      if (isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(root))
        continue;
      sawInput |= !isa<semantic::SVAssignmentExpressionOp>(root);
      if (sawInput)
        dependencyRoots.push_back(root);
    }
  } else if (isa<semantic::SVNetSymbolOp>(unit)) {
    dependencyRoots = getNetInitializerExpressions(unit);
  }
  return dependencyRoots;
}

/// The paths of the signals that a driver reads. A parameter or an enumeration
/// constant is none.
static SmallVector<StringRef>
getDriverReadPaths(Operation *unit,
                   const llvm::StringMap<Operation *> &symbols) {
  SmallVector<StringRef> paths;
  auto collect = [&](Operation *root) {
    root->walk([&](Operation *nested) {
      if (auto symbol =
              nested->getAttrOfType<SymbolRefAttr>("referenced_symbol"))
        if (isa_and_nonnull<semantic::SVParameterSymbolOp,
                            semantic::SVEnumValueSymbolOp,
                            semantic::SVSpecparamSymbolOp>(
                symbols.lookup(symbol.getLeafReference())))
          return;
      if (auto referenced =
              nested->getAttrOfType<StringAttr>("referenced_path"))
        paths.push_back(referenced.getValue());
    });
  };
  // An output port is a continuous assignment from the port to what it connects
  // to (IEEE 1800-2023 23.3.3.2).
  if (auto connection = dyn_cast<semantic::SVPortConnectionOp>(unit)) {
    if (!connection.getInternal().empty() &&
        !connection.getInternal().front().empty())
      for (Operation &root : connection.getInternal().front())
        collect(&root);
    else if (std::optional<StringRef> path = connection.getInternalPath())
      paths.push_back(*path);
    return paths;
  }
  for (Operation *root : getDriverDependencyRoots(unit))
    collect(root);
  return paths;
}

} // namespace

void DesignPreparation::prepareDriverDelays() {
  // A net port and the net it connects to are one net under several names
  // (IEEE 1800-2023 23.3.3.7).
  auto netName = [&](StringRef path) {
    llvm::StringSet<> visited;
    for (;;) {
      auto alias = portAliases.aliases.find(path);
      if (alias == portAliases.aliases.end() || !visited.insert(path).second)
        return path;
      path = alias->second;
    }
  };
  // Map only statically whole, unique driver actors. This is used below to
  // prove the source closure of equal-delay paths through internal zero-delay
  // combinational nets; ambiguous or partial topology remains unsupported.
  llvm::StringMap<Operation *> wholeDriverActors;
  llvm::StringSet<> ambiguousWholeDrivers;
  if (!simpleTimingPaths.empty())
    for (const auto &entry : continuousDrivers) {
      ArrayRef<DriverInfo> drivers = entry.second;
      // A module-path delay is measured from the declared source transition,
      // so folding it onto a destination actor is valid across only
      // zero-delay combinational intermediates. Otherwise the intermediate
      // delay would be added before the path delay instead of being replaced
      // by the module-path timing relationship.
      if (drivers.empty() || entry.first->hasAttr("delay_fs") ||
          getRuntimePropagationDelay(entry.first))
        continue;
      StringRef output = drivers.front().path;
      auto descriptor = descriptors.find(output);
      std::optional<unsigned> width =
          descriptor == descriptors.end()
              ? std::nullopt
              : sim::getPackedWidth(descriptor->second.type);
      bool wholeCoverage =
          width && llvm::all_of(drivers, [&](const auto &driver) {
            return driver.path == output && driver.drivenLow == 0 &&
                   driver.drivenWidth == *width;
          });
      bool strengthPair = drivers.size() == 2 && drivers[0].strengthBank &&
                          drivers[1].strengthBank &&
                          drivers[0].strengthBank != drivers[1].strengthBank;
      if (!wholeCoverage || (drivers.size() != 1 && !strengthPair))
        continue;
      auto inserted =
          wholeDriverActors.try_emplace(netName(output), entry.first);
      if (!inserted.second && inserted.first->second != entry.first)
        ambiguousWholeDrivers.insert(netName(output));
    }
  // A variable, such as an output port of an instance, has one continuous
  // assignment or port connection instead of a driver (IEEE 1800-2023 10.3.2).
  if (!simpleTimingPaths.empty())
    for (Operation *source : sourceUnits)
      source->walk([&](Operation *nested) {
        if (!isa<semantic::SVNamedValueExpressionOp,
                 semantic::SVHierarchicalValueExpressionOp>(nested))
          return;
        auto referenced = nested->getAttrOfType<StringAttr>("referenced_path");
        auto descriptor = referenced ? descriptors.find(referenced.getValue())
                                     : descriptors.end();
        if (descriptor == descriptors.end() ||
            descriptor->second.kind != DescriptorInfo::Kind::Storage ||
            !isWrittenResolutionReference(nested))
          return;
        StringRef output = referenced.getValue();
        Operation *root = nested->getParentOp();
        bool whole = isa<semantic::SVContinuousAssignSymbolOp,
                         semantic::SVPortConnectionOp>(source) &&
                     isa<semantic::SVAssignmentExpressionOp>(root) &&
                     root->getParentOp() == source &&
                     !source->hasAttr("delay_fs") &&
                     !getRuntimePropagationDelay(source);
        if (!whole || !wholeDriverActors.try_emplace(output, source).second)
          ambiguousWholeDrivers.insert(output);
      });
  for (StringRef output : ambiguousWholeDrivers.keys())
    wholeDriverActors.erase(output);

  // Ports that connect to part of a net, and inout ports, keep a net of their
  // own that is joined to the other bit by bit.
  struct JoinedDriver {
    Operation *unit;
    const DriverInfo *info;
  };
  llvm::DenseMap<uint64_t, SmallVector<sim::SimNetConnectDeclOp, 2>>
      netConnections;
  llvm::DenseMap<uint64_t, SmallVector<sim::SimDriverDeclOp, 1>> netDrivers;
  llvm::DenseMap<uint64_t, StringRef> netHierarchies;
  llvm::DenseMap<uint64_t, JoinedDriver> joinedDrivers;
  Block &declarations = design.getBody().front();
  if (!simpleTimingPaths.empty())
    for (auto connection : declarations.getOps<sim::SimNetConnectDeclOp>()) {
      netConnections[connection.getLhsNetId()].push_back(connection);
      if (connection.getRhsNetId() != connection.getLhsNetId())
        netConnections[connection.getRhsNetId()].push_back(connection);
    }
  if (!netConnections.empty()) {
    for (auto driver : declarations.getOps<sim::SimDriverDeclOp>())
      netDrivers[driver.getNetId()].push_back(driver);
    for (auto net : declarations.getOps<sim::SimNetDeclOp>())
      netHierarchies[net.getId()] = net.getHierarchicalName().value_or("");
    for (const auto &entry : continuousDrivers)
      for (const DriverInfo &driver : entry.second)
        joinedDrivers[driver.descriptor.id] = {entry.first, &driver};
  }

  struct TimingDriverSpan {
    Operation *unit;
    std::optional<uint64_t> nodeID;
    /// The bits of the output.
    uint64_t low;
    uint64_t width;
    bool procedural = false;
    /// The bits of the driver that reach them, and how many it has.
    uint64_t driverLow = 0;
    uint64_t driverWidth = width;
  };
  // Bits [low, low + width) of a net that are the bits of another net from
  // rootLow on, in the opposite order if reversed.
  struct JoinedBits {
    uint64_t net;
    uint64_t low;
    uint64_t width;
    uint64_t rootLow;
    bool reversed;
    auto key() const {
      return std::make_tuple(net, low, width, rootLow, reversed);
    }
  };
  // The bits of the other nets under `scope` that such connections join to the
  // net (IEEE 1800-2023 23.3.3.7).
  auto getJoinedBits = [&](StringRef path, uint64_t rootWidth,
                           StringRef scope) {
    SmallVector<JoinedBits> reached;
    auto root = descriptors.find(path);
    if (netConnections.empty() || scope.empty() || root == descriptors.end() ||
        root->second.kind != DescriptorInfo::Kind::Net)
      return reached;
    const uint64_t rootNet = root->second.id;
    reached.push_back({rootNet, 0, rootWidth, 0, false});
    std::set<decltype(reached.front().key())> visited;
    for (size_t index = 0; index != reached.size(); ++index) {
      const JoinedBits bits = reached[index];
      for (sim::SimNetConnectDeclOp connection :
           netConnections.lookup(bits.net)) {
        uint64_t length = connection.getWidth();
        bool reversed = connection.getRhsReversed();
        auto follow = [&](uint64_t from, uint64_t fromLow, uint64_t to,
                          uint64_t toLow) {
          uint64_t first = std::max(bits.low, fromLow);
          uint64_t end = std::min(bits.low + bits.width, fromLow + length);
          if (bits.net != from || first >= end || to == rootNet)
            return;
          // A net outside of the module joins nets that are not in it.
          if (!netHierarchies.lookup(to).starts_with(scope))
            return;
          JoinedBits next{
              to, toLow + (reversed ? fromLow + length - end : first - fromLow),
              end - first,
              bits.rootLow + (bits.reversed ? bits.low + bits.width - end
                                            : first - bits.low),
              bits.reversed != reversed};
          if (visited.insert(next.key()).second)
            reached.push_back(next);
        };
        uint64_t lhsLow = connection.getLhsOffset();
        uint64_t rhsLow =
            connection.getRhsOffset() - (reversed ? length - 1 : 0);
        follow(connection.getLhsNetId(), lhsLow, connection.getRhsNetId(),
               rhsLow);
        follow(connection.getRhsNetId(), rhsLow, connection.getLhsNetId(),
               lhsLow);
      }
    }
    reached.erase(reached.begin());
    return reached;
  };
  // Appends the spans of the drivers in the module that reach the output of
  // `path` through such connections.
  auto addJoinedDrivers = [&](const SimpleTimingPath &path, StringRef scope,
                              SmallVectorImpl<TimingDriverSpan> &spans) {
    // The two banks of a conditional gate are one driver.
    std::set<std::tuple<Operation *, uint64_t, uint64_t, uint64_t, uint64_t>>
        added;
    for (const JoinedBits &bits :
         getJoinedBits(path.output.path, path.output.rootWidth, scope))
      for (sim::SimDriverDeclOp declaration : netDrivers.lookup(bits.net)) {
        JoinedDriver driver = joinedDrivers.lookup(declaration.getId());
        uint64_t drivenLow = declaration.getDrivenLow().value_or(0);
        uint64_t drivenEnd =
            declaration.getDrivenWidth()
                ? drivenLow + uint64_t(*declaration.getDrivenWidth())
                : UINT64_MAX;
        uint64_t first = std::max(bits.low, drivenLow);
        uint64_t end = std::min(bits.low + bits.width, drivenEnd);
        if (first >= end)
          continue;
        if (!driver.unit || !driver.info->nodeId)
          return emitError(getSemanticLocation(path.declaration))
                     << "specify path to an output that an instance in the "
                        "module drives through a net connection is not "
                        "supported for this driver",
                 failure();
        // The bits of a run in the opposite order are spans of their own.
        uint64_t step = bits.reversed ? 1 : end - first;
        for (uint64_t low = first; low != end; low += step) {
          uint64_t outputLow =
              bits.rootLow + (bits.reversed ? bits.low + bits.width - 1 - low
                                            : low - bits.low);
          if (driver.info->strengthBank &&
              !added
                   .insert({driver.unit, *driver.info->nodeId, outputLow,
                            low - drivenLow, step})
                   .second)
            continue;
          spans.push_back({driver.unit, driver.info->nodeId, outputLow, step,
                           /*procedural=*/false, low - drivenLow,
                           driver.info->drivenWidth});
        }
      }
    return success();
  };
  llvm::StringMap<StringRef> sdfTerminalNames;
  if (!runtimeSDFCalls.empty())
    for (const auto &entry : semanticSymbols) {
      Operation *symbol = entry.second;
      if (isa<semantic::SVNetSymbolOp, semantic::SVVariableSymbolOp>(symbol))
        sdfTerminalNames.try_emplace(getHierarchyName(symbol),
                                     getDebugName(symbol));
    }
  auto addSDFDelayCells = [&](const SimpleTimingPath &path, Operation *driver,
                              ArrayRef<int64_t> delays) -> LogicalResult {
    if (runtimeSDFCalls.empty() || path.inputs.size() != 1)
      return success();
    auto declaration = path.declaration;
    auto body =
        declaration->getParentOfType<semantic::SVInstanceBodySymbolOp>();
    if (!body)
      return success();
    StringRef instance = getHierarchyName(body);
    auto cellType = sim::get<sim::metadata::VpiDefinitionName>(body);
    auto precision = body->getAttrOfType<IntegerAttr>("time_precision_fs");
    StringRef input = sdfTerminalNames.lookup(path.inputs.front().path);
    StringRef output = sdfTerminalNames.lookup(path.output.path);
    if (instance.empty() || !cellType || !precision || input.empty() ||
        output.empty())
      return success();
    SmallVector<std::pair<Operation *, StringRef>, 2> callers;
    for (auto call : runtimeSDFCalls) {
      auto scope = call.getSdfRuntimeAttr().getAs<StringAttr>("scope");
      if (!scope)
        return call.emitOpError("missing runtime SDF annotation root");
      StringRef relative = instance;
      if (relative.consume_front(scope.getValue()) &&
          (relative.empty() || relative.consume_front(".")))
        callers.emplace_back(call, relative);
    }
    if (callers.empty())
      return success();
    // When the driver updates several output nets its single delay bank
    // cannot represent different delays for those outputs.
    auto outputs = continuousDrivers.find(driver);
    if (outputs == continuousDrivers.end() ||
        !llvm::all_of(outputs->second, [&](const DriverInfo &output) {
          return output.path == path.output.path;
        }))
      return success();
    const auto expanded =
        timing::expandGateDelays(delays.data(), delays.size());
    SmallVector<int64_t, 3> cells;
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToEnd(&design.getBody().front());
    for (auto [slot, fs] : llvm::enumerate(expanded)) {
      if (nextStorageId > INT64_MAX || fs < 0 ||
          uint64_t(fs) % designPrecisionFs)
        return declaration.emitOpError("invalid runtime SDF path delay");
      std::string name =
          (path.output.path + ".$sdf_delay_" + Twine(slot)).str();
      if (descriptors.contains(name))
        return declaration.emitOpError("SDF delay cell has no unique storage");
      uint64_t id = nextStorageId++;
      Type type = builder.getI64Type();
      uint64_t scope = getScopeId(driver);
      DescriptorInfo cell{DescriptorInfo::Kind::Storage, id, scope, type,
                          sim::NetResolutionKind::Wire};
      cell.rootType = type;
      descriptors[name] = cell;
      auto storage = sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(declaration), id, scope, type,
          sim::Lifetime::Design, builder.getStringAttr(name),
          builder.getStringAttr("__talos_sdf_delay_cell"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::InitialValue>(
          storage, builder.getI64IntegerAttr(uint64_t(fs) / designPrecisionFs));
      sim::mark<sim::metadata::SdfDelayCell>(storage);
      sim::mark<sim::metadata::InternalState>(storage);
      sdfDelayCaptures[driver].push_back({name, cell});
      cells.push_back(id);
    }
    auto ids = builder.getDenseI64ArrayAttr(cells);
    sdfDelayCells[driver] = ids;
    for (auto [call, relative] : callers)
      sdfCallTargets[call].push_back(builder.getDictionaryAttr({
          builder.getNamedAttr("instance", builder.getStringAttr(relative)),
          builder.getNamedAttr("cell_type", cellType),
          builder.getNamedAttr("input", builder.getStringAttr(input)),
          builder.getNamedAttr("output", builder.getStringAttr(output)),
          builder.getNamedAttr("precision", precision),
          builder.getNamedAttr("cells", ids),
      }));
    return success();
  };
  llvm::DenseMap<Operation *, llvm::StringMap<int32_t>> frozenTimingGroups;
  // The rules of a driver share the snapshots of their inputs, also where parts
  // of it reach different outputs.
  llvm::DenseMap<std::pair<Operation *, uint64_t>, llvm::StringMap<std::string>>
      driverSnapshots;
  for (auto &entry : simpleTimingPaths) {
    StringRef output = entry.getKey();
    SmallVectorImpl<SimpleTimingPath> &paths = entry.getValue();
    SimpleTimingPath &path = paths.front();
    if (llvm::any_of(paths, [&](const SimpleTimingPath &candidate) {
          return candidate.output.rootWidth != path.output.rootWidth;
        })) {
      emitError(getSemanticLocation(path.declaration))
          << "specify paths to one output disagree on its root width";
      invalid = true;
      continue;
    }
    bool hasEdgeSensitive = llvm::any_of(
        paths, [](const SimpleTimingPath &p) { return p.edgeSensitive; });

    // A path delays the drivers of its output net in the module and in the
    // instances in it, but no driver outside of the module
    // (IEEE 1800-2023 30.4.1, 30.6).
    std::string scope;
    if (auto body = path.declaration
                        ->getParentOfType<semantic::SVInstanceBodySymbolOp>())
      scope = (getHierarchyName(body) + ".").str();
    auto drives = [&](const DriverInfo &driver) {
      return driver.path == output ||
             (!scope.empty() && StringRef(driver.path).starts_with(scope) &&
              netName(driver.path) == netName(output));
    };

    SmallVector<TimingDriverSpan> spans;
    for (auto &drivers : continuousDrivers) {
      SmallVector<const DriverInfo *> matching;
      for (const DriverInfo &driver : drivers.second)
        if (drives(driver))
          matching.push_back(&driver);
      while (!matching.empty()) {
        const DriverInfo &first = *matching.pop_back_val();
        SmallVector<const DriverInfo *> equivalent{&first};
        llvm::erase_if(matching, [&](const DriverInfo *candidate) {
          bool same = candidate->drivenLow == first.drivenLow &&
                      candidate->drivenWidth == first.drivenWidth &&
                      candidate->nodeId == first.nodeId;
          if (same)
            equivalent.push_back(candidate);
          return same;
        });
        bool strengthPair =
            equivalent.size() == 2 && equivalent[0]->strengthBank &&
            equivalent[1]->strengthBank &&
            equivalent[0]->strengthBank != equivalent[1]->strengthBank;
        if (equivalent.size() != 1 && !strengthPair) {
          emitError(getSemanticLocation(path.declaration))
              << "specify path destination has an ambiguous continuous "
                 "driver span";
          invalid = true;
          break;
        }
        spans.push_back(
            {drivers.first, first.nodeId, first.drivenLow, first.drivenWidth});
      }
      if (invalid)
        break;
    }
    if (!invalid && failed(addJoinedDrivers(path, scope, spans)))
      invalid = true;
    // The driver map is keyed by operation address; order its spans by driver
    // node and bit range so that the storages created below get the same ids
    // on every compilation.
    llvm::stable_sort(
        spans, [](const TimingDriverSpan &left, const TimingDriverSpan &right) {
          return std::tie(left.nodeID, left.low, left.width) <
                 std::tie(right.nodeID, right.low, right.width);
        });
    bool sawProceduralWriter = false;
    bool sawContinuousStorageWriter = false;
    // IEEE 1800-2023 30.4.1 allows a variable as the destination of any module
    // path. With no continuous driver, its procedural writers are the drivers.
    if (hasEdgeSensitive || spans.empty()) {
      auto descriptor = descriptors.find(output);
      bool directStorage =
          descriptor != descriptors.end() &&
          descriptor->second.kind == DescriptorInfo::Kind::Storage;
      for (Operation *source : sourceUnits) {
        bool procedural = isa<semantic::SVProceduralBlockSymbolOp>(source);
        bool continuous = isa<semantic::SVContinuousAssignSymbolOp>(source);
        if (!procedural && !continuous)
          continue;
        source->walk([&](Operation *nested) {
          auto referenced =
              nested->getAttrOfType<StringAttr>("referenced_path");
          if (!isa<semantic::SVNamedValueExpressionOp,
                   semantic::SVHierarchicalValueExpressionOp>(nested) ||
              !referenced || referenced.getValue() != output ||
              !isWrittenResolutionReference(nested))
            return;
          sawProceduralWriter |= procedural;
          sawContinuousStorageWriter |= continuous && directStorage;
          if (!procedural || !directStorage)
            return;
          auto nodeID = nested->getAttrOfType<IntegerAttr>("node_id");
          if (!nodeID || nodeID.getInt() < 0)
            return;
          spans.push_back({source, nodeID.getValue().getZExtValue(), 0,
                           path.output.rootWidth, true});
        });
      }
      if (sawProceduralWriter &&
          (sawContinuousStorageWriter || (!directStorage && !spans.empty()))) {
        emitError(getSemanticLocation(path.declaration))
            << "edge-sensitive specify path destination mixes continuous and "
               "procedural writers";
        invalid = true;
      }
    }
    if (invalid)
      continue;
    if (spans.empty()) {
      if (hasEdgeSensitive)
        emitError(getSemanticLocation(path.declaration))
            << "edge-sensitive specify path output has no executable "
               "continuous driver or direct procedural writer";
      else
        emitError(getSemanticLocation(path.declaration))
            << "simple specify path output has no continuous driver";
      invalid = true;
      continue;
    }

    bool proceduralSpans = spans.front().procedural;
    if (llvm::any_of(spans, [&](const TimingDriverSpan &span) {
          return span.procedural != proceduralSpans;
        })) {
      emitError(getSemanticLocation(path.declaration))
          << "edge-sensitive specify path destination mixes continuous and "
             "procedural writers";
      invalid = true;
      continue;
    }
    // Every bit named by every path must have one logical owner.  Advance by
    // span endpoints instead of visiting individual bits, so wide packed
    // destinations remain compile-time constant work per driver span.
    for (const SimpleTimingPath &candidate : paths) {
      if (proceduralSpans)
        continue;
      uint64_t next = candidate.output.low;
      uint64_t end = next + candidate.output.width;
      while (next != end) {
        const TimingDriverSpan *owner = nullptr;
        uint64_t ownerEnd = end;
        for (const TimingDriverSpan &span : spans) {
          uint64_t spanEnd = span.low + span.width;
          if (span.low <= next && next < spanEnd) {
            if (owner) {
              emitError(getSemanticLocation(candidate.declaration))
                  << "specify path destination has overlapping continuous "
                     "drivers";
              invalid = true;
              break;
            }
            owner = &span;
            ownerEnd = std::min(end, spanEnd);
          }
          if (next < span.low)
            ownerEnd = std::min(ownerEnd, span.low);
        }
        if (invalid)
          break;
        if (!owner) {
          emitError(getSemanticLocation(candidate.declaration))
              << "specify path destination is not completely driven";
          invalid = true;
          break;
        }
        next = ownerEnd;
      }
      if (invalid)
        break;
    }
    if (invalid)
      continue;

    auto delaysSpan = [](const SimpleTimingPath &candidate,
                         const TimingDriverSpan &span) {
      return std::max(span.low, candidate.output.low) <
             std::min(span.low + span.width,
                      candidate.output.low + candidate.output.width);
    };
    // The inputs of the simple paths to the bits that a driver drives.
    auto getSimplePathInputs = [&](const TimingDriverSpan &span) {
      llvm::StringSet<> inputs;
      for (const SimpleTimingPath &candidate : paths)
        if (!candidate.edgeSensitive && delaysSpan(candidate, span))
          for (const TimingTerminal &input : candidate.inputs)
            inputs.insert(netName(input.path));
      return inputs;
    };
    bool identicalDelays =
        llvm::all_of(paths, [&](const SimpleTimingPath &candidate) {
          return candidate.delays == path.delays;
        });
    // Which bits of the nets that instances in the module read are those of a
    // path input.
    struct JoinedInput {
      StringRef path;
      uint64_t width;
    };
    llvm::DenseMap<uint64_t, SmallVector<JoinedInput, 1>> joinedInputs;
    llvm::StringSet<> followedInputs;
    for (const SimpleTimingPath &candidate : paths)
      for (const TimingTerminal &input : candidate.inputs)
        if (followedInputs.insert(input.path).second)
          for (const JoinedBits &bits :
               getJoinedBits(input.path, input.rootWidth, scope))
            joinedInputs[bits.net].push_back({netName(input.path), bits.width});
    // Adds the signals that reading `path` reads, by the names of the path
    // inputs they are.
    auto addReadSignals = [&](StringRef path, llvm::StringSet<> &signals) {
      StringRef name = netName(path);
      auto descriptor = descriptors.find(path);
      auto joined = descriptor == descriptors.end() ||
                            descriptor->second.kind != DescriptorInfo::Kind::Net
                        ? joinedInputs.end()
                        : joinedInputs.find(descriptor->second.id);
      uint64_t width = 0;
      if (joined != joinedInputs.end())
        for (const JoinedInput &input : joined->second) {
          signals.insert(input.path);
          width += input.width;
        }
      if (!width || width != sim::getPackedWidth(descriptor->second.rootType))
        signals.insert(name);
    };
    enum class DirectInputMatch { Missing, Exact, Superset };
    auto classifyDirectInputs = [&](Operation *unit,
                                    const llvm::StringSet<> &driverInputs) {
      llvm::StringSet<> referencedPaths;
      for (StringRef path : getDriverReadPaths(unit, semanticSymbols))
        addReadSignals(path, referencedPaths);
      bool containsAll = referencedPaths.size() >= driverInputs.size();
      if (containsAll)
        for (StringRef input : driverInputs.keys())
          containsAll &= referencedPaths.contains(input);
      if (!containsAll)
        return DirectInputMatch::Missing;
      return referencedPaths.size() == driverInputs.size()
                 ? DirectInputMatch::Exact
                 : DirectInputMatch::Superset;
    };
    auto hasExactInputs = [&](const TimingDriverSpan &span,
                              bool allowTransitive) {
      Operation *unit = span.unit;
      llvm::StringSet<> driverInputs = getSimplePathInputs(span);
      // Clause 30.4.3 explicitly makes an edge path's arbitrary data-source
      // expression irrelevant to propagation and events. Its functional
      // destination actor therefore needs no dependency relationship to the
      // path source or the preserved metadata expression.
      if (driverInputs.empty())
        return true;
      DirectInputMatch direct = classifyDirectInputs(unit, driverInputs);
      if (direct == DirectInputMatch::Exact)
        return true;
      if (direct == DirectInputMatch::Superset || !allowTransitive)
        return false;
      llvm::StringSet<> transitiveInputs;
      llvm::DenseSet<Operation *> activeDrivers;
      std::function<bool(Operation *)> collect = [&](Operation *driverUnit) {
        if (!activeDrivers.insert(driverUnit).second)
          return false;
        bool valid = true;
        for (StringRef path : getDriverReadPaths(driverUnit, semanticSymbols)) {
          llvm::StringSet<> signals;
          addReadSignals(path, signals);
          for (StringRef signal : signals.keys()) {
            if (driverInputs.contains(signal)) {
              transitiveInputs.insert(signal);
              continue;
            }
            auto driver = wholeDriverActors.find(signal);
            if (driver == wholeDriverActors.end() || !collect(driver->second)) {
              transitiveInputs.insert(signal);
              valid = false;
            }
          }
          if (!valid)
            break;
        }
        activeDrivers.erase(driverUnit);
        return valid;
      };
      bool exact =
          collect(unit) && transitiveInputs.size() == driverInputs.size();
      if (exact)
        for (StringRef input : driverInputs.keys())
          exact &= transitiveInputs.contains(input);
      return exact;
    };
    auto observesAllPathInputsDirectly = [&](const TimingDriverSpan &span) {
      // Extra functional dependencies are safe in the masked plan: a wake
      // with no changed path source has an empty active mask and publishes
      // immediately. A missing path dependency is not safe because its
      // snapshot would remain stale until an unrelated later wake.
      llvm::StringSet<> inputs = getSimplePathInputs(span);
      return inputs.empty() || classifyDirectInputs(span.unit, inputs) !=
                                   DirectInputMatch::Missing;
    };
    auto hasDelayedEdgeDependency = [&](Operation *unit) {
      auto isLiteralZeroDelay = [&](Operation *operation) {
        auto delay = dyn_cast<semantic::SVDelayControlOp>(operation);
        SmallVector<Operation *> children =
            delay ? getChildren(delay) : SmallVector<Operation *>{};
        auto literal =
            children.size() == 1
                ? dyn_cast<semantic::SVIntegerLiteralOp>(children.front())
                : semantic::SVIntegerLiteralOp{};
        if (!literal)
          return false;
        FailureOr<ParsedConstant> value = parseSVInteger(
            literal.getConstantValue(), 64, getSemanticLocation(literal));
        return succeeded(value) && value->unknown.isZero() &&
               value->value.isZero();
      };
      llvm::StringSet<> referencedPaths;
      for (StringRef path : getDriverReadPaths(unit, semanticSymbols))
        referencedPaths.insert(path);
      for (StringRef referenced : referencedPaths.keys()) {
        auto descriptor = descriptors.find(referenced);
        if (descriptor != descriptors.end() && descriptor->second.delayedNet)
          return true;
      }
      for (Operation *source : sourceUnits) {
        if (!isa<semantic::SVProceduralBlockSymbolOp>(source))
          continue;
        bool touchesDependency = false;
        bool containsDelay = false;
        source->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path"))
            touchesDependency |=
                referencedPaths.contains(referenced.getValue());
          containsDelay |= (isa<semantic::SVDelayControlOp>(nested) &&
                            !isLiteralZeroDelay(nested)) ||
                           isa<semantic::SVDelay3ControlOp,
                               semantic::SVOneStepDelayControlOp,
                               semantic::SVCycleDelayControlOp>(nested);
        });
        if (touchesDependency && containsDelay)
          return true;
      }
      return false;
    };

    // A path that gives every transition of the bits it ends at one delay per
    // transition, whichever input bit changes.
    auto isPlainPath = [](const SimpleTimingPath &p) {
      return !p.condition && !p.ifnone && !p.edgeSensitive &&
             p.delays.size() <= 3 && p.pulseRejectLimits == p.delays &&
             p.pulseErrorLimits == p.delays && !p.pulseOnDetect &&
             !p.pulseShowCancelled &&
             llvm::all_of(p.inputs,
                          [](const TimingTerminal &t) { return t.isWhole(); });
    };
    auto isWholeDriver = [](const TimingDriverSpan &span) {
      return !span.procedural && span.driverLow == 0 &&
             span.width == span.driverWidth;
    };
    bool hasExplicitDriverDelay =
        llvm::any_of(spans, [](const TimingDriverSpan &span) {
          return !span.procedural && (span.unit->hasAttr("delay_fs") ||
                                      getRuntimePropagationDelay(span.unit));
        });
    // Gives the driver the larger of the path delay and its own delay, which is
    // the distributed delay on the path, for each of the rise, fall and
    // turn-off transitions (IEEE 1800-2023 28.16, 30.6).
    auto delayDriver = [&](const TimingDriverSpan &span,
                           ArrayRef<int64_t> delays) -> LogicalResult {
      auto transitions = [](ArrayRef<int64_t> delays) {
        return timing::expandGateDelays(delays.data(), delays.size());
      };
      SmallVector<int64_t, 3> effective(delays.begin(), delays.end());
      if (auto distributed =
              span.unit->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
          distributed && !distributed.empty()) {
        std::array<int64_t, 3> larger = transitions(delays);
        std::array<int64_t, 3> driver = transitions(distributed.asArrayRef());
        effective.clear();
        for (auto [own, other] : llvm::zip_equal(larger, driver))
          effective.push_back(std::max(own, other));
      }
      // A path on one concatenation member must not change the statement
      // delay for its siblings (LRM 58410-58418).
      Operation *leaf = nullptr;
      if (span.nodeID && isa<semantic::SVContinuousAssignSymbolOp,
                             semantic::SVPortConnectionOp>(span.unit))
        span.unit->walk([&](Operation *node) {
          auto id = node->getAttrOfType<IntegerAttr>("node_id");
          if (!id || id.getUInt() != *span.nodeID)
            return;
          while (isa<semantic::SVElementSelectExpressionOp,
                     semantic::SVRangeSelectExpressionOp,
                     semantic::SVMemberAccessExpressionOp>(node->getParentOp()))
            node = node->getParentOp();
          if (!isa<semantic::SVAssignmentExpressionOp>(node->getParentOp()))
            leaf = node;
        });
      if (leaf) {
        auto ticks = delayTicks(effective);
        if (!ticks)
          return leaf->emitError(
              "path delay is incompatible with design precision");
        sim::set<sim::metadata::PropagationDelays>(leaf, ticks);
      } else {
        span.unit->setAttr("delay_fs", builder.getDenseI64ArrayAttr(effective));
      }
      mergedPathDrivers.insert(span.unit);
      if (paths.size() == 1 && path.output.isWhole() &&
          span.width == path.output.rootWidth && !hasExplicitDriverDelay)
        return addSDFDelayCells(path, span.unit, effective);
      return success();
    };
    if (spans.size() == 1 && isWholeDriver(spans.front()) &&
        spans.front().low == 0 &&
        spans.front().width == path.output.rootWidth &&
        llvm::all_of(paths,
                     [&](const SimpleTimingPath &p) {
                       return p.output.isWhole() && isPlainPath(p);
                     }) &&
        !getRuntimePropagationDelay(spans.front().unit) && identicalDelays &&
        hasExactInputs(spans.front(), /*allowTransitive=*/true)) {
      if (failed(delayDriver(spans.front(), path.delays)))
        invalid = true;
      continue;
    }
    if (hasExplicitDriverDelay) {
      emitError(getSemanticLocation(path.declaration))
          << "combining a state-dependent, edge-sensitive or partial specify "
             "path with an explicitly delayed driver is not executable yet";
      invalid = true;
      continue;
    }

    struct ProceduralWakeClassification {
      int32_t kind = 0;
      bool ambiguousSourceControl = false;
      Operation *monitorPrimary = nullptr;
    };
    auto classifyProceduralWake = [&](const TimingDriverSpan &span,
                                      const SimpleTimingPath &candidate) {
      ProceduralWakeClassification result;
      auto procedure = cast<semantic::SVProceduralBlockSymbolOp>(span.unit);
      // An implicit-sensitive process is sampled only when every path source
      // is an actual dependency of the process. Otherwise a later, unrelated
      // wake could compare against a stale source snapshot. IEEE 1800-2023
      // 9.4.2.2 gives always @* the sensitivity always_comb has (9.2.2.2.1):
      // every variable it reads.
      auto implicitWake = [&]() {
        ProceduralWakeClassification wake;
        llvm::StringSet<> dependencies;
        span.unit->walk([&](Operation *nested) {
          if (auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path");
              referenced && !isWrittenResolutionReference(nested))
            dependencies.insert(referenced.getValue());
        });
        bool observesEverySource =
            llvm::all_of(candidate.inputs, [&](const TimingTerminal &input) {
              return dependencies.contains(input.path);
            });
        wake.kind = observesEverySource ? 2 : 0;
        return wake;
      };
      if (procedure.getProcedureKind() ==
              semantic::SVProceduralBlockKind::AlwaysComb ||
          procedure.getProcedureKind() ==
              semantic::SVProceduralBlockKind::AlwaysLatch)
        return implicitWake();

      std::function<Operation *(Operation *)> leadingStatement =
          [&](Operation *statement) -> Operation * {
        if (!isa<semantic::SVBlockStatementOp, semantic::SVStatementListOp>(
                statement))
          return statement;
        SmallVector<Operation *> children = getChildren(statement);
        return children.empty() ? nullptr : leadingStatement(children.front());
      };
      SmallVector<Operation *> body = getChildren(span.unit);
      Operation *leading =
          body.empty() ? nullptr : leadingStatement(body.front());
      SmallVector<Operation *> timedChildren =
          leading ? getChildren(leading) : SmallVector<Operation *>{};
      if (timedChildren.empty())
        return result;
      if (isa<semantic::SVImplicitEventControlOp>(timedChildren.front()))
        return implicitWake();
      // IEEE 1800-2017 9.4.2 and 30.4.3: a procedural control may wake
      // more often than the declared module-path edge, but it must cover
      // every transition that can activate that path. Keep this lattice
      // explicit so broader controls use snapshot qualification without an
      // observer, while narrower controls remain diagnosed.
      auto eventCoversPathEdge = [&](int32_t eventEdge) {
        if (candidate.edgeIdentifier == 0)
          return eventEdge == 0;
        if (candidate.edgeIdentifier == 1)
          return eventEdge == 0 || eventEdge == 1 || eventEdge == 3;
        if (candidate.edgeIdentifier == 2)
          return eventEdge == 0 || eventEdge == 2 || eventEdge == 3;
        return eventEdge == 0 || eventEdge == 3;
      };
      auto eventExactlyMatchesPathEdge = [&](int32_t eventEdge) {
        return candidate.edgeIdentifier == eventEdge;
      };
      if (auto list =
              dyn_cast<semantic::SVEventListControlOp>(timedChildren.front())) {
        for (Operation *member : getChildren(list)) {
          auto event = dyn_cast<semantic::SVSignalEventControlOp>(member);
          SmallVector<Operation *> eventChildren =
              event ? getChildren(event) : SmallVector<Operation *>{};
          Operation *primary =
              eventChildren.empty() ? nullptr : eventChildren.front();
          auto directPath =
              primary ? primary->getAttrOfType<StringAttr>("referenced_path")
                      : StringAttr{};
          bool directNamed =
              isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                              semantic::SVHierarchicalValueExpressionOp>(
                  primary);
          int32_t eventEdge =
              event ? static_cast<int32_t>(event.getEdgeKind()) : -1;
          bool edgeMatches = eventCoversPathEdge(eventEdge);
          if (event && candidate.inputs.size() == 1 &&
              candidate.inputs.front().isWhole() && directNamed && directPath &&
              directPath.getValue() == candidate.inputs.front().path &&
              edgeMatches) {
            // IEEE 1800-2023 30.4.3 qualifies a module path from the declared
            // source transition. A snapshot taken when the process wakes is
            // exact if every change of the source wakes it: wakes from other
            // members then produce an empty difference mask. A posedge or
            // negedge member misses the opposite edge, which leaves the
            // snapshot stale, so its observer monitors the source.
            result.kind = 2;
            if (eventEdge == 1 || eventEdge == 2)
              result.monitorPrimary = primary;
            return result;
          }
          bool derivedSource = false;
          if (primary && candidate.inputs.size() == 1)
            primary->walk([&](Operation *nested) {
              auto referenced =
                  nested->getAttrOfType<StringAttr>("referenced_path");
              derivedSource |= referenced && referenced.getValue() ==
                                                 candidate.inputs.front().path;
            });
          if (derivedSource && !isAddressableExpression(primary)) {
            // IEEE 1800-2017 9.4.2 reevaluates a computed primary for each
            // constituent dependency. Monitor the Clause 30.4 source there
            // even when the derived value itself does not wake the writer.
            result.kind = 2;
            result.monitorPrimary = primary;
            return result;
          }
        }
        return result;
      }
      auto event =
          dyn_cast<semantic::SVSignalEventControlOp>(timedChildren.front());
      SmallVector<Operation *> eventChildren =
          event ? getChildren(event) : SmallVector<Operation *>{};
      Operation *primary =
          eventChildren.empty() ? nullptr : eventChildren.front();
      auto directPath =
          primary ? primary->getAttrOfType<StringAttr>("referenced_path")
                  : StringAttr{};
      bool directNamed =
          isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                          semantic::SVHierarchicalValueExpressionOp>(primary);
      int32_t eventEdge =
          event ? static_cast<int32_t>(event.getEdgeKind()) : -1;
      bool sameDirectSource =
          event && candidate.inputs.size() == 1 &&
          candidate.inputs.front().isWhole() && directNamed && directPath &&
          directPath.getValue() == candidate.inputs.front().path;
      bool exactWake =
          sameDirectSource && eventExactlyMatchesPathEdge(eventEdge);
      result.kind = exactWake                                            ? 1
                    : sameDirectSource && eventCoversPathEdge(eventEdge) ? 2
                                                                         : 0;
      timedChildren.front()->walk([&](Operation *nested) {
        auto referenced = nested->getAttrOfType<StringAttr>("referenced_path");
        if (referenced && candidate.inputs.size() == 1 &&
            referenced.getValue() == candidate.inputs.front().path)
          result.ambiguousSourceControl = true;
      });
      result.ambiguousSourceControl &= !sameDirectSource;
      if (result.ambiguousSourceControl) {
        // IEEE 1800-2017 30.4 qualifies from the declared source transition,
        // not from a later change of the derived control. Clause 9.4.2 gives
        // an outlined computed primary an independent reevaluation on every
        // constituent dependency, so it can retain exact source qualification.
        if (primary && !isAddressableExpression(primary)) {
          result.kind = 2;
          result.monitorPrimary = primary;
        } else {
          result.kind = 0;
        }
      }
      return result;
    };

    // At least one direct writer must observe each edge path exactly. Other
    // writers of the same storage are retained as explicit cancellation-only
    // sites so an unqualified procedural write can override a pending path.
    for (const SimpleTimingPath &candidate : paths) {
      bool hasProceduralSpan = false;
      bool hasQualifyingWake = false;
      for (const TimingDriverSpan &span : spans) {
        uint64_t begin = std::max(span.low, candidate.output.low);
        uint64_t end = std::min(span.low + span.width,
                                candidate.output.low + candidate.output.width);
        if (begin >= end || !span.procedural)
          continue;
        auto procedure = cast<semantic::SVProceduralBlockSymbolOp>(span.unit);
        if (procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Initial ||
            procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Final)
          continue;
        hasProceduralSpan = true;
        ProceduralWakeClassification wake =
            classifyProceduralWake(span, candidate);
        hasQualifyingWake |= wake.kind == 1 || wake.kind == 2;
      }
      if (invalid)
        break;
      if (hasProceduralSpan && !hasQualifyingWake) {
        emitError(getSemanticLocation(candidate.declaration))
            << (candidate.edgeSensitive ? "edge-sensitive " : "simple ")
            << "procedural specify path source is not "
               "observed by a direct event control or implicit sensitivity";
        invalid = true;
        break;
      }
    }
    if (invalid)
      continue;

    for (const TimingDriverSpan &span : spans) {
      bool used = llvm::any_of(paths, [&](const SimpleTimingPath &candidate) {
        return delaysSpan(candidate, span);
      });
      if (!used)
        continue;
      if (!span.nodeID) {
        emitError(getSemanticLocation(path.declaration))
            << "split specify path driver has no stable lvalue identity";
        invalid = true;
        break;
      }
      if (span.procedural) {
        bool invalidWakeShape = false;
        std::function<Operation *(Operation *)> leadingStatement =
            [&](Operation *statement) -> Operation * {
          if (!isa<semantic::SVBlockStatementOp, semantic::SVStatementListOp>(
                  statement))
            return statement;
          SmallVector<Operation *> children = getChildren(statement);
          return children.empty() ? nullptr
                                  : leadingStatement(children.front());
        };
        SmallVector<Operation *> procedureChildren = getChildren(span.unit);
        Operation *leading = procedureChildren.empty()
                                 ? nullptr
                                 : leadingStatement(procedureChildren.front());
        auto procedure = cast<semantic::SVProceduralBlockSymbolOp>(span.unit);
        if (procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Initial ||
            procedure.getProcedureKind() ==
                semantic::SVProceduralBlockKind::Final) {
          emitError(getSemanticLocation(path.declaration))
              << "edge-sensitive specify path requires a recurring direct "
                 "procedural destination writer";
          invalid = true;
          break;
        }
        bool implicit = procedure.getProcedureKind() ==
                            semantic::SVProceduralBlockKind::AlwaysComb ||
                        procedure.getProcedureKind() ==
                            semantic::SVProceduralBlockKind::AlwaysLatch;
        if (!implicit &&
            !isa_and_nonnull<semantic::SVTimedStatementOp>(leading))
          invalidWakeShape = true;
        span.unit->walk([&](semantic::SVTimedStatementOp timed) {
          if (timed == leading)
            return;
          SmallVector<Operation *> children = getChildren(timed);
          if (children.empty() ||
              !isa<semantic::SVDelayControlOp>(children.front()))
            invalidWakeShape = true;
        });
        if (invalidWakeShape) {
          emitError(getSemanticLocation(path.declaration))
              << "edge-sensitive procedural specify path requires one outer "
                 "wake point; nested event controls are not executable yet";
          invalid = true;
          break;
        }
        // A delayed direct writer retains its qualification time in the
        // coroutine frame. Lowering subtracts the elapsed procedural delay
        // from the module-path delay (IEEE 1800-2017 30.4-30.5).
      }
      if (!span.procedural && hasEdgeSensitive &&
          hasDelayedEdgeDependency(span.unit)) {
        emitError(getSemanticLocation(path.declaration))
            << "edge-sensitive specify path has an internally delayed "
               "destination dependency; same-time path qualification cannot "
               "be paired safely";
        invalid = true;
        break;
      }
      if (!span.procedural && !observesAllPathInputsDirectly(span)) {
        // A driver that sees the inputs through other nets of the module
        // takes the delay itself where every path to it has the same one.
        SmallVector<const SimpleTimingPath *> delaying;
        for (const SimpleTimingPath &candidate : paths)
          if (delaysSpan(candidate, span))
            delaying.push_back(&candidate);
        const SimpleTimingPath &first = *delaying.front();
        if (isWholeDriver(span) &&
            llvm::all_of(delaying,
                         [&](const SimpleTimingPath *candidate) {
                           return candidate->output.low <= span.low &&
                                  span.low + span.width <=
                                      candidate->output.low +
                                          candidate->output.width &&
                                  isPlainPath(*candidate) &&
                                  candidate->delays == first.delays;
                         }) &&
            hasExactInputs(span, /*allowTransitive=*/true)) {
          if (failed(delayDriver(span, first.delays))) {
            invalid = true;
            break;
          }
          continue;
        }
        emitError(getSemanticLocation(path.declaration))
            << "simple specify path driver must directly observe every "
               "declared whole input";
        invalid = true;
        break;
      }

      llvm::StringMap<std::string> &snapshots =
          driverSnapshots[{span.unit, *span.nodeID}];
      for (const SimpleTimingPath &candidate : paths)
        for (const TimingTerminal &input : candidate.inputs) {
          if (snapshots.count(input.path) || !delaysSpan(candidate, span))
            continue;
          auto inputDescriptor = descriptors.find(input.path);
          Type snapshotType =
              inputDescriptor == descriptors.end()
                  ? Type{}
                  : sim::getPackedScalarType(inputDescriptor->second.type);
          std::optional<unsigned> descriptorWidth =
              inputDescriptor == descriptors.end()
                  ? std::nullopt
                  : sim::getPackedWidth(inputDescriptor->second.type);
          std::string snapshotPath =
              (output + ".$timing_path_snapshot_" + Twine(*span.nodeID) + "_" +
               Twine(snapshots.size()))
                  .str();
          if (!snapshotType || !descriptorWidth ||
              *descriptorWidth != input.rootWidth ||
              descriptors.count(snapshotPath) || nextStorageId == UINT64_MAX) {
            emitError(getSemanticLocation(candidate.declaration))
                << "specify path source has no unique packed snapshot";
            invalid = true;
            break;
          }
          uint64_t snapshotId = nextStorageId++;
          uint64_t scopeId = getScopeId(span.unit);
          DescriptorInfo snapshot{DescriptorInfo::Kind::Storage, snapshotId,
                                  scopeId, snapshotType,
                                  sim::NetResolutionKind::Wire};
          snapshot.rootType = snapshotType;
          descriptors[snapshotPath] = snapshot;
          sim::SimStorageDeclOp::create(
              builder, getSemanticLocation(candidate.declaration), snapshotId,
              scopeId, snapshotType, sim::Lifetime::Design,
              builder.getStringAttr(snapshotPath),
              builder.getStringAttr("__talos_timing_path_snapshot"),
              schedule::ComputeObservabilityKindAttr{},
              sim::VPITypeSemanticsAttr{});
          snapshots.try_emplace(input.path, std::move(snapshotPath));
        }
      if (invalid)
        break;

      llvm::StringMap<int32_t> &groups = frozenTimingGroups[span.unit];
      for (const SimpleTimingPath &candidate : paths) {
        uint64_t intersectionLow = std::max(span.low, candidate.output.low);
        uint64_t intersectionEnd =
            std::min(span.low + span.width,
                     candidate.output.low + candidate.output.width);
        if (intersectionLow >= intersectionEnd)
          continue;
        uint64_t intersectionWidth = intersectionEnd - intersectionLow;
        std::string groupKey;
        groupKey += Twine(output.size()).str();
        groupKey.push_back(':');
        groupKey += output;
        groupKey.push_back(';');
        groupKey += candidate.full ? "F;" : "P;";
        // IEEE 1800-2017 30.4.4.4 permits a simple ifnone path to be the
        // fallback for edge-sensitive conditional paths over the same
        // connection. Edge qualification therefore cannot participate in
        // the condition-group identity; terminal selections and connection
        // kind below still keep unrelated fallback sets disjoint.
        for (const TimingTerminal &input : candidate.inputs) {
          groupKey += Twine(input.path.size()).str();
          groupKey.push_back(':');
          groupKey += input.path;
          groupKey +=
              (":" + Twine(input.low) + ":" + Twine(input.width) + ";").str();
        }
        groupKey += ("->" + Twine(candidate.output.low) + ":" +
                     Twine(candidate.output.width))
                        .str();
        auto [group, inserted] =
            groups.try_emplace(groupKey, static_cast<int32_t>(groups.size()));
        (void)inserted;
        SmallVector<Attribute> inputAttrs;
        SmallVector<Attribute> snapshotAttrs;
        SmallVector<int64_t> inputLows;
        SmallVector<int64_t> inputWidths;
        SmallVector<int64_t> inputLsbs;
        for (const TimingTerminal &input : candidate.inputs) {
          uint64_t inputLow = input.low;
          uint64_t inputWidth = input.width;
          if (!candidate.full && !candidate.edgeSensitive) {
            inputLow += intersectionLow - candidate.output.low;
            inputWidth = intersectionWidth;
          }
          inputAttrs.push_back(builder.getStringAttr(input.path));
          snapshotAttrs.push_back(
              builder.getStringAttr(snapshots.lookup(input.path)));
          inputLows.push_back(static_cast<int64_t>(inputLow));
          inputWidths.push_back(static_cast<int64_t>(inputWidth));
          inputLsbs.push_back(static_cast<int64_t>(input.lsb));
        }
        StringAttr edgePendingPath;
        StringAttr edgeEpochPath;
        if (candidate.edgeSensitive) {
          if (span.driverWidth > UINT32_MAX) {
            emitError(getSemanticLocation(candidate.declaration))
                << "edge-sensitive specify path destination is too wide for "
                   "packed qualification state";
            invalid = true;
            break;
          }
          uint64_t stateIndex = frozenTimingRules[span.unit].size();
          std::string prefix = (output + ".$timing_path_edge_" +
                                Twine(*span.nodeID) + "_" + Twine(stateIndex))
                                   .str();
          auto addEdgeState = [&](StringRef suffix, Type type,
                                  StringRef debugName) -> StringAttr {
            std::string statePath = (Twine(prefix) + suffix).str();
            if (descriptors.count(statePath) || nextStorageId == UINT64_MAX)
              return {};
            uint64_t id = nextStorageId++;
            uint64_t scopeId = getScopeId(span.unit);
            DescriptorInfo descriptor{DescriptorInfo::Kind::Storage, id,
                                      scopeId, type,
                                      sim::NetResolutionKind::Wire};
            descriptor.rootType = type;
            descriptors[statePath] = descriptor;
            sim::SimStorageDeclOp::create(
                builder, getSemanticLocation(candidate.declaration), id,
                scopeId, type, sim::Lifetime::Design,
                builder.getStringAttr(statePath),
                builder.getStringAttr(debugName),
                schedule::ComputeObservabilityKindAttr{},
                sim::VPITypeSemanticsAttr{});
            return builder.getStringAttr(statePath);
          };
          edgePendingPath = addEdgeState(
              ".$pending", builder.getIntegerType(span.driverWidth),
              "__talos_timing_path_edge_pending");
          edgeEpochPath = addEdgeState(".$epoch", builder.getI64Type(),
                                       "__talos_timing_path_edge_epoch");
          if (!edgePendingPath || !edgeEpochPath) {
            emitError(getSemanticLocation(candidate.declaration))
                << "edge-sensitive specify path has no unique qualification "
                   "state";
            invalid = true;
            break;
          }
        }
        ArrayAttr inputs = builder.getArrayAttr(inputAttrs);
        ArrayAttr snapshotPaths = builder.getArrayAttr(snapshotAttrs);
        auto selection = sim::TimingPathSelectionAttr::get(
            context, builder.getDenseI64ArrayAttr(inputLows),
            builder.getDenseI64ArrayAttr(inputWidths),
            builder.getDenseI64ArrayAttr(inputLsbs),
            intersectionLow - span.low + span.driverLow, intersectionWidth,
            span.driverWidth, candidate.full, *span.nodeID);
        sim::TimingPathEdgeAttr edge;
        if (candidate.edgeSensitive)
          edge = sim::TimingPathEdgeAttr::get(context, candidate.edgeIdentifier,
                                              candidate.edgePolarity,
                                              edgePendingPath, edgeEpochPath);
        std::optional<uint64_t> conditionNode;
        if (candidate.condition) {
          auto nodeID =
              candidate.condition->getAttrOfType<IntegerAttr>("node_id");
          if (!nodeID) {
            emitError(getSemanticLocation(candidate.declaration))
                << "conditional specify path condition has no stable node ID";
            invalid = true;
            break;
          }
          conditionNode = nodeID.getValue().getZExtValue();
        }
        auto condition = sim::TimingPathConditionAttr::get(
            context,
            candidate.condition ? sim::TimingPathConditionKind::If
            : candidate.ifnone  ? sim::TimingPathConditionKind::IfNone
                                : sim::TimingPathConditionKind::Unconditional,
            group->second, conditionNode, FlatSymbolRefAttr{}, ArrayAttr{});
        Operation *monitorPrimary = nullptr;
        sim::TimingPathProceduralAttr procedural;
        if (span.procedural) {
          auto descriptor = descriptors.find(output);
          ProceduralWakeClassification wake =
              classifyProceduralWake(span, candidate);
          monitorPrimary = wake.monitorPrimary;
          // Kind 3 is an explicit cancellation-only writer. It never performs
          // snapshot-based edge qualification; the path-level validation above
          // proves that another writer observes this source exactly.
          procedural = sim::TimingPathProceduralAttr::get(
              context, descriptor->second.id, wake.kind == 0 ? 3 : wake.kind,
              wake.monitorPrimary != nullptr);
        }
        // Delays and pulse limits stay in femtoseconds until the unit's
        // design precision is known.
        frozenTimingRules[span.unit].push_back(sim::TimingPathRuleAttr::get(
            context, inputs, snapshotPaths, candidate.polarity,
            builder.getDenseI64ArrayAttr(candidate.delays),
            builder.getDenseI64ArrayAttr(candidate.pulseRejectLimits),
            builder.getDenseI64ArrayAttr(candidate.pulseErrorLimits),
            candidate.pulseOnDetect, candidate.pulseShowCancelled, selection,
            edge, procedural, condition));
        if (monitorPrimary) {
          if (!edge) {
            emitError(getSemanticLocation(candidate.declaration))
                << "monitored procedural specify path has no edge "
                   "qualification state";
            invalid = true;
            break;
          }
          SmallVector<Attribute> monitorRules;
          if (auto existing = monitorPrimary->getAttrOfType<ArrayAttr>(
                  timingPathMonitorRulesAttrName))
            llvm::append_range(monitorRules, existing.getValue());
          monitorRules.push_back(sim::TimingPathMonitorAttr::get(
              context, inputs, snapshotPaths, selection, edge, condition));
          monitorPrimary->setAttr(timingPathMonitorRulesAttrName,
                                  builder.getArrayAttr(monitorRules));
        }
      }
      if (invalid)
        break;
    }
  }
  for (auto &entry : frozenTimingRules)
    entry.first->setAttr("talos.timing_path_rules",
                         builder.getArrayAttr(entry.second));
  if (invalid)
    return abort();
}

} // namespace talos::simlowering
