//===- PrepareCodeUnits.cpp - Code units ----------------------------------===//
//
// Inventories the design's code units and creates the root initializer shell,
// then, once the semantic facts that lowering needs are frozen, fills the
// function of each prepared code unit from its semantic source.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareNetTopology.h"
#include "PrepareStatements.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "UnitLoweringInputs.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Conversion/TalosToSimulation.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"

#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

struct PreparedDPISignature {
  ArrayAttr entries;
  ArrayAttr aggregateLayouts;
  uint32_t logicalInputs;
};

static FailureOr<PreparedDPISignature>
prepareDPISignature(semantic::SVSubroutineSymbolOp subroutine,
                    Builder &builder) {
  MLIRContext *context = builder.getContext();
  SmallVector<Attribute> inputs;
  SmallVector<Attribute> copyOuts;
  SmallVector<Attribute> aggregateInputs;
  SmallVector<Attribute> aggregateCopyOuts;
  bool invalid = false;
  auto makeABI = [&](Type type, dpi::ArgumentDirection direction,
                     Location location) -> FailureOr<dpi::ABIAttr> {
    FailureOr<DPIABIType> classified = classifyDPIABIType(type, location);
    if (failed(classified))
      return failure();
    return dpi::ABIAttr::get(
        context, static_cast<dpi::ABIKind>(classified->kind), direction,
        classified->width, classified->fourState, classified->isSigned);
  };
  for (Operation *child : getChildren(subroutine)) {
    auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
    if (!formal)
      continue;
    std::optional<Type> semanticType = formal.getSemanticType();
    if (!semanticType) {
      formal.emitError("DPI formal has no semantic ABI type");
      invalid = true;
      continue;
    }
    dpi::ArgumentDirection direction =
        static_cast<dpi::ArgumentDirection>(formal.getDirection());
    FailureOr<dpi::ABIAttr> input =
        makeABI(*semanticType, direction, getSemanticLocation(formal));
    if (failed(input)) {
      invalid = true;
      continue;
    }
    Attribute aggregateLayout = builder.getUnitAttr();
    if (input->getKind() == dpi::ABIKind::UnpackedAggregate) {
      FailureOr<Type> normalized = getNormalizedSemanticType(formal);
      if (failed(normalized)) {
        invalid = true;
        continue;
      }
      FailureOr<dpi::AggregateABIAttr> layout = makeDPIAggregateABI(
          *semanticType, *normalized, getSemanticLocation(formal), builder);
      if (failed(layout)) {
        invalid = true;
        continue;
      }
      std::optional<uint64_t> span = sim::getProvenanceSpan(*normalized);
      if (!span || *span == 0 || *span > std::numeric_limits<uint32_t>::max()) {
        formal.emitError("DPI aggregate has no bounded transport layout");
        invalid = true;
        continue;
      }
      input = dpi::ABIAttr::get(context, input->getKind(), direction,
                                static_cast<uint32_t>(*span),
                                input->getFourState(), input->getIsSigned());
      aggregateLayout = *layout;
    }
    inputs.push_back(*input);
    aggregateInputs.push_back(aggregateLayout);
    if (direction != dpi::ArgumentDirection::Input)
      copyOuts.push_back(dpi::ABIAttr::get(
          context, input->getKind(), dpi::ArgumentDirection::Output,
          input->getWidth(), input->getFourState(), input->getIsSigned()));
    if (direction != dpi::ArgumentDirection::Input)
      aggregateCopyOuts.push_back(aggregateLayout);
  }
  SmallVector<Attribute> signature(inputs);
  SmallVector<Attribute> aggregateLayouts(aggregateInputs);
  if (subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Function) {
    auto semanticType = subroutine->getAttrOfType<TypeAttr>("semantic_type");
    auto subroutineType =
        semanticType
            ? dyn_cast<semantic::SubroutineType>(semanticType.getValue())
            : semantic::SubroutineType{};
    auto sourceSignature =
        subroutineType ? dyn_cast<FunctionType>(subroutineType.getSignature())
                       : FunctionType{};
    if (!sourceSignature || sourceSignature.getNumResults() != 1) {
      emitError(getSemanticLocation(subroutine))
          << "DPI function has no resolved result signature";
      invalid = true;
    } else if (!isa<semantic::VoidType>(sourceSignature.getResult(0))) {
      FailureOr<dpi::ABIAttr> result =
          makeABI(sourceSignature.getResult(0), dpi::ArgumentDirection::Result,
                  getSemanticLocation(subroutine));
      if (failed(result))
        invalid = true;
      else
        signature.push_back(*result);
      if (succeeded(result))
        aggregateLayouts.push_back(builder.getUnitAttr());
    }
  }
  if (invalid)
    return failure();
  llvm::append_range(signature, copyOuts);
  llvm::append_range(aggregateLayouts, aggregateCopyOuts);
  return PreparedDPISignature{builder.getArrayAttr(signature),
                              builder.getArrayAttr(aggregateLayouts),
                              static_cast<uint32_t>(inputs.size())};
}

/// The executable form of the frontend's declaration metadata of a
/// user-defined primitive, or null when it is malformed.
static sim::UdpAttr getUdpDeclaration(DictionaryAttr metadata) {
  auto name = metadata.getAs<StringAttr>("name");
  auto ports = metadata.getAs<ArrayAttr>("port_names");
  auto directions = metadata.getAs<DenseI64ArrayAttr>("port_directions");
  auto inputs = metadata.getAs<ArrayAttr>("table_inputs");
  auto states = metadata.getAs<DenseI64ArrayAttr>("table_states");
  auto outputs = metadata.getAs<DenseI64ArrayAttr>("table_outputs");
  auto edges = metadata.getAs<DenseI64ArrayAttr>("table_edges");
  auto sequential = metadata.getAs<BoolAttr>("is_sequential");
  auto edgeSensitive = metadata.getAs<BoolAttr>("is_edge_sensitive");
  if (!name || !ports || !directions || !inputs || !states || !outputs ||
      !edges || !sequential || !edgeSensitive ||
      static_cast<int64_t>(ports.size()) != directions.size() ||
      !llvm::all_of(ports, llvm::IsaPred<StringAttr>) ||
      static_cast<int64_t>(inputs.size()) != states.size() ||
      static_cast<int64_t>(inputs.size()) != outputs.size() ||
      static_cast<int64_t>(inputs.size()) != edges.size())
    return {};
  MLIRContext *context = metadata.getContext();
  // Table symbols are characters; a combinational row has no state.
  auto symbol = [&](int64_t value) {
    char character = static_cast<char>(value);
    return StringAttr::get(context,
                           value == 0 ? StringRef() : StringRef(&character, 1));
  };
  SmallVector<Attribute> rows;
  for (auto [row, state, output, edge] :
       llvm::zip(inputs, states.asArrayRef(), outputs.asArrayRef(),
                 edges.asArrayRef())) {
    auto text = dyn_cast<StringAttr>(row);
    if (!text || output == 0 || (edge != 0 && edge != 1))
      return {};
    rows.push_back(sim::UdpRowAttr::get(context, text, symbol(state),
                                        symbol(output), edge != 0));
  }
  return sim::UdpAttr::get(context, name, ports, directions,
                           sequential.getValue(), edgeSensitive.getValue(),
                           metadata.getAs<StringAttr>("init_value"),
                           ArrayAttr::get(context, rows));
}

static bool
isProgramCodeUnit(Operation *op,
                  const llvm::StringMap<bool> &programDefinitionsByName,
                  llvm::DenseMap<Operation *, bool> &programInstances) {
  if (op->getParentOfType<semantic::SVAnonymousProgramSymbolOp>())
    return true;
  auto instance = op->getParentOfType<semantic::SVInstanceSymbolOp>();
  if (!instance)
    return false;
  auto [cached, inserted] = programInstances.try_emplace(instance, false);
  if (!inserted)
    return cached->second;
  auto reference = instance->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  if (!reference)
    return false;
  auto definition =
      SymbolTable::lookupNearestSymbolFrom<semantic::SVDefinitionSymbolOp>(
          instance, reference);
  if (definition)
    return cached->second = definition.getDefinitionKind() ==
                            semantic::SVDefinitionKind::Program;

  // Elaborated instance references use the frontend's stable symbol spelling,
  // which may be flat even when parsed as a nested SymbolRefAttr. Resolve the
  // source definition name as a deterministic fallback.
  auto referencedPath = instance->getAttrOfType<StringAttr>("referenced_path");
  return cached->second = referencedPath && programDefinitionsByName.lookup(
                                                referencedPath.getValue());
}

} // namespace

void DesignPreparation::inventoryCodeUnits() {
  // Static variable initialization precedes process execution, but established
  // simulators expose a declaration net's sole constant driver to those
  // initializers. Record only literal, full-net, single-driver cases. Folding
  // their reads preserves the continuous process itself, including its
  // time-zero transition for procedural listeners.
  llvm::DenseMap<uint64_t, unsigned> netDriverCounts;
  for (const auto &entry : continuousDrivers)
    for (const DriverInfo &driver : entry.second) {
      auto target = descriptors.find(driver.path);
      if (target != descriptors.end() &&
          target->second.kind == DescriptorInfo::Kind::Net)
        ++netDriverCounts[target->second.id];
    }
  for (Operation *source : sourceUnits) {
    auto net = dyn_cast<semantic::SVNetSymbolOp>(source);
    // A delayed declaration assignment has not driven the net when static
    // variable initialization runs, so its literal cannot seed that fold.
    if (!net || net->hasAttr("delay_fs") || getRuntimePropagationDelay(net))
      continue;
    SmallVector<Operation *> initializer = getNetInitializerExpressions(net);
    std::optional<StringRef> spelling =
        initializer.size() == 1 ? getConstantSpelling(initializer.front())
                                : std::nullopt;
    auto target = descriptors.find(getHierarchyName(net));
    auto drivers = continuousDrivers.find(net);
    if (!spelling || target == descriptors.end() ||
        target->second.kind != DescriptorInfo::Kind::Net ||
        netDriverCounts.lookup(target->second.id) != 1 ||
        drivers == continuousDrivers.end() || drivers->second.size() != 1)
      continue;
    std::optional<unsigned> width = sim::getPackedWidth(target->second.type);
    const DriverInfo &driver = drivers->second.front();
    if (!width || driver.drivenLow != 0 || driver.drivenWidth != *width)
      continue;
    staticLiteralNets.try_emplace(net, builder.getStringAttr(*spelling));
  }

  // The value of a wire can determine the strength that %v shows (21.2.1.4):
  // each driver has a fixed strength for 0 and for 1. A connection, a force or
  // an external write can supply a different strength without changing the bit.
  struct WireDrivers {
    SmallVector<sim::SimDriverDeclOp, 2> drivers;
    // Whether each bit has one driver, all with the same strengths.
    bool uniform = false;
    // Whether no driver ever changes.
    bool constant = false;
  };
  llvm::DenseMap<uint64_t, WireDrivers> wireDrivers;
  if (!enableVPITimingWrites && !hasPowerIntent(module) &&
      design.getOps<sim::SimNetConnectDeclOp>().empty() &&
      design.getOps<sim::SimPassSwitchDeclOp>().empty() &&
      !semanticRoot
           .walk([](semantic::SVProceduralAssignStatementOp op) {
             return op.getIsForce() ? WalkResult::interrupt()
                                    : WalkResult::advance();
           })
           .wasInterrupted()) {
    llvm::DenseSet<uint64_t> constantDrivers;
    for (const auto &entry : continuousDrivers) {
      Operation *source = entry.first;
      // A delayed assignment drives nothing at first.
      if (source->hasAttr("delay_fs") || getRuntimePropagationDelay(source))
        continue;
      SmallVector<Operation *> roots;
      if (isa<semantic::SVNetSymbolOp>(source))
        roots = getNetInitializerExpressions(source);
      else if (isa<semantic::SVContinuousAssignSymbolOp>(source))
        roots = getChildren(source);
      if (roots.size() != 1)
        continue;
      if (isa<semantic::SVAssignmentExpressionOp>(roots.front()))
        roots = getChildren(roots.front());
      if (!roots.empty() && getConstantSpelling(roots.back()))
        for (const DriverInfo &driver : entry.second)
          constantDrivers.insert(driver.descriptor.id);
    }
    for (auto driver : design.getOps<sim::SimDriverDeclOp>())
      wireDrivers[driver.getNetId()].drivers.push_back(driver);
    for (auto &[id, net] : wireDrivers) {
      net.constant = llvm::all_of(net.drivers, [&](sim::SimDriverDeclOp op) {
        return constantDrivers.contains(op.getId());
      });
      llvm::sort(net.drivers, [](auto lhs, auto rhs) {
        return lhs.getDrivenLow().value_or(0) < rhs.getDrivenLow().value_or(0);
      });
      sim::SimDriverDeclOp first = net.drivers.front();
      uint64_t end = 0;
      net.uniform = true;
      for (sim::SimDriverDeclOp driver : net.drivers) {
        std::optional<uint64_t> width = driver.getDrivenWidth();
        if (!width)
          width = sim::getPackedWidth(driver.getType());
        net.uniform &= width && driver.getDrivenLow().value_or(0) == end &&
                       driver.getStrength0() == first.getStrength0() &&
                       driver.getStrength1() == first.getStrength1();
        end += width.value_or(0);
      }
      net.uniform &= end == sim::getPackedWidth(first.getType());
    }
  }
  // A port or a modport item (25.5) also names the net that it stands for.
  auto findNet = [&](Operation *expression) -> const DescriptorInfo * {
    auto name = expression->getAttrOfType<StringAttr>("referenced_path");
    auto target = name ? descriptors.find(name.getValue()) : descriptors.end();
    return target != descriptors.end() &&
                   target->second.kind == DescriptorInfo::Kind::Net
               ? &target->second
               : nullptr;
  };
  auto valueDeterminesStrength = [&](Operation *argument) {
    Operation *base = argument;
    // Whether the selection is of the same bit each time, or of some bit of the
    // net.
    bool sameBit = true, inRange = true;
    if (isa<semantic::SVElementSelectExpressionOp>(argument)) {
      // Repeating the selection for display must be harmless.
      auto operands = getChildren(argument);
      if (operands.size() != 2 || keepsMonitorValue(argument))
        return false;
      base = operands[0];
      sameBit = getConstantSpelling(operands[1]).has_value();
      auto type = base->getAttrOfType<TypeAttr>("semantic_type");
      auto layout =
          type ? getSemanticSelectionLayout(type.getValue()) : std::nullopt;
      if (!layout || layout->elementWidth != 1)
        return false;
      auto index = queryNormalizedSemanticType(operands[1]);
      auto bits =
          succeeded(index)
              ? dyn_cast_or_null<IntegerType>(sim::getPackedScalarType(*index))
              : IntegerType{};
      inRange = bits && !isSignedExpression(operands[1]) &&
                bits.getWidth() < 63 &&
                std::min(layout->left, layout->right) <= 0 &&
                std::max(layout->left, layout->right) >=
                    (int64_t{1} << bits.getWidth()) - 1;
    }
    const DescriptorInfo *net = findNet(base);
    auto wire = net ? wireDrivers.find(net->id) : wireDrivers.end();
    if (wire == wireDrivers.end() ||
        net->netKind != sim::NetResolutionKind::Wire || net->delayedNet ||
        net->runtimeNetDelay)
      return false;
    const auto &[drivers, uniform, constant] = wire->second;
    if (sameBit && (constant || uniform))
      return true;
    if (base == argument)
      return drivers.size() == 1;
    // An unknown or out-of-range index has no driver of its own: %v shows StX
    // for its x (21.2.1.4), as for an x that strong drivers supply.
    sim::SimDriverDeclOp driver = drivers.front();
    const sim::Strength strength0 = driver.getStrength0();
    const sim::Strength strength1 = driver.getStrength1();
    return uniform &&
           (inRange ? strength0 != sim::Strength::HighZ &&
                          strength1 != sim::Strength::HighZ
                    : strength0 == sim::Strength::Strong &&
                          strength1 == sim::Strength::Strong);
  };
  FailureOr<PreparedUnits> materializedUnits = materializeCodeUnitDeclarations(
      module, semanticRoot, sourceUnits, semanticSymbols, scopes, builder,
      findNet, valueDeterminesStrength);
  if (failed(materializedUnits))
    return abort();
  preparedUnits = std::move(*materializedUnits);
  if (failed(materializeProceduralStatements(
          design, preparedUnits, semanticSymbols, assertions, builder)))
    return abort();
  if (failed(materializeScopedDeclarations(module, design, scopedDeclarations,
                                           builder)))
    return abort();
  // A declaration initializer has its own executable helper, but no source
  // activation. Retain its exact static object before inventorying its calls;
  // the runtime then derives the call's lexical scope from that declaration.
  if (preserveVPIMethodBindings)
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source);
      if (!isa<semantic::SVVariableSymbolOp>(unit.source) &&
          !(property &&
            property.getLifetime() == semantic::SVVariableLifetime::Static))
        continue;
      // The type options of a covergroup are no variable of the source, and
      // hold constants, which call nothing (IEEE 1800-2023 19.7).
      if (unit.source->getParentOfType<semantic::SVCovergroupTypeOp>())
        continue;
      auto descriptor = descriptors.find(getHierarchyName(unit.source));
      if (descriptor == descriptors.end() ||
          descriptor->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(unit.source))
            << "static initializer has no exact source storage descriptor";
        return abort();
      }
      sim::SimVPIInitializerBindingOp::create(builder,
                                              getSemanticLocation(unit.source),
                                              unit.id, descriptor->second.id);
    }
  if (failed(materializeProceduralCalls(design, preparedUnits, semanticSymbols,
                                        builder)))
    return abort();
  if (preserveVPIMethodBindings && failed(materializeVPIInterfaceDispatch(
                                       design, semanticRoot, preparedUnits,
                                       scopes, semanticSymbols, builder)))
    return abort();
  rootCodeUnitID = preparedUnits.rootID;
  SymbolTableCollection anchorSymbols;
  for (const PreparedUnit &unit : preparedUnits.units) {
    // Clocking blocks, sequences, properties, and other semantic objects may
    // have executable helper units, but those helpers are not the physical
    // identity of the corresponding VPI object.  Only task/function anchors
    // are represented by their actual code-unit declaration.
    auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
    if (!subroutine)
      continue;
    sim::EntryKind expectedKind =
        subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task
            ? sim::EntryKind::Task
            : sim::EntryKind::Function;
    if (unit.entryKind != expectedKind &&
        !subroutine.getIsDpiImport().value_or(false))
      continue;
    auto anchorRef = sim::get<sim::metadata::VpiAnchor>(unit.source);
    if (!anchorRef)
      continue;
    auto anchor = dyn_cast_or_null<sim::SimVPIObjectAnchorOp>(
        anchorSymbols.lookupSymbolIn(design, anchorRef));
    if (!anchor || anchor.getBackingAttr())
      continue;
    if (subroutine.getIsDpiImport().value_or(false)) {
      // The ABI thunk implements this exact source declaration but does not
      // replace its public identity. Frames resolve its source scope through
      // an explicit binding, independent of any particular caller.
      sim::SimVPICodeUnitScopeBindingOp::create(
          builder, getSemanticLocation(unit.source),
          builder.getI64IntegerAttr(unit.id), anchorRef);
      continue;
    }
    anchor.setBackingAttr(sim::VPIObjectBackingAttr::get(
        context, sim::VPIObjectBackingKind::CodeUnit,
        builder.getI64IntegerAttr(unit.id), FlatSymbolRefAttr{}));
  }

  // Create the root shell first. Its body is filled after all process shells
  // exist, so every spawn uses an immutable precomputed flat name.
  SmallVector<DictionaryAttr> rootArgAttrs{
      captureMetadata(builder, sim::CaptureKind::Context)};
  auto rootType =
      FunctionType::get(context, {sim::ContextType::get(context)}, {});
  SmallVector<NamedAttribute> rootAttrs{builder.getNamedAttr(
      "code_unit_id", builder.getI64IntegerAttr(rootCodeUnitID))};
  rootAttrs.push_back(builder.getNamedAttr(
      "home_region",
      sim::EventRegionAttr::get(context, sim::EventRegion::Active)));
  rootAttrs.push_back(builder.getNamedAttr(
      "domain",
      sim::ExecutionDomainAttr::get(context, sim::ExecutionDomain::Design)));
  rootInitializer = sim::SimFuncOp::create(
      builder, module.getLoc(), "__talos_root", rootType,
      sim::EntryKind::RootInitializer, rootAttrs, rootArgAttrs);
}

void DesignPreparation::materializeCodeUnits() {
  // Freeze virtual dispatch before materializing code units can erase their
  // semantic source operations.  The complete candidate set, ABI, and capture
  // paths are immutable attributes copied along with every later call clone.
  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    if (!preparedUnits.resolveVirtualInterfaceCallees(call).empty())
      freezeCallContract(call);
  });

  // Manual sampling lowers coverpoint and guard expressions directly from
  // their semantic declarations. Freeze ordinary call contracts in those
  // expressions as well: unlike calls cloned into a prepared code unit, they
  // have no later unit walk that would otherwise attach their callee ABI.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk(
        [&](semantic::SVCallExpressionOp call) { freezeCallContract(call); });
  });

  // Computed automatic-sampling expressions are outlined before their
  // detached sampler exists. Retain those observer code units through the
  // early SymbolDCE by attaching ordinary symbol uses to the always-live root;
  // the materialization pass removes this transient inventory after it emits
  // the actual observer.bind operations.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk([&](Operation *nested) {
      auto evaluator = sim::get<sim::metadata::Observer>(nested);
      if (evaluator)
        retainedCoverageSymbols.insert(evaluator);
    });
  });

  auto constructedClassFor = [&](semantic::SVNewClassExpressionOp construct)
      -> semantic::SVClassTypeOp {
    if (construct.getIsSuperClass()) {
      auto owner = construct->getParentOfType<semantic::SVClassTypeOp>();
      if (!owner || !owner.getBaseClass())
        return {};
      auto handle = dyn_cast<semantic::ClassHandleType>(*owner.getBaseClass());
      auto found =
          handle
              ? semanticClasses.find(handle.getClassName().getLeafReference())
              : semanticClasses.end();
      return found == semanticClasses.end() ? semantic::SVClassTypeOp{}
                                            : found->second;
    }
    auto type = construct->getAttrOfType<TypeAttr>("semantic_type");
    auto handle = type ? dyn_cast<semantic::ClassHandleType>(type.getValue())
                       : semantic::ClassHandleType{};
    auto found =
        handle ? semanticClasses.find(handle.getClassName().getLeafReference())
               : semanticClasses.end();
    return found == semanticClasses.end() ? semantic::SVClassTypeOp{}
                                          : found->second;
  };

  // A synthesized constructor has no semantic call operation on which to
  // freeze its capture ABI. Attach the immutable path inventory directly to
  // each new-class expression before its enclosing code unit is cloned.
  semanticRoot->walk([&](semantic::SVNewClassExpressionOp construct) {
    semantic::SVClassTypeOp classType = constructedClassFor(construct);
    Operation *source =
        classType ? constructorCaptureSourceFor(classType) : nullptr;
    if (!source)
      return;
    sim::set<sim::metadata::CalleeCaptures>(construct,
                                            calleeCaptureAttributes(source));
    sim::set<sim::metadata::CalleeReadCaptures>(construct,
                                                readCaptureAttributes(source));
    setCalleeWriteContract(construct, source);
  });

  // Most executable subroutines have exactly one frozen implementation. Move
  // their statement bodies into that implementation instead of cloning the
  // fully annotated semantic tree and retaining a second copy until final
  // cleanup. Keep cloning sources that also contain observer or fork units,
  // sources shared by multiple prepared units, and constructors whose bodies
  // can still supply default arguments to derived constructors later in this
  // loop.
  llvm::DenseMap<Operation *, unsigned> sourceUseCounts;
  // The descriptors of the static arguments and return variables that their
  // subroutines do not store to. VPI refuses to read or watch these (38.15,
  // 38.36.1), and dumps leave them out.
  llvm::DenseSet<uint64_t> unstoredVariables;
  llvm::SmallPtrSet<Operation *, 32> unitSources;
  llvm::SmallPtrSet<Operation *, 32> sourcesWithNestedUnits;
  // Definition references may use the frontend's flat elaborated spelling.
  // Inventory fallback names once, not with a whole-module walk for every
  // executable unit. Cache exact nearest-symbol lookup per instance as well.
  llvm::StringMap<bool> programDefinitionsByName;
  llvm::DenseMap<Operation *, bool> programInstances;
  module.walk([&](semantic::SVDefinitionSymbolOp definition) {
    bool program =
        definition.getDefinitionKind() == semantic::SVDefinitionKind::Program;
    // IEEE 1800-2023 24.3: a program declared inside a module is a program
    // too; its instance names it by its hierarchical path, not its name.
    for (StringRef key : {StringRef("name"), StringRef("hierarchical_name")})
      if (auto name = definition->getAttrOfType<StringAttr>(key))
        programDefinitionsByName[name.getValue()] = program;
  });
  for (PreparedUnit &unit : units) {
    ++sourceUseCounts[unit.source];
    unitSources.insert(unit.source);
  }
  for (PreparedUnit &unit : units)
    for (Operation *parent = unit.source->getParentOp(); parent;
         parent = parent->getParentOp())
      if (unitSources.contains(parent))
        sourcesWithNestedUnits.insert(parent);

  for (PreparedUnit &unit : units) {
    auto captures = unitCaptures.lookup(unit.source);
    auto locals = unitLocals.lookup(unit.source);
    auto constants = unitConstants.lookup(unit.source);
    auto observerLocals = observerLocalCaptures.lookup(unit.source);
    auto observerValues = observerValueCaptures.lookup(unit.source);
    SmallVector<Type> copyOutResultTypes;
    bool instanceClassMethod = false;
    Type classThisType;
    StringRef classThisPath;
    std::optional<unsigned> observerThisArgument;
    if (auto subroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source)) {
      auto owner = getOwningClass(subroutine);
      instanceClassMethod = owner && !subroutine.getIsStatic().value_or(false);
      if (instanceClassMethod) {
        FailureOr<Type> normalized = getNormalizedSemanticType(owner);
        std::optional<StringRef> path = subroutine.getThisVariablePath();
        bool pure = subroutine.getIsPure().value_or(false);
        if (failed(normalized) || (!path && !pure)) {
          emitError(getSemanticLocation(subroutine))
              << "instance method has no resolved this binding";
          invalid = true;
        } else {
          classThisType = *normalized;
          // Pure prototypes have no executable body and therefore no
          // elaborated `this` variable. They still need the same canonical
          // receiver position in their frozen virtual-method signature.
          classThisPath = path.value_or("__talos_pure_this");
        }
      }
    }

    SmallVector<Type> inputs{sim::ContextType::get(context)};
    SmallVector<DictionaryAttr> argAttrs{
        captureMetadata(builder, sim::CaptureKind::Context)};
    SmallVector<Attribute> bindings;
    // A continuous assignment may read its own target. Keep the ordinary net
    // bindings for reads and add role-specific driver bindings for each
    // syntactic net sink.
    if (auto found = continuousDrivers.find(unit.source);
        found != continuousDrivers.end()) {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      bool method = subroutine && getOwningClass(subroutine);
      llvm::SmallDenseSet<uint64_t, 4> boundNodes;
      for (const DriverInfo &driver : found->second) {
        // A method has the signature of the method it overrides, so the driver
        // of a clocking output (14.16) cannot be one of its arguments. Two
        // drives of one output share its nodes.
        if (method && driver.nodeId) {
          if (boundNodes.insert(*driver.nodeId).second)
            bindings.push_back(sim::DriverBindingAttr::get(
                context, driver.descriptor.id,
                sim::DriverType::get(context, driver.descriptor.type),
                *driver.nodeId));
        } else {
          captures.push_back({driver.path, driver.descriptor});
        }
      }
    }
    for (const auto &capture : captures) {
      if (usesContextStorage(unit.source, capture)) {
        Type storageType = sim::RefType::get(context, capture.second.type);
        bindings.push_back(sim::DescriptorBindingAttr::get(
            context, builder.getStringAttr(capture.first), capture.second.id,
            storageType));
        continue;
      }
      sim::CaptureKind captureKind = sim::CaptureKind::Storage;
      Type handleType;
      switch (capture.second.kind) {
      case DescriptorInfo::Kind::Storage:
        captureKind = sim::CaptureKind::Storage;
        handleType = sim::RefType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Net:
        captureKind = sim::CaptureKind::Net;
        handleType = sim::NetType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Driver:
        captureKind = sim::CaptureKind::Driver;
        handleType = sim::DriverType::get(context, capture.second.type);
        break;
      case DescriptorInfo::Kind::Event:
        captureKind = sim::CaptureKind::Event;
        handleType = sim::EventType::get(context);
        break;
      }
      unsigned argument = inputs.size();
      inputs.push_back(handleType);
      DictionaryAttr metadata =
          captureMetadata(builder, captureKind, capture.second.id);
      SmallVector<NamedAttribute> metadataAttrs(metadata.begin(),
                                                metadata.end());
      const DriverInfo *plannedDriver = nullptr;
      if (capture.second.kind == DescriptorInfo::Kind::Driver)
        if (auto found = continuousDrivers.find(unit.source);
            found != continuousDrivers.end())
          if (auto planned = llvm::find_if(found->second,
                                           [&](const DriverInfo &driver) {
                                             return driver.descriptor.id ==
                                                    capture.second.id;
                                           });
              planned != found->second.end())
            plannedDriver = &*planned;
      if (plannedDriver && plannedDriver->strengthBank)
        metadataAttrs.push_back(sim::named<sim::metadata::StrengthDriverBank>(
            builder.getI32IntegerAttr(*plannedDriver->strengthBank)));
      if (capture.second.kind == DescriptorInfo::Kind::Driver &&
          capture.second.delayedNet)
        metadataAttrs.push_back(
            sim::named<sim::metadata::DelayedNet>(builder.getUnitAttr()));
      if (capture.second.rootType &&
          (capture.second.viewOffset != 0 ||
           capture.second.rootType != capture.second.type)) {
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorRootType>(
            TypeAttr::get(capture.second.rootType)));
        metadataAttrs.push_back(sim::named<sim::metadata::DescriptorLow>(
            builder.getI64IntegerAttr(capture.second.viewOffset)));
        if (!capture.second.viewIndices.empty())
          metadataAttrs.push_back(sim::named<sim::metadata::DescriptorIndices>(
              builder.getDenseI64ArrayAttr(capture.second.viewIndices)));
        if (capture.second.aggregateViewType)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorAggregateType>(
                  TypeAttr::get(capture.second.aggregateViewType)));
        if (capture.second.packedViewOffset != 0 ||
            capture.second.aggregateViewType != capture.second.type)
          metadataAttrs.push_back(
              sim::named<sim::metadata::DescriptorPackedLow>(
                  builder.getI64IntegerAttr(capture.second.packedViewOffset)));
      }
      argAttrs.push_back(builder.getDictionaryAttr(metadataAttrs));
      IntegerAttr lvalueNode =
          plannedDriver && plannedDriver->nodeId
              ? builder.getI64IntegerAttr(*plannedDriver->nodeId)
              : IntegerAttr{};
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(capture.first), argument,
          plannedDriver ? sim::UnitArgumentKind::LValueOnly
                        : sim::UnitArgumentKind::Direct,
          /*copyOut=*/false, lvalueNode, /*copyIn=*/true));
      // A driver several sites share, such as a clocking output's, binds
      // each site: the path alone may name another driver of the same net,
      // such as another block's output (14.16).
      if (plannedDriver && plannedDriver->nodeId &&
          !plannedDriver->strengthBank) {
        llvm::SmallDenseSet<uint64_t, 4> bound{*plannedDriver->nodeId};
        for (const DriverInfo &driver :
             continuousDrivers.find(unit.source)->second)
          if (driver.descriptor.id == capture.second.id && driver.nodeId &&
              !driver.strengthBank && bound.insert(*driver.nodeId).second)
            bindings.push_back(sim::ArgumentBindingAttr::get(
                context, builder.getStringAttr(capture.first), argument,
                sim::UnitArgumentKind::LValueOnly, /*copyOut=*/false,
                builder.getI64IntegerAttr(*driver.nodeId), /*copyIn=*/true));
      }
    }
    for (const PreparedLocal &local : locals) {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      bool isReturn =
          subroutine && subroutine.getReturnVariablePath() == local.path;
      bindings.push_back(sim::LocalBindingAttr::get(
          context, builder.getStringAttr(local.path), local.type,
          local.automatic, local.patternVariable, isReturn,
          local.source ? sim::get<sim::metadata::VpiLocal>(local.source)
                       : FlatSymbolRefAttr{}));
    }
    for (const PreparedConstant &constant : constants)
      bindings.push_back(sim::ConstantBindingAttr::get(
          context, builder.getStringAttr(constant.path), constant.value));

    for (const PreparedLocal &local : observerLocals) {
      unsigned argument = inputs.size();
      inputs.push_back(
          local.argumentRef
              ? Type(sim::ArgumentRefType::get(context, local.type))
          : local.net ? Type(sim::NetType::get(context, local.type))
                      : Type(sim::RefType::get(context, local.type)));
      argAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Value));
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(local.path), argument,
          sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
          /*copyIn=*/true));
    }
    for (const PreparedLocal &value : observerValues) {
      unsigned argument = inputs.size();
      inputs.push_back(value.type);
      argAttrs.push_back(captureMetadata(builder, sim::CaptureKind::Value));
      bindings.push_back(sim::ArgumentBindingAttr::get(
          context, builder.getStringAttr(value.path), argument,
          sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
          /*copyIn=*/true));
      if (value.path != displayedValuePath && value.path != latestValuePath &&
          value.path != flippedBitPath &&
          !StringRef(value.path).starts_with(clockingIndexPrefix))
        observerThisArgument = argument;
    }

    // Subroutine formals precede non-local captures in the public contract.
    // Function output and inout formals use copy-out results. Task copy-out
    // destinations are hidden reference arguments retained by the activation.
    // Only explicit ref formals otherwise preserve caller aliasing.
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && (unit.entryKind == sim::EntryKind::Function ||
                       unit.entryKind == sim::EntryKind::Task)) {
      bool dpiImport = subroutine.getIsDpiImport().value_or(false);
      bool dpiExport = subroutine.getDpiExportCIdentifierAttr() != nullptr;
      bool dpiSubroutine = dpiImport || dpiExport;
      bool directTask = unit.entryKind == sim::EntryKind::Task;
      // VPI can observe both copy-in and subsequent writes to a static
      // argument of a function that only a call from C can run (13.4.2, 35.7,
      // 38.36.1). In a function that a process also calls, the stores would
      // cost each of these calls, so VPI cannot watch its arguments.
      bool reflectsFormals =
          !directTask &&
          ((preserveVPIMethodBindings &&
            preparedCaptures.exportOnlyCode.contains(unit.source)) ||
           subroutine
               .walk([](semantic::SVCallExpressionOp call) {
                 return call.getIsUserSystemTask() ? WalkResult::interrupt()
                                                   : WalkResult::advance();
               })
               .wasInterrupted());
      // The body has no copy of an argument that it does not name, so VPI has
      // full access to it if the call stores the value (37.41). A call of an
      // import passes its arguments to C and stores none.
      llvm::StringSet<> namedPaths;
      const bool reflectsUnnamed = preserveVPIMethodBindings && !dpiImport;
      if (reflectsUnnamed)
        subroutine.walk([&](Operation *nested) {
          if (auto path = nested->getAttrOfType<StringAttr>("referenced_path"))
            namedPaths.insert(path.getValue());
        });
      SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
      for (Operation *child : getChildren(unit.source))
        if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
          formals.push_back(formal);
      if (instanceClassMethod || !formals.empty()) {
        SmallVector<Type> reordered{inputs.front()};
        SmallVector<DictionaryAttr> reorderedAttrs{argAttrs.front()};
        SmallVector<Attribute> formalBindings;
        if (instanceClassMethod) {
          unsigned argument = reordered.size();
          reordered.push_back(classThisType);
          reorderedAttrs.push_back(
              captureMetadata(builder, sim::CaptureKind::Formal));
          formalBindings.push_back(sim::ArgumentBindingAttr::get(
              context, builder.getStringAttr(classThisPath), argument,
              sim::UnitArgumentKind::Direct, /*copyOut=*/false, IntegerAttr{},
              /*copyIn=*/true));
        }
        for (semantic::SVFormalArgumentSymbolOp formal : formals) {
          if (dpiSubroutine) {
            std::optional<Type> semanticType = formal.getSemanticType();
            if (!semanticType ||
                failed(getDPIABIKind(*semanticType,
                                     getSemanticLocation(formal)))) {
              invalid = true;
              continue;
            }
          }
          FailureOr<Type> type = getNormalizedSemanticType(formal);
          if (failed(type)) {
            invalid = true;
            continue;
          }
          semantic::SVArgumentDirection direction = formal.getDirection();
          if (dpiSubroutine &&
              direction == semantic::SVArgumentDirection::Ref) {
            emitError(getSemanticLocation(formal))
                << "DPI ref formals are not supported; use input, output, or "
                   "inout";
            invalid = true;
            continue;
          }
          bool isRef = direction == semantic::SVArgumentDirection::Ref;
          bool indirectRef = indirectRefTasks.contains(unit.source);
          Type argumentType =
              isRef ? (directTask && !instanceClassMethod && !indirectRef
                           ? Type(sim::RefType::get(context, *type))
                           : Type(sim::ArgumentRefType::get(context, *type)))
                    : *type;
          unsigned argument = reordered.size();
          reordered.push_back(argumentType);
          reorderedAttrs.push_back(
              captureMetadata(builder, sim::CaptureKind::Formal));
          // Value formals are callee-local variables. Inputs copy in, outputs
          // and inouts copy out, and mem2reg removes the allocation whenever
          // the local does not escape. Only `ref` preserves caller aliasing.
          bool copyOut = direction == semantic::SVArgumentDirection::Out ||
                         direction == semantic::SVArgumentDirection::InOut;
          // IEEE 1800-2017 13.5.1 copies an input or inout formal in at the
          // call; 13.5.2 only copies an output formal out at the return. The
          // difference shows in a static subroutine, whose formal is a static
          // variable (13.3.1) holding what the last call left in it.
          bool copyIn = direction != semantic::SVArgumentDirection::Out;
          if (copyOut && !directTask)
            copyOutResultTypes.push_back(*type);
          formalBindings.push_back(sim::ArgumentBindingAttr::get(
              context, builder.getStringAttr(getHierarchyName(formal)),
              argument,
              isRef ? sim::UnitArgumentKind::Direct
                    : sim::UnitArgumentKind::FormalLocal,
              copyOut, IntegerAttr{}, copyIn,
              isRef ? FlatSymbolRefAttr{}
                    : sim::get<sim::metadata::VpiLocal>(formal)));
          bool alreadyCaptured =
              llvm::any_of(captures, [&](const auto &capture) {
                return capture.first == getHierarchyName(formal) &&
                       usesContextStorage(unit.source, capture);
              });
          bool shared = !directTask &&
                        preparedCaptures.sharedFormals.contains(formal) &&
                        !alreadyCaptured;
          bool retained = !directTask &&
                          preparedCaptures.retainedFormals.contains(formal) &&
                          !alreadyCaptured;
          bool unnamed = reflectsUnnamed && !alreadyCaptured &&
                         !namedPaths.contains(getHierarchyName(formal));
          if ((reflectsFormals || shared || retained || unnamed) &&
              isStaticFormal(formal)) {
            auto storage = descriptors.find(getHierarchyName(formal));
            if (storage != descriptors.end() &&
                isContextResolvableStorage(storage->second)) {
              formalBindings.push_back(sim::DescriptorBindingAttr::get(
                  context, builder.getStringAttr(getHierarchyName(formal)),
                  storage->second.id, sim::RefType::get(context, *type)));
            } else if (shared) {
              emitError(getSemanticLocation(formal))
                  << "a reference to the argument '"
                  << formal.getName().value_or("")
                  << "' of a static function from outside of the function is "
                     "not supported for this type";
              invalid = true;
              continue;
            }
          }
          if (directTask && copyOut) {
            unsigned destinationArgument = reordered.size();
            reordered.push_back(sim::RefType::get(context, *type));
            reorderedAttrs.push_back(
                captureMetadata(builder, sim::CaptureKind::Formal));
            formalBindings.push_back(sim::ArgumentBindingAttr::get(
                context, builder.getStringAttr(getHierarchyName(formal)),
                destinationArgument, sim::UnitArgumentKind::CopyOutDestination,
                /*copyOut=*/false, IntegerAttr{}, /*copyIn=*/true));
          }
        }
        unsigned offset = reordered.size() - 1;
        reordered.append(inputs.begin() + 1, inputs.end());
        reorderedAttrs.append(argAttrs.begin() + 1, argAttrs.end());
        for (Attribute binding : bindings) {
          if (instanceClassMethod) {
            StringRef path =
                TypeSwitch<Attribute, StringRef>(binding)
                    .Case<sim::ArgumentBindingAttr, sim::LocalBindingAttr,
                          sim::ConstantBindingAttr>(
                        [](auto value) { return value.getPath().getValue(); })
                    .Default([](Attribute) { return StringRef{}; });
            if (path == classThisPath)
              continue;
          }
          auto argument = dyn_cast<sim::ArgumentBindingAttr>(binding);
          if (!argument) {
            formalBindings.push_back(binding);
            continue;
          }
          formalBindings.push_back(sim::ArgumentBindingAttr::get(
              context, argument.getPath(), argument.getArgument() + offset,
              argument.getKind(), argument.getCopyOut(),
              argument.getLvalueNode(), argument.getCopyIn(),
              argument.getVpiLocal()));
        }
        inputs = std::move(reordered);
        argAttrs = std::move(reorderedAttrs);
        bindings = std::move(formalBindings);
      }
      auto isStored = [&](StringRef path) {
        return llvm::any_of(bindings,
                            [&](Attribute binding) {
                              auto stored =
                                  dyn_cast<sim::DescriptorBindingAttr>(binding);
                              return stored &&
                                     stored.getPath().getValue() == path;
                            }) ||
               llvm::any_of(captures, [&](const auto &capture) {
                 return capture.first == path;
               });
      };
      auto markUnstored = [&](StringRef path) {
        if (auto storage = descriptors.find(path); storage != descriptors.end())
          unstoredVariables.insert(storage->second.id);
      };
      for (Operation *formal : formals)
        if (isStaticFormal(formal) && !isStored(getHierarchyName(formal)))
          markUnstored(getHierarchyName(formal));
      // A function without a return statement that has a value returns the
      // value of its variable, which VPI can write. In the others that have no
      // use for the variable, a store by each such statement would make a
      // function with no other effect write a variable (IEEE 1800-2023 13.4.1,
      // 13.4.2).
      std::optional<StringRef> returnPath = subroutine.getReturnVariablePath();
      if (returnPath && !isStored(*returnPath) &&
          subroutine.getDefaultLifetime() ==
              semantic::SVVariableLifetime::Static) {
        auto storage = descriptors.find(*returnPath);
        if (dpiImport || preparedCaptures.returnsValue.contains(unit.source))
          markUnstored(*returnPath);
        else if (preserveVPIMethodBindings && storage != descriptors.end() &&
                 isContextResolvableStorage(storage->second))
          bindings.push_back(sim::DescriptorBindingAttr::get(
              context, builder.getStringAttr(*returnPath), storage->second.id,
              sim::RefType::get(context, storage->second.type)));
      }
    }

    if (invalid)
      continue;
    SmallVector<Type> results;
    bool isVoidFunction = false;
    if (unit.entryKind == sim::EntryKind::Function) {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      if (!subroutine) {
        if (!isa<semantic::SVVariableSymbolOp,
                 semantic::SVClassPropertySymbolOp>(unit.source)) {
          emitError(getSemanticLocation(unit.source))
              << "synthetic zero-time function has an unsupported source";
          invalid = true;
        } else {
          isVoidFunction = true;
        }
      } else {
        bool dpiImport = subroutine.getIsDpiImport().value_or(false);
        bool dpiExport = subroutine.getDpiExportCIdentifierAttr() != nullptr;
        if (subroutine.getSubroutineKind() ==
                semantic::SVSubroutineKind::Function &&
            !subroutine.getIsConstructor().value_or(false)) {
          std::optional<SymbolRefAttr> returnSymbol =
              subroutine.getReturnVariableSymbol();
          FailureOr<Type> resultType = failure();
          Type semanticResultType;
          if (returnSymbol) {
            auto symbol =
                semanticSymbols.find(returnSymbol->getLeafReference());
            if (symbol == semanticSymbols.end()) {
              emitError(getSemanticLocation(unit.source))
                  << "function return variable does not resolve";
              invalid = true;
              continue;
            }
            resultType = getNormalizedSemanticType(symbol->second);
            if (auto attr =
                    symbol->second->getAttrOfType<TypeAttr>("semantic_type"))
              semanticResultType = attr.getValue();
          } else {
            auto semanticType =
                unit.source->getAttrOfType<TypeAttr>("semantic_type");
            auto subroutineType = semanticType
                                      ? dyn_cast<semantic::SubroutineType>(
                                            semanticType.getValue())
                                      : semantic::SubroutineType{};
            auto signature =
                subroutineType
                    ? dyn_cast<FunctionType>(subroutineType.getSignature())
                    : FunctionType{};
            if (!signature || signature.getNumResults() != 1) {
              emitError(getSemanticLocation(unit.source))
                  << (dpiImport
                          ? "DPI function has no resolved return signature"
                          : "function is missing its elaborated return "
                            "variable "
                            "and resolved return signature");
              invalid = true;
              continue;
            }
            semanticResultType = signature.getResult(0);
            if (!isa<semantic::VoidType>(semanticResultType))
              resultType = normalizeSemanticType(
                  semanticResultType, getSemanticLocation(unit.source), module);
          }
          bool voidResult =
              isa_and_nonnull<semantic::VoidType>(semanticResultType);
          isVoidFunction = voidResult;
          if (!voidResult && failed(resultType)) {
            invalid = true;
            continue;
          }
          if ((dpiImport || dpiExport) && !voidResult &&
              (!semanticResultType ||
               failed(getDPIABIKind(semanticResultType,
                                    getSemanticLocation(unit.source))))) {
            invalid = true;
            continue;
          }
          if (!voidResult)
            results.push_back(*resultType);
        }
      }
    } else if (unit.entryKind == sim::EntryKind::Observer) {
      Type resultType;
      if (unit.observerResult == ObserverResult::Truth ||
          unit.observerResult == ObserverResult::Event ||
          unit.observerResult == ObserverResult::Differs ||
          unit.observerResult == ObserverResult::MonitorIndex ||
          unit.observerResult == ObserverResult::Flips) {
        resultType = builder.getI1Type();
      } else if (unit.observerResult == ObserverResult::NetDelay) {
        resultType = builder.getIntegerType(3 * 64);
      } else if (auto coerced = sim::get<sim::metadata::ObserverCoercedType>(
                     unit.source)) {
        resultType = coerced.getValue();
      } else {
        FailureOr<Type> normalized = getNormalizedSemanticType(unit.source);
        if (failed(normalized)) {
          invalid = true;
          continue;
        }
        resultType = isa<FloatType>(*normalized)
                         ? *normalized
                         : sim::getPackedScalarType(*normalized);
        if (!resultType) {
          emitError(getSemanticLocation(unit.source))
              << "observer expression does not have a packed scalar result";
          invalid = true;
          continue;
        }
      }
      results.push_back(resultType);
    }
    llvm::append_range(results, copyOutResultTypes);
    FunctionType type = FunctionType::get(context, inputs, results);
    NamedAttribute bindingAttr =
        sim::named<sim::metadata::Bindings>(builder.getArrayAttr(bindings));
    uint64_t timeUnitFs = designPrecisionFs;
    uint64_t timePrecisionFs = designPrecisionFs;
    uint64_t scopeID = getScopeId(unit.source);
    if (scopeID < scopes.declarations.size()) {
      sim::SimScopeDeclOp scope = scopes.declarations[scopeID];
      timeUnitFs = scope->getAttrOfType<IntegerAttr>("dpi_unit_femtoseconds")
                       .getValue()
                       .getZExtValue();
      timePrecisionFs =
          scope->getAttrOfType<IntegerAttr>("dpi_precision_femtoseconds")
              .getValue()
              .getZExtValue();
    }
    if (auto attr = unit.source->getAttrOfType<IntegerAttr>("time_unit_fs")) {
      std::optional<uint64_t> value = getUnsigned64(attr);
      if (!value) {
        emitError(getSemanticLocation(unit.source))
            << "code unit time scale does not fit an unsigned 64-bit value";
        invalid = true;
        continue;
      }
      timeUnitFs = *value;
    }
    if (auto attr =
            unit.source->getAttrOfType<IntegerAttr>("time_precision_fs")) {
      std::optional<uint64_t> value = getUnsigned64(attr);
      if (!value) {
        emitError(getSemanticLocation(unit.source))
            << "code unit time precision does not fit an unsigned 64-bit "
               "value";
        invalid = true;
        continue;
      }
      timePrecisionFs = *value;
    }
    if (timeUnitFs < designPrecisionFs || timeUnitFs % designPrecisionFs != 0) {
      emitError(getSemanticLocation(unit.source))
          << "code unit time scale is incompatible with design precision";
      invalid = true;
      continue;
    }
    NamedAttribute delayScaleAttr = sim::named<sim::metadata::DelayScale>(
        builder.getI64IntegerAttr(timeUnitFs / designPrecisionFs));
    NamedAttribute delayQuantumAttr = sim::named<sim::metadata::DelayQuantum>(
        builder.getI64IntegerAttr(timePrecisionFs / designPrecisionFs));
    SmallVector<NamedAttribute> functionAttrs{
        bindingAttr, delayScaleAttr, delayQuantumAttr,
        builder.getNamedAttr("code_unit_id",
                             builder.getI64IntegerAttr(unit.id))};
    if (auto cells = sdfDelayCells.lookup(unit.source))
      functionAttrs.push_back(sim::named<sim::metadata::SdfDelayCells>(cells));
    if (auto cells = primitiveDelayCells.lookup(unit.id))
      functionAttrs.push_back(sim::named<sim::metadata::VpiDelayCells>(cells));
    if (auto gate = undelayedWritableGates.lookup(unit.id))
      functionAttrs.push_back(
          sim::named<sim::metadata::VpiPrimitiveDelaySource>(gate));
    if (isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source)) {
      // Only a check whose anchor VPI may write has cells.
      if (auto anchor = sim::get<sim::metadata::VpiAnchor>(unit.source))
        if (auto cells = timingCheckDelayCells.lookup(anchor.getAttr())) {
          functionAttrs.push_back(sim::named<sim::metadata::VpiAnchor>(anchor));
          functionAttrs.push_back(
              sim::named<sim::metadata::VpiDelayCells>(cells));
        }
      auto times = unit.source->getAttrOfType<DenseI64ArrayAttr>(
          "timing_check_arg_time_fs");
      auto isTime = unit.source->getAttrOfType<DenseI64ArrayAttr>(
          "timing_check_arg_is_time");
      if (!times || !isTime || times.size() != isTime.size()) {
        emitError(getSemanticLocation(unit.source))
            << "basic timing check has no frozen time ABI";
        invalid = true;
        continue;
      }
      SmallVector<int64_t> ticks;
      if (auto adjusted =
              sim::get<sim::metadata::TimingAdjustedTicks>(unit.source)) {
        ticks.assign(times.size(), 0);
        if (adjusted.size() != 2 || ticks.size() <= 3) {
          emitError(getSemanticLocation(unit.source))
              << "negative timing check has a malformed adjusted tick ABI";
          invalid = true;
        } else {
          ticks[2] = adjusted[0];
          ticks[3] = adjusted[1];
        }
      } else {
        ticks.reserve(times.size());
        for (auto [value, time] :
             llvm::zip_equal(times.asArrayRef(), isTime.asArrayRef())) {
          if (time && value % static_cast<int64_t>(designPrecisionFs) != 0) {
            emitError(getSemanticLocation(unit.source))
                << "basic timing-check limit is incompatible with design "
                   "precision";
            invalid = true;
            break;
          }
          ticks.push_back(time ? value / static_cast<int64_t>(designPrecisionFs)
                               : 0);
        }
      }
      if (invalid)
        continue;
      functionAttrs.push_back(sim::named<sim::metadata::TimingCheckArgTicks>(
          builder.getDenseI64ArrayAttr(ticks)));
      functionAttrs.push_back(sim::named<sim::metadata::TimingCheckCoordinator>(
          builder.getUnitAttr()));
      for (StringRef name :
           {"timing_check_kind", "timing_check_arg_expression_children",
            "timing_check_arg_condition_children",
            "timing_check_arg_effective_edges"}) {
        Attribute value = unit.source->getAttr(name);
        if (!value) {
          emitError(getSemanticLocation(unit.source))
              << "basic timing check is missing '" << name << "'";
          invalid = true;
          break;
        }
        functionAttrs.push_back(builder.getNamedAttr(name, value));
      }
      if (invalid)
        continue;
      for (StringRef name : std::initializer_list<StringRef>{
               "timing_check_arg_condition_predicates",
               "timing_check_role_conditions", "timing_check_event_based",
               "timing_check_remain_active",
               sim::metadata::TimingDelayedStorageIds::getNameStr(),
               sim::metadata::TimingDelayedSourceDelays::getNameStr(),
               sim::metadata::NegativeTimingAdjusted::getNameStr()})
        if (Attribute value = unit.source->getAttr(name))
          functionAttrs.push_back(builder.getNamedAttr(name, value));
      auto timingKind =
          unit.source->getAttrOfType<IntegerAttr>("timing_check_kind");
      auto eventBased =
          unit.source->getAttrOfType<BoolAttr>("timing_check_event_based");
      if (timingKind &&
          (timingKind.getInt() == 8 || timingKind.getInt() == 9) &&
          (!eventBased || !eventBased.getValue())) {
        // IEEE 1800-2017 31.4.2/.3 require the timer state machine whenever
        // event_based_flag can select zero.  An absent frozen attribute may
        // be backed by the semantic argument child and is therefore timer-
        // capable; inventory its one cold helper before actor lowering.
        if (nextStorageId == UINT64_MAX) {
          emitError(getSemanticLocation(unit.source))
              << "timer timing check exceeds the storage descriptor space";
          invalid = true;
          continue;
        }
        uint64_t timerStorageID = nextStorageId++;
        std::string hierarchy =
            (Twine("__talos_timing_timer_") + Twine(unit.id)).str();
        sim::SimStorageDeclOp::create(
            builder, getSemanticLocation(unit.source), timerStorageID, scopeID,
            builder.getI1Type(), sim::Lifetime::Design,
            builder.getStringAttr(hierarchy),
            builder.getStringAttr("timing-check timer deadline"),
            schedule::ComputeObservabilityKindAttr{},
            sim::VPITypeSemanticsAttr{});
        functionAttrs.push_back(sim::named<sim::metadata::TimingTimerStorage>(
            builder.getI64IntegerAttr(timerStorageID)));
      }
    }
    Operation *delayOwner = unit.observerResult == ObserverResult::NetDelay
                                ? unit.source->getParentOp()
                                : unit.source;
    if (auto mode =
            sim::get<sim::metadata::RuntimePropagationUnitDelay>(delayOwner))
      functionAttrs.push_back(
          sim::named<sim::metadata::RuntimePropagationUnitDelay>(mode));
    if (auto net = dyn_cast<semantic::SVNetSymbolOp>(delayOwner);
        unit.observerResult == ObserverResult::NetDelay && net &&
        net.getNetKind() == semantic::SVNetKind::TriReg)
      functionAttrs.push_back(sim::named<sim::metadata::RuntimeChargeDecay>(
          builder.getBoolAttr(!getNetInitializerExpressions(net).empty())));
    if (auto delays =
            unit.source->getAttrOfType<DenseI64ArrayAttr>("delay_fs")) {
      if (delays.empty() || delays.size() > 3) {
        emitError(getSemanticLocation(unit.source))
            << "propagation delay must contain one to three values";
        invalid = true;
        continue;
      }
      auto ticks = delayTicks(delays.asArrayRef());
      if (!ticks) {
        emitError(getSemanticLocation(unit.source))
            << "propagation delay is incompatible with design precision";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(
          sim::named<sim::metadata::PropagationDelays>(ticks));
    }
    if (auto udp = unit.source->getAttrOfType<DictionaryAttr>(
            udpSemanticMetadataAttrName)) {
      sim::UdpAttr declaration = getUdpDeclaration(udp);
      if (!declaration) {
        emitError(getSemanticLocation(unit.source))
            << "malformed frozen UDP declaration metadata";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(
          sim::named<sim::metadata::UdpMetadata>(declaration));
    }
    if (auto rules =
            unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules")) {
      SmallVector<Attribute> tickRules;
      bool rulesInvalid = false;
      for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
        DenseI64ArrayAttr delays = delayTicks(rule.getDelays().asArrayRef());
        DenseI64ArrayAttr reject =
            rule.getPulseReject()
                ? delayTicks(rule.getPulseReject().asArrayRef())
                : DenseI64ArrayAttr{};
        DenseI64ArrayAttr error =
            rule.getPulseError() ? delayTicks(rule.getPulseError().asArrayRef())
                                 : DenseI64ArrayAttr{};
        if (!delays || !reject || !error ||
            llvm::any_of(llvm::zip(reject.asArrayRef(), error.asArrayRef()),
                         [](auto pair) {
                           return std::get<1>(pair) < std::get<0>(pair);
                         })) {
          rulesInvalid = true;
          break;
        }
        tickRules.push_back(rule.withDelays(delays, reject, error));
      }
      if (rulesInvalid) {
        emitError(getSemanticLocation(unit.source))
            << "timing path delay is incompatible with design precision";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(sim::named<sim::metadata::TimingPathRules>(
          builder.getArrayAttr(tickRules)));
    }
    if (auto monitorRules = unit.source->getAttrOfType<ArrayAttr>(
            timingPathMonitorRulesAttrName))
      functionAttrs.push_back(
          sim::named<sim::metadata::TimingPathMonitorRules>(monitorRules));
    if (instanceClassMethod)
      functionAttrs.push_back(sim::named<sim::metadata::ThisArgument>(
          builder.getI32IntegerAttr(1)));
    else if (observerThisArgument)
      functionAttrs.push_back(sim::named<sim::metadata::ThisArgument>(
          builder.getI32IntegerAttr(*observerThisArgument)));
    if (isVoidFunction)
      functionAttrs.push_back(
          sim::named<sim::metadata::VoidFunction>(builder.getUnitAttr()));
    if ((unit.entryKind == sim::EntryKind::AlwaysComb ||
         unit.entryKind == sim::EntryKind::AlwaysLatch) &&
        preparedCaptures.passesWritableReference.contains(unit.source))
      functionAttrs.push_back(sim::named<sim::metadata::PassesWritableReference>(
          builder.getUnitAttr()));
    // A static function's return variable is captured as design storage rather
    // than bound as an activation-local, so name it for the return lowering.
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source))
      if (std::optional<StringRef> path = subroutine.getReturnVariablePath())
        functionAttrs.push_back(sim::named<sim::metadata::ReturnVariablePath>(
            builder.getStringAttr(*path)));
    if (isa<semantic::SVClassPropertySymbolOp>(unit.source))
      functionAttrs.push_back(
          sim::named<sim::metadata::StaticInitializer>(builder.getUnitAttr()));
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && subroutine.getIsConstructor().value_or(false))
      functionAttrs.push_back(
          sim::named<sim::metadata::Constructor>(builder.getUnitAttr()));
    if (unit.observerResult == ObserverResult::MonitorIndex)
      functionAttrs.push_back(
          sim::named<sim::metadata::ObserverKeepsValue>(builder.getUnitAttr()));
    if (unit.entryKind == sim::EntryKind::Observer)
      functionAttrs.push_back(
          sim::named<sim::metadata::ObserverResult>(builder.getI32IntegerAttr(
              static_cast<uint32_t>(unit.observerResult))));
    if (::talos::schedule::has<::talos::schedule::Field::OverrideEvaluator>(
            unit.source))
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::OverrideEvaluator>(
              builder.getUnitAttr()));
    if (unit.entryKind == sim::EntryKind::Observer) {
      std::optional<unsigned> width =
          results.empty()
              ? std::nullopt
              : analysis::getSimulationStorageBitWidth(results.front());
      if (!width) {
        emitError(getSemanticLocation(unit.source))
            << "observer result width is not fixed";
        invalid = true;
        continue;
      }
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::ObserverWidth>(
              builder.getI32IntegerAttr(*width)));
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::ObserverFourState>(
              builder.getBoolAttr(isa<sim::LogicType>(results.front()))));
    }
    if (auto subroutine =
            dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source)) {
      bool dpiImport = subroutine.getIsDpiImport().value_or(false);
      StringAttr dpiExport = subroutine.getDpiExportCIdentifierAttr();
      if (dpiImport || dpiExport) {
        FailureOr<PreparedDPISignature> signature =
            prepareDPISignature(subroutine, builder);
        if (failed(signature)) {
          invalid = true;
          continue;
        }
        StringAttr cIdentifier =
            dpiImport ? subroutine.getDpiCIdentifierAttr() : dpiExport;
        UnitAttr marker = builder.getUnitAttr();
        NamedAttribute role = dpiImport ? dpi::named<dpi::Import>(marker)
                                        : dpi::named<dpi::Export>(marker);
        IntegerAttr scopeID =
            builder.getI64IntegerAttr(scopes.lookupDPIScope(unit.source));
        IntegerAttr logicalInputs =
            builder.getI32IntegerAttr(signature->logicalInputs);
        functionAttrs.push_back(role);
        functionAttrs.push_back(dpi::named<dpi::CIdentifier>(cIdentifier));
        functionAttrs.push_back(dpi::named<dpi::ScopeId>(scopeID));
        functionAttrs.push_back(
            dpi::named<dpi::ABISignature>(signature->entries));
        functionAttrs.push_back(
            dpi::named<dpi::AggregateLayouts>(signature->aggregateLayouts));
        functionAttrs.push_back(dpi::named<dpi::LogicalInputs>(logicalInputs));
        sim::SimCodeUnitDeclOp declaration =
            codeUnitDeclarations.lookup(unit.source);
        declaration->setAttr(role.getName(), marker);
        dpi::set<dpi::CIdentifier>(declaration, cIdentifier);
        dpi::set<dpi::ABISignature>(declaration, signature->entries);
        dpi::set<dpi::AggregateLayouts>(declaration,
                                        signature->aggregateLayouts);
        dpi::set<dpi::LogicalInputs>(declaration, logicalInputs);
        if (!dpiImport)
          dpi::set<dpi::ScopeId>(declaration, scopeID);
        if (dpiImport) {
          IntegerAttr importID = builder.getI32IntegerAttr(
              getStableDPIID(subroutine.getDpiCIdentifierAttr().getValue()));
          functionAttrs.push_back(dpi::named<dpi::ImportId>(importID));
          dpi::set<dpi::ImportId>(declaration, importID);
          if (subroutine.getSubroutineKind() ==
              semantic::SVSubroutineKind::Task) {
            dpi::mark<dpi::Task>(declaration);
            functionAttrs.push_back(dpi::named<dpi::Task>(marker));
          }
          if (subroutine.getIsPure().value_or(false))
            functionAttrs.push_back(dpi::named<dpi::Pure>(marker));
          if (subroutine.getIsDpiContext().value_or(false))
            functionAttrs.push_back(dpi::named<dpi::Context>(marker));
        } else {
          dpi::mark<dpi::HasExports>(module);
          IntegerAttr exportID =
              builder.getI32IntegerAttr(getStableDPIID(dpiExport.getValue()));
          functionAttrs.push_back(dpi::named<dpi::ExportId>(exportID));
          dpi::set<dpi::ExportId>(declaration, exportID);
        }
      }
    }
    if (isa<semantic::SVPortConnectionOp>(unit.source))
      functionAttrs.push_back(
          builder.getNamedAttr("internal", builder.getUnitAttr()));
    if (auto primitive =
            unit.source->getAttrOfType<StringAttr>("primitive_name"))
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::PrimitiveName>(
              primitive));
    if (auto passSwitchIds =
            sim::get<sim::metadata::PassSwitchIds>(unit.source))
      functionAttrs.push_back(
          sim::named<sim::metadata::PassSwitchIds>(passSwitchIds));
    if (auto mosTopologyIds =
            sim::get<sim::metadata::MosTopologyIds>(unit.source))
      functionAttrs.push_back(
          sim::named<sim::metadata::MosTopologyIds>(mosTopologyIds));
    if (sim::has<sim::metadata::SequenceEndpointEvent>(unit.source)) {
      functionAttrs.push_back(
          sim::named<sim::metadata::SequenceEndpointMonitor>(
              builder.getUnitAttr()));
      functionAttrs.push_back(sim::named<sim::metadata::SequenceEndpointPath>(
          builder.getStringAttr(getHierarchyName(unit.source))));
    }
    bool clockingEventMonitor =
        isa<semantic::SVClockingBlockSymbolOp>(unit.source) &&
        (unit.source->hasAttr(clockingEventMonitorRequiredAttrName) ||
         unit.source->hasAttr(clockingEventListAttrName));
    bool timingCheckCoordinator =
        isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source);
    if (clockingEventMonitor) {
      functionAttrs.push_back(sim::named<sim::metadata::ClockingEventMonitor>(
          builder.getUnitAttr()));
      functionAttrs.push_back(
          sim::named<sim::metadata::ClockingEventMonitorPath>(
              builder.getStringAttr(getHierarchyName(unit.source))));
    }
    StringRef hierarchy = isa<semantic::SVPortConnectionOp>(unit.source)
                              ? getHierarchyName(unit.source->getParentOp())
                              : getHierarchyName(unit.source);
    if (!hierarchy.empty())
      functionAttrs.push_back(sim::named<sim::metadata::HierarchicalName>(
          builder.getStringAttr(hierarchy)));
    if (unit.entryKind == sim::EntryKind::Task)
      if (auto targetID = sim::get<sim::metadata::ControlTargetId>(unit.source))
        functionAttrs.push_back(
            sim::named<sim::metadata::ControlTargetId>(targetID));
    if (auto targetID = cov::get<cov::BlockEventTargetId>(unit.source))
      functionAttrs.push_back(cov::named<cov::BlockEventTargetId>(targetID));
    // Clocking inputs must be sampled before program-domain Reactive work.
    // Keep the shared event-list monitor in the design domain even when the
    // clocking block is declared lexically inside a program.
    // A checker's solve has to precede the Observed region and the checker's
    // Reactive processes wherever the checker is instantiated (17.7.2, 17.7.3).
    // IEEE 1800-2023 23.3.3, 24.3.2: a program's input port is a continuous
    // assignment from the design object it connects, made by the design.
    // Only the program-driven side of a port updates in the reactive region
    // set, so an input copy settles in the active set, before program code.
    bool designDrivenPort = unit.entryKind == sim::EntryKind::PortInput ||
                            unit.entryKind == sim::EntryKind::PortInitialize;
    bool programCodeUnit =
        !clockingEventMonitor && !designDrivenPort &&
        !unit.source->hasAttr("talos.free_solve_process") &&
        isProgramCodeUnit(unit.source, programDefinitionsByName,
                          programInstances);
    bool invariantAssertionMonitor = false;
    if (programCodeUnit && unit.entryKind == sim::EntryKind::Always)
      unit.source->walk([&](semantic::SVConcurrentAssertionStatementOp) {
        invariantAssertionMonitor = true;
        return WalkResult::interrupt();
      });
    // IEEE 1800-2017 24.3.1 gives concurrent assertions invariant scheduling
    // in program and design code: their monitor samples in Preponed and
    // evaluates in Observed. The frontend represents a static assertion item
    // as a synthetic always code unit; it is not a program process and must
    // not participate in program completion accounting. Its action actor is
    // separately scheduled in Reactive by concurrent-assertion lowering.
    bool programDomain = programCodeUnit && !invariantAssertionMonitor;
    bool programProceduralRoot = unit.entryKind == sim::EntryKind::Initial ||
                                 unit.entryKind == sim::EntryKind::Always ||
                                 unit.entryKind == sim::EntryKind::AlwaysComb ||
                                 unit.entryKind == sim::EntryKind::AlwaysFF ||
                                 unit.entryKind == sim::EntryKind::AlwaysLatch;
    if (programDomain && programProceduralRoot && !hierarchy.empty())
      functionAttrs.push_back(
          ::talos::schedule::named<::talos::schedule::Field::ProgramOwnerId>(
              builder.getI64IntegerAttr(stableCodeUnitID(hierarchy))));
    // Final procedures are held in the runtime's end-of-simulation phase; the
    // compute graph independently places their executable fragment in its
    // postponed plan.  Their process ABI home must remain Active even when the
    // declaration belongs to a program block.  Encoding a program final as a
    // Reactive-home final is rejected by both native and bytecode scheduling
    // because no ordinary reactive work may be introduced during finalization.
    bool finalProcedure = unit.entryKind == sim::EntryKind::Final;
    // IEEE 1800-2023 17.7.3 schedules checker procedures and continuous
    // assignments in Reactive, so their nonblocking updates commit in Re-NBA.
    // Plain `always` is illegal in a checker (17.5): an Always unit there is
    // the frontend's static assertion monitor, whose concurrent assertions
    // keep invariant scheduling. Checker code is not program code and takes
    // no part in program completion.
    bool checkerProcess =
        unit.source
            ->getParentOfType<semantic::SVCheckerInstanceBodySymbolOp>() &&
        (unit.entryKind == sim::EntryKind::Initial ||
         unit.entryKind == sim::EntryKind::AlwaysComb ||
         unit.entryKind == sim::EntryKind::AlwaysFF ||
         unit.entryKind == sim::EntryKind::AlwaysLatch ||
         unit.entryKind == sim::EntryKind::Continuous);
    if (checkerProcess)
      functionAttrs.push_back(
          sim::named<sim::metadata::CheckerProcedure>(builder.getUnitAttr()));
    // IEEE 1800-2017 31.4.1 defines simultaneous timing-check transitions by
    // simulation time, not by an individual scheduler producer wave. Observed
    // remains the coordinator's ABI home and legal notifier-publication region;
    // numeric-lookahead checks carry a slot_final wait marker that the
    // scheduler admits only after Reactive/Re-Inactive/Re-NBA quiesce.
    sim::EventRegion homeRegion =
        timingCheckCoordinator      ? sim::EventRegion::Observed
        : invariantAssertionMonitor ? sim::EventRegion::Observed
        : (programDomain && !finalProcedure) || checkerProcess
            ? sim::EventRegion::Reactive
            : sim::EventRegion::Active;
    functionAttrs.push_back(builder.getNamedAttr(
        "home_region", sim::EventRegionAttr::get(context, homeRegion)));
    functionAttrs.push_back(builder.getNamedAttr(
        "domain", sim::ExecutionDomainAttr::get(
                      context, programDomain ? sim::ExecutionDomain::Program
                                             : sim::ExecutionDomain::Design)));
    if (preserveVPIFrames &&
        (isa<semantic::SVProceduralBlockSymbolOp>(unit.source) ||
         isa<semantic::SVSubroutineSymbolOp>(unit.source)))
      functionAttrs.push_back(
          sim::named<sim::metadata::VpiFrameInstrumentation>(
              builder.getUnitAttr()));
    if (auto written =
            preparedCaptures.calleeWrittenProperties.find(unit.source);
        written != preparedCaptures.calleeWrittenProperties.end()) {
      SmallVector<Attribute> fields;
      for (Operation *property : written->second)
        if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property))
          fields.push_back(field);
      if (!fields.empty())
        functionAttrs.push_back(sim::named<sim::metadata::CalleeWrittenFields>(
            builder.getArrayAttr(fields)));
    }
    unit.function = sim::SimFuncOp::create(
        builder, getSemanticLocation(unit.source), unit.symbol, type,
        unit.entryKind, functionAttrs, argAttrs);
    SymbolTable::setSymbolVisibility(
        unit.function, unit.source->hasAttr("dpi_export_c_identifier")
                           ? SymbolTable::Visibility::Nested
                           : SymbolTable::Visibility::Private);

    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        subroutine && subroutine.getIsDpiImport().value_or(false)) {
      unit.function.getBody().getBlocks().clear();
      continue;
    }

    OpBuilder bodyBuilder =
        OpBuilder::atBlockEnd(&unit.function.getBody().front());
    auto lookupCaptureArgument = [&](StringRef path) -> Value {
      auto frozenBindings = sim::get<sim::metadata::Bindings>(unit.function);
      if (!frozenBindings)
        return {};
      for (Attribute attribute : frozenBindings) {
        auto binding = dyn_cast<sim::ArgumentBindingAttr>(attribute);
        if (binding && binding.getKind() == sim::UnitArgumentKind::Direct &&
            binding.getPath().getValue() == path)
          return unit.function.getBody().front().getArgument(
              binding.getArgument());
      }
      return {};
    };
    if (unit.entryKind == sim::EntryKind::Observer ||
        isa<semantic::SVPortConnectionOp>(unit.source)) {
      bodyBuilder.clone(*unit.source);
    } else if (isa<semantic::SVVariableSymbolOp,
                   semantic::SVClassPropertySymbolOp>(unit.source)) {
      SmallVector<Operation *> initializer = getChildren(unit.source);
      auto memberOrdinals = unit.source->getAttrOfType<DenseI64ArrayAttr>(
          "talos.aggregate_member_initializer_ordinals");
      if (memberOrdinals &&
          initializer.size() != static_cast<size_t>(memberOrdinals.size())) {
        emitError(getSemanticLocation(unit.source))
            << "aggregate member initializer metadata has "
            << memberOrdinals.size() << " ordinals but " << initializer.size()
            << " expressions";
        invalid = true;
      } else if (memberOrdinals) {
        for (auto [expression, ordinal] :
             llvm::zip_equal(initializer, memberOrdinals.asArrayRef())) {
          Operation *cloned = bodyBuilder.clone(*expression);
          sim::set<sim::metadata::InitializeStatic>(
              cloned, builder.getStringAttr(getHierarchyName(unit.source)));
          sim::set<sim::metadata::InitializeSubelement>(
              cloned, builder.getI64IntegerAttr(ordinal));
        }
      } else if (initializer.size() != 1) {
        emitError(getSemanticLocation(unit.source))
            << "design initializer must have one expression";
        invalid = true;
      } else {
        Operation *cloned = bodyBuilder.clone(*initializer.front());
        sim::set<sim::metadata::InitializeStatic>(
            cloned, builder.getStringAttr(getHierarchyName(unit.source)));
      }
    } else if (isa<semantic::SVNetSymbolOp>(unit.source)) {
      SmallVector<Operation *> initializer =
          getNetInitializerExpressions(unit.source);
      if (initializer.size() != 1) {
        emitError(getSemanticLocation(unit.source))
            << "net initializer must have one expression";
        invalid = true;
      } else {
        Operation *cloned = bodyBuilder.clone(*initializer.front());
        sim::set<sim::metadata::InitializeNet>(
            cloned, builder.getStringAttr(getHierarchyName(unit.source)));
        if (Operation *delay = getRuntimePropagationDelay(unit.source))
          bodyBuilder.clone(*delay);
      }
    } else {
      auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      auto owner =
          subroutine ? getOwningClass(subroutine) : semantic::SVClassTypeOp{};
      auto clonePropertyInitializers = [&](OpBuilder &initializerBuilder) {
        if (!owner)
          return;
        Value receiver = unit.function.getBody().front().getArgument(1);
        for (Operation *member : getChildren(owner)) {
          auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
          if (!property ||
              property.getLifetime() == semantic::SVVariableLifetime::Static ||
              classes.covergroupFieldStorageTypes.count(property))
            continue;
          SmallVector<Operation *> initializer = getChildren(property);
          if (initializer.empty()) {
            FailureOr<Type> type = queryNormalizedSemanticType(property);
            FlatSymbolRefAttr field = classFieldSymbols.lookup(property);
            if (succeeded(type) && field) {
              Value value = createDefaultValue(
                  initializerBuilder, getSemanticLocation(property), *type);
              if (!value) {
                emitError(getSemanticLocation(property))
                    << "class property has no default initialization value";
                invalid = true;
                continue;
              }
              auto receiverType =
                  cast<sim::ClassHandleType>(receiver.getType());
              Type referenceType = sim::ManagedRefType::get(
                  context, *type, receiverType.getClassName());
              auto reference = sim::SimClassFieldRefOp::create(
                  initializerBuilder, getSemanticLocation(property),
                  referenceType, receiver, field);
              auto store = sim::SimManagedStoreOp::create(
                  initializerBuilder, getSemanticLocation(property), value,
                  reference);
              UnitAttr marker = builder.getUnitAttr();
              markPreparedInitializer(value);
              sim::set<sim::metadata::PreparedInitializer>(reference, marker);
              sim::set<sim::metadata::PreparedInitializer>(store, marker);
            }
            continue;
          }
          Operation *cloned = initializerBuilder.clone(*initializer.front());
          if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property))
            sim::set<sim::metadata::InitializeField>(cloned, field);
        }
      };
      bool constructor =
          subroutine && subroutine.getIsConstructor().value_or(false);
      bool initialized = false;
      if (constructor && owner && !owner.getBaseClass()) {
        clonePropertyInitializers(bodyBuilder);
        initialized = true;
      }
      if (constructor && owner && owner.getBaseClass()) {
        bool hasExplicitSuperCall = false;
        for (Operation *child : getChildren(unit.source))
          child->walk([&](semantic::SVNewClassExpressionOp construct) {
            hasExplicitSuperCall |= construct.getIsSuperClass();
          });
        auto baseHandle =
            dyn_cast<semantic::ClassHandleType>(*owner.getBaseClass());
        auto base = baseHandle
                        ? semanticClasses.find(
                              baseHandle.getClassName().getLeafReference())
                        : semanticClasses.end();
        if (base == semanticClasses.end()) {
          emitError(getSemanticLocation(owner))
              << "constructor cannot resolve its base class";
          invalid = true;
        } else if (!hasExplicitSuperCall) {
          semantic::SVCallExpressionOp extendsCall;
          for (Operation *member : getChildren(owner)) {
            auto call = dyn_cast<semantic::SVCallExpressionOp>(member);
            auto target =
                call ? dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
                           resolveDirectCallee(call))
                     : semantic::SVSubroutineSymbolOp{};
            if (!target || !target.getIsConstructor().value_or(false) ||
                getOwningClass(target) != base->second)
              continue;
            extendsCall = call;
            break;
          }
          if (extendsCall) {
            auto cloned = cast<semantic::SVCallExpressionOp>(
                bodyBuilder.clone(*extendsCall));
            // Slang represents a constructor call in an extends clause as a
            // direct child of the class rather than of the explicit
            // constructor. Execute it with the current object as the base
            // receiver before initializing the derived fields.
            sim::mark<sim::metadata::ClassSuper>(cloned);
          } else if (semantic::SVSubroutineSymbolOp baseConstructor =
                         constructorSourceFor(base->second)) {
            // normalizeArgumentDefaults has written a call with arguments.
            OperationState callState(
                getSemanticLocation(subroutine),
                semantic::SVCallExpressionOp::getOperationName());
            callState.addAttribute(
                "node_id", builder.getI64IntegerAttr(subroutine.getNodeId()));
            callState.addAttribute(
                "semantic_type",
                TypeAttr::get(semantic::VoidType::get(context)));
            callState.addAttribute("callee_name", builder.getStringAttr("new"));
            callState.addAttribute("is_system_call",
                                   builder.getBoolAttr(false));
            callState.addAttribute(
                "subroutine_kind",
                semantic::SVSubroutineKindAttr::get(
                    context, baseConstructor.getSubroutineKind()));
            callState.addAttribute("argument_count",
                                   builder.getI64IntegerAttr(0));
            callState.addAttribute("has_this_class",
                                   builder.getBoolAttr(false));
            callState.addAttribute("is_super_class", builder.getBoolAttr(true));
            callState.addAttribute("has_output_arguments",
                                   builder.getBoolAttr(false));
            callState.addAttribute(
                "referenced_path",
                builder.getStringAttr(getHierarchyName(baseConstructor)));
            callState.addAttribute("has_iterator_expression",
                                   builder.getBoolAttr(false));
            callState.addAttribute("has_inline_constraints",
                                   builder.getBoolAttr(false));
            callState.addAttribute("constraint_restrictions",
                                   builder.getArrayAttr({}));
            callState.addAttribute("defaulted_arguments",
                                   builder.getDenseI64ArrayAttr({}));
            callState.addRegion();
            auto call = cast<semantic::SVCallExpressionOp>(
                bodyBuilder.create(callState));
            call.getBody().emplaceBlock();
          } else if (FlatSymbolRefAttr baseConstructor =
                         constructorSymbolFor(base->second)) {
            Type baseReceiverType = sim::ClassHandleType::get(
                context,
                FlatSymbolRefAttr::get(
                    context, classSymbols.lookup(base->second).getValue()));
            Value receiver = unit.function.getBody().front().getArgument(1);
            Value baseReceiver = sim::SimClassCastOp::create(
                bodyBuilder, getSemanticLocation(subroutine), baseReceiverType,
                receiver);
            SmallVector<Value> baseCaptures;
            Operation *baseCaptureSource =
                constructorCaptureSourceFor(base->second);
            for (const auto &capture : unitCaptures[baseCaptureSource]) {
              if (usesContextStorage(baseCaptureSource, capture))
                continue;
              Value value = lookupCaptureArgument(capture.first);
              if (!value) {
                emitError(getSemanticLocation(subroutine))
                    << "constructor has no binding for base capture: "
                    << capture.first;
                invalid = true;
                break;
              }
              baseCaptures.push_back(value);
            }
            sim::SimClassDirectCallOp::create(
                bodyBuilder, getSemanticLocation(subroutine), TypeRange{},
                baseConstructor, baseReceiver, baseCaptures);
          } else {
            emitError(getSemanticLocation(subroutine))
                << "constructor cannot resolve its base constructor";
            invalid = true;
          }
          clonePropertyInitializers(bodyBuilder);
          initialized = true;
        }
      }
      bool moveBody = subroutine && !constructor &&
                      sourceUseCounts.lookup(unit.source) == 1 &&
                      !sourcesWithNestedUnits.contains(unit.source);
      for (Operation *child : getChildren(unit.source)) {
        // Declarative children remain in the frozen semantic symbol table.
        // Cloning any Symbol into the isolated simulation function would put
        // it below an operation without the SymbolTable trait.
        if (isa<SymbolOpInterface>(child))
          continue;
        if (sim::has<sim::metadata::PropagationDelays>(unit.function) &&
            isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(child))
          continue;
        Operation *clonedChild = child;
        if (moveBody)
          child->moveBefore(bodyBuilder.getInsertionBlock(),
                            bodyBuilder.getInsertionBlock()->end());
        else
          clonedChild = bodyBuilder.clone(*child);
        if (constructor && owner && owner.getBaseClass() && !initialized) {
          Operation *superStatement = nullptr;
          clonedChild->walk([&](semantic::SVNewClassExpressionOp construct) {
            if (!construct.getIsSuperClass() || superStatement)
              return;
            Operation *anchor = construct;
            while (anchor != clonedChild &&
                   !isa<semantic::SVStatementListOp>(anchor->getParentOp()))
              anchor = anchor->getParentOp();
            superStatement =
                isa<semantic::SVStatementListOp>(anchor->getParentOp())
                    ? anchor
                    : clonedChild;
          });
          if (superStatement) {
            OpBuilder initializerBuilder(superStatement);
            initializerBuilder.setInsertionPointAfter(superStatement);
            clonePropertyInitializers(initializerBuilder);
            initialized = true;
          }
        }
      }
      if (constructor && !initialized)
        clonePropertyInitializers(bodyBuilder);
    }
    // Materialize declaration initializers before annotating calls. A walk is
    // not required to revisit operations inserted beneath the current node,
    // so doing both in one walk could leave calls in local initializers
    // without their frozen callee contract.
    unit.function.walk([&](semantic::SVVariableDeclStatementOp declaration) {
      auto symbol = semanticSymbols.find(
          declaration.getReferencedSymbol().getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      SmallVector<Operation *> initializer = getChildren(symbol->second);
      if (initializer.empty())
        return;
      // A static variable owns a separate zero-time initializer code unit,
      // invoked by the root before any process is spawned.  Re-cloning that
      // initializer into its procedural declaration would evaluate it a
      // second time on first execution (and would require a second, different
      // capture ABI).  The declaration is only a lexical occurrence of the
      // already initialized descriptor-backed object.
      if (auto variable =
              dyn_cast<semantic::SVVariableSymbolOp>(symbol->second);
          variable &&
          variable.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      OpBuilder declarationBuilder =
          OpBuilder::atBlockEnd(&declaration->getRegion(0).front());
      auto memberOrdinals = symbol->second->getAttrOfType<DenseI64ArrayAttr>(
          "talos.aggregate_member_initializer_ordinals");
      if (!memberOrdinals) {
        declarationBuilder.clone(*initializer.front());
        return;
      }
      if (initializer.size() != static_cast<size_t>(memberOrdinals.size())) {
        emitError(getSemanticLocation(symbol->second))
            << "aggregate member initializer metadata has "
            << memberOrdinals.size() << " ordinals but " << initializer.size()
            << " expressions";
        invalid = true;
        return;
      }
      sim::mark<sim::metadata::AggregateMemberInitializers>(declaration);
      for (auto [expression, ordinal] :
           llvm::zip_equal(initializer, memberOrdinals.asArrayRef())) {
        Operation *cloned = declarationBuilder.clone(*expression);
        sim::set<sim::metadata::InitializeSubelement>(
            cloned, builder.getI64IntegerAttr(ordinal));
      }
    });
    auto propertyInitializer =
        dyn_cast<semantic::SVClassPropertySymbolOp>(unit.source);
    bool staticInitializer =
        isa<semantic::SVVariableSymbolOp>(unit.source) ||
        (propertyInitializer && propertyInitializer.getLifetime() ==
                                    semantic::SVVariableLifetime::Static);
    // Freezes the default of a history operand before the semantic symbols are
    // erased. History underflow must not use the variable's later value.
    auto freezeSampleDefault = [&](Operation *named, Operation *symbol) {
      if (auto snapshot = sampleDefaultSnapshots.find(symbol);
          snapshot != sampleDefaultSnapshots.end())
        sim::set<sim::metadata::SampleDefaultSnapshot>(
            named, builder.getI64IntegerAttr(snapshot->second));
      // A loop iterator denotes the current iteration, even inside a
      // reference to an earlier clock tick (16.5.1).
      if (isa<semantic::SVIteratorSymbolOp>(symbol))
        sim::mark<sim::metadata::SampleDefaultCurrent>(named);
      auto sampledVariable = dyn_cast<semantic::SVVariableSymbolOp>(symbol);
      auto sampledProperty =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol);
      if (sampledVariable ||
          (sampledProperty && sampledProperty.getLifetime() ==
                                  semantic::SVVariableLifetime::Static)) {
        if (sampledVariable && sampledVariable.getLifetime() ==
                                   semantic::SVVariableLifetime::Automatic) {
          sim::mark<sim::metadata::SampleDefaultCurrent>(named);
        } else {
          auto initializer = getChildren(symbol);
          if (initializer.size() == 1 &&
              !sim::has<sim::metadata::SampleDefaultSnapshot>(named)) {
            if (auto spelling = getConstantSpelling(initializer.front()))
              sim::set<sim::metadata::SampleDefaultConstant>(
                  named, builder.getStringAttr(*spelling));
            else
              sim::mark<sim::metadata::SampleDefaultDynamic>(named);
          }
        }
      }
    };
    unit.function.walk([&](Operation *nested) {
      if (sim::has<sim::metadata::InitializeStatic>(nested))
        if (auto snapshot = sampleDefaultSnapshots.find(unit.source);
            snapshot != sampleDefaultSnapshots.end())
          sim::set<sim::metadata::InitializeSampleDefault>(
              nested, builder.getI64IntegerAttr(snapshot->second));
      if (auto call = dyn_cast<semantic::SVCallExpressionOp>(nested)) {
        freezeCallContract(call);
        return;
      }
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested)) {
        auto symbol = semanticSymbols.find(
            named.getReferencedSymbol().getLeafReference());
        if (symbol == semanticSymbols.end())
          return;
        freezeSampleDefault(named, symbol->second);
        if (staticInitializer)
          if (auto constant = staticLiteralNets.find(symbol->second);
              constant != staticLiteralNets.end())
            sim::set<sim::metadata::StaticNetConstant>(named, constant->second);
        if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                semantic::SVSpecparamSymbolOp>(symbol->second))
          copyConstantSymbolValue(named, symbol->second);
        auto field = classFieldSymbols.find(symbol->second);
        auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if (field != classFieldSymbols.end() &&
            (!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static)) {
          sim::set<sim::metadata::ClassField>(named, field->second);
          if (Type storageType =
                  classes.covergroupFieldStorageTypes.lookup(symbol->second))
            cov::set<cov::FieldStorageType>(named, TypeAttr::get(storageType));
        }
        return;
      }
      if (auto hierarchical =
              dyn_cast<semantic::SVHierarchicalValueExpressionOp>(nested)) {
        auto symbol = semanticSymbols.find(
            hierarchical.getReferencedSymbol().getLeafReference());
        if (symbol != semanticSymbols.end()) {
          freezeSampleDefault(hierarchical, symbol->second);
          if (staticInitializer)
            if (auto constant = staticLiteralNets.find(symbol->second);
                constant != staticLiteralNets.end())
              sim::set<sim::metadata::StaticNetConstant>(hierarchical,
                                                         constant->second);
          if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                  semantic::SVSpecparamSymbolOp>(symbol->second))
            copyConstantSymbolValue(hierarchical, symbol->second);
        }
        return;
      }
      if (auto member =
              dyn_cast<semantic::SVMemberAccessExpressionOp>(nested)) {
        auto symbol = semanticSymbols.find(
            member.getReferencedSymbol().getLeafReference());
        if (symbol == semanticSymbols.end())
          return;
        if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp,
                semantic::SVSpecparamSymbolOp>(symbol->second)) {
          copyConstantSymbolValue(member, symbol->second);
          return;
        }
        auto field = classFieldSymbols.find(symbol->second);
        auto property =
            dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
        if (field != classFieldSymbols.end() &&
            (!property ||
             property.getLifetime() != semantic::SVVariableLifetime::Static)) {
          sim::set<sim::metadata::ClassField>(member, field->second);
          if (Type storageType =
                  classes.covergroupFieldStorageTypes.lookup(symbol->second))
            cov::set<cov::FieldStorageType>(member, TypeAttr::get(storageType));
        }
        return;
      }
    });
    if (unit.entryKind != sim::EntryKind::Function &&
        unit.entryKind != sim::EntryKind::Observer) {
      sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(unit.source),
                               ValueRange{});
    } else if (type.getNumResults() != 0) {
      auto placeholder = UnrealizedConversionCastOp::create(
          bodyBuilder, getSemanticLocation(unit.source), type.getResults(),
          ValueRange{});
      sim::mark<sim::metadata::Placeholder>(placeholder);
      sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(unit.source),
                               placeholder.getResults());
    } else {
      sim::SimReturnOp::create(bodyBuilder, getSemanticLocation(unit.source),
                               ValueRange{});
    }
  }
  if (!unstoredVariables.empty())
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (unstoredVariables.contains(storage.getId()))
        sim::mark<sim::metadata::UnstoredVariable>(storage);
}

} // namespace talos::simlowering
