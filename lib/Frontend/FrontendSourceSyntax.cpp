//===- FrontendSourceSyntax.cpp - Importer written source syntax ----------===//
//
// Source syntax as written: original value expressions, let bodies, lexical
// assertion bodies, parameter defaults and actuals, declared types, and the
// $list and $showscopes source listings.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

using namespace mlir;

namespace talos::frontend {

namespace {

// IEEE 1800-2023 37.59 detail 2: separate operands and operators with one
// space. Format written tokens like the runtime decompiler, with spaces
// around commas and colons and no added space inside parentheses.
static std::string spellWrittenSyntax(const slang::syntax::SyntaxNode &root) {
  using namespace slang::syntax;
  using Kind = slang::parsing::TokenKind;
  auto tightBefore = [](Kind kind) {
    switch (kind) {
    case Kind::OpenParenthesis:
    case Kind::OpenBracket:
    case Kind::CloseParenthesis:
    case Kind::CloseBracket:
    case Kind::CloseBrace:
    case Kind::Dot:
    case Kind::DoubleColon:
    case Kind::Apostrophe:
    case Kind::ApostropheOpenBrace:
      return true;
    default:
      return false;
    }
  };
  auto tightAfter = [](Kind kind) {
    return kind == Kind::OpenParenthesis || kind == Kind::OpenBracket ||
           kind == Kind::OpenBrace || kind == Kind::ApostropheOpenBrace ||
           kind == Kind::Dot || kind == Kind::DoubleColon;
  };
  std::string text;
  Kind previous = Kind::Unknown;
  bool escaped = false;
  bool afterOperator = false;
  SmallVector<std::pair<const SyntaxNode *, size_t>> pending{{&root, 0}};
  while (!pending.empty()) {
    auto &[node, index] = pending.back();
    if (index == node->getChildCount()) {
      pending.pop_back();
      continue;
    }
    size_t child = index++;
    if (auto *nested = node->childNode(child)) {
      pending.emplace_back(nested, 0);
      continue;
    }
    auto token = node->childToken(child);
    if (!token || token.isMissing() || token.rawText().empty())
      continue;
    auto *binary = node->as_if<BinaryExpressionSyntax>();
    auto *conditional = node->as_if<ConditionalExpressionSyntax>();
    auto *minTypMax = node->as_if<MinTypMaxExpressionSyntax>();
    bool infix = (binary && token == binary->operatorToken) ||
                 (conditional && (token == conditional->question ||
                                  token == conditional->colon)) ||
                 (minTypMax &&
                  (token == minTypMax->colon1 || token == minTypMax->colon2));
    // Spacing tokens independently keeps adjacent operators distinct.
    // Escaped identifiers also need a separator before punctuation.
    if (!text.empty() &&
        (escaped || infix || afterOperator ||
         (previous == Kind::Comma && token.kind == Kind::Dot) ||
         (!tightBefore(token.kind) && !tightAfter(previous))))
      text += ' ';
    auto raw = token.rawText();
    text += raw;
    escaped = token.kind == Kind::Identifier && raw.front() == '\\';
    afterOperator = infix;
    previous = token.kind;
  }
  if (escaped)
    text += ' ';
  return text;
}

} // namespace

void SlangASTImporter::forEachListedObject(
    llvm::function_ref<void(StringRef, StringRef,
                            const slang::syntax::SyntaxNode *)>
        visit) {
  struct BlockFinder : slang::syntax::SyntaxVisitor<BlockFinder> {
    using Visit = llvm::function_ref<void(StringRef, StringRef,
                                          const slang::syntax::SyntaxNode *)>;
    BlockFinder(std::string parent, Visit report)
        : parent(std::move(parent)), report(report) {}
    std::string parent;
    Visit report;
    void handle(const slang::syntax::BlockStatementSyntax &block) {
      if (!block.blockName) {
        visitDefault(block);
        return;
      }
      std::string name(block.blockName->name.valueText());
      report(parent, name, &block);
      std::string outer = parent;
      parent += "." + name;
      visitDefault(block);
      parent = std::move(outer);
    }
  };
  auto parentOf = [](StringRef path, StringRef name) {
    return path.size() > name.size() ? path.drop_back(name.size() + 1)
                                     : StringRef();
  };
  currentScopes.back()->getCompilation().getRoot().visit(
      slang::ast::makeVisitor(
          [&](auto &visitor, const slang::ast::InstanceSymbol &instance) {
            std::string path = instance.getHierarchicalPath();
            const slang::syntax::SyntaxNode *syntax =
                instance.getDefinition().getSyntax();
            visit(parentOf(path, instance.name), instance.name, syntax);
            visitor.visitDefault(instance);
            if (syntax) {
              BlockFinder finder(path, visit);
              syntax->visit(finder);
            }
          },
          [&](auto &, const slang::ast::SubroutineSymbol &subroutine) {
            std::string path = subroutine.getHierarchicalPath();
            visit(parentOf(path, subroutine.name), subroutine.name,
                  subroutine.getSyntax());
          }));
}

ArrayAttr SlangASTImporter::listSource(const slang::ast::CallExpression &call) {
  SmallVector<Attribute> entries;
  auto textOf = [](const slang::syntax::SyntaxNode *syntax, StringRef name) {
    return syntax ? syntax->toString() : name.str();
  };
  if (!call.arguments().empty()) {
    if (const auto *named =
            call.arguments()[0]
                ->as_if<slang::ast::ArbitrarySymbolExpression>()) {
      const slang::ast::Symbol &symbol = *named->symbol;
      const slang::syntax::SyntaxNode *syntax = symbol.getSyntax();
      if (const auto *instance = symbol.as_if<slang::ast::InstanceSymbol>())
        syntax = instance->getDefinition().getSyntax();
      entries.push_back(builder.getStringAttr(textOf(syntax, symbol.name)));
    }
    return builder.getArrayAttr(entries);
  }
  forEachListedObject([&](StringRef parent, StringRef name,
                          const slang::syntax::SyntaxNode *syntax) {
    entries.push_back(builder.getStringAttr(
        parent.empty() ? name.str() : (parent + "." + name).str()));
    entries.push_back(builder.getStringAttr(textOf(syntax, name)));
  });
  return builder.getArrayAttr(entries);
}

ArrayAttr SlangASTImporter::showScopesSource() {
  SmallVector<Attribute> entries;
  forEachListedObject(
      [&](StringRef parent, StringRef name, const slang::syntax::SyntaxNode *) {
        entries.push_back(builder.getStringAttr(parent));
        entries.push_back(builder.getStringAttr(name));
      });
  return builder.getArrayAttr(entries);
}

SlangASTImporter::OriginalParameterMap
SlangASTImporter::originalParameterMap(const slang::ast::Scope &scope) {
  OriginalParameterMap parameters;
  for (const auto &member : scope.members()) {
    if (member.getParentScope() != &scope)
      continue;
    if (member.kind == slang::ast::SymbolKind::Parameter) {
      parameters[&member] =
          FlatSymbolRefAttr::get(getInternalSymbolName(member));
    } else if (member.kind == slang::ast::SymbolKind::TypeParameter) {
      auto reference = FlatSymbolRefAttr::get(getInternalSymbolName(member));
      parameters[&member] = reference;
      parameters[&member.as<slang::ast::TypeParameterSymbol>().getTypeAlias()] =
          reference;
    }
  }
  return parameters;
}

NamedAttrList
SlangASTImporter::originalSourceAttributes(slang::SourceRange range) {
  NamedAttrList attrs;
  attrs.set("node_id", builder.getI64IntegerAttr(nextNodeId++));
  if (range.start().valid() && !isCompilerOwned(range.start())) {
    if (auto source = sourceRangeAttr(range))
      attrs.set("source_range", *source);
    if (auto original = sourceRangeAttr(range, true))
      attrs.set("original_source_range", *original);
    if (ArrayAttr stack = macroExpansionStack(range.start()); !stack.empty())
      attrs.set("macro_expansion_stack", stack);
  }
  return attrs;
}

bool SlangASTImporter::canImportOriginalValueExpression(
    const slang::syntax::SyntaxNode &syntax,
    OriginalValueReference valueReference, bool let, bool allowReal) {
  using SyntaxKind = slang::syntax::SyntaxKind;
  auto supported = [&](auto &&self,
                       const slang::syntax::SyntaxNode &node) -> bool {
    if (auto *paren =
            node.as_if<slang::syntax::ParenthesizedExpressionSyntax>())
      return self(self, *paren->expression);
    if (auto *unary = node.as_if<slang::syntax::PrefixUnaryExpressionSyntax>())
      return node.kind != SyntaxKind::UnaryPreincrementExpression &&
             node.kind != SyntaxKind::UnaryPredecrementExpression &&
             self(self, *unary->operand);
    if (auto *binary = node.as_if<slang::syntax::BinaryExpressionSyntax>())
      return !slang::syntax::SyntaxFacts::isAssignmentOperator(node.kind) &&
             node.kind != SyntaxKind::LogicalEquivalenceExpression &&
             self(self, *binary->left) && self(self, *binary->right);
    if (auto *conditional =
            node.as_if<slang::syntax::ConditionalExpressionSyntax>()) {
      const auto &conditions = conditional->predicate->conditions;
      return conditions.size() == 1 && !conditions[0]->matchesClause &&
             self(self, *conditions[0]->expr) &&
             self(self, *conditional->left) && self(self, *conditional->right);
    }
    if (let) {
      if (auto *concat =
              node.as_if<slang::syntax::ConcatenationExpressionSyntax>()) {
        for (auto *item : concat->expressions)
          if (!self(self, *item))
            return false;
        return !concat->expressions.empty();
      }
      if (auto *replication =
              node.as_if<
                  slang::syntax::MultipleConcatenationExpressionSyntax>())
        return self(self, *replication->expression) &&
               self(self, *replication->concatenation);
    }
    if (node.kind == SyntaxKind::IdentifierName ||
        (let && slang::syntax::NameSyntax::isKind(node.kind)))
      return bool(valueReference(node.as<slang::syntax::NameSyntax>()));
    return node.kind == SyntaxKind::IntegerLiteralExpression ||
           node.kind == SyntaxKind::IntegerVectorExpression ||
           ((let || allowReal) &&
            node.kind == SyntaxKind::RealLiteralExpression) ||
           (let && (node.kind == SyntaxKind::UnbasedUnsizedLiteralExpression ||
                    node.kind == SyntaxKind::TimeLiteralExpression));
  };
  return supported(supported, syntax);
}

void SlangASTImporter::importOriginalValueExpression(
    const slang::syntax::SyntaxNode &syntax,
    const slang::ast::ASTContext &context,
    OriginalValueReference valueReference, bool let) {
  using SyntaxKind = slang::syntax::SyntaxKind;
  auto emit = [&](auto &&self, const slang::syntax::SyntaxNode &node) -> void {
    if (auto *paren =
            node.as_if<slang::syntax::ParenthesizedExpressionSyntax>()) {
      self(self, *paren->expression);
      return;
    }
    auto exprAttrs = originalSourceAttributes(node.sourceRange());
    auto location = sourceLocation(node.sourceRange().start());
    if (auto *unary =
            node.as_if<slang::syntax::PrefixUnaryExpressionSyntax>()) {
      exprAttrs.set("operator_kind",
                    slangir::UnaryOperatorAttr::get(
                        builder.getContext(),
                        convertEnum(slang::ast::OpInfo::getUnary(node.kind))));
      auto operation = slangir::SourceUnaryExpressionOp::create(
          builder, location, TypeRange{}, ValueRange{}, exprAttrs.getAttrs());
      operation.getBody().emplaceBlock();
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&operation.getBody().front());
      self(self, *unary->operand);
    } else if (auto *binary =
                   node.as_if<slang::syntax::BinaryExpressionSyntax>()) {
      exprAttrs.set("operator_kind",
                    slangir::BinaryOperatorAttr::get(
                        builder.getContext(),
                        convertEnum(slang::ast::OpInfo::getBinary(node.kind))));
      auto operation = slangir::SourceBinaryExpressionOp::create(
          builder, location, TypeRange{}, ValueRange{}, exprAttrs.getAttrs());
      operation.getBody().emplaceBlock();
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&operation.getBody().front());
      self(self, *binary->left);
      self(self, *binary->right);
    } else if (auto *conditional =
                   node.as_if<slang::syntax::ConditionalExpressionSyntax>()) {
      auto operation = slangir::SourceConditionalExpressionOp::create(
          builder, location, TypeRange{}, ValueRange{}, exprAttrs.getAttrs());
      operation.getBody().emplaceBlock();
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&operation.getBody().front());
      self(self, *conditional->predicate->conditions[0]->expr);
      self(self, *conditional->left);
      self(self, *conditional->right);
    } else if (let &&
               (node.kind == SyntaxKind::ConcatenationExpression ||
                node.kind == SyntaxKind::MultipleConcatenationExpression)) {
      auto *replication =
          node.as_if<slang::syntax::MultipleConcatenationExpressionSyntax>();
      const auto &concat =
          replication ? *replication->concatenation
                      : node.as<slang::syntax::ConcatenationExpressionSyntax>();
      if (replication)
        exprAttrs.set("replicated", builder.getUnitAttr());
      auto operation = slangir::SourceConcatenationOp::create(
          builder, location, TypeRange{}, ValueRange{}, exprAttrs.getAttrs());
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&operation.getBody().emplaceBlock());
      if (replication)
        self(self, *replication->expression);
      for (auto *item : concat.expressions)
        self(self, *item);
    } else if (node.kind == SyntaxKind::IdentifierName ||
               (let && slang::syntax::NameSyntax::isKind(node.kind))) {
      auto reference = valueReference(node.as<slang::syntax::NameSyntax>());
      if (reference.kind == OriginalValueName::Formal) {
        exprAttrs.set("formal", reference.symbol);
        auto operation = slangir::LetFormalReferenceOp::create(
            builder, location, TypeRange{}, ValueRange{}, exprAttrs.getAttrs());
        operation.getBody().emplaceBlock();
      } else if (reference.kind == OriginalValueName::Parameter) {
        exprAttrs.set("parameter", reference.symbol);
        auto operation = slangir::SourceParameterReferenceOp::create(
            builder, location, TypeRange{}, ValueRange{}, exprAttrs.getAttrs());
        operation.getBody().emplaceBlock();
      } else {
        assert(reference.kind == OriginalValueName::Bound);
        slang::ast::Expression::bind(node.as<slang::syntax::ExpressionSyntax>(),
                                     context)
            .visit(*this);
      }
    } else {
      const auto &literal = slang::ast::Expression::bind(
          node.as<slang::syntax::ExpressionSyntax>(), context);
      literal.visit(*this);
    }
  };
  emit(emit, syntax);
}

bool SlangASTImporter::importLetSource(
    const slang::syntax::ExpressionSyntax &syntax,
    const slang::ast::ASTContext &context, bool defaultExpr) {
  using namespace slang::ast;
  bool dependsOnFormal = false;
  auto valueReference = [&](const slang::syntax::NameSyntax &name) {
    LookupResult lookup;
    Lookup::name(name, context, LookupFlags::None, lookup);
    if (!lookup.found || !lookup.selectors.empty())
      return OriginalValueName(OriginalValueName::Unavailable);
    if (lookup.found->kind == SymbolKind::AssertionPort &&
        lookup.found->getParentScope() == context.scope) {
      dependsOnFormal = true;
      return OriginalValueName(
          OriginalValueName::Formal,
          FlatSymbolRefAttr::get(getInternalSymbolName(*lookup.found)));
    }
    return OriginalValueName(lookup.found->as_if<ValueSymbol>()
                                 ? OriginalValueName::Bound
                                 : OriginalValueName::Unavailable);
  };
  if (!canImportOriginalValueExpression(syntax, valueReference, true))
    return false;
  if (!dependsOnFormal) {
    if (defaultExpr)
      return false; // Keep independent defaults on the typed path.
    const auto &bound = Expression::bind(syntax, context);
    if (!bound.bad())
      bound.visit(*this);
    return !bound.bad();
  }
  auto node = slangir::LetTemplateOp::create(
      builder, sourceLocation(syntax.sourceRange().start()), TypeRange{},
      ValueRange{}, originalSourceAttributes(syntax.sourceRange()).getAttrs());
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPointToStart(&node.getBody().emplaceBlock());
  importOriginalValueExpression(syntax, context, valueReference, true);
  return true;
}

void SlangASTImporter::importLexicalAssertionFormal(
    LexicalAssertionFormal reference) {
  const auto &formal = *reference.formal;
  auto attrs = originalSourceAttributes(reference.range);
  attrs.set("referenced_symbol", getSemanticSymbolReference(formal));
  attrs.set("referenced_path", builder.getStringAttr(getSymbolPath(formal)));
  // Preserve the declared category, including the explicit untyped marker
  // needed by the textual dialect. No value or data type is substituted.
  attrs.set("semantic_type", TypeAttr::get(typeConverter.convert(
                                 formal.declaredType.getType())));
  attrs.set("is_signed", builder.getBoolAttr(false));
  auto operation = slangir::NamedValueExpressionOp::create(
      builder, sourceLocation(reference.range.start()), TypeRange{},
      ValueRange{}, attrs.getAttrs());
  operation.getBody().emplaceBlock();
  pendingReferences.push_back(
      {operation, &formal, builder.getStringAttr("referenced_symbol"), {}});
}

template <typename Syntax>
void SlangASTImporter::importLexicalAssertionBody(
    const Syntax &syntax, const slang::ast::ASTContext &context,
    bool onlyWrittenBounds) {
  using namespace slang;
  using namespace slang::syntax;
  auto bareName = [](const ExpressionSyntax *expression) {
    while (auto *group =
               expression->template as_if<ParenthesizedExpressionSyntax>())
      expression = group->expression;
    return expression->template as_if<IdentifierNameSyntax>();
  };
  auto findFormal =
      [&](std::string_view name) -> const ast::AssertionPortSymbol * {
    auto *symbol = context.scope->find(name);
    auto *formal =
        symbol ? symbol->template as_if<ast::AssertionPortSymbol>() : nullptr;
    return formal && formal->getParentScope() == context.scope ? formal
                                                               : nullptr;
  };
  auto usesFormal = [&](const ExpressionSyntax *expression) {
    bool found = false;
    AllSyntaxVisitor checkNames([&](const SyntaxNode &node) {
      if (auto *qualified =
              node.parent ? node.parent->template as_if<ScopedNameSyntax>()
                          : nullptr) {
        // A dot receiver can be an untyped formal. A member name or
        // a component qualified with '::' is a different declaration.
        if (qualified->separator.kind != slang::parsing::TokenKind::Dot ||
            &*qualified->right == &node)
          return;
      }
      if (const auto *name = node.template as_if<IdentifierNameSyntax>())
        found |= findFormal(name->identifier.valueText()) != nullptr;
      else if (const auto *name =
                   node.template as_if<IdentifierSelectNameSyntax>())
        found |= findFormal(name->identifier.valueText()) != nullptr;
    });
    if (expression)
      checkNames.visit(*expression);
    return found;
  };
  auto exactReference = [&](const ast::Symbol &symbol) -> SymbolRefAttr {
    auto emitted = emittedSymbolPaths.find(&symbol);
    if (emitted == emittedSymbolPaths.end())
      return {};
    ArrayRef<std::string> path = emitted->second;
    llvm::SmallVector<FlatSymbolRefAttr> nested;
    for (StringRef component : path.drop_front())
      nested.push_back(FlatSymbolRefAttr::get(builder.getContext(), component));
    return SymbolRefAttr::get(builder.getContext(), path.front(), nested);
  };
  auto formalReference =
      [&](const ast::AssertionPortSymbol &formal) -> SymbolRefAttr {
    if (formal.isLocalVar())
      return {};
    const auto &type = formal.declaredType.getType().getCanonicalType();
    if (!type.isUntypedType()) {
      auto *integer = type.template as_if<ast::PredefinedIntegerType>();
      if (!integer ||
          (integer->integerKind != ast::PredefinedIntegerType::ShortInt &&
           integer->integerKind != ast::PredefinedIntegerType::Int &&
           integer->integerKind != ast::PredefinedIntegerType::LongInt))
        return {};
    }
    return exactReference(formal);
  };
  auto findFunction = [&](const InvocationExpressionSyntax &call)
      -> const ast::SubroutineSymbol * {
    auto *name = call.left->template as_if<NameSyntax>();
    if (!name)
      return nullptr;
    ast::LookupResult lookup;
    ast::Lookup::name(*name, context,
                      ast::LookupFlags::AllowDeclaredAfter |
                          ast::LookupFlags::AlwaysAllowUpward,
                      lookup);
    auto *function =
        lookup.found ? lookup.found->as_if<ast::SubroutineSymbol>() : nullptr;
    if (!function || !lookup.selectors.empty() ||
        function->subroutineKind != ast::SubroutineKind::Function ||
        !function->getReturnType().isSimpleBitVector() ||
        function->getParentScope()->asSymbol().kind ==
            ast::SymbolKind::ClassType)
      return nullptr;
    return function;
  };
  auto systemFunction =
      [](const InvocationExpressionSyntax &call) -> std::string_view {
    auto *name = call.left->template as_if<SystemNameSyntax>();
    if (!name)
      return {};
    auto text = name->systemIdentifier.valueText();
    return text == "$clog2" || text == "$bits" ? text : std::string_view{};
  };
  auto writtenArgument =
      [](const PropertyExprSyntax *argument) -> const ExpressionSyntax * {
    auto *property =
        argument ? argument->as_if<SimplePropertyExprSyntax>() : nullptr;
    auto *sequence =
        property ? property->expr->as_if<SimpleSequenceExprSyntax>() : nullptr;
    return sequence && !sequence->repetition ? &*sequence->expr : nullptr;
  };
  auto containsFunction = [&](const ExpressionSyntax *source) {
    bool found = false;
    AllSyntaxVisitor calls([&](const SyntaxNode &node) {
      if (auto *call = node.template as_if<InvocationExpressionSyntax>())
        found |= !systemFunction(*call).empty() || findFunction(*call);
    });
    if (source)
      calls.visit(*source);
    return found;
  };
  auto frozenInteger = [&](const ast::Type &type,
                           const ConstantValue &value) -> DictionaryAttr {
    if (!value.isInteger() || !type.isSimpleBitVector())
      return {};
    NamedAttrList attrs;
    attrs.set("type", TypeAttr::get(typeConverter.convert(type)));
    attrs.set("value",
              builder.getStringAttr(formatDataConstant(value, twoState)));
    return attrs.getDictionary(builder.getContext());
  };
  // Preserve the written operators. Even an isolated literal-only subtree
  // can pick up width and signedness from an actual after substitution.
  auto captureSymbolic = [&](auto &self, const ExpressionSyntax &source,
                             bool &sawFormal) -> Attribute {
    if (auto *paren = source.template as_if<ParenthesizedExpressionSyntax>())
      return self(self, *paren->expression, sawFormal);
    if (auto *name = bareName(&source))
      if (auto *formal = findFormal(name->identifier.valueText())) {
        sawFormal = true;
        return formalReference(*formal);
      }
    if (auto *call = source.template as_if<InvocationExpressionSyntax>()) {
      if (auto system = systemFunction(*call); !system.empty()) {
        if (!call->arguments || call->arguments->parameters.size() != 1)
          return {};
        auto *argument = (*call->arguments->parameters.begin())
                             ->template as_if<OrderedArgumentSyntax>();
        auto *syntax = writtenArgument(argument ? &*argument->expr : nullptr);
        if (!syntax)
          return {};
        auto *bound = ast::Expression::bind(source, context)
                          .template as_if<ast::CallExpression>();
        if (!bound || !bound->isSystemCall() || bound->arguments().size() != 1)
          return {};
        bool dependent = false;
        Attribute actual = self(self, *syntax, dependent);
        if (!actual && system == "$bits") {
          const auto &operand = *bound->arguments().front();
          auto *symbol = operand.kind == ast::ExpressionKind::NamedValue
                             ? operand.getSymbolReference()
                             : nullptr;
          if (symbol && (symbol->kind == ast::SymbolKind::Variable ||
                         symbol->kind == ast::SymbolKind::Net)) {
            actual = exactReference(*symbol);
            if (!actual)
              actual = getSemanticSymbolReference(*symbol);
          }
        }
        if (!actual)
          return {};
        sawFormal |= dependent;
        const auto &returnType = *bound->type;
        NamedAttrList captured;
        captured.set("system_function", builder.getStringAttr(system));
        captured.set("type", TypeAttr::get(typeConverter.convert(returnType)));
        captured.set("arguments", builder.getArrayAttr({actual}));
        captured.set("location", sourceLocation(source.sourceRange().start()));
        captured.set("spelling",
                     builder.getStringAttr(spellWrittenSyntax(source)));
        if (!dependent || system == "$bits") {
          auto result = frozenInteger(returnType, context.tryEval(*bound));
          if (!result && !dependent)
            return {};
          if (result)
            captured.set("result", result);
        }
        return captured.getDictionary(builder.getContext());
      }
      auto *function = findFunction(*call);
      if (!function || !call->arguments)
        return {};
      auto formals = function->getArguments();
      if (llvm::any_of(formals, [](auto *formal) {
            return formal->direction != ast::ArgumentDirection::In;
          }))
        return {};
      llvm::SmallVector<const PropertyExprSyntax *> actuals(formals.size(),
                                                            nullptr);
      llvm::SmallVector<bool> seen(formals.size(), false);
      size_t nextPositional = 0;
      for (auto *argument : call->arguments->parameters) {
        size_t index;
        const PropertyExprSyntax *actual = nullptr;
        if (auto *named = argument->template as_if<NamedArgumentSyntax>()) {
          auto found = llvm::find_if(formals, [&](auto *formal) {
            return formal->name == named->name.valueText();
          });
          if (found == formals.end())
            return {};
          index = found - formals.begin();
          actual = named->expr;
        } else {
          index = nextPositional++;
          if (auto *ordered = argument->template as_if<OrderedArgumentSyntax>())
            actual = ordered->expr;
          else if (!argument->template as_if<EmptyArgumentSyntax>())
            return {};
        }
        if (index >= formals.size() || seen[index])
          return {};
        actuals[index] = actual;
        seen[index] = true;
      }
      llvm::SmallVector<Attribute> arguments;
      bool dependent = false;
      for (auto [formal, actual] : llvm::zip(formals, actuals)) {
        Attribute value;
        if (actual) {
          auto *syntax = writtenArgument(actual);
          if (!syntax)
            return {};
          value = self(self, *syntax, dependent);
        } else if (auto *defaultValue = formal->getDefaultValue()) {
          ast::ASTContext defaultContext(*formal->getParentScope(),
                                         ast::LookupLocation::before(*formal));
          value = frozenInteger(*defaultValue->type,
                                defaultContext.tryEval(*defaultValue));
        }
        if (!value)
          return {};
        arguments.push_back(value);
      }
      sawFormal |= dependent;
      auto reference = exactReference(*function);
      if (!reference) {
        reference = getSemanticSymbolReference(*function);
        deferredBoundFunctions.try_emplace(reference, function);
      }
      NamedAttrList captured;
      captured.set("function", reference);
      const auto &returnType = function->getReturnType();
      captured.set("type", TypeAttr::get(typeConverter.convert(returnType)));
      captured.set("arguments", builder.getArrayAttr(arguments));
      captured.set("location", sourceLocation(call->sourceRange().start()));
      // Written named bindings and omissions keep their original meaning,
      // even if a default refers to a name shadowed in the caller.
      captured.set("spelling",
                   builder.getStringAttr(spellWrittenSyntax(source)));
      if (!dependent && !usesFormal(&source)) {
        const auto &bound = ast::Expression::bind(source, context);
        if (bound.bad())
          return {};
        auto result = frozenInteger(returnType, context.tryEval(bound));
        if (!result)
          return {};
        captured.set("result", result);
      }
      return captured.getDictionary(builder.getContext());
    }
    if (auto *name = source.template as_if<NameSyntax>()) {
      ast::LookupResult lookup;
      ast::Lookup::name(*name, context, ast::LookupFlags::None, lookup);
      if (!lookup.found || !lookup.selectors.empty() ||
          (lookup.found->kind != ast::SymbolKind::Parameter &&
           lookup.found->kind != ast::SymbolKind::Specparam &&
           lookup.found->kind != ast::SymbolKind::EnumValue) ||
          !lookup.found->as<ast::ValueSymbol>().getType().isIntegral())
        return {};
      // Parameters referenced before their import are resolved by the
      // established dependency import, with the original scope identity.
      if (auto reference = exactReference(*lookup.found))
        return reference;
      return getSemanticSymbolReference(*lookup.found);
    }
    if (source.kind == SyntaxKind::IntegerLiteralExpression ||
        source.kind == SyntaxKind::IntegerVectorExpression ||
        source.kind == SyntaxKind::UnbasedUnsizedLiteralExpression) {
      const auto &value = ast::Expression::bind(source, context);
      if (value.bad())
        return {};
      NamedAttrList literal;
      literal.set("type", TypeAttr::get(typeConverter.convert(*value.type)));
      if (auto *integer = value.template as_if<ast::IntegerLiteral>()) {
        literal.set("value", builder.getStringAttr(formatDataConstant(
                                 integer->getValue(), twoState)));
      } else if (auto *unbased =
                     value
                         .template as_if<ast::UnbasedUnsizedIntegerLiteral>()) {
        char spelling[] = {'\'', unbased->getLiteralValue().toChar()};
        literal.set("unbased", builder.getStringAttr(
                                   StringRef(spelling, sizeof(spelling))));
        literal.set("value", builder.getStringAttr(formatDataConstant(
                                 unbased->getValue(), twoState)));
      } else {
        return {};
      }
      return literal.getDictionary(builder.getContext());
    }
    uint32_t code = 0;
    llvm::SmallVector<const ExpressionSyntax *, 3> operands;
    auto opcode = [](StringRef name, unsigned arity) -> uint32_t {
      auto *descriptor = talos::reflection::findVPISourceOperator(
          std::string_view(name.data(), name.size()), arity);
      return descriptor ? descriptor->value : 0;
    };
    if (auto *unary = source.template as_if<PrefixUnaryExpressionSyntax>()) {
      code = opcode(slangir::stringifyUnaryOperator(
                        convertEnum(ast::OpInfo::getUnary(source.kind))),
                    1);
      operands.push_back(unary->operand);
    } else if (auto *binary = source.template as_if<BinaryExpressionSyntax>()) {
      if (SyntaxFacts::isAssignmentOperator(source.kind) ||
          source.kind == SyntaxKind::LogicalEquivalenceExpression)
        return {};
      code = opcode(slangir::stringifyBinaryOperator(
                        convertEnum(ast::OpInfo::getBinary(source.kind))),
                    2);
      operands = {binary->left, binary->right};
    } else if (auto *conditional =
                   source.template as_if<ConditionalExpressionSyntax>()) {
      const auto &conditions = conditional->predicate->conditions;
      if (conditions.size() != 1 || conditions[0]->matchesClause)
        return {};
      code = opcode("conditional", 3);
      operands = {conditions[0]->expr, conditional->left, conditional->right};
    } else if (auto *concat =
                   source.template as_if<ConcatenationExpressionSyntax>()) {
      code = 33;
      for (auto *element : concat->expressions)
        operands.push_back(element);
    } else if (auto *repeat = source.template as_if<
                              MultipleConcatenationExpressionSyntax>()) {
      code = 34;
      operands.push_back(repeat->expression);
      for (auto *element : repeat->concatenation->expressions)
        operands.push_back(element);
    }
    if (!talos::reflection::validVPILexicalBoundArity(code, operands.size()))
      return {};
    llvm::SmallVector<Attribute, 3> children;
    for (const auto *operand : operands) {
      auto child = self(self, *operand, sawFormal);
      if (!child)
        return {};
      children.push_back(child);
    }
    NamedAttrList operation;
    operation.set("operator", builder.getI32IntegerAttr(code));
    operation.set("operands", builder.getArrayAttr(children));
    return operation.getDictionary(builder.getContext());
  };
  // The written symbolic range is independent of the provisional numeric
  // Slang range. A failed bind does not represent 0 or an unbounded maximum.
  llvm::DenseMap<const SyntaxNode *, ArrayAttr> writtenRanges;
  bool unsupportedBound = false;
  auto captureBounds = [&](const SyntaxNode &owner,
                           const ExpressionSyntax *lower,
                           const ExpressionSyntax *upper) {
    bool lowerSymbolic = usesFormal(lower), upperSymbolic = usesFormal(upper);
    bool lowerCall = containsFunction(lower),
         upperCall = containsFunction(upper);
    if (unsupportedBound ||
        (!lowerSymbolic && !upperSymbolic && !lowerCall && !upperCall))
      return;
    auto operand = [&](const ExpressionSyntax &source, bool symbolic,
                       bool retainCalls, bool upper) -> Attribute {
      if (symbolic || retainCalls) {
        bool sawFormal = false;
        auto tree = captureSymbolic(captureSymbolic, source, sawFormal);
        if (tree)
          return tree;
        if (symbolic)
          return {};
      }
      bitmask<ast::ASTFlags> flags = ast::ASTFlags::AssertionDelayOrRepetition;
      if (upper)
        flags |= ast::ASTFlags::AllowUnboundedLiteral;
      const auto &value = ast::Expression::bind(source, context, flags);
      if (upper && value.type->isUnbounded())
        return builder.getUnitAttr();
      auto number = context.evalInteger(value);
      return number && *number >= 0 ? builder.getI64IntegerAttr(*number)
                                    : Attribute{};
    };
    llvm::SmallVector<Attribute, 2> values{
        operand(*lower, lowerSymbolic, lowerCall, false)};
    if (upper)
      values.push_back(operand(*upper, upperSymbolic, upperCall, true));
    if (llvm::any_of(values, [](Attribute value) { return !value; }))
      unsupportedBound = true;
    else if (llvm::any_of(values, [](Attribute value) {
               return isa<SymbolRefAttr, DictionaryAttr>(value);
             }))
      writtenRanges.try_emplace(&owner, builder.getArrayAttr(values));
  };
  auto captureRange = [&](const SelectorSyntax *selector) {
    if (!selector)
      return;
    if (const auto *single = selector->template as_if<BitSelectSyntax>())
      captureBounds(*selector, single->expr, nullptr);
    else if (const auto *range = selector->template as_if<RangeSelectSyntax>())
      captureBounds(*selector, range->left, range->right);
  };
  AllSyntaxVisitor checkTiming([&](const SyntaxNode &node) {
    if (const auto *delay =
            node.template as_if<DelayedSequenceElementSyntax>()) {
      if (delay->delayVal)
        captureBounds(*delay, delay->delayVal, nullptr);
      else
        captureRange(delay->range);
    } else if (const auto *repetition =
                   node.template as_if<SequenceRepetitionSyntax>()) {
      captureRange(repetition->selector);
    } else if (const auto *unary =
                   node.template as_if<UnarySelectPropertyExprSyntax>()) {
      captureRange(unary->selector);
    }
  });
  checkTiming.visit(syntax);
  if (unsupportedBound || (onlyWrittenBounds && writtenRanges.empty()))
    return;

  auto authoredSyntax = [&](const SyntaxNode *node) -> const SyntaxNode * {
    const SyntaxNode *ancestor = node;
    while (ancestor && ancestor != &syntax)
      ancestor = ancestor->parent;
    if (!ancestor)
      return nullptr; // A nested expansion has its own declaration.
    while (node) {
      if (auto *spec = node->template as_if<PropertySpecSyntax>()) {
        if (spec->clocking || spec->disable)
          break;
        node = spec->expr;
      } else if (auto *property =
                     node->template as_if<SimplePropertyExprSyntax>()) {
        node = property->expr;
      } else if (auto *paren =
                     node->template as_if<ParenthesizedSequenceExprSyntax>()) {
        if (paren->matchList || paren->repetition)
          break;
        node = paren->expr;
      } else if (auto *paren =
                     node->template as_if<ParenthesizedPropertyExprSyntax>()) {
        if (paren->matchList)
          break;
        node = paren->expr;
      } else {
        break;
      }
    }
    return node;
  };
  // An unbound formal leaves an invalid value below an otherwise intact
  // assertion. Restore its name only when it belongs to the written body.
  auto recoverFormal = [&](const ast::SimpleAssertionExpr &simple)
      -> std::optional<LexicalAssertionFormal> {
    auto *source = authoredSyntax(simple.syntax);
    auto *sequence =
        source ? source->template as_if<SimpleSequenceExprSyntax>() : nullptr;
    auto *name = sequence ? bareName(sequence->expr) : nullptr;
    auto *formal = name ? findFormal(name->identifier.valueText()) : nullptr;
    if (!formal)
      return std::nullopt;
    auto kind = formal->declaredType.getType().getCanonicalType().kind;
    if (kind != ast::SymbolKind::UntypedType &&
        kind != ast::SymbolKind::SequenceType &&
        kind != ast::SymbolKind::PropertyType)
      return std::nullopt;
    return LexicalAssertionFormal{formal, name->sourceRange()};
  };

  auto takeBounds = [&](const SyntaxNode *key) -> ArrayAttr {
    auto found = writtenRanges.find(key);
    if (found == writtenRanges.end())
      return {};
    auto bounds = found->second;
    writtenRanges.erase(found);
    return bounds;
  };
  auto recordTiming = [&](LexicalAssertionTiming &timing,
                          const ast::AssertionExpr &expression,
                          const SyntaxNode *origin) {
    auto *source = authoredSyntax(origin);
    if (!source)
      return false;
    if (auto *concat = expression.template as_if<ast::SequenceConcatExpr>()) {
      auto *delayed = source->template as_if<DelayedSequenceExprSyntax>();
      if (!delayed)
        return false;
      size_t first = delayed->first ? 1 : 0;
      if (concat->elements.size() != delayed->elements.size() + first)
        return false;
      llvm::SmallVector<ArrayAttr> ranges;
      ranges.resize(concat->elements.size());
      bool recovered = false;
      for (auto [index, element] : llvm::enumerate(delayed->elements)) {
        const SyntaxNode *key = element->delayVal
                                    ? static_cast<const SyntaxNode *>(element)
                                    : element->range;
        ranges[index + first] = takeBounds(key);
        recovered |= bool(ranges[index + first]);
      }
      if (recovered)
        timing.delays.try_emplace(
            concat, LexicalAssertionTiming::Concatenation{
                        std::move(ranges), delayed->sourceRange()});
      return recovered;
    }
    const SelectorSyntax *selector = nullptr;
    if (auto *simple = source->template as_if<SimpleSequenceExprSyntax>()) {
      if (simple->repetition)
        selector = simple->repetition->selector;
    } else if (auto *group =
                   source->template as_if<ParenthesizedSequenceExprSyntax>()) {
      if (group->repetition)
        selector = group->repetition->selector;
    } else if (auto *unary =
                   source->template as_if<UnarySelectPropertyExprSyntax>()) {
      selector = unary->selector;
    }
    if (auto bounds = takeBounds(selector)) {
      timing.ranges.try_emplace(&expression, bounds);
      return true;
    }
    return false;
  };

  const auto &body = ast::AssertionExpr::bind(syntax, context);
  // Unsupported forms can leave an invalid nested expression even when
  // the outer assertion node is valid. Do not import that provisional AST.
  struct Check : ast::ASTVisitor<Check, ast::VisitFlags::AllGood |
                                            ast::VisitFlags::Bad> {
    Check(decltype(recoverFormal) &recover, decltype(recordTiming) &record)
        : recover(recover), record(record) {}
    decltype(recoverFormal) &recover;
    decltype(recordTiming) &record;
    LexicalAssertionFormals formals;
    LexicalAssertionTiming timing;
    bool invalid = false;
    void handle(const ast::InvalidAssertionExpr &invalidExpr) {
      // A failed bind of a single cycle delay still retains its concat.
      if (invalidExpr.child &&
          invalidExpr.child->template as_if<ast::SequenceConcatExpr>() &&
          record(timing, *invalidExpr.child, invalidExpr.syntax)) {
        timing.recovered.insert(&invalidExpr);
        invalidExpr.child->visit(*this);
      } else {
        invalid = true;
      }
    }
    void handle(const ast::SequenceConcatExpr &expression) {
      if (!timing.delays.count(&expression))
        record(timing, expression, expression.syntax);
      for (const auto &element : expression.elements)
        element.sequence->visit(*this);
    }
    void handle(const ast::SequenceWithMatchExpr &expression) {
      record(timing, expression, expression.syntax);
      expression.visitExprs(*this);
    }
    void handle(const ast::UnaryAssertionExpr &expression) {
      record(timing, expression, expression.syntax);
      expression.expr.visit(*this);
    }
    void handle(const ast::InvalidExpression &) { invalid = true; }
    void handle(const ast::InvalidTimingControl &) { invalid = true; }
    void handle(const ast::SimpleAssertionExpr &simple) {
      record(timing, simple, simple.syntax);
      if (!simple.expr.bad()) {
        simple.expr.visit(*this);
      } else if (auto formal = recover(simple)) {
        formals.try_emplace(&simple, *formal);
      } else {
        invalid = true;
      }
    }
    void handle(const ast::AssertionInstanceExpression &instance) {
      if (!instance.isRecursiveProperty)
        instance.body.visit(*this);
      for (const auto &[formal, value] : instance.arguments) {
        (void)formal;
        std::visit([&](const auto *actual) { actual->visit(*this); }, value);
      }
      for (const auto *local : instance.localVars)
        if (const auto *initializer = local->getInitializer())
          initializer->visit(*this);
    }
  } check(recoverFormal, recordTiming);
  body.visit(check);
  if (check.invalid || !writtenRanges.empty())
    return;

  const auto &declaration = context.scope->asSymbol();
  auto attrs = originalSourceAttributes(syntax.sourceRange());
  attrs.set("declaration", getSemanticSymbolReference(declaration));
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPointToEnd(&moduleBody);
  auto record = slangir::AssertionBodyOp::create(
      builder, sourceLocation(syntax.sourceRange().start()), TypeRange{},
      ValueRange{}, attrs.getAttrs());
  pendingReferences.push_back(
      {record, &declaration, builder.getStringAttr("declaration"), {}});
  builder.setInsertionPointToStart(&record.getBody().emplaceBlock());
  const auto *saved = lexicalAssertionScope;
  const auto *savedFormals = lexicalAssertionFormals;
  const auto *savedTiming = lexicalAssertionTiming;
  lexicalAssertionScope = context.scope;
  lexicalAssertionFormals = &check.formals;
  lexicalAssertionTiming = &check.timing;
  body.visit(*this);
  lexicalAssertionTiming = savedTiming;
  lexicalAssertionFormals = savedFormals;
  lexicalAssertionScope = saved;
}

// importNode imports the bodies of these two syntax kinds.
template void SlangASTImporter::importLexicalAssertionBody(
    const slang::syntax::SequenceExprSyntax &syntax,
    const slang::ast::ASTContext &context, bool onlyWrittenBounds);
template void SlangASTImporter::importLexicalAssertionBody(
    const slang::syntax::PropertySpecSyntax &syntax,
    const slang::ast::ASTContext &context, bool onlyWrittenBounds);

void SlangASTImporter::importOriginalParameterDefault(
    const slang::ast::ParameterSymbolBase &parameter,
    const OriginalParameterMap &parameters) {
  const auto &symbol = parameter.symbol;
  const auto *scope = symbol.getParentScope();
  if (!scope)
    return;
  const slang::syntax::SyntaxNode *syntax = parameter.defaultValSyntax;
  if (collectVPIReflection &&
      symbol.kind == slang::ast::SymbolKind::Parameter) {
    // ParameterBuilder retains the authored declarator when it replaces
    // the initializer on the elaborated symbol.
    if (!syntax)
      syntax = symbol.getSyntax();
    if (const auto *declarator =
            syntax ? syntax->as_if<slang::syntax::DeclaratorSyntax>() : nullptr)
      syntax =
          declarator->initializer ? declarator->initializer->expr : nullptr;
  } else if (!syntax && symbol.kind == slang::ast::SymbolKind::Parameter) {
    syntax = symbol.as<slang::ast::ParameterSymbol>()
                 .getDeclaredType()
                 ->getInitializerSyntax();
  }
  if (!syntax && symbol.kind == slang::ast::SymbolKind::TypeParameter &&
      symbol.getSyntax())
    if (const auto *declaration =
            symbol.getSyntax()->as_if<slang::syntax::TypeAssignmentSyntax>();
        declaration && declaration->assignment)
      syntax = declaration->assignment->type;
  if (!syntax)
    return;
  auto range = syntax->sourceRange();
  auto attrs = originalSourceAttributes(range);
  slang::ast::ASTContext context(*scope,
                                 slang::ast::LookupLocation::before(symbol));
  if (symbol.kind == slang::ast::SymbolKind::TypeParameter) {
    if (const auto *named = syntax->as_if<slang::syntax::NamedTypeSyntax>();
        named &&
        named->name->kind == slang::syntax::SyntaxKind::IdentifierName) {
      slang::ast::LookupResult lookup;
      slang::ast::Lookup::name(*named->name, context,
                               slang::ast::LookupFlags::Type, lookup);
      if (auto reference = parameters.lookup(lookup.found)) {
        attrs.set("parameter", reference);
        auto node = slangir::SourceTypeReferenceDefaultOp::create(
            builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
            attrs.getAttrs());
        node.getBody().emplaceBlock();
        return;
      }
    }
    bool independent = false;
    if (const auto *integer = syntax->as_if<slang::syntax::IntegerTypeSyntax>())
      independent = integer->dimensions.empty();
    if (syntax->as_if<slang::syntax::KeywordTypeSyntax>())
      independent = syntax->kind != slang::syntax::SyntaxKind::Untyped;
    if (independent) {
      const auto &type = slang::ast::Type::fromSyntax(
          scope->getCompilation(), syntax->as<slang::syntax::DataTypeSyntax>(),
          context, nullptr);
      if (!type.isError()) {
        attrs.set("semantic_type", TypeAttr::get(typeConverter.convert(type)));
        auto node = slangir::SourceTypeDefaultOp::create(
            builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
            attrs.getAttrs());
        node.getBody().emplaceBlock();
        return;
      }
    }
  } else {
    auto valueReference = [&](const slang::syntax::NameSyntax &name) {
      slang::ast::LookupResult lookup;
      slang::ast::Lookup::name(name, context, slang::ast::LookupFlags::None,
                               lookup);
      return lookup.found &&
                     lookup.found->kind == slang::ast::SymbolKind::Parameter
                 ? parameters.lookup(lookup.found)
                 : FlatSymbolRefAttr{};
    };
    if (canImportOriginalValueExpression(
            *syntax, valueReference, /*let=*/false,
            /*allowReal=*/collectVPIReflection &&
                scope->asSymbol().kind ==
                    slang::ast::SymbolKind::InstanceBody)) {
      auto root = slangir::SourceValueDefaultOp::create(
          builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
          attrs.getAttrs());
      root.getBody().emplaceBlock();
      OpBuilder::InsertionGuard rootGuard(builder);
      builder.setInsertionPointToStart(&root.getBody().front());
      importOriginalValueExpression(*syntax, context, valueReference);
      return;
    }
  }
  attrs.set("syntax", builder.getStringAttr(syntax->toString()));
  attrs.set("reason",
            builder.getStringAttr("original parameter default requires an "
                                  "unimplemented source form"));
  auto node = slangir::SourceUnsupportedDefaultOp::create(
      builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
      attrs.getAttrs());
  node.getBody().emplaceBlock();
}

void SlangASTImporter::importSourceParameterActuals(
    const slang::ast::InstanceBodySymbol &body) {
  if (body.flags.has(slang::ast::InstanceFlags::Uninstantiated))
    return;
  const auto parameters = originalParameterMap(body);
  uint64_t ordinal = 0;
  for (const auto &member : body.members()) {
    if (member.getParentScope() != &body ||
        member.kind != slang::ast::SymbolKind::Instance)
      continue;
    const auto &instance = member.as<slang::ast::InstanceSymbol>();
    const auto *syntax = instance.getSyntax();
    // IEEE 1800-2023 23.11: a bound instance is not part of the target's
    // definition, and an instance-targeted bind reaches only some of its
    // instances, so its assignments are not shared definition syntax.
    if (!instance.arrayPath.empty() ||
        instance.body.flags.has(slang::ast::InstanceFlags::Uninstantiated) ||
        instance.body.flags.has(slang::ast::InstanceFlags::FromBind) ||
        !syntax ||
        syntax->kind != slang::syntax::SyntaxKind::HierarchicalInstance ||
        !syntax->parent)
      continue;
    const auto *declaration =
        syntax->parent->as_if<slang::syntax::HierarchyInstantiationSyntax>();
    if (!declaration || !declaration->parameters)
      continue;
    SmallVector<const slang::ast::Symbol *> formals;
    for (const auto *parameter : instance.body.getParameters())
      if (!parameter->isLocalParam())
        formals.push_back(&parameter->symbol);
    slang::ast::ASTContext context(
        body, slang::ast::LookupLocation::before(instance));
    auto sourceParameter = [&](const slang::syntax::NameSyntax &name,
                               bool type) -> FlatSymbolRefAttr {
      slang::ast::LookupResult lookup;
      slang::ast::Lookup::name(name, context,
                               type ? slang::ast::LookupFlags::Type
                                    : slang::ast::LookupFlags::None,
                               lookup);
      if (!type && (!lookup.found ||
                    lookup.found->kind != slang::ast::SymbolKind::Parameter))
        return {};
      return parameters.lookup(lookup.found);
    };
    auto valueReference = [&](const slang::syntax::NameSyntax &name) {
      return sourceParameter(name, false);
    };
    size_t position = 0;
    for (const auto *argument : declaration->parameters->parameters) {
      const slang::ast::Symbol *formal = nullptr;
      const slang::syntax::ExpressionSyntax *expression = nullptr;
      bool named = false;
      if (const auto *actual =
              argument->as_if<slang::syntax::NamedParamAssignmentSyntax>()) {
        named = true;
        expression = actual->expr;
        for (const auto *candidate : formals)
          if (candidate->name == actual->name.valueText()) {
            formal = candidate;
            break;
          }
      } else if (const auto *actual =
                     argument->as_if<
                         slang::syntax::OrderedParamAssignmentSyntax>()) {
        expression = actual->expr;
        if (position < formals.size())
          formal = formals[position];
      }
      ++position;
      // Slang reports malformed actual lists. Do not manufacture a target
      // for recovery nodes or an implicit connection for omitted syntax.
      if (!formal || (!named && !expression))
        continue;
      auto range = argument->sourceRange();
      auto attrs = originalSourceAttributes(range);
      attrs.set("parameter", getSemanticSymbolReference(*formal));
      attrs.set("ordinal", builder.getI64IntegerAttr(ordinal++));
      if (named)
        attrs.set("is_named", builder.getUnitAttr());
      FlatSymbolRefAttr typeReference;
      Type concreteType;
      bool valueExpression = false;
      if (!expression) {
        attrs.set("use_default", builder.getUnitAttr());
      } else if (formal->kind == slang::ast::SymbolKind::TypeParameter) {
        const slang::syntax::NameSyntax *name =
            expression->as_if<slang::syntax::NameSyntax>();
        if (const auto *type =
                expression->as_if<slang::syntax::NamedTypeSyntax>())
          name = type->name;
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
              body.getCompilation(),
              expression->as<slang::syntax::DataTypeSyntax>(), context,
              nullptr);
          if (!type.isError())
            concreteType = typeConverter.convert(type);
        }
      } else {
        valueExpression = canImportOriginalValueExpression(
            *expression, valueReference, /*let=*/false,
            /*allowReal=*/collectVPIReflection);
      }
      if (expression && !typeReference && !concreteType && !valueExpression)
        attrs.set("unavailable_rhs",
                  builder.getStringAttr(expression->toString()));
      auto actual = slangir::SourceParameterActualOp::create(
          builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
          attrs.getAttrs());
      actual.getBody().emplaceBlock();
      pendingReferences.push_back(
          {actual, formal, builder.getStringAttr("parameter")});
      OpBuilder::InsertionGuard guard(builder);
      builder.setInsertionPointToStart(&actual.getBody().front());
      if (typeReference || concreteType) {
        auto typeAttrs = originalSourceAttributes(expression->sourceRange());
        Operation *node;
        if (typeReference) {
          typeAttrs.set("parameter", typeReference);
          node = slangir::SourceTypeReferenceDefaultOp::create(
              builder, sourceLocation(expression->sourceRange().start()),
              TypeRange{}, ValueRange{}, typeAttrs.getAttrs());
        } else {
          typeAttrs.set("semantic_type", TypeAttr::get(concreteType));
          node = slangir::SourceTypeDefaultOp::create(
              builder, sourceLocation(expression->sourceRange().start()),
              TypeRange{}, ValueRange{}, typeAttrs.getAttrs());
        }
        node->getRegion(0).emplaceBlock();
      } else if (valueExpression) {
        importOriginalValueExpression(*expression, context, valueReference);
      }
    }
  }
}

void SlangASTImporter::importSourceDeclaredType(
    const slang::ast::DeclaredType &declared, const slang::ast::Symbol &symbol,
    const OriginalParameterMap &types) {
  const auto *syntax = declared.getTypeSyntax();
  const auto *dimensions = declared.getDimensionSyntax();
  const bool noDimensions = !dimensions || dimensions->empty();
  const auto *scope = symbol.getParentScope();
  auto range = syntax ? syntax->sourceRange() : getSourceRange(symbol);
  auto attrs = originalSourceAttributes(range);
  if (syntax && scope && noDimensions) {
    slang::ast::ASTContext context(*scope,
                                   slang::ast::LookupLocation::before(symbol));
    if (const auto *named = syntax->as_if<slang::syntax::NamedTypeSyntax>();
        named &&
        named->name->kind == slang::syntax::SyntaxKind::IdentifierName) {
      slang::ast::LookupResult lookup;
      slang::ast::Lookup::name(*named->name, context,
                               slang::ast::LookupFlags::Type, lookup);
      if (auto reference = types.lookup(lookup.found)) {
        attrs.set("declaration", reference);
        auto type = slangir::SourceDeclaredTypeReferenceOp::create(
            builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
            attrs.getAttrs());
        type.getBody().emplaceBlock();
        return;
      }
    }
    // Bind only primitive syntax whose meaning is independent of every
    // parameter. Named types use exact source symbols above, not the invalid
    // specialization's resolved DeclaredType.
    bool independent = false;
    if (const auto *integer = syntax->as_if<slang::syntax::IntegerTypeSyntax>())
      independent = integer->dimensions.empty();
    if (syntax->as_if<slang::syntax::KeywordTypeSyntax>())
      independent = syntax->kind != slang::syntax::SyntaxKind::Untyped;
    if (independent) {
      const auto &type = slang::ast::Type::fromSyntax(
          scope->getCompilation(), *syntax, context, nullptr);
      if (!type.isError()) {
        attrs.set("semantic_type", TypeAttr::get(typeConverter.convert(type)));
        auto node = slangir::SourceDeclaredTypeOp::create(
            builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
            attrs.getAttrs());
        node.getBody().emplaceBlock();
        return;
      }
    }
  }
  std::string spelling = syntax ? syntax->toString() : std::string{};
  if (dimensions)
    for (const auto &dimension : *dimensions)
      spelling += dimension->toString();
  if (spelling.empty())
    spelling = symbol.getSyntax() ? symbol.getSyntax()->toString()
                                  : std::string(symbol.name);
  attrs.set("syntax", builder.getStringAttr(spelling));
  auto node = slangir::SourceUnavailableTypeOp::create(
      builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
      attrs.getAttrs());
  node.getBody().emplaceBlock();
}

} // namespace talos::frontend
