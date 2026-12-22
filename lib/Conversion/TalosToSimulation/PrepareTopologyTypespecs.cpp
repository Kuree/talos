//===- PrepareTopologyTypespecs.cpp - Descriptor typespecs ----------------===//
//
// DesignDescriptorMaterializer's typespecs: nettypes and type aliases, class
// members and specializations, builtin classes, interfaces and enums; the
// parameter default expressions, class relations and scope imports.
//
//===----------------------------------------------------------------------===//

#include "DesignDescriptorMaterializer.h"

#include "PrepareTopology.h"
#include "talos/Frontend/UPF.h"

#include "Detail.h"
#include "talos/Analysis/OperationAttributes.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/APInt.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"

#include <cmath>

using namespace mlir;

namespace talos::simlowering {

void DesignDescriptorMaterializer::emitNettypeAndAliasTypespecs() {
  uint64_t nextNettypeId = 0;
  for (semantic::SVNetTypeOp nettype : sourceNettypes) {
    FlatSymbolRefAttr owner = ownerAnchorFor(nettype);
    if (!owner)
      continue;
    ArrayAttr layers = typedefLayersFor(nettype);
    FailureOr<sim::VPITypeSemanticsAttr> target = makeVPITypeSemantics(
        nettype.getDataType(), getSemanticLocation(nettype), layers, nettype);
    StringRef hierarchy = getHierarchyName(nettype);
    StringRef debug = getDebugName(nettype);
    if (failed(target) || hierarchy.empty() || debug.empty()) {
      if (hierarchy.empty() || debug.empty())
        emitError(getSemanticLocation(nettype))
            << "VPI nettype is missing a hierarchy or debug name";
      invalid = true;
      continue;
    }
    FlatSymbolRefAttr directAlias;
    if (SymbolRefAttr reference = nettype.getAliasedNettypeSymbolAttr()) {
      semantic::SVNetTypeOp targetNettype = resolveSourceNettype(reference);
      directAlias = nettypeSymbols.lookup(targetNettype);
      if (!directAlias) {
        emitError(getSemanticLocation(nettype))
            << "VPI nettype alias target was not preserved";
        invalid = true;
        continue;
      }
    }
    FlatSymbolRefAttr resolutionFunction;
    if (SymbolRefAttr reference = nettype.getResolutionFunctionSymbolAttr()) {
      Operation *source = anchorsBySemanticReference.lookup(reference);
      resolutionFunction = anchorSymbols.lookup(source);
      if (!resolutionFunction) {
        emitError(getSemanticLocation(nettype))
            << "VPI nettype resolver anchor was not preserved";
        invalid = true;
        continue;
      }
    }
    sim::SimVPINettypeDeclOp::create(builder, getSemanticLocation(nettype),
                                     nettypeSymbols.lookup(nettype).getValue(),
                                     nextNettypeId++, scopes.lookup(nettype),
                                     owner.getValue(), hierarchy, debug,
                                     *target, directAlias, resolutionFunction);
  }
  for (semantic::SVTypeAliasTypeOp alias : typeAliases) {
    FlatSymbolRefAttr owner = ownerAnchorFor(alias);
    Operation *block = owner ? nullptr : proceduralOwnerFor(alias);
    if (!owner && !block)
      continue;
    auto semanticType = alias->getAttrOfType<TypeAttr>("semantic_type");
    ArrayAttr layers = typedefLayersFor(alias);
    FailureOr<sim::VPITypeSemanticsAttr> target =
        semanticType
            ? makeVPITypeSemantics(semanticType.getValue(),
                                   getSemanticLocation(alias), layers, alias)
            : FailureOr<sim::VPITypeSemanticsAttr>(failure());
    StringRef hierarchy = getHierarchyName(alias);
    StringRef debug = getDebugName(alias);
    if (!semanticType || failed(target) || hierarchy.empty() || debug.empty()) {
      if (!semanticType)
        emitError(getSemanticLocation(alias))
            << "VPI typedef is missing semantic type metadata";
      else if (hierarchy.empty() || debug.empty())
        emitError(getSemanticLocation(alias))
            << "VPI typedef is missing a hierarchy or debug name";
      invalid = true;
      continue;
    }
    if (!sim::vpiKindForTypespec(*target))
      continue;
    auto sourceTypeIdentity =
        alias->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName);
    FlatSymbolRefAttr symbol = aliasSymbols.lookup(alias);
    if (block) {
      scopedDeclarations.typespecs.push_back(
          {alias, block, symbol, nextTypespecId++, scopes.lookup(alias),
           hierarchy.str(), debug.str(), *target,
           sim::VPITypespecOrigin::Typedef, sourceTypeIdentity});
      pendingTypespecSymbols.insert(symbol);
    } else {
      sim::SimVPITypespecDeclOp::create(
          builder, getSemanticLocation(alias), symbol.getValue(),
          nextTypespecId++, scopes.lookup(alias), owner, hierarchy, debug,
          *target, sim::VPITypespecOrigin::Typedef, sourceTypeIdentity,
          TypeAttr{}, IntegerAttr{});
    }
    if (target->getKind() == sim::VPITypeKind::Enum)
      enumTypespecsByIdentity.try_emplace(getEnumIdentity(alias, *target),
                                          symbol);
  }
  for (const auto &[reference, alias] : aliasesBySymbolReference) {
    auto type = alias->getAttrOfType<TypeAttr>("semantic_type");
    if (!isCompileTimeOnlyInstanceMember(alias) || !type ||
        !isa<semantic::EnumType>(type.getValue()) ||
        !alias->hasAttr(vpiSourceTypeIdentityAttrName))
      continue;
    if (FlatSymbolRefAttr symbol = aliasSymbols.lookup(alias))
      enumTypespecsByIdentity.try_emplace(
          getEnumIdentity(alias, sim::VPITypeSemanticsAttr{}), symbol);
  }
}

void DesignDescriptorMaterializer::emitClassAndBuiltinTypespecs() {
  // Original generic declarations have their own type graph. Only exact
  // concrete source types are materialized here; an unresolved T property has
  // no IEEE variable kind until specialization and is never guessed from an
  // arbitrary instance of the generic class.
  SymbolTableCollection sourceTypeSymbols;
  DenseMap<Operation *, sim::VPITypeSemanticsAttr> lexicalDeclaredTypes;
  DenseMap<Operation *, FlatSymbolRefAttr> lexicalUnresolvedAliases;
  module.walk([&](Operation *definition) {
    if (!isa<semantic::SVGenericClassDefSymbolOp,
             semantic::SVSourceClassDefinitionSymbolOp>(definition))
      return;
    FlatSymbolRefAttr owner = anchorSymbols.lookup(definition);
    if (!owner)
      return;
    for (Operation *source : getChildren(definition)) {
      if (!isa<semantic::SVSourceClassPropertySymbolOp,
               semantic::SVSourceClassTypeAliasSymbolOp>(source))
        continue;
      Operation *declared = getChildren(source).front();
      sim::VPITypeSemanticsAttr target;
      Operation *referencedDeclaration = nullptr;
      if (auto concrete =
              dyn_cast<semantic::SVSourceDeclaredTypeOp>(declared)) {
        auto converted = makeVPITypeSemantics(concrete.getSemanticType(),
                                              getSemanticLocation(concrete),
                                              ArrayAttr{}, concrete);
        if (failed(converted)) {
          invalid = true;
          continue;
        }
        target = *converted;
      } else if (auto reference =
                     dyn_cast<semantic::SVSourceDeclaredTypeReferenceOp>(
                         declared)) {
        Operation *declaration = sourceTypeSymbols.lookupNearestSymbolFrom(
            reference, reference.getDeclarationAttr());
        referencedDeclaration = declaration;
        target = lexicalDeclaredTypes.lookup(declaration);
      }
      if (!target) {
        if (!isa<semantic::SVSourceClassTypeAliasSymbolOp>(source))
          continue;
        FlatSymbolRefAttr unresolved =
            lexicalUnresolvedAliases.lookup(referencedDeclaration);
        if (!unresolved &&
            isa_and_nonnull<semantic::SVSourceTypeParameterSymbolOp>(
                referencedDeclaration))
          unresolved = anchorSymbols.lookup(referencedDeclaration);
        if (!unresolved)
          continue;
        std::string name =
            "__talos_vpi_source_typedef_" + std::to_string(nextTypespecId);
        auto alias = sim::SimVPIUnresolvedTypeAliasDeclOp::create(
            builder, getSemanticLocation(source), name, nextTypespecId++,
            scopes.lookup(source), owner.getValue(), unresolved.getValue(),
            getHierarchyName(source), getDebugName(source));
        lexicalUnresolvedAliases[source] =
            FlatSymbolRefAttr::get(alias.getSymNameAttr());
        continue;
      }
      if (isa<semantic::SVSourceClassTypeAliasSymbolOp>(source)) {
        std::string name =
            "__talos_vpi_source_typedef_" + std::to_string(nextTypespecId);
        FlatSymbolRefAttr symbol =
            FlatSymbolRefAttr::get(builder.getContext(), name);
        SmallVector<Attribute> aliases{symbol};
        if (ArrayAttr previous = target.getTypedefAliases())
          llvm::append_range(aliases, previous);
        target = sim::VPITypeSemanticsAttr::get(
            builder.getContext(), target.getKind(), target.getIsSigned(),
            target.getIsFourState(), target.getName(), target.getSymbol(),
            target.getModport(), target.getRange(), target.getChildren(),
            target.getChildNames(), target.getIsTagged(), target.getIsSoft(),
            target.getBitWidth(), target.getSelectableWidth(),
            target.getBitstreamWidth(), target.getTagBits(),
            target.getQueueBound(), target.getWildcardIndex(),
            target.getChildOrdinals(), target.getChildPackedOffsets(),
            target.getChildRandTypes(), builder.getArrayAttr(aliases),
            target.getProjected());
        auto declaration = sim::SimVPITypespecDeclOp::create(
            builder, getSemanticLocation(source), name, nextTypespecId++,
            scopes.lookup(source), owner, getHierarchyName(source),
            getDebugName(source), target, sim::VPITypespecOrigin::Typedef,
            IntegerAttr{}, TypeAttr{}, IntegerAttr{});
        (void)declaration;
        lexicalDeclaredTypes[source] = target;
      } else {
        std::string name = "__talos_vpi_class_member_" +
                           std::to_string(nextSyntheticInventoryId);
        auto property = sim::SimVPIClassMemberDeclOp::create(
            builder, getSemanticLocation(source), builder.getStringAttr(name),
            builder.getI64IntegerAttr(nextSyntheticInventoryId++),
            builder.getI64IntegerAttr(scopes.lookup(source)), owner,
            FlatSymbolRefAttr{},
            builder.getStringAttr(getHierarchyName(source)),
            builder.getStringAttr(getDebugName(source)), target, IntegerAttr{},
            IntegerAttr{});
        property->setAttr(
            "vpi_properties",
            classPropertyFacts(source, sim::vpiKindForClassMember(target)));
      }
    }
  });

  // Class declarations and their fully resolved types have independent VPI
  // identities. The latter are shared by every variable of that class type,
  // including variables whose current value is null.
  // Keep source identities separate from declared typedef spellings. The
  // original standard package owns builtin typespecs, including specializations
  // observed only through a variable, field, parameter, or aggregate child.
  module.walk([&](semantic::SVPackageSymbolOp package) {
    hasStandardPackage |= getDebugName(package) == "std";
  });
  module.walk([&](semantic::SVClassTypeOp source) {
    if (source.getIsUninstantiated())
      return;
    Operation *parent = source->getParentOp();
    if (isa<semantic::SVGenericClassDefSymbolOp>(parent))
      parent = parent->getParentOp();
    auto package = dyn_cast<semantic::SVPackageSymbolOp>(parent);
    StringRef name = getDebugName(source);
    if (!package || getDebugName(package) != "std" ||
        (name != "process" && name != "semaphore" && name != "mailbox"))
      return;
    auto semantic = makeVPITypeSemantics(
        source.getSemanticType(), getSemanticLocation(source), {}, source);
    if (failed(semantic) || !isBuiltinVPIClass(semantic->getKind())) {
      emitError(getSemanticLocation(source))
          << "standard builtin class has no exact VPI semantic type";
      invalid = true;
      return;
    }
    builtinClassSources.try_emplace(sim::stripVPITypedefAliases(*semantic),
                                    source);
  });
  for (semantic::SVClassTypeOp classType : classes.sources) {
    auto builtin = classType->getAttrOfType<TypeAttr>(builtinBaseTypeAttrName);
    if (!builtin)
      continue;
    auto target = makeVPITypeSemantics(
        builtin.getValue(), getSemanticLocation(classType), {}, classType);
    if (failed(target)) {
      invalid = true;
      continue;
    }
    builtinBaseTypespecs[classType] =
        internBuiltinTypespec(*target, classType, /*requireSource=*/true);
  }
  for (semantic::SVClassTypeOp classType : classes.sources) {
    FlatSymbolRefAttr owner = classDefinitionSymbols.lookup(classType);
    if (!owner) {
      emitError(getSemanticLocation(classType))
          << "VPI class specialization is missing its lexical definition";
      invalid = true;
      continue;
    }
    FailureOr<sim::VPITypeSemanticsAttr> target =
        makeVPITypeSemantics(classType.getSemanticType(),
                             getSemanticLocation(classType), {}, classType);
    if (failed(target)) {
      invalid = true;
      continue;
    }
    auto declaration = sim::SimVPITypespecDeclOp::create(
        builder, getSemanticLocation(classType),
        classTypespecSymbols.lookup(classType).getValue(), nextTypespecId++,
        scopes.lookup(classType), owner, getHierarchyName(classType),
        getDebugName(classType), *target,
        sim::VPITypespecOrigin::ClassSpecialization, IntegerAttr{}, TypeAttr{},
        IntegerAttr{});
    retainClassLocalName(classType, declaration);
  }
  // Nonparameterized declarations still have separate lexical and resolved
  // member views. The executable method belongs to the canonical view so its
  // IO declarations and body remain reachable from live class objects.
  for (semantic::SVClassTypeOp classType : classes.sources) {
    if (hasSeparateLexicalClass(classType))
      continue;
    uint64_t ordinal = 0;
    for (Operation *child : getChildren(classType)) {
      semantic::SVSubroutineSymbolOp method = getClassMethod(child);
      Operation *source = method ? method.getOperation() : child;
      bool parameter =
          isa<semantic::SVParameterSymbolOp, semantic::SVTypeParameterSymbolOp>(
              source);
      bool constraint = isa<semantic::SVConstraintBlockSymbolOp>(source);
      sim::SimVPIObjectAnchorOp lexical = anchorDeclarations.lookup(source);
      if (!lexical ||
          (!parameter && !constraint && !classes.methodSymbols.count(method)))
        continue;
      auto specialized =
          cast<sim::SimVPIObjectAnchorOp>(builder.clone(*lexical));
      std::string symbolName =
          "__talos_vpi_anchor_" + std::to_string(nextSyntheticInventoryId);
      specialized.setSymNameAttr(builder.getStringAttr(symbolName));
      specialized.setInventoryIdAttr(
          builder.getI64IntegerAttr(nextSyntheticInventoryId++));
      specialized.setParentAttr(classTypespecSymbols.lookup(classType));
      specialized.setOwnerOrdinalAttr(builder.getI64IntegerAttr(ordinal++));
      if (parameter)
        addParameterView(source, specialized);
      if (method)
        sim::set<sim::metadata::VpiAnchor>(
            method, FlatSymbolRefAttr::get(specialized.getSymNameAttr()));
    }
  }
}

void DesignDescriptorMaterializer::emitParameterAndClassRelations() {
  // Each declaration view owns its original default independently of its
  // elaborated value. Exact sibling views remap symbolic parameter references;
  // no specialization supplies the unresolved lexical definition's payload.
  auto parameterTarget = [&](Operation *reference, FlatSymbolRefAttr symbol,
                             FlatSymbolRefAttr viewOwner) -> FlatSymbolRefAttr {
    Operation *source = SymbolTable::lookupNearestSymbolFrom(reference, symbol);
    auto found = parameterViews.find(source);
    if (found == parameterViews.end())
      return {};
    for (auto view : found->second)
      if (view.getParentAttr() == viewOwner)
        return FlatSymbolRefAttr::get(view.getSymNameAttr());
    return {};
  };
  auto sourceRelation = [&](Operation *source, FlatSymbolRefAttr from,
                            uint32_t selector, sim::VPIRelationMode mode,
                            uint64_t ordinal, FlatSymbolRefAttr to) {
    sim::SimVPIRelationDeclOp::create(
        builder, getSemanticLocation(source),
        sim::VPIObjectRefAttr::get(builder.getContext(), from), selector, mode,
        ordinal, sim::VPIObjectRefAttr::get(builder.getContext(), to));
  };
  auto expression =
      [&](auto &&self, Operation *node, FlatSymbolRefAttr parent,
          uint64_t ordinal, uint64_t scopeID,
          FlatSymbolRefAttr viewOwner) -> FailureOr<FlatSymbolRefAttr> {
    if (auto reference =
            dyn_cast<semantic::SVSourceParameterReferenceOp>(node)) {
      auto target =
          parameterTarget(reference, reference.getParameterAttr(), viewOwner);
      if (!target)
        return reference.emitOpError(
                   "original value reference has no exact parameter view"),
               failure();
      return target;
    }
    VPIKind kind;
    const reflection::VPISourceOperatorDescriptor *operation = nullptr;
    sim::VPITypeSemanticsAttr type;
    sim::FrozenConstantAttr value;
    if (auto unary = dyn_cast<semantic::SVSourceUnaryExpressionOp>(node)) {
      kind = VPIKind::Operation;
      auto name = semantic::stringifySVUnaryOperator(unary.getOperatorKind());
      operation = reflection::findVPISourceOperator(
          std::string_view(name.data(), name.size()), 1);
    } else if (auto binary =
                   dyn_cast<semantic::SVSourceBinaryExpressionOp>(node)) {
      kind = VPIKind::Operation;
      auto name = semantic::stringifySVBinaryOperator(binary.getOperatorKind());
      operation = reflection::findVPISourceOperator(
          std::string_view(name.data(), name.size()), 2);
    } else if (isa<semantic::SVSourceConditionalExpressionOp>(node)) {
      kind = VPIKind::Operation;
      operation = reflection::findVPISourceOperator("conditional", 3);
    } else if (isa<semantic::SVIntegerLiteralOp>(node)) {
      kind = VPIKind::Constant;
      Type sourceType =
          node->getAttrOfType<TypeAttr>("semantic_type").getValue();
      auto semantic =
          makeVPITypeSemantics(sourceType, getSemanticLocation(node), {}, node);
      auto normalized = getNormalizedSemanticType(node);
      if (failed(semantic) || failed(normalized))
        return failure();
      // A sized integer literal is one integral value. Slang may represent
      // its bits as a packed array, which is not a source array declaration.
      if (semantic->getKind() == sim::VPITypeKind::PackedArray) {
        *normalized = sim::getPackedScalarType(*normalized);
        auto width = sim::getPackedWidth(*normalized);
        if (!width)
          return failure();
        bool projected =
            semantic->getProjected() && semantic->getProjected().getValue();
        sourceType = semantic::IntegralType::get(
            builder.getContext(), *width, semantic->getIsSigned(),
            semantic->getIsFourState() && !projected, *width - 1, 0,
            semantic->getIsFourState() ? semantic::SVIntegralFlavor::Logic
                                       : semantic::SVIntegralFlavor::Generic);
        semantic = makeVPITypeSemantics(sourceType, getSemanticLocation(node),
                                        {}, node);
      }
      auto frozen = freezeConstantSpelling(
          *normalized, sourceType,
          node->getAttrOfType<StringAttr>("constant_value").getValue(),
          getSemanticLocation(node));
      if (failed(semantic) || failed(frozen))
        return failure();
      type = *semantic;
      value = *frozen;
    } else {
      return node->emitOpError("unsupported typed source default expression"),
             failure();
    }
    if (kind == VPIKind::Operation && !operation)
      return node->emitOpError(
                 "source default has no exact VPI operator encoding"),
             failure();
    std::string symbolName =
        "__talos_vpi_expression_" + std::to_string(nextSyntheticInventoryId);
    auto anchor = sim::SimVPIObjectAnchorOp::create(
        builder, getSemanticLocation(node), symbolName,
        nextSyntheticInventoryId++, static_cast<uint32_t>(kind), scopeID,
        parent, ordinal, builder.getStringAttr(""), builder.getStringAttr(""),
        UnitAttr{}, sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{},
        DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
        IntegerAttr{}, type, value, UnitAttr{}, FlatSymbolRefAttr{}, UnitAttr{},
        StringAttr{}, UnitAttr{});
    auto reference = FlatSymbolRefAttr::get(anchor.getSymNameAttr());
    if (kind == VPIKind::Operation || kind == VPIKind::Constant) {
      auto property = sim::VPIPropertyAttr::get(
          builder.getContext(),
          builder.getI32IntegerAttr(kind == VPIKind::Operation ? 39 : 40),
          builder.getI32IntegerAttr(operation ? operation->value : 7));
      anchor->setAttr("vpi_properties", sim::VPIPropertySetAttr::get(
                                            builder.getContext(),
                                            builder.getArrayAttr({property})));
    }
    if (operation) {
      uint64_t ownedOrdinal = 0;
      for (auto [index, child] : llvm::enumerate(getChildren(node))) {
        // Shared Parameter leaves have a source operand position but do
        // not consume an ordinal in this operation's owned inventory.
        auto operand =
            self(self, child, reference, ownedOrdinal, scopeID, viewOwner);
        if (!isa<semantic::SVSourceParameterReferenceOp>(child))
          ++ownedOrdinal;
        if (failed(operand))
          return failure();
        sourceRelation(
            node, reference,
            static_cast<uint32_t>(reflection::VPIRelationKind::OperandRel),
            sim::VPIRelationMode::Iterate, index, *operand);
      }
    }
    return reference;
  };
  for (Operation *source : parameterViewSources) {
    for (auto owner : parameterViews.lookup(source)) {
      FlatSymbolRefAttr ownerRef =
          FlatSymbolRefAttr::get(owner.getSymNameAttr());
      for (Operation *child : getChildren(source)) {
        FlatSymbolRefAttr target;
        if (auto reference =
                dyn_cast<semantic::SVSourceTypeReferenceDefaultOp>(child)) {
          target = parameterTarget(reference, reference.getParameterAttr(),
                                   owner.getParentAttr());
          if (!target) {
            reference.emitOpError(
                "original type reference has no exact parameter view");
            invalid = true;
            continue;
          }
        } else if (auto concrete =
                       dyn_cast<semantic::SVSourceTypeDefaultOp>(child)) {
          auto semantic = makeVPITypeSemantics(
              concrete.getSemanticType(), getSemanticLocation(concrete),
              typedefLayersFor(concrete), concrete);
          if (failed(semantic)) {
            invalid = true;
            continue;
          }
          std::string symbolName =
              "__talos_vpi_source_default_" + std::to_string(nextTypespecId);
          auto typespec = sim::SimVPITypespecDeclOp::create(
              builder, getSemanticLocation(concrete), symbolName,
              nextTypespecId++, owner.getEnclosingScopeId(), ownerRef, "", "",
              *semantic, sim::VPITypespecOrigin::SourceDefault, IntegerAttr{},
              TypeAttr{}, IntegerAttr{});
          target = FlatSymbolRefAttr::get(typespec.getSymNameAttr());
        } else if (auto value =
                       dyn_cast<semantic::SVSourceValueDefaultOp>(child)) {
          auto result =
              expression(expression, &value.getBody().front().front(), ownerRef,
                         0, owner.getEnclosingScopeId(), owner.getParentAttr());
          if (failed(result)) {
            invalid = true;
            continue;
          }
          target = *result;
        }
        if (target)
          sourceRelation(
              child, ownerRef,
              static_cast<uint32_t>(reflection::VPIRelationKind::ExprRel),
              sim::VPIRelationMode::Handle, 0, target);
      }
    }
  }

  auto emitClassRelation = [&](Location location, FlatSymbolRefAttr source,
                               uint32_t selector, sim::VPIRelationMode mode,
                               uint64_t ordinal, FlatSymbolRefAttr target) {
    sim::SimVPIRelationDeclOp::create(
        builder, location,
        sim::VPIObjectRefAttr::get(builder.getContext(), source), selector,
        mode, ordinal,
        sim::VPIObjectRefAttr::get(builder.getContext(), target));
  };
  llvm::DenseSet<std::pair<Attribute, Attribute>> derivedDefinitions;
  llvm::DenseMap<Attribute, uint64_t> nextDerivedOrdinal;
  llvm::DenseSet<Attribute> sourceExtendsDefinitions;
  llvm::DenseMap<Attribute, Attribute> lexicalBaseDefinitions;
  SmallVector<semantic::SVSourceClassExtendsOp> sourceExtends;
  module.walk([&](semantic::SVSourceClassExtendsOp clause) {
    sourceExtends.push_back(clause);
  });
  for (auto clause : sourceExtends) {
    Operation *source = clause->getParentOp();
    if (auto type = dyn_cast<semantic::SVClassTypeOp>(source);
        type && hasSeparateLexicalClass(type))
      continue;
    FlatSymbolRefAttr owner = anchorSymbols.lookup(source);
    if (!owner) {
      emitError(getSemanticLocation(clause))
          << "source extends has no exact lexical class owner";
      invalid = true;
      continue;
    }
    Operation *base = clause.getBaseDefinitionAttr()
                          ? lexicalClassSymbols.lookupSymbolIn(
                                module, clause.getBaseDefinitionAttr())
                          : nullptr;
    FlatSymbolRefAttr definition =
        base ? anchorSymbols.lookup(base) : FlatSymbolRefAttr{};
    // Preserve the existing resolved builtin path when it has an exact
    // canonical standard-class typespec. Source-only dependent builtin forms
    // remain explicitly unavailable instead of inventing a class definition.
    if (!definition && isa<semantic::SVClassTypeOp>(source) &&
        builtinBaseTypespecs.count(source))
      continue;
    sourceExtendsDefinitions.insert(owner);
    FlatSymbolRefAttr lexicalType;
    if (definition) {
      lexicalBaseDefinitions[owner] = definition;
      std::string name =
          "__talos_vpi_lexical_class_" + std::to_string(nextTypespecId);
      auto declaration = sim::SimVPILexicalClassTypespecDeclOp::create(
          builder, getSemanticLocation(clause), builder.getStringAttr(name),
          builder.getI64IntegerAttr(nextTypespecId++),
          builder.getI64IntegerAttr(scopes.lookup(source)), owner, definition,
          builder.getStringAttr(getDebugName(base)),
          clause.getParameterArgumentsAttr());
      lexicalType = FlatSymbolRefAttr::get(declaration.getSymNameAttr());
      if (!clause.getParameterArgumentsAttr()) {
        llvm::DenseMap<Operation *, semantic::SVSourceClassParameterActualOp>
            actuals;
        for (Operation *child : getChildren(clause)) {
          auto actual = cast<semantic::SVSourceClassParameterActualOp>(child);
          Operation *formal = lexicalClassSymbols.lookupSymbolIn(
              module, actual.getParameterAttr());
          actuals[formal] = actual;
        }
        uint64_t ordinal = 0;
        for (Operation *parameter : getChildren(base)) {
          if (!isa<semantic::SVSourceValueParameterSymbolOp,
                   semantic::SVSourceTypeParameterSymbolOp,
                   semantic::SVParameterSymbolOp,
                   semantic::SVTypeParameterSymbolOp>(parameter))
            continue;
          Attribute local = parameter->getAttr("is_local_param");
          if (isa_and_nonnull<UnitAttr>(local) ||
              (isa_and_nonnull<BoolAttr>(local) &&
               cast<BoolAttr>(local).getValue()))
            continue;
          auto formal = anchorSymbols.lookup(parameter);
          if (!formal) {
            emitError(getSemanticLocation(parameter))
                << "source class parameter has no exact lexical declaration";
            invalid = true;
            continue;
          }
          std::string assignmentName = "__talos_vpi_class_actual_" +
                                       std::to_string(nextSyntheticInventoryId);
          auto actual = actuals.lookup(parameter);
          auto assignment = sim::SimVPIClassParameterAssignDeclOp::create(
              builder,
              getSemanticLocation(actual ? actual.getOperation()
                                         : clause.getOperation()),
              builder.getStringAttr(assignmentName),
              builder.getI64IntegerAttr(nextSyntheticInventoryId++),
              builder.getI64IntegerAttr(scopes.lookup(source)), lexicalType,
              formal, builder.getI64IntegerAttr(ordinal++), FlatSymbolRefAttr{},
              actual ? actual.getUnavailableRhsAttr() : StringAttr{},
              actual ? actual.getIsNamedAttr() : UnitAttr{});
          if (!actual || actual.getUseDefaultAttr() ||
              actual.getUnavailableRhsAttr())
            continue;
          Operation *value = &actual.getBody().front().front();
          FlatSymbolRefAttr target;
          auto assignmentRef =
              FlatSymbolRefAttr::get(assignment.getSymNameAttr());
          if (auto reference =
                  dyn_cast<semantic::SVSourceTypeReferenceDefaultOp>(value)) {
            target =
                parameterTarget(reference, reference.getParameterAttr(), owner);
            if (!target) {
              reference.emitOpError(
                  "class type actual has no exact derived parameter view");
              invalid = true;
            }
          } else if (auto concrete =
                         dyn_cast<semantic::SVSourceTypeDefaultOp>(value)) {
            auto semantic = makeVPITypeSemantics(
                concrete.getSemanticType(), getSemanticLocation(concrete),
                typedefLayersFor(concrete), concrete);
            if (failed(semantic)) {
              invalid = true;
              continue;
            }
            std::string typeName =
                "__talos_vpi_source_actual_" + std::to_string(nextTypespecId);
            auto type = sim::SimVPITypespecDeclOp::create(
                builder, getSemanticLocation(concrete), typeName,
                nextTypespecId++, scopes.lookup(source), assignmentRef, "", "",
                *semantic, sim::VPITypespecOrigin::SourceDefault, IntegerAttr{},
                TypeAttr{}, IntegerAttr{});
            target = FlatSymbolRefAttr::get(type.getSymNameAttr());
          } else {
            auto result = expression(expression, value, assignmentRef, 0,
                                     scopes.lookup(source), owner);
            if (failed(result))
              invalid = true;
            else
              target = *result;
          }
          if (target)
            assignment.setRhsAttr(target);
        }
      }
    }
    std::string name =
        "__talos_vpi_extends_" + std::to_string(nextSyntheticInventoryId);
    StringAttr unavailable =
        definition ? StringAttr{} : clause.getUnavailableBaseAttr();
    if (!definition && !unavailable)
      unavailable = builder.getStringAttr(getDebugName(base));
    sim::SimVPIClassExtendsDeclOp::create(
        builder, getSemanticLocation(clause), builder.getStringAttr(name),
        builder.getI64IntegerAttr(nextSyntheticInventoryId++),
        builder.getI64IntegerAttr(scopes.lookup(source)), owner, lexicalType,
        unavailable, clause.getConstructorArgumentsAttr());
  }
  // Older authored source IR may encode a nonparameterized base solely by
  // its exact class handle. Include those declaration edges when walking an
  // unused generic descendant, without choosing a generic specialization.
  for (semantic::SVClassTypeOp type : classes.sources) {
    if (hasSeparateLexicalClass(type))
      continue;
    auto baseType = dyn_cast_or_null<semantic::ClassHandleType>(
        type.getBaseClass().value_or(Type{}));
    auto base = baseType ? classes.semanticClasses.lookup(
                               baseType.getClassName().getLeafReference())
                         : semantic::SVClassTypeOp{};
    if (!base || hasSeparateLexicalClass(base))
      continue;
    auto owner = classDefinitionSymbols.lookup(type);
    auto definition = classDefinitionSymbols.lookup(base);
    if (owner && definition)
      lexicalBaseDefinitions.try_emplace(owner, definition);
  }
  // The source graph exists even when no specialization was materialized.
  // Preserve transitive lexical descendants in deterministic declaration order.
  for (auto clause : sourceExtends) {
    FlatSymbolRefAttr definition = anchorSymbols.lookup(clause->getParentOp());
    Attribute ancestor = lexicalBaseDefinitions.lookup(definition);
    llvm::DenseSet<Attribute> visited;
    while (ancestor) {
      if (!visited.insert(ancestor).second) {
        emitError(getSemanticLocation(clause))
            << "source class inheritance contains a cycle";
        invalid = true;
        break;
      }
      if (derivedDefinitions.insert({ancestor, definition}).second)
        emitClassRelation(getSemanticLocation(clause),
                          cast<FlatSymbolRefAttr>(ancestor), 727,
                          sim::VPIRelationMode::Iterate,
                          nextDerivedOrdinal[ancestor]++, definition);
      ancestor = lexicalBaseDefinitions.lookup(ancestor);
    }
  }
  for (semantic::SVClassTypeOp classType : classes.sources) {
    auto builtin = classType->getAttrOfType<TypeAttr>(builtinBaseTypeAttrName);
    auto baseType = dyn_cast_or_null<semantic::ClassHandleType>(
        builtin ? builtin.getValue()
                : classType.getBaseClass().value_or(Type{}));
    if (!baseType)
      continue;
    semantic::SVClassTypeOp baseClass =
        builtin ? semantic::SVClassTypeOp{}
                : classes.semanticClasses.lookup(
                      baseType.getClassName().getLeafReference());
    FlatSymbolRefAttr baseTypespec =
        builtin ? builtinBaseTypespecs.lookup(classType)
                : classTypespecSymbols.lookup(baseClass);
    FlatSymbolRefAttr definition = classDefinitionSymbols.lookup(classType);
    FlatSymbolRefAttr baseDefinition = classDefinitionSymbols.lookup(baseClass);
    if (!baseTypespec || !definition || (!builtin && !baseDefinition)) {
      emitError(getSemanticLocation(classType))
          << "VPI class inheritance cannot resolve its base class identity";
      invalid = true;
      continue;
    }
    emitClassRelation(getSemanticLocation(classType),
                      classTypespecSymbols.lookup(classType), 677,
                      sim::VPIRelationMode::Handle, 0, baseTypespec);
    // Unlike the specialization inventory, 37.31 does not restrict derived
    // definitions to immediate inheritance. Walk the ancestry of each
    // concrete type and deduplicate definitions reached by multiple generic
    // specializations.
    llvm::SmallPtrSet<Operation *, 8> ancestors;
    for (semantic::SVClassTypeOp ancestor = baseClass; ancestor;) {
      if (!ancestors.insert(ancestor).second) {
        emitError(getSemanticLocation(classType))
            << "VPI class inheritance contains a cycle";
        invalid = true;
        break;
      }
      FlatSymbolRefAttr ancestorDefinition =
          classDefinitionSymbols.lookup(ancestor);
      if (!ancestorDefinition) {
        emitError(getSemanticLocation(classType))
            << "VPI class inheritance cannot resolve an ancestor definition";
        invalid = true;
        break;
      }
      if (derivedDefinitions.insert({ancestorDefinition, definition}).second)
        emitClassRelation(getSemanticLocation(classType), ancestorDefinition,
                          727, sim::VPIRelationMode::Iterate,
                          nextDerivedOrdinal[ancestorDefinition]++, definition);
      auto ancestorBase = dyn_cast_or_null<semantic::ClassHandleType>(
          ancestor.getBaseClass().value_or(Type{}));
      ancestor = ancestorBase
                     ? classes.semanticClasses.lookup(
                           ancestorBase.getClassName().getLeafReference())
                     : semantic::SVClassTypeOp{};
    }

    // A nonparameterized class typespec may also represent the lexical
    // construct. Parameterized lexical extends expressions need their own
    // unresolved source typespec, rather than one chosen specialization.
    if (sourceExtendsDefinitions.contains(definition) ||
        hasSeparateLexicalClass(classType) ||
        (baseClass && hasSeparateLexicalClass(baseClass)))
      continue;
    std::string symbolName =
        "__talos_vpi_anchor_" + std::to_string(nextSyntheticInventoryId);
    auto extends = sim::SimVPIObjectAnchorOp::create(
        builder, getSemanticLocation(classType), symbolName,
        nextSyntheticInventoryId++, static_cast<uint32_t>(VPIKind::Extends),
        scopes.lookup(classType), definition, nextAnchorOrdinal[classType]++,
        builder.getStringAttr(
            (getHierarchyName(classType) + "::extends").str()),
        builder.getStringAttr("extends"), UnitAttr{},
        sim::VPIObjectBackingAttr{}, DenseI64ArrayAttr{}, DenseI64ArrayAttr{},
        DenseI64ArrayAttr{}, DenseI64ArrayAttr{}, IntegerAttr{},
        sim::VPITypeSemanticsAttr{}, sim::FrozenConstantAttr{}, UnitAttr{},
        FlatSymbolRefAttr{}, UnitAttr{}, StringAttr{}, UnitAttr{});
    FlatSymbolRefAttr extendsRef =
        FlatSymbolRefAttr::get(extends.getSymNameAttr());
    emitClassRelation(getSemanticLocation(classType), definition, 677,
                      sim::VPIRelationMode::Handle, 0, extendsRef);
    emitClassRelation(getSemanticLocation(classType), extendsRef, 652,
                      sim::VPIRelationMode::Handle, 0, definition);
    emitClassRelation(getSemanticLocation(classType), extendsRef, 630,
                      sim::VPIRelationMode::Handle, 0, baseTypespec);
  }
}

void DesignDescriptorMaterializer::emitInterfaceTypespecs() {
  struct InterfaceTypespec {
    SymbolRefAttr identity;
    StringAttr modport;
    semantic::SVInstanceBodySymbolOp representative;
    // The first declaration whose type names the interface with any modport,
    // else the first other operation, else the interface body itself. Every
    // modport typespec shares the owner of its interface typespec.
    Operation *declaration;
  };
  SmallVector<InterfaceTypespec> interfaceTypespecs;
  llvm::DenseSet<Attribute> interfaceTypespecKeys;
  llvm::DenseMap<Attribute, Operation *> interfaceDeclarations;
  llvm::DenseMap<Attribute, semantic::SVInstanceBodySymbolOp> interfaceBodies;
  llvm::DenseMap<Attribute, semantic::SVInstanceSymbolOp>
      interfaceInstancesByIdentity;
  SmallVector<SymbolRefAttr> interfaceIdentityOrder;
  semanticRoot.walk([&](semantic::SVInstanceSymbolOp instance) {
    auto indexInstance = [&](SymbolRefAttr reference) {
      auto [found, inserted] =
          interfaceInstancesByIdentity.try_emplace(reference, instance);
      if (!inserted && found->second != instance) {
        emitError(getSemanticLocation(instance))
            << "VPI interface identity collides with another semantic "
               "instance "
            << reference;
        invalid = true;
      }
    };
    indexInstance(getSemanticSymbolReference(instance, true));
    indexInstance(getSemanticSymbolReference(instance));
  });
  semanticRoot.walk([&](semantic::SVInstanceBodySymbolOp body) {
    if (auto identity =
            body->getAttrOfType<SymbolRefAttr>("virtual_interface_identity"))
      if (interfaceBodies.try_emplace(identity, body).second)
        interfaceIdentityOrder.push_back(identity);
  });
  auto findInterfaceBody = [&](SymbolRefAttr identity) {
    auto found = interfaceBodies.find(identity);
    if (found != interfaceBodies.end())
      return found->second;
    auto instance = interfaceInstancesByIdentity.find(identity);
    if (instance == interfaceInstancesByIdentity.end())
      return semantic::SVInstanceBodySymbolOp{};
    for (Operation *child : getChildren(instance->second))
      if (auto body = dyn_cast<semantic::SVInstanceBodySymbolOp>(child))
        return body;
    return semantic::SVInstanceBodySymbolOp{};
  };
  auto addInterfaceTypespec = [&](SymbolRefAttr identity, StringAttr modport,
                                  Operation *declaration) {
    if (!identity || !modport)
      return;
    Operation *&firstDeclaration = interfaceDeclarations[identity];
    if (!firstDeclaration)
      firstDeclaration = declaration;
    Attribute key = builder.getArrayAttr({identity, modport});
    if (!interfaceTypespecKeys.insert(key).second)
      return;
    semantic::SVInstanceBodySymbolOp representative =
        findInterfaceBody(identity);
    if (!representative) {
      emitError(getSemanticLocation(declaration))
          << "VPI virtual-interface typespec cannot resolve elaborated "
             "interface identity "
          << identity;
      invalid = true;
      return;
    }
    interfaceTypespecs.push_back(
        {identity, modport, representative, firstDeclaration});
  };
  llvm::DenseSet<Type> inspectedInterfaceTypes;
  // A walked attribute value has inspected every type it contains.
  llvm::DenseSet<Attribute> inspectedAttributes;
  auto inspectOperation = [&](Operation *op) {
    auto inspectType = [&](Type type) {
      if (!inspectedInterfaceTypes.insert(type).second)
        return;
      type.walk([&](semantic::VirtualInterfaceType interface) {
        addInterfaceTypespec(interface.getInterfaceName(),
                             interface.getModport(), op);
        addInterfaceTypespec(interface.getInterfaceName(),
                             builder.getStringAttr(""), op);
      });
    };
    for (NamedAttribute named : analysis::collectAttributes(op))
      if (inspectedAttributes.insert(named.getValue()).second)
        named.getValue().walk(inspectType);
    for (Type type : op->getOperandTypes())
      inspectType(type);
    for (Type type : op->getResultTypes())
      inspectType(type);
    for (Region &region : op->getRegions())
      for (Block &block : region)
        for (BlockArgument argument : block.getArguments())
          inspectType(argument.getType());
  };
  // A declaration (a symbol: variable, class property, formal argument,
  // typedef) names the interface where the virtual interface is declared; an
  // expression, such as a port connection outside the declaring instance's
  // body, may name it elsewhere. Declarations therefore choose first.
  semanticRoot.walk([&](Operation *op) {
    if (isa<SymbolOpInterface>(op))
      inspectOperation(op);
  });
  semanticRoot.walk([&](Operation *op) {
    if (!isa<SymbolOpInterface>(op))
      inspectOperation(op);
  });
  // Declarations come first so that an interface instance a virtual interface
  // refers to, which also carries its identity, does not stand in for the
  // declaration. A body no type names still gets its unqualified typespec.
  for (SymbolRefAttr identity : interfaceIdentityOrder)
    addInterfaceTypespec(identity, builder.getStringAttr(""),
                         interfaceBodies.lookup(identity));
  llvm::sort(interfaceTypespecs,
             [](const InterfaceTypespec &left, const InterfaceTypespec &right) {
               if (left.identity != right.identity) {
                 std::string leftText, rightText;
                 llvm::raw_string_ostream(leftText) << left.identity;
                 llvm::raw_string_ostream(rightText) << right.identity;
                 return leftText < rightText;
               }
               return left.modport.getValue() < right.modport.getValue();
             });
  // vpiInstance returns "the immediate instance (package, module, interface,
  // or program) in which the object is instantiated" (IEEE 1800-2023 37.10,
  // detail 3), and the generated traversal model, from the 37.25 diagram, lets
  // only an instance iterate typespecs through vpiTypespec. A virtual
  // interface declared in a class, a subroutine or a statement block
  // therefore gives its typespec to the nearest enclosing anchored operation
  // whose kind iterates it, found by walking out from the first declaration
  // that names it.
  auto interfaceTypespecOwnerFor = [&](Operation *declaration) -> Operation * {
    for (Operation *cursor = declaration; cursor;
         cursor = cursor->getParentOp()) {
      if (!anchorSymbols.lookup(cursor))
        continue;
      const auto *edge = reflection::findVPITraversal(
          static_cast<uint32_t>(anchorKinds.lookup(cursor)),
          static_cast<uint32_t>(VPIKind::Typespec),
          reflection::VPITraversalMode::Iterate);
      if (edge &&
          reflection::vpiObjectSetContains(
              edge->targets, static_cast<uint32_t>(VPIKind::InterfaceTypespec)))
        return cursor;
    }
    return nullptr;
  };
  struct InterfaceTypespecView {
    StringAttr definitionName;
    FlatSymbolRefAttr parent;
  };
  llvm::DenseMap<Attribute, InterfaceTypespecView> interfaceViewsByType;
  for (const InterfaceTypespec &entry : interfaceTypespecs) {
    Type type = semantic::VirtualInterfaceType::get(
        builder.getContext(), entry.identity, entry.modport);
    FailureOr<sim::VPITypeSemanticsAttr> target =
        makeVPITypeSemantics(type, getSemanticLocation(entry.representative),
                             {}, entry.representative);
    if (failed(target)) {
      invalid = true;
      continue;
    }
    std::string identity;
    llvm::raw_string_ostream(identity) << entry.identity;
    StringRef debug = getDebugName(entry.representative);
    if (debug.empty()) {
      emitError(getSemanticLocation(entry.representative))
          << "VPI interface typespec is missing its definition name";
      invalid = true;
      continue;
    }
    // A virtual-interface body that Slang materialized outside every
    // instance and that no declaration names describes no VPI object.
    Operation *owner = interfaceTypespecOwnerFor(entry.declaration);
    if (!owner)
      continue;
    StringAttr symbolName = getSimulationVirtualInterfaceTypespecSymbol(
        entry.identity, entry.modport);
    sim::SimVPITypespecDeclOp::create(
        builder, getSemanticLocation(entry.representative),
        symbolName.getValue(), nextTypespecId++, scopes.lookup(owner),
        anchorSymbols.lookup(owner), identity, debug, *target,
        sim::VPITypespecOrigin::Interface, IntegerAttr{}, TypeAttr{},
        IntegerAttr{});
    const bool qualified = !entry.modport.getValue().empty();
    auto parent = qualified
                      ? FlatSymbolRefAttr::get(
                            getSimulationVirtualInterfaceTypespecSymbol(
                                entry.identity, builder.getStringAttr("")))
                      : FlatSymbolRefAttr{};
    auto name = qualified
                    ? entry.modport
                    : sim::get<sim::metadata::VpiDefinitionName>(entry.representative);
    if (!name)
      name = builder.getStringAttr(debug);
    interfaceViewsByType.try_emplace(FlatSymbolRefAttr::get(symbolName),
                                     InterfaceTypespecView{name, parent});
  }
  // Interface typespec aliases retain their own names while exposing the
  // definition and modport parent of the resolved specialization
  // (LRM 68414–68423). An array's element uses its canonical typespec.
  SmallVector<sim::SimVPITypespecDeclOp> typespecInventory;
  if (preserveVPIMethodBindings)
    llvm::append_range(typespecInventory, design.getOps<sim::SimVPITypespecDeclOp>());
  for (auto declaration : typespecInventory) {
    auto target = declaration.getTargetType();
    if (target.getKind() != sim::VPITypeKind::VirtualInterface)
      continue;
    auto view = interfaceViewsByType.find(target.getSymbol());
    if (view == interfaceViewsByType.end()) {
      declaration.emitOpError("has no canonical VPI interface typespec");
      invalid = true;
      continue;
    }
    constexpr uint32_t definitionNameProperty = 9;
    declaration->setAttr("vpi_properties", sim::VPIPropertySetAttr::get(
        builder.getContext(), builder.getArrayAttr({sim::VPIPropertyAttr::get(
            builder.getContext(), builder.getI32IntegerAttr(definitionNameProperty),
            view->second.definitionName)})));
    if (auto parent = view->second.parent)
      sim::SimVPIRelationDeclOp::create(
          builder, declaration.getLoc(),
          sim::VPIObjectRefAttr::get(builder.getContext(),
                                     FlatSymbolRefAttr::get(declaration)),
          uint32_t(reflection::VPIRelationKind::ParentRel),
          sim::VPIRelationMode::Handle, 0,
          sim::VPIObjectRefAttr::get(builder.getContext(), parent));
  }
}

LogicalResult DesignDescriptorMaterializer::emitEnumTypespecsAndImports() {
  // Materialize a standalone enum typespec when no typedef declaration names
  // the exact Slang type identity.  Identity, rather than a hierarchy display
  // string, is the relation key so same-named `$unit` enums remain distinct.
  struct EnumValueInventory {
    semantic::SVEnumValueSymbolOp operation;
    sim::VPITypeSemanticsAttr type;
    Attribute identity;
    FlatSymbolRefAttr owner;
    Operation *block;
    StringAttr constant;
  };
  SmallVector<EnumValueInventory> enumValues;
  module.walk([&](semantic::SVEnumValueSymbolOp enumValue) {
    FlatSymbolRefAttr owner = ownerAnchorFor(enumValue);
    Operation *block = owner ? nullptr : proceduralOwnerFor(enumValue);
    if (!owner && !block)
      return;
    auto semanticType = enumValue->getAttrOfType<TypeAttr>("semantic_type");
    auto constant = enumValue->getAttrOfType<StringAttr>("constant_value");
    StringRef name = getDebugName(enumValue);
    if (!semanticType || !isa<semantic::EnumType>(semanticType.getValue()) ||
        !constant || name.empty()) {
      emitError(getSemanticLocation(enumValue))
          << "VPI enum constant is missing semantic type, exact typespec, "
             "name, or value";
      invalid = true;
      return;
    }
    FailureOr<sim::VPITypeSemanticsAttr> target = makeVPITypeSemantics(
        semanticType.getValue(), getSemanticLocation(enumValue), {}, enumValue);
    if (failed(target)) {
      invalid = true;
      return;
    }
    if (target->getKind() != sim::VPITypeKind::Enum) {
      emitError(getSemanticLocation(enumValue))
          << "VPI enum constant does not describe an enum type";
      invalid = true;
      return;
    }
    Attribute identity = getEnumIdentity(enumValue, *target);
    // The typedef of the interface's instance lists its own constants.
    if (isCompileTimeOnlyInstanceMember(enumValue) &&
        enumTypespecsByIdentity.count(identity))
      return;
    // A value can join an existing typedef typespec through its lexical
    // identity. Creating a new anonymous typespec, however, requires the
    // frontend's exact source-type identity; otherwise identically named
    // anonymous enums in the same owner cannot be distinguished.
    if (!enumTypespecsByIdentity.count(identity) &&
        !enumValue->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName))
      return;
    enumValues.push_back(
        {enumValue, *target, identity, owner, block, constant});
  });

  llvm::DenseMap<Attribute, size_t> anonymousEnumRepresentatives;
  SmallVector<Attribute> anonymousEnumIdentities;
  for (auto [index, enumValue] : llvm::enumerate(enumValues)) {
    Attribute identity = enumValue.identity;
    if (!enumTypespecsByIdentity.count(identity) &&
        anonymousEnumRepresentatives.try_emplace(identity, index).second)
      anonymousEnumIdentities.push_back(identity);
  }
  for (Attribute identity : anonymousEnumIdentities) {
    const EnumValueInventory &inventory =
        enumValues[anonymousEnumRepresentatives.lookup(identity)];
    semantic::SVEnumValueSymbolOp enumValue = inventory.operation;
    sim::VPITypeSemanticsAttr target = inventory.type;
    StringRef hierarchy = getHierarchyName(enumValue);
    StringRef name = target.getName() ? target.getName().getValue()
                                      : getDebugName(enumValue);
    size_t separator = hierarchy.rfind('.');
    size_t namespaceSeparator = hierarchy.rfind("::");
    if (namespaceSeparator != StringRef::npos &&
        (separator == StringRef::npos || namespaceSeparator > separator))
      separator = namespaceSeparator;
    if (separator != StringRef::npos)
      hierarchy = hierarchy.take_front(separator);
    // Slang spells a compilation-unit anonymous enumerator as ".NAME".
    // The typespec is unindexed and its exact owner and source type identity
    // distinguish it even when several units share this display prefix.
    if (hierarchy.empty() &&
        isa<semantic::SVCompilationUnitSymbolOp>(enumValue->getParentOp()))
      hierarchy = "$unit";
    if (hierarchy.empty() || name.empty()) {
      emitError(getSemanticLocation(enumValue))
          << "VPI enum typespec is missing source names";
      invalid = true;
      continue;
    }
    auto sourceTypeIdentity =
        enumValue->getAttrOfType<IntegerAttr>(vpiSourceTypeIdentityAttrName);
    std::string symbolName =
        "__talos_vpi_enum_typespec_" + std::to_string(nextTypespecId);
    FlatSymbolRefAttr symbol =
        FlatSymbolRefAttr::get(builder.getContext(), symbolName);
    if (inventory.block) {
      scopedDeclarations.typespecs.push_back(
          {enumValue, inventory.block, symbol, nextTypespecId++,
           scopes.lookup(enumValue), hierarchy.str(), name.str(), target,
           sim::VPITypespecOrigin::AnonymousEnum, sourceTypeIdentity});
      pendingTypespecSymbols.insert(symbol);
    } else {
      sim::SimVPITypespecDeclOp::create(
          builder, getSemanticLocation(enumValue), symbolName, nextTypespecId++,
          scopes.lookup(enumValue), inventory.owner, hierarchy, name, target,
          sim::VPITypespecOrigin::AnonymousEnum, sourceTypeIdentity, TypeAttr{},
          IntegerAttr{});
    }
    enumTypespecsByIdentity[identity] = symbol;
  }

  SymbolTableCollection importSymbols;
  for (auto [source, references] : importSources) {
    Operation *owner = source;
    if (!isa<semantic::SVStatementBlockSymbolOp>(source)) {
      auto anchor = anchorDeclarations.lookup(source);
      if (!anchor)
        continue;
      if (!reflection::findVPITraversal(
              anchor.getVpiKind(),
              uint32_t(reflection::VPIRelationKind::ImportRel),
              reflection::VPITraversalMode::Iterate))
        return source->emitOpError("VPI imports require a lexical scope"),
               failure();
      owner = anchor;
    }
    SmallVector<Operation *> targets;
    for (Attribute attribute : references) {
      auto reference = dyn_cast<SymbolRefAttr>(attribute);
      Operation *target =
          reference ? importSymbols.lookupSymbolIn(module, reference) : nullptr;
      if (!target || !target->getParentOfType<semantic::SVPackageSymbolOp>())
        return source->emitOpError(
                   "VPI import must reference a package declaration"),
               failure();
      targets.push_back(target);
    }
    scopeImports.emplace_back(owner, std::move(targets));
  }

  uint64_t nextEnumConstId = 0;
  llvm::DenseMap<Attribute, uint64_t> nextEnumOrdinal;
  for (const EnumValueInventory &inventory : enumValues) {
    semantic::SVEnumValueSymbolOp enumValue = inventory.operation;
    StringRef name = getDebugName(enumValue);
    FlatSymbolRefAttr typespec =
        enumTypespecsByIdentity.lookup(inventory.identity);
    if (!typespec) {
      emitError(getSemanticLocation(enumValue))
          << "VPI enum constant cannot resolve its exact enum typespec";
      invalid = true;
      continue;
    }
    auto frozen = freezeSemanticConstant(enumValue);
    if (failed(frozen)) {
      invalid = true;
      continue;
    }
    if (pendingTypespecSymbols.contains(typespec)) {
      scopedDeclarations.constants.push_back(
          {enumValue, nextEnumConstId++, nextEnumOrdinal[inventory.identity]++,
           typespec, name.str(), inventory.constant.getValue().str(), *frozen});
    } else {
      auto declaration = sim::SimVPIEnumConstDeclOp::create(
          builder, getSemanticLocation(enumValue), nextEnumConstId++,
          nextEnumOrdinal[inventory.identity]++, typespec.getValue(), name,
          inventory.constant.getValue(), *frozen);
      scopedDeclarations.enumConstants.try_emplace(enumValue, declaration);
    }
  }
  return success();
}

} // namespace talos::simlowering
