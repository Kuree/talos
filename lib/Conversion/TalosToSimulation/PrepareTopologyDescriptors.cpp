//===- PrepareTopologyDescriptors.cpp - Design descriptors ----------------===//
//
// DesignDescriptorMaterializer's storage, net and event descriptors; class
// property bindings, rand_mode storage, port and interface aliases, ref member
// port relations, port declarations and declared nets.
//
//===----------------------------------------------------------------------===//

#include "DesignDescriptorMaterializer.h"

#include "PrepareRandomFunctions.h"
#include "PrepareTopology.h"
#include "UnitLoweringInputs.h"
#include "talos/Frontend/UPF.h"

#include "Detail.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSet.h"

#include <array>
#include <cmath>
#include <limits>
#include <tuple>

using namespace mlir;

namespace talos::simlowering {

namespace {

/// IEEE 1800-2023 E.3: `default_trireg_strength gives the relative strength of
/// the capacitance of a trireg net declared without a charge strength.
static IntegerAttr getDefaultTriregStrength(semantic::SVNetSymbolOp net) {
  auto body = net->getParentOfType<semantic::SVInstanceBodySymbolOp>();
  return net.getChargeStrength() || !body
             ? IntegerAttr{}
             : sim::get<sim::metadata::DefaultTriregStrength>(body);
}

/// The charge strength of a trireg net. The directive's integer places it among
/// the small, medium and large strength levels 1, 2 and 4 of Table 28-7.
static semantic::SVChargeStrength
getEffectiveChargeStrength(semantic::SVNetSymbolOp net) {
  if (IntegerAttr strength = getDefaultTriregStrength(net))
    return strength.getInt() >= 4   ? semantic::SVChargeStrength::Large
           : strength.getInt() >= 2 ? semantic::SVChargeStrength::Medium
                                    : semantic::SVChargeStrength::Small;
  return net.getChargeStrength().value_or(semantic::SVChargeStrength::Medium);
}

static sim::Strength lowerChargeStrength(semantic::SVChargeStrength strength) {
  switch (strength) {
  case semantic::SVChargeStrength::Small:
    return sim::Strength::Small;
  case semantic::SVChargeStrength::Medium:
    return sim::Strength::Medium;
  case semantic::SVChargeStrength::Large:
    return sim::Strength::Large;
  }
  llvm_unreachable("unknown SystemVerilog charge strength");
}

} // namespace

sim::VPIPropertySetAttr
DesignDescriptorMaterializer::netProperties(semantic::SVNetSymbolOp net) {
  SmallVector<Attribute> properties;
  auto addBoolean = [&](uint32_t selector, bool value) {
    if (value)
      properties.push_back(sim::VPIPropertyAttr::get(
          builder.getContext(), builder.getI32IntegerAttr(selector),
          builder.getBoolAttr(true)));
  };
  auto addInteger = [&](uint32_t selector, int32_t value) {
    properties.push_back(sim::VPIPropertyAttr::get(
        builder.getContext(), builder.getI32IntegerAttr(selector),
        builder.getI32IntegerAttr(value)));
  };

  // IEEE 1800-2023 37.16 adds exact declaration subtypes for user-defined
  // nettypes and interconnects. A selected part is reported as
  // vpiNettypeNetSelect by the query layer because it is handle-specific.
  std::optional<int32_t> netType;
  switch (net.getNetKind()) {
  case semantic::SVNetKind::Wire:
    netType = 1; // vpiWire
    break;
  case semantic::SVNetKind::WAnd:
    netType = 2; // vpiWand
    break;
  case semantic::SVNetKind::WOr:
    netType = 3; // vpiWor
    break;
  case semantic::SVNetKind::Tri:
    netType = 4; // vpiTri
    break;
  case semantic::SVNetKind::Tri0:
    netType = 5; // vpiTri0
    break;
  case semantic::SVNetKind::Tri1:
    netType = 6; // vpiTri1
    break;
  case semantic::SVNetKind::TriReg:
    netType = 7; // vpiTriReg
    break;
  case semantic::SVNetKind::TriAnd:
    netType = 8; // vpiTriAnd
    break;
  case semantic::SVNetKind::TriOr:
    netType = 9; // vpiTriOr
    break;
  case semantic::SVNetKind::Supply1:
    netType = 10; // vpiSupply1
    break;
  case semantic::SVNetKind::Supply0:
    netType = 11; // vpiSupply0
    break;
  case semantic::SVNetKind::UWire:
    netType = 13; // vpiUwire
    break;
  case semantic::SVNetKind::Interconnect:
    netType = 16; // vpiInterconnect
    break;
  case semantic::SVNetKind::UserDefined:
    netType = 14; // vpiNettypeNet
    break;
  case semantic::SVNetKind::Unknown:
    break;
  }
  if (netType)
    addInteger(22, *netType); // vpiNetType
  bool scalared =
      net.getExpansionHint() == semantic::SVNetExpansionHint::Scalared;
  bool vectored =
      net.getExpansionHint() == semantic::SVNetExpansionHint::Vectored;
  addBoolean(23, scalared);            // vpiExplicitScalared
  addBoolean(24, vectored);            // vpiExplicitVectored
  addBoolean(25, scalared);            // vpiExpanded
  addBoolean(26, net.getIsImplicit()); // vpiImplicitDecl

  int32_t chargeStrength = 0;
  if (net.getNetKind() == semantic::SVNetKind::TriReg) {
    switch (getEffectiveChargeStrength(net)) {
    case semantic::SVChargeStrength::Small:
      chargeStrength = 0x02;
      break;
    case semantic::SVChargeStrength::Medium:
      chargeStrength = 0x04;
      break;
    case semantic::SVChargeStrength::Large:
      chargeStrength = 0x10;
      break;
    }
  }
  addInteger(27, chargeStrength); // vpiChargeStrength
  bool declarationAssignment = !getNetInitializerExpressions(net).empty();
  if (declarationAssignment) {
    addInteger(31, vpiDriveStrength(net.getDriveStrength0().value_or(
                       semantic::SVDriveStrength::Strong)));
    addInteger(32, vpiDriveStrength(net.getDriveStrength1().value_or(
                       semantic::SVDriveStrength::Strong)));
  }
  addBoolean(43, declarationAssignment);

  return sim::VPIPropertySetAttr::get(builder.getContext(),
                                      builder.getArrayAttr(properties));
}

FailureOr<sim::VPITypeSemanticsAttr>
DesignDescriptorMaterializer::remapVPITypeAliases(
    Operation *owner, sim::VPITypeSemanticsAttr current) {
  SmallVector<Attribute> children;
  children.reserve(current.getChildren().size());
  for (Attribute childAttr : current.getChildren()) {
    FailureOr<sim::VPITypeSemanticsAttr> child =
        remapVPITypeAliases(owner, cast<sim::VPITypeSemanticsAttr>(childAttr));
    if (failed(child))
      return failure();
    children.push_back(*child);
  }
  ArrayAttr aliases;
  if (ArrayAttr sourceAliases = current.getTypedefAliases()) {
    SmallVector<Attribute> mappedAliases;
    mappedAliases.reserve(sourceAliases.size());
    for (Attribute rawAlias : sourceAliases) {
      auto sourceReference = dyn_cast<SymbolRefAttr>(rawAlias);
      auto sourceAlias = sourceReference ? resolveAlias(owner, sourceReference)
                                         : semantic::SVTypeAliasTypeOp{};
      if (hasNoTypespec(sourceAlias))
        continue;
      auto mapped =
          sourceAlias ? aliasSymbols.find(sourceAlias) : aliasSymbols.end();
      if (mapped == aliasSymbols.end()) {
        emitError(getSemanticLocation(owner))
            << "inferred interconnect VPI type cannot resolve its typedef "
               "alias";
        return failure();
      }
      mappedAliases.push_back(mapped->second);
    }
    if (!mappedAliases.empty())
      aliases = builder.getArrayAttr(mappedAliases);
  }
  return sim::VPITypeSemanticsAttr::get(
      builder.getContext(), current.getKind(), current.getIsSigned(),
      current.getIsFourState(), current.getName(), current.getSymbol(),
      current.getModport(), current.getRange(), builder.getArrayAttr(children),
      current.getChildNames(), current.getIsTagged(), current.getIsSoft(),
      current.getBitWidth(), current.getSelectableWidth(),
      current.getBitstreamWidth(), current.getTagBits(),
      current.getQueueBound(), current.getWildcardIndex(),
      current.getChildOrdinals(), current.getChildPackedOffsets(),
      current.getChildRandTypes(), aliases, current.getProjected());
}

sim::VPITypeSemanticsAttr
DesignDescriptorMaterializer::retainVPITypeForPersistentOwner(
    Operation *owner, sim::VPITypeSemanticsAttr type,
    IntegerAttr propagatedTypeIdentity) {
  // Statement-backed source ownership is emitted in the next chunk.
  // Runtime storage must still exist now, but it must not retain a
  // typedef or interface-typespec symbol whose local declaration was
  // deliberately deferred with that owner.
  // A covergroup has a variable but no typespec (IEEE 1800-2023 37.17, 37.25).
  if (!ownerAnchorFor(owner) ||
      (type.getKind() != sim::VPITypeKind::Covergroup &&
       !sim::vpiKindForTypespec(type)))
    return sim::VPITypeSemanticsAttr{};
  // Anonymous enum reflection is only sound when the frontend supplied
  // the exact declaration identity used to join the value to its
  // typespec. Legacy and hand-authored semantic IR may carry an
  // enum-shaped value without that identity; keep lowering its executable
  // storage, but do not retain an unresolvable VPI type on the persistent
  // declaration.
  if (type.getKind() == sim::VPITypeKind::Enum && !type.getTypedefAliases() &&
      !propagatedTypeIdentity &&
      !owner->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName))
    return sim::VPITypeSemanticsAttr{};
  return type;
}

void DesignDescriptorMaterializer::retainVPISourceTypeIdentity(
    Operation *source, Operation *declaration,
    sim::VPITypeSemanticsAttr retainedType) {
  if (!retainedType)
    return;
  if (auto identity =
          source->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName))
    sim::set<sim::metadata::VpiSourceTypeIdentity>(declaration, identity);
}

void DesignDescriptorMaterializer::emitDescriptors() {
  auto emitDescriptor = [&](Operation *op) {
    StringRef path = getHierarchyName(op);
    bool storage =
        isa<semantic::SVVariableSymbolOp, semantic::SVFormalArgumentSymbolOp,
            semantic::SVClassPropertySymbolOp>(op) ||
        portAliases.valueInputPorts.contains(path);
    if (path.empty()) {
      emitError(getSemanticLocation(op))
          << "design object is missing a hierarchy name";
      invalid = true;
      return;
    }
    if (descriptors.count(path))
      return;
    if (isa<semantic::SVClockingBlockSymbolOp>(op) &&
        (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
         op->hasAttr(clockingEventListAttrName))) {
      Type type = sim::EventType::get(builder.getContext());
      uint64_t id = nextEventId++;
      uint64_t scopeId = scopes.lookup(op);
      descriptors[path] = {DescriptorInfo::Kind::Event, id, scopeId, type,
                           sim::NetResolutionKind::Wire};
      descriptors[path].rootType = type;
      FailureOr<sim::VPITypeSemanticsAttr> vpiType =
          makeVPITypeSemantics(type, getSemanticLocation(op));
      if (failed(vpiType)) {
        invalid = true;
        return;
      }
      descriptors[path].vpiType = *vpiType;

      // Event descriptors have no standalone declaration operation. Record
      // interface-owned clocking events on their scope declaration so
      // virtual-interface lowering can select the right event object.
      for (sim::SimScopeDeclOp scope : scopes.declarations) {
        if (scope.getId() != scopeId || !scope.getInterfaceTypeAttr())
          continue;
        SmallVector<Attribute> members;
        if (auto existing =
                sim::get<sim::metadata::VirtualInterfaceClockEvents>(scope))
          llvm::append_range(members, existing);
        members.push_back(sim::VirtualInterfaceEventAttr::get(
            builder.getContext(),
            builder.getStringAttr(getInstanceMemberPath(op)), id));
        sim::set<sim::metadata::VirtualInterfaceClockEvents>(
            scope, builder.getArrayAttr(members));
        break;
      }
      return;
    }
    if (sim::has<sim::metadata::SequenceEndpointEvent>(op)) {
      Type type = sim::EventType::get(builder.getContext());
      uint64_t id = nextEventId++;
      descriptors[path] = {DescriptorInfo::Kind::Event, id, scopes.lookup(op),
                           type, sim::NetResolutionKind::Wire};
      descriptors[path].rootType = type;
      FailureOr<sim::VPITypeSemanticsAttr> vpiType =
          makeVPITypeSemantics(type, getSemanticLocation(op));
      if (failed(vpiType)) {
        invalid = true;
        return;
      }
      descriptors[path].vpiType = *vpiType;
      return;
    }
    uint64_t scopeId = scopes.lookup(op);
    if (!storage) {
      if (auto leafDefinitions =
              sim::get<sim::metadata::InterconnectLeaves>(op)) {
        SmallVector<int64_t> boundsStorage;
        SmallVector<int64_t> packedStorage;
        auto sourceType = op->getAttrOfType<TypeAttr>("semantic_type");
        Type shape = sourceType ? sourceType.getValue() : Type{};
        while (shape) {
          if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(shape)) {
            boundsStorage.push_back(array.getLeft());
            boundsStorage.push_back(array.getRight());
            packedStorage.push_back(false);
            shape = array.getElementType();
            continue;
          }
          if (auto array = dyn_cast<semantic::RangedPackedArrayType>(shape)) {
            boundsStorage.push_back(array.getLeft());
            boundsStorage.push_back(array.getRight());
            packedStorage.push_back(true);
            shape = array.getElementType();
            continue;
          }
          break;
        }
        ArrayRef<int64_t> bounds = boundsStorage;
        ArrayRef<int64_t> packed = packedStorage;
        if (bounds.empty() || !isa<semantic::UntypedType>(shape)) {
          emitError(getSemanticLocation(op))
              << "interconnect has malformed typeless array shape";
          invalid = true;
          return;
        }
        Operation *lexicalOwner = op->getParentOp();
        while (lexicalOwner && !anchorSymbols.count(lexicalOwner))
          lexicalOwner = lexicalOwner->getParentOp();
        FlatSymbolRefAttr lexicalOwnerSymbol =
            anchorSymbols.lookup(lexicalOwner);
        if (!lexicalOwnerSymbol) {
          emitError(getSemanticLocation(op))
              << "interconnect array has no persistent lexical owner";
          invalid = true;
          return;
        }
        auto makeSymbol = [&] {
          return "__talos_vpi_anchor_" +
                 std::to_string(nextSyntheticInventoryId);
        };
        auto makeArrayAnchor = [&]() {
          std::string symbolName = makeSymbol();
          sim::SimVPIObjectAnchorOp anchor = sim::SimVPIObjectAnchorOp::create(
              builder, getSemanticLocation(op), symbolName,
              nextSyntheticInventoryId++,
              static_cast<uint32_t>(VPIKind::InterconnectArray), scopeId,
              lexicalOwnerSymbol, nextAnchorOrdinal[lexicalOwner]++,
              builder.getStringAttr(path),
              builder.getStringAttr(getDebugName(op)), UnitAttr{},
              sim::VPIObjectBackingAttr{}, builder.getDenseI64ArrayAttr(bounds),
              builder.getDenseI64ArrayAttr(packed), DenseI64ArrayAttr{},
              DenseI64ArrayAttr{}, IntegerAttr{}, sim::VPITypeSemanticsAttr{},
              sim::FrozenConstantAttr{}, UnitAttr{}, FlatSymbolRefAttr{},
              UnitAttr{}, StringAttr{}, UnitAttr{});
          anchor->setAttr("vpi_properties",
                          netProperties(cast<semantic::SVNetSymbolOp>(op)));
          return anchor;
        };
        sim::SimVPIObjectAnchorOp root = makeArrayAnchor();
        for (auto definition :
             leafDefinitions.getAsRange<sim::InterconnectLeafAttr>()) {
          StringAttr leafPath = definition.getPath();
          sim::VPITypeSemanticsAttr semanticVPIType = definition.getVpiType();
          SymbolRefAttr sourceNettypeReference = definition.getNettype();
          IntegerAttr sourceTypeIdentity = definition.getTypeIdentity();
          ArrayRef<int64_t> indices = definition.getIndices().asArrayRef();
          if (indices.size() * 2 != bounds.size()) {
            emitError(getSemanticLocation(op))
                << "interconnect has malformed typed-leaf metadata";
            invalid = true;
            continue;
          }
          FailureOr<sim::VPITypeSemanticsAttr> mappedVPIType =
              remapVPITypeAliases(op, semanticVPIType);
          if (failed(mappedVPIType)) {
            invalid = true;
            continue;
          }
          semanticVPIType = *mappedVPIType;
          FailureOr<Type> type = normalizeSemanticType(
              definition.getType(), getSemanticLocation(op), op);
          if (failed(type)) {
            invalid = true;
            continue;
          }
          uint64_t id = nextNetId++;
          descriptors[leafPath.getValue()] = {DescriptorInfo::Kind::Net, id,
                                              scopeId, *type,
                                              sim::NetResolutionKind::Wire};
          descriptors[leafPath.getValue()].rootType = *type;
          sim::VPITypeSemanticsAttr retainedVPIType =
              retainVPITypeForPersistentOwner(op, semanticVPIType,
                                              sourceTypeIdentity);
          descriptors[leafPath.getValue()].vpiType = retainedVPIType;
          FlatSymbolRefAttr sourceNettype;
          if (sourceNettypeReference) {
            sourceNettype = nettypeSymbols.lookup(
                resolveSourceNettype(sourceNettypeReference));
            if (!sourceNettype) {
              emitError(getSemanticLocation(op))
                  << "interconnect leaf's VPI nettype declaration was not "
                     "preserved";
              invalid = true;
              continue;
            }
          }
          auto declaration = sim::SimNetDeclOp::create(
              builder, getSemanticLocation(op), id, scopeId, *type,
              sim::Lifetime::Design, leafPath,
              builder.getStringAttr((Twine(getDebugName(op)) + ".leaf").str()),
              schedule::ComputeObservabilityKindAttr{},
              sim::NetResolutionKind::Wire, DenseI64ArrayAttr{},
              sim::StrengthAttr{}, UnitAttr{}, retainedVPIType, sourceNettype);
          cov::mark<cov::SourceAuthored>(declaration);
          if (retainCoverageSourceTypes)
            cov::set<cov::SourceType>(declaration,
                                      TypeAttr::get(definition.getType()));
          declaration->setAttr(
              "vpi_properties",
              netProperties(cast<semantic::SVNetSymbolOp>(op)));
          if (sourceTypeIdentity)
            sim::set<sim::metadata::VpiSourceTypeIdentity>(declaration,
                                                           sourceTypeIdentity);
          else
            retainVPISourceTypeIdentity(op, declaration, retainedVPIType);
          std::string leafSymbolName = makeSymbol();
          sim::VPIObjectBackingAttr backing = sim::VPIObjectBackingAttr::get(
              builder.getContext(), sim::VPIObjectBackingKind::Net,
              builder.getI64IntegerAttr(id), FlatSymbolRefAttr{});
          sim::SimVPIObjectAnchorOp::create(
              builder, getSemanticLocation(op), leafSymbolName,
              nextSyntheticInventoryId++,
              static_cast<uint32_t>(VPIKind::InterconnectNet), scopeId,
              FlatSymbolRefAttr::get(root.getSymNameAttr()),
              nextAnchorOrdinal[root.getOperation()]++, leafPath,
              builder.getStringAttr(getDebugName(op)), UnitAttr{}, backing,
              DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
              builder.getDenseI64ArrayAttr(indices), IntegerAttr{},
              sim::VPITypeSemanticsAttr{}, sim::FrozenConstantAttr{},
              UnitAttr{}, FlatSymbolRefAttr{}, UnitAttr{}, StringAttr{},
              UnitAttr{});
        }
        return;
      }
    }
    FailureOr<Type> type = getNormalizedSemanticType(op);
    auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
    sim::VPITypeSemanticsAttr inferredInterconnectVPIType =
        sim::get<sim::metadata::InterconnectVpiType>(op);
    FailureOr<sim::VPITypeSemanticsAttr> inferredMappedVPIType =
        inferredInterconnectVPIType
            ? remapVPITypeAliases(op, inferredInterconnectVPIType)
            : FailureOr<sim::VPITypeSemanticsAttr>(failure());
    FailureOr<sim::VPITypeSemanticsAttr> vpiType =
        inferredInterconnectVPIType ? inferredMappedVPIType
        : semanticType ? makeVPITypeSemantics(semanticType.getValue(),
                                              getSemanticLocation(op),
                                              typedefLayersFor(op), op)
                       : FailureOr<sim::VPITypeSemanticsAttr>(failure());
    if (failed(type) || failed(vpiType)) {
      if (!semanticType)
        emitError(getSemanticLocation(op))
            << "design object is missing semantic type metadata";
      invalid = true;
      return;
    }
    StringAttr hierarchy = builder.getStringAttr(path);
    StringAttr debug = builder.getStringAttr(getDebugName(op));
    sim::VPITypeSemanticsAttr retainedVPIType =
        retainVPITypeForPersistentOwner(op, *vpiType);
    if (storage && isa<sim::EventType>(*type) &&
        !eventCellPaths.contains(path)) {
      uint64_t id = nextEventId++;
      descriptors[path] = {DescriptorInfo::Kind::Event, id, scopeId, *type,
                           sim::NetResolutionKind::Wire};
      descriptors[path].rootType = *type;
      descriptors[path].vpiType = retainedVPIType;
      return;
    }
    if (storage) {
      uint64_t id = nextStorageId++;
      descriptors[path] = {DescriptorInfo::Kind::Storage, id, scopeId, *type,
                           sim::NetResolutionKind::Wire};
      descriptors[path].rootType = *type;
      descriptors[path].vpiType = retainedVPIType;
      sim::Lifetime lifetime =
          (op->getParentOfType<semantic::SVStatementBlockSymbolOp>() ||
           isStaticFormal(op))
              ? sim::Lifetime::Static
              : sim::Lifetime::Design;
      auto declaration = sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(op), id, scopeId, *type, lifetime,
          hierarchy, debug, schedule::ComputeObservabilityKindAttr{},
          retainedVPIType);
      if (portAliases.valueInputPorts.contains(path) &&
          !(semanticType && containsEventHandle(semanticType.getValue())))
        sim::mark<sim::metadata::InitiallyUndriven>(declaration);
      // A covergroup's option and type_option are implicit structures (IEEE
      // 1800-2023 19.10), not declarations of the source.
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(op);
      const bool implicit =
          property && property.getIsCompilerGenerated().value_or(false);
      if (implicit)
        sim::mark<sim::metadata::InternalState>(declaration);
      auto *owner = op->getParentOp();
      if (preserveVPIMethodBindings && isa<semantic::SVVariableSymbolOp>(op) &&
          !anchorSymbols.count(op) &&
          isa<semantic::SVPackageSymbolOp, semantic::SVCompilationUnitSymbolOp,
              semantic::SVGenerateBlockSymbolOp>(owner)) {
        uint32_t kind = sim::vpiKindForStorage(retainedVPIType);
        if (auto parent = anchorSymbols.lookup(owner);
            parent &&
            reflection::vpiObjectSetContains(
                reflection::VPIObjectSetID::DataVariableObjects, kind)) {
          std::string symbol =
              "__talos_vpi_anchor_" + std::to_string(nextSyntheticInventoryId);
          auto backing = sim::VPIObjectBackingAttr::get(
              builder.getContext(), sim::VPIObjectBackingKind::Storage,
              declaration.getIdAttr(), FlatSymbolRefAttr{});
          sim::SimVPIObjectAnchorOp::create(
              builder, getSemanticLocation(op), symbol,
              nextSyntheticInventoryId++, kind, scopeId, parent,
              nextAnchorOrdinal[owner]++, hierarchy, debug, UnitAttr{}, backing,
              DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
              DenseI64ArrayAttr{}, IntegerAttr{}, sim::VPITypeSemanticsAttr{},
              sim::FrozenConstantAttr{}, UnitAttr{}, FlatSymbolRefAttr{},
              UnitAttr{}, StringAttr{}, UnitAttr{});
        }
      }
      if (!implicit)
        cov::mark<cov::SourceAuthored>(declaration);
      if (retainCoverageSourceTypes)
        cov::set<cov::SourceType>(declaration,
                                  op->getAttrOfType<TypeAttr>("semantic_type"));
      retainVPISourceTypeIdentity(op, declaration, retainedVPIType);
      if (namedEventArrayRanges.count(op))
        sim::set<sim::metadata::VpiIdentityDelegated>(declaration,
                                                      anchorSymbols.lookup(op));
      if (isa<sim::EventType>(*type) &&
          isa<semantic::SVVariableSymbolOp, semantic::SVClassPropertySymbolOp>(
              op) &&
          !getChildren(op).empty())
        sim::mark<sim::metadata::EventExplicitInitializer>(declaration);
      // Storage a subroutine owns is written by its callers, which the driver
      // rules of IEEE 1800-2017 6.5 do not count as competing drivers.
      if (op->getParentOfType<semantic::SVSubroutineSymbolOp>())
        sim::mark<sim::metadata::SubroutineStorage>(declaration);
      if (getInterfaceMemberOwner(op) ||
          (getInterfaceLocalOwner(op) &&
           portAliases.virtualMembers.contains(getInstanceMemberPath(op))))
        sim::set<sim::metadata::VirtualInterfaceMember>(
            declaration, builder.getStringAttr(getInstanceMemberPath(op)));
      return;
    }

    auto net = cast<semantic::SVNetSymbolOp>(op);
    sim::NetResolutionKind resolution;
    switch (net.getNetKind()) {
    case semantic::SVNetKind::Wire:
      resolution = sim::NetResolutionKind::Wire;
      break;
    case semantic::SVNetKind::Tri:
      resolution = sim::NetResolutionKind::Tri;
      break;
    case semantic::SVNetKind::UWire:
      resolution = sim::NetResolutionKind::UWire;
      break;
    case semantic::SVNetKind::WAnd:
    case semantic::SVNetKind::TriAnd:
      resolution = sim::NetResolutionKind::WAnd;
      break;
    case semantic::SVNetKind::WOr:
    case semantic::SVNetKind::TriOr:
      resolution = sim::NetResolutionKind::WOr;
      break;
    case semantic::SVNetKind::Tri0:
      resolution = sim::NetResolutionKind::Tri0;
      break;
    case semantic::SVNetKind::Tri1:
      resolution = sim::NetResolutionKind::Tri1;
      break;
    case semantic::SVNetKind::Supply0:
      resolution = sim::NetResolutionKind::Supply0;
      break;
    case semantic::SVNetKind::Supply1:
      resolution = sim::NetResolutionKind::Supply1;
      break;
    case semantic::SVNetKind::TriReg:
      resolution = sim::NetResolutionKind::TriReg;
      break;
    case semantic::SVNetKind::Interconnect:
      // A typed interconnect is structural and inherits the resolution of its
      // connected net ports. The ordinary wire value is a temporary default:
      // port dominance, which PrepareNetTopology.cpp records for each port
      // connection, later fixes the effective component resolution.
      resolution = sim::NetResolutionKind::Wire;
      break;
    case semantic::SVNetKind::UserDefined:
      // User-defined nets are atomic. Their generated resolver process reads
      // raw driver contributions, and every such drive is explicitly marked
      // deferred, so the bitwise runtime resolver is never entered for these
      // declarations. Use wire as the storage-layout fallback: uwire would
      // reject the multiple drivers before the user resolution process runs.
      resolution = sim::NetResolutionKind::Wire;
      break;
    default:
      emitError(getSemanticLocation(op))
          << "unsupported net resolution kind "
          << semantic::stringifySVNetKind(net.getNetKind());
      invalid = true;
      return;
    }
    if (net.getUnsupportedDelay()) {
      emitError(getSemanticLocation(op))
          << "net delays are not supported: " << *net.getUnsupportedDelay();
      invalid = true;
      return;
    }
    DenseI64ArrayAttr propagationDelays;
    if (auto delays = net.getDelayFs();
        delays && getNetInitializerExpressions(op).empty()) {
      if (delays->empty() || delays->size() > 3) {
        emitError(getSemanticLocation(op))
            << "net delay must contain one to three values";
        invalid = true;
        return;
      }
      SmallVector<int64_t, 3> ticks;
      for (int64_t femtoseconds : *delays) {
        if (femtoseconds < 0 ||
            static_cast<uint64_t>(femtoseconds) % designPrecisionFs != 0) {
          emitError(getSemanticLocation(op))
              << "net delay is incompatible with design precision";
          invalid = true;
          return;
        }
        ticks.push_back(static_cast<int64_t>(
            static_cast<uint64_t>(femtoseconds) / designPrecisionFs));
      }
      auto [rise, fall, turnoff] =
          timing::expandGateDelays(ticks.data(), ticks.size());
      // IEEE 1800-2017 28.16.2: a trireg's third delay is charge
      // decay, not turn-off.  One- and two-value declarations therefore
      // retain charge indefinitely; -1 is the internal no-decay sentinel.
      int64_t turnoffOrDecay = turnoff;
      if (resolution == sim::NetResolutionKind::TriReg)
        turnoffOrDecay = ticks.size() == 3 ? ticks[2] : -1;
      propagationDelays =
          builder.getDenseI64ArrayAttr({rise, fall, turnoffOrDecay});
    }
    Operation *runtimeDelay = getRuntimeNetDelay(net);
    if (runtimeDelay) {
      // The delay evaluator supplies the times at each transition. Keep the
      // net on the existing inertial resolver, including charge retention.
      int64_t decay = resolution == sim::NetResolutionKind::TriReg ? -1 : 0;
      propagationDelays = builder.getDenseI64ArrayAttr({0, 0, decay});
    }
    // IEEE 1800-2023 E.2: `default_decay_time sets the decay time of the
    // trireg nets "that do not have any decay time specified in the
    // declaration", in the module's time units; `infinite keeps the charge.
    // A declaration assignment takes the rise and fall delays, but a third
    // delay is still the net's charge decay (28.16.2).
    bool staticDecay = net.getDelayFs() && net.getDelayFs()->size() == 3;
    bool declaredDecay =
        staticDecay || (runtimeDelay && getChildren(runtimeDelay).size() == 3);
    if (resolution == sim::NetResolutionKind::TriReg && staticDecay &&
        !getNetInitializerExpressions(op).empty()) {
      propagationDelays = builder.getDenseI64ArrayAttr(
          {0, 0,
           (*net.getDelayFs())[2] / static_cast<int64_t>(designPrecisionFs)});
    } else if (resolution == sim::NetResolutionKind::TriReg && !declaredDecay) {
      auto body = op->getParentOfType<semantic::SVInstanceBodySymbolOp>();
      auto decay = body ? sim::get<sim::metadata::DefaultDecayTime>(body)
                        : mlir::FloatAttr{};
      auto unit = body ? body->getAttrOfType<IntegerAttr>("time_unit_fs")
                       : IntegerAttr{};
      auto precision = body ? body->getAttrOfType<IntegerAttr>(
                                  "time_precision_fs")
                            : IntegerAttr{};
      double value = decay ? decay.getValueAsDouble() : 0;
      if (decay && unit && precision && std::isfinite(value)) {
        // Round to the module's time precision, as for any delay (3.14.3).
        double precisionTicks =
            value * static_cast<double>(unit.getInt()) /
            static_cast<double>(precision.getInt());
        int64_t moduleTicks = std::llround(precisionTicks);
        int64_t femtoseconds = moduleTicks * precision.getInt();
        int64_t rise = propagationDelays ? propagationDelays.asArrayRef()[0] : 0;
        int64_t fall = propagationDelays ? propagationDelays.asArrayRef()[1] : 0;
        propagationDelays = builder.getDenseI64ArrayAttr(
            {rise, fall,
             femtoseconds / static_cast<int64_t>(designPrecisionFs)});
      }
    }
    uint64_t id = nextNetId++;
    descriptors[path] = {DescriptorInfo::Kind::Net, id, scopeId, *type,
                         resolution};
    descriptors[path].rootType = *type;
    descriptors[path].vpiType = retainedVPIType;
    descriptors[path].delayedNet = static_cast<bool>(propagationDelays);
    FlatSymbolRefAttr sourceNettype;
    SymbolRefAttr nettypeReference = net.getNettypeSymbolAttr();
    if (!nettypeReference)
      nettypeReference = sim::get<sim::metadata::InterconnectNettype>(op);
    if (nettypeReference) {
      sourceNettype =
          nettypeSymbols.lookup(resolveSourceNettype(nettypeReference));
      if (!sourceNettype) {
        emitError(getSemanticLocation(net))
            << "user-defined net's VPI nettype declaration was not preserved";
        invalid = true;
        return;
      }
    }
    auto declaration = sim::SimNetDeclOp::create(
        builder, getSemanticLocation(op), id, scopeId, *type,
        sim::Lifetime::Design, hierarchy, debug,
        schedule::ComputeObservabilityKindAttr{}, resolution, propagationDelays,
        resolution == sim::NetResolutionKind::TriReg
            ? sim::StrengthAttr::get(
                  builder.getContext(),
                  lowerChargeStrength(getEffectiveChargeStrength(net)))
            : sim::StrengthAttr{},
        UnitAttr{}, retainedVPIType, sourceNettype);
    if (runtimeDelay)
      sim::set<sim::metadata::RuntimePropagationUnitDelay>(
          declaration,
          sim::get<sim::metadata::RuntimePropagationUnitDelay>(net));
    if (resolution == sim::NetResolutionKind::TriReg)
      if (IntegerAttr strength = getDefaultTriregStrength(net))
        sim::set<sim::metadata::DefaultTriregStrength>(declaration, strength);
    cov::mark<cov::SourceAuthored>(declaration);
    if (retainCoverageSourceTypes)
      cov::set<cov::SourceType>(declaration,
                                op->getAttrOfType<TypeAttr>("semantic_type"));
    declaration->setAttr("vpi_properties", netProperties(net));
    retainVPISourceTypeIdentity(op, declaration, retainedVPIType);
    if (net.getNetKind() == semantic::SVNetKind::Interconnect) {
      Operation *lexicalOwner = op->getParentOp();
      while (lexicalOwner && !anchorSymbols.count(lexicalOwner))
        lexicalOwner = lexicalOwner->getParentOp();
      FlatSymbolRefAttr lexicalOwnerSymbol = anchorSymbols.lookup(lexicalOwner);
      if (!lexicalOwnerSymbol) {
        emitError(getSemanticLocation(op))
            << "interconnect net has no persistent lexical owner";
        invalid = true;
        return;
      }
      std::string symbolName =
          "__talos_vpi_anchor_" + std::to_string(nextSyntheticInventoryId);
      sim::VPIObjectBackingAttr backing = sim::VPIObjectBackingAttr::get(
          builder.getContext(), sim::VPIObjectBackingKind::Net,
          builder.getI64IntegerAttr(id), FlatSymbolRefAttr{});
      sim::SimVPIObjectAnchorOp anchor = sim::SimVPIObjectAnchorOp::create(
          builder, getSemanticLocation(op), symbolName,
          nextSyntheticInventoryId++,
          static_cast<uint32_t>(VPIKind::InterconnectNet), scopeId,
          lexicalOwnerSymbol, nextAnchorOrdinal[lexicalOwner]++, hierarchy,
          debug, UnitAttr{}, backing, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
          DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, IntegerAttr{},
          sim::VPITypeSemanticsAttr{}, sim::FrozenConstantAttr{}, UnitAttr{},
          FlatSymbolRefAttr{}, UnitAttr{}, StringAttr{}, UnitAttr{});
      anchor->setAttr("vpi_properties", netProperties(net));
    }
    if (net.getNetKind() == semantic::SVNetKind::UserDefined) {
      sim::mark<sim::metadata::UserDefinedNet>(declaration);
      if (auto path = net.getResolutionFunctionPath())
        sim::set<sim::metadata::ResolutionFunctionPath>(
            declaration, builder.getStringAttr(*path));
      if (auto symbol = net.getResolutionFunctionSymbol())
        sim::set<sim::metadata::ResolutionFunctionSymbol>(declaration, *symbol);
    }
    if (getInterfaceMemberOwner(op))
      sim::set<sim::metadata::VirtualInterfaceMember>(
          declaration, builder.getStringAttr(getInstanceMemberPath(op)));
  };

  // Materialize canonical objects first so alias resolution is independent of
  // semantic-tree traversal order.
  for (Operation *op : designObjects)
    if (!portAliases.aliases.count(getHierarchyName(op)))
      emitDescriptor(op);

  // Standalone named events have an executable event identity without an
  // allocated storage cell. Preserve that identity separately from the source
  // anchor's inventory ID; those namespaces are unrelated.
  {
    for (Operation *source : designObjects) {
      FlatSymbolRefAttr anchor = anchorSymbols.lookup(source);
      auto descriptor = descriptors.find(getHierarchyName(source));
      if (!anchor || !scalarNamedEvents.contains(source) ||
          descriptor == descriptors.end())
        continue;
      if (descriptor->second.kind == DescriptorInfo::Kind::Storage) {
        anchorDeclarations.lookup(source).setBackingAttr(
            sim::VPIObjectBackingAttr::get(
                builder.getContext(), sim::VPIObjectBackingKind::Storage,
                builder.getI64IntegerAttr(descriptor->second.id),
                FlatSymbolRefAttr{}));
      } else if (descriptor->second.kind == DescriptorInfo::Kind::Event) {
        sim::SimVPIEventBindingOp::create(
            builder, getSemanticLocation(source), anchor,
            builder.getI64IntegerAttr(descriptor->second.id));
      }
    }
  }
}

void DesignDescriptorMaterializer::emitClassPropertyBindings() {
  // Source properties are immutable declarations, even though the same field
  // is backed by distinct storage in every live receiver. Keep that binding
  // symbolic until native class layout is known to the bytecode serializer.
  SymbolTable classSymbols(design);
  for (semantic::SVClassTypeOp classType : classes.sources) {
    for (Operation *child : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(child);
      if (!property || property.getIsCompilerGenerated().value_or(false))
        continue;
      FlatSymbolRefAttr fieldRef = classes.fieldSymbols.lookup(property);
      if (!fieldRef)
        continue;
      auto field = dyn_cast_or_null<sim::SimClassFieldDeclOp>(
          classSymbols.lookup(fieldRef.getValue()));
      // Slang may materialize inherited embedded-covergroup declarations in
      // a derived scope. They retain their base field identity and are reached
      // through vpiExtends, not redeclared as properties of the derived class.
      if (!field || field.getOwnerAttr().getValue() !=
                        classes.symbols.lookup(classType).getValue())
        continue;
      auto semanticType = property.getSemanticType();
      if (!semanticType) {
        property.emitError("VPI class property is missing its semantic type");
        invalid = true;
        continue;
      }
      FailureOr<sim::VPITypeSemanticsAttr> vpiType =
          makeVPITypeSemantics(*semanticType, getSemanticLocation(property),
                               typedefLayersFor(property), property);
      if (failed(vpiType)) {
        invalid = true;
        continue;
      }
      if (vpiType->getKind() == sim::VPITypeKind::Enum &&
          !vpiType->getTypedefAliases() &&
          !property->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName))
        continue;
      IntegerAttr storageID, eventID;
      if (field.getIsStatic()) {
        auto descriptor = descriptors.find(getHierarchyName(property));
        if (descriptor == descriptors.end() ||
            (descriptor->second.kind != DescriptorInfo::Kind::Storage &&
             descriptor->second.kind != DescriptorInfo::Kind::Event)) {
          property.emitError("VPI static class property has no design backing");
          invalid = true;
          continue;
        }
        IntegerAttr id = builder.getI64IntegerAttr(descriptor->second.id);
        if (descriptor->second.kind == DescriptorInfo::Kind::Storage)
          storageID = id;
        else
          eventID = id;
      }
      auto emitMember = [&](FlatSymbolRefAttr owner) {
        std::string symbolName = "__talos_vpi_class_member_" +
                                 std::to_string(nextSyntheticInventoryId);
        auto declaration = sim::SimVPIClassMemberDeclOp::create(
            builder, getSemanticLocation(property), symbolName,
            nextSyntheticInventoryId++, scopes.lookup(property),
            owner.getValue(), fieldRef, getHierarchyName(property),
            getDebugName(property), *vpiType, storageID, eventID);
        declaration->setAttr(
            "vpi_properties",
            classPropertyFacts(property, sim::vpiKindForClassMember(*vpiType)));
        retainVPISourceTypeIdentity(property, declaration, *vpiType);
      };
      emitMember(classTypespecSymbols.lookup(classType));
      if (!hasSeparateLexicalClass(classType))
        emitMember(classDefinitionSymbols.lookup(classType));
    }
  }

  if (preserveVPIBoxBindings) {
    SmallVector<Operation *> boxedArguments;
    semanticRoot.walk([&](semantic::SVCallExpressionOp call) {
      if (call.getCalleeName() != "put" && call.getCalleeName() != "try_put")
        return;
      auto children = getChildren(call);
      if (children.size() != 2)
        return;
      auto receiver = queryNormalizedSemanticType(children.front());
      auto mailbox = succeeded(receiver) ? dyn_cast<sim::MailboxType>(*receiver)
                                         : sim::MailboxType{};
      if (mailbox && isa<sim::BoxType>(mailbox.getElementType()))
        boxedArguments.push_back(children[1]);
    });
    DenseMap<std::pair<Type, Attribute>, FlatSymbolRefAttr> boxTypes;
    uint64_t nextBoxTypeID = 1;
    for (Operation *source : boxedArguments) {
      auto sourceType = source->getAttrOfType<TypeAttr>("semantic_type");
      auto normalized = getNormalizedSemanticType(source);
      if (!sourceType || failed(normalized)) {
        source->emitError("boxed VPI value has no exact source storage type");
        invalid = true;
        continue;
      }
      auto semantic = makeVPITypeSemantics(sourceType.getValue(),
                                           getSemanticLocation(source),
                                           typedefLayersFor(source), source);
      if (failed(semantic)) {
        invalid = true;
        continue;
      }
      auto key = std::make_pair(*normalized, Attribute(*semantic));
      auto [found, inserted] = boxTypes.try_emplace(key, FlatSymbolRefAttr{});
      if (inserted) {
        const uint64_t id = nextBoxTypeID++;
        auto descriptor = sim::SimVPIBoxTypeDeclOp::create(
            builder, getSemanticLocation(source),
            "__talos_vpi_box_type_" + std::to_string(id), id, *normalized,
            *semantic);
        retainVPISourceTypeIdentity(source, descriptor, *semantic);
        found->second = FlatSymbolRefAttr::get(descriptor);
      }
      sim::set<sim::metadata::VpiBoxType>(source, found->second);
    }
  }

  // A static constraint block has one mode bit shared by every instance of
  // its declaring class (IEEE 1800-2017 18.5.11). Keep that bit in flattened
  // design storage rather than in any class object. Zero is the required
  // initial enabled state; the stored value is the disabled bit used by the
  // executable constraint mask.
  semanticRoot.walk([&](semantic::SVConstraintBlockSymbolOp constraint) {
    if (!constraint.getIsStatic().value_or(false))
      return;
    uint64_t id = nextStorageId++;
    sim::set<sim::metadata::StaticConstraintStorage>(
        constraint, builder.getI64IntegerAttr(id));
    StringRef path = getHierarchyName(constraint);
    if (path.empty()) {
      emitError(getSemanticLocation(constraint))
          << "static constraint block is missing a hierarchy name";
      invalid = true;
      return;
    }
    std::string hierarchy =
        (llvm::Twine(path) + ".__talos_constraint_mode").str();
    Type type = builder.getI64Type();
    uint64_t scopeId = scopes.lookup(constraint);
    descriptors[hierarchy] = {DescriptorInfo::Kind::Storage, id, scopeId, type,
                              sim::NetResolutionKind::Wire};
    descriptors[hierarchy].rootType = type;
    sim::SimStorageDeclOp::create(
        builder, getSemanticLocation(constraint), id, scopeId, type,
        sim::Lifetime::Design, builder.getStringAttr(hierarchy),
        builder.getStringAttr("__talos_constraint_mode"),
        schedule::ComputeObservabilityKindAttr{}, sim::VPITypeSemanticsAttr{});
  });
}

void DesignDescriptorMaterializer::emitRandModesAndAliasDescriptors() {
  // A static random property has one rand_mode bit shared by all instances of
  // its declaring class (IEEE 1800-2017 18.8). Keep the disabled bit beside
  // the class-wide value rather than in any object's ordinary mode mask.
  semanticRoot.walk([&](semantic::SVClassPropertySymbolOp property) {
    if (property.getLifetime() != semantic::SVVariableLifetime::Static ||
        property.getRandMode() == semantic::SVRandMode::None)
      return;
    StringRef path = getHierarchyName(property);
    if (path.empty()) {
      emitError(getSemanticLocation(property))
          << "static random property is missing a hierarchy name";
      invalid = true;
      return;
    }
    std::string hierarchy = (llvm::Twine(path) + ".$rand_mode").str();
    if (descriptors.count(hierarchy)) {
      emitError(getSemanticLocation(property))
          << "static rand_mode state conflicts with an existing design "
             "object";
      invalid = true;
      return;
    }
    uint64_t id = nextStorageId++;
    sim::set<sim::metadata::StaticRandomModeStorage>(
        property, builder.getI64IntegerAttr(id));
    Type type = builder.getI64Type();
    uint64_t scopeId = scopes.lookup(property);
    descriptors[hierarchy] = {DescriptorInfo::Kind::Storage, id, scopeId, type,
                              sim::NetResolutionKind::Wire};
    descriptors[hierarchy].rootType = type;
    sim::SimStorageDeclOp::create(
        builder, getSemanticLocation(property), id, scopeId, type,
        sim::Lifetime::Design, builder.getStringAttr(hierarchy),
        builder.getStringAttr("__talos_rand_mode"),
        schedule::ComputeObservabilityKindAttr{}, sim::VPITypeSemanticsAttr{});
    FailureOr<Type> propertyType = queryNormalizedSemanticType(property);
    if (succeeded(propertyType) &&
        property.getRandMode() != semantic::SVRandMode::None)
      if (auto layout = getFixedRandomArrayLayout(*propertyType)) {
        std::string elements =
            (llvm::Twine(path) + ".$rand_element_modes").str();
        if (descriptors.count(elements)) {
          emitError(getSemanticLocation(property))
              << "static array rand_mode conflicts with an existing design "
                 "object";
          invalid = true;
          return;
        }
        uint64_t elementId = nextStorageId++;
        Type elementType = builder.getIntegerType(layout->elementCount);
        sim::set<sim::metadata::StaticRandomArrayModeStorage>(
            property, builder.getI64IntegerAttr(elementId));
        descriptors[elements] = {DescriptorInfo::Kind::Storage, elementId,
                                 scopeId, elementType,
                                 sim::NetResolutionKind::Wire};
        descriptors[elements].rootType = elementType;
        sim::SimStorageDeclOp::create(
            builder, getSemanticLocation(property), elementId, scopeId,
            elementType, sim::Lifetime::Design, builder.getStringAttr(elements),
            builder.getStringAttr("__talos_rand_element_modes"),
            schedule::ComputeObservabilityKindAttr{},
            sim::VPITypeSemanticsAttr{});
      }
    if (auto members = sim::get<sim::metadata::RandomStructMembers>(property)) {
      SmallVector<Attribute> updated;
      for (auto [index, member] :
           llvm::enumerate(members.getAsRange<sim::RandomStructMemberAttr>())) {
        std::optional<uint64_t> elementModeStorage =
            member.getElementModeStorage();
        if (auto layout = getFixedRandomArrayLayout(member.getType())) {
          std::string elements = (llvm::Twine(path) + ".$rand_member_" +
                                  llvm::Twine(index) + "_element_modes")
                                     .str();
          if (descriptors.count(elements) || nextStorageId == UINT64_MAX) {
            emitError(getSemanticLocation(property))
                << "static structure member rand_mode storage is unavailable";
            invalid = true;
            return;
          }
          uint64_t elementId = nextStorageId++;
          Type elementType = builder.getIntegerType(layout->elementCount);
          elementModeStorage = elementId;
          descriptors[elements] = {DescriptorInfo::Kind::Storage, elementId,
                                   scopeId, elementType,
                                   sim::NetResolutionKind::Wire};
          descriptors[elements].rootType = elementType;
          sim::SimStorageDeclOp::create(
              builder, getSemanticLocation(property), elementId, scopeId,
              elementType, sim::Lifetime::Design,
              builder.getStringAttr(elements),
              builder.getStringAttr("__talos_rand_member_element_modes"),
              schedule::ComputeObservabilityKindAttr{},
              sim::VPITypeSemanticsAttr{});
        }
        updated.push_back(sim::RandomStructMemberAttr::get(
            property.getContext(), member.getPath(), member.getSemanticType(),
            member.getType(), member.getIsRandC(), member.getModeIndex(),
            member.getCycle(), member.getElementModeField(),
            elementModeStorage));
      }
      sim::set<sim::metadata::RandomStructMembers>(
          property, builder.getArrayAttr(updated));
    }
  });

  DenseMap<uint64_t, SmallVector<Attribute>> interfacePorts;
  for (Operation *op : designObjects) {
    StringRef path = getHierarchyName(op);
    auto alias = portAliases.aliases.find(path);
    if (alias == portAliases.aliases.end())
      continue;
    llvm::StringSet<> seen;
    StringRef canonical = alias->second;
    uint64_t viewOffset = 0;
    uint64_t packedViewOffset = 0;
    SmallVector<const StaticStorageView *> viewChain;
    if (auto view = portAliases.refViews.find(path);
        view != portAliases.refViews.end()) {
      viewOffset = view->second.offset;
      packedViewOffset = view->second.packedOffset;
      viewChain.push_back(&view->second);
    }
    bool cyclic = false;
    auto next = portAliases.aliases.find(canonical);
    while (next != portAliases.aliases.end()) {
      if (!seen.insert(canonical).second) {
        emitError(getSemanticLocation(op)) << "cyclic port alias for " << path;
        invalid = true;
        cyclic = true;
        break;
      }
      if (auto view = portAliases.refViews.find(canonical);
          view != portAliases.refViews.end()) {
        if (view->second.offset > UINT64_MAX - viewOffset) {
          emitError(getSemanticLocation(op))
              << "ref port view offset overflows for " << path;
          invalid = true;
          cyclic = true;
          break;
        }
        viewOffset += view->second.offset;
        if (view->second.packedOffset > UINT64_MAX - packedViewOffset) {
          emitError(getSemanticLocation(op))
              << "ref port packed view offset overflows for " << path;
          invalid = true;
          cyclic = true;
          break;
        }
        packedViewOffset += view->second.packedOffset;
        viewChain.push_back(&view->second);
      }
      canonical = next->second;
      next = portAliases.aliases.find(canonical);
    }
    if (cyclic)
      continue;
    auto target = descriptors.find(canonical);
    if (target == descriptors.end()) {
      emitError(getSemanticLocation(op))
          << "port alias target has no flattened descriptor: " << canonical;
      invalid = true;
      continue;
    }
    if (portAliases.refViews.count(path) &&
        target->second.kind != DescriptorInfo::Kind::Storage &&
        target->second.kind != DescriptorInfo::Kind::Event) {
      emitError(getSemanticLocation(op))
          << "ref port cannot alias a net or driver";
      invalid = true;
      continue;
    }
    DescriptorInfo &descriptor =
        descriptors.insert_or_assign(path, target->second).first->second;
    if (auto view = portAliases.refViews.find(path);
        view != portAliases.refViews.end()) {
      SmallVector<int64_t> viewIndices;
      for (const StaticStorageView *component : llvm::reverse(viewChain))
        viewIndices.append(component->indices);
      Type aggregateViewType = descriptor.rootType;
      bool sharesUnknownBits = false;
      for (int64_t index : viewIndices) {
        auto choice = dyn_cast<sim::UnpackedUnionType>(aggregateViewType);
        sharesUnknownBits |= choice && !choice.getIsTagged() &&
                             sim::containsFourStateLeaf(choice);
        if (index < 0 || static_cast<uint64_t>(index) >
                             std::numeric_limits<unsigned>::max()) {
          aggregateViewType = {};
          break;
        }
        aggregateViewType = sim::getAggregateElementType(
            aggregateViewType, static_cast<unsigned>(index));
        if (!aggregateViewType)
          break;
      }
      if (!aggregateViewType) {
        emitError(getSemanticLocation(op))
            << "ref port has an invalid composed storage view for " << path;
        invalid = true;
        continue;
      }
      // The module that has the port accesses the storage as the port's type,
      // without the X and Z bits that other members of the union leave under
      // 2-state bits (IEEE 1800-2023 6.11.2, 7.3).
      if (sharesUnknownBits && hasTwoStateBits(view->second.viewType)) {
        emitError(getSemanticLocation(op))
            << "a ref port connected to a member with 2-state bits of an "
               "untagged union with 4-state members is not supported";
        invalid = true;
        continue;
      }
      descriptor.type = view->second.viewType;
      descriptor.viewOffset = viewOffset;
      descriptor.packedViewOffset = packedViewOffset;
      descriptor.viewIndices = std::move(viewIndices);
      descriptor.aggregateViewType = aggregateViewType;
      auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
      FailureOr<sim::VPITypeSemanticsAttr> viewType = makeVPITypeSemantics(
          semanticType ? semanticType.getValue() : view->second.viewType,
          getSemanticLocation(op), typedefLayersFor(op), op);
      if (failed(viewType)) {
        invalid = true;
        continue;
      }
      descriptor.vpiType = *viewType;
    }
    // A virtual interface names the port of the instance it holds (IEEE
    // 1800-2023 25.9), which has no declaration of its own.
    if (getInterfaceMemberOwner(op) &&
        descriptor.kind == DescriptorInfo::Kind::Storage &&
        descriptor.packedViewOffset == 0 &&
        descriptor.type == (descriptor.viewIndices.empty()
                                ? descriptor.rootType
                                : descriptor.aggregateViewType))
      interfacePorts[scopes.lookup(op)].push_back(
          sim::VirtualInterfacePortAttr::get(
              builder.getContext(),
              builder.getStringAttr(getInstanceMemberPath(op)), descriptor.id,
              descriptor.viewIndices));
  }
  for (sim::SimScopeDeclOp scope : scopes.declarations)
    if (auto ports = interfacePorts.find(scope.getId());
        ports != interfacePorts.end())
      sim::set<sim::metadata::VirtualInterfacePorts>(
          scope, builder.getArrayAttr(ports->second));
}

void DesignDescriptorMaterializer::emitInterfaceAliasesAndPortRelations() {
  for (const auto &[path, targetPath] : portAliases.interfaceAliases) {
    auto target = descriptors.find(targetPath);
    if (target == descriptors.end()) {
      emitError(module.getLoc())
          << "interface modport member has no flattened target: " << path;
      invalid = true;
      continue;
    }
    DescriptorInfo &descriptor =
        descriptors.insert_or_assign(path, target->second).first->second;
    auto view = portAliases.interfaceViews.find(path);
    if (view == portAliases.interfaceViews.end())
      continue;
    if (descriptor.kind != DescriptorInfo::Kind::Storage &&
        descriptor.kind != DescriptorInfo::Kind::Net) {
      emitError(module.getLoc())
          << "interface modport expression does not select storage or a net: "
          << path;
      invalid = true;
      continue;
    }
    if (descriptor.type != view->second.rootType) {
      emitError(module.getLoc())
          << "interface modport expression view has a mismatched root type: "
          << path;
      invalid = true;
      continue;
    }
    if (view->second.offset > UINT64_MAX - descriptor.viewOffset ||
        view->second.packedOffset >
            UINT64_MAX - descriptor.packedViewOffset) {
      emitError(module.getLoc())
          << "interface modport expression view offset overflows: " << path;
      invalid = true;
      continue;
    }
    SmallVector<int64_t> viewIndices = descriptor.viewIndices;
    llvm::append_range(viewIndices, view->second.indices);
    Type aggregateViewType = descriptor.rootType;
    for (int64_t index : viewIndices) {
      if (index < 0 ||
          static_cast<uint64_t>(index) > std::numeric_limits<unsigned>::max()) {
        aggregateViewType = {};
        break;
      }
      aggregateViewType = sim::getAggregateElementType(
          aggregateViewType, static_cast<unsigned>(index));
      if (!aggregateViewType)
        break;
    }
    if (!aggregateViewType) {
      emitError(module.getLoc())
          << "interface modport expression has an invalid storage view: "
          << path;
      invalid = true;
      continue;
    }
    descriptor.type = view->second.viewType;
    descriptor.viewOffset += view->second.offset;
    descriptor.packedViewOffset += view->second.packedOffset;
    descriptor.viewIndices = std::move(viewIndices);
    descriptor.aggregateViewType = aggregateViewType;
    FailureOr<ArrayAttr> viewTypedefLayers =
        remapTypedefLayers(semanticRoot, view->second.typedefLayers);
    if (failed(viewTypedefLayers)) {
      invalid = true;
      continue;
    }
    FailureOr<sim::VPITypeSemanticsAttr> viewType =
        makeVPITypeSemantics(view->second.semanticType, module.getLoc(),
                             *viewTypedefLayers, semanticRoot);
    if (failed(viewType)) {
      invalid = true;
      continue;
    }
    descriptor.vpiType = *viewType;
  }
  struct RefMemberSource {
    uint64_t scopeId = 0;
    FlatSymbolRefAttr member;
  };
  for (sim::SimScopeDeclOp scope : scopes.declarations)
    scopeDeclarationsById[scope.getId()] = scope;
  using ScopedSymbol = std::pair<uint64_t, Attribute>;
  llvm::DenseMap<ScopedSymbol, RefMemberSource> refMembersByFormalSymbol;
  llvm::DenseMap<ScopedSymbol, RefMemberSource> refMembersByInternalSymbol;
  for (DefinitionInstancePlan &instance : definitionInstancePlans) {
    DefinitionMemberPlan &plan =
        definitionMemberPlans[instance.definition.getValue()];
    uint32_t ordinal = 0;
    for (Operation *sourceMember : instance.members) {
      Operation &child = *sourceMember;
      if (!isa<semantic::SVPortSymbolOp, semantic::SVInterfacePortSymbolOp>(
              child)) {
        ++ordinal;
        continue;
      }
      if (ordinal >= plan.memberSymbols.size())
        break;
      if (plan.signatures[ordinal].direction != sim::VPIIODirection::Ref) {
        ++ordinal;
        continue;
      }
      auto connection =
          connectionsByFormalSymbol.find(getSemanticSymbolReference(&child));
      if (connection == connectionsByFormalSymbol.end())
        connection = connectionsByFormalSymbol.find(
            getSemanticSymbolReference(&child, true));
      if (connection != connectionsByFormalSymbol.end()) {
        RefMemberSource source{instance.scope.getId(),
                               plan.memberSymbols[ordinal]};
        if (!refMembersByFormalSymbol
                 .try_emplace(
                     ScopedSymbol{source.scopeId,
                                  connection->second.getFormalSymbolAttr()},
                     source)
                 .second) {
          connection->second.emitOpError(
              "duplicate ref formal symbol in one instance");
          invalid = true;
        }
        if (SymbolRefAttr internal = connection->second.getInternalSymbolAttr())
          if (!refMembersByInternalSymbol
                   .try_emplace(ScopedSymbol{source.scopeId, internal}, source)
                   .second) {
            connection->second.emitOpError(
                "duplicate ref internal symbol in one instance");
            invalid = true;
          }
      }
      ++ordinal;
    }
  }
  llvm::DenseMap<std::tuple<uint64_t, Attribute, uint32_t>, uint64_t>
      nextRefMemberRelationOrdinal;
  auto emitRefMemberPortRelation = [&](const RefMemberSource &source,
                                       uint32_t selector, uint64_t portId,
                                       Location location) {
    auto key =
        std::make_tuple(source.scopeId, Attribute(source.member), selector);
    uint64_t ordinal = nextRefMemberRelationOrdinal[key]++;
    sim::VPIObjectRefAttr target = sim::VPIObjectRefAttr::get(
        builder.getContext(), sim::VPIObjectRefKind::Port,
        builder.getI64IntegerAttr(portId));
    sim::SimVPIDefinitionMemberInstanceRelationOp::create(
        builder, location, source.scopeId, source.member.getValue(), selector,
        sim::VPIRelationMode::Iterate, ordinal, target);
  };

  const bool powerIntent = hasPowerIntent(module);
  uint64_t nextPortId = 0;
  llvm::StringSet<> emittedPorts;
  auto hasInterconnectLeaves = [&](StringRef root) {
    std::string prefix = (root + Twine("[")).str();
    return llvm::any_of(descriptors, [&](const auto &entry) {
      return entry.getKey().starts_with(prefix) &&
             entry.second.kind == DescriptorInfo::Kind::Net;
    });
  };
  for (semantic::SVPortConnectionOp connection : portAliases.connections) {
    StringRef path = connection.getInternalPath().value_or(StringRef{});
    if (path.empty())
      continue;
    auto source = descriptors.find(path);
    if (source == descriptors.end()) {
      // Interface-instance and untyped ports intentionally have no packed
      // canonical state descriptor and therefore cannot appear in EVCD.
      if (connection.getInterfaceInstanceSymbol() ||
          isa<semantic::UntypedType>(connection.getFormalType()) ||
          hasInterconnectLeaves(path))
        continue;
      emitError(getSemanticLocation(connection))
          << "module port has no flattened source descriptor: " << path;
      invalid = true;
      continue;
    }
    // A port that is an event or an array of events has no value for EVCD, and
    // the design database has no port object for it.
    Type element = source->second.type;
    while (auto array = dyn_cast<sim::UnpackedArrayType>(element))
      element = array.getElementType();
    if (isa<sim::EventType>(element))
      continue;
    if (source->second.kind != DescriptorInfo::Kind::Storage &&
        source->second.kind != DescriptorInfo::Kind::Net) {
      emitError(getSemanticLocation(connection))
          << "module port does not reference packed storage or a net: " << path;
      invalid = true;
      continue;
    }
    // An EVCD record is one packed vector, and power intent and coverage take
    // packed ports only. VPI has an object for each port (IEEE 1800-2023
    // 37.14).
    const bool packed = sim::getPackedWidth(source->second.type).has_value();
    if (!packed && (!preserveVPIMethodBindings || powerIntent))
      continue;
    sim::PortDirection direction = sim::PortDirection::InOut;
    switch (connection.getDirection()) {
    case semantic::SVArgumentDirection::In:
      direction = sim::PortDirection::Input;
      break;
    case semantic::SVArgumentDirection::Out:
      direction = sim::PortDirection::Output;
      break;
    case semantic::SVArgumentDirection::InOut:
    case semantic::SVArgumentDirection::Ref:
      direction = sim::PortDirection::InOut;
      break;
    }
    std::optional<uint64_t> portScopeId;
    std::string portScopeHierarchy;
    for (Operation *member : getChildren(connection->getParentOp()))
      if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(member)) {
        auto found = scopes.ids.find(body);
        if (found != scopes.ids.end()) {
          portScopeId = found->second;
          portScopeHierarchy = getHierarchyName(body).str();
        }
        break;
      }
    if (!portScopeId) {
      emitError(getSemanticLocation(connection))
          << "module port has no owning instance scope: " << path;
      invalid = true;
      continue;
    }
    std::string portKey =
        (Twine(*portScopeId) + ":" + Twine(connection.getFormalOrdinal()))
            .str();
    if (!emittedPorts.insert(portKey).second)
      continue;
    StringRef formalName =
        connection.getFormalName().value_or(path.rsplit('.').second);
    if (portScopeHierarchy.empty() || formalName.empty()) {
      emitError(getSemanticLocation(connection))
          << "module port has no reflected formal hierarchy: " << path;
      invalid = true;
      continue;
    }
    std::string portHierarchy =
        (Twine(portScopeHierarchy) + "." + formalName).str();
    FailureOr<sim::VPITypeSemanticsAttr> formalVPIType = makeVPITypeSemantics(
        connection.getFormalType(), getSemanticLocation(connection),
        typedefLayersFor(connection), connection);
    if (failed(formalVPIType)) {
      invalid = true;
      continue;
    }
    uint64_t portId = nextPortId++;
    sim::VPIPropertySetAttr portProperties;
    if (preserveVPIMethodBindings) {
      using Association = semantic::SVPortConnectionKind;
      Association association = connection.getProvenance();
      bool byName = association == Association::Named ||
                    association == Association::Implicit ||
                    association == Association::Wildcard;
      constexpr uint32_t explicitNameProperty = 19;
      constexpr uint32_t connByNameProperty = 21;
      portProperties = sim::VPIPropertySetAttr::get(
          builder.getContext(),
          builder.getArrayAttr({
              sim::VPIPropertyAttr::get(
                  builder.getContext(),
                  builder.getI32IntegerAttr(explicitNameProperty),
                  builder.getBoolAttr(connection.getFormalExplicitName())),
              sim::VPIPropertyAttr::get(
                  builder.getContext(),
                  builder.getI32IntegerAttr(connByNameProperty),
                  builder.getBoolAttr(byName)),
          }));
    }
    auto declaration = sim::SimPortDeclOp::create(
        builder, getSemanticLocation(connection), portId, *portScopeId,
        source->second.id, source->second.kind == DescriptorInfo::Kind::Net,
        source->second.viewOffset, source->second.type, direction,
        connection.getFormalOrdinal(), builder.getStringAttr(portHierarchy),
        connection.getFormalName()
            ? builder.getStringAttr(*connection.getFormalName())
            : StringAttr{},
        *formalVPIType, portProperties);
    if (preserveVPIMethodBindings)
      if (auto attributes =
              connection->getAttrOfType<ArrayAttr>("hdl_vpi_attributes"))
        declaration->setAttr("hdl_vpi_attributes", attributes);
    declaredPorts.emplace_back(declaration, connection);
    if (source->second.kind == DescriptorInfo::Kind::Net)
      declaredNetPorts.emplace_back(declaration, connection);
    if (packed)
      cov::mark<cov::SourceAuthored>(declaration);
    if (packed && retainCoverageSourceTypes)
      cov::set<cov::SourceType>(declaration,
                                TypeAttr::get(connection.getFormalType()));
    retainVPISourceTypeIdentity(connection, declaration, *formalVPIType);

    if (auto own = refMembersByFormalSymbol.find(
            ScopedSymbol{*portScopeId, connection.getFormalSymbolAttr()});
        own != refMembersByFormalSymbol.end())
      emitRefMemberPortRelation(own->second,
                                static_cast<uint32_t>(VPIKind::Port), portId,
                                getSemanticLocation(connection));

    Operation *actual = getPortActualLValue(connection);
    SymbolRefAttr referenced =
        actual ? actual->getAttrOfType<SymbolRefAttr>("referenced_symbol")
               : SymbolRefAttr{};
    if (referenced) {
      auto scope = scopeDeclarationsById.find(*portScopeId);
      std::optional<uint64_t> ancestor = scope == scopeDeclarationsById.end()
                                             ? std::nullopt
                                             : scope->second.getParent();
      while (ancestor) {
        auto high = refMembersByInternalSymbol.find(
            ScopedSymbol{*ancestor, referenced});
        if (high != refMembersByInternalSymbol.end()) {
          emitRefMemberPortRelation(
              high->second,
              static_cast<uint32_t>(reflection::VPIRelationKind::PortInstRel),
              portId, getSemanticLocation(connection));
          break;
        }
        auto parent = scopeDeclarationsById.find(*ancestor);
        ancestor = parent == scopeDeclarationsById.end()
                       ? std::nullopt
                       : parent->second.getParent();
      }
    }
  }
}

void DesignDescriptorMaterializer::emitDeclaredNets() {
  // Execution collapses whole-net aliases onto one resolved-net descriptor.
  // Preserve every other declared spelling as a separate cold VPI object
  // whose value plane is the canonical descriptor's state offset. The
  // canonical spelling continues to use the physical net declaration itself.
  uint64_t nextVPINetIdentityId = 0;
  for (Operation *operation : designObjects) {
    auto net = dyn_cast<semantic::SVNetSymbolOp>(operation);
    if (!net)
      continue;
    StringRef path = getHierarchyName(operation);
    auto descriptor = descriptors.find(path);
    if (path.empty() || descriptor == descriptors.end() ||
        descriptor->second.kind != DescriptorInfo::Kind::Net ||
        descriptor->second.viewOffset != 0 ||
        descriptor->second.packedViewOffset != 0 ||
        !descriptor->second.viewIndices.empty() ||
        descriptor->second.type != descriptor->second.rootType)
      continue;
    uint64_t scopeId = scopes.lookup(operation);

    if (!portAliases.aliases.count(path)) {
      sim::VPIObjectRefAttr reference = sim::VPIObjectRefAttr::get(
          builder.getContext(), sim::VPIObjectRefKind::Net,
          builder.getI64IntegerAttr(descriptor->second.id));
      DeclaredNetObject declared{
          reference, sim::vpiKindForNet(descriptor->second.vpiType), scopeId,
          descriptor->second.type, descriptor->second.id};
      declaredNets[path] = declared;
      declaredNetsByBacking[descriptor->second.id].push_back(declared);
      continue;
    }

    FailureOr<Type> sourceType = getNormalizedSemanticType(operation);
    auto semanticType = operation->getAttrOfType<TypeAttr>("semantic_type");
    FailureOr<sim::VPITypeSemanticsAttr> vpiType =
        semanticType
            ? makeVPITypeSemantics(semanticType.getValue(),
                                   getSemanticLocation(operation),
                                   typedefLayersFor(operation), operation)
            : FailureOr<sim::VPITypeSemanticsAttr>(failure());
    if (failed(sourceType) || failed(vpiType)) {
      if (!semanticType)
        emitError(getSemanticLocation(operation))
            << "aliased net is missing semantic type metadata";
      invalid = true;
      continue;
    }
    sim::VPITypeSemanticsAttr retainedVPIType =
        retainVPITypeForPersistentOwner(operation, *vpiType);
    if (!retainedVPIType) {
      emitError(getSemanticLocation(operation))
          << "aliased net source type cannot be retained for VPI";
      invalid = true;
      continue;
    }
    FlatSymbolRefAttr sourceNettype;
    if (SymbolRefAttr reference = net.getNettypeSymbolAttr()) {
      sourceNettype = nettypeSymbols.lookup(resolveSourceNettype(reference));
      if (!sourceNettype) {
        emitError(getSemanticLocation(net))
            << "collapsed user-defined net's VPI nettype declaration was not "
               "preserved";
        invalid = true;
        continue;
      }
    }
    uint64_t identityId = nextVPINetIdentityId++;
    sim::SimVPINetIdentityDeclOp identity =
        sim::SimVPINetIdentityDeclOp::create(
            builder, getSemanticLocation(operation), identityId,
            descriptor->second.id, scopeId, *sourceType,
            builder.getStringAttr(path),
            builder.getStringAttr(getDebugName(operation)), retainedVPIType,
            sourceNettype);
    identity->setAttr("vpi_properties", netProperties(net));
    retainVPISourceTypeIdentity(operation, identity, retainedVPIType);
    // A virtual interface handle names the net by this spelling (IEEE
    // 1800-2023 25.9).
    if (getInterfaceMemberOwner(operation) &&
        *sourceType == descriptor->second.type)
      sim::set<sim::metadata::VirtualInterfaceMember>(
          identity, builder.getStringAttr(getInstanceMemberPath(operation)));
    sim::VPIObjectRefAttr reference = sim::VPIObjectRefAttr::get(
        builder.getContext(), sim::VPIObjectRefKind::NetIdentity,
        builder.getI64IntegerAttr(identityId));
    DeclaredNetObject declared{reference, sim::vpiKindForNet(retainedVPIType),
                               scopeId, *sourceType, descriptor->second.id};
    declaredNets[path] = declared;
    declaredNetsByBacking[descriptor->second.id].push_back(declared);
  }

  auto unpackedRank = [](Type type) {
    unsigned dimensions = 0;
    while (auto array =
               dyn_cast_if_present<semantic::RangedUnpackedArrayType>(type)) {
      ++dimensions;
      type = array.getElementType();
    }
    return dimensions;
  };
  DenseMap<std::pair<Operation *, uint32_t>, uint32_t> netInventoryOrdinals;
  for (Operation *operation : designObjects) {
    auto net = dyn_cast<semantic::SVNetSymbolOp>(operation);
    if (!net)
      continue;
    StringRef path = getHierarchyName(operation);
    auto source = declaredNets.find(path);
    if (source == declaredNets.end())
      continue;
    const DeclaredNetObject &declared = source->second;
    const bool collapsed =
        declared.reference.getKind() == sim::VPIObjectRefKind::NetIdentity;
    Operation *owner = operation->getParentOp();
    // IEEE 1800-2023 37.10 and 37.85. Use the exact declaration on this side
    // of a collapsed connection. The physical net may be in another scope.
    // Noncollapsed interconnects already carry a lexical object anchor.
    if (preserveVPIMethodBindings &&
        isa<semantic::SVGenerateBlockSymbolOp,
            semantic::SVCompilationUnitSymbolOp, semantic::SVPackageSymbolOp>(
            owner) &&
        (collapsed || net.getNetKind() != semantic::SVNetKind::Interconnect)) {
      FlatSymbolRefAttr ownerSymbol = anchorSymbols.lookup(owner);
      if (!ownerSymbol) {
        net.emitOpError("net has no persistent lexical owner");
        invalid = true;
        continue;
      }
      bool arrayOfNets =
          declared.vpiKind == static_cast<uint32_t>(VPIKind::NetArray);
      // IEEE 1800-2023 6.7.2 distinguishes an array-valued atomic net
      // from a declaration that adds unpacked dimensions to its nettype.
      if (auto reference = net.getNettypeSymbolAttr(); arrayOfNets && reference)
        if (auto nettype = resolveSourceNettype(reference))
          arrayOfNets = unpackedRank(net.getSemanticType().value_or(Type{})) >
                        unpackedRank(nettype.getDataType());
      uint32_t selector =
          static_cast<uint32_t>(arrayOfNets ? VPIKind::NetArray : VPIKind::Net);
      auto ownerRef =
          sim::VPIObjectRefAttr::get(builder.getContext(), ownerSymbol);
      sim::SimVPIRelationDeclOp::create(
          builder, getSemanticLocation(operation), ownerRef, selector,
          sim::VPIRelationMode::Iterate,
          netInventoryOrdinals[{owner, selector}]++, declared.reference);
    }
    // IEEE 1800-2023 37.16 requires every collapsed spelling to identify
    // its unique simulated net. The query resolves an uncollapsed net to
    // itself without a stored relation.
    if (!collapsed)
      continue;
    sim::VPIObjectRefAttr target = sim::VPIObjectRefAttr::get(
        builder.getContext(), sim::VPIObjectRefKind::Net,
        builder.getI64IntegerAttr(declared.backingNetId));
    sim::SimVPIRelationDeclOp::create(
        builder, getSemanticLocation(operation), declared.reference,
        static_cast<uint32_t>(reflection::VPIRelationKind::SimNetRel),
        sim::VPIRelationMode::Handle, 0, target);
  }

  // IEEE 1800-2023 37.14: port connections name the declared objects on
  // each side of the hierarchy, even when 37.16's simulated net is shared.
  for (auto [port, connection] : declaredNetPorts) {
    auto low =
        declaredNets.find(connection.getInternalPath().value_or(StringRef{}));
    if (low == declaredNets.end())
      continue;
    bool declaredLow =
        low->second.reference.getKind() == sim::VPIObjectRefKind::NetIdentity;
    auto source = sim::VPIObjectRefAttr::get(
        builder.getContext(), sim::VPIObjectRefKind::Port, port.getIdAttr());
    if (declaredLow)
      sim::SimVPIRelationDeclOp::create(
          builder, getSemanticLocation(connection), source,
          static_cast<uint32_t>(reflection::VPIRelationKind::LowConnRel),
          sim::VPIRelationMode::Handle, 0, low->second.reference);
  }
}

} // namespace talos::simlowering
