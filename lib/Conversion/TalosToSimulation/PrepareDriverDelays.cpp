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
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

void DesignPreparation::prepareDriverDelays() {
  if (simpleTimingPaths.empty())
    return;
  // A collapsed wire can span several module boundaries. Keep each
  // module's drivers together, even through partial port connections.
  // Every driver on that component must resolve against the published
  // contributions, including drivers outside the module (6.6, 28.12).
  llvm::DenseMap<uint64_t, SmallVector<uint64_t>> neighbors;
  llvm::DenseMap<uint64_t, SmallVector<DriverInfo *>> drivers;
  llvm::DenseMap<uint64_t, DriverInfo *> byID;
  for (auto &entry : continuousDrivers)
    for (DriverInfo &driver : entry.second)
      byID[driver.descriptor.id] = &driver;
  for (Operation &op : design.getBody().front()) {
    if (auto join = dyn_cast<sim::SimNetConnectDeclOp>(op)) {
      neighbors[join.getLhsNetId()].push_back(join.getRhsNetId());
      neighbors[join.getRhsNetId()].push_back(join.getLhsNetId());
    } else if (auto decl = dyn_cast<sim::SimDriverDeclOp>(op)) {
      if (DriverInfo *driver = byID.lookup(decl.getId()))
        drivers[decl.getNetId()].push_back(driver);
    }
  }
  SmallVector<StringRef> outputs;
  for (const auto &entry : simpleTimingPaths)
    outputs.push_back(entry.getKey());
  // Children must resolve before their parents, also when both ports
  // have the same net descriptor. Keep declaration order within a site.
  llvm::sort(outputs, [](StringRef a, StringRef b) {
    auto depth = [](StringRef output) { return output.count('.'); };
    return depth(a) != depth(b) ? depth(a) > depth(b) : a < b;
  });
  llvm::DenseSet<uint64_t> delayed;
  llvm::StringMap<StringRef> sdfTerminalNames;
  if (!runtimeSDFCalls.empty())
    for (const auto &entry : semanticSymbols) {
      Operation *symbol = entry.second;
      if (isa<semantic::SVNetSymbolOp, semantic::SVVariableSymbolOp>(symbol))
        sdfTerminalNames.try_emplace(getHierarchyName(symbol),
                                     getDebugName(symbol));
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
    SmallVector<DescriptorInfo, 1> contributions;
    if (destination.kind == DescriptorInfo::Kind::Net) {
      site = preparedTimingPaths.size();
      std::string scope;
      if (auto body = path.declaration
                          ->getParentOfType<semantic::SVInstanceBodySymbolOp>())
        scope = (getHierarchyName(body) + ".").str();
      llvm::DenseSet<uint64_t> seen;
      SmallVector<uint64_t> stack{destination.id};
      while (!stack.empty()) {
        uint64_t net = stack.pop_back_val();
        if (!seen.insert(net).second)
          continue;
        delayed.insert(net);
        for (DriverInfo *driver : drivers[net]) {
          driver->descriptor.delayedNet = true;
          if (driver->path != output &&
              !StringRef(driver->path).starts_with(scope))
            continue;
          contributions.push_back(driver->descriptor);
        }
        llvm::append_range(stack, neighbors[net]);
      }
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
      rule.drivers.swap(contributions);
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
      if (!candidate.edgeSensitive && !candidate.full &&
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
      if (!runtimeSDFCalls.empty() && candidate.inputs.size() == 1) {
        auto body = candidate.declaration
                        ->getParentOfType<semantic::SVInstanceBodySymbolOp>();
        StringRef instance = body ? getHierarchyName(body) : StringRef{};
        auto cellType = body ? sim::get<sim::metadata::VpiDefinitionName>(body)
                             : StringAttr{};
        auto precision =
            body ? body->getAttrOfType<IntegerAttr>("time_precision_fs")
                 : IntegerAttr{};
        auto declaration = candidate.declaration;
        auto portName = [&](const TimingTerminal &terminal, bool input) {
          std::string name = sdfTerminalNames.lookup(terminal.path).str();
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
        auto inputName = portName(candidate.inputs.front(), true);
        auto outputName = portName(candidate.output, false);
        auto guardText = declaration->getAttrOfType<StringAttr>("timing_guard");
        auto reject = sim::get<sim::metadata::PulseRejectPercent>(module);
        auto error = sim::get<sim::metadata::PulseErrorPercent>(module);
        SmallVector<std::pair<Operation *, StringRef>, 2> callers;
        if (!instance.empty() && cellType && precision && !inputName.empty() &&
            !outputName.empty()) {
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
          for (auto [call, relative] : callers)
            sdfCallTargets[call].push_back(builder.getDictionaryAttr({
                builder.getNamedAttr("instance",
                                     builder.getStringAttr(relative)),
                builder.getNamedAttr("cell_type", cellType),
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
            }));
        }
      }
      preparedTimingPaths.push_back(std::move(rule));
    }
    if (invalid)
      return abort();
  }
  if (!delayed.empty())
    for (auto &entry : descriptors)
      if (entry.second.kind == DescriptorInfo::Kind::Net &&
          delayed.contains(entry.second.id))
        entry.second.delayedNet = true;
}

} // namespace talos::simlowering
