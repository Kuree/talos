//===- PrepareLocals.cpp - Automatic declaration inventory
//-----------------===//

#include "PrepareLocals.h"
#include "Detail.h"
#include "PrepareExpressions.h"
#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Reflection/VPIObjectModel.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include <optional>
#include <utility>

using namespace mlir;

namespace talos::simlowering {
LogicalResult
materializeProceduralLocals(sim::SimDesignOp design, const PreparedUnits &units,
                            const PreparedCaptures &captures,
                            llvm::StringMap<DescriptorInfo> &descriptors,
                            OpBuilder &builder) {
  llvm::DenseMap<uint64_t, sim::SimStatementDeclOp> statements;
  for (auto statement : design.getOps<sim::SimStatementDeclOp>())
    statements[statement.getId()] = statement;
  llvm::DenseMap<uint64_t, sim::SimStorageDeclOp> storages;
  for (auto storage : design.getOps<sim::SimStorageDeclOp>())
    storages[storage.getId()] = storage;
  // Return relations need an exact unscoped binding in the owning function.
  // Index it once instead of rescanning the growing design for each function.
  llvm::DenseSet<std::pair<uint64_t, uint64_t>> unscopedStaticBindings;
  for (auto binding : design.getOps<sim::SimVPIStaticLocalBindingOp>())
    if (!binding.getStatementScopeIdAttr())
      unscopedStaticBindings.insert(
          {binding.getCodeUnitId(), binding.getStorageId()});
  SymbolTableCollection sourceSymbols;
  auto module = design->getParentOfType<ModuleOp>();
  uint64_t nextID = 1;
  uint64_t nextAnchorID = sim::nextVPISourceInventoryID(design);
  // The VPI object kind of each local declared below, by its symbol.
  llvm::DenseMap<StringAttr, uint32_t> localKinds;
  llvm::DenseMap<FlatSymbolRefAttr, uint64_t> nextChildOrdinal;
  for (auto anchor : design.getOps<sim::SimVPIObjectAnchorOp>())
    if (auto parent = anchor.getParentAttr()) {
      auto &next = nextChildOrdinal[parent];
      next = std::max(next, uint64_t(anchor.getOwnerOrdinal()) + 1);
    }
  using Kind = reflection::VPIObjectKind;
  using Rel = reflection::VPIRelationKind;
  auto emitRelation = [&](sim::SimVPIObjectAnchorOp source, Rel selector,
                          sim::VPIObjectRefAttr target) {
    sim::SimVPIRelationDeclOp::create(
        builder, source.getLoc(), sim::VPIObjectRefAttr::get(
            builder.getContext(), FlatSymbolRefAttr::get(source)),
        uint32_t(selector), sim::VPIRelationMode::Handle, 0, target);
  };

  std::shared_ptr<const VPIDeclarationIndex> declarationIndex;
  for (const PreparedUnit &unit : units.units) {
    auto owner = units.declarations.lookup(unit.source);
    if (!owner || owner.getId() != unit.id || owner.getInternal())
      continue;
    // Only original source procedural activations own declarations. Observer,
    // initialization and outlined execution helpers never invent inventories.
    bool subroutine = isa<semantic::SVSubroutineSymbolOp>(unit.source);
    if (!subroutine && !isa<semantic::SVProceduralBlockSymbolOp>(unit.source))
      continue;
    auto routineAnchor = sim::get<sim::metadata::VpiAnchor>(unit.source);
    auto emitFormalIO = [&](Operation *source, sim::VPITypeSemanticsAttr type,
                            sim::VPIObjectRefAttr variable) {
      auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(source);
      if (!formal || !routineAnchor)
        return;
      auto direction = sim::VPIIODirection::Undefined;
      if (type.getKind() != sim::VPITypeKind::VirtualInterface)
        switch (formal.getDirection()) {
        case semantic::SVArgumentDirection::In:
          direction = sim::VPIIODirection::Input;
          break;
        case semantic::SVArgumentDirection::Out:
          direction = sim::VPIIODirection::Output;
          break;
        case semantic::SVArgumentDirection::InOut:
          direction = sim::VPIIODirection::InOut;
          break;
        case semantic::SVArgumentDirection::Ref:
          direction = sim::VPIIODirection::Ref;
          break;
        }
      auto create = [&](Kind kind, FlatSymbolRefAttr parent, uint64_t ordinal,
                        StringRef hierarchy, sim::VPITypeSemanticsAttr declared) {
        uint64_t id = nextAnchorID++;
        return sim::SimVPIObjectAnchorOp::create(
            builder, getSemanticLocation(source),
            "__talos_vpi_formal_" + std::to_string(id), id, uint32_t(kind),
            owner.getScopeId(), parent, ordinal, builder.getStringAttr(hierarchy),
            builder.getStringAttr(getDebugName(source)), UnitAttr{},
            sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
            DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, IntegerAttr{}, declared,
            sim::FrozenConstantAttr{}, UnitAttr{}, FlatSymbolRefAttr{},
            UnitAttr{}, StringAttr{}, UnitAttr{});
      };
      auto io = create(Kind::IODecl, routineAnchor,
                       nextChildOrdinal[routineAnchor]++, "", type);
      // A declaration query has no live activation for a ref formal.
      // Retain the formal identity and the task/function relation
      // regardless of whether a caller is active (LRM 66745–66753, 66863–66875).
      if (direction == sim::VPIIODirection::Ref) {
        auto ref = create(Kind::RefObj, FlatSymbolRefAttr::get(io), 0,
                          getHierarchyName(source), {});
        emitRelation(ref, Rel::TaskFuncRel, sim::VPIObjectRefAttr::get(
            builder.getContext(), routineAnchor));
        variable = sim::VPIObjectRefAttr::get(builder.getContext(),
                                               FlatSymbolRefAttr::get(ref));
      }
      sim::set<sim::metadata::VpiIODirection>(
          io, sim::VPIIODirectionAttr::get(builder.getContext(), direction));
      // An event is no variable, and a DPI open-array formal has no static
      // storage object, so vpiExpr has nothing to return unless a variable
      // backing exists (IEEE 1800-2023 35.5.6.1, 37.13).
      const auto *expression = reflection::findVPITraversal(
          uint32_t(Kind::IODecl), uint32_t(Rel::ExprRel),
          reflection::VPITraversalMode::Handle);
      if (direction == sim::VPIIODirection::Ref ||
          (variable && expression &&
           reflection::vpiObjectSetContains(expression->targets,
                                            sim::vpiKindForClassMember(type))))
        emitRelation(io, Rel::ExprRel, variable);
      emitRelation(io, Rel::TaskFuncRel, sim::VPIObjectRefAttr::get(
          builder.getContext(), routineAnchor));
    };
    struct Candidate {
      Operation *source;
      IntegerAttr scope;
    };
    SmallVector<Candidate> candidates;
    llvm::DenseSet<Operation *> seen;
    auto add = [&](Operation *source, IntegerAttr scope) {
      if (source && sim::get<sim::metadata::VpiDeclaredType>(source) &&
          seen.insert(source).second)
        candidates.push_back({source, scope});
    };
    if (subroutine) {
      for (Operation *child : getChildren(unit.source))
        if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child)) {
          add(formal, {});
          // A port and the separate declaration of its data type are one
          // variable (IEEE 1800-2023 13.3).
          if (auto merged = formal.getMergedVariableSymbolAttr();
              merged && seen.contains(formal))
            seen.insert(sourceSymbols.lookupSymbolIn(module, merged));
        }
      auto routine = cast<semantic::SVSubroutineSymbolOp>(unit.source);
      if (auto reference = routine.getReturnVariableSymbolAttr()) {
        auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(
            sourceSymbols.lookupSymbolIn(module, reference));
        if (variable && variable->getParentOp() == routine)
          add(variable, {});
      } else if (auto path = routine.getReturnVariablePath()) {
        for (Operation *child : getChildren(unit.source))
          if (isa<semantic::SVVariableSymbolOp>(child) &&
              getHierarchyName(child) == *path)
            add(child, {});
        auto found = captures.locals.find(unit.source);
        if (found != captures.locals.end())
          for (const PreparedLocal &local : found->second)
            if (local.path == *path)
              add(local.source, {});
      }
    }
    unit.source->walk<WalkOrder::PreOrder>([&](Operation *operation) {
      // Nested executable declarations own separate activation inventories.
      if (operation != unit.source &&
          isa<semantic::SVSubroutineSymbolOp,
              semantic::SVProceduralBlockSymbolOp>(operation))
        return WalkResult::skip();
      auto declaration =
          dyn_cast<semantic::SVVariableDeclStatementOp>(operation);
      if (!declaration)
        return WalkResult::advance();
      auto reference = declaration.getReferencedSymbolAttr();
      Operation *source =
          reference ? sourceSymbols.lookupSymbolIn(module, reference) : nullptr;
      if (!source)
        return WalkResult::advance();
      IntegerAttr lexicalScope;
      for (Operation *parent = declaration->getParentOp();
           parent && parent != unit.source; parent = parent->getParentOp()) {
        auto id = sim::get<sim::metadata::VpiStatementId>(parent);
        if (!id)
          continue;
        auto statement = statements.lookup(id.getValue().getZExtValue());
        if (statement && statement.getIsScope() &&
            statement.getCodeUnitId() == unit.id) {
          lexicalScope = id;
          break;
        }
      }
      // A static named event has an anchor, which names its subroutine or
      // module: record the block that declares it. VPI does not list the
      // blocks of a class method, which keeps listing the event itself.
      auto routine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
      if (auto symbol = sim::get<sim::metadata::VpiAnchor>(source);
          symbol && lexicalScope && !(routine && getOwningClass(routine)))
        if (auto anchor = dyn_cast_or_null<sim::SimVPIObjectAnchorOp>(
                sourceSymbols.lookupSymbolIn(design, symbol));
            anchor && (anchor.getVpiKind() == uint32_t(Kind::NamedEvent) ||
                       anchor.getVpiKind() == uint32_t(Kind::NamedEventArray)))
          sim::set<sim::metadata::VpiStatementScope>(anchor, lexicalScope);
      // A process has no variable-bearing VPI lexical object of its own. Its
      // declarations require a retained begin/fork scope from source syntax.
      if (lexicalScope || subroutine)
        add(source, lexicalScope);
      return WalkResult::advance();
    });
    llvm::DenseMap<uint64_t, uint64_t> ordinals, sourceOrdinals;
    auto materialize = [&](Candidate candidate) -> LogicalResult {
      auto semantic =
          sim::get<sim::metadata::VpiDeclaredType>(candidate.source);
      bool complete = true;
      AttrTypeWalker typeReferences;
      typeReferences.addWalk([&](sim::VPITypeSemanticsAttr current) {
        if (auto aliases = current.getTypedefAliases())
          for (Attribute alias : aliases)
            complete &=
                bool(sourceSymbols
                         .lookupNearestSymbolFrom<sim::SimVPITypespecDeclOp>(
                             design, cast<SymbolRefAttr>(alias)));
        if (current.getKind() == sim::VPITypeKind::Enum &&
            !current.getTypedefAliases()) {
          auto identity = candidate.source->getAttrOfType<IntegerAttr>(
              vpiSourceTypeIdentityAttrName);
          bool found = false;
          if (identity)
            for (auto declaration : design.getOps<sim::SimVPITypespecDeclOp>())
              found |= declaration.getOrigin() ==
                           sim::VPITypespecOrigin::AnonymousEnum &&
                       declaration.getSourceTypeIdentityAttr() == identity;
          complete &= found;
        }
      });
      typeReferences.walk(semantic);
      if (!complete)
        return success();
      auto type = getNormalizedSemanticType(candidate.source);
      if (failed(type))
        return failure();
      // Unnamed DPI import formals (IEEE 1800-2023 35.5.4, 35.5.6.1) have no
      // public declaration name for VPI local or IODecl inventory.
      if (getDebugName(candidate.source).empty())
        return success();
      // IEEE 1800-2023 35.5.6.1, H.8.6: a DPI open-array formal is an unbound
      // ABI shape with no static storage layout or SystemVerilog activation
      // frame, so retain its IODecl without emitting a frame-local variable.
      bool hasDPIOpenArray = false;
      type->walk([&](Type nested) {
        hasDPIOpenArray |= isa<sim::DPIOpenArrayType>(nested);
      });
      if (hasDPIOpenArray) {
        emitFormalIO(candidate.source, semantic, {});
        return success();
      }
      uint64_t scope =
          candidate.scope ? candidate.scope.getValue().getZExtValue() : 0;
      // A foreach variable is automatic (IEEE 1800-2023 12.7.3). Storage with
      // the same name belongs to another variable of an unnamed block.
      auto persistent =
          isa<semantic::SVIteratorSymbolOp>(candidate.source)
              ? descriptors.end()
              : descriptors.find(getHierarchyName(candidate.source));
      if (persistent != descriptors.end()) {
        auto variable =
            dyn_cast<semantic::SVVariableSymbolOp>(candidate.source);
        bool staticSource =
            isStaticFormal(candidate.source) ||
            (variable &&
             variable.getLifetime() == semantic::SVVariableLifetime::Static);
        if (auto routine =
                dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
            variable && variable.getIsCompilerGenerated() && routine &&
            routine.getDefaultLifetime() ==
                semantic::SVVariableLifetime::Static)
          staticSource |= routine.getReturnVariablePath() ==
                          getHierarchyName(candidate.source);
        if (!staticSource)
          return success();
        // Existing static storage is the declaration identity. Events and
        // delegated inventories retain their own canonical source bindings.
        if (!isContextResolvableStorage(persistent->second))
          return success();
        auto storage = storages.lookup(persistent->second.id);
        if (!storage ||
            sim::has<sim::metadata::VpiIdentityDelegated>(storage) ||
            !reflection::vpiObjectSetContains(
                reflection::VPIObjectSetID::DataVariableObjects,
                sim::vpiKindForStorage(semantic))) {
          // The formal's io decl is a declaration of its own.
          if (storage && isStaticFormal(candidate.source))
            emitFormalIO(
                candidate.source, semantic,
                sim::VPIObjectRefAttr::get(builder.getContext(),
                                           sim::VPIObjectRefKind::Storage,
                                           storage.getIdAttr()));
          return success();
        }
        storage.setVpiTypeAttr(semantic);
        persistent->second.vpiType = semantic;
        if (auto identity = candidate.source->getAttrOfType<IntegerAttr>(
                vpiSourceTypeIdentityAttrName))
          sim::set<sim::metadata::VpiSourceTypeIdentity>(storage, identity);
        sim::SimVPIStaticLocalBindingOp::create(
            builder, getSemanticLocation(candidate.source), storage.getIdAttr(),
            owner.getIdAttr(), candidate.scope,
            builder.getI32IntegerAttr(sourceOrdinals[scope]++));
        if (!candidate.scope)
          unscopedStaticBindings.insert({owner.getId(), storage.getId()});
        emitFormalIO(candidate.source, semantic, sim::VPIObjectRefAttr::get(
            builder.getContext(), sim::VPIObjectRefKind::Storage,
            storage.getIdAttr()));
        return success();
      }
      const uint32_t kind = sim::vpiKindForClassMember(semantic);
      const auto *edge = reflection::findVPITraversal(
          static_cast<uint32_t>(reflection::VPIObjectKind::Frame),
          static_cast<uint32_t>(reflection::VPIRelationKind::AutomaticsRel),
          reflection::VPITraversalMode::Iterate);
      if (!edge || !reflection::vpiObjectSetContains(edge->targets, kind))
        return success();
      std::string symbol = "__talos_vpi_local_" + std::to_string(nextID);
      auto declaration = sim::SimVPILocalDeclOp::create(
          builder, getSemanticLocation(candidate.source),
          builder.getStringAttr(symbol), builder.getI64IntegerAttr(nextID++),
          owner.getIdAttr(), owner.getScopeIdAttr(), candidate.scope,
          builder.getI32IntegerAttr(ordinals[scope]++),
          builder.getStringAttr(getHierarchyName(candidate.source)),
          builder.getStringAttr(getDebugName(candidate.source)),
          TypeAttr::get(*type), semantic,
          builder.getI32IntegerAttr(sourceOrdinals[scope]++));
      localKinds[declaration.getSymNameAttr()] = kind;
      sim::set<sim::metadata::VpiLocal>(
          candidate.source,
          FlatSymbolRefAttr::get(declaration.getSymNameAttr()));
      emitFormalIO(candidate.source, semantic, sim::VPIObjectRefAttr::get(
          builder.getContext(), FlatSymbolRefAttr::get(declaration)));
      if (auto identity = candidate.source->getAttrOfType<IntegerAttr>(
              vpiSourceTypeIdentityAttrName))
        sim::set<sim::metadata::VpiSourceTypeIdentity>(declaration, identity);
      return success();
    };
    for (Candidate candidate : candidates)
      if (failed(materialize(candidate)))
        return failure();

    // The implicit return variable already has a declaration identity. Retain
    // its exact source-symbol relationship, independently of execution or IPO.
    if (auto routine = dyn_cast<semantic::SVSubroutineSymbolOp>(unit.source);
        routine &&
        routine.getSubroutineKind() == semantic::SVSubroutineKind::Function) {
      auto signature =
          routine.getSemanticType()
              ? dyn_cast<semantic::SubroutineType>(*routine.getSemanticType())
              : semantic::SubroutineType{};
      auto functionType = signature
                              ? dyn_cast<FunctionType>(signature.getSignature())
                              : FunctionType{};
      bool isVoid = functionType && functionType.getNumResults() == 1 &&
                    isa<semantic::VoidType>(functionType.getResult(0));
      if (isVoid) {
        Operation *propertyOwner = owner;
        if (routine.getIsDpiImport().value_or(false)) {
          auto anchor = sim::get<sim::metadata::VpiAnchor>(routine);
          propertyOwner =
              anchor ? sourceSymbols.lookupSymbolIn(design, anchor) : nullptr;
        }
        if (!propertyOwner)
          continue;
        SmallVector<Attribute> properties;
        if (auto existing =
                propertyOwner->getAttrOfType<sim::VPIPropertySetAttr>(
                    "vpi_properties"))
          llvm::append_range(properties, existing.getProperties());
        properties.push_back(sim::VPIPropertyAttr::get(
            builder.getContext(), builder.getI32IntegerAttr(4),
            builder.getI32IntegerAttr(0)));
        llvm::sort(properties, [](Attribute left, Attribute right) {
          return cast<sim::VPIPropertyAttr>(left).getSelector().getInt() <
                 cast<sim::VPIPropertyAttr>(right).getSelector().getInt();
        });
        propertyOwner->setAttr(
            "vpi_properties",
            sim::VPIPropertySetAttr::get(builder.getContext(),
                                         builder.getArrayAttr(properties)));
      } else if (auto reference = routine.getReturnVariableSymbolAttr()) {
        auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(
            sourceSymbols.lookupSymbolIn(module, reference));
        auto anchor = sim::get<sim::metadata::VpiAnchor>(routine);
        sim::VPIObjectRefAttr target;
        uint32_t targetKind = 0;
        if (variable && variable->getParentOp() == routine && anchor) {
          if (auto local = sim::get<sim::metadata::VpiLocal>(variable)) {
            target = sim::VPIObjectRefAttr::get(
                builder.getContext(), sim::VPIObjectRefKind::Symbol, {}, local);
            targetKind = localKinds.lookup(local.getAttr());
          } else if (auto found = descriptors.find(getHierarchyName(variable));
                     found != descriptors.end() &&
                     isContextResolvableStorage(found->second) &&
                     unscopedStaticBindings.contains(
                         {owner.getId(), found->second.id})) {
            target = sim::VPIObjectRefAttr::get(
                builder.getContext(), sim::VPIObjectRefKind::Storage,
                builder.getI64IntegerAttr(found->second.id));
            if (found->second.vpiType)
              targetKind = sim::vpiKindForStorage(found->second.vpiType);
          }
        }
        // IEEE 1800-2023 37.41: vpiReturn leads to a variable. A function
        // that returns an event or an array of events returns a named event
        // or a named event array (37.27), which is none, so it has no
        // vpiReturn handle.
        const auto *returnEdge =
            reflection::findVPITraversal(static_cast<uint32_t>(Kind::Function),
                                         static_cast<uint32_t>(Rel::ReturnRel),
                                         reflection::VPITraversalMode::Handle);
        if (returnEdge && targetKind &&
            !reflection::vpiObjectSetContains(returnEdge->targets, targetKind))
          target = {};
        if (target)
          sim::SimVPIRelationDeclOp::create(
              builder, getSemanticLocation(routine),
              sim::VPIObjectRefAttr::get(builder.getContext(),
                                         sim::VPIObjectRefKind::Symbol, {},
                                         anchor),
              uint32_t(reflection::VPIRelationKind::ReturnRel),
              sim::VPIRelationMode::Handle, 0, target);
      }
    }

    // Foreach iterators are implicit symbols owned by the loop's scope, not
    // ordinary declaration statements or members of the indexed collection.
    // Most units have no foreach. Building the resolver eagerly scans every
    // storage and net in the design once per unit even when it is never used.
    std::optional<VPIExpressionResolver> resolver;
    bool invalid = false;
    unit.source->walk<WalkOrder::PreOrder>([&](Operation *operation) {
      if (operation != unit.source &&
          isa<semantic::SVSubroutineSymbolOp,
              semantic::SVProceduralBlockSymbolOp>(operation))
        return WalkResult::skip();
      auto loop = dyn_cast<semantic::SVForeachLoopStatementOp>(operation);
      if (!loop)
        return WalkResult::advance();
      auto id = sim::get<sim::metadata::VpiStatementId>(loop);
      auto statement = id ? statements.lookup(id.getValue().getZExtValue())
                          : sim::SimStatementDeclOp{};
      auto children = getChildren(loop);
      if (!statement || statement.getCodeUnitId() != unit.id ||
          children.size() != 2 || loop.getLoopDimensions().empty())
        return WalkResult::advance();
      // Units add anchors and local declarations, never storages or nets:
      // the declaration index outlives a unit, its symbol cache does not.
      if (!declarationIndex)
        declarationIndex = std::make_shared<VPIDeclarationIndex>(design);
      if (!resolver)
        resolver.emplace(design, descriptors, declarationIndex);
      auto collection = resolver->resolve(children[0]);
      if (!collection ||
          (collection->kind !=
               static_cast<uint32_t>(reflection::VPIObjectKind::RegArray) &&
           collection->kind != static_cast<uint32_t>(
                                   reflection::VPIObjectKind::PackedArrayVar) &&
           collection->kind !=
               static_cast<uint32_t>(reflection::VPIObjectKind::BitVar) &&
           collection->kind !=
               static_cast<uint32_t>(reflection::VPIObjectKind::Reg)) ||
          (collection->reference.getKind() != sim::VPIObjectRefKind::Storage &&
           collection->reference.getKind() != sim::VPIObjectRefKind::Symbol))
        return WalkResult::advance();
      SmallVector<Operation *> indices;
      for (Attribute attribute : loop.getLoopDimensions()) {
        auto dimension = cast<DictionaryAttr>(attribute);
        if (!dimension.getAs<BoolAttr>(foreach_metadata::hasStaticRange)
                 .getValue())
          return WalkResult::advance();
        if (!dimension.getAs<BoolAttr>(foreach_metadata::hasIterator)
                 .getValue()) {
          indices.push_back(nullptr);
          continue;
        }
        auto source = sourceSymbols.lookupSymbolIn(
            module,
            dimension.getAs<SymbolRefAttr>(foreach_metadata::iteratorSymbol));
        auto semantic = source
                            ? sim::get<sim::metadata::VpiDeclaredType>(source)
                            : sim::VPITypeSemanticsAttr{};
        if (!isa_and_present<semantic::SVIteratorSymbolOp>(source) ||
            !semantic || semantic.getKind() != sim::VPITypeKind::Int)
          return WalkResult::advance();
        indices.push_back(source);
      }
      SmallVector<Attribute> slots;
      for (Operation *source : indices) {
        if (!source) {
          slots.push_back(builder.getUnitAttr());
          continue;
        }
        if (failed(materialize({source, id}))) {
          invalid = true;
          return WalkResult::interrupt();
        }
        auto declaration = sim::get<sim::metadata::VpiLocal>(source);
        if (!declaration) {
          source->emitError("retained foreach iterator did not materialize");
          invalid = true;
          return WalkResult::interrupt();
        }
        slots.push_back(declaration);
      }
      SmallVector<Attribute> dimensions(loop.getLoopDimensions().begin(),
                                        loop.getLoopDimensions().end());
      for (auto item : llvm::enumerate(slots)) {
        if (auto local = dyn_cast<FlatSymbolRefAttr>(item.value())) {
          NamedAttrList dimension(
              cast<DictionaryAttr>(dimensions[item.index()]));
          dimension.set(sim::metadata::VpiLocal::getNameStr(), local);
          dimensions[item.index()] =
              DictionaryAttr::get(loop.getContext(), dimension.getAttrs());
        }
      }
      loop->setAttr("loop_dimensions", builder.getArrayAttr(dimensions));
      sim::SimVPIForeachDeclOp::create(builder, getSemanticLocation(loop), id,
                                       collection->reference,
                                       builder.getArrayAttr(slots));
      return WalkResult::advance();
    });
    if (invalid)
      return failure();
  }
  return success();
}
} // namespace talos::simlowering
