//===- SimulationDesignVerifierTypes.cpp - Types and classes --------------===//
//
// DesignVerifier's phases for types: typespecs and the type references of
// declarations, class members, nettype aliases, VPI type semantics, enum
// constants, and classes.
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
#include "llvm/ADT/StringMap.h"

#include <optional>

using namespace mlir;

namespace talos::sim {

LogicalResult
DesignVerifier::verifyTypeReferences(Operation *owner,
                                     VPITypeSemanticsAttr semantic) {
  if (ArrayAttr aliases = semantic.getTypedefAliases()) {
    for (Attribute alias : aliases) {
      auto reference = cast<SymbolRefAttr>(alias);
      SimVPITypespecDeclOp target =
          symbolTable.lookupNearestSymbolFrom<SimVPITypespecDeclOp>(owner,
                                                                    reference);
      if (!target || target.getOrigin() != VPITypespecOrigin::Typedef)
        return owner->emitError()
               << "VPI typedef alias " << reference
               << " does not reference a typedef typespec declaration";
    }
  }
  if (semantic.getKind() == VPITypeKind::VirtualInterface &&
      !semantic.getSymbol())
    return owner->emitError(
        "VPI virtual-interface semantics require an exact typespec identity");
  if (semantic.getKind() == VPITypeKind::VirtualInterface) {
    SimVPITypespecDeclOp target =
        symbolTable.lookupNearestSymbolFrom<SimVPITypespecDeclOp>(
            owner, semantic.getSymbol());
    if (!target)
      return owner->emitError()
             << "VPI virtual-interface identity " << semantic.getSymbol()
             << " does not reference a typespec declaration";
    VPITypeSemanticsAttr targetType = target.getTargetType();
    if (target.getOrigin() != VPITypespecOrigin::Interface ||
        targetType.getKind() != VPITypeKind::VirtualInterface ||
        targetType.getName() != semantic.getName() ||
        targetType.getModport() != semantic.getModport())
      return owner->emitError()
             << "VPI virtual-interface identity " << semantic.getSymbol()
             << " references a different interface specialization";
  }
  if (semantic.getKind() == VPITypeKind::Class &&
      (!semantic.getSymbol() ||
       !classVPIIdentities.contains(FlatSymbolRefAttr::get(
           design.getContext(),
           semantic.getSymbol().getRootReference().getValue()))))
    return owner->emitError()
           << "VPI class semantics require a class-definition identity "
              "anchor for "
           << semantic.getSymbol();
  for (Attribute child : semantic.getChildren())
    if (failed(verifyTypeReferences(owner, cast<VPITypeSemanticsAttr>(child))))
      return failure();
  return success();
}

LogicalResult DesignVerifier::verifyTypespecs() {
  llvm::DenseMap<Attribute, SmallVector<SimVPITypespecDeclOp>>
      interfaceTypespecs;
  for (SimVPITypespecDeclOp typespec : typespecs) {
    VPITypeSemanticsAttr target = typespec.getTargetType();
    if (typespec.getOrigin() == VPITypespecOrigin::Interface &&
        target.getKind() == VPITypeKind::VirtualInterface) {
      Attribute specializationOwner = ArrayAttr::get(
          design.getContext(), {typespec.getOwnerAttr(), target.getName()});
      interfaceTypespecs[specializationOwner].push_back(typespec);
    }
    if (typespec.getOrigin() == VPITypespecOrigin::AnonymousEnum) {
      auto [entry, inserted] = anonymousEnumTypespecs.try_emplace(
          *typespec.getSourceTypeIdentity(), typespec);
      if (!inserted)
        return typespec.emitOpError(
            "duplicates an anonymous enum source type identity");
    }
  }
  for (const auto &entry : interfaceTypespecs) {
    llvm::SmallDenseSet<Attribute, 4> modports;
    bool hasBase = false;
    for (SimVPITypespecDeclOp typespec : entry.second) {
      StringAttr modport = typespec.getTargetType().getModport();
      if (!modports.insert(modport).second)
        return typespec.emitOpError(
            "duplicates an interface/modport typespec specialization");
      hasBase |= modport.getValue().empty();
    }
    if (!hasBase && llvm::any_of(entry.second, [](SimVPITypespecDeclOp op) {
          return !op.getTargetType().getModport().getValue().empty();
        }))
      return SimVPITypespecDeclOp(entry.second.front())
          .emitOpError(
              "modport typespec requires its parent interface typespec");
  }

  for (SimVPIObjectAnchorOp anchor : vpiAnchors) {
    VPIObjectBackingAttr backing = anchor.getBackingAttr();
    if (backing && backing.getKind() == VPIObjectBackingKind::Class &&
        backing.getSymbol())
      classVPIIdentities[backing.getSymbol()] = anchor;
  }

  llvm::DenseSet<Attribute> usedLexicalTypes;
  for (auto clause : lexicalExtends) {
    if (!classExtendsByOwner.try_emplace(clause.getOwnerAttr(), clause).second)
      return clause.emitOpError("duplicates a class extends occurrence");
    if (auto type = clause.getBaseTypespecAttr())
      if (!usedLexicalTypes.insert(type).second)
        return clause.emitOpError("duplicates a lexical class type occurrence");
  }
  for (auto type : lexicalClassTypes) {
    if (!usedLexicalTypes.contains(
            FlatSymbolRefAttr::get(type.getSymNameAttr())))
      return type.emitOpError(
          "lexical class type requires its exact extends occurrence");
    llvm::DenseSet<Attribute> ancestors;
    Attribute owner = type.getOwnerAttr();
    while (auto clause = classExtendsByOwner.lookup(owner)) {
      if (!ancestors.insert(owner).second)
        return type.emitOpError("source class inheritance contains a cycle");
      if (!clause.getBaseTypespecAttr())
        break;
      auto base =
          symbolTable.lookupNearestSymbolFrom<SimVPILexicalClassTypespecDeclOp>(
              clause, clause.getBaseTypespecAttr());
      if (!base)
        return clause.emitOpError("references an unknown lexical class type");
      owner = base.getDefinitionAttr();
    }
    SmallVector<SimVPIObjectAnchorOp> formals;
    if (!type.getUnavailableParametersAttr())
      for (auto anchor : vpiAnchors) {
        using Kind = reflection::VPIObjectKind;
        if (anchor.getParentAttr() != type.getDefinitionAttr() ||
            (anchor.getVpiKind() != static_cast<uint32_t>(Kind::Parameter) &&
             anchor.getVpiKind() != static_cast<uint32_t>(Kind::TypeParameter)))
          continue;
        bool local = false;
        if (auto properties = reflectionProperties(anchor))
          for (Attribute attribute : properties.getProperties()) {
            auto property = cast<VPIPropertyAttr>(attribute);
            if (property.getSelector().getValue().getZExtValue() == 70)
              local = cast<BoolAttr>(property.getValue()).getValue();
          }
        if (!local)
          formals.push_back(anchor);
      }
    llvm::sort(formals, [](auto left, auto right) {
      return left.getOwnerOrdinal() < right.getOwnerOrdinal();
    });
    SmallVector<SimVPIClassParameterAssignDeclOp> assignments;
    for (auto assignment : lexicalClassAssignments)
      if (assignment.getOwnerAttr() ==
          FlatSymbolRefAttr::get(type.getSymNameAttr()))
        assignments.push_back(assignment);
    llvm::sort(assignments, [](auto left, auto right) {
      return left.getOrdinal() < right.getOrdinal();
    });
    if (assignments.size() != formals.size())
      return type.emitOpError("class actual assignments must cover every "
                              "non-local base parameter");
    for (auto [ordinal, assignment] : llvm::enumerate(assignments))
      if (assignment.getOrdinal() != ordinal ||
          assignment.getParameterAttr() !=
              FlatSymbolRefAttr::get(formals[ordinal].getSymNameAttr()))
        return assignment.emitOpError("class assignments must preserve dense "
                                      "parameter declaration order");
  }

  llvm::DenseSet<std::pair<Attribute, Attribute>> typedefNames;
  for (SimVPITypespecDeclOp typespec : typespecs)
    if (typespec.getOrigin() == VPITypespecOrigin::Typedef)
      if (!typedefNames
               .insert({typespec.getOwnerAttr()
                            ? Attribute(typespec.getOwnerAttr())
                            : Attribute(typespec.getStatementScopeIdAttr()),
                        typespec.getDebugNameAttr()})
               .second)
        return typespec.emitOpError(
            "duplicates a typedef name in its lexical owner");
  for (SimVPIUnresolvedTypeAliasDeclOp alias : unresolvedAliases)
    if (!typedefNames.insert({alias.getOwnerAttr(), alias.getDebugNameAttr()})
             .second)
      return alias.emitOpError(
          "duplicates a typedef name in its lexical owner");

  llvm::SmallDenseSet<Attribute, 8> builtinClassTypes;
  for (SimVPITypespecDeclOp typespec : typespecs) {
    if (typespec.getOrigin() == VPITypespecOrigin::BuiltinClass &&
        !builtinClassTypes.insert(typespec.getTargetType()).second)
      return typespec.emitOpError("duplicates a canonical builtin class type");
    if (typespec.getOrigin() != VPITypespecOrigin::ClassSpecialization)
      continue;
    Attribute symbol = typespec.getTargetType().getSymbol();
    if (!classSpecializations.insert(symbol).second)
      return typespec.emitOpError(
          "duplicates a canonical class specialization");
    auto owner = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
        typespec, typespec.getOwnerAttr());
    auto [existing, inserted] = classVPIIdentities.try_emplace(symbol, owner);
    if (!inserted && existing->second != owner)
      return typespec.emitOpError(
          "class specialization owner disagrees with the class-backed anchor");
  }

  for (SimVPITypespecDeclOp typespec : typespecs)
    if (failed(verifyTypeReferences(typespec, typespec.getTargetType())))
      return failure();
  for (SimVPINettypeDeclOp nettype : nettypes)
    if (failed(verifyTypeReferences(nettype, nettype.getTargetType())))
      return failure();
  return success();
}

LogicalResult DesignVerifier::verifyClassMembers() {
  DenseSet<std::pair<Attribute, Attribute>> classMemberIdentities;
  DenseSet<std::pair<Attribute, Attribute>> classMethodIdentities;
  for (SimVPIObjectAnchorOp anchor : vpiAnchors) {
    if (!anchor.getClassMethodAttr())
      continue;
    if (!classMethodIdentities
             .insert({anchor.getParentAttr(), anchor.getClassMethodAttr()})
             .second)
      return anchor.emitOpError("duplicates a class method in the same owner");
    auto method = symbolTable.lookupNearestSymbolFrom<SimClassMethodDeclOp>(
        anchor, anchor.getClassMethodAttr());
    Operation *owner = anchor.getParentAttr()
                           ? symbolTable.lookupNearestSymbolFrom(
                                 anchor, anchor.getParentAttr())
                           : nullptr;
    if (!method || !classSpecializations.contains(method.getOwnerAttr()))
      return anchor.emitOpError(
          "class method requires a canonical class specialization");
    if (auto lexical = dyn_cast_or_null<SimVPIObjectAnchorOp>(owner);
        lexical && classVPIIdentities.lookup(method.getOwnerAttr()) != lexical)
      return anchor.emitOpError(
          "lexical owner does not define the method's class");
  }
  llvm::DenseSet<std::pair<Attribute, Attribute>> classPropertyNames;
  for (SimVPIClassMemberDeclOp member : classMembers) {
    if (!classPropertyNames
             .insert({member.getOwnerAttr(), member.getDebugNameAttr()})
             .second)
      return member.emitOpError(
          "duplicates a property name in the same class owner");
    if (!scopes.contains(member.getScopeId()))
      return member.emitOpError("references an unknown enclosing scope");
    if (failed(verifyTypeReferences(member, member.getVpiType())))
      return failure();
    if (!member.getFieldAttr())
      continue;
    auto field = symbolTable.lookupNearestSymbolFrom<SimClassFieldDeclOp>(
        member, member.getFieldAttr());
    Operation *owner =
        symbolTable.lookupNearestSymbolFrom(member, member.getOwnerAttr());
    if (!classMemberIdentities
             .insert({member.getOwnerAttr(), member.getFieldAttr()})
             .second)
      return member.emitOpError("duplicates a class field in the same owner");
    if (!scopes.contains(member.getScopeId()))
      return member.emitOpError("references an unknown enclosing scope");
    if (!classSpecializations.contains(field.getOwnerAttr()))
      return member.emitOpError(
          "class field requires a canonical class specialization");
    if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(owner);
        anchor && classVPIIdentities.lookup(field.getOwnerAttr()) != anchor)
      return member.emitOpError(
          "lexical owner does not define the field's class");
    if (auto storageID = member.getStaticStorage()) {
      auto storage = storagesById.lookup(*storageID);
      if (!storage || storage.getType() != field.getType())
        return member.emitOpError(
            "static storage must exist and match the class field type");
    }
    if (failed(verifyTypeReferences(member, member.getVpiType())))
      return failure();
  }
  return success();
}

LogicalResult DesignVerifier::verifyNettypeAliases() {
  // Validate the whole direct-alias forest once. Memoizing completed paths
  // keeps a long legal alias chain linear rather than retraversing every
  // suffix from every declaration.
  llvm::DenseMap<Operation *, uint8_t> nettypeAliasState;
  std::function<LogicalResult(SimVPINettypeDeclOp)> verifyNettypeAlias =
      [&](SimVPINettypeDeclOp nettype) -> LogicalResult {
    uint8_t &state = nettypeAliasState[nettype];
    if (state == 2)
      return success();
    if (state == 1)
      return nettype.emitOpError("direct nettype aliases contain a cycle");
    state = 1;
    if (FlatSymbolRefAttr alias = nettype.getDirectAliasAttr()) {
      SimVPINettypeDeclOp target =
          symbolTable.lookupNearestSymbolFrom<SimVPINettypeDeclOp>(nettype,
                                                                   alias);
      if (target && failed(verifyNettypeAlias(target)))
        return failure();
    }
    state = 2;
    return success();
  };
  for (SimVPINettypeDeclOp nettype : nettypes)
    if (failed(verifyNettypeAlias(nettype)))
      return failure();
  return success();
}

LogicalResult DesignVerifier::verifyTypeSemantics() {
  DenseSet<uint64_t> boxTypeIDs;

  for (Operation &op : design.getBody().front()) {
    VPITypeSemanticsAttr semantic;
    if (auto descriptor = dyn_cast<SimVPIBoxTypeDeclOp>(op)) {
      if (!boxTypeIDs.insert(descriptor.getId()).second)
        return descriptor.emitOpError("duplicates a box type ID");
      semantic = descriptor.getVpiType();
    } else if (auto storage = dyn_cast<SimStorageDeclOp>(op))
      semantic = storage.getVpiTypeAttr();
    else if (auto net = dyn_cast<SimNetDeclOp>(op))
      semantic = net.getVpiTypeAttr();
    else if (auto identity = dyn_cast<SimVPINetIdentityDeclOp>(op))
      semantic = identity.getVpiTypeAttr();
    else if (auto port = dyn_cast<SimPortDeclOp>(op))
      semantic = port.getVpiTypeAttr();
    else if (auto specialization =
                 dyn_cast<SimVPIDefinitionMemberSpecializationOp>(op))
      semantic = specialization.getEffectiveTypeAttr();
    else if (auto member = dyn_cast<SimVPIClassMemberDeclOp>(op))
      semantic = member.getVpiType();
    else if (auto local = dyn_cast<SimVPILocalDeclOp>(op))
      semantic = local.getVpiType();
    else if (auto anchor = dyn_cast<SimVPIObjectAnchorOp>(op))
      semantic = anchor.getVpiTypeAttr();
    if (!semantic)
      continue;
    if (failed(verifyTypeReferences(&op, semantic)))
      return failure();
    if (semantic.getKind() == VPITypeKind::Enum &&
        !semantic.getTypedefAliases()) {
      IntegerAttr identity = get<metadata::VpiSourceTypeIdentity>(&op);
      if (!identity)
        return op.emitError(
            "anonymous enum VPI value requires an exact source type "
            "identity");
      if (!anonymousEnumTypespecs.contains(identity.getValue().getZExtValue()))
        return op.emitError(
            "anonymous enum VPI value has no matching typespec identity");
    }
  }
  return success();
}

LogicalResult DesignVerifier::verifyEnumConstants() {
  llvm::DenseMap<Attribute, llvm::DenseSet<uint64_t>> enumOrdinals;
  for (SimVPIEnumConstDeclOp enumConstant : enumConstants) {
    Attribute key = enumConstant.getEnumTypespecAttr();
    auto &ordinals = enumOrdinals[key];
    if (!ordinals.insert(enumConstant.getOrdinal()).second)
      return enumConstant.emitOpError(
          "duplicates an ordinal in the same enum typespec");
  }
  for (const auto &entry : enumOrdinals)
    for (uint64_t ordinal = 0; ordinal != entry.second.size(); ++ordinal)
      if (!entry.second.contains(ordinal))
        return design.emitOpError(
            "VPI enum-constant ordinals must be dense declaration order");
  return success();
}

LogicalResult DesignVerifier::verifyClasses() {
  llvm::StringMap<SimFuncOp> functionsByName;
  for (SimFuncOp function : functions)
    functionsByName[function.getSymName()] = function;
  llvm::StringMap<llvm::DenseSet<uint64_t>> fieldOrdinals, methodSlots,
      interfaceMethodOrdinals;
  for (Operation &op : design.getBody().front()) {
    if (auto classDecl = dyn_cast<SimClassDeclOp>(op)) {
      if (auto base = classDecl.getBase()) {
        auto found = classes.find(*base);
        if (found == classes.end())
          return classDecl.emitOpError("references an unknown base class");
        if (found->second.getIsInterface())
          return classDecl.emitOpError("cannot extend an interface class");
        if (found->second.getIsFinal())
          return classDecl.emitOpError("cannot extend a final class");
      }
      if (ArrayAttr interfaces = classDecl.getInterfacesAttr()) {
        for (Attribute attribute : interfaces) {
          auto reference = cast<FlatSymbolRefAttr>(attribute);
          auto found = classes.find(reference.getValue());
          if (found == classes.end() || !found->second.getIsInterface())
            return classDecl.emitOpError(
                "implements list references a non-interface class");
        }
      }
    } else if (auto field = dyn_cast<SimClassFieldDeclOp>(op)) {
      if (!fieldOrdinals[field.getOwner()].insert(field.getOrdinal()).second)
        return field.emitOpError(
            "owner class contains a duplicate direct-property ordinal");
    } else if (auto method = dyn_cast<SimClassMethodDeclOp>(op)) {
      if (method.getSlot() && *method.getSlot() != interfaceDispatchSlot &&
          !methodSlots[method.getOwner()].insert(*method.getSlot()).second)
        return method.emitOpError(
            "owner class contains a duplicate virtual-method slot");
      if (method.getInterfaceOrdinalAttr() &&
          !interfaceMethodOrdinals[method.getOwner()]
               .insert(*method.getInterfaceOrdinal())
               .second)
        return method.emitOpError(
            "owner interface contains a duplicate method ordinal");
      if (auto implementation = method.getImplementation()) {
        auto found = functionsByName.find(*implementation);
        if (found == functionsByName.end() ||
            found->second.getFunctionType() != method.getFunctionType())
          return method.emitOpError(
              "implementation is missing or has an incompatible signature");
        EntryKind expected =
            method.getIsTask() ? EntryKind::Task : EntryKind::Function;
        if (found->second.getEntryKind() != expected)
          return method.emitOpError(
              "implementation entry kind does not match the method kind");
      }
    }
  }
  // Memoize completed paths rather than retracing every ancestor chain or
  // shared interface diamond at each declaration. Both checks are iterative
  // and visit each vertex and direct inheritance edge once.
  llvm::DenseMap<Operation *, uint8_t> baseState, interfaceState;
  for (Operation &op : design.getBody().front()) {
    auto root = dyn_cast<SimClassDeclOp>(op);
    if (!root || baseState.lookup(root) == 2)
      continue;
    SmallVector<SimClassDeclOp, 16> path;
    SimClassDeclOp current = root;
    while (current && !baseState.lookup(current)) {
      baseState[current] = 1;
      path.push_back(current);
      auto base = current.getBase();
      current = base ? classes.lookup(*base) : SimClassDeclOp{};
    }
    if (current && baseState.lookup(current) == 1)
      return root.emitOpError("class inheritance contains a cycle");
    for (auto declaration : path)
      baseState[declaration] = 2;
  }
  struct InterfaceFrame {
    SimClassDeclOp declaration;
    ArrayAttr parents;
    size_t next = 0;
  };
  for (Operation &op : design.getBody().front()) {
    auto root = dyn_cast<SimClassDeclOp>(op);
    if (!root || !root.getIsInterface() || interfaceState.lookup(root) == 2)
      continue;
    interfaceState[root] = 1;
    SmallVector<InterfaceFrame, 16> pending{{root, root.getInterfacesAttr()}};
    while (!pending.empty()) {
      auto &frame = pending.back();
      if (!frame.parents || frame.next == frame.parents.size()) {
        interfaceState[frame.declaration] = 2;
        pending.pop_back();
        continue;
      }
      auto reference = cast<FlatSymbolRefAttr>(frame.parents[frame.next++]);
      auto parent = classes.lookup(reference.getValue());
      uint8_t state = interfaceState.lookup(parent);
      if (state == 1)
        return root.emitOpError("interface inheritance contains a cycle");
      if (!state) {
        interfaceState[parent] = 1;
        pending.push_back({parent, parent.getInterfacesAttr()});
      }
    }
  }
  for (auto &entry : interfaceMethodOrdinals)
    for (uint64_t ordinal = 0; ordinal != entry.second.size(); ++ordinal)
      if (!entry.second.count(ordinal))
        return design.emitOpError()
               << "interface " << entry.first()
               << " contains a non-dense method ordinal set";
  return success();
}

} // namespace talos::sim
