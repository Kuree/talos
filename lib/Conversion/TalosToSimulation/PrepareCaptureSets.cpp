//===- PrepareCaptureSets.cpp - Capture sets of the code units ------------===//
//
// What the capture analysis needs before it runs (randsequence production
// graphs, sample storage for clocking input reads, VPI delay cells), the
// analysis itself, and what completes its result: procedural locals and
// expression relations, VPI specify and attribute objects, timing-check limit
// cells, SDF call tables, the delay-cell, SDF and timing-path rule captures,
// read-only event evaluators and the monitor state of computed procedural
// controls.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareExpressions.h"
#include "PrepareLocals.h"
#include "PrepareNetTopology.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"

#include <functional>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

void DesignPreparation::computeCaptureSets() {
  // A randsequence's production declarations are symbols owned by the
  // statement's automatic grammar scope. Symbols must remain in the semantic
  // symbol table, but their executable production graph must participate in
  // capture analysis and must later be cloned into an isolated simulation
  // function. Freeze that graph into non-symbol semantic nodes beneath the
  // statement. References retain the source symbols' globally unique leaf
  // names, which is the same stable identity used by the preparation symbol
  // index and by production-item references.
  SmallVector<semantic::SVRandSequenceStatementOp> randSequences;
  semanticRoot->walk([&](semantic::SVRandSequenceStatementOp statement) {
    randSequences.push_back(statement);
  });
  // A production is copied with the randsequence statements in its code blocks,
  // so those take their own productions first. Theirs are declared in a deeper
  // scope.
  llvm::stable_sort(randSequences, [](auto lhs, auto rhs) {
    auto depth = [](semantic::SVRandSequenceStatementOp statement) -> size_t {
      auto first = statement->getAttrOfType<SymbolRefAttr>("first_production");
      return first ? first.getNestedReferences().size() : 0;
    };
    return depth(lhs) > depth(rhs);
  });
  auto getSemanticSymbolReference = [&](Operation *symbol) {
    SmallVector<StringAttr> path;
    for (Operation *current = symbol; current; current = current->getParentOp())
      if (isa<SymbolOpInterface>(current))
        path.push_back(SymbolTable::getSymbolName(current));
    std::reverse(path.begin(), path.end());
    SmallVector<FlatSymbolRefAttr> nested;
    for (StringAttr name : ArrayRef(path).drop_front())
      nested.push_back(FlatSymbolRefAttr::get(name));
    return SymbolRefAttr::get(path.front(), nested);
  };
  for (semantic::SVRandSequenceStatementOp statement : randSequences) {
    auto firstReference =
        statement->getAttrOfType<SymbolRefAttr>("first_production");
    auto first = firstReference
                     ? semanticSymbols.find(firstReference.getLeafReference())
                     : semanticSymbols.end();
    auto firstProduction =
        first != semanticSymbols.end()
            ? dyn_cast<semantic::SVRandSeqProductionSymbolOp>(first->second)
            : semantic::SVRandSeqProductionSymbolOp{};
    if (!firstProduction) {
      emitError(getSemanticLocation(statement))
          << "randsequence cannot resolve its first production";
      invalid = true;
      continue;
    }

    SmallVector<semantic::SVRandSeqProductionSymbolOp> productions;
    for (Operation *child : getChildren(firstProduction->getParentOp()))
      if (auto production =
              dyn_cast<semantic::SVRandSeqProductionSymbolOp>(child))
        productions.push_back(production);
    auto expectedCount = getUnsigned64(
        statement->getAttrOfType<IntegerAttr>("production_count"));
    if (!expectedCount || *expectedCount != productions.size()) {
      emitError(getSemanticLocation(statement))
          << "randsequence production inventory does not match its frozen "
             "production_count";
      invalid = true;
      continue;
    }

    Region &statementRegion = statement.getBody();
    if (statementRegion.empty())
      statementRegion.emplaceBlock();
    OpBuilder productionBuilder(&statementRegion.front(),
                                statementRegion.front().end());
    for (semantic::SVRandSeqProductionSymbolOp production : productions) {
      SmallVector<Attribute> formalArguments;
      SmallVector<Operation *> formalDefaultOperands;
      for (Operation *child : getChildren(production)) {
        auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
        if (!formal)
          continue;
        NamedAttrList attributes(formal->getAttrs());
        attributes.set("referenced_symbol", getSemanticSymbolReference(formal));
        attributes.set("referenced_path",
                       builder.getStringAttr(getHierarchyName(formal)));
        SmallVector<Operation *> defaults = getChildren(formal);
        attributes.set("default_operand_count",
                       builder.getI64IntegerAttr(defaults.size()));
        formalArguments.push_back(
            DictionaryAttr::get(context, attributes.getAttrs()));
        llvm::append_range(formalDefaultOperands, defaults);
      }

      SmallVector<Attribute> ruleVariables;
      auto ruleBlocks = production->getAttrOfType<ArrayAttr>("rule_blocks");
      if (!ruleBlocks) {
        emitError(getSemanticLocation(production))
            << "randsequence production has no frozen rule-block inventory";
        invalid = true;
        break;
      }
      for (Attribute attribute : ruleBlocks) {
        auto reference = dyn_cast<SymbolRefAttr>(attribute);
        auto found = reference
                         ? semanticSymbols.find(reference.getLeafReference())
                         : semanticSymbols.end();
        Operation *ruleBlock =
            found != semanticSymbols.end() ? found->second : nullptr;
        if (!ruleBlock) {
          emitError(getSemanticLocation(production))
              << "randsequence production cannot resolve a rule block";
          invalid = true;
          break;
        }
        SmallVector<Attribute> variables;
        for (Operation *child : getChildren(ruleBlock)) {
          auto variable = dyn_cast<semantic::SVVariableSymbolOp>(child);
          if (!variable)
            continue;
          NamedAttrList attributes(variable->getAttrs());
          attributes.set("referenced_symbol",
                         getSemanticSymbolReference(variable));
          attributes.set("referenced_path",
                         builder.getStringAttr(getHierarchyName(variable)));
          variables.push_back(
              DictionaryAttr::get(context, attributes.getAttrs()));
        }
        ruleVariables.push_back(builder.getArrayAttr(variables));
      }
      if (invalid)
        break;

      NamedAttrList attributes(production->getAttrs());
      attributes.erase(SymbolTable::getSymbolAttrName());
      attributes.erase("name");
      attributes.erase("hierarchical_name");
      attributes.set("referenced_symbol",
                     getSemanticSymbolReference(production));
      attributes.set("referenced_path",
                     builder.getStringAttr(getHierarchyName(production)));
      attributes.set("production_name", production.getNameAttr());
      attributes.set("formal_arguments", builder.getArrayAttr(formalArguments));
      attributes.set("rule_variables", builder.getArrayAttr(ruleVariables));

      OperationState state(
          getSemanticLocation(production),
          semantic::SVFrozenRandSeqProductionOp::getOperationName());
      state.addAttributes(attributes);
      state.addRegion();
      Operation *frozen = productionBuilder.create(state);
      Block *body = new Block;
      frozen->getRegion(0).push_back(body);
      OpBuilder bodyBuilder(body, body->end());
      for (Operation *operand : formalDefaultOperands)
        bodyBuilder.clone(*operand);
      for (Operation *child : getChildren(production)) {
        if (!isa<SymbolOpInterface>(child))
          bodyBuilder.clone(*child);
      }
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2023 14.13 and 14.15: an event expression, wait condition, or
  // implicit sensitivity that reads a clocking input observes its sampled
  // value, which changes only when the clocking block publishes a new sample
  // in Observed. The raw clock and source change at other times, so give each
  // clocking input read where changes are observed one private storage that
  // its sampler writes after each update; readers that observe changes depend
  // on that storage. Function bodies count because always_comb and
  // always_latch are sensitive to what a called function reads (9.2.2.2.1).
  {
    // The interface that declares a clocking variable, or null outside one.
    auto getInterface = [](Operation *clockVar) -> SymbolRefAttr {
      auto block = dyn_cast_or_null<semantic::SVClockingBlockSymbolOp>(
          clockVar->getParentOp());
      auto body = block ? getInterfaceMemberOwner(block)
                        : semantic::SVInstanceBodySymbolOp{};
      return body ? body->getAttrOfType<SymbolRefAttr>(
                        "virtual_interface_identity")
                  : SymbolRefAttr{};
    };
    auto getSampleMember = [](Operation *clockVar) {
      return getClockingSampleMember(
          getInstanceMemberPath(clockVar->getParentOp()),
          getDebugName(clockVar));
    };
    // The clocking variables of every interface instance, by what an access
    // through a virtual interface handle names: any instance of the interface
    // may be the one it reads (25.9).
    std::optional<llvm::StringMap<SmallVector<Operation *>>> interfaceClockVars;
    auto getInterfaceClockVars =
        [&](Operation *access) -> ArrayRef<Operation *> {
      std::optional<std::string> key =
          getVirtualInterfaceClockingSampleKey(access);
      if (!key)
        return {};
      if (!interfaceClockVars) {
        interfaceClockVars.emplace();
        semanticRoot->walk([&](semantic::SVClockVarSymbolOp clockVar) {
          SymbolRefAttr identity = getInterface(clockVar);
          if (!identity)
            return;
          std::string name;
          llvm::raw_string_ostream stream(name);
          stream << identity << "\n" << getSampleMember(clockVar);
          (*interfaceClockVars)[name].push_back(clockVar);
        });
      }
      auto found = interfaceClockVars->find(*key);
      return found == interfaceClockVars->end()
                 ? ArrayRef<Operation *>{}
                 : ArrayRef<Operation *>(found->second);
    };
    auto publish = [&](Operation *clockVar, Operation *reader) {
      StringRef clockVariable = getHierarchyName(clockVar);
      std::string path = getClockingSamplePath(clockVariable);
      if (clockVariable.empty() || descriptors.contains(path))
        return;
      FailureOr<Type> type = getNormalizedSemanticType(clockVar);
      if (failed(type) || nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(reader))
            << "clocking input has no private sample storage";
        invalid = true;
        return;
      }
      uint64_t id = nextStorageId++;
      uint64_t scopeID = scopes.lookup(clockVar);
      DescriptorInfo sample{DescriptorInfo::Kind::Storage, id, scopeID, *type,
                            sim::NetResolutionKind::Wire};
      sample.rootType = *type;
      descriptors[path] = sample;
      auto declaration = sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(clockVar), id, scopeID, *type,
          sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_clocking_sample"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::ClockingSampleBlock>(
          declaration,
          builder.getStringAttr(getHierarchyName(clockVar->getParentOp())));
      if (getInterface(clockVar))
        sim::set<sim::metadata::VirtualInterfaceMember>(
            declaration, builder.getStringAttr(getSampleMember(clockVar)));
    };
    auto publishClockingInputs = [&](Operation *root) {
      root->walk([&](Operation *nested) {
        for (Operation *clockVar : getInterfaceClockVars(nested))
          publish(clockVar, nested);
        auto direction =
            nested->getAttrOfType<semantic::SVArgumentDirectionAttr>(
                clockingAccessDirectionAttrName);
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        if (!nested->hasAttr(clockingVariableAttrName) || !direction ||
            direction.getValue() == semantic::SVArgumentDirection::Out ||
            !reference)
          return;
        auto symbol = semanticSymbols.find(reference.getLeafReference());
        if (symbol == semanticSymbols.end() ||
            !isa<semantic::SVClockVarSymbolOp>(symbol->second))
          return;
        publish(symbol->second, nested);
      });
    };
    for (const PreparedUnit &unit : preparedUnits.units) {
      switch (unit.entryKind) {
      case sim::EntryKind::Observer:
      case sim::EntryKind::AlwaysComb:
      case sim::EntryKind::AlwaysLatch:
      case sim::EntryKind::Continuous:
      case sim::EntryKind::PortInput:
      case sim::EntryKind::PortOutput:
      case sim::EntryKind::Function:
        publishClockingInputs(unit.source);
        break;
      default:
        unit.source->walk([&](semantic::SVImplicitEventControlOp control) {
          publishClockingInputs(control->getParentOp());
        });
        break;
      }
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2023 38.32: under --vpi=full, each object whose delays VPI
  // may rewrite keeps its active delays in cells: 2-state i64 storage words
  // that start at its compiled delays in the initial state image and that
  // vpi_put_delays stores. The object's actor or coordinator captures the
  // cells and loads them where it would use constant delays.
  llvm::DenseMap<Operation *,
                 SmallVector<std::pair<std::string, DescriptorInfo>, 3>>
      delayCellCaptures;
  auto allocateDelayCells =
      [&](sim::SimVPIObjectAnchorOp anchor,
          Operation *reader) -> FailureOr<DenseI64ArrayAttr> {
    auto owner = sim::getVPIDelayCellOwner(anchor);
    if (!owner) {
      anchor.emitOpError("delay cells require a VPI-writable delay");
      return failure();
    }
    auto existing = sim::get<sim::metadata::VpiDelayCells>(anchor);
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPoint(anchor);
    Type i64 = builder.getI64Type();
    SmallVector<int64_t, 3> ids;
    for (auto [slot, delay] : llvm::enumerate(owner->delays)) {
      std::string path =
          (anchor.getSymName() + ".$vpi_delay_cell_" + Twine(slot)).str();
      if (existing) {
        delayCellCaptures[reader].push_back({path, descriptors.at(path)});
        continue;
      }
      if (descriptors.count(path) || nextStorageId == UINT64_MAX) {
        anchor.emitOpError("VPI delay cell has no unique storage");
        return failure();
      }
      uint64_t id = nextStorageId++;
      DescriptorInfo cell{DescriptorInfo::Kind::Storage, id,
                          anchor.getEnclosingScopeId(), i64,
                          sim::NetResolutionKind::Wire};
      cell.rootType = i64;
      descriptors[path] = cell;
      auto storage = sim::SimStorageDeclOp::create(
          builder, anchor.getLoc(), id, anchor.getEnclosingScopeId(), i64,
          sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_vpi_delay_cell"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::InitialValue>(storage,
                                            builder.getI64IntegerAttr(delay));
      ids.push_back(static_cast<int64_t>(id));
      delayCellCaptures[reader].push_back({path, cell});
    }
    if (existing)
      return existing;
    auto cells = builder.getDenseI64ArrayAttr(ids);
    sim::set<sim::metadata::VpiDelayCells>(anchor, cells);
    return cells;
  };
  // The writable gates below need the transitive foreign-code summary. The
  // delay cells they allocate are not yet descriptors here; no unit names one,
  // and none starts with the automatic-local prefix the analysis reserves.
  FailureOr<PreparedCaptures> analyzedCaptures = analyzeCodeUnitCaptures(
      design, preparedUnits, descriptors, semanticSymbols, classSources,
      optimizePartialOutputs);
  if (failed(analyzedCaptures))
    return abort();
  preparedCaptures = std::move(*analyzedCaptures);
  if (!preparedCaptures.unknownBitReferences.empty()) {
    SmallVector<StringRef> names(preparedCaptures.unknownBitReferences.begin(),
                                 preparedCaptures.unknownBitReferences.end());
    sim::set<sim::metadata::UnknownBitReferences>(
        design, builder.getStrArrayAttr(names));
  }
  if (preserveVPIMethodBindings) {
    SymbolTableCollection primitiveSymbols;
    llvm::DenseMap<uint64_t, sim::SimCodeUnitDeclOp> primitiveCodeUnits;
    if (enableVPITimingWrites)
      for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>())
        primitiveCodeUnits[unit.getId()] = unit;
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto source =
          dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit.source);
      auto delays = source ? source->getAttrOfType<DenseI64ArrayAttr>(
                                 "vpi_primitive_delay_fs")
                           : DenseI64ArrayAttr{};
      if (!delays)
        continue;
      auto name = sim::get<sim::metadata::VpiAnchor>(source);
      auto anchor =
          name ? primitiveSymbols.lookupSymbolIn<sim::SimVPIObjectAnchorOp>(
                     design, name)
               : sim::SimVPIObjectAnchorOp{};
      if (!anchor ||
          anchor.getVpiKind() != uint32_t(reflection::VPIObjectKind::Gate))
        continue;
      auto toTicks = [&](ArrayRef<int64_t> values,
                         SmallVectorImpl<int64_t> &out) {
        for (int64_t value : values) {
          if (value < 0 || uint64_t(value) % designPrecisionFs)
            return false;
          out.push_back(uint64_t(value) / designPrecisionFs);
        }
        return true;
      };
      SmallVector<int64_t, 3> ticks;
      if (delays.empty() || delays.size() > 3 ||
          !toTicks(delays.asArrayRef(), ticks)) {
        source.emitOpError("invalid effective primitive propagation delay");
        return abort();
      }
      sim::set<sim::metadata::VpiPrimitiveDelays>(
          anchor, builder.getDenseI64ArrayAttr(ticks));
      auto phase =
          source->getAttrOfType<IntegerAttr>("vpi_primitive_delay_phase");
      if (!phase || !phase.getType().isSignlessInteger(32) ||
          phase.getUInt() >= 3)
        continue;
      auto banks = source->getAttrOfType<DenseI64ArrayAttr>(
          "vpi_primitive_delay_banks_fs");
      SmallVector<int64_t, 10> corners{phase.getInt()};
      bool exactBanks =
          banks && banks.size() == 1 + 3 * delays.size() &&
          banks[0] == phase.getInt() &&
          toTicks(banks.asArrayRef().drop_front(), corners) &&
          ArrayRef(corners).slice(1 + phase.getUInt() * ticks.size(),
                                  ticks.size()) == ArrayRef(ticks);
      if (exactBanks)
        sim::set<sim::metadata::VpiPrimitiveDelayCorners>(
            anchor, builder.getDenseI64ArrayAttr(corners));

      auto subtype = source->getAttrOfType<StringAttr>("primitive_name");
      const auto *gate = subtype ? reflection::findVPIBuiltinPrimitive(
                                       std::string_view(subtype.getValue()))
                                 : nullptr;
      if (!enableVPITimingWrites || !gate || gate->value >= 25 ||
          !source->hasAttr("vpi_primitive_enable_delay_writes") ||
          mergedPathDrivers.contains(source) || frozenTimingRules.count(source))
        continue;
      // The delay cells start from the reflected delays, so the actor must
      // schedule with exactly those. The frontend gives a primitive whose
      // delays VPI may write the same delays to schedule with and to reflect
      // (no delay schedules with zero), and only path merging, excluded
      // above, composes them with other delays.
      auto ownDelays = source.getDelayFsAttr();
      if (ownDelays ? ownDelays != delays
                    : delays.asArrayRef() != ArrayRef<int64_t>{0}) {
        source.emitOpError(
            "VPI-writable primitive must schedule with its reflected delays");
        return abort();
      }
      auto actorDrivers = continuousDrivers.find(source);
      if (actorDrivers == continuousDrivers.end())
        continue;
      llvm::DenseMap<Operation *, uint64_t> covered;
      for (const DriverInfo &driver : actorDrivers->second)
        if (!driver.strengthBank || *driver.strengthBank == 0)
          covered[driver.primitiveTerminalSource] += driver.drivenWidth;
      bool complete = true;
      for (Operation *terminal : getChildren(source)) {
        if (!isa<semantic::SVAssignmentExpressionOp>(terminal))
          break;
        auto operands = getChildren(terminal);
        if (operands.empty()) {
          complete = false;
          break;
        }
        auto type = queryNormalizedSemanticType(operands.front());
        auto width =
            succeeded(type) ? sim::getPackedWidth(*type) : std::nullopt;
        if (!width || covered.lookup(terminal) != *width) {
          complete = false;
          break;
        }
      }
      if (!complete)
        continue;
      uint32_t policy = (phase.getUInt() + 1)
                        << reflection::timingCheckWritePhaseShift;
      if (exactBanks)
        policy |= reflection::timingCheckWriteAllCorners;
      sim::set<sim::metadata::VpiPrimitiveDelayWritePolicy>(
          anchor, builder.getI32IntegerAttr(policy));
      sim::set<sim::metadata::VpiPrimitiveDelayCodeUnit>(
          anchor, builder.getI64IntegerAttr(unit.id));
      auto actor = primitiveCodeUnits.lookup(unit.id);
      if (!actor) {
        source.emitOpError("primitive delay writer requires an exact actor");
        return abort();
      }
      sim::set<sim::metadata::VpiPrimitiveDelaySource>(
          actor, FlatSymbolRefAttr::get(anchor));
      // A gate without a delay specification has zero delays (IEEE
      // 1800-2023 28.16) and drives plainly, exactly as it would were VPI
      // unable to write them, so it has no cells and the state layout is the
      // one VPI cannot write. Once VPI sets its delays (38.32), the runtime
      // keeps them and moves the code holding the gate to its bytecode, which
      // schedules each output change with them (VPIDelaySiteAttr).
      // A call in a terminal that can run foreign code runs it inside the
      // gate's own evaluation, before its drive: a context import (35.5.3,
      // lrm-2023.txt:64300) or a user-defined system task's calltf (36.8.3,
      // lrm-2023.txt:65055), directly or through the subroutines it calls.
      // Only a call can (11.3.6, lrm-2023.txt:17634 forbids assignments in a
      // gate's expressions). VPI may give the gate delays there, after the
      // runtime has chosen the code that runs the evaluation, so that gate
      // reads its delays from cells at each drive, as a delayed gate does.
      // Any other call can reach VPI only through a value change callback
      // (38.36.1, lrm-2023.txt:74040) on design state it writes: the runtime
      // moves the gate's code to bytecode when such a callback is registered
      // (VPIGateExposureAnalysis).
      if (source.getDelayFs() ||
          preparedCaptures.mayRunForeignCode.contains(source)) {
        auto cells = allocateDelayCells(anchor, unit.source);
        if (failed(cells))
          return abort();
        primitiveDelayCells[unit.id] = *cells;
        // The same inertial site handles initial zero delays and any later
        // change, reading the delays from the cells.
        if (!source.getDelayFs())
          source->setAttr("delay_fs", builder.getDenseI64ArrayAttr({0}));
        continue;
      }
      undelayedWritableGates[unit.id] = FlatSymbolRefAttr::get(anchor);
      // Each output driver of such a gate is a site its bytecode stores
      // name (sim::buildVPIGateSiteTable), and the polarity banks of a
      // conditional gate's output share one inertial component (28.6, 28.16
      // pick the delay from the output's logical transition).
      SmallVector<int64_t> siteDrivers;
      int64_t component = -1;
      for (const DriverInfo &driver : actorDrivers->second) {
        if (driver.descriptor.kind != DescriptorInfo::Kind::Driver) {
          source.emitOpError("VPI-writable gate output is not a net driver");
          return abort();
        }
        if (!driver.strengthBank || *driver.strengthBank == 0)
          ++component;
        siteDrivers.push_back(static_cast<int64_t>(driver.descriptor.id));
        siteDrivers.push_back(component);
      }
      sim::set<sim::metadata::VpiDelaySiteDrivers>(
          anchor, builder.getDenseI64ArrayAttr(siteDrivers));
    }
  }

  if (preserveVPIMethodBindings &&
      failed(materializeProceduralLocals(
          design, preparedUnits, preparedCaptures, descriptors, builder)))
    return abort();
  if (failed(materializeProceduralExpressionRelations(
          design, preparedUnits, descriptors, assertions, assertionMetadata,
          builder, scopedDeclarations.enumConstants,
          preserveVPIMethodBindings)))
    return abort();
  if (preserveVPIMethodBindings &&
      (failed(materializeVPISpecify(
           design, semanticRoot, descriptors, builder, primitiveAuthoredDelays,
           designPrecisionFs, negativeChecksEnabled, enableVPITimingWrites,
           solvedNegativeCorners)) ||
       failed(materializeVPIAttributes(design, semanticRoot, preparedUnits,
                                       descriptors, builder))))
    return abort();
  // IEEE 1800-2023 38.32: a timing check whose limits VPI may rewrite reads
  // its active limits from cells as well; its coordinator finds them by the
  // check's anchor. The cells start at the anchor's limits, which, like
  // the coordinator's frozen ticks, are the check's limit arguments in
  // design-precision ticks (a writable check is never negative-adjusted).
  if (enableVPITimingWrites) {
    SymbolTableCollection checkSymbols;
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto name = isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source)
                      ? sim::get<sim::metadata::VpiAnchor>(unit.source)
                      : FlatSymbolRefAttr{};
      auto anchor =
          name ? checkSymbols.lookupSymbolIn<sim::SimVPIObjectAnchorOp>(design,
                                                                        name)
               : sim::SimVPIObjectAnchorOp{};
      auto owner = anchor ? sim::getVPIDelayCellOwner(anchor) : std::nullopt;
      if (!owner || owner->kind != TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK)
        continue;
      auto cells = allocateDelayCells(anchor, unit.source);
      if (failed(cells))
        return abort();
      timingCheckDelayCells[anchor.getSymNameAttr()] = *cells;
    }
  }
  for (auto call : runtimeSDFCalls) {
    NamedAttrList table(call.getSdfRuntimeAttr());
    table.set("precision", builder.getI64IntegerAttr(designPrecisionFs));
    table.set("paths", builder.getArrayAttr(sdfCallTargets.lookup(call)));
    call.setSdfRuntimeAttr(table.getDictionary(context));
  }
  for (auto &[reader, cells] : sdfDelayCaptures)
    llvm::append_range(unitCaptures[reader], cells);
  // Only the image initializes a cell and only VPI writes it, so a cell read
  // orders no unit after another.
  for (auto &[reader, cells] : delayCellCaptures)
    llvm::append_range(unitCaptures[reader], cells);
  auto &mayPublishSchedulerState = preparedCaptures.mayPublishSchedulerState;

  // A clocking-event primary and iff are evaluated synchronously at the
  // publication that affects their dependency set (IEEE 1800-2023 9.4.2.3).
  // The v1 runtime commits all affected primary histories before it invokes a
  // sampler, but it intentionally does not snapshot arbitrary state across a
  // reentrant publication from within one of these event evaluators. Admit
  // direct calls when the capture analysis proves their entire call tree
  // read-only; diagnose calls that can publish scheduler-visible state. This
  // restriction can be lifted in place once event evaluation itself becomes
  // a resumable transaction.
  llvm::DenseMap<Operation *, bool> eventCallMayPublishCache;
  llvm::DenseSet<Operation *> activeEventCalls;
  std::function<bool(Operation *)> eventCallMayPublish =
      [&](Operation *source) -> bool {
    if (!source)
      return true;
    if (auto found = eventCallMayPublishCache.find(source);
        found != eventCallMayPublishCache.end())
      return found->second;
    if (!activeEventCalls.insert(source).second)
      return true;
    bool mayPublish = mayPublishSchedulerState.contains(source);
    // A clocking index runs during registration (14.15), outside the
    // evaluator that runs synchronously at publication.
    auto *root = getObserverReads(source).root;
    root->walk<WalkOrder::PreOrder>([&](Operation *nested) {
      if (mayPublish)
        return WalkResult::interrupt();
      auto call = dyn_cast<semantic::SVCallExpressionOp>(nested);
      if (!call)
        return WalkResult::advance();
      if (call.getIsSystemCall()) {
        // Fixed-size $bits and constant-folded array queries inspect only the
        // elaborated type without evaluating their operands (IEEE 1800-2023
        // 19.3, 20.6.2, 20.7). Real conversion functions only reinterpret or
        // convert their input; nested calls are still visited so an effectful
        // actual is rejected.
        if (isConstantSizeQueryCall(call))
          return WalkResult::skip();
        // Functions that only compute from their arguments change nothing
        // either. An array that changes its size can be replaced, and the
        // registration would still watch the old one.
        StringRef name = call.getCalleeName();
        bool readsContainer =
            llvm::any_of(getChildren(call), [](Operation *argument) {
              FailureOr<Type> type = getNormalizedSemanticType(argument);
              return failed(type) || sim::containsSequentialContainer(*type);
            });
        if (!call.getIsBuiltinMethod() && !readsContainer &&
            (isRealRandomSystemFunction(name) ||
             analysis::SourcePurityAnalysis::isPureSystemFunction(name)))
          return WalkResult::advance();
        mayPublish = true;
        return WalkResult::interrupt();
      }
      Operation *target = resolveDirectCallee(call);
      auto subroutine =
          dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(target);
      if (!subroutine || getOwningClass(subroutine) ||
          subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task ||
          (subroutine.getIsDpiImport().value_or(false) &&
           !subroutine.getIsPure().value_or(false)) ||
          eventCallMayPublish(target)) {
        mayPublish = true;
        return WalkResult::interrupt();
      }
      return WalkResult::advance();
    });
    activeEventCalls.erase(source);
    eventCallMayPublishCache[source] = mayPublish;
    return mayPublish;
  };
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    if (covergroup.getCoverageEventKind() !=
        semantic::SVCoverageEventKind::Clocking)
      return;
    for (Operation *child : getChildren(covergroup)) {
      SmallVector<Operation *> controls;
      if (isa<semantic::SVSignalEventControlOp>(child))
        controls.push_back(child);
      else if (isa<semantic::SVEventListControlOp>(child))
        llvm::append_range(controls, getChildren(child));
      else
        continue;
      for (Operation *control : controls)
        for (Operation *expression : getChildren(control))
          if (eventCallMayPublish(expression)) {
            emitError(getSemanticLocation(expression))
                << "this covergroup event uses a function or method that is "
                   "not supported there";
            invalid = true;
          }
      break;
    }
  });
  if (invalid)
    return abort();

  semanticRoot->walk([&](Operation *nested) {
    auto nodeID = nested->getAttrOfType<IntegerAttr>("node_id");
    if (nodeID && sim::has<sim::metadata::Observer>(nested))
      timingConditions.try_emplace(nodeID.getValue().getZExtValue(), nested);
  });

  for (PreparedUnit &unit : units) {
    auto rules =
        unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules");
    if (!rules)
      continue;
    llvm::StringSet<> existingCaptures;
    for (const auto &capture : unitCaptures[unit.source])
      existingCaptures.insert(capture.first);
    for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
      sim::TimingPathEdgeAttr edge = rule.getEdge();
      for (auto input : rule.getInputs().getAsRange<StringAttr>()) {
        // The driver of a simple path reads the source, but it can name the
        // net differently, as through a port of a module inside.
        if (!edge && existingCaptures.contains(input.getValue()))
          continue;
        auto found = descriptors.find(input.getValue());
        if (found == descriptors.end()) {
          emitError(getSemanticLocation(unit.source))
              << "timing path source no longer resolves";
          invalid = true;
          continue;
        }
        if (existingCaptures.insert(input.getValue()).second)
          unitCaptures[unit.source].push_back(
              {input.getValue().str(), found->second});
        unitReadCaptures[unit.source].insert(input.getValue());
      }
      if (edge)
        for (StringAttr state : {edge.getPending(), edge.getEpoch()}) {
          auto found = descriptors.find(state.getValue());
          if (found == descriptors.end()) {
            emitError(getSemanticLocation(unit.source))
                << "edge-sensitive timing path qualification state no longer "
                   "resolves";
            invalid = true;
            continue;
          }
          if (existingCaptures.insert(state.getValue()).second)
            unitCaptures[unit.source].push_back(
                {state.getValue().str(), found->second});
          unitWrittenCaptures[unit.source].insert(state.getValue());
        }
      for (auto snapshot : rule.getSnapshots().getAsRange<StringAttr>()) {
        auto found = descriptors.find(snapshot.getValue());
        if (found == descriptors.end()) {
          emitError(getSemanticLocation(unit.source))
              << "timing path snapshot no longer resolves";
          invalid = true;
          continue;
        }
        if (existingCaptures.insert(snapshot.getValue()).second)
          unitCaptures[unit.source].push_back(
              {snapshot.getValue().str(), found->second});
      }
      sim::TimingPathConditionAttr pathCondition = rule.getCondition();
      std::optional<uint64_t> conditionNode =
          pathCondition ? pathCondition.getNode() : std::nullopt;
      if (!conditionNode)
        continue;
      auto condition = timingConditions.find(*conditionNode);
      if (condition == timingConditions.end()) {
        emitError(getSemanticLocation(unit.source))
            << "timing path condition evaluator no longer resolves";
        invalid = true;
        continue;
      }
      condition->second->setAttr("talos.timing_path_condition_truth",
                                 builder.getUnitAttr());
      if (!observerLocalCaptures[condition->second].empty() ||
          !observerValueCaptures[condition->second].empty()) {
        emitError(getSemanticLocation(condition->second))
            << "specify path condition can't use an automatic variable";
        invalid = true;
        continue;
      }
      for (const auto &capture : unitCaptures[condition->second])
        if (existingCaptures.insert(capture.first).second)
          unitCaptures[unit.source].push_back(capture);
    }
  }

  for (const PreparedProceduralTimingPath &rule :
       preparedProceduralTimingPaths) {
    if (!rule.conditionNode)
      continue;
    auto condition = timingConditions.find(*rule.conditionNode);
    if (condition == timingConditions.end()) {
      emitError(getSemanticLocation(rule.declaration))
          << "timing path condition evaluator no longer resolves";
      invalid = true;
      continue;
    }
    condition->second->setAttr("talos.timing_path_condition_truth",
                               builder.getUnitAttr());
    if (!observerLocalCaptures[condition->second].empty() ||
        !observerValueCaptures[condition->second].empty()) {
      emitError(getSemanticLocation(condition->second))
          << "specify path condition can't use an automatic variable";
      invalid = true;
      continue;
    }
  }

  // Computed procedural controls monitor the declared Clause 30 source in
  // their already-outlined event-primary observer. Add monitor state as
  // captures only; snapshot/pending/condition captures are deliberately not
  // observer dependencies, so their writes cannot recursively activate the
  // observer or make condition-only changes look like source events.
  for (PreparedUnit &unit : units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    auto rules =
        unit.source->getAttrOfType<ArrayAttr>(timingPathMonitorRulesAttrName);
    if (!rules)
      continue;
    llvm::StringSet<> existingCaptures;
    for (const auto &capture : unitCaptures[unit.source])
      existingCaptures.insert(capture.first);
    auto addCapture = [&](StringAttr path, bool dependency) {
      auto found = path ? descriptors.find(path.getValue()) : descriptors.end();
      if (!path || found == descriptors.end()) {
        invalid = true;
        return;
      }
      if (existingCaptures.insert(path.getValue()).second)
        unitCaptures[unit.source].push_back(
            {path.getValue().str(), found->second});
      if (dependency)
        unitReadCaptures[unit.source].insert(path.getValue());
      else
        unitWrittenCaptures[unit.source].insert(path.getValue());
    };
    for (auto rule : rules.getAsRange<sim::TimingPathMonitorAttr>()) {
      for (auto [input, snapshot] :
           llvm::zip(rule.getInputs().getAsRange<StringAttr>(),
                     rule.getSnapshots().getAsRange<StringAttr>())) {
        addCapture(input, true);
        addCapture(snapshot, false);
      }
      addCapture(rule.getEdge().getPending(), false);
      addCapture(rule.getEdge().getEpoch(), false);
      sim::TimingPathConditionAttr pathCondition = rule.getCondition();
      std::optional<uint64_t> conditionNode =
          pathCondition ? pathCondition.getNode() : std::nullopt;
      if (!conditionNode)
        continue;
      auto condition = timingConditions.find(*conditionNode);
      if (condition == timingConditions.end()) {
        emitError(getSemanticLocation(unit.source))
            << "derived procedural path condition no longer resolves";
        invalid = true;
        continue;
      }
      condition->second->setAttr("talos.timing_path_condition_truth",
                                 builder.getUnitAttr());
      if (!observerLocalCaptures[condition->second].empty() ||
          !observerValueCaptures[condition->second].empty()) {
        emitError(getSemanticLocation(condition->second))
            << "specify path condition can't use an automatic variable";
        invalid = true;
        continue;
      }
      for (const auto &capture : unitCaptures[condition->second])
        if (existingCaptures.insert(capture.first).second)
          unitCaptures[unit.source].push_back(capture);
    }
  }

  for (const PreparedProceduralTimingPath &rule :
       preparedProceduralTimingPaths) {
    if (!rule.conditionNode)
      continue;
    auto condition = timingConditions.find(*rule.conditionNode);
    if (condition == timingConditions.end()) {
      emitError(getSemanticLocation(rule.declaration))
          << "timing path condition evaluator no longer resolves";
      invalid = true;
      continue;
    }
    condition->second->setAttr("talos.timing_path_condition_truth",
                               builder.getUnitAttr());
    if (!observerLocalCaptures[condition->second].empty() ||
        !observerValueCaptures[condition->second].empty()) {
      emitError(getSemanticLocation(condition->second))
          << "specify path condition can't use an automatic variable";
      invalid = true;
      continue;
    }
  }
  if (invalid)
    return abort();
}

} // namespace talos::simlowering
