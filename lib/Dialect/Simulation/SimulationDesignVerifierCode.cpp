//===- SimulationDesignVerifierCode.cpp - Procedural code -----------------===//
//
// DesignVerifier's phases for procedural code: VPI locals, class dispatch
// calls, code-unit bindings, calls, thread origins, statements and their
// relations, and executable functions' descriptors.
//
//===----------------------------------------------------------------------===//

#include "SimulationDesignVerifier.h"

#include "SimulationVerifiers.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/DesignReflection.h"

#include "mlir/IR/BuiltinTypes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Transforms/InliningUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <tuple>

using namespace mlir;

namespace talos::sim {

/// Whether an array element of this kind is one more dimension that a foreach
/// loop may index: a type that is equivalent to a simple bit vector (IEEE
/// 1800-2023 12.7.3, 20.7).
static bool isVectorElement(VPITypeKind kind) {
  switch (kind) {
  case VPITypeKind::Byte:
  case VPITypeKind::ShortInt:
  case VPITypeKind::Int:
  case VPITypeKind::LongInt:
  case VPITypeKind::Integer:
  case VPITypeKind::Time:
  case VPITypeKind::Enum:
  case VPITypeKind::PackedStruct:
  case VPITypeKind::PackedUnion:
    return true;
  default:
    return false;
  }
}

LogicalResult DesignVerifier::verifyLocals() {
  llvm::DenseMap<std::pair<uint64_t, uint64_t>, SmallVector<uint32_t>>
      localOrdinals, sourceLocalOrdinals;
  llvm::DenseSet<std::pair<Operation *, Attribute>> localNames;
  for (SimVPILocalDeclOp local : vpiLocals) {
    auto owner = codeUnits.lookup(local.getCodeUnitId());
    if (!owner || owner.getScopeId() != local.getScopeId())
      return local.emitOpError(
          "owner must name a code unit in its physical scope");
    Operation *scope = owner;
    if (auto statementID = local.getStatementScopeId()) {
      auto statement = statements.lookup(*statementID);
      if (!statement || !statement.getIsScope() ||
          statement.getCodeUnitId() != local.getCodeUnitId())
        return local.emitOpError(
            "statement scope must belong to the exact lexical code unit");
      scope = statement;
    } else if (owner.getCodeUnitKind() != EntryKind::Task &&
               owner.getCodeUnitKind() != EntryKind::Function) {
      return local.emitOpError(
          "local without a statement scope requires a task or function owner");
    }
    if (!localNames.insert({scope, local.getDebugNameAttr()}).second)
      return local.emitOpError(
          "duplicates a declaration name in the same procedural scope");
    if (failed(verifyTypeReferences(local, local.getVpiType())))
      return failure();
    localOrdinals[{local.getCodeUnitId(),
                   local.getStatementScopeId().value_or(0)}]
        .push_back(local.getOrdinal());
    if (auto ordinal = local.getSourceOrdinalAttr();
        ordinal && ordinal.getValue().isNegative())
      return local.emitOpError("source ordinal must be nonnegative");
    sourceLocalOrdinals[{local.getCodeUnitId(),
                         local.getStatementScopeId().value_or(0)}]
        .push_back(local.getSourceOrdinal().value_or(local.getOrdinal()));
  }
  llvm::DenseSet<uint64_t> foreachStatements;
  llvm::DenseSet<Operation *> foreachIndices;
  for (auto declaration : foreachDeclarations) {
    auto statement = statements.lookup(declaration.getStatementId());
    if (!statement ||
        statement.getVpiKind() !=
            static_cast<uint32_t>(reflection::VPIObjectKind::ForeachStmt) ||
        !statement.getIsScope() || !statement.getCodeUnitId() ||
        !foreachStatements.insert(declaration.getStatementId()).second)
      return declaration.emitOpError(
          "requires one exact retained foreach statement");
    VPITypeSemanticsAttr semantic;
    if (declaration.getCollection().getKind() == VPIObjectRefKind::Storage) {
      auto storage = storagesById.lookup(
          declaration.getCollection().getId().getValue().getZExtValue());
      if (storage)
        semantic = storage.getVpiTypeAttr();
    } else if (auto local =
                   symbolTable.lookupNearestSymbolFrom<SimVPILocalDeclOp>(
                       declaration, declaration.getCollection().getSymbol())) {
      semantic = local.getVpiType();
    }
    uint64_t dimensions = 0;
    auto element = semantic;
    while (element && (element.getKind() == VPITypeKind::UnpackedArray ||
                       element.getKind() == VPITypeKind::PackedArray)) {
      if (!element.getRange() || !element.getChildren() ||
          element.getChildren().size() != 1)
        break;
      ++dimensions;
      element = cast<VPITypeSemanticsAttr>(element.getChildren()[0]);
    }
    if (dimensions && element && isVectorElement(element.getKind()))
      ++dimensions;
    const uint32_t collectionKind =
        semantic ? vpiKindForClassMember(semantic) : 0;
    if (!dimensions || declaration.getLoopVariables().size() > dimensions ||
        (collectionKind !=
             static_cast<uint32_t>(reflection::VPIObjectKind::RegArray) &&
         collectionKind !=
             static_cast<uint32_t>(reflection::VPIObjectKind::PackedArrayVar) &&
         collectionKind !=
             static_cast<uint32_t>(reflection::VPIObjectKind::BitVar) &&
         collectionKind !=
             static_cast<uint32_t>(reflection::VPIObjectKind::Reg)))
      return declaration.emitOpError(
          "collection must prove all retained fixed-array dimensions");
    for (Attribute index : declaration.getLoopVariables()) {
      auto reference = dyn_cast<FlatSymbolRefAttr>(index);
      if (!reference)
        continue;
      auto local = symbolTable.lookupNearestSymbolFrom<SimVPILocalDeclOp>(
          declaration, reference);
      if (!local || local.getStatementScopeId() != statement.getId() ||
          local.getCodeUnitId() != statement.getCodeUnitId() ||
          local.getScopeId() != statement.getScopeId() ||
          local.getVpiType().getKind() != VPITypeKind::Int ||
          !foreachIndices.insert(local).second)
        return declaration.emitOpError(
            "index must be a unique int declaration of this foreach scope");
    }
  }
  for (auto local : vpiLocals)
    if (local.getStatementScopeId() &&
        foreachStatements.contains(*local.getStatementScopeId()) &&
        !foreachIndices.contains(local))
      return local.emitOpError(
          "foreach local declaration is absent from its index list");
  llvm::DenseSet<uint64_t> staticLocalStorage;
  for (auto binding : staticLocals) {
    auto storage = storagesById.lookup(binding.getStorageId());
    auto owner = codeUnits.lookup(binding.getCodeUnitId());
    if (!storage || storage.getLifetime() == Lifetime::Automatic || !owner ||
        owner.getInternal() || storage.getScopeId() != owner.getScopeId())
      return binding.emitOpError("requires static storage in the exact source "
                                 "code unit's physical scope");
    if (sim::has<metadata::VpiIdentityDelegated>(storage) ||
        llvm::any_of(classMembers, [&](auto member) {
          return member.getStaticStorage() == binding.getStorageId();
        }))
      return binding.emitOpError(
          "delegated storage retains its canonical owner");
    if (!storage.getVpiTypeAttr() ||
        !reflection::vpiObjectSetContains(
            reflection::VPIObjectSetID::DataVariableObjects,
            vpiKindForStorage(storage.getVpiTypeAttr())))
      return binding.emitOpError("requires a reflected data variable");
    Operation *scope = owner;
    if (auto id = binding.getStatementScopeId()) {
      auto statement = statements.lookup(*id);
      if (!statement || !statement.getIsScope() ||
          statement.getCodeUnitId() != binding.getCodeUnitId())
        return binding.emitOpError(
            "statement scope must belong to the exact lexical code unit");
      scope = statement;
    } else if (owner.getCodeUnitKind() != EntryKind::Task &&
               owner.getCodeUnitKind() != EntryKind::Function) {
      return binding.emitOpError("static local without a statement scope "
                                 "requires a task or function owner");
    }
    if (!staticLocalStorage.insert(binding.getStorageId()).second)
      return binding.emitOpError("duplicates a static local storage binding");
    auto name = storage.getDebugNameAttr();
    if (!name || name.getValue().empty() || name.getValue().contains('\0') ||
        !localNames.insert({scope, name}).second)
      return binding.emitOpError("requires a unique exact declaration name");
    sourceLocalOrdinals[{binding.getCodeUnitId(),
                         binding.getStatementScopeId().value_or(0)}]
        .push_back(binding.getOrdinal());
  }
  for (auto &entry : sourceLocalOrdinals) {
    llvm::sort(entry.second);
    for (auto [index, ordinal] : llvm::enumerate(entry.second))
      if (index != ordinal)
        return design.emitOpError(
            "procedural source declaration ordinals must be dense "
            "and unique within each scope");
  }
  for (auto &entry : localOrdinals) {
    llvm::sort(entry.second);
    for (auto [index, ordinal] : llvm::enumerate(entry.second))
      if (index != ordinal)
        return design.emitOpError(
            "VPI local declaration ordinals must be dense and "
            "unique within each scope");
  }
  return success();
}

LogicalResult DesignVerifier::verifyClassDispatchCalls() {
  if (design.getOperation()
          ->walk([&](Operation *operation) -> WalkResult {
            auto source = get<metadata::VpiCallSite>(operation);
            if (!source)
              return WalkResult::advance();
            auto contract = vpiClassDispatchCalls.find(source);
            if (contract == vpiClassDispatchCalls.end())
              return WalkResult::advance();
            Value receiver;
            FlatSymbolRefAttr method;
            if (auto call = dyn_cast<SimClassVirtualCallOp>(operation)) {
              receiver = call.getReceiver();
              method = call.getMethodAttr();
            } else if (auto call =
                           dyn_cast<SimClassVirtualTaskCallOp>(operation)) {
              receiver = call.getReceiver();
              method = call.getMethodAttr();
            } else {
              // Devirtualized executable calls retain the original indirect
              // source contract; their direct callee is checked independently.
              return WalkResult::advance();
            }
            if (receiver.getType() != contract->second.getReceiverType() ||
                method != contract->second.getMethodAttr()) {
              operation->emitOpError("executable dispatch disagrees with its "
                                     "VPI class call contract");
              return WalkResult::interrupt();
            }
            return WalkResult::advance();
          })
          .wasInterrupted())
    return failure();
  return success();
}

LogicalResult DesignVerifier::verifyCodeUnitBindings() {
  llvm::DenseSet<uint64_t> boundCodeUnitScopes;
  llvm::DenseSet<Operation *> boundSourceScopes;
  for (SimVPICodeUnitScopeBindingOp binding : codeUnitScopes) {
    auto unit = codeUnits.lookup(binding.getCodeUnitId());
    auto source = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
        binding, binding.getSourceAttr());
    if (!unit || isVPIVisibleCodeUnit(unit) || !vpiCallableSourceKind(unit))
      return binding.emitOpError(
          "requires an internal task/function code unit");
    if (!source)
      return binding.emitOpError("source must name a callable anchor");
    uint32_t expected =
        static_cast<uint32_t>(vpiCallableSourceKind(unit) == EntryKind::Task
                                  ? reflection::VPIObjectKind::Task
                                  : reflection::VPIObjectKind::Function);
    if (source.getVpiKind() != expected ||
        source.getEnclosingScopeId() != unit.getScopeId() ||
        source.getHierarchicalName() != unit.getHierarchicalName())
      return binding.emitOpError("source callable kind, physical scope, and "
                                 "hierarchy must match its code unit");
    if (!boundCodeUnitScopes.insert(binding.getCodeUnitId()).second ||
        !boundSourceScopes.insert(source).second)
      return binding.emitOpError(
          "duplicates a code-unit or source scope binding");
  }

  for (SimVPIInitializerBindingOp binding : initializerBindings) {
    auto unit = codeUnits.lookup(binding.getCodeUnitId());
    auto storage = storagesById.lookup(binding.getStorageId());
    if (!unit || !unit.getInternal() ||
        unit.getCodeUnitKind() != EntryKind::Function ||
        boundCodeUnitScopes.contains(binding.getCodeUnitId()))
      return binding.emitOpError("initializer requires an internal function "
                                 "without a callable source scope");
    if (!storage || storage.getLifetime() == Lifetime::Automatic ||
        storage.getScopeId() != unit.getScopeId())
      return binding.emitOpError(
          "initializer requires static storage in its exact physical scope");
    if (!initializerUnits.insert(binding.getCodeUnitId()).second ||
        !initializedStorages.insert(binding.getStorageId()).second)
      return binding.emitOpError(
          "duplicates an initializer or source storage binding");
  }
  return success();
}

LogicalResult DesignVerifier::verifyCalls() {
  llvm::DenseSet<uint64_t> callStatementAliases;
  llvm::DenseSet<uint32_t> userTaskSlots;
  for (SimVPICallDeclOp call : vpiCalls) {
    if (auto slot = call.getUserTaskSlot();
        slot && !userTaskSlots.insert(*slot).second)
      return call.emitOpError("duplicates a user system task slot");
    auto owner = codeUnits.lookup(call.getCodeUnitId());
    if (!owner || owner.getScopeId() != call.getScopeId())
      return call.emitOpError(
          "owner must name a code unit in its physical scope");
    if (initializerUnits.contains(call.getCodeUnitId()) &&
        (call.getStatementId() || call.getEnclosingStatementId()))
      return call.emitOpError("a nonprocedural initializer call cannot name a "
                              "procedural statement");
    auto checkStatement = [&](uint64_t id) -> SimStatementDeclOp {
      auto statement = statements.lookup(id);
      return statement && statement.getCodeUnitId() &&
                     *statement.getCodeUnitId() == call.getCodeUnitId() &&
                     statement.getScopeId() == call.getScopeId()
                 ? statement
                 : SimStatementDeclOp{};
    };
    if (auto id = call.getStatementId()) {
      auto statement = checkStatement(*id);
      if (!statement || statement.getVpiKind() != call.getVpiKind())
        return call.emitOpError(
            "statement alias must name the same call kind and owner");
      if (!callStatementAliases.insert(*id).second)
        return call.emitOpError("duplicates a source call statement identity");
    }
    if (auto id = call.getEnclosingStatementId(); id && !checkStatement(*id))
      return call.emitOpError(
          "enclosing statement must have the same lexical owner");
    if (auto id = call.getCalleeCodeUnitId()) {
      auto callee = codeUnits.lookup(*id);
      using Kind = reflection::VPIObjectKind;
      bool task =
          call.getVpiKind() == static_cast<uint32_t>(Kind::TaskCall) ||
          call.getVpiKind() == static_cast<uint32_t>(Kind::MethodTaskCall);
      if (vpiCallableSourceKind(callee) !=
          (task ? EntryKind::Task : EntryKind::Function))
        return call.emitOpError(
            "callee must name the corresponding task/function declaration");
    }
  }

  // The runtime binds slots densely, in call-site order (36.9.1).
  for (uint32_t slot : userTaskSlots)
    if (slot >= userTaskSlots.size())
      return design.emitOpError("user system task slots must be dense");
  if (design
          .walk([&](SimVPIUserSystemTaskOp task) {
            if (userTaskSlots.contains(task.getSlot()))
              return WalkResult::advance();
            task.emitOpError("requires a user system task call site");
            return WalkResult::interrupt();
          })
          .wasInterrupted())
    return failure();
  return success();
}

LogicalResult DesignVerifier::verifyThreadOrigins() {
  llvm::DenseSet<uint64_t> threadOriginCodeUnits;
  const auto *originEdge = reflection::findVPITraversal(
      static_cast<uint32_t>(reflection::VPIObjectKind::Thread),
      static_cast<uint32_t>(reflection::VPIRelationKind::OriginRel),
      reflection::VPITraversalMode::Handle);

  for (SimVPIThreadOriginBindingOp binding : threadOrigins) {
    auto codeUnit = codeUnits.find(binding.getCodeUnitId());
    auto statement = statements.find(binding.getStatementId());
    if (codeUnit == codeUnits.end())
      return binding.emitOpError("references an unknown code-unit ID");
    if (statement == statements.end() || !statement->second.getCodeUnitId())
      return binding.emitOpError(
          "origin must name an existing behavioral statement");
    if (!threadOriginCodeUnits.insert(binding.getCodeUnitId()).second)
      return binding.emitOpError(
          "duplicates a thread-origin code-unit binding");
    if (statement->second.getScopeId() != codeUnit->second.getScopeId())
      return binding.emitOpError(
          "origin and code unit must have the same scope");
    if (*statement->second.getCodeUnitId() != binding.getCodeUnitId() &&
        isVPIVisibleCodeUnit(codeUnit->second))
      return binding.emitOpError(
          "only an internal code unit may reference another owner's statement");
    if (!originEdge || !reflection::vpiObjectSetContains(
                           originEdge->targets, statement->second.getVpiKind()))
      return binding.emitOpError("statement is not a legal thread origin");
  }
  return success();
}

LogicalResult DesignVerifier::verifyStatements() {
  llvm::DenseMap<uint64_t, uint8_t> statementSiteMasks;
  for (SimStatementSiteDeclOp site : statementSites) {
    auto statement = statements.find(site.getStatementId());
    if (statement == statements.end())
      return site.emitOpError("references an unknown statement ID");
    if (site.getPhase() > UINT16_MAX)
      return site.emitOpError("callback phase exceeds the reflection encoding");
    auto phase = static_cast<reflection::VPIStatementCallbackPhase>(
        static_cast<uint16_t>(site.getPhase()));
    if (!reflection::isVPIStatementCallbackPhase(statement->second.getVpiKind(),
                                                 phase))
      return site.emitOpError(
          "phase is not legal for the statement's Table 38-6 policy");
    uint8_t bit = uint8_t{1} << static_cast<unsigned>(phase);
    uint8_t &mask = statementSiteMasks[site.getStatementId()];
    if (mask & bit)
      return site.emitOpError(
          "duplicates a semantic callback phase for the statement");
    mask |= bit;
  }
  for (SimStatementDeclOp statement : statementInventory) {
    uint64_t id = statement.getId();
    if (auto reference = sim::get<sim::metadata::VpiAnchor>(statement)) {
      auto owner = symbolTable.lookupNearestSymbolFrom<SimVPIObjectAnchorOp>(
          statement, reference);
      using Kind = reflection::VPIObjectKind;
      bool assertion = reflection::vpiObjectSetContains(
          reflection::VPIObjectSetID::ImmediateAssertionObjects,
          statement.getVpiKind());
      auto unit =
          codeUnits.lookup(statement.getCodeUnitId().value_or(UINT64_MAX));
      bool process =
          unit && reflection::vpiObjectSetContains(
                      reflection::VPIObjectSetID::StaticProcessObjects,
                      vpiKindForCodeUnit(unit));
      if (!owner || owner.getEnclosingScopeId() != statement.getScopeId())
        return statement.emitOpError(
            "requires an exact lexical owner in its enclosing scope");
      bool generated = owner.getVpiKind() == uint32_t(Kind::GenScope);
      bool package = owner.getVpiKind() == uint32_t(Kind::Package);
      bool matches =
          generated && process &&
          reflection::processMatchesGenerateScope(unit.getHierarchicalName(),
                                                  owner.getHierarchicalName());
      if (!matches && !(assertion && (package || (generated && !process))))
        return statement.emitOpError(
            "requires an exact lexical owner in its enclosing scope");
    }
    const auto *callback =
        reflection::findVPIStatementCallback(statement.getVpiKind());
    uint8_t expectedMask = callback ? callback->phaseMask : 0;
    if (statementSiteMasks.lookup(id) != expectedMask)
      return statement.emitOpError(
          "does not declare exactly the callback sites required by its "
          "Table 38-6 policy");
  }
  llvm::DenseMap<uint64_t, uint8_t> parentStates;
  for (SimStatementDeclOp root : statementInventory) {
    if (parentStates.lookup(root.getId()) == 2)
      continue;
    SmallVector<std::pair<SimStatementDeclOp, bool>> worklist{{root, false}};
    while (!worklist.empty()) {
      auto [statement, finish] = worklist.pop_back_val();
      uint8_t &state = parentStates[statement.getId()];
      if (finish) {
        state = 2;
        continue;
      }
      if (state == 2)
        continue;
      if (state == 1)
        return statement.emitOpError("parent statements contain a cycle");
      state = 1;
      worklist.push_back({statement, true});
      if (auto parentID = statement.getParentId()) {
        auto parent = statements.find(*parentID);
        if (parent == statements.end() ||
            parent->second.getCodeUnitId() != statement.getCodeUnitId() ||
            parent->second.getScopeId() != statement.getScopeId())
          return statement.emitOpError(
              "references an unknown or cross-owner/scope parent statement");
        worklist.push_back({parent->second, false});
      }
    }
  }
  // Per-call VPI frame entry sorts enclosing lexical scopes by statement ID.
  for (SimStatementDeclOp statement : statementInventory)
    if (auto parent = statement.getParentId();
        parent && *parent > statement.getId())
      return statement.emitOpError(
          "parent statement ID must be smaller than its child ID");
  return success();
}

LogicalResult DesignVerifier::verifyStatementRelations() {
  // Statement relations are an optional, all-or-nothing inventory while the
  // lowering that produces them is introduced. Once present, every statement
  // has exactly one semantic incoming containment edge. Handle and iterate
  // access to the same child are represented by one merged mode mask.
  if (!statementRelations.empty()) {
    llvm::DenseMap<uint64_t, SimVPIStatementRelationDeclOp> incomingRelations;
    llvm::DenseMap<uint64_t, uint32_t> scopeSourceKinds;
    struct ModeRelation {
      uint32_t sourceTag;
      uint64_t sourceId;
      uint32_t sourceVPIKind;
      uint32_t selector;
      uint32_t mode;
      uint64_t ordinal;
      uint64_t targetId;
      SimVPIStatementRelationDeclOp relation;
    };
    SmallVector<ModeRelation> modeRelations;
    incomingRelations.reserve(statementRelations.size());
    scopeSourceKinds.reserve(
        std::min<size_t>(scopeIds.size(), statementRelations.size()));
    modeRelations.reserve(statementRelations.size() * 2);
    for (SimVPIStatementRelationDeclOp relation : statementRelations) {
      auto target = statements.find(relation.getTargetStatementId());
      if (target == statements.end())
        return relation.emitOpError(
            "references an unknown target statement ID");
      if (!incomingRelations
               .try_emplace(relation.getTargetStatementId(), relation)
               .second)
        return relation.emitOpError(
            "duplicates the target statement's semantic containment edge; "
            "merge access modes into one record");

      const auto *sourceKind =
          reflection::findVPIObjectKind(relation.getSourceVpiKind());
      switch (relation.getSourceKind()) {
      case VPIStatementSourceKind::Scope: {
        auto source = scopes.find(relation.getSourceId());
        if (source == scopes.end())
          return relation.emitOpError("references an unknown source scope ID");
        if ((sourceKind->families &
             reflection::vpiFamilyMask(reflection::VPIObjectFamily::Scope)) ==
            0)
          return relation.emitOpError(
              "scope source VPI kind is not a scope object");
        if (source->second.getInterfaceType() &&
            sourceKind->value !=
                static_cast<uint32_t>(reflection::VPIObjectKind::Interface))
          return relation.emitOpError(
              "interface scope metadata and source VPI kind disagree");
        if (effectiveScopeVPIKind(source->second) !=
            relation.getSourceVpiKind())
          return relation.emitOpError(
              "source VPI kind does not match the scope declaration");
        if (auto [iterator, inserted] = scopeSourceKinds.try_emplace(
                relation.getSourceId(), relation.getSourceVpiKind());
            !inserted && iterator->second != relation.getSourceVpiKind())
          return relation.emitOpError(
              "source scope has inconsistent exact VPI kinds");
        if (target->second.getCodeUnitId() || target->second.getParentId() ||
            target->second.getScopeId() != relation.getSourceId())
          return relation.emitOpError(
              "scope source does not own the root scope-owned statement");
        break;
      }
      case VPIStatementSourceKind::CodeUnit: {
        auto source = codeUnits.find(relation.getSourceId());
        if (source == codeUnits.end())
          return relation.emitOpError(
              "references an unknown source code-unit ID");
        StringRef expectedKind;
        switch (source->second.getCodeUnitKind()) {
        case EntryKind::Initial:
          expectedKind = "vpiInitial";
          break;
        case EntryKind::Final:
          expectedKind = "vpiFinal";
          break;
        case EntryKind::Always:
        case EntryKind::AlwaysComb:
        case EntryKind::AlwaysFF:
        case EntryKind::AlwaysLatch:
          expectedKind = "vpiAlways";
          break;
        case EntryKind::Function:
          expectedKind = "vpiFunction";
          break;
        case EntryKind::Task:
          expectedKind = "vpiTask";
          break;
        default:
          return relation.emitOpError(
              "source code-unit kind cannot own VPI statements");
        }
        if (expectedKind != sourceKind->apiName)
          return relation.emitOpError(
              "source VPI kind does not match the code-unit kind");
        if (target->second.getCodeUnitId() != relation.getSourceId() ||
            target->second.getParentId() ||
            target->second.getScopeId() != source->second.getScopeId())
          return relation.emitOpError(
              "code-unit source does not own the root behavioral statement");
        break;
      }
      case VPIStatementSourceKind::Statement: {
        auto source = statements.find(relation.getSourceId());
        if (source == statements.end())
          return relation.emitOpError(
              "references an unknown source statement ID");
        if (source->second.getVpiKind() != relation.getSourceVpiKind())
          return relation.emitOpError(
              "source VPI kind does not match the statement declaration");
        if (target->second.getParentId() != relation.getSourceId() ||
            target->second.getCodeUnitId() != source->second.getCodeUnitId() ||
            target->second.getScopeId() != source->second.getScopeId())
          return relation.emitOpError(
              "statement source does not match the target's structural parent");
        break;
      }
      case VPIStatementSourceKind::Anchor: {
        auto source = vpiAnchorsById.find(relation.getSourceId());
        if (source == vpiAnchorsById.end())
          return relation.emitOpError(
              "references an unknown source VPI anchor inventory ID");
        if (source->second.getVpiKind() != relation.getSourceVpiKind())
          return relation.emitOpError(
              "source VPI kind does not match the anchor declaration");
        if (source->second.getBackingAttr())
          return relation.emitOpError(
              "backed anchor source must use its canonical scope or "
              "code-unit ID");
        if (reflection::vpiObjectSetContains(
                reflection::VPIObjectSetID::ConcurrentAssertionObjects,
                relation.getSourceVpiKind())) {
          if (!target->second.getCodeUnitId() ||
              target->second.getScopeId() !=
                  source->second.getEnclosingScopeId())
            return relation.emitOpError(
                "concurrent assertion action needs a code unit in the same "
                "scope");
          break;
        }
        if ((sourceKind->families &
             reflection::vpiFamilyMask(reflection::VPIObjectFamily::Scope)) ==
            0)
          return relation.emitOpError(
              "anchor source VPI kind is not a scope object");
        if (target->second.getCodeUnitId() || target->second.getParentId() ||
            target->second.getScopeId() != source->second.getEnclosingScopeId())
          return relation.emitOpError(
              "anchor source does not own the root scope-owned statement");
        break;
      }
      }

      for (uint32_t modeValue = 0; modeValue != 2; ++modeValue) {
        uint32_t modeBit = uint32_t{1} << modeValue;
        if ((relation.getModeMask() & modeBit) == 0)
          continue;
        auto mode = static_cast<reflection::VPITraversalMode>(modeValue);
        const auto *edge = reflection::findVPITraversal(
            relation.getSourceVpiKind(), relation.getSelector(), mode);
        if (!edge || !edge->statementContainment ||
            !reflection::vpiObjectSetContains(edge->targets,
                                              target->second.getVpiKind()))
          return relation.emitOpError(
              "is not a legal statement-containment traversal in the "
              "generated VPI model");
        modeRelations.push_back(
            {static_cast<uint32_t>(relation.getSourceKind()),
             relation.getSourceId(), relation.getSourceVpiKind(),
             relation.getSelector(), modeValue, relation.getOrdinal(),
             relation.getTargetStatementId(), relation});
      }
    }

    llvm::sort(modeRelations, [](const ModeRelation &left,
                                 const ModeRelation &right) {
      return std::tie(left.sourceTag, left.sourceId, left.sourceVPIKind,
                      left.selector, left.mode, left.ordinal, left.targetId) <
             std::tie(right.sourceTag, right.sourceId, right.sourceVPIKind,
                      right.selector, right.mode, right.ordinal,
                      right.targetId);
    });
    auto sameModeGroup = [](const ModeRelation &left,
                            const ModeRelation &right) {
      return std::tie(left.sourceTag, left.sourceId, left.sourceVPIKind,
                      left.selector, left.mode) ==
             std::tie(right.sourceTag, right.sourceId, right.sourceVPIKind,
                      right.selector, right.mode);
    };
    for (size_t begin = 0; begin != modeRelations.size();) {
      size_t end = begin + 1;
      while (end != modeRelations.size() &&
             sameModeGroup(modeRelations[begin], modeRelations[end]))
        ++end;
      uint64_t expectedOrdinal = 0;
      for (size_t index = begin; index != end; ++index) {
        const ModeRelation &entry = modeRelations[index];
        if (index != begin &&
            entry.ordinal == modeRelations[index - 1].ordinal) {
          SimVPIStatementRelationDeclOp relation = entry.relation;
          return relation.emitOpError(
              "overlaps another target at the same source, selector, mode, "
              "and ordinal");
        }
        if (entry.ordinal != expectedOrdinal) {
          SimVPIStatementRelationDeclOp relation = entry.relation;
          return relation.emitOpError(
              "ordinals must be dense from zero for each source, selector, "
              "and access mode");
        }
        ++expectedOrdinal;
      }
      if (modeRelations[begin].mode ==
              static_cast<uint32_t>(reflection::VPITraversalMode::Handle) &&
          end - begin > 1)
        return modeRelations[end - 1].relation.emitOpError(
            "vpi_handle relation may expose at most one target");
      begin = end;
    }

    // If a generated containment relation provides both singular and
    // iterative access (currently for-init and for-inc), the singular child is
    // exactly iterative ordinal zero. Later iterative children remain
    // iterate-only.
    auto sameSelectorGroup = [](const ModeRelation &left,
                                const ModeRelation &right) {
      return std::tie(left.sourceTag, left.sourceId, left.sourceVPIKind,
                      left.selector) ==
             std::tie(right.sourceTag, right.sourceId, right.sourceVPIKind,
                      right.selector);
    };
    for (size_t begin = 0; begin != modeRelations.size();) {
      size_t end = begin + 1;
      while (end != modeRelations.size() &&
             sameSelectorGroup(modeRelations[begin], modeRelations[end]))
        ++end;
      const ModeRelation &first = modeRelations[begin];
      const auto *handleEdge =
          reflection::findVPITraversal(first.sourceVPIKind, first.selector,
                                       reflection::VPITraversalMode::Handle);
      const auto *iterateEdge =
          reflection::findVPITraversal(first.sourceVPIKind, first.selector,
                                       reflection::VPITraversalMode::Iterate);
      bool dualContainment = handleEdge && handleEdge->statementContainment &&
                             iterateEdge && iterateEdge->statementContainment;
      if (dualContainment) {
        const ModeRelation *handle = nullptr;
        const ModeRelation *iterateZero = nullptr;
        for (size_t index = begin; index != end; ++index) {
          const ModeRelation &entry = modeRelations[index];
          if (entry.mode ==
              static_cast<uint32_t>(reflection::VPITraversalMode::Handle))
            handle = &entry;
          else if (entry.ordinal == 0)
            iterateZero = &entry;
        }
        if (!handle || !iterateZero ||
            handle->relation != iterateZero->relation) {
          SimVPIStatementRelationDeclOp relation =
              handle ? handle->relation : iterateZero->relation;
          return relation.emitOpError(
              "ordinal zero must merge vpi_handle and vpi_iterate for a "
              "dual-mode statement relation");
        }
      }
      begin = end;
    }
    for (SimStatementDeclOp statement : statementInventory)
      if (!incomingRelations.count(statement.getId()))
        return statement.emitOpError(
            "is missing its semantic VPI statement-containment relation");
  }
  return success();
}

LogicalResult DesignVerifier::verifyFunctionDescriptors() {
  // Descriptor tables live on this operation, so descriptor references are
  // resolved here rather than in a function-local verifier: an operation pass
  // on one function may run concurrently with passes on its siblings, and a
  // nested verifier must not reach into shared parent state. Callee symbols
  // instead use SymbolUserOpInterface, which the framework verifies against
  // this symbol table with a cached SymbolTableCollection.
  llvm::DenseMap<uint64_t, SimFuncOp> executableCodeUnits;
  for (SimFuncOp function : functions) {
    bool pendingClockedSamplePlan = static_cast<bool>(
        ::talos::schedule::get<::talos::schedule::Field::ClockedSamplePlan>(
            function));
    if (!function.isExternal() &&
        function.getEntryKind() != EntryKind::RootInitializer &&
        !function.getCodeUnitIdAttr() && !pendingClockedSamplePlan)
      return function.emitOpError(
          "defined non-root function requires a code-unit ID");
    if (auto id = function.getCodeUnitId()) {
      auto declaration = codeUnits.find(*id);
      if (declaration == codeUnits.end())
        return function.emitOpError("references an unknown code-unit ID");
      if (declaration->second.getCodeUnitKind() != function.getEntryKind())
        return function.emitOpError(
            "entry kind does not match its code-unit declaration");
      if (!function.isExternal()) {
        auto [first, inserted] = executableCodeUnits.try_emplace(*id, function);
        if (!inserted) {
          function.emitOpError()
              << "code-unit ID " << *id
              << " is referenced by multiple executable functions";
          first->second.emitRemark("first executable function is here");
          return failure();
        }
      }
    }
    if (ArrayAttr bindings = sim::get<sim::metadata::Bindings>(function))
      for (Attribute attribute : bindings) {
        auto binding = dyn_cast<DescriptorBindingAttr>(attribute);
        if (!binding)
          continue;
        auto reference = dyn_cast<RefType>(binding.getType());
        auto descriptor = storageTypes.find(binding.getDescriptor());
        if (!reference || descriptor == storageTypes.end() ||
            descriptor->second != reference.getElementType())
          return function.emitOpError()
                 << "descriptor binding for path '"
                 << binding.getPath().getValue()
                 << "' references an unknown or incompatible storage "
                    "descriptor";
      }
    WalkResult result = function.walk([&](Operation *op) {
      if (auto snapshot = dyn_cast<SimEventSnapshotRegisterOp>(op)) {
        // IEEE 1801-2018 6.50: captures and destinations outlive the
        // installing activation. Reuse the design's declaration inventory.
        SmallVector<Value> references(snapshot.getTargets());
        SmallVector<Value> callbacks(snapshot.getPrimaries());
        llvm::append_range(callbacks, snapshot.getConditions());
        callbacks.push_back(snapshot.getSampler());
        for (Value value : callbacks)
          if (auto binding = value.getDefiningOp<SimObserverBindOp>())
            llvm::append_range(references, binding.getValues());
        for (Value reference : references) {
          SmallVector<Operation *> roots;
          if (!collectSnapshotRoots(reference, roots)) {
            op->emitOpError("requires whole persistent snapshot references");
            return WalkResult::interrupt();
          }
          for (Operation *root : roots) {
            bool persistent = false;
            if (auto storage = dyn_cast<SimContextStorageOp>(root)) {
              auto declaration = storagesById.lookup(storage.getId());
              persistent = declaration &&
                           declaration.getLifetime() != Lifetime::Automatic;
            } else if (auto net = dyn_cast<SimContextNetOp>(root)) {
              auto declaration = snapshotNetsById.lookup(net.getId());
              persistent = declaration &&
                           declaration.getLifetime() != Lifetime::Automatic;
            }
            if (!persistent) {
              op->emitOpError(
                  "snapshot roots must have persistent declaration lifetime");
              return WalkResult::interrupt();
            }
          }
        }
      }
      if (isa<SimPowerNBAOp, SimPowerNBAViewOp>(op)) {
        // IEEE 1801-2018 9.7.3: every guarded destination and epoch must
        // survive until NBA commit. Use the design-wide descriptor index,
        // rather than scanning all declarations for every guarded register.
        SmallVector<SimContextStorageOp> roots;
        SmallVector<Value> references;
        if (auto update = dyn_cast<SimPowerNBAOp>(op))
          references.append({update.getBacking(), update.getVisible(),
                             update.getDomainEpochRef(),
                             update.getStrategyEpochRef()});
        else {
          auto view = cast<SimPowerNBAViewOp>(op);
          references.append({view.getRoot(), view.getDomainEpochRef(),
                             view.getStrategyEpochRef()});
        }
        for (Value reference : references)
          if (!collectWholeStorageRoots(reference, roots)) {
            op->emitOpError("requires whole design/static storage references");
            return WalkResult::interrupt();
          }
        for (auto root : roots) {
          auto storage = storagesById.lookup(root.getId());
          if (!storage || storage.getLifetime() == Lifetime::Automatic) {
            op->emitOpError("requires whole design/static storage references");
            return WalkResult::interrupt();
          }
        }
      }
      auto verifyDescriptor = [&](uint64_t id, Type elementType,
                                  const llvm::DenseMap<uint64_t, Type> &table,
                                  StringRef kind) {
        auto descriptor = table.find(id);
        if (descriptor != table.end() && descriptor->second == elementType)
          return WalkResult::advance();
        op->emitOpError() << "references an unknown or incompatible " << kind
                          << " descriptor";
        return WalkResult::interrupt();
      };
      if (auto lookup = dyn_cast<SimContextStorageOp>(op))
        return verifyDescriptor(lookup.getId(),
                                lookup.getResult().getType().getElementType(),
                                storageTypes, "storage");
      if (auto lookup = dyn_cast<SimContextNetOp>(op))
        return verifyDescriptor(lookup.getId(),
                                lookup.getResult().getType().getElementType(),
                                netTypes, "net");
      if (auto lookup = dyn_cast<SimContextDriverOp>(op))
        return verifyDescriptor(lookup.getId(),
                                lookup.getResult().getType().getElementType(),
                                driverTypes, "driver");
      return WalkResult::advance();
    });
    if (result.wasInterrupted())
      return failure();

    for (unsigned index = 1; index < function.getNumArguments(); ++index) {
      std::optional<CaptureKind> kind =
          getCaptureKind(function.getArgAttrDict(index));
      if (!kind)
        return failure(); // Already diagnosed by the function verifier.
      auto descriptor = function.getArgAttrOfType<IntegerAttr>(
          index, sim::metadata::DescriptorId::getNameStr());
      std::optional<uint64_t> descriptorId;
      if (descriptor && !descriptor.getValue().isNegative() &&
          descriptor.getValue().getBitWidth() <= 64)
        descriptorId = descriptor.getValue().getZExtValue();
      Type argument = function.getArgumentTypes()[index];
      Type expected;
      switch (*kind) {
      case CaptureKind::Storage:
      case CaptureKind::Net:
      case CaptureKind::Driver: {
        const auto &rootTypes = *kind == CaptureKind::Storage ? storageTypes
                                : *kind == CaptureKind::Net   ? netTypes
                                                              : driverTypes;
        if (descriptorId && rootTypes.count(*descriptorId)) {
          Type storageType = rootTypes.lookup(*descriptorId);
          auto rootType = function.getArgAttrOfType<TypeAttr>(
              index, sim::metadata::DescriptorRootType::getNameStr());
          auto low = function.getArgAttrOfType<IntegerAttr>(
              index, sim::metadata::DescriptorLow::getNameStr());
          if (!rootType) {
            if (low ||
                function.getArgAttr(
                    index, sim::metadata::DescriptorIndices::getNameStr()) ||
                function.getArgAttr(
                    index,
                    sim::metadata::DescriptorAggregateType::getNameStr()) ||
                function.getArgAttr(
                    index, sim::metadata::DescriptorPackedLow::getNameStr()))
              break;
            expected =
                *kind == CaptureKind::Storage
                    ? Type(RefType::get(design.getContext(), storageType))
                : *kind == CaptureKind::Net
                    ? Type(NetType::get(design.getContext(), storageType))
                    : Type(DriverType::get(design.getContext(), storageType));
            break;
          }
          Type viewElement;
          if (auto reference = dyn_cast<RefType>(argument);
              reference && *kind == CaptureKind::Storage)
            viewElement = reference.getElementType();
          else if (auto net = dyn_cast<NetType>(argument);
                   net && *kind == CaptureKind::Net)
            viewElement = net.getElementType();
          else if (auto driver = dyn_cast<DriverType>(argument);
                   driver && *kind == CaptureKind::Driver)
            viewElement = driver.getElementType();
          std::optional<uint64_t> rootSpan = getProvenanceSpan(storageType);
          std::optional<uint64_t> viewSpan =
              viewElement ? getProvenanceSpan(viewElement) : std::nullopt;
          if (rootType.getValue() != storageType || !low ||
              low.getValue().isNegative() ||
              low.getValue().getActiveBits() > 64 || !rootSpan || !viewSpan)
            break;

          Type selected = storageType;
          uint64_t computedLow = 0;
          auto indices = function.getArgAttrOfType<DenseI64ArrayAttr>(
              index, sim::metadata::DescriptorIndices::getNameStr());
          bool validView = true;
          if (indices) {
            for (int64_t rawIndex : indices.asArrayRef()) {
              if (rawIndex < 0 || static_cast<uint64_t>(rawIndex) >
                                      std::numeric_limits<unsigned>::max()) {
                validView = false;
                break;
              }
              auto subelement = getAggregateProvenanceSubelement(
                  selected, static_cast<unsigned>(rawIndex));
              if (!subelement || subelement->first > UINT64_MAX - computedLow) {
                validView = false;
                break;
              }
              computedLow += subelement->first;
              selected = getAggregateElementType(
                  selected, static_cast<unsigned>(rawIndex));
            }
          }
          auto aggregateType = function.getArgAttrOfType<TypeAttr>(
              index, sim::metadata::DescriptorAggregateType::getNameStr());
          if ((indices && !aggregateType) ||
              (aggregateType && aggregateType.getValue() != selected))
            validView = false;

          auto packedLow = function.getArgAttrOfType<IntegerAttr>(
              index, sim::metadata::DescriptorPackedLow::getNameStr());
          if (validView && selected != viewElement) {
            std::optional<unsigned> selectedWidth = getPackedWidth(selected);
            std::optional<unsigned> resultWidth = getPackedWidth(viewElement);
            Type selectedScalar = getPackedScalarType(selected);
            Type resultScalar = getPackedScalarType(viewElement);
            if (!packedLow || packedLow.getValue().isNegative() ||
                packedLow.getValue().getActiveBits() > 64 || !selectedWidth ||
                !resultWidth || !selectedScalar || !resultScalar ||
                isa<LogicType>(selectedScalar) !=
                    isa<LogicType>(resultScalar)) {
              validView = false;
            } else {
              uint64_t packed = packedLow.getValue().getZExtValue();
              if (packed > *selectedWidth ||
                  *resultWidth > *selectedWidth - packed ||
                  packed > UINT64_MAX - computedLow)
                validView = false;
              else
                computedLow += packed;
            }
          } else if (packedLow && (packedLow.getValue().isNegative() ||
                                   packedLow.getValue().getActiveBits() > 64 ||
                                   packedLow.getValue().getZExtValue() != 0)) {
            validView = false;
          }

          uint64_t encodedLow = low.getValue().getZExtValue();
          if (validView && encodedLow == computedLow &&
              encodedLow <= *rootSpan && *viewSpan <= *rootSpan - encodedLow)
            expected = argument;
        }
        break;
      }
      case CaptureKind::Event:
        if (isa<EventType>(argument))
          expected = argument;
        break;
      case CaptureKind::Context:
      case CaptureKind::Formal:
      case CaptureKind::Value:
        continue;
      }
      if (!expected || expected != argument)
        return function.emitOpError()
               << "argument #" << index
               << " has an incompatible capture descriptor";
    }
  }
  return success();
}

} // namespace talos::sim
