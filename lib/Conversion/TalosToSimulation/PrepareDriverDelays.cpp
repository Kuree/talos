//===- PrepareDriverDelays.cpp - Module path registrations ----------------===//
//
// Freeze the same port pairs, guards and limits for nets and variables. The
// driver of a net retains its own distributed delay (30.6).
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareNetTopology.h"
#include "PrepareTopology.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Runtime/SDFAnnotator.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

// Finds what drives the bits of a module's output from inside the module.
// Several outputs, also of other modules, can share one collapsed net, so the
// search follows the names in the module and not the nets: each output takes
// its own delay before they resolve together (28.12, 30.6).
class PathSources {
public:
  struct Run {
    StringRef path;
    uint64_t low, output, width;
  };
  struct Driven {
    uint64_t low;
    NetPathSource source;
    /// The construct that a driver belongs to; null for a switch.
    Operation *origin = nullptr;
    /// False for the input of a MOS switch.
    bool drives = true;
    /// False for the output of a unidirectional MOS switch.
    bool reads = false;
    /// Enclosing module instance body of a switch terminal.
    Operation *module = nullptr;
  };

private:
  struct Neighbor {
    NamedNetBits from, to;
    uint64_t width;
  };
  llvm::StringMap<SmallVector<Neighbor, 2>> neighbors;
  llvm::StringMap<SmallVector<Driven, 2>> driven;

public:
  PathSources(const ContinuousDriverMap &drivers, const NetNameTopology &names,
              const llvm::StringMap<DescriptorInfo> &descriptors) {
    for (const NetNameTopology::Join &join : names.joins) {
      neighbors[join.lhs.path].push_back({join.lhs, join.rhs, join.width});
      neighbors[join.rhs.path].push_back({join.rhs, join.lhs, join.width});
    }
    llvm::DenseSet<std::pair<uint64_t, uint64_t>> seen;
    for (const auto &entry : drivers)
      for (const DriverInfo &driver : entry.second)
        if (seen.insert({driver.descriptor.id, driver.drivenLow}).second)
          driven[driver.path].push_back(
              {driver.drivenLow,
               {driver.descriptor, 0, driver.drivenLow, 0, driver.drivenWidth},
               entry.first});
    for (const NetNameTopology::SwitchTerminal &terminal : names.terminals) {
      auto net = descriptors.find(terminal.bits.path);
      if (net != descriptors.end())
        driven[terminal.bits.path].push_back(
            {terminal.bits.low,
             {net->second, terminal.control, terminal.bits.low, 0,
              terminal.width},
             terminal.load,
             terminal.drives,
             terminal.reads,
             terminal.module});
    }
    // The drivers come from a table without an order.
    for (auto &entry : driven)
      llvm::sort(entry.second, [](const Driven &lhs, const Driven &rhs) {
        return std::tie(lhs.source.control, lhs.source.descriptor.id, lhs.low) <
               std::tie(rhs.source.control, rhs.source.descriptor.id, rhs.low);
      });
  }

  /// Extends `runs` with all names in `scope` that share bits with them, and
  /// calls `visit` with the net path, each driver of these bits, its lowest bit
  /// there, the lowest output bit that it drives, and the number of bits.
  void follow(SmallVectorImpl<Run> &runs, StringRef scope,
              llvm::function_ref<void(StringRef, const Driven &, uint64_t,
                                      uint64_t, uint64_t)>
                  visit) const {
    auto covered = [](const Run &outer, const Run &inner) {
      return outer.path == inner.path && inner.low >= outer.low &&
             inner.low - outer.low == inner.output - outer.output &&
             inner.low + inner.width <= outer.low + outer.width;
    };
    for (size_t index = 0; index != runs.size(); ++index) {
      Run run = runs[index];
      // The part of `run` in [low, low + width).
      auto overlap = [&](uint64_t low, uint64_t width) {
        uint64_t begin = std::max(low, run.low);
        uint64_t end = std::min(low + width, run.low + run.width);
        return std::pair(begin, end > begin ? end - begin : 0);
      };
      if (auto found = driven.find(run.path); found != driven.end())
        for (const Driven &bits : found->second) {
          auto [low, width] = overlap(bits.low, bits.source.width);
          if (width)
            visit(run.path, bits, low, run.output + (low - run.low), width);
        }
      auto found = neighbors.find(run.path);
      if (found == neighbors.end())
        continue;
      for (const Neighbor &join : found->second) {
        if (!StringRef(join.to.path).starts_with(scope))
          continue;
        auto [low, width] = overlap(join.from.low, join.width);
        Run next{join.to.path, join.to.low + (low - join.from.low),
                 run.output + (low - run.low), width};
        if (width && llvm::none_of(runs, [&](const Run &known) {
              return covered(known, next);
            }))
          runs.push_back(next);
      }
    }
  }

  /// For an input port `load`, only the incoming connection precedes the
  /// delay. A switch in a nested module stays on the visible side of a parent
  /// output's delay when it only reads the port (MOS input) or sits on a child
  /// path input that is not also a path output of that child (IEEE 1800-2023
  /// 28.7, 30.5.3, 30.6).
  void collect(StringRef output, StringRef scope, Operation *ownerModule,
               uint64_t width, Operation *load,
               const llvm::StringSet<> &pathInputs,
               const llvm::StringSet<> &pathOutputs,
               SmallVectorImpl<NetPathSource> &sources) const {
    SmallVector<Run> runs{{output, 0, 0, width}};
    follow(runs, scope,
           [&](StringRef path, const Driven &bits, uint64_t low,
               uint64_t outputLow, uint64_t width) {
             if (load && bits.origin != load)
               return;
             if (bits.module && ownerModule && bits.module != ownerModule) {
               if (!bits.drives)
                 return;
               if (bits.reads && pathInputs.contains(path) &&
                   !pathOutputs.contains(path))
                 return;
             }
             NetPathSource &source = sources.emplace_back(bits.source);
             source.low = low;
             source.outputLow = outputLow;
             source.width = width;
           });
  }
};

/// The source ports of an input port with an interconnect delay (32.4.4).
struct LoadSources {
  /// The net or variable of each source port, and whether it alone drives the
  /// load.
  llvm::MapVector<StringRef, bool> ports;
  /// Other ports with interconnect delays through which the signal comes.
  SmallVector<StringRef> outer;
  /// The actual is an expression or a variable and not a net.
  bool anyPort = true;
};

LoadSources findLoadSources(
    ArrayRef<const NetNameTopology::Load *> loads, const PathSources &sources,
    const llvm::StringMap<semantic::SVPortConnectionOp> &sourcePorts,
    const llvm::StringMap<Operation *> &symbols,
    llvm::function_ref<bool(StringRef)> isLoad) {
  LoadSources result;
  SmallVector<PathSources::Run> runs;
  for (const NetNameTopology::Load *load : loads)
    runs.push_back(
        {load->source.path, load->source.low, load->low, load->width});
  if (runs.empty())
    return result;
  result.anyPort = false;
  using Key = std::tuple<uint64_t, uint64_t, uint64_t, Operation *>;
  auto keyOf = [](const PathSources::Driven &bits) {
    return Key{bits.source.control, bits.source.descriptor.id, bits.low,
               bits.origin};
  };
  llvm::SetVector<Key> all;
  sources.follow(runs, "",
                 [&](StringRef, const PathSources::Driven &bits, uint64_t,
                     uint64_t, uint64_t) {
                   if (bits.drives)
                     all.insert(keyOf(bits));
                 });
  for (const PathSources::Run &run : runs) {
    if (sourcePorts.contains(run.path))
      result.ports.insert({run.path, false});
    if (isLoad(run.path) && !llvm::is_contained(result.outer, run.path))
      result.outer.push_back(run.path);
  }
  // An output variable drives the net through its connection.
  auto portOf = [](const Key &key) -> StringRef {
    auto port =
        dyn_cast_or_null<semantic::SVPortConnectionOp>(std::get<3>(key));
    return port ? port.getInternalPath().value_or(StringRef()) : StringRef();
  };
  for (const Key &key : all)
    if (auto port = sourcePorts.find(portOf(key)); port != sourcePorts.end())
      result.ports.insert({port->getKey(), false});
  for (auto &[port, sole] : result.ports) {
    llvm::DenseSet<Key> inside;
    if (auto symbol = symbols.find(port); symbol != symbols.end())
      if (auto body = symbol->second
                          ->getParentOfType<semantic::SVInstanceBodySymbolOp>()) {
        std::string scope = (getHierarchyName(body) + ".").str();
        SmallVector<PathSources::Run> own{{port, 0, 0, UINT64_MAX / 2}};
        sources.follow(own, scope,
                       [&](StringRef, const PathSources::Driven &bits, uint64_t,
                           uint64_t, uint64_t) { inside.insert(keyOf(bits)); });
      }
    sole = llvm::all_of(all, [&](const Key &key) {
      return portOf(key) == port || inside.contains(key);
    });
  }
  return result;
}

} // namespace

void DesignPreparation::prepareDriverDelays() {
  if (auto text = semanticRoot->getAttrOfType<StringAttr>("sdf_table")) {
    sdfTable = sdf::Table::decode(text.getValue());
    if (!sdfTable) {
      semanticRoot.emitError("the SDF data is damaged");
      invalid = true;
      return abort();
    }
  }
  if (simpleTimingPaths.empty())
    return;
  PathSources sourcesOf(continuousDrivers, netNames, descriptors);
  SmallVector<StringRef> outputs;
  for (const auto &entry : simpleTimingPaths)
    outputs.push_back(entry.getKey());
  // Children must resolve before their parents, also when both ports
  // have the same net descriptor. Keep declaration order within a site.
  llvm::sort(outputs, [](StringRef a, StringRef b) {
    auto depth = [](StringRef output) { return output.count('.'); };
    return depth(a) != depth(b) ? depth(a) > depth(b) : a < b;
  });
  SmallVector<uint64_t> outputNets;
  llvm::StringMap<int64_t> moduleNumbers;
  llvm::StringMap<semantic::SVPortConnectionOp> sourcePorts;
  llvm::DenseMap<Operation *, SmallVector<const NetNameTopology::Load *, 1>>
      loads;
  if (sdfTable) {
    for (const NetNameTopology::Load &load : netNames.loads)
      loads[load.connection].push_back(&load);
    semanticRoot->walk([&](semantic::SVPortConnectionOp connection) {
      if (auto path = connection.getInternalPath();
          path && connection.getDirection() !=
                      semantic::SVArgumentDirection::In)
        sourcePorts.try_emplace(*path, connection);
    });
  }
  auto loadAt = [&](StringRef path) -> semantic::SVPortConnectionOp {
    auto found = simpleTimingPaths.find(path);
    if (found == simpleTimingPaths.end())
      return {};
    return dyn_cast<semantic::SVPortConnectionOp>(
        found->second.front().declaration);
  };
  // The nets and variables by hierarchical name.
  llvm::StringMap<Operation *> terminals;
  if (llvm::any_of(simpleTimingPaths, [](const auto &entry) {
        return isa<semantic::SVPortConnectionOp>(
            entry.second.front().declaration);
      }))
    for (const auto &entry : semanticSymbols)
      if (isa<semantic::SVNetSymbolOp, semantic::SVVariableSymbolOp>(
              entry.second))
        terminals.try_emplace(getHierarchyName(entry.second), entry.second);
  auto moduleOf = [&](Operation *declaration, StringRef output) {
    // The connection of a port is outside of its module.
    if (isa<semantic::SVPortConnectionOp>(declaration))
      declaration = terminals.lookup(output);
    return declaration
               ? declaration->getParentOfType<semantic::SVInstanceBodySymbolOp>()
               : semantic::SVInstanceBodySymbolOp{};
  };
  // The row of a port in the table of SDF.
  auto rowOf = [&](Operation *connection) -> std::optional<uint32_t> {
    auto row = connection->getAttrOfType<IntegerAttr>("sdf_row");
    if (!row || !sdfTable || row.getValue().uge(sdfTable->ports.size()))
      return std::nullopt;
    return static_cast<uint32_t>(row.getInt());
  };
  llvm::StringSet<> pathInputs, pathOutputs;
  for (const auto &entry : simpleTimingPaths)
    for (const SimpleTimingPath &candidate : entry.second) {
      if (isa<semantic::SVPortConnectionOp>(candidate.declaration))
        continue;
      pathOutputs.insert(entry.getKey());
      for (const TimingTerminal &input : candidate.inputs)
        pathInputs.insert(input.path);
    }
  for (StringRef output : outputs) {
    auto &paths = simpleTimingPaths.find(output)->second;
    auto &path = paths.front();
    auto descriptor = descriptors.find(output);
    if (descriptor == descriptors.end() ||
        (descriptor->second.kind != DescriptorInfo::Kind::Storage &&
         descriptor->second.kind != DescriptorInfo::Kind::Net)) {
      emitError(getSemanticLocation(path.declaration))
          << "specify path needs a net or variable output";
      return abort();
    }
    const DescriptorInfo destination = descriptor->second;
    auto width = sim::getPackedWidth(destination.type);
    if (!width || llvm::any_of(paths, [&](const SimpleTimingPath &p) {
          return p.output.rootWidth != *width;
        })) {
      emitError(getSemanticLocation(path.declaration))
          << "specify path output needs an integral type";
      return abort();
    }
    uint64_t site = destination.id;
    SmallVector<NetPathSource, 1> sources;
    int64_t moduleNumber = -1;
    if (destination.kind == DescriptorInfo::Kind::Net) {
      site = preparedTimingPaths.size();
      std::string scope;
      Operation *body = moduleOf(path.declaration, output);
      if (body)
        scope = (getHierarchyName(body) + ".").str();
      // An interconnect delay lies in front of the input port. The switches of
      // the module are behind it and read the delayed net (32.4.4).
      auto load = dyn_cast<semantic::SVPortConnectionOp>(path.declaration);
      sourcesOf.collect(output, scope, body, *width, load, pathInputs,
                        pathOutputs, sources);
      outputNets.push_back(destination.id);
      if (!scope.empty())
        moduleNumber = moduleNumbers.try_emplace(scope, moduleNumbers.size())
                           .first->second;
    } else {
      bool hasDelayedContinuousAssign = false;
      for (Operation *source : sourceUnits) {
        if (!isa<semantic::SVContinuousAssignSymbolOp>(source))
          continue;
        if (!source->hasAttr("delay_fs") && !getRuntimePropagationDelay(source))
          continue;
        source->walk([&](Operation *nested) {
          auto referenced =
              nested->getAttrOfType<StringAttr>("referenced_path");
          if (isa<semantic::SVNamedValueExpressionOp,
                  semantic::SVHierarchicalValueExpressionOp>(nested) &&
              referenced && referenced.getValue() == output &&
              isWrittenResolutionReference(nested))
            hasDelayedContinuousAssign = true;
        });
      }
      if (hasDelayedContinuousAssign) {
        emitError(getSemanticLocation(path.declaration))
            << "this specify path can't end at an output with a delayed "
               "assignment";
        invalid = true;
        continue;
      }
    }
    if (auto connection =
            dyn_cast<semantic::SVPortConnectionOp>(path.declaration))
      if (auto row = rowOf(connection)) {
        LoadSources found = findLoadSources(
            loads.lookup(connection), sourcesOf, sourcePorts, terminals,
            [&](StringRef path) { return bool(loadAt(path)); });
        sdf::Table::Port &port = sdfTable->ports[*row];
        port.anySource = found.anyPort;
        for (auto [name, sole] : found.ports)
          if (auto source = rowOf(sourcePorts.lookup(name)))
            port.sources.push_back({*source, sole});
        for (StringRef name : found.outer)
          if (auto outer = rowOf(loadAt(name)))
            port.outer.push_back(*outer);
      }
    // An IOPATH names one port pair. Each input of a full connection
    // can receive a different annotation, including on conditional paths
    // (32.4.1, 32.9). Keep one rule per pair in that case.
    SmallVector<SimpleTimingPath, 0> pairs;
    ArrayRef<SimpleTimingPath> rules = paths;
    if (llvm::any_of(paths, [](const SimpleTimingPath &path) {
          return path.inputs.size() > 1;
        })) {
      for (const SimpleTimingPath &candidate : paths)
        for (auto [index, input] : llvm::enumerate(candidate.inputs)) {
          SimpleTimingPath &pair = pairs.emplace_back(candidate);
          pair.inputs.assign(1, input);
          if (pair.sdfRow)
            *pair.sdfRow += index;
        }
      rules = pairs;
    }
    for (const SimpleTimingPath &candidate : rules) {
      PreparedTimingPath rule;
      rule.declaration = candidate.declaration;
      rule.outputPath = output.str();
      rule.destination = destination;
      rule.site = site;
      rule.sources.swap(sources);
      rule.module = moduleNumber;
      rule.outputLow = candidate.output.low;
      rule.outputWidth = candidate.output.width;
      rule.outputRootWidth = candidate.output.rootWidth;
      rule.full = candidate.full;
      rule.edgeSensitive = candidate.edgeSensitive;
      rule.edgeIdentifier = candidate.edgeIdentifier;
      rule.pulseOnDetect = candidate.pulseOnDetect;
      rule.pulseShowCancelled = candidate.pulseShowCancelled;

      for (const TimingTerminal &input : candidate.inputs) {
        auto inputDesc = descriptors.find(input.path);
        std::optional<unsigned> inputWidth =
            inputDesc == descriptors.end()
                ? std::nullopt
                : sim::getPackedWidth(inputDesc->second.type);
        if (inputDesc == descriptors.end() ||
            (inputDesc->second.kind != DescriptorInfo::Kind::Net &&
             inputDesc->second.kind != DescriptorInfo::Kind::Storage) ||
            !inputWidth || *inputWidth != input.rootWidth) {
          emitError(getSemanticLocation(candidate.declaration))
              << "specify path input needs an integral type";
          invalid = true;
          break;
        }
        rule.inputs.push_back(
            {input.path, inputDesc->second, input.low, input.width, input.lsb});
      }
      if (invalid)
        break;
      if (!rule.inputs.empty() && !candidate.edgeSensitive &&
          !candidate.full &&
          (rule.inputs.size() != 1 ||
           rule.inputs.front().width != rule.outputWidth)) {
        emitError(getSemanticLocation(candidate.declaration))
            << "parallel timing path widths do not match";
        invalid = true;
        break;
      }
      // ifnone is resolved for the expanded bit pair (30.4.4.4).
      rule.conditionGroup = 0;
      rule.conditionKind = candidate.condition ? 1 : (candidate.ifnone ? 2 : 0);
      if (candidate.condition) {
        auto nodeID =
            candidate.condition->getAttrOfType<IntegerAttr>("node_id");
        if (!nodeID) {
          emitError(getSemanticLocation(candidate.declaration))
              << "cannot evaluate the specify path condition";
          invalid = true;
          break;
        }
        rule.conditionNode = nodeID.getValue().getZExtValue();
      }
      auto expandToTicks = [&](ArrayRef<int64_t> fsValues,
                               SmallVectorImpl<int64_t> &outTicks) {
        auto expanded =
            timing::expandPathDelays(fsValues.data(), fsValues.size());
        outTicks.reserve(12);
        for (int64_t fs : expanded) {
          if (fs < 0 || uint64_t(fs) % designPrecisionFs)
            return false;
          outTicks.push_back(
              static_cast<int64_t>(uint64_t(fs) / designPrecisionFs));
        }
        return true;
      };
      if (!expandToTicks(candidate.delays, rule.delays) ||
          !expandToTicks(candidate.pulseRejectLimits, rule.pulseReject) ||
          !expandToTicks(candidate.pulseErrorLimits, rule.pulseError)) {
        emitError(getSemanticLocation(candidate.declaration))
            << "specify path delay is smaller than the time precision";
        invalid = true;
        break;
      }
      if (candidate.sdfRow && sdfTable) {
        const auto row = *candidate.sdfRow;
        const auto registration =
            static_cast<uint32_t>(preparedTimingPaths.size());
        if (isa<semantic::SVPortConnectionOp>(candidate.declaration)) {
          if (row < sdfTable->ports.size())
            sdfTable->ports[row].registrations.push_back(registration);
        } else if (row < sdfTable->paths.size()) {
          sdfTable->paths[row].registrations.push_back(registration);
        }
      }
      preparedTimingPaths.push_back(std::move(rule));
    }
    if (invalid)
      return abort();
  }
  if (invalid)
    return;
  markDelayedNets(outputNets);
}

// Checks the interconnect delays of the start (32.4.4), and gives the calls
// during simulation the table that the runtime reads.
void DesignPreparation::finishSDFTable() {
  if (!sdfTable)
    return;
  sdf::checkLoads(*sdfTable, sdfTable->loads,
                  [&](sdf::AnnotationSeverity severity, StringRef position,
                      StringRef message) {
                    // The position is a file, a line and a column.
                    auto [rest, column] = position.rsplit(':');
                    auto [file, line] = rest.rsplit(':');
                    unsigned lineNumber = 0, columnNumber = 0;
                    line.getAsInteger(10, lineNumber);
                    column.getAsInteger(10, columnNumber);
                    auto location = FileLineColLoc::get(
                        builder.getStringAttr(file), lineNumber, columnNumber);
                    if (severity == sdf::AnnotationSeverity::Warning) {
                      emitWarning(location) << message;
                      return;
                    }
                    emitError(location) << message;
                    invalid = true;
                  });
  if (invalid)
    return abort();
  if (runtimeSDFCalls.empty())
    return;
  // A delayed primitive schedules by code unit and output component.
  // Record the unit after it has been assigned (28.16, Table 32-1).
  if (!sdfTable->gates.empty())
    for (const auto &unit : preparedUnits.units) {
      if (!isa<semantic::SVPrimitiveInstanceSymbolOp>(unit.source))
        continue;
      auto row = unit.source->getAttrOfType<IntegerAttr>("sdf_row");
      auto delays = unit.source->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
      if (!row || row.getUInt() >= sdfTable->gates.size() || !delays ||
          delays.empty() || delays.size() > 3)
        continue;
      auto &gate = sdfTable->gates[row.getUInt()];
      gate.codeUnit = unit.id;
      auto [rise, fall, off] =
          timing::expandGateDelays(delays.asArrayRef().data(), delays.size());
      gate.rise = rise;
      gate.fall = fall;
      gate.off = off;
    }
  sdfTable->loads.clear();
  sdfTable->precisionFs = designPrecisionFs;
  auto text = builder.getStringAttr(sdfTable->encode());
  for (semantic::SVCallExpressionOp call : runtimeSDFCalls) {
    NamedAttrList attributes(call.getSdfRuntimeAttr());
    attributes.set("table", text);
    call.setSdfRuntimeAttr(attributes.getDictionary(context));
  }
}

// The drivers of every net joined to an output, also by switches, resolve again
// when a path publishes a change, including drivers outside of the module (6.6,
// 28.8, 28.12).
void DesignPreparation::markDelayedNets(ArrayRef<uint64_t> outputs) {
  if (outputs.empty())
    return;
  llvm::DenseMap<uint64_t, SmallVector<uint64_t>> joined;
  llvm::DenseMap<uint64_t, uint64_t> netOfDriver;
  for (Operation &op : design.getBody().front()) {
    if (auto join = dyn_cast<sim::SimNetConnectDeclOp>(op)) {
      joined[join.getLhsNetId()].push_back(join.getRhsNetId());
      joined[join.getRhsNetId()].push_back(join.getLhsNetId());
    } else if (auto pass = dyn_cast<sim::SimPassSwitchDeclOp>(op)) {
      joined[pass.getLhsNetId()].push_back(pass.getRhsNetId());
      joined[pass.getRhsNetId()].push_back(pass.getLhsNetId());
    } else if (auto driver = dyn_cast<sim::SimDriverDeclOp>(op)) {
      netOfDriver[driver.getId()] = driver.getNetId();
    }
  }
  SmallVector<uint64_t> pending(outputs);
  llvm::DenseSet<uint64_t> delayed(outputs.begin(), outputs.end());
  while (!pending.empty())
    if (auto found = joined.find(pending.pop_back_val()); found != joined.end())
      for (uint64_t next : found->second)
        if (delayed.insert(next).second)
          pending.push_back(next);
  for (auto &entry : descriptors)
    if (entry.second.kind == DescriptorInfo::Kind::Net &&
        delayed.contains(entry.second.id))
      entry.second.delayedNet = true;
  for (auto &entry : continuousDrivers)
    for (DriverInfo &driver : entry.second)
      if (delayed.contains(netOfDriver.lookup(driver.descriptor.id)))
        driver.descriptor.delayedNet = true;
}

} // namespace talos::simlowering
