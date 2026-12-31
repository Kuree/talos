//===- DesignDatabaseSerializationRecords.cpp - Reflection records --------===//
//
// Collecting the design's declaration operations into the scope, object,
// static object and statement records, finalizing the object table, and
// indexing the records and definitions; and the record facts other phases
// query: net inventory owners, static lookup names and automatic traversal
// edges.
//
//===----------------------------------------------------------------------===//

#include "DesignDatabaseSerializer.h"

#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/Runtime.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <algorithm>
#include <cstddef>
#include <functional>
#include <iterator>
#include <string>
#include <tuple>

using namespace mlir;

namespace talos::bytecode {

using namespace talos::reflection;

LogicalResult DesignDatabaseSerializer::collectDeclarations() {
  for (Operation &operation : design.getBody().front()) {
    if (auto expression = dyn_cast<sim::SimVPIExpressionDeclOp>(operation)) {
      if (includeStatements)
        expressionsBySymbol[expression.getSymName()] = expression;
    } else if (auto definition =
                   dyn_cast<sim::SimVPIDefinitionDeclOp>(operation)) {
      if (includeStatements) {
        definitionDeclarations.push_back(definition);
        definitionsBySymbol[definition.getSymName()] = definition;
      }
    } else if (auto binding =
                   dyn_cast<sim::SimVPIDefinitionBindingOp>(operation)) {
      if (includeStatements)
        primitiveDefinitionBindings.push_back(binding);
    } else if (auto member =
                   dyn_cast<sim::SimVPIDefinitionMemberDeclOp>(operation)) {
      if (includeStatements) {
        definitionMemberDeclarations.push_back(member);
        definitionMembersBySymbol[member.getSymName()] = member;
      }
    } else if (auto specialization =
                   dyn_cast<sim::SimVPIDefinitionSpecializationDeclOp>(
                       operation)) {
      if (includeStatements) {
        definitionSpecializationDeclarations.push_back(specialization);
        definitionSpecializationsBySymbol[specialization.getSymName()] =
            specialization;
      }
    } else if (auto binding =
                   dyn_cast<sim::SimVPIDefinitionMemberSpecializationOp>(
                       operation)) {
      if (includeStatements)
        definitionMemberSpecializations.push_back(binding);
    } else if (auto binding =
                   dyn_cast<sim::SimVPIDefinitionMemberInstanceBindingOp>(
                       operation)) {
      if (includeStatements)
        definitionMemberInstanceBindings.push_back(binding);
    } else if (auto relation =
                   dyn_cast<sim::SimVPIDefinitionMemberInstanceRelationOp>(
                       operation)) {
      if (includeStatements)
        definitionMemberInstanceRelationDeclarations.push_back(relation);
    } else if (auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(operation)) {
      if (includeStatements) {
        anchors.push_back(anchor);
        anchorsBySymbol[anchor.getSymName()] = anchor;
        anchorsByInventoryId[anchor.getInventoryId()] = anchor;
      }
    } else if (auto nettype = dyn_cast<sim::SimVPINettypeDeclOp>(operation)) {
      if (includeStatements) {
        nettypes.push_back(nettype);
        nettypesBySymbol[nettype.getSymName()] = nettype;
      }
    } else if (isa<sim::SimVPILexicalClassTypespecDeclOp,
                   sim::SimVPIClassExtendsDeclOp,
                   sim::SimVPIClassParameterAssignDeclOp>(operation)) {
      if (includeStatements) {
        sourceInheritance.push_back(&operation);
        sourceInheritanceBySymbol
            [cast<StringAttr>(operation.getAttr("sym_name")).getValue()] =
                &operation;
      }
    } else if (auto alias =
                   dyn_cast<sim::SimVPIUnresolvedTypeAliasDeclOp>(operation)) {
      if (includeStatements) {
        unresolvedAliases.push_back(alias);
        unresolvedAliasesBySymbol[alias.getSymName()] = alias;
      }
    } else if (auto typespec = dyn_cast<sim::SimVPITypespecDeclOp>(operation)) {
      if (includeStatements) {
        typespecs.push_back(typespec);
        typespecsBySymbol[typespec.getSymName()] = typespec;
        if (typespec.getOrigin() == sim::VPITypespecOrigin::AnonymousEnum) {
          auto identity = typespec.getSourceTypeIdentity();
          if (!identity) {
            typespec.emitOpError(
                "anonymous enum typespec has no source type identity");
            return failure();
          }
          if (!anonymousTypespecsByIdentity.try_emplace(*identity, typespec)
                   .second) {
            typespec.emitOpError(
                "duplicate anonymous enum source type identity");
            return failure();
          }
        }
      }
    } else if (auto member =
                   dyn_cast<sim::SimVPIClassMemberDeclOp>(operation)) {
      if (includeStatements) {
        classMembers.push_back(member);
        classMembersBySymbol[member.getSymName()] = member;
        if (member.getStaticStorage())
          classStaticStorage.insert(*member.getStaticStorage());
        if (member.getFieldAttr())
          classMemberFields[member] =
              classMemberSymbols
                  .lookupNearestSymbolFrom<sim::SimClassFieldDeclOp>(
                      member, member.getFieldAttr());
      }
    } else if (auto enumConstant =
                   dyn_cast<sim::SimVPIEnumConstDeclOp>(operation)) {
      if (includeStatements) {
        enumConstants.push_back(enumConstant);
        enumConstantsById[enumConstant.getId()] = enumConstant;
      }
    } else if (auto identity =
                   dyn_cast<sim::SimVPINetIdentityDeclOp>(operation)) {
      netIdentitySources[identity.getId()] = {identity.getHierarchicalName(),
                                              identity.getScopeId(),
                                              identity.getType()};
      netIdentityBacking[identity.getId()] = identity.getBackingNetId();
    } else if (auto relation = dyn_cast<sim::SimVPIRelationDeclOp>(operation)) {
      if (relation.getSource().getKind() == sim::VPIObjectRefKind::Port &&
          relation.getTarget().getKind() ==
              sim::VPIObjectRefKind::NetIdentity &&
          relation.getSelector() ==
              static_cast<uint32_t>(VPIRelationKind::LowConnRel) &&
          relation.getMode() == sim::VPIRelationMode::Handle)
        declaredPortNets[relation.getSource().getId().getInt()] =
            relation.getTarget().getId().getInt();
    } else if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation)) {
      if (auto name = storage.getHierarchicalName())
        storageSources[storage.getId()] =
            PortSource{*name, storage.getScopeId(), storage.getType()};
      else if (includeStatements)
        storageSources[storage.getId()] =
            PortSource{{}, storage.getScopeId(), storage.getType()};
    } else if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      ++netCount;
      if (auto name = net.getHierarchicalName())
        netSources[net.getId()] =
            PortSource{*name, net.getScopeId(), net.getType()};
      else if (includeStatements)
        netSources[net.getId()] =
            PortSource{{}, net.getScopeId(), net.getType()};
    }
  }
  for (sim::SimPortDeclOp port :
       design.getBody().front().getOps<sim::SimPortDeclOp>()) {
    auto declared = declaredPortNets.find(port.getId());
    if (declared != declaredPortNets.end()) {
      auto source = netIdentitySources.find(declared->second);
      if (!port.getSourceIsNet() || port.getSourceLow() != 0 ||
          source == netIdentitySources.end() ||
          netIdentityBacking.lookup(declared->second) != port.getSourceId() ||
          source->second.scope != port.getScopeId() ||
          source->second.type != port.getType()) {
        port.emitOpError("declared low connection disagrees with net backing");
        return failure();
      }
      if (includeStatements)
        wholePortConnections.try_emplace(
            port.getId(), PortConnection{port.getSourceId(), true});
      if (source->second.name == port.getHierarchicalName())
        directNetIdentityPorts.try_emplace(declared->second, port);
      continue;
    }
    const auto &sources = port.getSourceIsNet() ? netSources : storageSources;
    auto source = sources.find(port.getSourceId());
    if (port.getSourceLow() != 0 || source == sources.end() ||
        source->second.scope != port.getScopeId() ||
        source->second.type != port.getType())
      continue;
    if (includeStatements) {
      (port.getSourceIsNet() ? wholeNetPortSources : wholeStoragePortSources)
          .insert(port.getSourceId());
      wholePortConnections.try_emplace(
          port.getId(),
          PortConnection{port.getSourceId(), port.getSourceIsNet()});
    }
    if (source->second.name != port.getHierarchicalName() ||
        source->second.name.empty())
      continue;
    auto &directPorts =
        port.getSourceIsNet() ? directNetPorts : directStoragePorts;
    directPorts.try_emplace(port.getSourceId(), port);
  }
  return success();
}

LogicalResult DesignDatabaseSerializer::collectRecords() {
  // Static records come from four ID spaces; a static ID keeps the space in
  // its low bits so that records of different spaces never share one.
  enum StaticInventorySpace : uint64_t {
    // sim::vpiSourceInventoryID.
    SourceInventorySpace,
    TypespecSpace,
    EnumConstantSpace,
    NettypeSpace,
    StaticInventorySpaceCount,
  };
  constexpr uint64_t maxStaticInventoryID =
      (UINT64_MAX - (StaticInventorySpaceCount - 1)) /
      StaticInventorySpaceCount;
  auto staticInventoryID =
      [&](Operation *operation, uint64_t id,
          StaticInventorySpace space) -> std::optional<uint64_t> {
    if (id > maxStaticInventoryID) {
      operation->emitError("VPI static inventory ID cannot be encoded");
      return std::nullopt;
    }
    return id * StaticInventorySpaceCount + space;
  };
  auto sourceInventoryID = [&](Operation *operation) {
    return staticInventoryID(operation, *sim::vpiSourceInventoryID(operation),
                             SourceInventorySpace);
  };

  // IEEE 1800-2023 21.7: a net or variable whose continuous copy was
  // forwarded into its readers is never written again; at the end of each
  // time slot its value is bits of its source (sim::metadata::WaveformSource,
  // possibly through further forwarded copies), so its record names those
  // canonical bits.
  DenseMap<uint64_t, Operation *> forwardedStorage, forwardedNets;
  for (Operation &operation : design.getBody().front()) {
    if (!sim::has<sim::metadata::WaveformSource>(&operation))
      continue;
    if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation))
      forwardedStorage[storage.getId()] = &operation;
    else if (auto net = dyn_cast<sim::SimNetDeclOp>(operation))
      forwardedNets[net.getId()] = &operation;
  }
  // Each forwarded copy names the source it read when it was forwarded, so
  // the chain is acyclic and as long as the forwarding rounds that built it.
  // A chain that does not end at a laid-out root is a compiler bug: report
  // it rather than dump a stale or wrong range.
  bool invalidWaveformSource = false;
  auto stateOffsetOf = [&](bool isNet, uint64_t id) -> uint64_t {
    uint64_t offset = 0;
    Operation *forwarded = nullptr;
    for (unsigned depth = 0;; ++depth) {
      Operation *declaration =
          (isNet ? forwardedNets : forwardedStorage).lookup(id);
      if (!declaration)
        break;
      DenseI64ArrayAttr source =
          sim::get<sim::metadata::WaveformSource>(declaration);
      if (source.size() != 3 || source[1] < 0 || source[2] < 0 ||
          depth == forwardedNets.size() + forwardedStorage.size()) {
        declaration->emitOpError("has a malformed or cyclic waveform source");
        invalidWaveformSource = true;
        return 0;
      }
      forwarded = declaration;
      isNet = source[0] != 0;
      id = static_cast<uint64_t>(source[1]);
      offset += static_cast<uint64_t>(source[2]);
    }
    const llvm::DenseMap<uint64_t, uint64_t> &offsets =
        isNet ? netOffsets : storageOffsets;
    auto found = offsets.find(id);
    if (found == offsets.end()) {
      if (forwarded) {
        forwarded->emitOpError("waveform source has no state layout");
        invalidWaveformSource = true;
      }
      return 0;
    }
    return found->second + offset;
  };

  // IEEE 1800-2023 38.32: a VPI-writable object's delay cells hold its
  // delays, not a variable of the design, so neither VPI (37.17) nor a
  // waveform dump (21.7.1.2) names, reads or writes them.
  llvm::DenseSet<uint64_t> delayCells = sim::collectVPIDelayCellStorages(design);
  // IEEE 1800-2023 21.7.2.1 (lrm-2023.txt:45337, 45465-45467): a waveform
  // dump declares each named event of a dumped scope as a VCD event and marks
  // each time step that triggers it. Without VPI, a waveform database still
  // lists every bound named event of a scope, with its event binding.
  if (!includeStatements) {
    llvm::StringSet<> bound;
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPIEventBindingOp>())
      bound.insert(binding.getEventAttr().getValue());
    for (auto anchor :
         design.getBody().front().getOps<sim::SimVPIObjectAnchorOp>())
      if (anchor.getVpiKind() ==
              static_cast<uint32_t>(VPIObjectKind::NamedEvent) &&
          !anchor.getBackingAttr() && bound.contains(anchor.getSymName()))
        waveformEvents[anchor.getSymName()] = anchor;
  }
  for (Operation &operation : design.getBody().front()) {
    if (auto scope = dyn_cast<sim::SimScopeDeclOp>(operation))
      scopes.push_back(scope);
    else if (auto statement = dyn_cast<sim::SimStatementDeclOp>(operation)) {
      if (includeStatements)
        statements.push_back({statement, sourceFor(statement)});
    } else if (auto declaration =
                   dyn_cast<sim::SimVPIForeachDeclOp>(operation)) {
      if (includeStatements)
        foreachDeclarations.push_back(declaration);
    } else if (auto local = dyn_cast<sim::SimVPILocalDeclOp>(operation)) {
      if (includeStatements) {
        localDeclarations.push_back(local);
        localsBySymbol.try_emplace(local.getSymName(), local);
      }
    } else if (auto binding =
                   dyn_cast<sim::SimVPIStaticLocalBindingOp>(operation)) {
      if (includeStatements)
        staticLocalBindings[binding.getStorageId()] = binding;
    } else if (auto call = dyn_cast<sim::SimVPICallDeclOp>(operation)) {
      if (includeStatements)
        callDeclarations.push_back(call);
    } else if (auto dispatch =
                   dyn_cast<sim::SimVPIClassCallDispatchOp>(operation)) {
      if (includeStatements)
        classCallDispatchDeclarations.push_back(dispatch);
    } else if (auto dispatch =
                   dyn_cast<sim::SimVPIInterfaceCallDispatchOp>(operation)) {
      if (includeStatements)
        interfaceCallDeclarations.push_back(dispatch);
    } else if (auto site = dyn_cast<sim::SimStatementSiteDeclOp>(operation)) {
      if (includeStatements)
        statementSites.push_back({site});
    } else if (auto relation =
                   dyn_cast<sim::SimVPIStatementRelationDeclOp>(operation)) {
      if (includeStatements)
        relationDeclarations.push_back(relation);
    } else if (auto relation = dyn_cast<sim::SimVPIRelationDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      generalRelationDeclarations.push_back(relation);
      auto source = relation.getSource();
      if (relation.getSelector() == instanceSelector &&
          relation.getMode() == sim::VPIRelationMode::Handle &&
          source.getKind() == sim::VPIObjectRefKind::Statement)
        explicitStatementInstances.insert(
            source.getId().getValue().getZExtValue());
    } else if (auto identity =
                   dyn_cast<sim::SimVPINetIdentityDeclOp>(operation)) {
      // A net identity names a net of its own scope that port collapsing
      // backed with another scope's net, such as an output port connected
      // straight to the parent. A waveform dump lists it too: $dumpvars dumps
      // every variable of a scope (21.7.1.2, lrm-2023.txt:45099-45100) and
      // $dumpports every port (21.7.3.1, lrm-2023.txt:45758-45759). Without
      // VPI only designs with a waveform database pay for these records.
      if (identity.getId() > UINT64_MAX - netCount) {
        identity.emitOpError("stable VPI net identity ID cannot be encoded");
        return failure();
      }
      uint64_t stableID = netCount + identity.getId();
      uint32_t caps = profile & kDatabaseProfileWrite ? 3u : 1u;
      if (auto port = directNetIdentityPorts.lookup(identity.getId()))
        caps = addPortMetadata(port, caps);
      objects.push_back(
          {TALOS_RT_DESIGN_RECORD_NET,
           sim::vpiKindForNet(identity.getVpiTypeAttr()), caps, stableID,
           identity.getScopeId(), identity.getHierarchicalName().str(),
           identity.getType(),
           stateOffsetOf(true, identity.getBackingNetId()),
           sourceFor(identity), true, identity});
    } else if (auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(operation)) {
      if (!includeStatements && !waveformEvents.contains(anchor.getSymName()))
        continue;
      sim::VPIObjectBackingAttr backing = anchor.getBackingAttr();
      if (backing && backing.getKind() != sim::VPIObjectBackingKind::Class)
        continue;
      auto id = sourceInventoryID(anchor);
      if (!id)
        return failure();
      const bool localDirection =
          hasVPILocalDeclarationDirection(anchor.getVpiKind());
      const bool assertionLocal = sim::isVPIAssertionLocal(anchor);
      std::string name = anchor.getHierarchicalName().str();
      if (anchor.getVpiKind() ==
              static_cast<uint32_t>(VPIObjectKind::Package) &&
          !StringRef(name).ends_with("::"))
        name.append("::");
      const auto *indexed = findVPIIndexedAccess(anchor.getVpiKind());
      bool hasSemanticShape =
          anchor.getVpiKind() ==
              static_cast<uint32_t>(VPIObjectKind::NamedEvent) ||
          anchor.getIndexRangesAttr() || anchor.getSparseIndicesAttr() ||
          anchor.getMemberIndicesAttr() || anchor.getPrimitiveInputCountAttr();
      bool semanticIdentity = anchor.getVpiKind() ==
                              static_cast<uint32_t>(VPIObjectKind::ClassDefn);
      bool specializedOwner =
          anchor.getParentAttr() &&
          typespecsBySymbol.contains(anchor.getParentAttr().getValue());
      bool sourceExpression =
          anchor.getVpiKind() ==
              static_cast<uint32_t>(VPIObjectKind::Constant) ||
          anchor.getVpiKind() ==
              static_cast<uint32_t>(VPIObjectKind::Operation);
      bool primitiveTerminal =
          anchor.getVpiKind() == static_cast<uint32_t>(VPIObjectKind::PrimTerm);
      // A standalone RefObj has reference identity and no value of its own.
      bool reference = anchor.getVpiKind() == uint32_t(VPIObjectKind::RefObj);
      bool attribute =
          anchor.getVpiKind() == uint32_t(VPIObjectKind::Attribute);
      bool indexName = !name.empty() && !specializedOwner && !sourceExpression;
      bool compact =
          assertionLocal ||
          (!sourceExpression &&
           hasVPIObjectRepresentation(anchor.getVpiKind(),
                                      VPIObjectRepresentation::StaticImage) &&
           (primitiveTerminal || reference ||
            !findVPIValuePolicy(anchor.getVpiKind()) ||
            anchor.getImmutableValueAttr() ||
            sim::get<sim::metadata::VpiUdpRow>(anchor)) &&
           !indexed && !hasSemanticShape && !semanticIdentity &&
           !specializedOwner);
      uint16_t staticFlags =
          anchor.getHasExplicitParameterRangeAttr()
              ? static_cast<uint16_t>(
                    TALOS_RT_DESIGN_CAP_PARAMETER_EXPLICIT_RANGE)
              : 0;
      if (anchor.getUnresolvedTypeParameterAttr())
        staticFlags |= TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_PARAMETER;
      if (anchor.getUnavailableDefaultAttr())
        staticFlags |= TALOS_RT_DESIGN_CAP_UNAVAILABLE_PARAMETER_DEFAULT;
      if (anchor.getUnresolvedValueParameterAttr())
        staticFlags |= TALOS_RT_DESIGN_CAP_UNRESOLVED_VALUE_PARAMETER;
      if (assertionLocal) {
        name = anchor.getDebugName().str();
        staticFlags |= TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL;
      }
      if (attribute) {
        name = anchor.getDebugName().str();
        if (auto properties = anchor->getAttrOfType<sim::VPIPropertySetAttr>(
                "vpi_properties"))
          for (Attribute entry : properties.getProperties()) {
            auto property = cast<sim::VPIPropertyAttr>(entry);
            if (property.getSelector().getInt() == 55 &&
                cast<BoolAttr>(property.getValue()).getValue())
              staticFlags |= attributeOnDefinition;
          }
      }
      if (compact &&
          vpiObjectSetContains(VPIObjectSetID::ConcurrentAssertionObjects,
                               anchor.getVpiKind()))
        if (auto properties = anchor->getAttrOfType<sim::VPIPropertySetAttr>(
                "vpi_properties"))
          for (Attribute attribute : properties.getProperties()) {
            auto property = cast<sim::VPIPropertyAttr>(attribute);
            auto bits = concurrentAssertionPropertyBits(
                property.getSelector().getInt());
            if (bits.known) {
              staticFlags |= bits.known;
              if (cast<BoolAttr>(property.getValue()).getValue())
                staticFlags |= bits.value;
            }
          }
      if (auto direction = sim::get<sim::metadata::VpiIODirection>(anchor))
        staticFlags |= static_cast<uint16_t>(direction.getValue());
      if (compact && anchor.getVpiKind() == uint32_t(VPIObjectKind::IODecl))
        name = anchor.getDebugName().str();
      if (compact && localDirection) {
        // Formal and clocking IO names are local to their declarations.
        name = anchor.getDebugName().str();
        if (auto properties = anchor->getAttrOfType<sim::VPIPropertySetAttr>(
                "vpi_properties"))
          for (Attribute attribute : properties.getProperties()) {
            auto property = cast<sim::VPIPropertyAttr>(attribute);
            if (property.getSelector().getInt() == 20)
              staticFlags |= encodeAssertionFormalDirection(
                  cast<IntegerAttr>(property.getValue()).getInt());
          }
      }
      if (compact && isVPIClockingObject(anchor.getVpiKind()))
        if (auto properties = anchor->getAttrOfType<sim::VPIPropertySetAttr>(
                "vpi_properties"))
          for (Attribute attribute : properties.getProperties()) {
            auto property = cast<sim::VPIPropertyAttr>(attribute);
            uint32_t selector = property.getSelector().getInt();
            if (isVPIClockingEdgeProperty(selector))
              staticFlags |= encodeClockingEdge(
                  selector, cast<IntegerAttr>(property.getValue()).getInt());
          }
      bool modulePath = anchor.getVpiKind() == uint32_t(VPIObjectKind::ModPath);
      bool pathTerm = anchor.getVpiKind() == uint32_t(VPIObjectKind::PathTerm);
      if (modulePath || pathTerm)
        for (auto property :
             anchor->getAttrOfType<sim::VPIPropertySetAttr>("vpi_properties")
                 .getProperties()
                 .getAsRange<sim::VPIPropertyAttr>()) {
          uint32_t selector = property.getSelector().getInt();
          uint32_t value =
              selector == 71 ? cast<BoolAttr>(property.getValue()).getValue()
                             : cast<IntegerAttr>(property.getValue()).getInt();
          staticFlags |= modulePath ? encodeModulePathProperty(selector, value)
                                    : encodePathTermProperty(selector, value);
        }
      bool timingCheck = anchor.getVpiKind() == uint32_t(VPIObjectKind::Tchk);
      bool checkTerm = anchor.getVpiKind() == uint32_t(VPIObjectKind::TchkTerm);
      if (timingCheck || checkTerm) {
        auto property =
            anchor->getAttrOfType<sim::VPIPropertySetAttr>("vpi_properties")
                .getProperties()
                .getAsRange<sim::VPIPropertyAttr>();
        staticFlags =
            cast<IntegerAttr>((*property.begin()).getValue()).getInt();
        if (sim::has<sim::metadata::VpiTimingCheckHasNotifier>(anchor))
          staticFlags |= timingCheckHasNotifier;
        if (anchor->hasAttr("vpi_timing_check_arguments_unavailable"))
          staticFlags |= timingCheckArgumentsUnavailable;
      }
      if (compact)
        staticObjects.push_back({*id, anchor.getEnclosingScopeId(),
                                 std::move(name), anchor.getVpiKind(),
                                 staticFlags, sourceFor(anchor), anchor});
      else
        objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                           anchor.getVpiKind(), staticFlags, *id,
                           anchor.getEnclosingScopeId(), std::move(name),
                           Type{}, 0, sourceFor(anchor), indexName, anchor});
    } else if (auto member =
                   dyn_cast<sim::SimVPIClassMemberDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      auto field = classMemberFields.lookup(member);
      auto id = sourceInventoryID(member);
      if (!id || (member.getFieldAttr() && !field))
        return failure();
      bool specialized = typespecsBySymbol.contains(member.getOwner());
      bool indexName =
          !field || (field.getIsStatic() ? specialized : !specialized);
      uint32_t flags = field ? 0 : TALOS_RT_DESIGN_CAP_SOURCE_CLASS_PROPERTY;
      objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                         sim::vpiKindForClassMember(member.getVpiType()), flags,
                         *id, member.getScopeId(),
                         member.getHierarchicalName().str(),
                         field ? field.getType() : Type{}, 0, sourceFor(member),
                         indexName, member});
    } else if (auto nettype = dyn_cast<sim::SimVPINettypeDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      auto id = staticInventoryID(nettype, nettype.getId(), NettypeSpace);
      if (!id)
        return failure();
      objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                         static_cast<uint16_t>(VPIObjectKind::NettypeDecl), 0,
                         *id, nettype.getScopeId(),
                         nettype.getHierarchicalName().str(), Type{}, 0,
                         sourceFor(nettype), true, nettype});
    } else if (isa<sim::SimVPILexicalClassTypespecDeclOp,
                   sim::SimVPIClassExtendsDeclOp,
                   sim::SimVPIClassParameterAssignDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      auto type = dyn_cast<sim::SimVPILexicalClassTypespecDeclOp>(operation);
      auto clause = dyn_cast<sim::SimVPIClassExtendsDeclOp>(operation);
      auto assignment =
          dyn_cast<sim::SimVPIClassParameterAssignDeclOp>(operation);
      auto id = type ? staticInventoryID(type, type.getId(), TypespecSpace)
                     : sourceInventoryID(&operation);
      if (!id)
        return failure();
      uint32_t kind =
          static_cast<uint32_t>(type     ? VPIObjectKind::ClassTypespec
                                : clause ? VPIObjectKind::Extends
                                         : VPIObjectKind::ParamAssign);
      uint32_t caps =
          type     ? TALOS_RT_DESIGN_CAP_LEXICAL_CLASS_TYPESPEC
          : clause ? 0
                   : TALOS_RT_DESIGN_CAP_DEFAULT_CLASS_PARAMETER_ASSIGNMENT;
      if (assignment &&
          (assignment.getRhsAttr() || assignment.getUnavailableRhsAttr()))
        caps = TALOS_RT_DESIGN_CAP_EXPLICIT_CLASS_PARAMETER_ASSIGNMENT;
      if (assignment && assignment.getUnavailableRhsAttr())
        caps |= TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETER_RHS;
      if (type && type.getUnavailableParametersAttr())
        caps |= TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_PARAMETERS;
      if (clause && clause.getUnavailableBaseAttr())
        caps |= TALOS_RT_DESIGN_CAP_UNAVAILABLE_CLASS_BASE;
      if (clause && clause.getUnavailableArgumentsAttr())
        caps |= TALOS_RT_DESIGN_CAP_UNAVAILABLE_CONSTRUCTOR_ARGUMENTS;
      objects.push_back(
          {TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, kind, caps, *id,
           static_cast<uint64_t>(
               cast<IntegerAttr>(operation.getAttr("scope_id")).getInt()),
           type ? type.getDebugName().str() : std::string{}, Type{}, 0,
           sourceFor(&operation), false, &operation});
    } else if (auto alias =
                   dyn_cast<sim::SimVPIUnresolvedTypeAliasDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      auto id = staticInventoryID(alias, alias.getId(), TypespecSpace);
      if (!id)
        return failure();
      objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                         static_cast<uint16_t>(VPIObjectKind::TypeParameter),
                         TALOS_RT_DESIGN_CAP_UNRESOLVED_TYPE_ALIAS |
                             TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC,
                         *id, alias.getScopeId(),
                         alias.getHierarchicalName().str(), Type{}, 0,
                         sourceFor(alias), true, alias});
    } else if (auto typespec = dyn_cast<sim::SimVPITypespecDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      auto id = staticInventoryID(typespec, typespec.getId(), TypespecSpace);
      if (!id)
        return failure();
      auto vpiKind = sim::vpiKindForTypespec(typespec.getTargetType());
      if (!vpiKind) {
        typespec.emitOpError(
            "source type has no concrete IEEE VPI typespec object");
        return failure();
      }
      uint32_t caps =
          typespec.getOrigin() == sim::VPITypespecOrigin::Typedef
              ? static_cast<uint32_t>(TALOS_RT_DESIGN_CAP_NAMED_TYPESPEC)
              : 0;
      objects.push_back(
          {TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, *vpiKind, caps, *id,
           typespec.getScopeId(), typespec.getHierarchicalName().str(), Type{},
           0, sourceFor(typespec),
           typespec.getOrigin() == sim::VPITypespecOrigin::Typedef &&
               !typespec.getStatementScopeIdAttr(),
           typespec});
    } else if (auto enumConstant =
                   dyn_cast<sim::SimVPIEnumConstDeclOp>(operation)) {
      if (!includeStatements)
        continue;
      auto owner =
          typespecsBySymbol.find(enumConstant.getEnumTypespecAttr().getValue());
      if (owner == typespecsBySymbol.end()) {
        enumConstant.emitOpError(
            "owning VPI enum typespec was not preserved for serialization");
        return failure();
      }
      auto id = staticInventoryID(enumConstant, enumConstant.getId(),
                                  EnumConstantSpace);
      if (!id)
        return failure();
      std::string name =
          (owner->second.getHierarchicalName() + "::" + enumConstant.getName())
              .str();
      objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                         static_cast<uint16_t>(VPIObjectKind::EnumConst), 0,
                         *id, owner->second.getScopeId(), std::move(name),
                         Type{}, 0, sourceFor(enumConstant),
                         !owner->second.getStatementScopeIdAttr(),
                         enumConstant});
    } else if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation)) {
      if (sim::has<sim::metadata::InternalState>(storage) ||
          delayCells.contains(storage.getId()))
        continue;
      if (!isReflectableType(storage.getType()) &&
          !classStaticStorage.contains(storage.getId())) {
        if (includeStatements && hasFixedReflectionMetadata(storage)) {
          storage.emitOpError(
              "fixed VPI metadata would be dropped with an unsupported "
              "physical type");
          return failure();
        }
        continue;
      }
      if (FlatSymbolRefAttr reference =
              sim::get<sim::metadata::VpiIdentityDelegated>(storage);
          reference && !classStaticStorage.contains(storage.getId())) {
        auto owner = anchorsBySymbol.find(reference.getValue());
        if (includeStatements &&
            (owner == anchorsBySymbol.end() ||
             owner->second.getVpiKind() !=
                 static_cast<uint32_t>(VPIObjectKind::NamedEventArray) ||
             owner->second.getEnclosingScopeId() != storage.getScopeId() ||
             !storage.getHierarchicalName() ||
             owner->second.getHierarchicalName() !=
                 *storage.getHierarchicalName())) {
          storage.emitOpError(
              "delegated VPI identity does not match a named-event-array "
              "anchor");
          return failure();
        }
        if (includeStatements && hasFixedReflectionMetadata(storage) &&
            (!reference || owner == anchorsBySymbol.end() ||
             !sameFixedReflectionMetadata(storage, owner->second))) {
          storage.emitOpError(
              "delegated VPI metadata must exactly match its object anchor");
          return failure();
        }
        if (includeStatements && hasFixedReflectionMetadata(storage))
          explicitlyHandledFixedMetadata.insert(storage);
        // Without VPI the array is still a variable a waveform dump selects.
        if (includeStatements) {
          eventArrayStorage[storage] = owner->second;
          eventArraySemantics[owner->second] = storage.getVpiTypeAttr();
        }
      }
      uint32_t caps = profile & kDatabaseProfileWrite ? 3u : 1u;
      if (sim::SimPortDeclOp port = directStoragePorts.lookup(storage.getId()))
        caps = addPortMetadata(port, caps);
      objects.push_back({2, sim::vpiKindForStorage(storage.getVpiTypeAttr()),
                         caps, storage.getId(), storage.getScopeId(),
                         storage.getHierarchicalName()
                             .value_or(storage.getDebugName().value_or(
                                 fallbackName("storage", storage.getId())))
                             .str(),
                         storage.getType(),
                         stateOffsetOf(false, storage.getId()),
                         sourceFor(storage), true, storage});
    } else if (auto net = dyn_cast<sim::SimNetDeclOp>(operation)) {
      if (!isReflectableType(net.getType())) {
        if (includeStatements && hasFixedReflectionMetadata(net)) {
          net.emitOpError(
              "fixed VPI metadata would be dropped with an unsupported "
              "physical type");
          return failure();
        }
        continue;
      }
      uint32_t caps = profile & kDatabaseProfileWrite ? 3u : 1u;
      if (sim::SimPortDeclOp port = directNetPorts.lookup(net.getId()))
        caps = addPortMetadata(port, caps);
      objects.push_back({3, sim::vpiKindForNet(net.getVpiTypeAttr()), caps,
                         net.getId(), net.getScopeId(),
                         net.getHierarchicalName()
                             .value_or(net.getDebugName().value_or(
                                 fallbackName("net", net.getId())))
                             .str(),
                         net.getType(), stateOffsetOf(true, net.getId()),
                         sourceFor(net), true, net});
    } else if (auto driver = dyn_cast<sim::SimDriverDeclOp>(operation)) {
      if (!isReflectableType(driver.getType()))
        continue;
      objects.push_back({4, 0, profile & kDatabaseProfileWrite ? 3u : 1u,
                         driver.getId(), driver.getScopeId(),
                         (driver.getHierarchicalName().value_or(
                              driver.getDebugName().value_or(
                                  fallbackName("driver", driver.getId()))) +
                          ".$driver." + Twine(driver.getId()))
                             .str(),
                         driver.getType(), driverOffsets.lookup(driver.getId()),
                         sourceFor(driver), true, driver});
    } else if (auto port = dyn_cast<sim::SimPortDeclOp>(operation)) {
      if (!isReflectableType(port.getType())) {
        if (includeStatements && hasFixedReflectionMetadata(port)) {
          port.emitOpError(
              "fixed VPI metadata would be dropped with an unsupported "
              "physical type");
          return failure();
        }
        continue;
      }
      sim::SimPortDeclOp direct =
          (port.getSourceIsNet() ? directNetPorts : directStoragePorts)
              .lookup(port.getSourceId());
      if (auto declared = declaredPortNets.find(port.getId());
          declared != declaredPortNets.end())
        direct = directNetIdentityPorts.lookup(declared->second);
      if (direct == port && !includeStatements)
        continue;
      uint32_t caps = TALOS_RT_DESIGN_CAP_READ;
      caps = addPortMetadata(port, caps);
      bool wholeSource = wholePortConnections.count(port.getId()) != 0;
      if (wholeSource)
        caps |= TALOS_RT_DESIGN_CAP_PORT_WHOLE_SOURCE;
      uint64_t sourceOffset =
          stateOffsetOf(port.getSourceIsNet(), port.getSourceId());
      objects.push_back({TALOS_RT_DESIGN_RECORD_PORT,
                         static_cast<uint16_t>(VPIObjectKind::Port), caps,
                         port.getId(), port.getScopeId(),
                         port.getHierarchicalName().str(), port.getType(),
                         sourceOffset + port.getSourceLow(), sourceFor(port),
                         direct != port, port});
    } else if (auto codeUnit = dyn_cast<sim::SimCodeUnitDeclOp>(operation)) {
      bool internal = !sim::isVPIVisibleCodeUnit(codeUnit);
      objects.push_back(
          {(codeUnit.getCodeUnitKind() == sim::EntryKind::Function ||
            codeUnit.getCodeUnitKind() == sim::EntryKind::Observer)
               ? 7u
               : 5u,
           sim::vpiKindForCodeUnit(codeUnit),
           internal ? static_cast<uint32_t>(TALOS_RT_DESIGN_CAP_INTERNAL) : 0,
           codeUnit.getId(), codeUnit.getScopeId(),
           codeUnit.getHierarchicalName().str(), Type{}, 0, sourceFor(codeUnit),
           !internal, codeUnit});
    }
  }
  if (invalidWaveformSource)
    return failure();
  if (scopes.empty())
    return failure();
  return success();
}

sim::SimVPIObjectAnchorOp DesignDatabaseSerializer::netInventoryOwner(
    sim::SimVPIRelationDeclOp relation) {
  auto source = relation.getSource();
  auto target = relation.getTarget();
  if (relation.getMode() != sim::VPIRelationMode::Iterate ||
      source.getKind() != sim::VPIObjectRefKind::Symbol ||
      (target.getKind() != sim::VPIObjectRefKind::Net &&
       target.getKind() != sim::VPIObjectRefKind::NetIdentity) ||
      (relation.getSelector() != uint32_t(VPIObjectKind::Net) &&
       relation.getSelector() != uint32_t(VPIObjectKind::NetArray)))
    return sim::SimVPIObjectAnchorOp{};
  return anchorsBySymbol.lookup(source.getSymbol().getValue());
}

// Preserve ambiguous hierarchy names in the full object table, where
// relation-only objects retain a display name independently of the index.
// Local declaration names and reference expressions do not participate
// in lookup. A reference's displayed name can also name a variable.
bool DesignDatabaseSerializer::hasStaticLookupName(
    const StaticObjectRecord &object) {
  return !object.name.empty() && !isVPICompilationUnitName(object.name) &&
         object.vpiKind != uint32_t(VPIObjectKind::Attribute) &&
         object.vpiKind != uint32_t(VPIObjectKind::IODecl) &&
         object.vpiKind != uint32_t(VPIObjectKind::RefObj) &&
         !hasVPILocalDeclarationDirection(object.vpiKind) &&
         !(object.flags & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL);
}

LogicalResult DesignDatabaseSerializer::finalizeObjectTable() {
  // A nested call is an expression occurrence, not an invented statement.
  // Keep it unindexed and distinct even when spelling and location coincide.
  llvm::sort(callDeclarations, [](auto left, auto right) {
    return left.getId() < right.getId();
  });
  uint64_t nextCallObjectID = 0;
  for (const Record &object : objects)
    if (object.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
      nextCallObjectID = std::max(nextCallObjectID, object.id);
  for (const StaticObjectRecord &object : staticObjects)
    nextCallObjectID = std::max(nextCallObjectID, object.id);
  llvm::sort(localDeclarations, [](auto left, auto right) {
    return left.getId() < right.getId();
  });
  for (sim::SimVPILocalDeclOp local : localDeclarations) {
    if (nextCallObjectID == UINT64_MAX) {
      local.emitOpError("local declaration object identity cannot be encoded");
      return failure();
    }
    objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                       sim::vpiKindForClassMember(local.getVpiType()),
                       TALOS_RT_DESIGN_CAP_FRAME_LOCAL, ++nextCallObjectID,
                       local.getScopeId(), local.getHierarchicalName().str(),
                       local.getValueType(), 0, sourceFor(local), false,
                       local});
  }
  for (auto dispatch : classCallDispatchDeclarations)
    classDispatchCalls.insert(dispatch.getCall());
  for (auto dispatch : interfaceCallDeclarations)
    interfaceDispatchCalls.insert(dispatch.getCall());
  for (sim::SimVPICallDeclOp call : callDeclarations) {
    if (call.getStatementId())
      continue;
    if (nextCallObjectID == UINT64_MAX) {
      call.emitOpError("call occurrence object identity cannot be encoded");
      return failure();
    }
    objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT,
                       static_cast<uint32_t>(call.getVpiKind()), 0,
                       ++nextCallObjectID, call.getScopeId(),
                       call.getName().str(), Type{}, 0, sourceFor(call), false,
                       call});
  }
  llvm::sort(foreachDeclarations, [](auto left, auto right) {
    return left.getStatementId() < right.getStatementId();
  });
  for (auto declaration : foreachDeclarations) {
    auto statement = llvm::find_if(statements, [&](StatementRecord record) {
      return record.declaration.getId() == declaration.getStatementId();
    });
    if (statement == statements.end()) {
      declaration.emitOpError("foreach statement was not serialized");
      return failure();
    }
    for (auto [ordinal, index] :
         llvm::enumerate(declaration.getLoopVariables())) {
      if (!isa<UnitAttr>(index))
        continue;
      if (nextCallObjectID == UINT64_MAX) {
        declaration.emitOpError("foreach skip identity cannot be encoded");
        return failure();
      }
      uint64_t id = ++nextCallObjectID;
      foreachNullIDs[{declaration, ordinal}] = id;
      staticObjects.push_back({id, statement->declaration.getScopeId(), "",
                               static_cast<uint32_t>(VPIObjectKind::Operation),
                               0, sourceFor(declaration), declaration});
    }
  }
  // Direct lookup of a static property denotes its class declaration view.
  // Its backing storage is implementation identity, not a second VPI object.
  for (Record &object : objects)
    if (auto storage =
            dyn_cast_if_present<sim::SimStorageDeclOp>(object.identity);
        storage && (classStaticStorage.contains(storage.getId()) ||
                    eventArrayStorage.contains(storage))) {
      object.indexName = false;
      object.caps |= TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR;
    }
  for (Record &object : objects)
    if (auto storage =
            dyn_cast_if_present<sim::SimStorageDeclOp>(object.identity);
        storage && staticLocalBindings.contains(storage.getId()))
      object.caps |= TALOS_RT_DESIGN_CAP_LEXICAL_ANCHOR;
  // The state of these variables never gets their values.
  for (Record &object : objects)
    if (auto storage =
            dyn_cast_if_present<sim::SimStorageDeclOp>(object.identity);
        storage && sim::has<sim::metadata::UnstoredVariable>(storage)) {
      object.caps &= ~(TALOS_RT_DESIGN_CAP_READ | TALOS_RT_DESIGN_CAP_WRITE);
      object.caps |= TALOS_RT_DESIGN_CAP_UNSTORED_VARIABLE;
    }
  // Storage or net objects that a reachable DPI export writes without
  // publishing value-change callbacks refuse cbValueChange individually so
  // unrelated watches remain available (35.7, 38.36.1).
  if (!exportWrittenStorage.empty() || !exportWrittenNets.empty())
    for (Record &object : objects) {
      if ((object.caps & TALOS_RT_DESIGN_CAP_READ) == 0)
        continue;
      if (auto storage =
              dyn_cast_if_present<sim::SimStorageDeclOp>(object.identity);
          storage && exportWrittenStorage.contains(storage.getId()))
        object.caps |= TALOS_RT_DESIGN_CAP_EXPORT_WRITTEN;
      else if (auto net =
                   dyn_cast_if_present<sim::SimNetDeclOp>(object.identity);
               net && exportWrittenNets.contains(net.getId()))
        object.caps |= TALOS_RT_DESIGN_CAP_EXPORT_WRITTEN;
    }
  // Records take the authored spelling of their compiler paths. A record
  // whose path has private components can share its display name with another
  // declaration; the name index (writeStringsIndexAndHeader) keeps that name
  // for the other one.
  sim::DisplayPathResolver displayPaths(design);
  llvm::SmallString<128> displayStorage;
  for (Record &object : objects) {
    StringRef display = displayPaths.resolve(object.name, displayStorage);
    if (display != object.name) {
      object.privatePath = true;
      object.name = display.str();
    }
  }
  for (StaticObjectRecord &object : staticObjects) {
    StringRef display = displayPaths.resolve(object.name, displayStorage);
    if (display != object.name)
      object.name = display.str();
  }
  // IEEE 1800-2023 37.10 details 5 and 6. Authored unit members can have
  // identical display names. Use exact lexical ownership to qualify their
  // names, and leave them out of the lookup index. The physical root also
  // stores named packages, which form their own namespace.
  auto firstUnit = llvm::find_if(anchors, [](sim::SimVPIObjectAnchorOp anchor) {
    return anchor.getIsCompilationUnitAttr();
  });
  if (firstUnit != anchors.end()) {
    uint64_t unitScope = firstUnit->getEnclosingScopeId();
    DenseMap<Operation *, bool> unitDeclarations;
    DenseSet<uint64_t> unitStorage, unitCodeUnits, unitNets, unitNetIdentities;
    for (auto relation : generalRelationDeclarations) {
      auto owner = netInventoryOwner(relation);
      if (!owner || !owner.getIsCompilationUnitAttr())
        continue;
      auto target = relation.getTarget();
      auto &ids = target.getKind() == sim::VPIObjectRefKind::Net
                      ? unitNets
                      : unitNetIdentities;
      ids.insert(target.getId().getUInt());
    }
    std::function<bool(Operation *)> belongsToUnit = [&](Operation *op) {
      auto [entry, inserted] = unitDeclarations.try_emplace(op, false);
      if (!inserted)
        return entry->second;
      FlatSymbolRefAttr owner;
      if (auto anchor = dyn_cast<sim::SimVPIObjectAnchorOp>(op)) {
        if (anchor.getIsCompilationUnitAttr())
          return entry->second = true;
        if (vpiObjectSetContains(VPIObjectSetID::InstanceObjects,
                                 anchor.getVpiKind()))
          return false;
        owner = anchor.getParentAttr();
      } else if (auto constant = dyn_cast<sim::SimVPIEnumConstDeclOp>(op)) {
        owner = constant.getEnumTypespecAttr();
      } else {
        owner = op->getAttrOfType<FlatSymbolRefAttr>("owner");
      }
      if (!owner)
        return false;
      Operation *parent = anchorsBySymbol.lookup(owner.getValue());
      if (!parent)
        parent = typespecsBySymbol.lookup(owner.getValue());
      if (!parent)
        return false;
      // Resolving the parent can grow the cache.
      bool inUnit = belongsToUnit(parent);
      unitDeclarations[op] = inUnit;
      return inUnit;
    };
    for (auto anchor : anchors) {
      auto backing = anchor.getBackingAttr();
      if (!backing || !backing.getId() ||
          anchor.getEnclosingScopeId() != unitScope || !belongsToUnit(anchor))
        continue;
      if (backing.getKind() == sim::VPIObjectBackingKind::Storage)
        unitStorage.insert(backing.getId().getInt());
      else if (backing.getKind() == sim::VPIObjectBackingKind::CodeUnit)
        unitCodeUnits.insert(backing.getId().getInt());
      else if (backing.getKind() == sim::VPIObjectBackingKind::Net)
        unitNets.insert(backing.getId().getInt());
    }
    // A DPI import can have a separate source declaration and executable
    // code unit. Their names must agree even when only the declaration
    // has a lexical parent (IEEE 1800-2023 35.5.3, 37.10).
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPICodeUnitScopeBindingOp>())
      if (auto source = anchorsBySymbol.lookup(binding.getSource());
          source && source.getEnclosingScopeId() == unitScope &&
          belongsToUnit(source))
        unitCodeUnits.insert(binding.getCodeUnitId());
    auto qualify = [](std::string &name) {
      if (StringRef(name).starts_with("$unit."))
        name.replace(0, compilationUnitName.size() + 1, compilationUnitPrefix);
      else if (!name.empty() && !isVPICompilationUnitName(name))
        name.insert(0, compilationUnitPrefix);
    };
    for (Record &object : objects) {
      if (!object.identity || object.scope != unitScope ||
          isa<sim::SimVPILexicalClassTypespecDeclOp>(object.identity))
        continue;
      bool hasUnitBacking = false;
      if (auto storage = dyn_cast<sim::SimStorageDeclOp>(object.identity)) {
        hasUnitBacking = unitStorage.contains(storage.getId());
        if (!hasUnitBacking)
          if (auto binding = staticLocalBindings.lookup(storage.getId());
              binding && unitCodeUnits.contains(binding.getCodeUnitId()))
            hasUnitBacking = true;
      } else if (auto codeUnit =
                     dyn_cast<sim::SimCodeUnitDeclOp>(object.identity))
        hasUnitBacking = unitCodeUnits.contains(codeUnit.getId());
      else if (auto local = dyn_cast<sim::SimVPILocalDeclOp>(object.identity))
        hasUnitBacking = unitCodeUnits.contains(local.getCodeUnitId());
      else if (auto net = dyn_cast<sim::SimNetDeclOp>(object.identity))
        hasUnitBacking = unitNets.contains(net.getId());
      else if (auto net =
                   dyn_cast<sim::SimVPINetIdentityDeclOp>(object.identity))
        hasUnitBacking = unitNetIdentities.contains(net.getId());
      if (!hasUnitBacking && !belongsToUnit(object.identity))
        continue;
      qualify(object.name);
      object.indexName = false;
    }
    for (StaticObjectRecord &object : staticObjects)
      if (object.scope == unitScope && belongsToUnit(object.identity) &&
          object.vpiKind != uint32_t(VPIObjectKind::Attribute) &&
          !hasVPILocalDeclarationDirection(object.vpiKind) &&
          !(object.flags & TALOS_RT_DESIGN_CAP_ASSERTION_LOCAL))
        qualify(object.name);
  }
  llvm::StringMap<uint32_t> staticNameCounts;
  for (const Record &object : objects)
    if (object.kind == TALOS_RT_DESIGN_RECORD_STATIC_OBJECT)
      ++staticNameCounts[object.name];
  for (const StaticObjectRecord &object : staticObjects)
    if (hasStaticLookupName(object))
      ++staticNameCounts[object.name];
  SmallVector<StaticObjectRecord> uniqueStaticObjects;
  uniqueStaticObjects.reserve(staticObjects.size());
  for (StaticObjectRecord &object : staticObjects) {
    if (!hasStaticLookupName(object) ||
        staticNameCounts.lookup(object.name) == 1) {
      uniqueStaticObjects.push_back(std::move(object));
      continue;
    }
    uint32_t flags = object.flags;
    if (isVPIClockingObject(object.vpiKind))
      flags &= ~clockingEdgeMask; // Full records use ordinary fixed properties.
    objects.push_back({TALOS_RT_DESIGN_RECORD_STATIC_OBJECT, object.vpiKind,
                       flags, object.id, object.scope, std::move(object.name),
                       Type{}, 0, std::move(object.source), true,
                       object.identity});
  }
  staticObjects = std::move(uniqueStaticObjects);
  llvm::sort(scopes, [](auto left, auto right) {
    return left.getId() < right.getId();
  });
  llvm::sort(objects, [](const Record &left, const Record &right) {
    return std::tie(left.scope, left.name, left.kind, left.id) <
           std::tie(right.scope, right.name, right.kind, right.id);
  });
  llvm::sort(staticObjects, [](const StaticObjectRecord &left,
                               const StaticObjectRecord &right) {
    return left.id < right.id;
  });
  for (size_t index = 1; index < staticObjects.size(); ++index)
    if (staticObjects[index - 1].id == staticObjects[index].id) {
      staticObjects[index].identity->emitError(
          "duplicate compact VPI static object ID");
      return failure();
    }
  llvm::StringMap<uint32_t> firstStaticName;
  for (auto [index, object] : llvm::enumerate(objects)) {
    if (object.kind != TALOS_RT_DESIGN_RECORD_STATIC_OBJECT ||
        !object.indexName)
      continue;
    auto [entry, inserted] =
        firstStaticName.try_emplace(object.name, static_cast<uint32_t>(index));
    if (inserted)
      continue;
    objects[entry->second].indexName = false;
    object.indexName = false;
  }
  llvm::sort(statements, [](StatementRecord left, StatementRecord right) {
    return left.declaration.getId() < right.declaration.getId();
  });
  llvm::sort(statementSites,
             [](StatementSiteRecord left, StatementSiteRecord right) {
               return left.declaration.getId() < right.declaration.getId();
             });
  if (scopes.size() > UINT32_MAX || objects.size() > UINT32_MAX ||
      staticObjects.size() > UINT32_MAX || statements.size() > UINT32_MAX ||
      statementSites.size() > UINT32_MAX) {
    design.emitOpError("reflection table exceeds 32-bit compact indices");
    return failure();
  }
  DenseSet<uint64_t> scopeIDs;
  for (auto scope : scopes) {
    if (!scopeIDs.insert(scope.getId()).second) {
      scope.emitOpError("duplicate scope ID in reflection database");
      return failure();
    }
    if (!scope.getParent()) {
      if (rootScope) {
        scope.emitOpError(
            "reflection database requires exactly one root scope");
        return failure();
      }
      rootScope = scope;
    }
  }
  if (!rootScope) {
    design.emitOpError("reflection database requires a root scope");
    return failure();
  }
  for (auto scope : scopes)
    if (scope.getParent() && !scopeIDs.contains(*scope.getParent())) {
      scope.emitOpError("reflection parent scope does not exist");
      return failure();
    }
  for (const Record &object : objects)
    if (!scopeIDs.contains(object.scope)) {
      design.emitOpError("reflection object references an unknown scope");
      return failure();
    }
  for (const StaticObjectRecord &object : staticObjects)
    if (!scopeIDs.contains(object.scope)) {
      object.identity->emitError(
          "compact VPI object references an unknown scope");
      return failure();
    }
  return success();
}

std::pair<const VPITraversalDescriptor *, const VPITraversalDescriptor *>
DesignDatabaseSerializer::automaticEdges(uint32_t sourceKind) {
  auto first = std::lower_bound(
      std::begin(vpiTraversals), std::end(vpiTraversals), sourceKind,
      [](const VPITraversalDescriptor &edge, uint32_t kind) {
        return edge.sourceType < kind;
      });
  auto last = first;
  while (last != std::end(vpiTraversals) && last->sourceType == sourceKind)
    ++last;
  return std::make_pair(first, last);
}

LogicalResult DesignDatabaseSerializer::indexRecordsAndDefinitions() {
  for (auto [index, scope] : llvm::enumerate(scopes))
    scopeIndices[scope.getId()] = static_cast<uint32_t>(index);
  for (auto [index, object] : llvm::enumerate(objects))
    if (object.identity)
      objectIndices[object.identity] = static_cast<uint32_t>(index);

  if (includeStatements) {
    DenseSet<Operation *> referencedDefinitions;
    for (sim::SimScopeDeclOp scope : scopes) {
      FlatSymbolRefAttr reference = scope.getVpiDefinitionAttr();
      if (!reference)
        continue;
      auto found = definitionsBySymbol.find(reference.getValue());
      if (found == definitionsBySymbol.end()) {
        scope.emitOpError(
            "references a VPI definition that was not serialized");
        return failure();
      }
      referencedDefinitions.insert(found->second);
    }
    for (auto binding : primitiveDefinitionBindings) {
      auto found = definitionsBySymbol.find(binding.getDefinition());
      if (found == definitionsBySymbol.end()) {
        binding.emitOpError(
            "references a VPI definition that was not serialized");
        return failure();
      }
      referencedDefinitions.insert(found->second);
    }
    llvm::sort(definitionDeclarations, [](auto left, auto right) {
      return left.getSymName() < right.getSymName();
    });
    for (sim::SimVPIDefinitionDeclOp definition : definitionDeclarations) {
      if (!referencedDefinitions.contains(definition))
        continue;
      if (definitions.size() == UINT32_MAX) {
        definition.emitOpError("VPI definition table exceeds 32-bit indices");
        return failure();
      }
      Source source = sourceForLocation(definition.getDefinitionLocAttr());
      if (definition.getDefinitionName().contains('\0')) {
        definition.emitOpError(
            "source definition name contains an embedded NUL");
        return failure();
      }
      if (StringRef(source.file).contains('\0')) {
        definition.emitOpError(
            "source definition filename contains an embedded NUL");
        return failure();
      }
      if (source.file.empty() && source.lineColumn != 0) {
        definition.emitOpError(
            "source definition location requires a filename");
        return failure();
      }
      if ((source.lineColumn >> 32) > INT32_MAX) {
        definition.emitOpError(
            "definition line exceeds the VPI 32-bit integer range");
        return failure();
      }
      definitionIndices[definition] = static_cast<uint32_t>(definitions.size());
      definitions.push_back({definition, std::move(source), 0, 0, 0, 0});
    }

    llvm::sort(definitionMemberDeclarations, [&](auto left, auto right) {
      auto leftDefinition =
          definitionsBySymbol.find(left.getDefinitionAttr().getValue());
      auto rightDefinition =
          definitionsBySymbol.find(right.getDefinitionAttr().getValue());
      uint32_t leftIndex =
          leftDefinition == definitionsBySymbol.end()
              ? UINT32_MAX
              : definitionIndices.lookup(leftDefinition->second);
      uint32_t rightIndex =
          rightDefinition == definitionsBySymbol.end()
              ? UINT32_MAX
              : definitionIndices.lookup(rightDefinition->second);
      return std::make_tuple(leftIndex, left.getOrdinal()) <
             std::make_tuple(rightIndex, right.getOrdinal());
    });
    for (sim::SimVPIDefinitionMemberDeclOp member :
         definitionMemberDeclarations) {
      auto definition =
          definitionsBySymbol.find(member.getDefinitionAttr().getValue());
      if (definition == definitionsBySymbol.end() ||
          !definitionIndices.count(definition->second) ||
          definitionMembers.size() == UINT32_MAX) {
        member.emitOpError("VPI definition member cannot be encoded");
        return failure();
      }
      uint32_t definitionIndex = definitionIndices.lookup(definition->second);
      DefinitionRecord &owner = definitions[definitionIndex];
      if (owner.memberCount == 0)
        owner.firstMember = static_cast<uint32_t>(definitionMembers.size());
      if (member.getOrdinal() != owner.memberCount) {
        member.emitOpError(
            "VPI definition member ordinals must be dense and unique");
        return failure();
      }
      Source source = sourceFor(member);
      if (member.getMemberName().contains('\0') ||
          StringRef(source.file).contains('\0') ||
          (source.file.empty() && source.lineColumn != 0) ||
          (source.lineColumn >> 32) > INT32_MAX) {
        member.emitOpError("VPI definition member source cannot be encoded");
        return failure();
      }
      definitionMemberIndices[member] =
          static_cast<uint32_t>(definitionMembers.size());
      definitionMembers.push_back({member, std::move(source), definitionIndex});
      ++owner.memberCount;
    }

    definitionEndpointCounts.resize(definitions.size());
    for (auto [index, member] : llvm::enumerate(definitionMembers))
      if (member.declaration.getVpiKind() == uint32_t(VPIObjectKind::IODecl) ||
          member.declaration.getVpiKind() ==
              uint32_t(VPIObjectKind::ParamAssign))
        definitionMemberEndpointOrdinals[index] =
            definitionEndpointCounts[member.definition]++;

    // Build one compact target range for each generated definition-member
    // traversal. The ranges and target lists are shared by every instance.
    for (auto [definitionIndex, definition] : llvm::enumerate(definitions)) {
      definition.firstMemberRelation =
          static_cast<uint32_t>(definitionMemberRelations.size());
      auto [edgeFirst, edgeLast] = automaticEdges(
          static_cast<uint32_t>(definition.declaration.getVpiKind()));
      for (auto edge = edgeFirst; edge != edgeLast; ++edge) {
        bool parameters =
            edge->automaticRelation == VPIAutomaticRelation::DirectChild &&
            edge->mode == VPITraversalMode::Iterate &&
            (edge->selector ==
                 static_cast<uint32_t>(VPIObjectKind::Parameter) ||
             edge->selector ==
                 static_cast<uint32_t>(VPIObjectKind::TypeParameter) ||
             edge->selector ==
                 static_cast<uint32_t>(VPIObjectKind::ParamAssign));
        if (edge->automaticRelation != VPIAutomaticRelation::DefinitionMember &&
            !parameters)
          continue;
        uint32_t firstTarget =
            static_cast<uint32_t>(definitionMemberRelationTargets.size());
        for (uint32_t ordinal = 0; ordinal != definition.memberCount;
             ++ordinal) {
          uint32_t memberIndex = definition.firstMember + ordinal;
          if (vpiObjectSetContains(
                  edge->targets,
                  definitionMembers[memberIndex].declaration.getVpiKind())) {
            if (definitionMemberRelationTargets.size() >=
                kDefinitionMemberInstanceTargetFlag) {
              definition.declaration.emitOpError(
                  "VPI definition-member target table exceeds its compact "
                  "token encoding");
              return failure();
            }
            definitionMemberRelationTargets.push_back(memberIndex);
          }
        }
        uint32_t count =
            static_cast<uint32_t>(definitionMemberRelationTargets.size()) -
            firstTarget;
        if (count == 0)
          continue;
        definitionMemberRelations.push_back(
            {static_cast<uint16_t>(edge->selector), firstTarget, count});
        ++definition.memberRelationCount;
      }
    }

    llvm::sort(definitionSpecializationDeclarations, [](auto left, auto right) {
      return left.getSymName() < right.getSymName();
    });
    for (sim::SimVPIDefinitionSpecializationDeclOp specialization :
         definitionSpecializationDeclarations) {
      auto definition = definitionsBySymbol.find(
          specialization.getDefinitionAttr().getValue());
      if (definition == definitionsBySymbol.end() ||
          !definitionIndices.count(definition->second) ||
          definitionSpecializations.size() == UINT32_MAX) {
        specialization.emitOpError(
            "VPI definition specialization cannot be encoded");
        return failure();
      }
      definitionSpecializationIndices[specialization] =
          static_cast<uint32_t>(definitionSpecializations.size());
      definitionSpecializations.push_back(
          {specialization, definitionIndices.lookup(definition->second), 0, 0});
    }
    for (auto [scopeIndex, scope] : llvm::enumerate(scopes)) {
      FlatSymbolRefAttr reference = scope.getVpiDefinitionAttr();
      if (!reference)
        continue;
      auto found = definitionsBySymbol.find(reference.getValue());
      uint32_t packedSource = 0;
      if (definitionBindings.size() >= kVirtualBindingLimit ||
          found == definitionsBySymbol.end() ||
          !tryPackTableIndex(TableKind::Scope,
                             static_cast<uint32_t>(scopeIndex), packedSource)) {
        scope.emitOpError("VPI definition binding cannot be encoded");
        return failure();
      }
      uint32_t specializationIndex = UINT32_MAX;
      if (FlatSymbolRefAttr specialization = scope.getVpiSpecializationAttr()) {
        auto specialized =
            definitionSpecializationsBySymbol.find(specialization.getValue());
        if (specialized == definitionSpecializationsBySymbol.end() ||
            !definitionSpecializationIndices.count(specialized->second)) {
          scope.emitOpError("VPI definition specialization cannot be encoded");
          return failure();
        }
        specializationIndex =
            definitionSpecializationIndices.lookup(specialized->second);
        if (definitionSpecializations[specializationIndex].definition !=
            definitionIndices.lookup(found->second)) {
          scope.emitOpError("VPI specialization belongs to another definition");
          return failure();
        }
      }
      definitionBindings.push_back({packedSource,
                                    definitionIndices.lookup(found->second),
                                    specializationIndex, 0});
      definitionForSource[packedSource] =
          definitionIndices.lookup(found->second);
    }
    for (auto binding : primitiveDefinitionBindings) {
      auto source = anchorsBySymbol.find(binding.getSource());
      auto definition = definitionsBySymbol.find(binding.getDefinition());
      uint32_t packedSource = 0;
      if (source == anchorsBySymbol.end() ||
          definition == definitionsBySymbol.end() ||
          !objectIndices.count(source->second) ||
          !definitionIndices.count(definition->second) ||
          definitionBindings.size() >= kVirtualBindingLimit ||
          !tryPackTableIndex(TableKind::Object,
                             objectIndices.lookup(source->second),
                             packedSource) ||
          definitionForSource.count(packedSource)) {
        binding.emitOpError("primitive definition binding cannot be encoded");
        return failure();
      }
      uint32_t definitionIndex = definitionIndices.lookup(definition->second);
      definitionBindings.push_back(
          {packedSource, definitionIndex, UINT32_MAX, 0});
      definitionForSource[packedSource] = definitionIndex;
    }
    llvm::sort(definitionBindings, [](const DefinitionBindingRecord &left,
                                      const DefinitionBindingRecord &right) {
      return left.sourceIndexAndTable < right.sourceIndexAndTable;
    });
    for (DefinitionBindingRecord &binding : definitionBindings) {
      uint32_t endpointCount = definitionEndpointCounts[binding.definition];
      if (definitionMemberEndpoints.size() > UINT32_MAX - endpointCount) {
        design.emitOpError("VPI definition-member endpoint table exceeds "
                           "32-bit indices");
        return failure();
      }
      binding.firstMemberEndpoint =
          static_cast<uint32_t>(definitionMemberEndpoints.size());
      definitionMemberEndpoints.resize(definitionMemberEndpoints.size() +
                                       endpointCount);
    }
  }
  for (auto [index, object] : llvm::enumerate(objects)) {
    if (object.kind == TALOS_RT_DESIGN_RECORD_PROCESS ||
        object.kind == TALOS_RT_DESIGN_RECORD_FUNCTION)
      codeUnitObjectIndices[object.id] = static_cast<uint32_t>(index);
    if (isa_and_present<sim::SimNetDeclOp>(object.identity))
      physicalNetObjectIndices[object.id] = static_cast<uint32_t>(index);
    if (isa_and_present<sim::SimStorageDeclOp>(object.identity))
      physicalStorageObjectIndices[object.id] = static_cast<uint32_t>(index);
    if (includeStatements && object.kind == TALOS_RT_DESIGN_RECORD_STORAGE &&
        wholeStoragePortSources.contains(object.id))
      canonicalStorageTargetIndices.try_emplace(object.id,
                                                static_cast<uint32_t>(index));
    if (includeStatements && object.kind == TALOS_RT_DESIGN_RECORD_NET &&
        wholeNetPortSources.contains(object.id))
      canonicalNetTargetIndices.try_emplace(object.id,
                                            static_cast<uint32_t>(index));
  }
  for (auto [index, object] : llvm::enumerate(staticObjects)) {
    staticObjectIndices[object.identity] = static_cast<uint32_t>(index);
    if (isa_and_present<sim::SimVPIForeachDeclOp>(object.identity))
      foreachNullIndices[object.id] = static_cast<uint32_t>(index);
  }
  for (const Record &object : objects) {
    auto identity =
        dyn_cast_if_present<sim::SimVPINetIdentityDeclOp>(object.identity);
    if (!identity)
      continue;
    if (!physicalNetObjectIndices.contains(identity.getBackingNetId())) {
      identity.emitOpError("backing net was not serialized");
      return failure();
    }
  }
  for (auto [index, statement] : llvm::enumerate(statements)) {
    statementIndices[statement.declaration.getId()] =
        static_cast<uint32_t>(index);
    statementKinds[statement.declaration.getId()] =
        statement.declaration.getVpiKind();
  }

  if (includeStatements) {
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPIThreadOriginBindingOp>()) {
      auto statement = statementIndices.find(binding.getStatementId());
      if (!codeUnitObjectIndices.contains(binding.getCodeUnitId()) ||
          statement == statementIndices.end()) {
        binding.emitOpError("thread-origin endpoint was not serialized");
        return failure();
      }
      threadOriginBindings.push_back(
          {binding.getCodeUnitId(), statement->second});
    }
  }
  return success();
}

} // namespace talos::bytecode
