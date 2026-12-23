//===- SimulationDesignVerifier.cpp - Design region verifier --------------===//
//
// SimDesignOp::verifyRegions() and DesignVerifier::run(), which calls the
// phases in order (SimulationDesignVerifier.h); the phases that collect the
// design's declarations and verify the descriptors, the DPI lexical scopes, the
// declarations' scope and net references, and omitted charge decay.
//
//===----------------------------------------------------------------------===//

#include "SimulationDesignVerifier.h"

#include "SimulationVerifiers.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/VPITimingCheck.h"

#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <algorithm>
#include <optional>

using namespace mlir;

namespace talos::sim {

// Classify the physical representation of one fixed packed subrange. A port
// view may select a two-state member from a mixed aggregate, so comparing the
// port against the whole source type is both too strict and too imprecise.
static bool packedRangeContainsFourState(Type type, uint64_t low,
                                         uint64_t width) {
  if (width == 0)
    return false;
  if (auto array = dyn_cast<PackedArrayType>(type)) {
    uint64_t elementWidth = *getPackedWidth(array.getElementType());
    uint64_t end = low + width;
    uint64_t first = low / elementWidth;
    uint64_t last = (end - 1) / elementWidth;
    if (first == last)
      return packedRangeContainsFourState(array.getElementType(),
                                          low % elementWidth, width);
    uint64_t firstWidth = elementWidth - low % elementWidth;
    if (packedRangeContainsFourState(array.getElementType(), low % elementWidth,
                                     firstWidth))
      return true;
    if (last > first + 1 && containsFourStateLeaf(array.getElementType()))
      return true;
    return packedRangeContainsFourState(array.getElementType(), 0,
                                        end - last * elementWidth);
  }
  ArrayAttr fields;
  if (auto aggregate = dyn_cast<PackedStructType>(type))
    fields = aggregate.getFields();
  else if (auto aggregate = dyn_cast<PackedUnionType>(type))
    fields = aggregate.getFields();
  if (fields) {
    uint64_t end = low + width;
    for (Attribute attribute : fields) {
      auto field = cast<FieldAttr>(attribute);
      uint64_t fieldWidth = *getPackedWidth(field.getType());
      uint64_t fieldLow = field.getPackedOffset();
      uint64_t fieldEnd = fieldLow + fieldWidth;
      uint64_t overlapLow = std::max(low, fieldLow);
      uint64_t overlapEnd = std::min(end, fieldEnd);
      if (overlapLow < overlapEnd &&
          packedRangeContainsFourState(field.getType(), overlapLow - fieldLow,
                                       overlapEnd - overlapLow))
        return true;
    }
    return false;
  }
  return containsFourStateLeaf(type);
}

/// Whether the storage bits [low, low + width) of `type` lie in one packed
/// value whose bits there are four-state exactly if `fourState` is set. In an
/// unpacked aggregate the bits are those of an element or member; the members
/// of a union share theirs, so one that fits is enough.
static bool hasPackedView(Type type, uint64_t low, uint64_t width,
                          bool fourState) {
  if (std::optional<unsigned> packed = getPackedWidth(type))
    return low <= *packed && width <= *packed - low &&
           packedRangeContainsFourState(type, low, width) == fourState;
  if (!isAggregateType(type))
    return false;
  unsigned begin = 0, end = getAggregateNumElements(type);
  if (isa<UnpackedArrayType>(type) && end > 1) {
    auto second = getAggregateProvenanceSubelement(type, 1);
    if (!second || !second->first || low / second->first >= end)
      return false;
    begin = low / second->first;
    end = begin + 1;
  }
  for (unsigned index = begin; index != end; ++index) {
    auto child = getAggregateProvenanceSubelement(type, index);
    if (child && low >= child->first && low - child->first < child->second &&
        hasPackedView(getAggregateElementType(type, index), low - child->first,
                      width, fourState))
      return true;
  }
  return false;
}

/// Whether `view`, a type without a packed width, is `type` itself, a
/// subobject of it, or a run of elements of an unpacked array in it, whose
/// storage begins at `low`.
static bool hasUnpackedView(Type type, uint64_t low, Type view) {
  if (type == view && low == 0)
    return true;
  if (!isAggregateType(type) || getPackedWidth(type))
    return false;
  unsigned begin = 0, end = getAggregateNumElements(type);
  if (auto array = dyn_cast<UnpackedArrayType>(type)) {
    std::optional<uint64_t> span = getElementStorageSpan(type);
    if (!span || low >= *span || !end)
      return false;
    uint64_t stride = *span;
    if (end > 1) {
      auto second = getAggregateProvenanceSubelement(type, 1);
      if (!second || !second->first)
        return false;
      stride = second->first;
    }
    begin = low / stride;
    if (begin >= end)
      return false;
    if (auto run = dyn_cast<UnpackedArrayType>(view);
        run && run.getElementType() == array.getElementType() &&
        low % stride == 0 && getAggregateNumElements(run) <= end - begin)
      return true;
    end = begin + 1;
  }
  for (unsigned index = begin; index != end; ++index) {
    auto child = getAggregateProvenanceSubelement(type, index);
    if (child && low >= child->first && low - child->first < child->second &&
        hasUnpackedView(getAggregateElementType(type, index),
                        low - child->first, view))
      return true;
  }
  return false;
}

LogicalResult DesignVerifier::collectDeclarations() {
  llvm::StringMap<SimCodeUnitDeclOp> sourceProcesses;
  llvm::DenseSet<uint64_t> vpiLocalIds;
  DenseSet<Attribute> primitiveDefinitionSources;
  for (Operation &op : design.getBody().front()) {
    auto addId = [&](IntegerAttr id, llvm::DenseSet<uint64_t> &ids,
                     StringRef kind) -> LogicalResult {
      uint64_t value = id.getValue().getZExtValue();
      if (!ids.insert(value).second)
        return op.emitOpError() << "duplicate " << kind << " ID " << value;
      return success();
    };
    if (std::optional<uint64_t> id = vpiSourceInventoryID(&op);
        id && !vpiAnchorIds.insert(*id).second)
      return op.emitOpError()
             << "duplicate "
             << (isa<SimVPIObjectAnchorOp>(op) ? "VPI object anchor"
                                               : "VPI source inventory")
             << " ID " << *id;
    if (auto scope = dyn_cast<SimScopeDeclOp>(op)) {
      if (failed(addId(scope.getIdAttr(), scopeIds, "scope")))
        return failure();
      if (scope.getCoverageIdAttr() &&
          failed(addId(scope.getCoverageIdAttr(), coverageScopeIds,
                       "coverage scope")))
        return failure();
      scopes[scope.getId()] = scope;
      if (!scope.getParentAttr()) {
        if (sawRoot)
          return scope.emitOpError(
              "design must contain exactly one root scope");
        sawRoot = true;
      }
    } else if (auto codeUnit = dyn_cast<SimCodeUnitDeclOp>(op)) {
      if (failed(addId(codeUnit.getIdAttr(), codeUnitIds, "code-unit")))
        return failure();
      codeUnits[codeUnit.getId()] = codeUnit;
      if (auto source = codeUnit.getSourceProcess())
        if (!sourceProcesses.try_emplace(*source, codeUnit).second)
          return codeUnit.emitOpError("duplicates a source process name: ")
                 << *source;
    } else if (auto statement = dyn_cast<SimStatementDeclOp>(op)) {
      if (failed(addId(statement.getIdAttr(), statementIds, "statement")))
        return failure();
      statements[statement.getId()] = statement;
      statementInventory.push_back(statement);
    } else if (auto local = dyn_cast<SimVPILocalDeclOp>(op)) {
      if (failed(
              addId(local.getIdAttr(), vpiLocalIds, "VPI local declaration")))
        return failure();
      vpiLocals.push_back(local);
    } else if (auto declaration = dyn_cast<SimVPIForeachDeclOp>(op)) {
      foreachDeclarations.push_back(declaration);
    } else if (auto binding = dyn_cast<SimVPIStaticLocalBindingOp>(op)) {
      staticLocals.push_back(binding);
    } else if (auto call = dyn_cast<SimVPICallDeclOp>(op)) {
      if (failed(addId(call.getIdAttr(), vpiCallIds, "VPI call-site")))
        return failure();
      vpiCalls.push_back(call);
    } else if (auto dispatch = dyn_cast<SimVPIClassCallDispatchOp>(op)) {
      if (!vpiClassDispatchCalls.try_emplace(dispatch.getCallAttr(), dispatch)
               .second)
        return dispatch.emitOpError(
            "duplicates a class call dispatch contract");
    } else if (auto binding = dyn_cast<SimVPIInitializerBindingOp>(op)) {
      initializerBindings.push_back(binding);
    } else if (auto binding = dyn_cast<SimVPICodeUnitScopeBindingOp>(op)) {
      codeUnitScopes.push_back(binding);
    } else if (auto binding = dyn_cast<SimVPIThreadOriginBindingOp>(op)) {
      threadOrigins.push_back(binding);
    } else if (auto site = dyn_cast<SimStatementSiteDeclOp>(op)) {
      if (failed(addId(site.getIdAttr(), statementSiteIds, "statement-site")))
        return failure();
      statementSites.push_back(site);
    } else if (auto relation = dyn_cast<SimVPIStatementRelationDeclOp>(op)) {
      statementRelations.push_back(relation);
    } else if (auto relation = dyn_cast<SimVPIRelationDeclOp>(op)) {
      vpiRelations.push_back(relation);
    } else if (auto binding = dyn_cast<SimVPIDefinitionBindingOp>(op)) {
      if (!primitiveDefinitionSources.insert(binding.getSourceAttr()).second)
        return binding.emitOpError("duplicate primitive definition binding");
    } else if (auto member = dyn_cast<SimVPIDefinitionMemberDeclOp>(op)) {
      definitionMembers.push_back(member);
    } else if (auto specialization =
                   dyn_cast<SimVPIDefinitionSpecializationDeclOp>(op)) {
      definitionSpecializations.push_back(specialization);
    } else if (auto binding =
                   dyn_cast<SimVPIDefinitionMemberSpecializationOp>(op)) {
      definitionMemberSpecializations.push_back(binding);
    } else if (auto binding =
                   dyn_cast<SimVPIDefinitionMemberInstanceBindingOp>(op)) {
      definitionMemberInstanceBindings.push_back(binding);
    } else if (auto relation =
                   dyn_cast<SimVPIDefinitionMemberInstanceRelationOp>(op)) {
      definitionMemberInstanceRelations.push_back(relation);
    } else if (auto identity = dyn_cast<SimVPINetIdentityDeclOp>(op)) {
      if (failed(addId(identity.getIdAttr(), vpiNetIdentityIds,
                       "VPI net identity")))
        return failure();
      vpiNetIdentities.push_back(identity);
      vpiNetIdentitiesById[identity.getId()] = identity;
    } else if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(op)) {
      vpiAnchors.push_back(anchor);
      vpiAnchorsById[anchor.getInventoryId()] = anchor;
    } else if (auto member = dyn_cast<SimVPIClassMemberDeclOp>(op)) {
      classMembers.push_back(member);
    } else if (auto type = dyn_cast<SimVPILexicalClassTypespecDeclOp>(op)) {
      if (failed(addId(type.getIdAttr(), typespecIds, "VPI typespec")))
        return failure();
      lexicalClassTypes.push_back(type);
    } else if (auto clause = dyn_cast<SimVPIClassExtendsDeclOp>(op)) {
      lexicalExtends.push_back(clause);
    } else if (auto assignment =
                   dyn_cast<SimVPIClassParameterAssignDeclOp>(op)) {
      lexicalClassAssignments.push_back(assignment);
    } else if (auto alias = dyn_cast<SimVPIUnresolvedTypeAliasDeclOp>(op)) {
      if (failed(addId(alias.getIdAttr(), typespecIds, "typespec")))
        return failure();
      unresolvedAliases.push_back(alias);
    } else if (auto typespec = dyn_cast<SimVPITypespecDeclOp>(op)) {
      if (failed(addId(typespec.getIdAttr(), typespecIds, "VPI typespec")))
        return failure();
      typespecs.push_back(typespec);
    } else if (auto nettype = dyn_cast<SimVPINettypeDeclOp>(op)) {
      if (failed(addId(nettype.getIdAttr(), nettypeIds, "VPI nettype")))
        return failure();
      nettypes.push_back(nettype);
    } else if (auto enumConstant = dyn_cast<SimVPIEnumConstDeclOp>(op)) {
      if (failed(addId(enumConstant.getIdAttr(), enumConstIds,
                       "VPI enum constant")))
        return failure();
      enumConstants.push_back(enumConstant);
      enumConstantsById[enumConstant.getId()] = enumConstant;
    } else if (auto storage = dyn_cast<SimStorageDeclOp>(op)) {
      if (failed(addId(storage.getIdAttr(), storageIds, "storage")))
        return failure();
      storageTypes[storage.getId()] = storage.getType();
      storages.push_back(storage);
      storagesById[storage.getId()] = storage;
    } else if (auto net = dyn_cast<SimNetDeclOp>(op)) {
      if (failed(addId(net.getIdAttr(), netIds, "net")))
        return failure();
      nets[net.getId()] = net;
      netTypes[net.getId()] = net.getType();
      snapshotNetsById[net.getId()] = net;
      netResolutions[net.getId()] = net.getResolutionKind();
    } else if (auto driver = dyn_cast<SimDriverDeclOp>(op)) {
      if (failed(addId(driver.getIdAttr(), driverIds, "driver")))
        return failure();
      driverTypes[driver.getId()] = driver.getType();
    } else if (auto port = dyn_cast<SimPortDeclOp>(op)) {
      if (failed(addId(port.getIdAttr(), portIds, "port")))
        return failure();
      portsById[port.getId()] = port;
    } else if (auto connection = dyn_cast<SimNetConnectDeclOp>(op)) {
      if (failed(
              addId(connection.getIdAttr(), connectionIds, "net connection")))
        return failure();
      netConnections.push_back(connection);
    } else if (auto covergroup = dyn_cast<SimCovergroupDeclOp>(op)) {
      if (failed(addId(covergroup.getSchemaTypeAttr(), covergroupIds,
                       "covergroup schema type")))
        return failure();
    } else if (auto classDecl = dyn_cast<SimClassDeclOp>(op)) {
      if (failed(addId(classDecl.getIdAttr(), classIds, "class")))
        return failure();
      classes[classDecl.getSymName()] = classDecl;
    } else if (auto function = dyn_cast<SimFuncOp>(op)) {
      functions.push_back(function);
    }
  }
  return success();
}

LogicalResult DesignVerifier::verifyDescriptors() {
  struct ElementShape {
    Type type;
    uint32_t kind;
    uint32_t flags;
    uint64_t valueSize;
    uint64_t alignment;
    uint64_t bitWidth;
    SmallVector<int64_t, 2> traceOffsets;
    SmallVector<int32_t, 2> traceKinds;
  };
  llvm::DenseMap<uint64_t, ElementShape> elementShapes;
  auto recordElementShape =
      [&](Operation *operation, uint64_t typeId, Type type, uint32_t kind,
          uint32_t flags, uint64_t valueSize, uint64_t alignment,
          uint64_t bitWidth, ArrayRef<int64_t> traceOffsets,
          ArrayRef<int32_t> traceKinds) -> WalkResult {
    ElementShape shape{type,
                       kind,
                       flags,
                       valueSize,
                       alignment,
                       bitWidth,
                       SmallVector<int64_t, 2>(traceOffsets),
                       SmallVector<int32_t, 2>(traceKinds)};
    auto [found, inserted] = elementShapes.try_emplace(typeId, shape);
    if (!inserted &&
        (found->second.type != shape.type || found->second.kind != shape.kind ||
         found->second.flags != shape.flags ||
         found->second.valueSize != shape.valueSize ||
         found->second.alignment != shape.alignment ||
         found->second.bitWidth != shape.bitWidth ||
         found->second.traceOffsets != shape.traceOffsets ||
         found->second.traceKinds != shape.traceKinds)) {
      operation->emitOpError()
          << "element type ID " << typeId
          << " conflicts with another container descriptor in the design";
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  };
  WalkResult descriptors = design.walk([&](Operation *operation) {
    if (auto bind = dyn_cast<SimVirtualInterfaceBindOp>(operation)) {
      auto found = scopes.find(bind.getScopeId());
      if (found == scopes.end()) {
        bind.emitOpError("references an unknown interface scope ID ")
            << bind.getScopeId();
        return WalkResult::interrupt();
      }
      auto interfaceType = found->second.getInterfaceTypeAttr();
      if (!interfaceType) {
        bind.emitOpError("scope ID does not identify an interface instance");
        return WalkResult::interrupt();
      }
      if (interfaceType != bind.getResult().getType().getInterfaceName()) {
        bind.emitOpError(
            "scope interface specialization does not match result type");
        return WalkResult::interrupt();
      }
    }
    if (auto create = dyn_cast<SimContainerCreateOp>(operation))
      return recordElementShape(
          operation, create.getTypeId(),
          getContainerElement(create.getResult().getType()),
          static_cast<uint32_t>(create.getElementKind()),
          static_cast<uint32_t>(create.getElementFlags()),
          create.getValueSize(), create.getAlignment(), create.getBitWidth(),
          create.getTraceOffsets(), create.getTraceKinds());
    if (auto create = dyn_cast<SimAssocCreateOp>(operation))
      return recordElementShape(operation, create.getTypeId(),
                                create.getResult().getType().getElementType(),
                                static_cast<uint32_t>(create.getElementKind()),
                                static_cast<uint32_t>(create.getElementFlags()),
                                create.getValueSize(), create.getAlignment(),
                                create.getBitWidth(), create.getTraceOffsets(),
                                create.getTraceKinds());
    return WalkResult::advance();
  });
  if (descriptors.wasInterrupted())
    return failure();
  if (!sawRoot)
    return design.emitOpError("design must contain a root scope descriptor");
  auto verifyDense = [&](const llvm::DenseSet<uint64_t> &ids,
                         StringRef kind) -> LogicalResult {
    for (uint64_t id = 0; id < ids.size(); ++id)
      if (!ids.count(id))
        return design.emitOpError()
               << kind << " IDs must be dense from zero; missing " << id;
    return success();
  };
  if (failed(verifyDense(scopeIds, "scope")) ||
      failed(verifyDense(vpiAnchorIds, "VPI object anchor")) ||
      failed(verifyDense(vpiNetIdentityIds, "VPI net identity")) ||
      failed(verifyDense(nettypeIds, "VPI nettype")) ||
      failed(verifyDense(typespecIds, "VPI typespec")) ||
      failed(verifyDense(enumConstIds, "VPI enum constant")) ||
      failed(verifyDense(storageIds, "storage")) ||
      failed(verifyDense(netIds, "net")) ||
      failed(verifyDense(driverIds, "driver")) ||
      failed(verifyDense(portIds, "port")) ||
      failed(verifyDense(connectionIds, "net connection")))
    return failure();
  return success();
}

LogicalResult DesignVerifier::verifyLexicalScopes() {
  if (auto root = scopes.lookup(0)) {
    if (auto lexical = dpi::get<dpi::LexicalScopes>(root)) {
      llvm::StringSet<> names;
      for (uint64_t id = 0; id != scopes.size(); ++id) {
        auto scope = scopes.lookup(id);
        if (!scope)
          return root.emitOpError("DPI scope IDs must be dense from zero");
        if (!names.insert(getDPIScopeName(scope)).second)
          return scope.emitOpError("duplicate DPI scope name");
      }
      uint64_t next = scopes.size();
      for (auto scope : lexical.getAsRange<dpi::ScopeAttr>()) {
        if (scope.getParent() >= next++)
          return root.emitOpError("DPI scope parent must precede its child");
        if (!names.insert(scope.getName().getValue()).second)
          return root.emitOpError("duplicate DPI scope name ")
                 << scope.getName();
        if (scope.getPrecisionFs() <
            design.getTimePrecisionFs().value_or(1'000'000))
          return root.emitOpError(
              "DPI scope precision is finer than the design precision");
      }
    }
  }
  return success();
}

LogicalResult DesignVerifier::verifyScopeReferences() {
  for (Operation &op : design.getBody().front()) {
    if (auto scope = dyn_cast<SimScopeDeclOp>(op)) {
      if (scope.getParentAttr() && !scopeIds.count(*scope.getParent()))
        return scope.emitOpError("references an unknown parent scope ID");
      if (scope.getParentAttr() && *scope.getParent() >= scope.getId())
        return scope.emitOpError(
            "parent scope ID must precede the child scope ID");
    } else if (auto codeUnit = dyn_cast<SimCodeUnitDeclOp>(op)) {
      if (!scopeIds.count(codeUnit.getScopeId()))
        return codeUnit.emitOpError("references an unknown scope ID");
      if (auto process = codeUnit.getSourceProcess()) {
        auto scope = scopes.lookup(codeUnit.getScopeId());
        StringRef relative = *process;
        if (!scope.getHierarchicalName() ||
            !relative.consume_front(*scope.getHierarchicalName()) ||
            !relative.consume_front(".") || relative.empty())
          return codeUnit.emitOpError(
              "source process must be nested in the code unit's scope");
      }
    } else if (auto statement = dyn_cast<SimStatementDeclOp>(op)) {
      if (!scopeIds.count(statement.getScopeId()))
        return statement.emitOpError("references an unknown scope ID");
      if (auto ownerID = statement.getCodeUnitId()) {
        auto owner = codeUnits.find(*ownerID);
        if (owner == codeUnits.end())
          return statement.emitOpError("references an unknown code-unit ID");
        if (owner->second.getScopeId() != statement.getScopeId())
          return statement.emitOpError(
              "scope ID must match the owning code unit's scope");
      }
      if (auto parentID = statement.getParentId()) {
        auto parent = statements.find(*parentID);
        if (parent == statements.end() ||
            parent->second.getCodeUnitId() != statement.getCodeUnitId() ||
            parent->second.getScopeId() != statement.getScopeId())
          return statement.emitOpError(
              "references an unknown or cross-owner/scope parent statement");
      }
    } else if (auto site = dyn_cast<SimStatementSiteDeclOp>(op)) {
      auto statement = statements.find(site.getStatementId());
      if (statement == statements.end())
        return site.emitOpError("references an unknown statement ID");
      auto phase = static_cast<reflection::VPIStatementCallbackPhase>(
          static_cast<uint16_t>(site.getPhase()));
      if (!reflection::isVPIStatementCallbackPhase(
              statement->second.getVpiKind(), phase))
        return site.emitOpError(
            "phase is not legal for the statement's Table 38-6 policy");
    } else if (isa<SimVPILexicalClassTypespecDeclOp, SimVPIClassExtendsDeclOp,
                   SimVPIClassParameterAssignDeclOp>(op)) {
      if (!scopeIds.count(cast<IntegerAttr>(op.getAttr("scope_id")).getInt()))
        return op.emitOpError("references an unknown scope ID");
    } else if (auto alias = dyn_cast<SimVPIUnresolvedTypeAliasDeclOp>(op)) {
      if (!scopeIds.count(alias.getScopeId()))
        return alias.emitOpError("references an unknown scope ID");
    } else if (auto typespec = dyn_cast<SimVPITypespecDeclOp>(op)) {
      if (!scopeIds.count(typespec.getScopeId()))
        return typespec.emitOpError("references an unknown scope ID");
    } else if (auto nettype = dyn_cast<SimVPINettypeDeclOp>(op)) {
      if (!scopeIds.count(nettype.getScopeId()))
        return nettype.emitOpError("references an unknown scope ID");
    } else if (auto storage = dyn_cast<SimStorageDeclOp>(op)) {
      if (!scopeIds.count(storage.getScopeId()))
        return storage.emitOpError("references an unknown scope ID");
    } else if (auto net = dyn_cast<SimNetDeclOp>(op)) {
      if (!scopeIds.count(net.getScopeId()))
        return net.emitOpError("references an unknown scope ID");
    } else if (auto driver = dyn_cast<SimDriverDeclOp>(op)) {
      auto netType = netTypes.find(driver.getNetId());
      if (!scopeIds.count(driver.getScopeId()) || netType == netTypes.end() ||
          netType->second != driver.getType())
        return driver.emitOpError(
            "references an incompatible scope or net descriptor");
    } else if (auto port = dyn_cast<SimPortDeclOp>(op)) {
      auto &sourceTypes = port.getSourceIsNet() ? netTypes : storageTypes;
      auto source = sourceTypes.find(port.getSourceId());
      std::optional<unsigned> portWidth = getPackedWidth(port.getType());
      if (!scopeIds.count(port.getScopeId()) || source == sourceTypes.end() ||
          !(portWidth
                ? hasPackedView(source->second, port.getSourceLow(), *portWidth,
                                containsFourStateLeaf(port.getType()))
                : hasUnpackedView(source->second, port.getSourceLow(),
                                  port.getType())))
        return port.emitOpError(
            "references an incompatible scope or source descriptor");
    } else if (auto connection = dyn_cast<SimNetConnectDeclOp>(op)) {
      auto lhs = netTypes.find(connection.getLhsNetId());
      auto rhs = netTypes.find(connection.getRhsNetId());
      if (!scopeIds.count(connection.getScopeId()) || lhs == netTypes.end() ||
          rhs == netTypes.end())
        return connection.emitOpError(
            "references an unknown scope or net descriptor");
      // A connection can name a run of an unpacked array of nets, whose
      // storage is laid out by provenance span. Both agree for a packed net.
      std::optional<uint64_t> lhsWidth = getElementStorageSpan(lhs->second);
      std::optional<uint64_t> rhsWidth = getElementStorageSpan(rhs->second);
      uint64_t width = connection.getWidth();
      uint64_t lhsOffset = connection.getLhsOffset();
      uint64_t rhsOffset = connection.getRhsOffset();
      bool lhsValid =
          lhsWidth && lhsOffset <= *lhsWidth && width <= *lhsWidth - lhsOffset;
      bool rhsValid = rhsWidth && (connection.getRhsReversed()
                                       ? width <= rhsOffset + 1
                                       : rhsOffset <= *rhsWidth &&
                                             width <= *rhsWidth - rhsOffset);
      if (!lhsValid || !rhsValid)
        return connection.emitOpError("contains an out-of-range bit run");
      if (containsFourStateLeaf(lhs->second) !=
          containsFourStateLeaf(rhs->second))
        return connection.emitOpError(
            "connects incompatible two-state and four-state nets");
      NetResolutionKind lhsResolution =
          netResolutions.lookup(connection.getLhsNetId());
      NetResolutionKind rhsResolution =
          netResolutions.lookup(connection.getRhsNetId());
      auto category = [](NetResolutionKind kind) {
        return kind == NetResolutionKind::Tri ? NetResolutionKind::Wire : kind;
      };
      lhsResolution = category(lhsResolution);
      rhsResolution = category(rhsResolution);
      bool mixed = lhsResolution != rhsResolution;
      if (mixed && !connection.getRhsDominates())
        return connection.emitOpError(
            "must identify the dominant endpoint in mixed net topology");
      auto isSupply = [](NetResolutionKind kind) {
        return kind == NetResolutionKind::Supply0 ||
               kind == NetResolutionKind::Supply1;
      };
      auto isWire = [](NetResolutionKind kind) {
        return kind == NetResolutionKind::Wire;
      };
      auto isPull = [](NetResolutionKind kind) {
        return kind == NetResolutionKind::Tri0 ||
               kind == NetResolutionKind::Tri1;
      };
      std::optional<bool> requiredDominance;
      if (isSupply(lhsResolution) != isSupply(rhsResolution))
        requiredDominance = isSupply(rhsResolution);
      else if (!isSupply(lhsResolution) && !isSupply(rhsResolution) &&
               ((lhsResolution == NetResolutionKind::UWire) !=
                (rhsResolution == NetResolutionKind::UWire)))
        requiredDominance = rhsResolution == NetResolutionKind::UWire;
      else if ((lhsResolution == NetResolutionKind::TriReg &&
                isPull(rhsResolution)) ||
               (rhsResolution == NetResolutionKind::TriReg &&
                isPull(lhsResolution)))
        requiredDominance = isPull(rhsResolution);
      else if (isWire(lhsResolution) != isWire(rhsResolution))
        requiredDominance = isWire(lhsResolution);
      if (requiredDominance &&
          *connection.getRhsDominates() != *requiredDominance)
        return connection.emitOpError(
            "identifies the wrong dominant endpoint for these net types");
    }
  }
  return success();
}

LogicalResult DesignVerifier::verifyOmittedDecay() {
  // IEEE 1800-2017 28.16.2 gives -1 in a normalized triple the special
  // meaning "no charge decay". Port collapsing copies the dominating net's
  // delay to every logical alias, so legality is a property of each scalar
  // connectivity component's effective resolution rather than of the alias's
  // declared resolution kind.
  bool hasOmittedDecay = false;
  for (auto entry : nets) {
    auto delays = entry.second.getPropagationDelays();
    if (!delays)
      continue;
    for (size_t index = 0; index != delays->size(); index += 3)
      hasOmittedDecay |= (*delays)[index] != -1 && (*delays)[index + 2] == -1;
  }
  if (hasOmittedDecay) {
    llvm::DenseMap<uint64_t, uint64_t> netBases;
    SmallVector<NetResolutionKind> resolutionByBit;
    for (uint64_t id = 0; id != netIds.size(); ++id) {
      SimNetDeclOp net = nets.lookup(id);
      std::optional<uint64_t> width = getElementStorageSpan(net.getType());
      if (!width || *width > UINT64_MAX - resolutionByBit.size())
        return net.emitOpError(
            "cannot verify omitted charge decay for this net type");
      netBases[id] = resolutionByBit.size();
      resolutionByBit.append(*width, net.getResolutionKind());
    }
    SmallVector<uint64_t> parents(resolutionByBit.size());
    for (uint64_t bit = 0; bit != parents.size(); ++bit)
      parents[bit] = bit;
    auto findRoot = [&](uint64_t bit) {
      uint64_t root = bit;
      while (parents[root] != root)
        root = parents[root];
      while (parents[bit] != bit) {
        uint64_t next = parents[bit];
        parents[bit] = root;
        bit = next;
      }
      return root;
    };
    struct DominanceEdge {
      uint64_t dominated;
      uint64_t dominating;
    };
    SmallVector<DominanceEdge> dominanceEdges;
    SmallVector<uint64_t> incompleteBits;
    for (SimNetConnectDeclOp connection : netConnections) {
      for (uint64_t index = 0; index != connection.getWidth(); ++index) {
        uint64_t lhs = netBases.lookup(connection.getLhsNetId()) +
                       connection.getLhsOffset() + index;
        uint64_t rhsOffset = connection.getRhsReversed()
                                 ? connection.getRhsOffset() - index
                                 : connection.getRhsOffset() + index;
        uint64_t rhs = netBases.lookup(connection.getRhsNetId()) + rhsOffset;
        uint64_t lhsRoot = findRoot(lhs);
        uint64_t rhsRoot = findRoot(rhs);
        if (lhsRoot != rhsRoot)
          parents[std::max(lhsRoot, rhsRoot)] = std::min(lhsRoot, rhsRoot);
        if (std::optional<bool> rhsDominates = connection.getRhsDominates())
          dominanceEdges.push_back(*rhsDominates ? DominanceEdge{lhs, rhs}
                                                 : DominanceEdge{rhs, lhs});
        else
          incompleteBits.push_back(lhs);
      }
    }
    llvm::DenseMap<uint64_t, SmallVector<uint64_t>> componentBits;
    llvm::DenseMap<uint64_t, llvm::SmallSet<NetResolutionKind, 2>>
        componentKinds;
    for (uint64_t bit = 0; bit != resolutionByBit.size(); ++bit) {
      uint64_t root = findRoot(bit);
      componentBits[root].push_back(bit);
      NetResolutionKind kind = resolutionByBit[bit];
      if (kind == NetResolutionKind::Tri)
        kind = NetResolutionKind::Wire;
      componentKinds[root].insert(kind);
    }
    llvm::DenseMap<uint64_t, llvm::DenseSet<uint64_t>> dominatedBits;
    llvm::DenseMap<uint64_t, llvm::DenseMap<uint64_t, SmallVector<uint64_t, 2>>>
        dominanceOutgoing;
    for (const DominanceEdge &edge : dominanceEdges) {
      uint64_t root = findRoot(edge.dominated);
      dominatedBits[root].insert(edge.dominated);
      dominanceOutgoing[root][edge.dominated].push_back(edge.dominating);
    }
    llvm::DenseSet<uint64_t> incompleteComponents;
    for (uint64_t bit : incompleteBits)
      incompleteComponents.insert(findRoot(bit));
    llvm::DenseMap<uint64_t, NetResolutionKind> effectiveResolution;
    for (const auto &[root, kinds] : componentKinds) {
      if (kinds.size() == 1) {
        effectiveResolution[root] = *kinds.begin();
        continue;
      }
      if (incompleteComponents.count(root))
        continue;
      llvm::DenseMap<uint64_t, uint64_t> incomingCount;
      for (uint64_t bit : componentBits.lookup(root))
        incomingCount[bit] = 0;
      for (const auto &entry : dominanceOutgoing[root])
        for (uint64_t target : entry.second)
          ++incomingCount[target];
      SmallVector<uint64_t> pending;
      for (const auto &[bit, count] : incomingCount)
        if (count == 0)
          pending.push_back(bit);
      uint64_t visited = 0;
      while (!pending.empty()) {
        uint64_t bit = pending.pop_back_val();
        ++visited;
        auto outgoing = dominanceOutgoing[root].find(bit);
        if (outgoing != dominanceOutgoing[root].end())
          for (uint64_t target : outgoing->second)
            if (--incomingCount[target] == 0)
              pending.push_back(target);
      }
      if (visited != componentBits.lookup(root).size())
        continue;
      std::optional<NetResolutionKind> effective;
      for (uint64_t bit : componentBits.lookup(root)) {
        if (dominatedBits[root].count(bit))
          continue;
        NetResolutionKind kind = resolutionByBit[bit];
        if (kind == NetResolutionKind::Tri)
          kind = NetResolutionKind::Wire;
        if (effective && *effective != kind) {
          effective.reset();
          break;
        }
        effective = kind;
      }
      if (effective)
        effectiveResolution[root] = *effective;
    }
    for (uint64_t id = 0; id != netIds.size(); ++id) {
      SimNetDeclOp net = nets.lookup(id);
      auto delays = net.getPropagationDelays();
      if (!delays)
        continue;
      uint64_t width = *getElementStorageSpan(net.getType());
      for (uint64_t bit = 0; bit != width; ++bit) {
        size_t index = delays->size() == 3 ? 0 : static_cast<size_t>(bit) * 3;
        if ((*delays)[index] == -1 || (*delays)[index + 2] != -1)
          continue;
        uint64_t root = findRoot(netBases.lookup(id) + bit);
        if (effectiveResolution.lookup(root) != NetResolutionKind::TriReg)
          return net.emitOpError(
              "omitted charge decay requires an effective trireg component");
      }
    }
  }
  return success();
}

LogicalResult DesignVerifier::run() {
  if (failed(verifyVPIExpressionInventory(design)))
    return failure();
  if (failed(verifyVPIInterfaceDispatch(design)))
    return failure();
  if (auto precision = design.getTimePrecisionFsAttr();
      precision &&
      (precision.getValue().isNegative() || precision.getValue().isZero()))
    return design.emitOpError(
        "time precision must be a positive femtosecond value");
  if (failed(collectDeclarations()))
    return failure();
  if (failed(verifyDefinitionMembers()))
    return failure();
  if (failed(verifyMemberInstanceBindings()))
    return failure();
  if (failed(verifyMemberInstanceRelations()))
    return failure();
  if (failed(verifyAnchorMembers()))
    return failure();
  if (failed(verifyDelegatedAnchors()))
    return failure();
  if (failed(verifyTypespecs()))
    return failure();
  if (failed(verifyClassMembers()))
    return failure();
  if (failed(verifyNettypeAliases()))
    return failure();
  if (failed(verifyTypeSemantics()))
    return failure();
  if (failed(verifyEnumConstants()))
    return failure();
  if (failed(verifyLocals()))
    return failure();
  if (failed(verifyClassDispatchCalls()))
    return failure();
  if (failed(verifyCodeUnitBindings()))
    return failure();
  if (failed(verifyCalls()))
    return failure();
  if (failed(verifyThreadOrigins()))
    return failure();
  if (failed(verifyStatements()))
    return failure();
  if (failed(verifyStatementRelations()))
    return failure();
  if (failed(verifyNetIdentities()))
    return failure();
  if (failed(verifyGeneralRelations()))
    return failure();
  if (failed(verifyExpressions()))
    return failure();
  if (failed(verifyNetIdentitySimNets()))
    return failure();
  if (failed(verifyDescriptors()))
    return failure();
  if (failed(verifyAnchors()))
    return failure();
  if (failed(verifyClasses()))
    return failure();
  if (failed(verifyLexicalScopes()))
    return failure();
  if (failed(verifyScopeReferences()))
    return failure();
  if (failed(verifyOmittedDecay()))
    return failure();
  if (failed(verifyFunctionDescriptors()))
    return failure();
  return success();
}

LogicalResult SimDesignOp::verifyRegions() {
  return DesignVerifier(*this).run();
}

} // namespace talos::sim
