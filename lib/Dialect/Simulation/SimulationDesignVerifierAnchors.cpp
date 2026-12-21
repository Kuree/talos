//===- SimulationDesignVerifierAnchors.cpp - VPI object anchors -----------===//
//
// DesignVerifier's phases for the VPI object anchors: array members and modport
// and constraint names, delegated identities, and the anchors themselves.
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
#include "mlir/IR/SymbolTable.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <algorithm>
#include <optional>

using namespace mlir;

namespace talos::sim {

LogicalResult DesignVerifier::verifyAnchorMembers() {
  llvm::DenseMap<Attribute, SimVPIObjectAnchorOp> anchorsBySymbol;
  DenseSet<std::pair<Attribute, Attribute>> modportNames;
  DenseSet<std::pair<Attribute, Attribute>> constraintNames;
  for (SimVPIObjectAnchorOp anchor : vpiAnchors) {
    anchorsBySymbol[FlatSymbolRefAttr::get(anchor.getSymNameAttr())] = anchor;
    if (anchor.getVpiKind() ==
            static_cast<uint32_t>(reflection::VPIObjectKind::Modport) &&
        !modportNames
             .insert({anchor.getParentAttr(), anchor.getDebugNameAttr()})
             .second)
      return anchor.emitOpError(
          "duplicates a modport declaration name in the same interface");
    if (anchor.getVpiKind() ==
            static_cast<uint32_t>(reflection::VPIObjectKind::Constraint) &&
        !constraintNames
             .insert({anchor.getParentAttr(), anchor.getDebugNameAttr()})
             .second)
      return anchor.emitOpError(
          "duplicates a constraint declaration name in the same class");
  }

  llvm::DenseMap<Operation *, llvm::DenseSet<uint32_t>> arrayMemberOrdinals;
  llvm::DenseMap<Operation *, uint32_t> arrayElementCounts;
  llvm::DenseMap<Operation *, llvm::DenseMap<int64_t, uint32_t>> sparseOrdinals;
  for (SimVPIObjectAnchorOp array : vpiAnchors) {
    uint64_t count = 0;
    if (DenseI64ArrayAttr ranges = array.getIndexRangesAttr()) {
      count = 1;
      ArrayRef<int64_t> bounds = ranges.asArrayRef();
      for (size_t dimension = 0; dimension != bounds.size(); dimension += 2) {
        uint64_t distance =
            bounds[dimension] >= bounds[dimension + 1]
                ? static_cast<uint64_t>(bounds[dimension]) -
                      static_cast<uint64_t>(bounds[dimension + 1])
                : static_cast<uint64_t>(bounds[dimension + 1]) -
                      static_cast<uint64_t>(bounds[dimension]);
        count *= distance + 1;
      }
    } else if (DenseI64ArrayAttr sparse = array.getSparseIndicesAttr()) {
      count = sparse.size();
      auto &ordinals = sparseOrdinals[array.getOperation()];
      for (auto [ordinal, value] : llvm::enumerate(sparse.asArrayRef()))
        ordinals.try_emplace(value, static_cast<uint32_t>(ordinal));
    } else {
      continue;
    }
    arrayElementCounts[array.getOperation()] = static_cast<uint32_t>(count);
  }
  for (SimVPIObjectAnchorOp member : vpiAnchors) {
    FlatSymbolRefAttr parent = member.getParentAttr();
    if (!parent)
      continue;
    auto parentIt = anchorsBySymbol.find(parent);
    if (parentIt == anchorsBySymbol.end())
      continue;
    SimVPIObjectAnchorOp array = parentIt->second;
    auto countIt = arrayElementCounts.find(array.getOperation());
    if (countIt == arrayElementCounts.end())
      continue;
    DenseI64ArrayAttr memberAttr = member.getMemberIndicesAttr();
    if (!memberAttr)
      return member.emitOpError(
          "array member must carry its exact source indices");
    ArrayRef<int64_t> indices = memberAttr.asArrayRef();
    uint64_t ordinal = 0;
    if (DenseI64ArrayAttr ranges = array.getIndexRangesAttr()) {
      ArrayRef<int64_t> bounds = ranges.asArrayRef();
      if (indices.size() * 2 != bounds.size())
        return member.emitOpError(
            "array member index rank does not match its parent");
      for (size_t dimension = 0; dimension != indices.size(); ++dimension) {
        int64_t left = bounds[dimension * 2];
        int64_t right = bounds[dimension * 2 + 1];
        if (indices[dimension] < std::min(left, right) ||
            indices[dimension] > std::max(left, right))
          return member.emitOpError(
              "array member index is outside its parent range");
        uint64_t extent = left >= right ? static_cast<uint64_t>(left) -
                                              static_cast<uint64_t>(right) + 1
                                        : static_cast<uint64_t>(right) -
                                              static_cast<uint64_t>(left) + 1;
        uint64_t coordinate =
            left >= right ? static_cast<uint64_t>(left) -
                                static_cast<uint64_t>(indices[dimension])
                          : static_cast<uint64_t>(indices[dimension]) -
                                static_cast<uint64_t>(left);
        ordinal = ordinal * extent + coordinate;
      }
    } else {
      auto &ordinals = sparseOrdinals[array.getOperation()];
      auto found =
          indices.size() == 1 ? ordinals.find(indices.front()) : ordinals.end();
      if (found == ordinals.end())
        return member.emitOpError(
            "generate-array member index is absent from its parent");
      ordinal = found->second;
    }
    if (ordinal >= countIt->second ||
        !arrayMemberOrdinals[array.getOperation()]
             .insert(static_cast<uint32_t>(ordinal))
             .second)
      return member.emitOpError(
          "duplicates a source coordinate in its VPI array parent");
  }
  for (const auto &[array, count] : arrayElementCounts)
    if (arrayMemberOrdinals[array].size() != count)
      return cast<SimVPIObjectAnchorOp>(array).emitOpError(
          "does not have exactly one child for every source coordinate");
  return success();
}

LogicalResult DesignVerifier::verifyDelegatedAnchors() {
  llvm::DenseSet<Attribute> delegatedAnchors;
  for (SimStorageDeclOp storage : storages) {
    auto delegated = sim::get<sim::metadata::VpiIdentityDelegated>(storage);
    if (!delegated)
      continue;
    SimVPIObjectAnchorOp anchor =
        symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(storage,
                                                                  delegated);
    if (!anchor ||
        anchor.getVpiKind() !=
            static_cast<uint32_t>(reflection::VPIObjectKind::NamedEventArray))
      return storage.emitOpError(
          "delegated VPI identity must reference a named-event-array anchor");
    if (storage.getScopeId() != anchor.getEnclosingScopeId() ||
        !storage.getHierarchicalName() ||
        *storage.getHierarchicalName() != anchor.getHierarchicalName())
      return storage.emitOpError(
          "delegated VPI identity disagrees with its anchor scope or name");
    SmallVector<int64_t> ranges;
    VPITypeSemanticsAttr semantic = storage.getVpiTypeAttr();
    while (semantic && semantic.getKind() == VPITypeKind::UnpackedArray) {
      llvm::append_range(ranges, semantic.getRange().asArrayRef());
      semantic = cast<VPITypeSemanticsAttr>(semantic.getChildren()[0]);
    }
    if (!semantic || semantic.getKind() != VPITypeKind::Event ||
        !anchor.getIndexRangesAttr() ||
        !llvm::equal(ranges, anchor.getIndexRangesAttr().asArrayRef()))
      return storage.emitOpError(
          "delegated VPI identity disagrees with its anchor array shape");
    if (!delegatedAnchors.insert(delegated).second)
      return storage.emitOpError(
          "multiple storages delegate the same public VPI identity");
  }
  return success();
}

LogicalResult DesignVerifier::verifyAnchors() {
  llvm::DenseMap<Attribute, llvm::DenseSet<uint64_t>> anchorOrdinals;
  llvm::DenseSet<std::pair<Attribute, Attribute>> clockingIONames;
  llvm::DenseMap<Attribute, SimVPIObjectAnchorOp> backedAnchors;
  DenseSet<uint64_t> writablePrimitiveActors;
  for (SimVPIObjectAnchorOp anchor : vpiAnchors) {
    if (auto id = get<metadata::VpiPrimitiveDelayCodeUnit>(anchor)) {
      auto unit = codeUnits.lookup(id.getUInt());
      if (!unit || unit.getCodeUnitKind() != EntryKind::Continuous ||
          unit.getScopeId() != anchor.getEnclosingScopeId() ||
          !writablePrimitiveActors.insert(id.getUInt()).second)
        return anchor.emitOpError(
            "primitive delay requires one exact continuous actor");
      if (get<metadata::VpiPrimitiveDelaySource>(unit) !=
          FlatSymbolRefAttr::get(anchor))
        return anchor.emitOpError(
            "primitive delay actor must refer back to its gate");
    }
    if (!scopeIds.count(anchor.getEnclosingScopeId()))
      return anchor.emitOpError("references an unknown enclosing scope ID");
    if (anchor.getIsCompilationUnitAttr() &&
        scopes.lookup(anchor.getEnclosingScopeId()).getParentAttr())
      return anchor.emitOpError("compilation unit must use the design root");
    if (anchor.getVpiKind() == uint32_t(reflection::VPIObjectKind::Attribute))
      continue; // The exact Attribute relation supplies the owner's ordinals.
    Attribute parent = anchor.getParentAttr();
    if (auto id = get<metadata::VpiStatementOwner>(anchor)) {
      auto statement = statements.lookup(id.getUInt());
      if (!statement ||
          statement.getVpiKind() !=
              uint32_t(reflection::VPIObjectKind::ExpectStmt) ||
          statement.getScopeId() != anchor.getEnclosingScopeId())
        return anchor.emitOpError("property specification requires an exact "
                                  "expect statement in the same instance");
      parent = id;
    }
    if (auto id = get<metadata::VpiStatementScope>(anchor)) {
      auto statement = statements.lookup(id.getUInt());
      if (!statement || !statement.getIsScope() ||
          statement.getScopeId() != anchor.getEnclosingScopeId())
        return anchor.emitOpError("statement scope requires a scope statement "
                                  "in the same instance");
    }
    if (!parent)
      parent = UnitAttr::get(design.getContext());
    if (!anchorOrdinals[parent].insert(anchor.getOwnerOrdinal()).second)
      return anchor.emitOpError(
          "duplicates an ordinal under the same lexical parent");
    if (anchor.getVpiKind() ==
            uint32_t(reflection::VPIObjectKind::ClockingIODecl) &&
        !clockingIONames.insert({parent, anchor.getDebugNameAttr()}).second)
      return anchor.emitOpError(
          "duplicates a clocking IO name in its owning block");

    VPIObjectBackingAttr backing = anchor.getBackingAttr();
    if (!backing)
      continue;
    Attribute key = ArrayAttr::get(
        design.getContext(),
        {IntegerAttr::get(IntegerType::get(design.getContext(), 32),
                          static_cast<uint32_t>(backing.getKind())),
         backing.getId() ? Attribute(backing.getId())
                         : Attribute(backing.getSymbol())});
    if (auto [it, inserted] = backedAnchors.try_emplace(key, anchor); !inserted)
      return anchor.emitOpError() << "duplicates physical backing used by "
                                  << it->second.getSymNameAttr();
    switch (backing.getKind()) {
    case VPIObjectBackingKind::Scope:
      if (!scopeIds.count(backing.getId().getValue().getZExtValue()))
        return anchor.emitOpError("references an unknown backing scope ID");
      if (backing.getId().getValue().getZExtValue() !=
          anchor.getEnclosingScopeId())
        return anchor.emitOpError(
            "backing scope must equal the anchor's enclosing scope");
      if (SimScopeDeclOp scope =
              scopes.lookup(backing.getId().getValue().getZExtValue());
          effectiveScopeVPIKind(scope) != anchor.getVpiKind())
        return anchor.emitOpError(
            "VPI anchor kind does not match its backing scope kind");
      if (SimScopeDeclOp scope =
              scopes.lookup(backing.getId().getValue().getZExtValue());
          scope.getHierarchicalNameAttr() != anchor.getHierarchicalNameAttr())
        return anchor.emitOpError(
            "backing scope hierarchy must equal the anchor hierarchy");
      break;
    case VPIObjectBackingKind::Class:
      break;
    case VPIObjectBackingKind::Storage: {
      auto storage =
          storagesById.lookup(backing.getId().getValue().getZExtValue());
      if (!storage)
        return anchor.emitOpError("references an unknown backing storage ID");
      if (anchor.getVpiKind() ==
          uint32_t(reflection::VPIObjectKind::NamedEvent)) {
        if (!isa<EventType>(storage.getType()) || !storage.getVpiTypeAttr() ||
            storage.getVpiTypeAttr().getKind() != VPITypeKind::Event)
          return anchor.emitOpError("backing named event requires exact event "
                                    "storage and VPI semantics");
        if (storage.getLifetime() == Lifetime::Automatic)
          return anchor.emitOpError(
              "backing named event requires static storage");
      } else {
        if (storage.getLifetime() != Lifetime::Design ||
            vpiKindForStorage(storage.getVpiTypeAttr()) !=
                anchor.getVpiKind() ||
            !storage.getDebugNameAttr() ||
            storage.getDebugNameAttr().getValue().empty() ||
            storage.getDebugNameAttr() != anchor.getDebugNameAttr())
          return anchor.emitOpError(
              "variable anchor requires matching design storage, VPI "
              "kind, and declaration name");
      }
      if (storage.getScopeId() != anchor.getEnclosingScopeId())
        return anchor.emitOpError(
            "backing storage scope must equal the anchor's enclosing scope");
      if (!storage.getHierarchicalName() ||
          *storage.getHierarchicalName() != anchor.getHierarchicalName())
        return anchor.emitOpError(
            "backing storage hierarchy must equal the anchor hierarchy");
      break;
    }
    case VPIObjectBackingKind::Net: {
      uint64_t id = backing.getId().getValue().getZExtValue();
      auto found = nets.find(id);
      if (found == nets.end())
        return anchor.emitOpError("references an unknown backing net ID");
      SimNetDeclOp net = found->second;
      if (anchor.getEnclosingScopeId() != net.getScopeId())
        return anchor.emitOpError(
            "backing net scope must equal the anchor's enclosing scope");
      if (!net.getHierarchicalName() ||
          *net.getHierarchicalName() != anchor.getHierarchicalName())
        return anchor.emitOpError(
            "backing net hierarchy must equal the anchor hierarchy");
      if (!net.getVpiTypeAttr())
        return anchor.emitOpError(
            "backing interconnect net requires VPI type semantics");
      if (!hasNetSubtype(net, 16)) // vpiInterconnect
        return anchor.emitOpError(
            "backing interconnect net requires vpiInterconnect subtype");
      break;
    }
    case VPIObjectBackingKind::CodeUnit: {
      if (!codeUnitIds.count(backing.getId().getValue().getZExtValue()))
        return anchor.emitOpError("references an unknown backing code-unit ID");
      SimCodeUnitDeclOp codeUnit =
          codeUnits.lookup(backing.getId().getValue().getZExtValue());
      if (codeUnit.getInternalAttr() || dpi::has<dpi::Import>(codeUnit) ||
          !isVPIVisibleEntryKind(codeUnit.getCodeUnitKind()))
        return anchor.emitOpError(
            "backing code unit must be a VPI-visible task or function");
      if (codeUnit.getScopeId() != anchor.getEnclosingScopeId())
        return anchor.emitOpError(
            "backing code-unit scope must equal the anchor's enclosing "
            "scope");
      if (codeUnit.getHierarchicalNameAttr() !=
          anchor.getHierarchicalNameAttr())
        return anchor.emitOpError(
            "backing code-unit hierarchy must equal the anchor hierarchy");
      if ((anchor.getVpiKind() ==
               static_cast<uint32_t>(reflection::VPIObjectKind::Task) &&
           codeUnit.getCodeUnitKind() != EntryKind::Task) ||
          (anchor.getVpiKind() ==
               static_cast<uint32_t>(reflection::VPIObjectKind::Function) &&
           codeUnit.getCodeUnitKind() != EntryKind::Function))
        return anchor.emitOpError(
            "VPI anchor kind does not match its backing code-unit kind");
      break;
    }
    }
  }
  llvm::DenseMap<Operation *, uint64_t> terminalInputCounts;
  for (auto [id, unit] : codeUnits)
    if (has<metadata::VpiPrimitiveDelaySource>(unit) &&
        !writablePrimitiveActors.contains(id))
      return unit.emitOpError("primitive delay source has no matching gate");
  if (failed(verifyVPIDelayCells(design)))
    return failure();
  for (auto terminal : vpiAnchors) {
    if (terminal.getVpiKind() !=
        static_cast<uint32_t>(reflection::VPIObjectKind::PrimTerm))
      continue;
    auto primitive = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
        terminal, terminal.getParentAttr());
    if (!primitive)
      continue; // The symbol verifier diagnoses the missing owner.
    auto properties = reflectionProperties(terminal);
    if (!properties)
      continue;
    auto &count = terminalInputCounts[primitive];
    for (Attribute attribute : properties.getProperties()) {
      auto property = cast<VPIPropertyAttr>(attribute);
      if (property.getSelector().getInt() == 20 &&
          cast<IntegerAttr>(property.getValue()).getInt() == 1)
        ++count;
    }
  }
  for (auto [owner, count] : terminalInputCounts)
    if (cast<SimVPIObjectAnchorOp>(owner).getPrimitiveInputCount() != count)
      return owner->emitOpError(
          "primitive input count must match its terminal directions");
  for (const auto &entry : anchorOrdinals) {
    for (uint64_t ordinal = 0; ordinal != entry.second.size(); ++ordinal)
      if (!entry.second.contains(ordinal))
        return design.emitOpError(
            "VPI anchor ordinals must be dense under each lexical parent");
  }

  for (SimVPIObjectAnchorOp anchor : vpiAnchors) {
    llvm::SmallPtrSet<Operation *, 8> path;
    for (Operation *cursor = anchor; cursor;) {
      if (!path.insert(cursor).second)
        return anchor.emitOpError("lexical parent relation contains a cycle");
      FlatSymbolRefAttr parent;
      if (auto object = dyn_cast<SimVPIObjectAnchorOp>(cursor))
        parent = object.getParentAttr();
      else if (isa<SimVPIClassParameterAssignDeclOp>(cursor))
        break; // Its lexical type owner has a separate acyclic inheritance
               // proof.
      else
        parent = cast<SimVPITypespecDeclOp>(cursor).getOwnerAttr();
      cursor =
          parent ? lookupVPILexicalOwner(cursor, parent, symbolTable) : nullptr;
    }
  }
  for (uint64_t id = 1; id <= classIds.size(); ++id)
    if (!classIds.count(id))
      return design.emitOpError()
             << "class IDs must be dense from one; missing " << id;
  return success();
}

} // namespace talos::sim
