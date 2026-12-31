//===- PrepareDriverDelays.cpp - Module path registrations ----------------===//
//
// Freeze the same port pairs, guards, limits and SDF targets for nets and
// variables. The driver of a net retains its own distributed delay (30.6).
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
              terminal.width}});
    }
    // The drivers come from a table without an order.
    for (auto &entry : driven)
      llvm::sort(entry.second, [](const Driven &lhs, const Driven &rhs) {
        return std::tie(lhs.source.control, lhs.source.descriptor.id, lhs.low) <
               std::tie(rhs.source.control, rhs.source.descriptor.id, rhs.low);
      });
  }

  /// Extends `runs` with all names in `scope` that share bits with them, and
  /// calls `visit` with each driver of these bits, its lowest bit there, the
  /// lowest output bit that it drives, and the number of bits.
  void follow(SmallVectorImpl<Run> &runs, StringRef scope,
              llvm::function_ref<void(const Driven &, uint64_t, uint64_t,
                                      uint64_t)>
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
            visit(bits, low, run.output + (low - run.low), width);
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

  void collect(StringRef output, StringRef scope, uint64_t width,
               SmallVectorImpl<NetPathSource> &sources) const {
    SmallVector<Run> runs{{output, 0, 0, width}};
    follow(runs, scope,
           [&](const Driven &bits, uint64_t low, uint64_t outputLow,
               uint64_t width) {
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
  /// load. A delay from one of several sources is not supported.
  llvm::MapVector<StringRef, bool> ports;
  /// Other ports with interconnect delays through which the signal comes.
  SmallVector<StringRef> outer;
  /// The actual is an expression or a variable and not a net.
  bool anyPort = true;
};

LoadSources findLoadSources(
    Operation *connection, const NetNameTopology &names,
    const PathSources &sources,
    const llvm::StringMap<semantic::SVPortConnectionOp> &sourcePorts,
    const llvm::StringMap<Operation *> &symbols,
    llvm::function_ref<bool(StringRef)> isLoad) {
  LoadSources result;
  SmallVector<PathSources::Run> runs;
  for (const NetNameTopology::Load &load : names.loads)
    if (load.connection == connection)
      runs.push_back({load.source.path, load.source.low, load.low, load.width});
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
                 [&](const PathSources::Driven &bits, uint64_t, uint64_t,
                     uint64_t) { all.insert(keyOf(bits)); });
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
                       [&](const PathSources::Driven &bits, uint64_t, uint64_t,
                           uint64_t) { inside.insert(keyOf(bits)); });
      }
    sole = llvm::all_of(all, [&](const Key &key) {
      return portOf(key) == port || inside.contains(key);
    });
  }
  return result;
}

} // namespace

void DesignPreparation::prepareDriverDelays() {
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
  // The nets of outputs, and of those that a switch in their module drives.
  SmallVector<uint64_t> outputNets;
  SmallVector<std::pair<uint64_t, Location>> switchedNets;
  llvm::StringMap<int64_t> moduleNumbers;
  llvm::StringMap<semantic::SVPortConnectionOp> sourcePorts;
  if (!netNames.loads.empty())
    semanticRoot->walk([&](semantic::SVPortConnectionOp connection) {
      if (auto path = connection.getInternalPath();
          path && connection.getDirection() !=
                      semantic::SVArgumentDirection::In)
        sourcePorts.try_emplace(*path, connection);
    });
  auto isAnnotatedLoad = [&](StringRef path) {
    auto found = simpleTimingPaths.find(path);
    if (found == simpleTimingPaths.end())
      return false;
    auto connection = dyn_cast<semantic::SVPortConnectionOp>(
        found->second.front().declaration);
    return connection &&
           (!runtimeSDFCalls.empty() ||
            connection->getAttrOfType<ArrayAttr>("sdf_interconnect_sources")
                .size());
  };
  // The nets and variables by hierarchical name.
  llvm::StringMap<Operation *> terminals;
  if (!runtimeSDFCalls.empty() || !netNames.loads.empty() ||
      llvm::any_of(simpleTimingPaths, [](const auto &entry) {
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
  auto terminalName = [&](StringRef path) {
    Operation *symbol = terminals.lookup(path);
    return symbol ? getDebugName(symbol) : StringRef();
  };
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
    SmallVector<int64_t, 2> modules;
    if (destination.kind == DescriptorInfo::Kind::Net) {
      site = preparedTimingPaths.size();
      std::string scope;
      if (auto body = moduleOf(path.declaration, output))
        scope = (getHierarchyName(body) + ".").str();
      sourcesOf.collect(output, scope, *width, sources);
      outputNets.push_back(destination.id);
      if (llvm::any_of(sources, [](const auto &source) {
            return source.control != 0;
          }))
        switchedNets.emplace_back(destination.id,
                                  getSemanticLocation(path.declaration));
      for (StringRef module = StringRef(scope).drop_back(); !module.empty();
           module = module.contains('.') ? module.rsplit('.').first
                                         : StringRef())
        modules.push_back(
            moduleNumbers.try_emplace(module, moduleNumbers.size())
                .first->second);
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
    LoadSources loadSources;
    if (auto connection =
            dyn_cast<semantic::SVPortConnectionOp>(path.declaration)) {
      loadSources = findLoadSources(connection, netNames, sourcesOf, sourcePorts,
                                    terminals, isAnnotatedLoad);
      auto annotated =
          connection->getAttrOfType<ArrayAttr>("sdf_interconnect_sources");
      auto fail = [&](const Twine &message) {
        emitError(getSemanticLocation(connection)) << message;
        invalid = true;
      };
      for (StringAttr source : annotated.getAsRange<StringAttr>()) {
        if (source.getValue().empty() || loadSources.anyPort)
          continue;
        auto port = loadSources.ports.find(source.getValue());
        if (port == loadSources.ports.end())
          // The delay then holds for all sources (32.4.4).
          emitWarning(getSemanticLocation(connection))
              << "the source of this SDF INTERCONNECT is not on the net of its "
                 "load";
        else if (!port->second) {
          fail("an SDF INTERCONNECT delay from one of several sources of a net "
               "is not supported");
          break;
        }
      }
      if (!annotated.empty() &&
          llvm::any_of(loadSources.outer, [&](StringRef outer) {
            return !simpleTimingPaths.find(outer)
                        ->second.front()
                        .declaration
                        ->getAttrOfType<ArrayAttr>("sdf_interconnect_sources")
                        .empty();
          }))
        fail("SDF delays to two ports along one connection are not supported");
      if (invalid)
        continue;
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
        for (const TimingTerminal &input : candidate.inputs) {
          pairs.push_back(candidate);
          pairs.back().inputs.assign(1, input);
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
      rule.modules = modules;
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
      if (!runtimeSDFCalls.empty() && candidate.inputs.size() <= 1) {
        auto body = moduleOf(candidate.declaration, output);
        StringRef instance = body ? getHierarchyName(body) : StringRef{};
        auto cellType = body ? sim::get<sim::metadata::VpiDefinitionName>(body)
                             : StringAttr{};
        auto precision =
            body ? body->getAttrOfType<IntegerAttr>("time_precision_fs")
                 : IntegerAttr{};
        auto declaration = candidate.declaration;
        auto portName = [&](const TimingTerminal &terminal, bool input) {
          std::string name = terminalName(terminal.path).str();
          auto match = [&](DictionaryAttr port) {
            if (!port ||
                port.getAs<StringAttr>("path").getValue() != terminal.path)
              return false;
            auto low = port.getAs<IntegerAttr>("low").getUInt();
            if (low > terminal.low ||
                terminal.low - low >=
                    port.getAs<IntegerAttr>("width").getUInt())
              return false;
            if (auto select = port.getAs<StringAttr>("select"))
              name += select.getValue();
            return true;
          };
          if (auto pairs =
                  declaration->getAttrOfType<ArrayAttr>("timing_port_pairs")) {
            for (auto pair : pairs)
              if (match(cast<DictionaryAttr>(pair).getAs<DictionaryAttr>(
                      input ? "input" : "output")))
                break;
          } else if (input) {
            for (auto port : declaration->getAttrOfType<ArrayAttr>(
                     "timing_input_terminals"))
              if (match(cast<DictionaryAttr>(port)))
                break;
          } else
            match(declaration->getAttrOfType<DictionaryAttr>(
                "timing_output_terminal"));
          return name;
        };
        const bool load = candidate.inputs.empty();
        auto inputName = load ? std::string()
                              : portName(candidate.inputs.front(), true);
        auto outputName = load ? terminalName(output).str()
                               : portName(candidate.output, false);
        auto guardText = declaration->getAttrOfType<StringAttr>("timing_guard");
        auto reject = sim::get<sim::metadata::PulseRejectPercent>(module);
        auto error = sim::get<sim::metadata::PulseErrorPercent>(module);
        // The expressions of the authored delays and PATHPULSE$ limits, if a
        // LABEL can change them (32.4.3).
        auto labelText = [&](StringRef name) {
          std::string text;
          if (auto parts = declaration->getAttrOfType<ArrayAttr>(name))
            for (StringAttr part : parts.getAsRange<StringAttr>())
              text += (part.getValue() + "\n\n").str();
          return builder.getStringAttr(text);
        };
        auto labelUnit =
            declaration->getAttrOfType<IntegerAttr>("sdf_label_unit_fs");
        if (!labelUnit)
          labelUnit = builder.getI64IntegerAttr(0);
        SmallVector<std::pair<Operation *, StringRef>, 2> callers;
        if (!instance.empty() && cellType && precision &&
            (load || !inputName.empty()) && !outputName.empty()) {
          for (auto call : runtimeSDFCalls) {
            auto scope = call.getSdfRuntimeAttr().getAs<StringAttr>("scope");
            if (!scope) {
              call.emitOpError("missing runtime SDF annotation root");
              invalid = true;
              break;
            }
            StringRef relative = instance;
            if (relative.consume_front(scope.getValue()) &&
                (relative.empty() || relative.consume_front(".")))
              callers.emplace_back(call, relative);
          }
        }
        if (invalid)
          break;
        if (!callers.empty()) {
          auto registration =
              builder.getI64IntegerAttr(preparedTimingPaths.size());
          for (auto [call, relative] : callers) {
            // SDFRuntimeLayout.h describes the text of a load.
            auto scope =
                cast<semantic::SVCallExpressionOp>(call)
                    .getSdfRuntimeAttr()
                    .getAs<StringAttr>("scope")
                    .getValue();
            auto fromScope = [&](Operation *symbol) {
              StringRef name =
                  getHierarchyName(symbol->getParentOfType<
                                   semantic::SVInstanceBodySymbolOp>());
              return name.consume_front(scope) &&
                             (name.empty() || name.consume_front("."))
                         ? std::optional(name)
                         : std::nullopt;
            };
            auto type = cellType;
            if (load) {
              std::string cells, sources;
              for (Operation *outer = body; outer;
                   outer = outer->getParentOfType<
                       semantic::SVInstanceBodySymbolOp>()) {
                StringRef name = getHierarchyName(outer);
                if (!name.consume_front(scope) ||
                    !(name.empty() || name.consume_front(".")))
                  break;
                auto outerType = sim::get<sim::metadata::VpiDefinitionName>(outer);
                cells += (name + "\t" + (outerType ? outerType.getValue() : "") +
                          "\n")
                             .str();
              }
              auto addPort = [&](char kind, StringRef port) {
                if (Operation *symbol = terminals.lookup(port))
                  if (auto name = fromScope(symbol))
                    sources += (Twine(kind) + *name + "\t" +
                                terminalName(port) + "\n")
                                   .str();
              };
              if (loadSources.anyPort)
                sources += "*\n";
              for (auto [port, sole] : loadSources.ports)
                addPort(sole ? '1' : '+', port);
              for (StringRef outer : loadSources.outer)
                addPort('^', outer);
              type = builder.getStringAttr(cells);
              guardText = builder.getStringAttr(sources);
            }
            sdfCallTargets[call].push_back(builder.getDictionaryAttr({
                builder.getNamedAttr("instance",
                                     builder.getStringAttr(relative)),
                builder.getNamedAttr("cell_type", type),
                builder.getNamedAttr("input", builder.getStringAttr(inputName)),
                builder.getNamedAttr("output",
                                     builder.getStringAttr(outputName)),
                builder.getNamedAttr(
                    "guard", guardText ? guardText : builder.getStringAttr("")),
                builder.getNamedAttr("reject_percent",
                                     reject ? reject
                                            : builder.getI64IntegerAttr(100)),
                builder.getNamedAttr("error_percent",
                                     error ? error
                                           : builder.getI64IntegerAttr(100)),
                builder.getNamedAttr("precision", precision),
                builder.getNamedAttr("registration", registration),
                builder.getNamedAttr(
                    "annotated_limits",
                    builder.getI64IntegerAttr(candidate.annotatedLimits)),
                builder.getNamedAttr("unit", labelUnit),
                builder.getNamedAttr("label_delays",
                                     labelText("sdf_label_delays")),
                builder.getNamedAttr("label_pulse",
                                     labelText("sdf_label_pulse")),
            }));
          }
        }
      }
      preparedTimingPaths.push_back(std::move(rule));
    }
    if (invalid)
      return abort();
  }
  markDelayedNets(outputNets, switchedNets);
}

// The drivers of every net joined to an output resolve again when a path
// publishes a change, including drivers outside of the module (6.6, 28.12).
void DesignPreparation::markDelayedNets(
    ArrayRef<uint64_t> outputs,
    ArrayRef<std::pair<uint64_t, Location>> switched) {
  if (outputs.empty())
    return;
  llvm::DenseMap<uint64_t, SmallVector<uint64_t>> joined, conducting;
  llvm::DenseSet<uint64_t> withDelay;
  llvm::DenseMap<uint64_t, uint64_t> netOfDriver;
  for (Operation &op : design.getBody().front()) {
    if (auto join = dyn_cast<sim::SimNetConnectDeclOp>(op)) {
      joined[join.getLhsNetId()].push_back(join.getRhsNetId());
      joined[join.getRhsNetId()].push_back(join.getLhsNetId());
    } else if (auto pass = dyn_cast<sim::SimPassSwitchDeclOp>(op)) {
      conducting[pass.getLhsNetId()].push_back(pass.getRhsNetId());
      conducting[pass.getRhsNetId()].push_back(pass.getLhsNetId());
    } else if (auto net = dyn_cast<sim::SimNetDeclOp>(op)) {
      if (net.getPropagationDelays())
        withDelay.insert(net.getId());
    } else if (auto driver = dyn_cast<sim::SimDriverDeclOp>(op)) {
      netOfDriver[driver.getId()] = driver.getNetId();
    }
  }
  auto reach = [&](SmallVector<uint64_t> stack, bool throughSwitches) {
    llvm::DenseSet<uint64_t> seen(stack.begin(), stack.end());
    while (!stack.empty()) {
      uint64_t net = stack.pop_back_val();
      auto add = [&](const auto &neighbors) {
        if (auto found = neighbors.find(net); found != neighbors.end())
          for (uint64_t next : found->second)
            if (seen.insert(next).second)
              stack.push_back(next);
      };
      add(joined);
      if (throughSwitches)
        add(conducting);
    }
    return seen;
  };
  llvm::DenseSet<uint64_t> checked;
  if (!withDelay.empty())
    for (auto [net, location] : switched) {
      if (checked.contains(net))
        continue;
      llvm::DenseSet<uint64_t> network = reach({net}, /*throughSwitches=*/true);
      if (llvm::any_of(network,
                       [&](uint64_t id) { return withDelay.contains(id); })) {
        emitError(location) << "specify path output can't share a network of "
                               "switches with a delayed net";
        invalid = true;
      }
      checked.insert(network.begin(), network.end());
    }
  if (invalid)
    return abort();
  llvm::DenseSet<uint64_t> delayed =
      reach(SmallVector<uint64_t>(outputs), /*throughSwitches=*/false);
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
