//===- FrontendSourceClasses.cpp - Importer source classes ----------------===//
//
// Classes as written in the source: nested classes, data members, extends
// clauses, constraints and methods of a class definition.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

using namespace mlir;

namespace talos::frontend {

const slang::ast::Symbol &SlangASTImporter::sourceClassDefinition(
    const slang::ast::Symbol &symbol) const {
  if (auto found = sourceClassDefinitions.find(&symbol);
      found != sourceClassDefinitions.end())
    return *found->second;
  if (symbol.kind == slang::ast::SymbolKind::ClassType)
    if (auto *generic = symbol.as<slang::ast::ClassType>().genericClass)
      return sourceClassDefinition(*generic);
  const auto *scope = symbol.getParentScope();
  if (scope && scope->asSymbol().kind == slang::ast::SymbolKind::ClassType) {
    const auto &parent = sourceClassDefinition(scope->asSymbol());
    if (auto found = nestedSourceClasses.find({&parent, symbol.getSyntax()});
        found != nestedSourceClasses.end())
      return *found->second;
  }
  return symbol;
}

SlangASTImporter::SymbolPath
SlangASTImporter::sourceClassPath(const slang::ast::Symbol &symbol) {
  auto found = sourceClassPaths.find(&symbol);
  return found == sourceClassPaths.end() ? getSymbolPaths(symbol)
                                         : found->second;
}

SlangASTImporter::SymbolPath
SlangASTImporter::sourceClassMemberPath(const slang::ast::Symbol &definition,
                                        std::string_view member) {
  SymbolPath path = sourceClassPath(definition);
  for (std::string *spelling : {&path.compiler, &path.authored})
    *spelling += "::" + std::string(member);
  return path;
}

void SlangASTImporter::importSourceNestedClass(
    const slang::ast::Symbol &definition, const slang::ast::Symbol &member) {
  if (!member.getSyntax())
    return;
  const slang::ast::ClassType *source = nullptr;
  const bool parameterized =
      member.kind == slang::ast::SymbolKind::GenericClassDef;
  if (parameterized) {
    const auto &invalid = member.as<slang::ast::GenericClassDefSymbol>()
                              .getInvalidSpecialization();
    if (!invalid.isClass())
      return;
    source = &invalid.as<slang::ast::ClassType>();
  } else {
    source = &member.as<slang::ast::ClassType>();
  }
  auto attrs = originalSourceAttributes(getSourceRange(member));
  attrs.set("sym_name", getInternalSymbolName(member));
  attrs.set("name", builder.getStringAttr(member.name));
  SymbolPath hierarchy = sourceClassMemberPath(definition, member.name);
  setHierarchicalName(attrs, hierarchy);
  attrs.set("is_abstract", builder.getBoolAttr(source->isAbstract));
  attrs.set("is_interface", builder.getBoolAttr(source->isInterface));
  attrs.set("is_final", builder.getBoolAttr(source->isFinal));
  attrs.set("is_parameterized", builder.getBoolAttr(parameterized));
  auto declaration = slangir::SourceClassDefinitionSymbolOp::create(
      builder, sourceLocation(member.location), TypeRange{}, ValueRange{},
      attrs.getAttrs());
  auto &body = declaration.getBody().emplaceBlock();
  nestedSourceClasses[{&definition, member.getSyntax()}] = &member;
  sourceClassDefinitions[&member] = &member;
  sourceClassDefinitions[source] = &member;
  sourceClassPaths[&member] = std::move(hierarchy);
  currentSymbolPath.push_back(getInternalSymbolName(member).getValue().str());
  emittedSymbolPaths.try_emplace(&member, currentSymbolPath);
  emittedSymbolOperations.try_emplace(&member, declaration);
  {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(&body);
    importSourceClassMembers(member, *source);
  }
  currentSymbolPath.pop_back();
}

void SlangASTImporter::importSourceClassDataMember(
    const slang::ast::Symbol &member, const slang::ast::Symbol &definition,
    const OriginalParameterMap &types) {
  auto attrs = originalSourceAttributes(getSourceRange(member));
  attrs.set("sym_name", getInternalSymbolName(member));
  attrs.set("name", builder.getStringAttr(member.name));
  setHierarchicalName(attrs, sourceClassMemberPath(definition, member.name));
  const slang::ast::DeclaredType *declared = nullptr;
  Operation *operation = nullptr;
  if (member.kind == slang::ast::SymbolKind::ClassProperty) {
    const auto &property = member.as<slang::ast::ClassPropertySymbol>();
    if (!property.getSyntax() ||
        property.flags.has(slang::ast::VariableFlags::CompilerGenerated))
      return;
    attrs.set("lifetime",
              slangir::VariableLifetimeAttr::get(
                  builder.getContext(), convertEnum(property.lifetime)));
    attrs.set("member_visibility",
              slangir::VisibilityAttr::get(builder.getContext(),
                                           convertEnum(property.visibility)));
    attrs.set("rand_mode",
              slangir::RandModeAttr::get(builder.getContext(),
                                         convertEnum(property.randMode)));
    if (property.flags.has(slang::ast::VariableFlags::Const))
      attrs.set("is_const", builder.getUnitAttr());
    operation = slangir::SourceClassPropertySymbolOp::create(
        builder, sourceLocation(member.location), TypeRange{}, ValueRange{},
        attrs.getAttrs());
    declared = property.getDeclaredType();
  } else {
    const auto &alias = member.as<slang::ast::TypeAliasType>();
    attrs.set("member_visibility",
              slangir::VisibilityAttr::get(builder.getContext(),
                                           convertEnum(alias.visibility)));
    operation = slangir::SourceClassTypeAliasSymbolOp::create(
        builder, sourceLocation(member.location), TypeRange{}, ValueRange{},
        attrs.getAttrs());
    declared = &alias.targetType;
  }
  operation->getRegion(0).emplaceBlock();
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPointToStart(&operation->getRegion(0).front());
  importSourceDeclaredType(*declared, member, types);
}

void SlangASTImporter::importSourceClassExtends(
    const slang::ast::Symbol &definition, const slang::ast::ClassType &source) {
  sourceClassSyntaxOwners[&definition] = &source;
  const auto *syntax =
      definition.getSyntax()
          ? definition.getSyntax()
                ->as_if<slang::syntax::ClassDeclarationSyntax>()
          : nullptr;
  if (!syntax || !syntax->extendsClause || source.isInterface)
    return;
  const auto &clause = *syntax->extendsClause;
  const slang::syntax::NameSyntax *name = clause.baseName;
  const slang::ast::Scope *scope = &source;
  bool packageQualified = false;
  if (const auto *qualified = name->as_if<slang::syntax::ScopedNameSyntax>()) {
    const auto *package =
        qualified->left->as_if<slang::syntax::IdentifierNameSyntax>();
    scope = package ? source.getCompilation().getPackage(
                          package->identifier.valueText())
                    : nullptr;
    name = qualified->right;
    packageQualified = true;
  }
  std::string_view identifier;
  const slang::syntax::ParameterValueAssignmentSyntax *parameters = nullptr;
  if (auto *plain = name->as_if<slang::syntax::IdentifierNameSyntax>())
    identifier = plain->identifier.valueText();
  else if (auto *parameterized =
               name->as_if<slang::syntax::ClassNameSyntax>()) {
    identifier = parameterized->identifier.valueText();
    parameters = parameterized->parameters;
  }
  // A normal unqualified lookup asks ClassType::getBaseClass while
  // ascending the class scope. That would bind precisely the dependent
  // inheritance expression being preserved here. Read direct declaration
  // identities and lexical positions instead; imported and inherited name
  // domains stay explicitly unavailable until their source proof exists.
  auto directMember = [&](const slang::ast::Scope &owner,
                          std::optional<slang::ast::SymbolIndex> position,
                          bool &unavailable) -> const slang::ast::Symbol * {
    const auto &names = owner.getUnelaboratedNameMap();
    if (auto found = names.find(identifier); found != names.end()) {
      const auto &member = *found->second;
      if (member.getParentScope() == &owner &&
          (!position || member.getIndex() <= *position)) {
        if (member.kind == slang::ast::SymbolKind::ClassType ||
            member.kind == slang::ast::SymbolKind::GenericClassDef)
          return &member;
        unavailable = true;
        return nullptr;
      }
    }
    bool wildcard = false;
    if (auto *imports = owner.getWildcardImportData())
      for (const auto *import : imports->wildcardImports)
        wildcard |= !position || import->getIndex() <= *position;
    const auto *ownerSyntax = owner.asSymbol().getSyntax();
    const auto *classSyntax =
        ownerSyntax
            ? ownerSyntax->as_if<slang::syntax::ClassDeclarationSyntax>()
            : nullptr;
    unavailable |= wildcard || (classSyntax && classSyntax->extendsClause);
    return nullptr;
  };
  const slang::ast::Symbol *base = nullptr;
  bool unavailable = false;
  if (!identifier.empty() && !packageQualified) {
    for (const auto *item = source.getFirstMember(); item;
         item = item->getNextSibling()) {
      const auto &member = *item;
      if (member.name != identifier || member.getParentScope() != &source)
        continue;
      if (member.kind == slang::ast::SymbolKind::TypeParameter)
        unavailable |=
            member.as<slang::ast::TypeParameterSymbol>().isPortParam();
      else if (member.kind == slang::ast::SymbolKind::Parameter)
        unavailable |= member.as<slang::ast::ParameterSymbol>().isPortParam();
    }
    const slang::ast::Symbol *position = &definition;
    for (const auto *owner = definition.getParentScope();
         owner && !unavailable && !base; owner = position->getParentScope()) {
      base = directMember(*owner, position->getIndex(), unavailable);
      position = &owner->asSymbol();
    }
  } else if (scope && !identifier.empty()) {
    base = directMember(*scope, std::nullopt, unavailable);
  }
  if (base)
    base = &sourceClassDefinition(*base);
  auto attrs = originalSourceAttributes(clause.sourceRange());
  if (base)
    attrs.set("base_definition", getSemanticSymbolReference(*base));
  else
    attrs.set("unavailable_base",
              builder.getStringAttr(clause.baseName->toString()));
  struct ParameterActual {
    const slang::ast::Symbol *formal;
    const slang::syntax::ExpressionSyntax *expression;
    bool named;
  };
  SmallVector<ParameterActual> actuals;
  bool exactActuals = false;
  if (parameters && base) {
    auto *baseSource = sourceClassSyntaxOwners.lookup(base);
    auto basePath = emittedSymbolPaths.find(base);
    if (baseSource && basePath != emittedSymbolPaths.end()) {
      SmallVector<const slang::ast::Symbol *> formals;
      for (const auto *member = baseSource->getFirstMember(); member;
           member = member->getNextSibling()) {
        if (member->getParentScope() != baseSource)
          continue;
        bool overridable =
            member->kind == slang::ast::SymbolKind::Parameter
                ? !member->as<slang::ast::ParameterSymbol>().isLocalParam()
            : member->kind == slang::ast::SymbolKind::TypeParameter
                ? !member->as<slang::ast::TypeParameterSymbol>().isLocalParam()
                : false;
        if (overridable)
          formals.push_back(member);
      }
      exactActuals = true;
      std::optional<bool> byName;
      llvm::SmallPtrSet<const slang::ast::Symbol *, 8> assigned;
      size_t ordinal = 0;
      for (const auto *argument : parameters->parameters) {
        const slang::ast::Symbol *formal = nullptr;
        const slang::syntax::ExpressionSyntax *expression = nullptr;
        bool named = false;
        if (const auto *connection =
                argument->as_if<slang::syntax::NamedParamAssignmentSyntax>()) {
          named = true;
          for (const auto *candidate : formals)
            if (candidate->name == connection->name.valueText()) {
              formal = candidate;
              break;
            }
          expression = connection->expr;
        } else if (const auto *connection =
                       argument->as_if<
                           slang::syntax::OrderedParamAssignmentSyntax>()) {
          if (ordinal < formals.size())
            formal = formals[ordinal];
          expression = connection->expr;
        }
        if (!formal || (!named && !expression) ||
            (byName && *byName != named) || !assigned.insert(formal).second) {
          exactActuals = false;
          break;
        }
        byName = named;
        ++ordinal;
        actuals.push_back({formal, expression, named});
      }
    }
  }
  if (parameters && !exactActuals)
    attrs.set("parameter_arguments",
              builder.getStringAttr(parameters->toString()));
  if (clause.arguments)
    attrs.set("constructor_arguments",
              builder.getStringAttr(clause.arguments->toString()));
  else if (clause.defaultedArg)
    attrs.set("constructor_arguments",
              builder.getStringAttr(clause.defaultedArg->toString()));
  else {
    // Constructor chaining can be spelled in the body instead of the
    // extends clause. Inspect only parsed constructor syntax, including an
    // exact out-of-block definition, without requesting its bound body.
    struct SuperArguments : slang::syntax::SyntaxVisitor<SuperArguments> {
      std::string syntax;
      static bool isSuperNew(const slang::syntax::NameSyntax &name) {
        auto *scoped = name.as_if<slang::syntax::ScopedNameSyntax>();
        return scoped &&
               scoped->left->kind == slang::syntax::SyntaxKind::SuperHandle &&
               scoped->right->kind ==
                   slang::syntax::SyntaxKind::ConstructorName;
      }
      void handle(const slang::syntax::NewClassExpressionSyntax &expression) {
        if (isSuperNew(*expression.scopedNew) && expression.argList)
          syntax = expression.argList->toString();
      }
      void handle(const slang::syntax::SuperNewDefaultedArgsExpressionSyntax
                      &expression) {
        if (isSuperNew(*expression.scopedNew))
          syntax = expression.toString();
      }
    } arguments;
    for (const auto *item = source.getFirstMember(); item;
         item = item->getNextSibling()) {
      const auto &member = *item;
      if (member.getParentScope() != &source)
        continue;
      const slang::syntax::SyntaxNode *body = nullptr;
      if (member.kind == slang::ast::SymbolKind::Subroutine &&
          member.as<slang::ast::SubroutineSymbol>().flags.has(
              slang::ast::MethodFlags::Constructor))
        body = member.getSyntax();
      else if (member.kind == slang::ast::SymbolKind::MethodPrototype &&
               member.as<slang::ast::MethodPrototypeSymbol>().flags.has(
                   slang::ast::MethodFlags::Constructor)) {
        const auto &outer = *source.getParentScope();
        body = std::get<0>(source.getCompilation().findOutOfBlockDecl(
            outer, source.name, member.name));
      }
      if (body)
        body->visit(arguments);
    }
    if (!arguments.syntax.empty())
      attrs.set("constructor_arguments",
                builder.getStringAttr(arguments.syntax));
  }
  auto operation = slangir::SourceClassExtendsOp::create(
      builder, sourceLocation(clause.sourceRange().start()), TypeRange{},
      ValueRange{}, attrs.getAttrs());
  operation.getBody().emplaceBlock();
  if (base)
    pendingReferences.push_back(
        {operation, base, builder.getStringAttr("base_definition")});
  if (!exactActuals)
    return;
  OpBuilder::InsertionGuard actualGuard(builder);
  builder.setInsertionPointToStart(&operation.getBody().front());
  // Only direct parameter-port names are visible to the preserved header.
  // Do not ask inherited lookup or bind dependent types while resolving it.
  auto sourceParameter = [&](const slang::syntax::NameSyntax &name,
                             bool type) -> FlatSymbolRefAttr {
    const auto *identifier = name.as_if<slang::syntax::IdentifierNameSyntax>();
    if (!identifier)
      return {};
    for (const auto *member = source.getFirstMember(); member;
         member = member->getNextSibling()) {
      if (member->getParentScope() != &source ||
          member->name != identifier->identifier.valueText())
        continue;
      if (type && member->kind == slang::ast::SymbolKind::TypeParameter &&
          member->as<slang::ast::TypeParameterSymbol>().isPortParam())
        return FlatSymbolRefAttr::get(getInternalSymbolName(*member));
      if (!type && member->kind == slang::ast::SymbolKind::Parameter &&
          member->as<slang::ast::ParameterSymbol>().isPortParam())
        return FlatSymbolRefAttr::get(getInternalSymbolName(*member));
      return {};
    }
    return {};
  };
  auto valueReference = [&](const slang::syntax::NameSyntax &name) {
    return sourceParameter(name, false);
  };
  slang::ast::ASTContext context(source, slang::ast::LookupLocation::max);
  const auto &basePath = emittedSymbolPaths.at(base);
  for (const auto &actual : actuals) {
    const auto *expression = actual.expression;
    auto range =
        expression ? expression->sourceRange() : parameters->sourceRange();
    auto actualAttrs = originalSourceAttributes(range);
    SmallVector<FlatSymbolRefAttr> path;
    for (StringRef component : ArrayRef<std::string>(basePath).drop_front())
      path.push_back(FlatSymbolRefAttr::get(builder.getContext(), component));
    path.push_back(
        FlatSymbolRefAttr::get(getInternalSymbolName(*actual.formal)));
    actualAttrs.set("parameter", SymbolRefAttr::get(builder.getContext(),
                                                    basePath.front(), path));
    if (actual.named)
      actualAttrs.set("is_named", builder.getUnitAttr());
    bool isType = actual.formal->kind == slang::ast::SymbolKind::TypeParameter;
    FlatSymbolRefAttr typeReference;
    Type concreteType;
    bool valueExpression = false;
    if (!expression) {
      actualAttrs.set("use_default", builder.getUnitAttr());
    } else if (isType) {
      const slang::syntax::NameSyntax *name =
          expression->as_if<slang::syntax::NameSyntax>();
      if (const auto *named =
              expression->as_if<slang::syntax::NamedTypeSyntax>())
        name = named->name;
      if (name)
        typeReference = sourceParameter(*name, true);
      bool independent = false;
      if (const auto *integer =
              expression->as_if<slang::syntax::IntegerTypeSyntax>())
        independent = integer->dimensions.empty();
      if (expression->as_if<slang::syntax::KeywordTypeSyntax>())
        independent = expression->kind != slang::syntax::SyntaxKind::Untyped;
      if (independent) {
        const auto &type = slang::ast::Type::fromSyntax(
            source.getCompilation(),
            expression->as<slang::syntax::DataTypeSyntax>(), context, nullptr);
        if (!type.isError())
          concreteType = typeConverter.convert(type);
      }
    } else {
      valueExpression =
          canImportOriginalValueExpression(*expression, valueReference);
    }
    if (expression && !typeReference && !concreteType && !valueExpression)
      actualAttrs.set("unavailable_rhs",
                      builder.getStringAttr(expression->toString()));
    auto connection = slangir::SourceClassParameterActualOp::create(
        builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
        actualAttrs.getAttrs());
    connection.getBody().emplaceBlock();
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(&connection.getBody().front());
    if (typeReference || concreteType) {
      auto expressionAttrs =
          originalSourceAttributes(expression->sourceRange());
      Operation *node;
      if (typeReference) {
        expressionAttrs.set("parameter", typeReference);
        node = slangir::SourceTypeReferenceDefaultOp::create(
            builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
            expressionAttrs.getAttrs());
      } else {
        expressionAttrs.set("semantic_type", TypeAttr::get(concreteType));
        node = slangir::SourceTypeDefaultOp::create(
            builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
            expressionAttrs.getAttrs());
      }
      node->getRegion(0).emplaceBlock();
    } else if (valueExpression) {
      importOriginalValueExpression(*expression, context, valueReference);
    }
  }
}

void SlangASTImporter::importSourceClassConstraint(
    const slang::ast::ConstraintBlockSymbol &constraint,
    const slang::ast::Symbol &definition) {
  const auto *syntax = constraint.getSyntax();
  if (!syntax)
    return;
  using CF = slang::ast::ConstraintBlockFlags;
  const bool prototype =
      syntax->kind == slang::syntax::SyntaxKind::ConstraintPrototype;
  const bool pure = constraint.flags.has(CF::Pure);
  bool external = false;
  if (prototype && !pure) {
    // This is the same exact declaration registry used by getConstraints(),
    // but observing source identity neither binds the dependent body nor
    // marks the declaration as used by an executable specialization.
    const auto &owner = constraint.getParentScope()->asSymbol();
    const auto &outer = *owner.getParentScope();
    const auto *body = std::get<0>(outer.getCompilation().findOutOfBlockDecl(
        outer, owner.name, constraint.name));
    external =
        body && body->kind == slang::syntax::SyntaxKind::ConstraintDeclaration;
  }
  auto attrs = originalSourceAttributes(getSourceRange(constraint));
  attrs.set("sym_name", getInternalSymbolName(constraint));
  attrs.set("name", builder.getStringAttr(constraint.name));
  setHierarchicalName(attrs,
                      sourceClassMemberPath(definition, constraint.name));
  attrs.set("has_external_definition", builder.getBoolAttr(external));
  if (constraint.flags.has(CF::Static))
    attrs.set("is_static", builder.getUnitAttr());
  if (pure)
    attrs.set("is_pure", builder.getUnitAttr());
  if (prototype)
    attrs.set("is_prototype", builder.getUnitAttr());
  auto declaration = slangir::SourceClassConstraintSymbolOp::create(
      builder, sourceLocation(constraint.location), TypeRange{}, ValueRange{},
      attrs.getAttrs());
  declaration.getBody().emplaceBlock();
}

template <typename Method>
void SlangASTImporter::importSourceClassMethod(
    const Method &method, const slang::ast::Symbol &definition) {
  using MF = slang::ast::MethodFlags;
  // Implicit methods have no declaration in the lexical class inventory.
  if (!method.getSyntax() || method.flags.has(MF::BuiltIn))
    return;
  if constexpr (std::same_as<Method, slang::ast::SubroutineSymbol>) {
    // An extern implementation is represented by its class prototype.
    if (method.getPrototype())
      return;
  }
  auto attrs = originalSourceAttributes(getSourceRange(method));
  attrs.set("sym_name", getInternalSymbolName(method));
  attrs.set("name", builder.getStringAttr(method.name));
  setHierarchicalName(attrs, sourceClassMemberPath(definition, method.name));
  attrs.set("subroutine_kind",
            slangir::SubroutineKindAttr::get(
                builder.getContext(), convertEnum(method.subroutineKind)));
  attrs.set("member_visibility",
            slangir::VisibilityAttr::get(builder.getContext(),
                                         convertEnum(method.visibility)));
  auto lifetime = slang::ast::VariableLifetime::Automatic;
  if constexpr (std::same_as<Method, slang::ast::SubroutineSymbol>) {
    lifetime = method.defaultLifetime;
  } else {
    if (auto *syntax =
            method.getSyntax()
                ->template as_if<slang::syntax::ClassMethodPrototypeSyntax>())
      lifetime = slang::ast::SemanticFacts::getVariableLifetime(
                     syntax->prototype->lifetime)
                     .value_or(lifetime);
    if (!method.flags.has(MF::Pure))
      attrs.set("is_extern", builder.getUnitAttr());
  }
  attrs.set("default_lifetime",
            slangir::VariableLifetimeAttr::get(builder.getContext(),
                                               convertEnum(lifetime)));
  if (method.flags.has(MF::Static))
    attrs.set("is_static", builder.getUnitAttr());
  if (method.flags.has(MF::Virtual))
    attrs.set("is_declared_virtual", builder.getUnitAttr());
  if (method.flags.has(MF::Pure))
    attrs.set("is_pure", builder.getUnitAttr());
  if (method.flags.has(MF::Constructor))
    attrs.set("is_constructor", builder.getUnitAttr());
  // isVirtual reads existing flags / override identity without binding the
  // signature or base class. Its false result is conclusive only where no
  // inherited method can change virtuality.
  if (method.isVirtual())
    attrs.set("source_virtuality", builder.getBoolAttr(true));
  else {
    const auto *syntax =
        definition.getSyntax()
            ? definition.getSyntax()
                  ->as_if<slang::syntax::ClassDeclarationSyntax>()
            : nullptr;
    if (method.flags.has(MF::Static | MF::Constructor) ||
        (syntax && !syntax->extendsClause && !syntax->implementsClause))
      attrs.set("source_virtuality", builder.getBoolAttr(false));
  }
  auto declaration = slangir::SourceClassMethodSymbolOp::create(
      builder, sourceLocation(method.location), TypeRange{}, ValueRange{},
      attrs.getAttrs());
  declaration.getBody().emplaceBlock();
}

void SlangASTImporter::importSourceClassMembers(
    const slang::ast::GenericClassDefSymbol &definition) {
  if (const auto *scope = definition.getParentScope();
      scope && scope->asSymbol().kind == slang::ast::SymbolKind::Package &&
      scope->asSymbol().name == "std" &&
      (definition.name == "mailbox" || definition.name == "semaphore" ||
       definition.name == "process"))
    return;
  const auto &invalidType = definition.getInvalidSpecialization();
  if (!invalidType.isClass())
    return;
  const auto &source = invalidType.as<slang::ast::ClassType>();
  sourceClassDefinitions[&source] = &definition;
  importSourceClassMembers(definition, source);
}

void SlangASTImporter::importSourceClassMembers(
    const slang::ast::Symbol &definition, const slang::ast::ClassType &source) {
  importSourceClassExtends(definition, source);
  auto parameters = originalParameterMap(source);
  OriginalParameterMap sourceTypes;
  for (const auto &member : source.members()) {
    if (member.getParentScope() != &source)
      continue;
    if (member.kind == slang::ast::SymbolKind::ClassType ||
        member.kind == slang::ast::SymbolKind::GenericClassDef) {
      importSourceNestedClass(definition, member);
      continue;
    }
    if (member.kind == slang::ast::SymbolKind::TypeParameter) {
      auto reference = FlatSymbolRefAttr::get(getInternalSymbolName(member));
      sourceTypes[&member] = reference;
      sourceTypes[&member.as<slang::ast::TypeParameterSymbol>()
                       .getTypeAlias()] = reference;
    }
    if (member.kind == slang::ast::SymbolKind::ClassProperty ||
        member.kind == slang::ast::SymbolKind::TypeAlias) {
      importSourceClassDataMember(member, definition, sourceTypes);
      if (member.kind == slang::ast::SymbolKind::TypeAlias)
        sourceTypes[&member] =
            FlatSymbolRefAttr::get(getInternalSymbolName(member));
      continue;
    }
    if (member.kind == slang::ast::SymbolKind::ConstraintBlock) {
      importSourceClassConstraint(
          member.as<slang::ast::ConstraintBlockSymbol>(), definition);
      continue;
    }
    if (member.kind == slang::ast::SymbolKind::Subroutine) {
      importSourceClassMethod(member.as<slang::ast::SubroutineSymbol>(),
                              definition);
      continue;
    }
    if (member.kind == slang::ast::SymbolKind::MethodPrototype) {
      importSourceClassMethod(member.as<slang::ast::MethodPrototypeSymbol>(),
                              definition);
      continue;
    }
    if (member.kind != slang::ast::SymbolKind::Parameter &&
        member.kind != slang::ast::SymbolKind::TypeParameter)
      continue;
    const slang::ast::ParameterSymbolBase &parameter =
        member.kind == slang::ast::SymbolKind::Parameter
            ? static_cast<const slang::ast::ParameterSymbolBase &>(
                  member.as<slang::ast::ParameterSymbol>())
            : member.as<slang::ast::TypeParameterSymbol>();
    auto attrs = originalSourceAttributes(getSourceRange(member));
    attrs.set("sym_name", getInternalSymbolName(member));
    attrs.set("name", builder.getStringAttr(member.name));
    setHierarchicalName(attrs, sourceClassMemberPath(definition, member.name));
    if (parameter.isLocalParam())
      attrs.set("is_local_param", builder.getUnitAttr());
    Operation *declaration;
    if (member.kind == slang::ast::SymbolKind::TypeParameter)
      declaration = slangir::SourceTypeParameterSymbolOp::create(
          builder, sourceLocation(member.location), TypeRange{}, ValueRange{},
          attrs.getAttrs());
    else
      declaration = slangir::SourceValueParameterSymbolOp::create(
          builder, sourceLocation(member.location), TypeRange{}, ValueRange{},
          attrs.getAttrs());
    declaration->getRegion(0).emplaceBlock();
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(&declaration->getRegion(0).front());
    importOriginalParameterDefault(parameter, parameters);
  }
}

} // namespace talos::frontend
