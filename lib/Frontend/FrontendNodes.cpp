//===- FrontendNodes.cpp - Importer node dispatch and attributes ----------===//
//
// The visitor: handle() for every AST node kind, importNode(), which builds a
// node's operation and visits its children, and addSpecificAttributes(), the
// attributes of each node kind, with the add*Attributes functions it calls for
// the larger ones; plus coverage options, VPI attributes, modport prototype
// defaults, the untagged-union string check, and the text of constants
// (formatConstant, formatDataConstant, getFoldedIntegerString).
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

#include "llvm/Support/SaveAndRestore.h"

using namespace mlir;

namespace talos::frontend {

namespace {

std::string formatReal(double value) {
  std::array<char, 64> buffer;
  auto [end, error] = std::to_chars(
      buffer.data(), buffer.data() + buffer.size(), value,
      std::chars_format::general, std::numeric_limits<double>::max_digits10);
  if (error != std::errc())
    llvm_unreachable("buffer is too small to format a double");
  return std::string(buffer.data(), end);
}

std::string_view literalTokenText(const slang::syntax::SyntaxNode *syntax) {
  while (syntax) {
    if (auto *paren =
            syntax->as_if<slang::syntax::ParenthesizedExpressionSyntax>()) {
      syntax = paren->expression;
      continue;
    }
    if (syntax->as_if<slang::syntax::LiteralExpressionSyntax>())
      return syntax->getFirstToken().rawText();
    break;
  }
  return {};
}

/// Value of an expression that elaboration folded to an integer constant. It
/// is redundant with the expression tree beneath it, so consumers may ignore
/// it; what it buys is not having to fold that tree a second time. Read back
/// under the same name by the simulation lowering.
constexpr llvm::StringLiteral foldedConstantAttrName = "folded_constant";

/// Mark of a conversion that zero-extends its signed operand. Read back under
/// the same name by the simulation lowering.
constexpr llvm::StringLiteral zeroExtendsAttrName = "zero_extends";

/// Finest precision any timeprecision, timeunit or `timescale in the source
/// declares, whether or not an elaborated scope uses it. Read back under the
/// same name by the simulation lowering.
constexpr llvm::StringLiteral declaredTimePrecisionAttrName =
    "declared_time_precision_fs";

// IEEE 1800-2017 20.7 query order cannot be reconstructed from a canonical
// storage type after unpacked-array typedef boundaries have been erased.
constexpr llvm::StringLiteral arrayQueryDimensionsAttrName =
    "talos.array_query_dimensions";

// A comparison-local number shared by the selector and matching labels
// or by matching operands (6.22.1, 6.23).
constexpr llvm::StringLiteral typeReferenceIdentityAttrName =
    "type_reference_identity";

// Ordered, post-elaboration UDP declaration data.  Slang has already
// normalized table spellings and rejected conflicting rows by the time this
// snapshot is taken; keeping the snapshot in one uniqued dictionary lets all
// instances of a UDP share it without retaining frontend objects.
constexpr llvm::StringLiteral udpMetadataAttrName = "udp_metadata";

std::string getQualifiedLibraryCell(const slang::ast::Symbol &symbol,
                                    StringRef cellName) {
  std::string result;
  if (const slang::SourceLibrary *library = symbol.getSourceLibrary();
      library && !library->name.empty()) {
    result += library->name;
    result.push_back('.');
  }
  result += cellName;
  return result;
}

StringRef getConfigurationRuleKind(const slang::ast::ConfigRule &rule) {
  using slang::syntax::SyntaxKind;
  switch (rule.syntax->kind) {
  case SyntaxKind::CellConfigRule:
    return "cell";
  case SyntaxKind::InstanceConfigRule:
    return "instance";
  default:
    return "unknown";
  }
}

bool containsDirectBoundInstance(const slang::ast::Symbol &symbol) {
  using slang::ast::InstanceFlags;
  using slang::ast::SymbolKind;
  switch (symbol.kind) {
  case SymbolKind::Instance:
    return symbol.as<slang::ast::InstanceSymbol>().body.flags.has(
        InstanceFlags::FromBind);
  case SymbolKind::CheckerInstance:
    return symbol.as<slang::ast::CheckerInstanceSymbol>().body.flags.has(
        InstanceFlags::FromBind);
  case SymbolKind::InstanceArray:
    return llvm::any_of(symbol.as<slang::ast::InstanceArraySymbol>().elements,
                        [](const slang::ast::Symbol *element) {
                          return containsDirectBoundInstance(*element);
                        });
  default:
    return false;
  }
}

/// Finds what can make a two-state value differ from Slang's four-state fold:
/// an unknown operand or intermediate result, whose constants Slang keeps on
/// every subexpression it evaluated, or a user function, which can meet either
/// inside its body.
struct StateDependenceFinder
    : slang::ast::ASTVisitor<StateDependenceFinder,
                             slang::ast::VisitFlags::Expressions> {
  bool found = false;

  template <std::derived_from<slang::ast::Expression> T>
  void handle(const T &node) {
    if (const slang::ConstantValue *value = node.getConstant())
      found |= value->hasUnknown();
    if constexpr (std::same_as<T, slang::ast::CallExpression>)
      found |= !node.isSystemCall();
    if (!found)
      visitDefault(node);
  }
};

/// Whether Slang's four-state fold of `expression` is also its two-state value.
bool foldsAlikeInTwoState(const slang::ast::Expression &expression) {
  StateDependenceFinder finder;
  expression.visit(finder);
  return !finder.found;
}

bool isArrayQueryFunction(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$dimensions", "$unpacked_dimensions", "$left", "$right", "$low",
              "$high", "$increment", "$size"},
             true)
      .Default(false);
}

/// Finds an array query of a scalar bit, logic or reg. Slang gives it no
/// dimension, but its type is equivalent to a simple bit vector of one bit, so
/// it has one (IEEE 1800-2023 6.22.2, 20.7).
struct ScalarQueryFinder
    : slang::ast::ASTVisitor<ScalarQueryFinder,
                             slang::ast::VisitFlags::Expressions> {
  bool found = false;

  template <std::derived_from<slang::ast::Expression> T>
  void handle(const T &node) {
    if constexpr (std::same_as<T, slang::ast::CallExpression>)
      found |= node.isSystemCall() && !node.arguments().empty() &&
               isArrayQueryFunction(node.getSubroutineName()) &&
               node.getSubroutineName() != "$unpacked_dimensions" &&
               node.arguments().front()->type->isScalar();
    if (!found)
      visitDefault(node);
  }
};

/// Whether Slang's fold of `expression` relies on the dimensions that it gives
/// a scalar.
bool queriesScalar(const slang::ast::Expression &expression) {
  ScalarQueryFinder finder;
  expression.visit(finder);
  return finder.found;
}

/// Finds what keeps an expression from folding to its elaboration value: a
/// call of a user subroutine, or a specparam that SDF annotation changes.
struct PatternFoldBlocker
    : slang::ast::ASTVisitor<PatternFoldBlocker,
                             slang::ast::VisitFlags::Expressions> {
  explicit PatternFoldBlocker(
      llvm::function_ref<bool(const slang::ast::SpecparamSymbol &)> annotated)
      : annotated(annotated) {}

  llvm::function_ref<bool(const slang::ast::SpecparamSymbol &)> annotated;
  bool found = false;

  template <std::derived_from<slang::ast::Expression> T>
  void handle(const T &node) {
    if constexpr (std::same_as<T, slang::ast::CallExpression>)
      found |= !node.isSystemCall();
    if constexpr (std::derived_from<T, slang::ast::ValueExpressionBase>)
      if (const auto *specparam =
              node.symbol.template as_if<slang::ast::SpecparamSymbol>())
        found |= annotated(*specparam);
    if (!found)
      visitDefault(node);
  }
};

/// The four-state value of a constant wildcard pattern that Slang did not
/// fold, when it has x or z bits. A pattern that calls a user subroutine is
/// data the subroutine computes, which two-state execution computes in two
/// states. One that reads an SDF-annotated specparam is left to run time,
/// which reads the annotated value (IEEE 1800-2023 32.4.3).
std::optional<std::string> foldTwoStatePattern(
    const slang::ast::Expression &expression, const slang::ast::Scope &scope,
    llvm::function_ref<bool(const slang::ast::SpecparamSymbol &)> annotated) {
  if (expression.getConstant() || !expression.type->isIntegral())
    return std::nullopt;
  PatternFoldBlocker blocker(annotated);
  expression.visit(blocker);
  if (blocker.found)
    return std::nullopt;
  slang::ast::EvalContext context(
      slang::ast::ASTContext(scope, slang::ast::LookupLocation::max),
      slang::ast::EvalFlags::SpecparamsAllowed);
  slang::ConstantValue value = expression.eval(context);
  if (!value.isInteger() || !value.integer().hasUnknown())
    return std::nullopt;
  return formatConstant(value);
}

/// Whether an expression contains a variable, user call, unbounded literal,
/// or SDF-annotated specparam, making it non-constant as an index or key.
struct ConstantIndexBlocker
    : slang::ast::ASTVisitor<ConstantIndexBlocker,
                             slang::ast::VisitFlags::Expressions> {
  explicit ConstantIndexBlocker(
      llvm::function_ref<bool(const slang::ast::SpecparamSymbol &)> annotated)
      : annotated(annotated) {}

  llvm::function_ref<bool(const slang::ast::SpecparamSymbol &)> annotated;
  bool found = false;

  template <std::derived_from<slang::ast::Expression> T>
  void handle(const T &node) {
    if constexpr (std::same_as<T, slang::ast::CallExpression>) {
      found |= !node.isSystemCall();
    } else if constexpr (std::same_as<T, slang::ast::UnboundedLiteral> ||
                         std::same_as<T, slang::ast::AssignmentExpression> ||
                         std::same_as<T, slang::ast::NewClassExpression> ||
                         std::same_as<T, slang::ast::NewArrayExpression>) {
      found = true;
    } else if constexpr (std::derived_from<T,
                                           slang::ast::ValueExpressionBase>) {
      auto kind = node.symbol.kind;
      if (kind == slang::ast::SymbolKind::Specparam)
        found |=
            annotated(node.symbol.template as<slang::ast::SpecparamSymbol>());
      else if (kind != slang::ast::SymbolKind::Parameter &&
               kind != slang::ast::SymbolKind::EnumValue &&
               kind != slang::ast::SymbolKind::Genvar)
        found = true;
    }
    if (!found)
      visitDefault(node);
  }
};

bool constantValueHasUnknown(const slang::ConstantValue &value) {
  if (value.isInteger())
    return value.integer().hasUnknown();
  if (value.isUnpacked())
    return llvm::any_of(value.elements(), constantValueHasUnknown);
  if (value.isQueue())
    return llvm::any_of(*value.queue(), constantValueHasUnknown);
  if (value.isMap())
    return llvm::any_of(*value.map(), [](const auto &entry) {
      return constantValueHasUnknown(entry.first) ||
             constantValueHasUnknown(entry.second);
    });
  if (value.isUnion())
    return constantValueHasUnknown(value.unionVal()->value);
  return false;
}

/// Whether `expression` is a constant index or key expression whose four-state
/// value contains any X or Z bit before implicit conversion (7.4.5, 7.8.4,
/// 7.8.5, 7.10.1, 11.5.1).
bool isConstantInvalidIndex(
    const slang::ast::Expression &expression, const slang::ast::Scope &scope,
    llvm::function_ref<bool(const slang::ast::SpecparamSymbol &)> annotated) {
  const slang::ast::Expression *written = &expression;
  while (const auto *conversion =
             written->as_if<slang::ast::ConversionExpression>()) {
    if (!conversion->isImplicit())
      break;
    written = &conversion->operand();
  }
  if (const auto *unbased =
          written->as_if<slang::ast::UnbasedUnsizedIntegerLiteral>())
    return unbased->getLiteralValue().isUnknown();
  ConstantIndexBlocker blocker(annotated);
  written->visit(blocker);
  if (blocker.found)
    return false;
  if (const slang::ConstantValue *constant = written->getConstant())
    return constantValueHasUnknown(*constant);
  slang::ast::EvalContext context(
      slang::ast::ASTContext(scope, slang::ast::LookupLocation::max),
      slang::ast::EvalFlags::SpecparamsAllowed);
  slang::ConstantValue value = written->eval(context);
  return value && constantValueHasUnknown(value);
}

} // namespace

std::string formatConstant(const slang::ConstantValue &value) {
  if (value.isString())
    return value.str();
  return value.toString(slang::SVInt::MAX_BITS, /*exactUnknowns=*/true);
}

std::string formatDataConstant(const slang::ConstantValue &value,
                               bool twoState) {
  if (!twoState)
    return formatConstant(value);
  slang::ConstantValue projected = value;
  auto project = [&](auto &&self, slang::ConstantValue &item) -> void {
    if (item.isInteger())
      item.integer().flattenUnknowns();
    else if (item.isUnpacked())
      for (auto &element : item.elements())
        self(self, element);
  };
  project(project, projected);
  return formatConstant(projected);
}

namespace {

/// Resolve the declaration named by the LRM alias form
/// `nettype original alias;`. Slang exposes the canonical data type but not
/// this direct VPI identity edge.
const slang::ast::NetType *
getDirectAliasedNetType(const slang::ast::NetType &netType) {
  const auto *syntax = netType.getSyntax();
  const auto *scope = netType.getParentScope();
  if (!syntax || !scope ||
      syntax->kind != slang::syntax::SyntaxKind::NetTypeDeclaration)
    return nullptr;
  const auto &declaration =
      syntax->as<slang::syntax::NetTypeDeclarationSyntax>();
  if (declaration.withFunction ||
      declaration.type->kind != slang::syntax::SyntaxKind::NamedType)
    return nullptr;
  const auto &named = declaration.type->as<slang::syntax::NamedTypeSyntax>();
  slang::ast::ASTContext context(*scope,
                                 slang::ast::LookupLocation::after(netType),
                                 slang::ast::ASTFlags::AllowNetType);
  slang::ast::LookupResult result;
  slang::ast::Lookup::name(*named.name, context, slang::ast::LookupFlags::Type,
                           result);
  if (!result.found || result.found == &netType ||
      result.found->kind != slang::ast::SymbolKind::NetType)
    return nullptr;
  return &result.found->as<slang::ast::NetType>();
}

/// Slang exposes the resolver written directly on a nettype declaration but
/// currently returns null for aliases. Follow the direct declaration chain so
/// executable nets retain the effective resolution function.
const slang::ast::SubroutineSymbol *
getEffectiveResolutionFunction(const slang::ast::NetType &netType) {
  if (const auto *function = netType.getResolutionFunction())
    return function;
  const auto *aliased = getDirectAliasedNetType(netType);
  return aliased ? getEffectiveResolutionFunction(*aliased) : nullptr;
}

const slang::ast::Type *
getDeclaredSelectionType(const slang::ast::Expression &expression) {
  using namespace slang::ast;
  if (ValueExpressionBase::isKind(expression.kind))
    return &expression.as<ValueExpressionBase>().symbol.getType();
  if (expression.kind != ExpressionKind::ElementSelect)
    return nullptr;

  const auto &select = expression.as<ElementSelectExpression>();
  const slang::ast::Type *valueType = getDeclaredSelectionType(select.value());
  if (!valueType)
    return nullptr;
  const slang::ast::Type &selectedType = unwrapTypeAliases(*valueType);
  if (selectedType.kind == SymbolKind::PackedArrayType)
    return &selectedType.as<PackedArrayType>().elementType;
  if (selectedType.kind == SymbolKind::FixedSizeUnpackedArrayType)
    return &selectedType.as<FixedSizeUnpackedArrayType>().elementType;
  return nullptr;
}

bool isEffectivelySigned(const slang::ast::Expression &expression) {
  using namespace slang::ast;
  if (ValueExpressionBase::isKind(expression.kind))
    return isWholeTypeSigned(
        expression.as<ValueExpressionBase>().symbol.getType());
  if (expression.kind != ExpressionKind::ElementSelect)
    return expression.type->isSigned();

  const auto &select = expression.as<ElementSelectExpression>();
  const slang::ast::Type *valueType = getDeclaredSelectionType(select.value());
  const slang::ast::Type *resultType = getDeclaredSelectionType(expression);
  if (!valueType || !resultType)
    return expression.type->isSigned();

  const slang::ast::Type &selectedType = unwrapTypeAliases(*valueType);
  if (selectedType.kind == SymbolKind::PackedArrayType) {
    // An individual packed element is unsigned unless its element type is a
    // named type whose whole declaration is signed.
    return resultType->kind == SymbolKind::TypeAlias &&
           isWholeTypeSigned(*resultType);
  }
  return isWholeTypeSigned(*resultType);
}

/// IEEE 1800-2023 3.14.3: the global time precision is the minimum of every
/// timeprecision statement, every timeunit precision argument and the
/// smallest `timescale precision in the design. A declaration counts even
/// when no elaborated scope takes its time scale from it, so this reads the
/// parsed source rather than the scopes.
std::optional<uint64_t>
getDeclaredTimePrecision(const slang::ast::Compilation &compilation) {
  struct Visitor : slang::syntax::SyntaxVisitor<Visitor> {
    std::optional<uint64_t> precision;

    void accumulate(slang::parsing::Token token) {
      if (token.kind != slang::parsing::TokenKind::TimeLiteral ||
          token.isMissing())
        return;
      std::optional<slang::TimeScaleValue> value =
          slang::TimeScaleValue::fromLiteral(token.realValue(),
                                             token.numericFlags().unit());
      if (!value)
        return;
      uint64_t femtoseconds = getFemtoseconds(*value);
      precision = precision ? std::min(*precision, femtoseconds) : femtoseconds;
    }

    void handle(const slang::syntax::TimeUnitsDeclarationSyntax &syntax) {
      if (syntax.keyword.kind ==
          slang::parsing::TokenKind::TimePrecisionKeyword)
        accumulate(syntax.time);
      else if (syntax.divider)
        accumulate(syntax.divider->value);
      visitDefault(syntax);
    }

    // Directives survive only as trivia of the token that follows them.
    void visitToken(slang::parsing::Token token) {
      for (const slang::parsing::Trivia &trivia : token.trivia())
        if (trivia.kind == slang::parsing::TriviaKind::Directive)
          if (const slang::syntax::SyntaxNode *directive = trivia.syntax();
              directive &&
              directive->kind == slang::syntax::SyntaxKind::TimeScaleDirective)
            accumulate(directive->as<slang::syntax::TimeScaleDirectiveSyntax>()
                           .timePrecision);
    }
  } visitor;
  for (const std::shared_ptr<slang::syntax::SyntaxTree> &tree :
       compilation.getSyntaxTrees())
    tree->root().visit(visitor);
  return visitor.precision;
}

std::optional<slangir::CoverageOptionKind>
convertCoverageOptionName(std::string_view name) {
  using Kind = slangir::CoverageOptionKind;
  return llvm::StringSwitch<std::optional<Kind>>(name)
      .Case("name", Kind::Name)
      .Case("weight", Kind::Weight)
      .Case("goal", Kind::Goal)
      .Case("comment", Kind::Comment)
      .Case("at_least", Kind::AtLeast)
      .Case("auto_bin_max", Kind::AutoBinMax)
      .Case("cross_num_print_missing", Kind::CrossNumPrintMissing)
      .Case("cross_retain_auto_bins", Kind::CrossRetainAutoBins)
      .Case("detect_overlap", Kind::DetectOverlap)
      .Case("per_instance", Kind::PerInstance)
      .Case("get_inst_coverage", Kind::GetInstCoverage)
      .Case("strobe", Kind::Strobe)
      .Case("merge_instances", Kind::MergeInstances)
      .Case("distribute_first", Kind::DistributeFirst)
      .Case("real_interval", Kind::RealInterval)
      .Default(std::nullopt);
}

int32_t vpiDefaultNetType(slang::ast::NetType::NetKind kind) {
  using Net = slang::ast::NetType;
  switch (kind) {
  case Net::Wire:
    return 1;
  case Net::WAnd:
    return 2;
  case Net::WOr:
    return 3;
  case Net::Tri:
    return 4;
  case Net::Tri0:
    return 5;
  case Net::Tri1:
    return 6;
  case Net::TriReg:
    return 7;
  case Net::TriAnd:
    return 8;
  case Net::TriOr:
    return 9;
  case Net::Unknown:
    return 12; // The parser uses Unknown for explicit none.
  case Net::UWire:
    return 13;
  case Net::Supply0:
  case Net::Supply1:
  case Net::UserDefined:
  case Net::Interconnect:
    llvm_unreachable("not a default_nettype directive operand");
  }
  llvm_unreachable("unknown default net type");
}

int32_t vpiUnconnectedDrive(slang::ast::UnconnectedDrive drive) {
  using Drive = slang::ast::UnconnectedDrive;
  switch (drive) {
  case Drive::None:
    return 1; // vpiHighZ
  case Drive::Pull1:
    return 2;
  case Drive::Pull0:
    return 3;
  }
  llvm_unreachable("unknown unconnected drive");
}

template <typename Node>
inline constexpr bool isInvalidSemanticNode =
    std::same_as<Node, slang::ast::InvalidTimingControl> ||
    std::same_as<Node, slang::ast::InvalidConstraint> ||
    std::same_as<Node, slang::ast::InvalidAssertionExpr> ||
    std::same_as<Node, slang::ast::InvalidBinsSelectExpr> ||
    std::same_as<Node, slang::ast::InvalidPattern> ||
    std::same_as<Node, slang::ast::ErrorType>;

} // namespace

#define SLANG_AST_NODE(Category, Kind, CppType)                                \
  void SlangASTImporter::handle(const slang::ast::CppType &node) {             \
    if constexpr (isInvalidSemanticNode<slang::ast::CppType>)                  \
      recordInvalidNode(node, #CppType);                                       \
    else                                                                       \
      importNode<slangir::CppType##Op>(node);                                  \
  }
#include "talos/Dialect/Slang/SlangASTNodes.def"
#undef SLANG_AST_NODE

void SlangASTImporter::handle(const slang::ast::InvalidStatement &node) {
  if (recoveredDumpVarsStatements.contains(&node) && node.child) {
    node.child->visit(*this);
    return;
  }
  recordInvalidNode(node, "InvalidStatement");
}

void SlangASTImporter::handle(const slang::ast::InvalidExpression &node) {
  if (recoveredDumpVarsExpressions.contains(&node) && node.child) {
    node.child->visit(*this);
    return;
  }
  recordInvalidNode(node, "InvalidExpression");
}

void SlangASTImporter::handle(const slang::ast::InvalidSymbol &node) {
  recordInvalidNode(node, "InvalidSymbol");
}

template <typename Node>
void SlangASTImporter::recordInvalidNode(const Node &node, StringRef kind) {
  if constexpr (std::same_as<Node, slang::ast::InvalidAssertionExpr>) {
    if (lexicalAssertionTiming &&
        lexicalAssertionTiming->recovered.contains(&node)) {
      node.child->visit(*this);
      return;
    }
  }
  // A symbol records the scope it belongs to. An expression or a statement
  // does not, so for those the scope being visited is what stands in for it.
  const slang::ast::Scope *scope = nullptr;
  if constexpr (std::derived_from<Node, slang::ast::Symbol>)
    scope = node.getParentScope();
  if (!scope)
    scope = getCurrentScope();
  if (scope && scope->isUninstantiated())
    return;
  sawInvalidNode = true;
  slang::SourceLocation location;
  if constexpr (requires { node.sourceRange; })
    location = node.sourceRange.start();
  else if constexpr (std::derived_from<Node, slang::ast::Symbol>)
    location = node.location;
  // slang stays silent for most of these, so naming the node and its source
  // is the only thing that makes the failure diagnosable.
  emitError(location.valid() ? sourceLocation(location)
                             : UnknownLoc::get(builder.getContext()))
      << "invalid semantic AST node in elaborated code: " << kind;
}

template <typename Node>
const slang::ast::Type *
SlangASTImporter::getUncanonicalizedSemanticType(const Node &node) {
  if constexpr (std::derived_from<Node, slang::ast::Type>) {
    return &node;
  } else if constexpr (std::derived_from<Node, slang::ast::Expression>) {
    return node.type;
  } else if constexpr (requires { node.getType(); }) {
    if constexpr (std::same_as<std::remove_cvref_t<decltype(node.getType())>,
                               slang::ast::Type>)
      return &node.getType();
  } else if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
    if (const auto *declaredType = node.getDeclaredType())
      return &declaredType->getType();
  }
  return nullptr;
}

template <typename Node>
std::optional<Type> SlangASTImporter::getSemanticType(const Node &node) {
  if constexpr (std::derived_from<Node, slang::ast::Type>) {
    return typeConverter.convert(node);
  } else if constexpr (std::same_as<std::remove_cvref_t<Node>,
                                    slang::ast::CallExpression>) {
    // Slang currently exposes the two value-returning global sampled
    // functions as `bit`, although 16.9.4 defines each as the sampled value
    // of its expression. Freeze the LRM result type in semantic IR so X/Z
    // and widths survive independently of their use context. The eight
    // transition/stability predicates intentionally retain Slang's bit
    // result type.
    StringRef name = node.getSubroutineName();
    if (node.isSystemCall() &&
        (name == "$past_gclk" || name == "$future_gclk") &&
        node.arguments().size() == 1 && node.arguments().front())
      return typeConverter.convert(*node.arguments().front()->type);
    return typeConverter.convert(*node.type);
  } else if constexpr (std::derived_from<Node, slang::ast::Expression>) {
    return typeConverter.convert(*node.type);
  } else if constexpr (requires { node.getType(); }) {
    if constexpr (std::same_as<std::remove_cvref_t<decltype(node.getType())>,
                               slang::ast::Type>)
      return typeConverter.convert(node.getType());
  } else if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
    if (const auto *declaredType = node.getDeclaredType())
      return typeConverter.convert(declaredType->getType());
  }
  return std::nullopt;
}

StringRef
SlangASTImporter::getSpelling(const slang::ast::Expression &expression) {
  slang::SourceRange range = expression.sourceRange;
  slang::SourceLocation start =
      sourceManager.getFullyOriginalLoc(range.start());
  slang::SourceLocation end = sourceManager.getFullyOriginalLoc(range.end());
  if (!start.valid() || !end.valid() || start.buffer() != end.buffer())
    return {};
  StringRef text = sourceManager.getSourceText(start.buffer());
  return text.slice(start.offset(), end.offset());
}

template <typename Op>
void SlangASTImporter::setReferencedSymbol(NamedAttrList &attrs,
                                           const slang::ast::Symbol &symbol) {
  OperationName operationName(Op::getOperationName(), builder.getContext());
  setSymbolReference(attrs, symbol,
                     Op::getReferencedSymbolAttrName(operationName),
                     Op::getReferencedPathAttrName(operationName));
}

template <typename Op>
void SlangASTImporter::addDefaultClocking(NamedAttrList &attrs,
                                          const slang::ast::Scope *scope) {
  if (!scope)
    return;
  if (const slang::ast::Symbol *clocking =
          compilation.getDefaultClocking(*scope)) {
    OperationName operationName(Op::getOperationName(), builder.getContext());
    setSymbolReference(attrs, *clocking,
                       Op::getDefaultClockingSymbolAttrName(operationName),
                       Op::getDefaultClockingPathAttrName(operationName));
  }
}

template <typename Node>
bool SlangASTImporter::canMakeDefaultAssertionInstance(const Node &node) {
  return std::ranges::all_of(node.ports, [](const auto *port) {
    return port->defaultValueSyntax != nullptr;
  });
}

bool SlangASTImporter::isBodylessConstraintPrototype(
    const slang::ast::ConstraintBlockSymbol &node) {
  const slang::syntax::SyntaxNode *syntax = node.getSyntax();
  return syntax &&
         syntax->kind == slang::syntax::SyntaxKind::ConstraintPrototype &&
         node.getConstraints().kind == slang::ast::ConstraintKind::Invalid;
}

template <typename Op>
void SlangASTImporter::addSequenceRange(
    NamedAttrList &attrs, const slang::ast::SequenceRange &range) {
  OperationName operationName(Op::getOperationName(), builder.getContext());
  attrs.set(Op::getRangeMinAttrName(operationName),
            builder.getI64IntegerAttr(range.min));
  attrs.set(Op::getRangeIsUnboundedAttrName(operationName),
            builder.getBoolAttr(!range.max));
  if (range.max)
    attrs.set(Op::getRangeMaxAttrName(operationName),
              builder.getI64IntegerAttr(*range.max));
}

template <typename Op>
void SlangASTImporter::addRepetition(
    NamedAttrList &attrs,
    const std::optional<slang::ast::SequenceRepetition> &repetition,
    ArrayAttr lexicalBounds) {
  OperationName operationName(Op::getOperationName(), builder.getContext());
  attrs.set(Op::getHasRepetitionAttrName(operationName),
            builder.getBoolAttr(repetition.has_value()));
  attrs.set(Op::getRepetitionIsUnboundedAttrName(operationName),
            builder.getBoolAttr(!lexicalBounds && repetition &&
                                !repetition->range.max));
  if (!repetition)
    return;
  attrs.set(Op::getRepetitionKindAttrName(operationName),
            slangir::SequenceRepetitionKindAttr::get(
                builder.getContext(), convertEnum(repetition->kind)));
  if (lexicalBounds) {
    attrs.set(Op::getLexicalBoundsAttrName(operationName), lexicalBounds);
    return;
  }
  attrs.set(Op::getRepetitionMinAttrName(operationName),
            builder.getI64IntegerAttr(repetition->range.min));
  if (repetition->range.max)
    attrs.set(Op::getRepetitionMaxAttrName(operationName),
              builder.getI64IntegerAttr(*repetition->range.max));
}

void SlangASTImporter::diagnoseUntaggedUnionStrings(
    const slang::ast::Type &sourceType) {
  const slang::ast::Type &type = sourceType.getCanonicalType();
  if (!checkedUnionTypes.insert(&type).second)
    return;
  std::function<bool(const slang::ast::Type &)> holdsString =
      [&](const slang::ast::Type &member) {
        const slang::ast::Type &canonical = member.getCanonicalType();
        if (canonical.isString())
          return true;
        if (canonical.kind ==
            slang::ast::SymbolKind::FixedSizeUnpackedArrayType)
          return holdsString(*canonical.getArrayElementType());
        if (canonical.kind != slang::ast::SymbolKind::UnpackedStructType)
          return false;
        for (const auto &field :
             canonical.as<slang::ast::UnpackedStructType>()
                 .template membersOfType<slang::ast::FieldSymbol>())
          if (holdsString(field.getType()))
            return true;
        return false;
      };
  if (type.kind == slang::ast::SymbolKind::FixedSizeUnpackedArrayType) {
    diagnoseUntaggedUnionStrings(*type.getArrayElementType());
    return;
  }
  if (type.kind == slang::ast::SymbolKind::UnpackedStructType) {
    for (const auto &field :
         type.as<slang::ast::UnpackedStructType>()
             .template membersOfType<slang::ast::FieldSymbol>())
      diagnoseUntaggedUnionStrings(field.getType());
    return;
  }
  if (type.kind != slang::ast::SymbolKind::UnpackedUnionType)
    return;
  const auto &value = type.as<slang::ast::UnpackedUnionType>();
  for (const auto &field :
       value.template membersOfType<slang::ast::FieldSymbol>()) {
    diagnoseUntaggedUnionStrings(field.getType());
    if (value.isTagged || !holdsString(field.getType()))
      continue;
    emitError(sourceLocation(field.location))
        << "IEEE 1800-2023 7.3 forbids a string member in an untagged union";
    sawInvalidNode = true;
  }
}

// As in addSpecificAttributes: sets the attribute Name of the node's operation.
#define SET_OP_ATTR(Name, Value)                                               \
  attrs.set(Op::get##Name##AttrName(operationName), (Value))

void SlangASTImporter::addInstanceBodyAttributes(
    const slang::ast::InstanceBodySymbol &node, NamedAttrList &attrs) {
  slang::TimeScale scale = node.getTimeScale().value_or(slang::TimeScale{});
  attrs.set("time_unit_fs",
            builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
  attrs.set("time_precision_fs",
            builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
  if (node.parentInstance && node.parentInstance->isInterface())
    attrs.set(
        "virtual_interface_identity",
        typeConverter.getVirtualInterfaceIdentity(node, *node.parentInstance));
  if (node.parentInstance) {
    const slang::ast::DefinitionSymbol &definition = node.getDefinition();
    attrs.set(sim::metadata::VpiDefinitionName::getNameStr(),
              builder.getStringAttr(definition.name));
    attrs.set(sim::metadata::VpiTop::getNameStr(),
              builder.getBoolAttr(node.parentInstance->isTopLevel()));
    attrs.set(sim::metadata::VpiAutomatic::getNameStr(),
              builder.getBoolAttr(definition.defaultLifetime ==
                                  slang::ast::VariableLifetime::Automatic));
    attrs.set(sim::metadata::VpiCellInstance::getNameStr(),
              builder.getBoolAttr(definition.cellDefine));
    if (const slang::syntax::SyntaxNode *declaration = definition.getSyntax()) {
      auto directives = optionalDirectives.find(declaration);
      if (directives != optionalDirectives.end()) {
        const OptionalDirectiveState &state = directives->second;
        // The runtime reports vpiDelayModeNone without a record (E.4 to
        // E.7).
        if (state.delayMode != 1)
          attrs.set(sim::metadata::VpiDefDelayMode::getNameStr(),
                    builder.getI32IntegerAttr(state.delayMode));
        if (state.decayTime)
          attrs.set(sim::metadata::DefaultDecayTime::getNameStr(),
                    builder.getF64FloatAttr(*state.decayTime));
        if (state.triregStrength)
          attrs.set(sim::metadata::DefaultTriregStrength::getNameStr(),
                    builder.getI32IntegerAttr(*state.triregStrength));
      }
    }
    using VPIKind = reflection::VPIObjectKind;
    VPIKind scopeKind = VPIKind::Module;
    switch (node.parentInstance->getDefinition().definitionKind) {
    case slang::ast::DefinitionKind::Module:
      scopeKind = VPIKind::Module;
      break;
    case slang::ast::DefinitionKind::Interface:
      scopeKind = VPIKind::Interface;
      break;
    case slang::ast::DefinitionKind::Program:
      scopeKind = VPIKind::Program;
      break;
    }
    attrs.set("vpi_scope_kind",
              builder.getI32IntegerAttr(static_cast<uint16_t>(scopeKind)));
    bool isScopeMember = false;
    if (const slang::ast::Scope *parent = node.parentInstance->getParentScope())
      for (const slang::ast::Symbol &member : parent->members())
        isScopeMember |= &member == node.parentInstance;
    if (!isScopeMember)
      attrs.set("is_virtual_interface_type_instance",
                builder.getBoolAttr(true));
  }
}

void SlangASTImporter::addParameterAttributes(
    const slang::ast::ParameterSymbol &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::ParameterSymbolOp;
  // IEEE 1800-2023 37.28 distinguishes a directly declared packed range
  // from the resolved range of a built-in or typedef type. Inspect only
  // dimensions written on this declaration; resolved dimensions would
  // incorrectly make `parameter int p` and typedef-provided ranges look
  // explicit.
  const slang::syntax::DataTypeSyntax *typeSyntax =
      node.getDeclaredType()->getTypeSyntax();
  bool hasExplicitRange = false;
  if (typeSyntax) {
    if (slang::syntax::IntegerTypeSyntax::isKind(typeSyntax->kind))
      hasExplicitRange = !typeSyntax->as<slang::syntax::IntegerTypeSyntax>()
                              .dimensions.empty();
    else if (typeSyntax->kind == slang::syntax::SyntaxKind::StructType ||
             typeSyntax->kind == slang::syntax::SyntaxKind::UnionType)
      hasExplicitRange = !typeSyntax->as<slang::syntax::StructUnionTypeSyntax>()
                              .dimensions.empty();
    else if (typeSyntax->kind == slang::syntax::SyntaxKind::EnumType)
      hasExplicitRange =
          !typeSyntax->as<slang::syntax::EnumTypeSyntax>().dimensions.empty();
    else if (typeSyntax->kind == slang::syntax::SyntaxKind::ImplicitType)
      hasExplicitRange = !typeSyntax->as<slang::syntax::ImplicitTypeSyntax>()
                              .dimensions.empty();
    else if (typeSyntax->kind == slang::syntax::SyntaxKind::NamedType) {
      // Slang represents dimensions written after a named type as
      // selectors on the terminal name (`T [7:0]` and `pkg::T [7:0]`).
      // They are declaration-local even though the element type is an
      // alias, so retain the outer range provenance.
      const slang::syntax::NameSyntax *name =
          typeSyntax->as<slang::syntax::NamedTypeSyntax>().name;
      while (name->kind == slang::syntax::SyntaxKind::ScopedName)
        name = name->as<slang::syntax::ScopedNameSyntax>().right;
      if (name->kind == slang::syntax::SyntaxKind::IdentifierSelectName)
        hasExplicitRange =
            !name->as<slang::syntax::IdentifierSelectNameSyntax>()
                 .selectors.empty();
    }
  }
  if (hasExplicitRange)
    SET_OP_ATTR(HasExplicitRange, builder.getUnitAttr());
}

/// Whether parentheses end the scope of a clock in a sequence before a property
/// operator does (IEEE 1800-2023 16.13.3).
static bool isSequenceInParentheses(const slang::syntax::SyntaxNode *syntax) {
  // Slang gives an expression the parentheses around it as its syntax.
  for (; syntax; syntax = syntax->parent) {
    using slang::syntax::SyntaxKind;
    if (syntax->kind == SyntaxKind::ParenthesizedSequenceExpr ||
        syntax->kind == SyntaxKind::ParenthesizedPropertyExpr)
      return true;
    if (!slang::syntax::SequenceExprSyntax::isKind(syntax->kind) &&
        syntax->kind != SyntaxKind::DelayedSequenceElement &&
        syntax->kind != SyntaxKind::ClockingPropertyExpr &&
        syntax->kind != SyntaxKind::SimplePropertyExpr)
      return false;
  }
  return false;
}

/// The signal of the clocking block's own instance that a clockvar names, or
/// null if it is associated with another expression, such as a signal of a
/// nested instance (IEEE 1800-2023 14.5). A virtual interface finds a signal by
/// its path in the interface.
static const slang::ast::Symbol *
getClockingSignal(const slang::ast::ClockVarSymbol &clockVar,
                  const slang::ast::Expression &source) {
  const slang::ast::Scope *block = clockVar.getParentScope();
  const auto *named = source.as_if<slang::ast::ValueExpressionBase>();
  const slang::ast::Scope *scope =
      named ? named->symbol.getParentScope() : nullptr;
  if (!block || !scope ||
      scope->getContainingInstance() != block->getContainingInstance() ||
      (scope->asSymbol().kind != slang::ast::SymbolKind::InstanceBody &&
       scope->asSymbol().kind != slang::ast::SymbolKind::GenerateBlock))
    return nullptr;
  return &named->symbol;
}

/// The signal of the clocking block's own instance and the constant packed bits
/// of it that a clocking output expression such as `bus[3:1]` selects.
static std::optional<
    std::pair<const slang::ast::ValueExpressionBase *, uint64_t>>
getClockingOutputBits(const slang::ast::ClockVarSymbol &clockVar,
                      const slang::ast::Expression &source) {
  auto bits = SlangASTImporter::getConstantPackedBits(clockVar, source);
  if (!bits || !getClockingSignal(clockVar, *bits->first))
    return std::nullopt;
  return bits;
}

void SlangASTImporter::addMemberAccessAttributes(
    const slang::ast::MemberAccessExpression &node, NamedAttrList &attrs) {
  using Op = slangir::MemberAccessExpressionOp;
  setReferencedSymbol<Op>(attrs, node.member);
  // Preserve qualification and conditional expressions for inferred-event
  // diagnostics. Arguments of calls are abbreviated at the use.
  if (node.value().type->isClass() || node.value().type->isVirtualInterface()) {
    StringRef text = getSpelling(node).trim();
    if (text.contains('.') && !text.contains('\n') && !text.contains('\r') &&
        !node.value().as_if<slang::ast::CallExpression>())
      attrs.set("member_spelling", builder.getStringAttr(text));
  }
  attrs.set("member_name",
            builder.getStringAttr(node.value().type->isVirtualInterface()
                                      ? getInterfaceMemberPath(node.member)
                                      : std::string(node.member.name)));
  if (node.member.kind == slang::ast::SymbolKind::ModportPort) {
    const auto &port = node.member.template as<slang::ast::ModportPortSymbol>();
    attrs.set("virtual_interface_access_direction",
              slangir::ArgumentDirectionAttr::get(builder.getContext(),
                                                  convertEnum(port.direction)));
    if (const slang::ast::Scope *scope = port.getParentScope())
      attrs.set("virtual_interface_modport",
                builder.getStringAttr(scope->asSymbol().name));
  } else if (node.member.kind == slang::ast::SymbolKind::ClockVar) {
    const auto &clockVar =
        node.member.template as<slang::ast::ClockVarSymbol>();
    if (const slang::ast::Expression *source = clockVar.getInitializer()) {
      const slang::ast::Symbol *sourceSymbol =
          getClockingSignal(clockVar, *source);
      if (sourceSymbol)
        attrs.set("virtual_interface_clocking_signal_member",
                  builder.getStringAttr(getInterfaceMemberPath(*sourceSymbol)));
      else if (clockVar.direction != slang::ast::ArgumentDirection::Out)
        attrs.set("virtual_interface_clocking_source_expression",
                  builder.getUnitAttr());
      // A drive writes the selected bits of the signal (14.3, 14.16).
      if (!sourceSymbol &&
          clockVar.direction != slang::ast::ArgumentDirection::In) {
        auto bits = getClockingOutputBits(clockVar, *source);
        std::optional<Type> type =
            bits ? getSemanticType(*bits->first) : std::nullopt;
        if (!type) {
          attrs.set("virtual_interface_clocking_output_unaddressable",
                    builder.getUnitAttr());
        } else {
          attrs.set("virtual_interface_clocking_output_member",
                    builder.getStringAttr(
                        getInterfaceMemberPath(bits->first->symbol)));
          attrs.set("virtual_interface_clocking_output_low",
                    builder.getI64IntegerAttr(bits->second));
          attrs.set("virtual_interface_clocking_output_type",
                    TypeAttr::get(*type));
        }
      }
    }
    attrs.set("virtual_interface_access_direction",
              slangir::ArgumentDirectionAttr::get(
                  builder.getContext(), convertEnum(clockVar.direction)));
    attrs.set("virtual_interface_clocking", builder.getUnitAttr());
    const slang::ast::Type &receiverType =
        unwrapTypeAliases(node.value().type->getCanonicalType());
    if (receiverType.kind == slang::ast::SymbolKind::VirtualInterfaceType) {
      const auto &virtualType =
          receiverType.as<slang::ast::VirtualInterfaceType>();
      if (virtualType.modport)
        attrs.set("virtual_interface_modport",
                  builder.getStringAttr(virtualType.modport->name));
    }
    if (const slang::ast::Scope *scope = clockVar.getParentScope()) {
      attrs.set(
          "virtual_interface_clocking_block",
          builder.getStringAttr(getInterfaceMemberPath(scope->asSymbol())));
      const auto &clocking =
          scope->asSymbol().as<slang::ast::ClockingBlockSymbol>();
      addVirtualClockingEventDescriptor(attrs, clocking);

      slang::TimeScale scale =
          scope->getTimeScale().value_or(slang::TimeScale{});
      attrs.set("virtual_interface_clock_time_unit_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
      attrs.set("virtual_interface_clock_time_precision_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
    }
    auto addSkew = [&](StringRef prefix, const slang::ast::ClockingSkew &skew,
                       bool defaultOneStep) {
      attrs.set((prefix + "_edge").str(),
                slangir::EdgeKindAttr::get(builder.getContext(),
                                           convertEnum(skew.edge)));
      if (!skew.delay) {
        if (!skew.hasValue() && defaultOneStep)
          attrs.set((prefix + "_one_step").str(), builder.getUnitAttr());
        else if (!skew.hasValue())
          attrs.set((prefix + "_delay").str(), builder.getStringAttr("0"));
        else
          attrs.set((prefix + "_edge_only").str(), builder.getUnitAttr());
        return;
      }
      if (skew.delay->kind == slang::ast::TimingControlKind::OneStepDelay) {
        attrs.set((prefix + "_one_step").str(), builder.getUnitAttr());
        return;
      }
      if (const auto *delay = skew.delay->as_if<slang::ast::DelayControl>()) {
        slang::ast::EvalContext evalContext(clockVar);
        slang::ConstantValue value = delay->expr.eval(evalContext);
        if (value) {
          attrs.set((prefix + "_delay").str(),
                    builder.getStringAttr(formatConstant(value)));
          attrs.set((prefix + "_delay_is_real").str(),
                    builder.getBoolAttr(value.isReal() || value.isShortReal()));
        }
      }
    };
    const auto &clocking = clockVar.getParentScope()
                               ->asSymbol()
                               .template as<slang::ast::ClockingBlockSymbol>();
    slang::ast::ClockingSkew inputSkew = clockVar.inputSkew.hasValue()
                                             ? clockVar.inputSkew
                                             : clocking.getDefaultInputSkew();
    slang::ast::ClockingSkew outputSkew = clockVar.outputSkew.hasValue()
                                              ? clockVar.outputSkew
                                              : clocking.getDefaultOutputSkew();
    addSkew("virtual_interface_clock_input_skew", inputSkew,
            /*defaultOneStep=*/true);
    addSkew("virtual_interface_clock_output_skew", outputSkew,
            /*defaultOneStep=*/false);
  } else if (node.member.kind == slang::ast::SymbolKind::ClockingBlock) {
    const auto &clocking =
        node.member.template as<slang::ast::ClockingBlockSymbol>();
    attrs.set("virtual_interface_clocking_block_event", builder.getUnitAttr());
    const slang::ast::Type &receiverType =
        unwrapTypeAliases(node.value().type->getCanonicalType());
    if (receiverType.kind == slang::ast::SymbolKind::VirtualInterfaceType) {
      const auto &virtualType =
          receiverType.as<slang::ast::VirtualInterfaceType>();
      if (virtualType.modport)
        attrs.set("virtual_interface_modport",
                  builder.getStringAttr(virtualType.modport->name));
    }
    addVirtualClockingEventDescriptor(attrs, clocking);
  }
  if (node.member.kind == slang::ast::SymbolKind::Field) {
    const auto &field = node.member.template as<slang::ast::FieldSymbol>();
    attrs.set("field_ordinal", builder.getI64IntegerAttr(field.fieldIndex));
    attrs.set("packed_offset", builder.getI64IntegerAttr(field.bitOffset));
  }
}

void SlangASTImporter::addCallAttributes(const slang::ast::CallExpression &node,
                                         NamedAttrList &attrs,
                                         OperationName operationName) {
  using Op = slangir::CallExpressionOp;
  if (node.isSystemCall() && node.getSubroutineName() == "$dumpvars" &&
      node.type->isError())
    attrs.set("semantic_type",
              TypeAttr::get(slangir::VoidType::get(builder.getContext())));
  SET_OP_ATTR(CalleeName, builder.getStringAttr(node.getSubroutineName()));
  SET_OP_ATTR(IsSystemCall, builder.getBoolAttr(node.isSystemCall()));
  if (const auto *system =
          std::get_if<slang::ast::CallExpression::SystemCallInfo>(
              &node.subroutine)) {
    const auto *bound = system->subroutine.get();
    if (userSystemTasks.contains(bound))
      SET_OP_ATTR(IsUserSystemTask, builder.getUnitAttr());
    auto [entry, inserted] = builtinMethodCache.try_emplace(bound, false);
    if (inserted) {
      // Slang represents builtin methods as system calls and places the
      // receiver in arguments(), not thisClass(). Compare the bound object
      // with the method registry, including special symbol-based methods
      // and implicit class randomize, rather than inferring from spelling.
      for (auto kind : slang::ast::SymbolKind_traits::values)
        if (compilation.getSystemMethod(kind, node.getSubroutineName()) ==
            bound) {
          entry->second = true;
          break;
        }
    }
    if (entry->second)
      SET_OP_ATTR(IsBuiltinMethod, builder.getUnitAttr());
  }
  SET_OP_ATTR(SubroutineKind,
              slangir::SubroutineKindAttr::get(
                  builder.getContext(), convertEnum(node.getSubroutineKind())));
  SET_OP_ATTR(ArgumentCount,
              builder.getI64IntegerAttr(node.arguments().size()));
  SET_OP_ATTR(HasThisClass, builder.getBoolAttr(node.thisClass() != nullptr));
  // Inside a class method, randomize() without a receiver binds to the
  // class's randomize method rather than std::randomize (IEEE 1800-2023
  // 18.6.1), and slang omits the implicit `this` from its arguments.
  if (const auto *system =
          std::get_if<slang::ast::CallExpression::SystemCallInfo>(
              &node.subroutine);
      system && node.arguments().empty() &&
      system->subroutine.get() ==
          compilation.getSystemMethod(slang::ast::SymbolKind::ClassType,
                                      "randomize"))
    attrs.set("talos.implicit_this_randomize", builder.getUnitAttr());
  addSDFCall(attrs, node);
  bool isSuperClass = false;
  slang::SourceRange callRange = getSourceRange(node);
  if (callRange.start().valid() && callRange.end().valid() &&
      callRange.start().buffer() == callRange.end().buffer()) {
    std::string_view source =
        sourceManager.getSourceText(callRange.start().buffer());
    size_t begin = callRange.start().offset();
    size_t end = callRange.end().offset();
    if (begin <= end && end < source.size()) {
      std::string_view spelling = source.substr(begin, end - begin + 1);
      while (!spelling.empty() &&
             std::isspace(static_cast<unsigned char>(spelling.front())))
        spelling.remove_prefix(1);
      isSuperClass = spelling.size() >= 6 && spelling.substr(0, 6) == "super.";
    }
  }
  SET_OP_ATTR(IsSuperClass, builder.getBoolAttr(isSuperClass));
  SET_OP_ATTR(HasOutputArguments, builder.getBoolAttr(node.hasOutputArgs()));
  SET_OP_ATTR(HasIteratorExpression, builder.getBoolAttr(false));
  SET_OP_ATTR(HasInlineConstraints, builder.getBoolAttr(false));
  SET_OP_ATTR(ConstraintRestrictions, builder.getArrayAttr({}));
  bool isArrayQuery =
      node.isSystemCall() && isArrayQueryFunction(node.getSubroutineName());
  if (isArrayQuery && !node.arguments().empty() && node.arguments().front())
    if (ArrayAttr dimensions =
            getArrayQueryDimensions(*node.arguments().front()->type))
      attrs.set(arrayQueryDimensionsAttrName, dimensions);
  if (const slang::ast::ClockingBlockSymbol *clocking = getGlobalClocking(node))
    addStaticClockingEvent(attrs, *clocking);
  SmallVector<int64_t> defaultedArguments;
  defaultedArguments.reserve(node.arguments().size());
  const slang::ast::SubroutineSymbol *calledSubroutine = nullptr;
  if (const auto *subroutine =
          std::get_if<const slang::ast::SubroutineSymbol *>(&node.subroutine))
    calledSubroutine = *subroutine;
  if (node.thisClass()) {
    const slang::ast::Type &receiverType = *node.thisClass()->type;
    if (receiverType.isVirtualInterface()) {
      if (calledSubroutine)
        if (std::string member = getInterfaceMemberPath(*calledSubroutine);
            member != node.getSubroutineName())
          attrs.set("virtual_interface_callee_member",
                    builder.getStringAttr(member));
      const auto &virtualType =
          receiverType.as<slang::ast::VirtualInterfaceType>();
      if (virtualType.modport) {
        attrs.set("virtual_interface_call_modport",
                  builder.getStringAttr(virtualType.modport->name));
        for (const auto &prototype :
             virtualType.modport
                 ->membersOfType<slang::ast::MethodPrototypeSymbol>()) {
          if (prototype.name != node.getSubroutineName())
            continue;
          if (prototype.flags.has(slang::ast::MethodFlags::ModportImport))
            attrs.set("virtual_interface_call_import", builder.getUnitAttr());
          if (prototype.flags.has(slang::ast::MethodFlags::ModportExport))
            attrs.set("virtual_interface_call_export", builder.getUnitAttr());
        }
      }
    }
  }
  auto formalArguments =
      calledSubroutine
          ? calledSubroutine->getArguments()
          : std::span<const slang::ast::FormalArgumentSymbol *const>();
  for (auto [index, argument] : llvm::enumerate(node.arguments())) {
    bool isDefaulted =
        (index < formalArguments.size() &&
         formalArguments[index]->getDefaultValue() == argument) ||
        modportDefaultArguments.contains(argument);
    defaultedArguments.push_back(isDefaulted);
  }
  // Normalized actuals are in formal order. Only named calls can need
  // a permutation to visit diagnostics in lexical order (13.5).
  if (calledSubroutine && node.arguments().size() > 1) {
    SmallVector<int64_t> order;
    for (size_t i = 0; i < node.arguments().size(); ++i)
      order.push_back(i);
    auto earlier = [&](int64_t a, int64_t b) {
      if (defaultedArguments[a] || defaultedArguments[b])
        return defaultedArguments[a] < defaultedArguments[b];
      return sourceManager
          .isBeforeInCompilationUnit(node.arguments()[a]->sourceRange.start(),
                                     node.arguments()[b]->sourceRange.start())
          .value_or(false);
    };
    if (!llvm::is_sorted(order, earlier)) {
      llvm::stable_sort(order, earlier);
      attrs.set("argument_source_order", builder.getDenseI64ArrayAttr(order));
    }
  }
  SET_OP_ATTR(DefaultedArguments,
              builder.getDenseI64ArrayAttr(defaultedArguments));
  if (node.isSystemCall() && node.getSubroutineName() == "$typename" &&
      node.arguments().size() == 1) {
    slang::ast::TypePrinter printer;
    printer.append(*node.arguments().front()->type);
    SET_OP_ATTR(TypenameSpelling, builder.getStringAttr(printer.toString()));
  }
  bool enumMethod =
      node.isSystemCall() &&
      llvm::StringSwitch<bool>(node.getSubroutineName())
          .Cases({"first", "last", "next", "prev", "num", "name"}, true)
          .Default(false);
  if (enumMethod && !node.arguments().empty()) {
    const slang::ast::Type &receiverType =
        node.arguments().front()->type->getCanonicalType();
    if (receiverType.isEnum()) {
      SmallVector<Attribute> values;
      SmallVector<Attribute> names;
      for (const slang::ast::EnumValueSymbol &value :
           receiverType.as<slang::ast::EnumType>()
               .membersOfType<slang::ast::EnumValueSymbol>()) {
        values.push_back(builder.getStringAttr(
            formatDataConstant(value.getValue(), twoState)));
        names.push_back(builder.getStringAttr(value.name));
      }
      SET_OP_ATTR(EnumMethodValues, builder.getArrayAttr(values));
      SET_OP_ATTR(EnumMethodNames, builder.getArrayAttr(names));
    }
  }
  if (node.isSystemCall() && node.getSubroutineName() == "$cast" &&
      node.arguments().size() == 2) {
    const slang::ast::Type &destinationType =
        node.arguments().front()->type->getCanonicalType();
    const slang::ast::Type &sourceType =
        node.arguments()[1]->type->getCanonicalType();
    slangir::DynamicCastKind kind;
    if (!destinationType.isClass()) {
      if (destinationType.isEnum() && sourceType.isIntegral())
        kind = slangir::DynamicCastKind::EnumMembership;
      else if ((destinationType.isSingular() && sourceType.isSingular()
                    ? destinationType.isCastCompatible(sourceType)
                    : destinationType.isAssignmentCompatible(sourceType)))
        kind = slangir::DynamicCastKind::AlwaysSuccess;
      else
        kind = slangir::DynamicCastKind::AlwaysFail;
    } else if (destinationType.isAssignmentCompatible(sourceType)) {
      kind = slangir::DynamicCastKind::AlwaysSuccess;
    } else if (!sourceType.isClass()) {
      kind = slangir::DynamicCastKind::AlwaysFail;
    } else {
      // IEEE 1800-2023 8.16, 8.26.5: a downcast, or a cast to or from an
      // interface class, succeeds when the referenced object's class is
      // valid for the destination. Otherwise no object can satisfy both
      // types: classes unrelated by inheritance share no objects, and a
      // final class has no subclass that could add an interface.
      const auto &source = sourceType.as<slang::ast::ClassType>();
      const auto &destination = destinationType.as<slang::ast::ClassType>();
      bool interfaceCast = (source.isInterface || destination.isInterface) &&
                           !source.isFinal && !destination.isFinal;
      kind = sourceType.isAssignmentCompatible(destinationType) || interfaceCast
                 ? slangir::DynamicCastKind::ClassRuntime
                 : slangir::DynamicCastKind::AlwaysFail;
    }
    SET_OP_ATTR(DynamicCastKind,
                slangir::DynamicCastKindAttr::get(builder.getContext(), kind));
    if (kind == slangir::DynamicCastKind::EnumMembership) {
      SmallVector<Attribute> values;
      for (const slang::ast::EnumValueSymbol &value :
           destinationType.as<slang::ast::EnumType>()
               .membersOfType<slang::ast::EnumValueSymbol>())
        values.push_back(builder.getStringAttr(
            formatDataConstant(value.getValue(), twoState)));
      SET_OP_ATTR(DynamicCastEnumValues, builder.getArrayAttr(values));
    }
  }
  // IEEE 1800-2017 13.4.1: `void'(some_function())` uses a call as a
  // statement and discards its return value, so the call keeps its
  // function semantics. slang drops the void conversion, leaving the
  // syntax as the only record of the spelling, and 6.24.2 makes the
  // difference observable: only the task form of $cast reports a failed
  // cast as a run-time error.
  if (node.syntax && node.syntax->parent &&
      node.syntax->parent->kind ==
          slang::syntax::SyntaxKind::VoidCastedCallStatement)
    SET_OP_ATTR(IsVoidCasted, builder.getUnitAttr());
  if (node.isSystemCall() && node.getSubroutineName() == "$list")
    attrs.set("list_source", listSource(node));
  if (node.isSystemCall() && node.getSubroutineName() == "$showscopes")
    attrs.set("list_source", showScopesSource());
  if (node.isSystemCall() &&
      (node.getSubroutineName() == "$readmemb" ||
       node.getSubroutineName() == "$readmemh" ||
       node.getSubroutineName() == "$sreadmemb" ||
       node.getSubroutineName() == "$sreadmemh") &&
      node.arguments().size() >= 2) {
    auto enumValues = [&](const slang::ast::Type &type) {
      SmallVector<Attribute> values;
      for (const slang::ast::EnumValueSymbol &value :
           type.getCanonicalType()
               .as<slang::ast::EnumType>()
               .membersOfType<slang::ast::EnumValueSymbol>())
        values.push_back(builder.getStringAttr(
            formatDataConstant(value.getValue(), twoState)));
      return builder.getArrayAttr(values);
    };
    // IEEE 1800-2023 D.14: $sreadmem* name the memory first.
    const slang::ast::Type *memory =
        &node.arguments()[node.getSubroutineName().starts_with("$s") ? 0 : 1]
             ->type->getCanonicalType();
    while (memory->isUnpackedArray()) {
      if (memory->isAssociativeArray()) {
        const slang::ast::Type *index = memory->getAssociativeIndexType();
        if (index && index->getCanonicalType().isEnum())
          SET_OP_ATTR(ReadmemEnumKeyValues,
                      enumValues(index->getCanonicalType()));
      }
      memory = memory->getArrayElementType();
    }
    if (memory->getCanonicalType().isEnum())
      SET_OP_ATTR(ReadmemEnumElementValues,
                  enumValues(memory->getCanonicalType()));
  }
  if (const auto *subroutine =
          std::get_if<const slang::ast::SubroutineSymbol *>(&node.subroutine);
      subroutine && *subroutine)
    setReferencedSymbol<Op>(attrs, **subroutine);
  if (const auto *system =
          std::get_if<slang::ast::CallExpression::SystemCallInfo>(
              &node.subroutine)) {
    const slang::ast::Symbol &scope = system->scope->asSymbol();
    setSymbolReference(attrs, scope,
                       Op::getSystemScopeSymbolAttrName(operationName),
                       Op::getSystemScopePathAttrName(operationName),
                       Op::getSystemScopeDisplayPathAttrName(operationName));
    StringRef systemName = node.getSubroutineName();
    if (systemName == "$printtimescale" || systemName == "$timeunit" ||
        systemName == "$timeprecision") {
      if (std::optional<slang::TimeScale> scale =
              system->scope->getTimeScale()) {
        attrs.set("system_scope_time_unit_fs",
                  builder.getI64IntegerAttr(getFemtoseconds(scale->base)));
        attrs.set("system_scope_time_precision_fs",
                  builder.getI64IntegerAttr(getFemtoseconds(scale->precision)));
      }
      // IEEE 1800-2023 20.4.1, 20.4.2: an explicit $unit names the
      // compilation unit, which elaborates to no instance scope.
      if (!node.arguments().empty())
        if (const auto *target =
                node.arguments()[0]
                    ->template as_if<slang::ast::ArbitrarySymbolExpression>();
            target && target->symbol &&
            target->symbol->kind == slang::ast::SymbolKind::CompilationUnit) {
          slang::TimeScale scale =
              target->symbol->template as<slang::ast::CompilationUnitSymbol>()
                  .timeScale.value_or(slang::TimeScale{});
          attrs.set("target_time_unit_fs",
                    builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
          attrs.set(
              "target_time_precision_fs",
              builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
        }
      const slang::ast::Scope *timeScope = system->scope;
      while (timeScope) {
        const slang::ast::Symbol &timeScopeSymbol = timeScope->asSymbol();
        if (timeScopeSymbol.kind == slang::ast::SymbolKind::InstanceBody ||
            timeScopeSymbol.kind == slang::ast::SymbolKind::Package ||
            timeScopeSymbol.kind == slang::ast::SymbolKind::CompilationUnit) {
          std::string path = getSymbolPath(timeScopeSymbol);
          if (timeScopeSymbol.kind != slang::ast::SymbolKind::InstanceBody)
            path += "::";
          attrs.set("system_time_scope_path", builder.getStringAttr(path));
          break;
        }
        timeScope = timeScopeSymbol.getParentScope();
      }
    }
    std::string libraryCell;
    if (const auto *library = scope.getSourceLibrary()) {
      libraryCell += library->name;
      libraryCell.push_back('.');
    }
    if (const auto *definition = scope.getDeclaringDefinition())
      libraryCell += definition->name;
    else
      libraryCell += "$unit";
    attrs.set(Op::getSystemLibraryCellAttrName(operationName),
              builder.getStringAttr(libraryCell));
    if (const auto *iterator =
            std::get_if<slang::ast::CallExpression::IteratorCallInfo>(
                &system->extraInfo)) {
      SET_OP_ATTR(HasIteratorExpression,
                  builder.getBoolAttr(iterator->iterExpr != nullptr));
      if (iterator->iterVar)
        setSymbolReference(attrs, *iterator->iterVar,
                           Op::getIteratorVariableSymbolAttrName(operationName),
                           Op::getIteratorVariablePathAttrName(operationName));
    } else if (const auto *randomize =
                   std::get_if<slang::ast::CallExpression::RandomizeCallInfo>(
                       &system->extraInfo)) {
      SET_OP_ATTR(HasInlineConstraints,
                  builder.getBoolAttr(randomize->inlineConstraints != nullptr));
      SmallVector<Attribute> restrictions;
      for (StringRef restriction : randomize->constraintRestrictions)
        restrictions.push_back(builder.getStringAttr(restriction));
      SET_OP_ATTR(ConstraintRestrictions, builder.getArrayAttr(restrictions));
    }
  }
}

void SlangASTImporter::addInstanceAttributes(
    const slang::ast::InstanceSymbol &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::InstanceSymbolOp;
  setReferencedSymbol<Op>(attrs, node.getDefinition());
  SET_OP_ATTR(IsUninstantiated,
              builder.getBoolAttr(node.body.flags.has(
                  slang::ast::InstanceFlags::Uninstantiated)));
  // Slang materializes parameterized virtual-interface types as synthetic
  // InstanceSymbols so their member types can be resolved. Unlike an
  // elaborated design instance, such a symbol is parented for lookup but
  // is deliberately not inserted into its parent's member list.
  bool isScopeMember = false;
  if (const slang::ast::Scope *parent = node.getParentScope())
    for (const slang::ast::Symbol &member : parent->members())
      isScopeMember |= &member == &node;
  if (!isScopeMember)
    SET_OP_ATTR(IsVirtualInterfaceTypeInstance, builder.getBoolAttr(true));

  const auto flags = node.body.flags;
  bool fromBind = flags.has(slang::ast::InstanceFlags::FromBind);
  // Slang carries ParentFromBind on the directly inserted instance too,
  // and propagates TargetedByBind through that inserted subtree. Normalize
  // those implementation flags into the three disjoint provenance facts
  // that the semantic tree and user-facing report promise.
  bool belowBind =
      !fromBind && flags.has(slang::ast::InstanceFlags::ParentFromBind);
  bool bindTarget =
      flags.has(slang::ast::InstanceFlags::TargetedByBind) &&
      llvm::any_of(node.body.members(), [](const slang::ast::Symbol &member) {
        return containsDirectBoundInstance(member);
      });
  if (fromBind)
    attrs.set("is_from_bind", builder.getBoolAttr(true));
  if (belowBind)
    attrs.set("is_below_bind", builder.getBoolAttr(true));
  if (bindTarget)
    attrs.set("is_bind_target", builder.getBoolAttr(true));

  // Slang has already applied every configuration and bind rule by this
  // point. Freeze the effective result rather than rebuilding the source
  // rule tree downstream; configuration declarations are intentionally
  // not part of Slang's semantic AST visitation surface.
  if (node.resolvedConfig || fromBind || belowBind || bindTarget)
    attrs.set("selected_cell",
              builder.getStringAttr(getQualifiedLibraryCell(
                  node.getDefinition(), node.getDefinition().name)));
  if (const slang::ast::ResolvedConfig *config = node.resolvedConfig) {
    attrs.set("configuration", builder.getStringAttr(getQualifiedLibraryCell(
                                   config->useConfig, config->useConfig.name)));
    attrs.set("configuration_root",
              builder.getStringAttr(getSymbolPath(config->rootInstance)));
    SmallVector<Attribute> liblist;
    liblist.reserve(config->liblist.size());
    for (const slang::SourceLibrary *library : config->liblist)
      liblist.push_back(builder.getStringAttr(library->name));
    attrs.set("configuration_liblist", builder.getArrayAttr(liblist));
    if (const slang::ast::ConfigRule *rule = config->configRule) {
      attrs.set("configuration_rule_kind",
                builder.getStringAttr(getConfigurationRuleKind(*rule)));
      if (std::optional<TypeAttr> range =
              sourceRangeAttr(rule->syntax->sourceRange()))
        attrs.set("configuration_rule_source_range", *range);
    }
  }
}

void SlangASTImporter::addNetAttributes(const slang::ast::NetSymbol &node,
                                        NamedAttrList &attrs,
                                        OperationName operationName) {
  using Op = slangir::NetSymbolOp;
  // IEEE 1800-2023 3.12.1 and 26.2. A net declaration assignment is
  // a continuous process and is prohibited at compilation-unit scope.
  if (const auto *scope = node.getParentScope();
      scope &&
      scope->asSymbol().kind == slang::ast::SymbolKind::CompilationUnit) {
    if (const auto *initializer = node.getInitializer();
        initializer && !initializer->bad()) {
      emitError(sourceLocation(getSourceRange(*initializer).start()))
          << "net declarations in compilation-unit scope cannot have "
             "assignments";
      sawInvalidNode = true;
    }
  }
  SET_OP_ATTR(NetKind,
              slangir::NetKindAttr::get(builder.getContext(),
                                        convertEnum(node.netType.netKind)));
  SET_OP_ATTR(IsImplicit, builder.getBoolAttr(node.isImplicit));
  if (node.getDeclaredType()->getFlags().has(
          slang::ast::DeclaredTypeFlags::ImplicitInputNet))
    attrs.set("inferred_input_net", builder.getUnitAttr());
  if (node.expansionHint != slang::ast::NetSymbol::None)
    SET_OP_ATTR(ExpansionHint,
                slangir::NetExpansionHintAttr::get(
                    builder.getContext(), convertEnum(node.expansionHint)));
  if (node.netType.netKind == slang::ast::NetType::UserDefined)
    setSymbolReference(attrs, node.netType,
                       Op::getNettypeSymbolAttrName(operationName),
                       Op::getNettypePathAttrName(operationName));
  if (const auto *resolutionFunction =
          getEffectiveResolutionFunction(node.netType))
    setSymbolReference(attrs, *resolutionFunction,
                       Op::getResolutionFunctionSymbolAttrName(operationName),
                       Op::getResolutionFunctionPathAttrName(operationName));
  auto [strength0, strength1] = node.getDriveStrength();
  if (std::optional<slang::ast::ChargeStrength> charge =
          node.getChargeStrength()) {
    SET_OP_ATTR(ChargeStrength,
                slangir::ChargeStrengthAttr::get(builder.getContext(),
                                                 convertEnum(*charge)));
  } else {
    if (strength0)
      SET_OP_ATTR(DriveStrength0,
                  slangir::DriveStrengthAttr::get(builder.getContext(),
                                                  convertEnum(*strength0)));
    if (strength1)
      SET_OP_ATTR(DriveStrength1,
                  slangir::DriveStrengthAttr::get(builder.getContext(),
                                                  convertEnum(*strength1)));
  }
  if (const slang::ast::TimingControl *delay = node.getDelay();
      delay && !addPropagationDelay(attrs, delay, node)) {
    slang::SourceRange range = getSourceRange(*delay);
    if (range.start().valid() && range.end().valid() &&
        range.start().buffer() == range.end().buffer()) {
      std::string_view buffer =
          sourceManager.getSourceText(range.start().buffer());
      size_t begin = range.start().offset();
      size_t end = range.end().offset();
      if (begin <= end && end < buffer.size())
        SET_OP_ATTR(UnsupportedDelay, builder.getStringAttr(buffer.substr(
                                          begin, end - begin + 1)));
    }
  }
}

void SlangASTImporter::addDisableAttributes(
    const slang::ast::DisableStatement &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::DisableStatementOp;
  const slang::ast::Symbol *targetSymbol = node.target.getSymbolReference();
  if (targetSymbol)
    setSymbolReference(attrs, *targetSymbol,
                       Op::getTargetSymbolAttrName(operationName),
                       Op::getTargetPathAttrName(operationName));
  const auto &targetExpression =
      node.target.template as<slang::ast::ArbitrarySymbolExpression>();
  SET_OP_ATTR(IsHierarchical,
              builder.getBoolAttr(targetExpression.hierRef.target != nullptr));
  // Slang resolves `module_instance.interface_port.extern_task` to the
  // interface stub symbol. For a fork/join extern, however, IEEE 25.7.4
  // defines that spelling as the one provider activation owned by the
  // module instance. Preserve the resolved symbol dependency but freeze
  // the provider task's elaborated path for control-target assignment.
  const auto *targetSubroutine =
      targetSymbol && targetSymbol->kind == slang::ast::SymbolKind::Subroutine
          ? &targetSymbol->as<slang::ast::SubroutineSymbol>()
          : nullptr;
  const auto *targetPrototype =
      targetSubroutine && targetSubroutine->flags.has(
                              slang::ast::MethodFlags::InterfaceExtern)
          ? targetSubroutine->getPrototype()
          : nullptr;
  const slang::ast::InterfacePortSymbol *interfacePort = nullptr;
  if (targetPrototype &&
      targetPrototype->flags.has(slang::ast::MethodFlags::ForkJoin))
    for (const auto &element : targetExpression.hierRef.path) {
      if (element.symbol->kind != slang::ast::SymbolKind::InterfacePort)
        continue;
      interfacePort =
          &element.symbol->template as<slang::ast::InterfacePortSymbol>();
    }
  if (interfacePort) {
    if (const slang::ast::Scope *scope = interfacePort->getParentScope()) {
      std::string providerPath = getSymbolPath(scope->asSymbol());
      if (!providerPath.empty())
        providerPath += '.';
      providerPath += targetSymbol->name;
      attrs.set(Op::getTargetPathAttrName(operationName),
                builder.getStringAttr(providerPath));
    }
  }
}

void SlangASTImporter::addCheckerInstanceAttributes(
    const slang::ast::CheckerInstanceSymbol &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::CheckerInstanceSymbolOp;
  setSymbolReference(attrs, node.body.checker,
                     Op::getReferencedCheckerSymbolAttrName(operationName),
                     Op::getReferencedCheckerPathAttrName(operationName));

  const auto flags = node.body.flags;
  bool fromBind = flags.has(slang::ast::InstanceFlags::FromBind);
  bool belowBind =
      !fromBind && flags.has(slang::ast::InstanceFlags::ParentFromBind);
  bool bindTarget =
      flags.has(slang::ast::InstanceFlags::TargetedByBind) &&
      llvm::any_of(node.body.members(), [](const slang::ast::Symbol &member) {
        return containsDirectBoundInstance(member);
      });
  if (fromBind)
    attrs.set("is_from_bind", builder.getBoolAttr(true));
  if (belowBind)
    attrs.set("is_below_bind", builder.getBoolAttr(true));
  if (bindTarget)
    attrs.set("is_bind_target", builder.getBoolAttr(true));
  if (fromBind || belowBind || bindTarget)
    attrs.set("selected_cell", builder.getStringAttr(getQualifiedLibraryCell(
                                   node.body.checker, node.body.checker.name)));

  SmallVector<Attribute> formalSymbols;
  SmallVector<Attribute> formalPaths;
  SmallVector<int64_t> actualKinds;
  SmallVector<int64_t> hasActual;
  SmallVector<int64_t> hasOutputInitial;
  SmallVector<int64_t> attributeCounts;
  SmallVector<const slang::ast::Symbol *> formals;
  auto connections = node.getPortConnections();
  formalSymbols.reserve(connections.size());
  formalPaths.reserve(connections.size());
  actualKinds.reserve(connections.size());
  hasActual.reserve(connections.size());
  hasOutputInitial.reserve(connections.size());
  attributeCounts.reserve(connections.size());
  formals.reserve(connections.size());
  for (const slang::ast::CheckerInstanceSymbol::Connection &connection :
       connections) {
    formalSymbols.push_back(getSemanticSymbolReference(connection.formal));
    formalPaths.push_back(
        builder.getStringAttr(getSymbolPath(connection.formal)));
    formals.push_back(&connection.formal);
    int64_t actualKind = 2;
    if (std::holds_alternative<const slang::ast::Expression *>(
            connection.actual))
      actualKind = 0;
    else if (std::holds_alternative<const slang::ast::AssertionExpr *>(
                 connection.actual))
      actualKind = 1;
    actualKinds.push_back(actualKind);
    hasActual.push_back(
        std::visit([](const auto *actual) { return actual != nullptr; },
                   connection.actual));
    hasOutputInitial.push_back(connection.getOutputInitialExpr() != nullptr);
    attributeCounts.push_back(connection.attributes.size());
  }
  SET_OP_ATTR(ConnectionCount, builder.getI64IntegerAttr(connections.size()));
  SET_OP_ATTR(ConnectionFormalSymbols, builder.getArrayAttr(formalSymbols));
  SET_OP_ATTR(ConnectionFormalPaths, builder.getArrayAttr(formalPaths));
  SET_OP_ATTR(ConnectionActualKinds, builder.getDenseI64ArrayAttr(actualKinds));
  SET_OP_ATTR(ConnectionHasActual, builder.getDenseI64ArrayAttr(hasActual));
  SET_OP_ATTR(ConnectionHasOutputInitial,
              builder.getDenseI64ArrayAttr(hasOutputInitial));
  SET_OP_ATTR(ConnectionAttributeCounts,
              builder.getDenseI64ArrayAttr(attributeCounts));
  SET_OP_ATTR(IsProcedural, builder.getBoolAttr(node.body.isProcedural));
  currentPendingReferenceArrays.push_back(
      {std::move(formals),
       Op::getConnectionFormalSymbolsAttrName(operationName)});
}

void SlangASTImporter::addClassTypeAttributes(const slang::ast::ClassType &node,
                                              NamedAttrList &attrs,
                                              OperationName operationName) {
  using Op = slangir::ClassTypeOp;
  addClassSpecializationName(attrs, node);
  SET_OP_ATTR(IsAbstract, builder.getBoolAttr(node.isAbstract));
  SET_OP_ATTR(IsInterface, builder.getBoolAttr(node.isInterface));
  SET_OP_ATTR(IsFinal, builder.getBoolAttr(node.isFinal));
  SET_OP_ATTR(IsUninstantiated, builder.getBoolAttr(node.isUninstantiated));
  if (const slang::ast::Type *base = node.getBaseClass())
    SET_OP_ATTR(BaseClass, TypeAttr::get(typeConverter.convert(*base)));

  SmallVector<Attribute> interfaces;
  for (const slang::ast::Type *interface : node.getImplementedInterfaces())
    interfaces.push_back(TypeAttr::get(typeConverter.convert(*interface)));
  SET_OP_ATTR(ImplementedInterfaces, builder.getArrayAttr(interfaces));

  SmallVector<Attribute> declaredInterfaces;
  for (const slang::ast::Type *interface : node.getDeclaredInterfaces())
    declaredInterfaces.push_back(
        TypeAttr::get(typeConverter.convert(*interface)));
  SET_OP_ATTR(DeclaredInterfaces, builder.getArrayAttr(declaredInterfaces));

  if (node.genericClass)
    setSymbolReference(attrs, *node.genericClass,
                       Op::getGenericClassSymbolAttrName(operationName),
                       Op::getGenericClassPathAttrName(operationName));
  SmallVector<Attribute> parameterSymbols;
  SmallVector<Attribute> parameterPaths;
  for (const slang::ast::Symbol *parameter : node.genericParameters) {
    parameterSymbols.push_back(getSemanticSymbolReference(*parameter));
    parameterPaths.push_back(builder.getStringAttr(getSymbolPath(*parameter)));
  }
  SET_OP_ATTR(GenericParameterSymbols, builder.getArrayAttr(parameterSymbols));
  SET_OP_ATTR(GenericParameterPaths, builder.getArrayAttr(parameterPaths));

  if (node.thisVar)
    setSymbolReference(attrs, *node.thisVar,
                       Op::getThisVariableSymbolAttrName(operationName),
                       Op::getThisVariablePathAttrName(operationName));
  if (const auto *constructor = node.getConstructor())
    setSymbolReference(attrs, *constructor,
                       Op::getConstructorSymbolAttrName(operationName),
                       Op::getConstructorPathAttrName(operationName));
  SET_OP_ATTR(HasBaseConstructorCall,
              builder.getBoolAttr(node.getBaseConstructorCall() != nullptr));
  SET_OP_ATTR(BitstreamWidth,
              builder.getI64IntegerAttr(node.getBitstreamWidth()));
  SET_OP_ATTR(HasCycles, builder.getBoolAttr(node.hasCycles()));
}

void SlangASTImporter::addCovergroupTypeAttributes(
    const slang::ast::CovergroupType &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::CovergroupTypeOp;
  if (const slang::ast::Type *base = node.getBaseGroup())
    SET_OP_ATTR(BaseGroup, TypeAttr::get(typeConverter.convert(*base)));
  SET_OP_ATTR(ConstructorArgumentCount,
              builder.getI64IntegerAttr(node.getArguments().size()));
  SmallVector<const slang::ast::Symbol *> constructorFormals;
  for (const slang::ast::FormalArgumentSymbol *formal : node.getArguments())
    constructorFormals.push_back(formal);
  SET_OP_ATTR(ConstructorFormals, builder.getArrayAttr({}));
  currentPendingReferenceArrays.push_back(
      {std::move(constructorFormals),
       Op::getConstructorFormalsAttrName(operationName)});

  SmallVector<const slang::ast::Symbol *> sampleFormals;
  for (const slang::ast::Symbol &member : node.members()) {
    const slang::ast::Symbol *candidate = &member;
    if (const auto *transparent =
            member.as_if<slang::ast::TransparentMemberSymbol>())
      candidate = &transparent->wrapped;
    if (const auto *formal =
            candidate->as_if<slang::ast::FormalArgumentSymbol>();
        formal &&
        formal->flags.has(slang::ast::VariableFlags::CoverageSampleFormal))
      sampleFormals.push_back(formal);
  }
  SET_OP_ATTR(SampleFormalCount,
              builder.getI64IntegerAttr(sampleFormals.size()));
  SET_OP_ATTR(SampleFormals, builder.getArrayAttr({}));
  currentPendingReferenceArrays.push_back(
      {std::move(sampleFormals), Op::getSampleFormalsAttrName(operationName)});

  slangir::CoverageEventKind eventKind = slangir::CoverageEventKind::None;
  if (const auto *syntax =
          node.getSyntax()
              ? node.getSyntax()
                    ->template as_if<
                        slang::syntax::CovergroupDeclarationSyntax>()
              : nullptr) {
    if (syntax->extends)
      eventKind = slangir::CoverageEventKind::Inherited;
    else if (syntax->event && syntax->event->kind ==
                                  slang::syntax::SyntaxKind::WithFunctionSample)
      eventKind = slangir::CoverageEventKind::CustomSample;
    else if (syntax->event && syntax->event->kind ==
                                  slang::syntax::SyntaxKind::BlockCoverageEvent)
      eventKind = slangir::CoverageEventKind::Block;
    else if (syntax->event)
      eventKind = slangir::CoverageEventKind::Clocking;
  }
  SET_OP_ATTR(CoverageEventKind, slangir::CoverageEventKindAttr::get(
                                     builder.getContext(), eventKind));
  SET_OP_ATTR(HasCoverageEvent,
              builder.getBoolAttr(node.getCoverageEvent() != nullptr));
}

void SlangASTImporter::addCoverageBinAttributes(
    const slang::ast::CoverageBinSymbol &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::CoverageBinSymbolOp;
  SET_OP_ATTR(BinsKind, slangir::CoverageBinKindAttr::get(
                            builder.getContext(), convertEnum(node.binsKind)));
  SET_OP_ATTR(IsArray, builder.getBoolAttr(node.isArray));
  SET_OP_ATTR(IsWildcard, builder.getBoolAttr(node.isWildcard));
  SET_OP_ATTR(IsDefault, builder.getBoolAttr(node.isDefault));
  SET_OP_ATTR(IsDefaultSequence, builder.getBoolAttr(node.isDefaultSequence));
  SET_OP_ATTR(HasIff, builder.getBoolAttr(node.getIffExpr() != nullptr));
  SET_OP_ATTR(HasNumberOfBins,
              builder.getBoolAttr(node.getNumberOfBinsExpr() != nullptr));
  SET_OP_ATTR(HasSetCoverage,
              builder.getBoolAttr(node.getSetCoverageExpr() != nullptr));
  SET_OP_ATTR(HasWith, builder.getBoolAttr(node.getWithExpr() != nullptr));
  SET_OP_ATTR(ValueCount, builder.getI64IntegerAttr(node.getValues().size()));
  SET_OP_ATTR(TransitionSetCount,
              builder.getI64IntegerAttr(node.getTransList().size()));

  // CoverageBinSymbol::visitExprs visits a flat stream of optional
  // expressions, state values, and transition atoms.  Record every
  // direct child's source role, plus the transition grouping that the
  // flat AST region cannot otherwise express.  Consumers must validate
  // this inventory rather than depending on Slang's visitation order.
  SmallVector<int64_t> childRoles;
  auto addRole = [&](slangir::CoverageBinChildRole role) {
    childRoles.push_back(static_cast<int64_t>(role));
  };
  if (node.getIffExpr())
    addRole(slangir::CoverageBinChildRole::Iff);
  if (node.getNumberOfBinsExpr())
    addRole(slangir::CoverageBinChildRole::NumberOfBins);
  if (node.getSetCoverageExpr())
    addRole(slangir::CoverageBinChildRole::SetCoverage);
  if (node.getWithExpr())
    addRole(slangir::CoverageBinChildRole::With);
  if (node.getCrossSelectExpr())
    addRole(slangir::CoverageBinChildRole::CrossSelect);
  for ([[maybe_unused]] const slang::ast::Expression *value : node.getValues())
    addRole(slangir::CoverageBinChildRole::Value);
  // IEEE 1800-2023 19.5.4, 19.5.7: x and z bits of a bin value are a
  // wildcard pattern, or make a non-wildcard bin drop the value.
  auto markPattern = [&](const slang::ast::Expression *value) {
    if (!twoState)
      return;
    twoStatePatternOperands.insert(value);
    if (const auto *range = value->as_if<slang::ast::ValueRangeExpression>())
      twoStatePatternOperands.insert({&range->left(), &range->right()});
  };
  for (const slang::ast::Expression *value : node.getValues())
    markPattern(value);
  for (const auto &set : node.getTransList())
    for (const auto &range : set)
      for (const slang::ast::Expression *item : range.items)
        markPattern(item);

  SmallVector<int64_t> transitionSetRangeCounts;
  SmallVector<int64_t> transitionRangeItemCounts;
  SmallVector<int64_t> transitionRangeRepeatKinds;
  SmallVector<int64_t> transitionRangeHasRepeatFrom;
  SmallVector<int64_t> transitionRangeHasRepeatTo;
  // IEEE 1800-2023 19.5.2: a transition of length 0, one value range that
  // is not repeated or is repeated once, is illegal. A range of consecutive
  // repetitions includes the transition for its lower bound; one of goto or
  // nonconsecutive repetitions is a single unbounded sequence. A count that
  // depends on a covergroup argument is checked when the bin is built.
  slang::ast::EvalContext transitionEvalContext(node);
  auto evaluatesToOne = [&](const slang::ast::Expression *expression) {
    slang::ConstantValue value = expression->eval(transitionEvalContext);
    return value.isInteger() && !value.integer().hasUnknown() &&
           value.integer().as<int64_t>() == 1;
  };
  for (const auto &set : node.getTransList()) {
    using RepeatKind = slang::ast::CoverageBinSymbol::TransRangeList;
    if (set.size() != 1)
      continue;
    const auto &range = set.front();
    if (range.repeatKind == RepeatKind::None ||
        (range.repeatFrom && evaluatesToOne(range.repeatFrom) &&
         (range.repeatKind == RepeatKind::Consecutive || !range.repeatTo ||
          evaluatesToOne(range.repeatTo)))) {
      emitError(sourceLocation(node.location))
          << "transition bin '" << node.name
          << "' has a transition of length 0";
      sawInvalidNode = true;
    }
  }
  for (const auto &set : node.getTransList()) {
    transitionSetRangeCounts.push_back(set.size());
    for (const auto &range : set) {
      transitionRangeItemCounts.push_back(range.items.size());
      transitionRangeRepeatKinds.push_back(
          static_cast<int64_t>(convertEnum(range.repeatKind)));
      transitionRangeHasRepeatFrom.push_back(range.repeatFrom != nullptr);
      transitionRangeHasRepeatTo.push_back(range.repeatTo != nullptr);
      for ([[maybe_unused]] const slang::ast::Expression *item : range.items)
        addRole(slangir::CoverageBinChildRole::TransitionItem);
      if (range.repeatFrom)
        addRole(slangir::CoverageBinChildRole::TransitionRepeatFrom);
      if (range.repeatTo)
        addRole(slangir::CoverageBinChildRole::TransitionRepeatTo);
    }
  }
  SET_OP_ATTR(ChildRoles, builder.getDenseI64ArrayAttr(childRoles));
  SET_OP_ATTR(TransitionSetRangeCounts,
              builder.getDenseI64ArrayAttr(transitionSetRangeCounts));
  SET_OP_ATTR(TransitionRangeItemCounts,
              builder.getDenseI64ArrayAttr(transitionRangeItemCounts));
  SET_OP_ATTR(TransitionRangeRepeatKinds,
              builder.getDenseI64ArrayAttr(transitionRangeRepeatKinds));
  SET_OP_ATTR(TransitionRangeHasRepeatFrom,
              builder.getDenseI64ArrayAttr(transitionRangeHasRepeatFrom));
  SET_OP_ATTR(TransitionRangeHasRepeatTo,
              builder.getDenseI64ArrayAttr(transitionRangeHasRepeatTo));
}

void SlangASTImporter::addAssertionInstanceAttributes(
    const slang::ast::AssertionInstanceExpression &node, NamedAttrList &attrs,
    OperationName operationName) {
  using Op = slangir::AssertionInstanceExpressionOp;
  setReferencedSymbol<Op>(attrs, node.symbol);
  SmallVector<Attribute> formalSymbols;
  SmallVector<Attribute> formalPaths;
  SmallVector<int64_t> argumentKinds;
  for (const auto &[formal, actual] : node.arguments) {
    formalSymbols.push_back(getSemanticSymbolReference(*formal));
    formalPaths.push_back(builder.getStringAttr(getSymbolPath(*formal)));
    argumentKinds.push_back(
        std::holds_alternative<const slang::ast::Expression *>(actual) ? 0
        : std::holds_alternative<const slang::ast::AssertionExpr *>(actual)
            ? 1
            : 2);
  }
  SmallVector<Attribute> localSymbols;
  SmallVector<Attribute> localPaths;
  SmallVector<int64_t> localHasInitializer;
  for (const slang::ast::LocalAssertionVarSymbol *local : node.localVars) {
    localSymbols.push_back(getSemanticSymbolReference(*local));
    localPaths.push_back(builder.getStringAttr(getSymbolPath(*local)));
    localHasInitializer.push_back(local->getInitializer() != nullptr);
  }
  SET_OP_ATTR(ArgumentCount, builder.getI64IntegerAttr(node.arguments.size()));
  SET_OP_ATTR(ArgumentFormalSymbols, builder.getArrayAttr(formalSymbols));
  SET_OP_ATTR(ArgumentFormalPaths, builder.getArrayAttr(formalPaths));
  SET_OP_ATTR(ArgumentKinds, builder.getDenseI64ArrayAttr(argumentKinds));
  SET_OP_ATTR(LocalVariableCount,
              builder.getI64IntegerAttr(node.localVars.size()));
  SET_OP_ATTR(LocalVariableSymbols, builder.getArrayAttr(localSymbols));
  SET_OP_ATTR(LocalVariablePaths, builder.getArrayAttr(localPaths));
  SET_OP_ATTR(LocalVariableHasInitializer,
              builder.getDenseI64ArrayAttr(localHasInitializer));
  SET_OP_ATTR(IsRecursiveProperty,
              builder.getBoolAttr(node.isRecursiveProperty));
  SET_OP_ATTR(HasExpandedBody, builder.getBoolAttr(!node.isRecursiveProperty));
  SmallVector<const slang::ast::Symbol *> formals;
  formals.reserve(node.arguments.size());
  for (const auto &[formal, actual] : node.arguments) {
    (void)actual;
    formals.push_back(formal);
  }
  currentPendingReferenceArrays.push_back(
      {std::move(formals),
       Op::getArgumentFormalSymbolsAttrName(operationName)});
  SmallVector<const slang::ast::Symbol *> locals(node.localVars.begin(),
                                                 node.localVars.end());
  currentPendingReferenceArrays.push_back(
      {std::move(locals), Op::getLocalVariableSymbolsAttrName(operationName)});
}

#undef SET_OP_ATTR

template <typename Op, typename Node>
void SlangASTImporter::addSpecificAttributes(const Node &node,
                                             NamedAttrList &attrs) {
  using T = std::remove_cvref_t<Node>;
  OperationName operationName(Op::getOperationName(), builder.getContext());
#define SET_OP_ATTR(Name, Value)                                               \
  attrs.set(Op::get##Name##AttrName(operationName), (Value))

  if constexpr (std::same_as<T, slang::ast::ProceduralBlockSymbol> ||
                std::same_as<T, slang::ast::ContinuousAssignSymbol> ||
                std::same_as<T, slang::ast::PrimitiveInstanceSymbol> ||
                std::same_as<T, slang::ast::CovergroupType> ||
                std::same_as<T, slang::ast::SubroutineSymbol>) {
    slang::TimeScale scale;
    if (const slang::ast::Scope *scope = node.getParentScope())
      scale = scope->getTimeScale().value_or(slang::TimeScale{});
    attrs.set("time_unit_fs",
              builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
    attrs.set("time_precision_fs",
              builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
  }

  if constexpr (std::same_as<T, slang::ast::TimingPathSymbol>) {
    addTimingPathAttributes(node, attrs);
  }

  if constexpr (std::same_as<T, slang::ast::SystemTimingCheckSymbol>) {
    addSystemTimingCheckAttributes(node, attrs);
  }

  if constexpr (std::same_as<T, slang::ast::PulseStyleSymbol>) {
    addPulseStyleAttributes(node, attrs);
  }

  if constexpr (std::same_as<T, slang::ast::SpecparamSymbol>) {
    addAuthoredPathPulse(attrs, node);
  }

  if constexpr (std::same_as<T, slang::ast::RootSymbol>) {
    if (std::optional<uint64_t> precision =
            getDeclaredTimePrecision(compilation))
      attrs.set(declaredTimePrecisionAttrName,
                builder.getI64IntegerAttr(*precision));
    addSDFTable(attrs);
  }

  if constexpr (std::same_as<T, slang::ast::PackageSymbol> ||
                std::same_as<T, slang::ast::CompilationUnitSymbol>) {
    auto scale = node.getTimeScale();
    if constexpr (std::same_as<T, slang::ast::CompilationUnitSymbol>)
      if (collectVPIReflection && !scale)
        scale = slang::TimeScale{};
    if (scale) {
      attrs.set("time_unit_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale->base)));
      attrs.set("time_precision_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale->precision)));
    }
  }

  if constexpr (std::same_as<T, slang::ast::InstanceBodySymbol>) {
    addInstanceBodyAttributes(node, attrs);
  }

  if constexpr (std::same_as<T, slang::ast::PackageSymbol> ||
                std::same_as<T, slang::ast::DefinitionSymbol>)
    if (collectVPIReflection)
      attrs.set(sim::metadata::VpiDefNetType::getNameStr(),
                builder.getI32IntegerAttr(
                    vpiDefaultNetType(node.defaultNetType.netKind)));
  if constexpr (std::same_as<T, slang::ast::DefinitionSymbol>)
    if (collectVPIReflection)
      attrs.set(sim::metadata::VpiUnconnDrive::getNameStr(),
                builder.getI32IntegerAttr(
                    vpiUnconnectedDrive(node.unconnectedDrive)));

  if constexpr (std::same_as<T, slang::ast::PackageSymbol>) {
    attrs.set(sim::metadata::VpiDefinitionName::getNameStr(),
              builder.getStringAttr(node.name));
    attrs.set(sim::metadata::VpiAutomatic::getNameStr(),
              builder.getBoolAttr(node.defaultLifetime ==
                                  slang::ast::VariableLifetime::Automatic));
  }

  if constexpr (std::same_as<T, slang::ast::CompilationUnitSymbol>)
    attrs.set(sim::metadata::VpiDefinitionName::getNameStr(),
              builder.getStringAttr("$unit"));

  if constexpr (std::same_as<T, slang::ast::InstanceArraySymbol>) {
    SET_OP_ATTR(ArrayRange, builder.getDenseI64ArrayAttr(
                                {node.range.left, node.range.right}));
  }

  if constexpr (std::same_as<T, slang::ast::GenerateBlockArraySymbol>) {
    if (node.isUnnamed)
      attrs.set(sim::metadata::VpiImplicitGenerate::getNameStr(),
                builder.getUnitAttr());
    SmallVector<int64_t> indices;
    indices.reserve(node.entries.size());
    bool valid = true;
    for (const slang::ast::GenerateBlockSymbol *entry : node.entries) {
      const slang::SVInt *index = entry->getArrayIndex();
      std::optional<int64_t> value =
          index ? index->as<int64_t>() : std::nullopt;
      if (!value) {
        emitError(sourceLocation(entry->location))
            << "generate block index is not representable as signed i64";
        valid = false;
        continue;
      }
      indices.push_back(*value);
    }
    if (valid)
      SET_OP_ATTR(ArrayIndices, builder.getDenseI64ArrayAttr(indices));
  }

  if constexpr (std::same_as<T, slang::ast::PrimitiveSymbol> ||
                std::same_as<T, slang::ast::PrimitiveInstanceSymbol>) {
    const slang::ast::PrimitiveSymbol &primitive = [&]() -> const auto & {
      if constexpr (std::same_as<T, slang::ast::PrimitiveSymbol>)
        return node;
      else
        return node.primitiveType;
    }();
    if (primitive.primitiveKind == slang::ast::PrimitiveSymbol::UserDefined) {
      SmallVector<NamedAttribute> metadata;
      SmallVector<Attribute> portNames;
      SmallVector<int64_t> portDirections;
      portNames.reserve(primitive.ports.size());
      portDirections.reserve(primitive.ports.size());
      for (const slang::ast::PrimitivePortSymbol *port : primitive.ports) {
        portNames.push_back(builder.getStringAttr(port->name));
        portDirections.push_back(static_cast<int64_t>(port->direction));
      }
      SmallVector<Attribute> tableInputs;
      SmallVector<int64_t> tableStates;
      SmallVector<int64_t> tableOutputs;
      SmallVector<int64_t> tableEdges;
      tableInputs.reserve(primitive.table.size());
      tableStates.reserve(primitive.table.size());
      tableOutputs.reserve(primitive.table.size());
      tableEdges.reserve(primitive.table.size());
      for (const slang::ast::PrimitiveSymbol::TableEntry &entry :
           primitive.table) {
        tableInputs.push_back(builder.getStringAttr(entry.inputs));
        tableStates.push_back(static_cast<unsigned char>(entry.state));
        tableOutputs.push_back(static_cast<unsigned char>(entry.output));
        tableEdges.push_back(entry.isEdgeSensitive);
      }
      metadata.push_back(
          builder.getNamedAttr("name", builder.getStringAttr(primitive.name)));
      metadata.push_back(
          builder.getNamedAttr("port_names", builder.getArrayAttr(portNames)));
      metadata.push_back(builder.getNamedAttr(
          "port_directions", builder.getDenseI64ArrayAttr(portDirections)));
      metadata.push_back(builder.getNamedAttr(
          "table_inputs", builder.getArrayAttr(tableInputs)));
      metadata.push_back(builder.getNamedAttr(
          "table_states", builder.getDenseI64ArrayAttr(tableStates)));
      metadata.push_back(builder.getNamedAttr(
          "table_outputs", builder.getDenseI64ArrayAttr(tableOutputs)));
      metadata.push_back(builder.getNamedAttr(
          "table_edges", builder.getDenseI64ArrayAttr(tableEdges)));
      metadata.push_back(builder.getNamedAttr(
          "is_sequential", builder.getBoolAttr(primitive.isSequential)));
      metadata.push_back(builder.getNamedAttr(
          "is_edge_sensitive", builder.getBoolAttr(primitive.isEdgeSensitive)));
      if (primitive.initVal)
        metadata.push_back(builder.getNamedAttr(
            "init_value",
            builder.getStringAttr(formatConstant(*primitive.initVal))));
      attrs.set(udpMetadataAttrName, builder.getDictionaryAttr(metadata));
    }
  }

  if constexpr (std::same_as<T, slang::ast::PrimitiveSymbol>) {
    if (collectVPIReflection &&
        node.primitiveKind == slang::ast::PrimitiveSymbol::UserDefined) {
      using namespace slang::syntax;
      const auto *syntax =
          node.getSyntax()
              ? node.getSyntax()->template as_if<UdpDeclarationSyntax>()
              : nullptr;
      if (!syntax) {
        emitError(sourceLocation(node.location))
            << "UDP reflection requires the authored declaration syntax";
        sawInvalidNode = true;
        return;
      }
      // Use the syntax fields directly. Slang's execution table normalizes
      // spellings such as (x?) to (xb).
      SmallVector<Attribute> rows;
      for (const UdpEntrySyntax *entry : syntax->body->entries) {
        SmallVector<int16_t> symbols;
        auto append = [&](const UdpFieldBaseSyntax &field) {
          if (const auto *edge = field.as_if<UdpEdgeFieldSyntax>()) {
            SmallString<2> transition(edge->first.rawText());
            transition.append(edge->second.rawText());
            if (transition.size() == 2)
              symbols.push_back(
                  reflection::udpTableSymbol(transition[0], transition[1]));
          } else {
            for (char character :
                 field.as<UdpSimpleFieldSyntax>().field.rawText())
              symbols.push_back(reflection::udpTableSymbol(character));
          }
        };
        for (const UdpFieldBaseSyntax *field : entry->inputs)
          append(*field);
        if (entry->current)
          append(*entry->current);
        if (entry->next)
          append(*entry->next);
        size_t count = node.ports.size() + node.isSequential;
        if (symbols.size() != count) {
          emitError(sourceLocation(entry->getFirstToken().location()))
              << "UDP reflection row has the wrong number of symbols";
          sawInvalidNode = true;
          return;
        }
        rows.push_back(DenseI16ArrayAttr::get(builder.getContext(), symbols));
      }
      attrs.set(sim::metadata::VpiUdpRows::getNameStr(),
                builder.getArrayAttr(rows));
      if (const auto *initial = syntax->body->initialStmt)
        attrs.set(sim::metadata::VpiUdpInitial::getNameStr(),
                  sourceLocation(initial->initial.location()));
    }
  }

  if constexpr (std::same_as<T, slang::ast::PrimitiveInstanceSymbol>) {
    if (collectVPIReflection && node.primitiveType.primitiveKind ==
                                    slang::ast::PrimitiveSymbol::UserDefined)
      currentPendingReferences.push_back(
          {&node.primitiveType,
           builder.getStringAttr(
               sim::metadata::VpiUdpDefinition::getNameStr())});
    attrs.set("primitive_name", builder.getStringAttr(node.primitiveType.name));
    auto [strength0, strength1] = node.getDriveStrength();
    if (strength0)
      SET_OP_ATTR(DriveStrength0,
                  slangir::DriveStrengthAttr::get(builder.getContext(),
                                                  convertEnum(*strength0)));
    if (strength1)
      SET_OP_ATTR(DriveStrength1,
                  slangir::DriveStrengthAttr::get(builder.getContext(),
                                                  convertEnum(*strength1)));
    const auto *primitive = reflection::findVPIBuiltinPrimitive(
        std::string_view(node.primitiveType.name));
    bool reflectDelay =
        collectVPIReflection && primitive &&
        primitive->objectKind == uint32_t(reflection::VPIObjectKind::Gate);
    const slang::ast::TimingControl *delay = node.getDelay();
    if ((delay || reflectDelay || sdfDesign) &&
        !addPropagationDelay(attrs, delay, node, reflectDelay) && delay) {
      slang::SourceRange range = getSourceRange(*delay);
      if (range.start().valid() && range.end().valid() &&
          range.start().buffer() == range.end().buffer()) {
        std::string_view buffer =
            sourceManager.getSourceText(range.start().buffer());
        size_t begin = range.start().offset();
        size_t end = range.end().offset();
        if (begin <= end && end < buffer.size())
          SET_OP_ATTR(UnsupportedDelay, builder.getStringAttr(buffer.substr(
                                            begin, end - begin + 1)));
      }
    }
  }

  if constexpr (std::derived_from<T, slang::ast::VariableSymbol>) {
    SET_OP_ATTR(Lifetime,
                slangir::VariableLifetimeAttr::get(builder.getContext(),
                                                   convertEnum(node.lifetime)));
    SET_OP_ATTR(RandMode,
                slangir::RandModeAttr::get(builder.getContext(),
                                           convertEnum(node.getRandMode())));
    using VF = slang::ast::VariableFlags;
    if (node.flags.has(VF::Const))
      SET_OP_ATTR(IsConst, builder.getUnitAttr());
    if constexpr (std::same_as<T, slang::ast::PatternVarSymbol>)
      SET_OP_ATTR(IsConst, builder.getUnitAttr());
    if (node.flags.has(VF::CompilerGenerated))
      SET_OP_ATTR(IsCompilerGenerated, builder.getUnitAttr());
    if (node.flags.has(VF::ImmutableCoverageOption))
      SET_OP_ATTR(IsImmutableCoverageOption, builder.getUnitAttr());
    if (node.flags.has(VF::CoverageSampleFormal))
      SET_OP_ATTR(IsCoverageSampleFormal, builder.getUnitAttr());
    if (node.flags.has(VF::CheckerFreeVariable))
      SET_OP_ATTR(IsCheckerFreeVariable, builder.getUnitAttr());
    if (node.flags.has(VF::RefStatic))
      SET_OP_ATTR(IsRefStatic, builder.getUnitAttr());

    // Slang keeps unpacked-structure member defaults on the FieldSymbols,
    // rather than synthesizing an initializer on every variable of that
    // type. Record which field expressions are imported below so later
    // stages can initialize the corresponding aggregate subelements.
    if constexpr (std::same_as<T, slang::ast::VariableSymbol>) {
      if (!node.getInitializer()) {
        const slang::ast::Type &type = node.getType().getCanonicalType();
        if (type.kind == slang::ast::SymbolKind::UnpackedStructType) {
          SmallVector<int64_t> ordinals;
          for (const slang::ast::FieldSymbol *field :
               type.as<slang::ast::UnpackedStructType>().fields)
            if (field->getInitializer())
              ordinals.push_back(field->fieldIndex);
          if (!ordinals.empty())
            attrs.set("talos.aggregate_member_initializer_ordinals",
                      builder.getDenseI64ArrayAttr(ordinals));
        }
      }
    }
  }

  if constexpr (std::same_as<T, slang::ast::ClassPropertySymbol>) {
    SET_OP_ATTR(MemberVisibility,
                slangir::VisibilityAttr::get(builder.getContext(),
                                             convertEnum(node.visibility)));
  } else if constexpr (std::same_as<T, slang::ast::FieldSymbol>) {
    SET_OP_ATTR(BitOffset, builder.getI64IntegerAttr(node.bitOffset));
    SET_OP_ATTR(FieldIndex, builder.getI64IntegerAttr(node.fieldIndex));
  }

  // A vector can match another vector by its elements and a predefined
  // integer by its own sign (6.22.1 e, f). The latter two need not match.
  // Compare only the pairs required by 6.23, never through a third type.
  // Leave type(type(...)) unnumbered because it names no data type.
  if constexpr (std::same_as<T, slang::ast::TypeReferenceExpression>) {
    if (typeSelector &&
        node.targetType.kind != slang::ast::SymbolKind::TypeRefType) {
      bool matches = typeSelector->targetType.isMatching(node.targetType);
      attrs.set(typeReferenceIdentityAttrName,
                builder.getI64IntegerAttr(matches));
    }
  }

  // IEEE 1800-2023 32.4.3 reevaluates every expression containing an SDF
  // annotated specparam; the frontend folds of such expressions are stale.
  if constexpr (std::same_as<T, slang::ast::NamedValueExpression>)
    if (node.symbol.kind == slang::ast::SymbolKind::Specparam &&
        annotatedSpecparamValue(
            node.symbol.template as<slang::ast::SpecparamSymbol>()))
      attrs.set("sdf_annotated_specparam", builder.getUnitAttr());

  // Slang resolves local::x of an inline constraint to x without saying so, but
  // it names a member of the object whose method calls randomize(), where x
  // can be one of the randomized object. It also resolves `this` to the
  // variable that obj.randomize() names (IEEE 1800-2023 18.7.1).
  auto isLocalScopeName = [&](const slang::ast::Expression &name) {
    StringRef spelling = getSpelling(name);
    return spelling.consume_front("local") &&
           spelling.ltrim().starts_with("::");
  };
  if constexpr (std::same_as<T, slang::ast::NamedValueExpression>) {
    bool isThis = node.symbol.name == "this";
    if ((isThis || node.symbol.kind == slang::ast::SymbolKind::ClassProperty) &&
        isLocalScopeName(node))
      attrs.set("local_scope", builder.getUnitAttr());
    if (!isThis && node.type->isClass() && getSpelling(node) == "this")
      attrs.set("randomized_object", builder.getUnitAttr());
  } else if constexpr (std::same_as<T, slang::ast::CallExpression>) {
    if (!node.isSystemCall() && !node.thisClass() && isLocalScopeName(node))
      attrs.set("local_scope", builder.getUnitAttr());
  }

  // Elaboration already folds the expressions that SystemVerilog requires to
  // be constant - a part-select bound, a replication count - and caches the
  // result on the node. Carrying that value across means those reach lowering
  // as the constants they are, instead of re-implementing constant evaluation
  // against the imported tree. Nodes that carry their own literal value are
  // left alone; the folded attribute is only for what is computed.
  constexpr bool carriesOwnLiteralValue =
      std::same_as<T, slang::ast::IntegerLiteral> ||
      std::same_as<T, slang::ast::UnbasedUnsizedIntegerLiteral>;
  if constexpr (std::derived_from<T, slang::ast::Expression>) {
    if (!currentScopes.empty() && indexExpressions.erase(&node))
      if (isConstantInvalidIndex(
              node, *currentScopes.back(),
              [&](const slang::ast::SpecparamSymbol &specparam) {
                return annotatedSpecparamValue(specparam).has_value();
              }))
        attrs.set("constant_invalid_index", builder.getUnitAttr());
  }
  if constexpr (std::derived_from<T, slang::ast::Expression> &&
                !carriesOwnLiteralValue) {
    const slang::ConstantValue *folded = node.getConstant();
    slang::ConstantValue index;
    if (!folded && !currentScopes.empty() && selectIndices.erase(&node)) {
      // Slang skips speculative evaluation of functions with static locals.
      // Get the elaborated value (13.4.3). The inventory checks that no call
      // can read retained state before using this value as an address.
      slang::ast::EvalContext context(currentScopes.back()->asSymbol(),
                                      slang::ast::EvalFlags::RequireConstant);
      index = node.eval(context);
      folded = &index;
    }
    if (folded && folded->isInteger())
      // Slang evaluated this using the source four-state semantics. When the
      // two-state value can differ, keep it for elaboration-only bounds/counts,
      // but let executable expressions be folded again after their operands
      // enter the two-state domain. The same holds for what Slang derives from
      // the dimensions of a scalar.
      attrs.set((twoState && !foldsAlikeInTwoState(node)) || queriesScalar(node)
                    ? "elaborated_constant"
                    : foldedConstantAttrName,
                getFoldedIntegerString(folded->integer()));
    // A constant pattern Slang did not fold, such as a conditional, a cast or
    // a select of a parameter, keeps its source bits as a literal does.
    if (twoState && !currentScopes.empty() &&
        twoStatePatternOperands.contains(&node))
      if (std::optional<std::string> pattern = foldTwoStatePattern(
              node, *currentScopes.back(),
              [&](const slang::ast::SpecparamSymbol &specparam) {
                return annotatedSpecparamValue(specparam).has_value();
              }))
        attrs.set("two_state_pattern", builder.getStringAttr(*pattern));
  }

  if constexpr (std::same_as<T, slang::ast::ParameterSymbol> ||
                std::same_as<T, slang::ast::TypeParameterSymbol>) {
    if (node.isLocalParam())
      SET_OP_ATTR(IsLocalParam, builder.getUnitAttr());
  }

  if constexpr (std::same_as<T, slang::ast::ParameterSymbol>) {
    addParameterAttributes(node, attrs, operationName);
  }

  if constexpr (std::same_as<T, slang::ast::IntegerLiteral> ||
                std::same_as<T, slang::ast::UnbasedUnsizedIntegerLiteral> ||
                std::same_as<T, slang::ast::ParameterSymbol> ||
                std::same_as<T, slang::ast::EnumValueSymbol> ||
                std::same_as<T, slang::ast::SpecparamSymbol>) {
    std::optional<slang::ConstantValue> annotated;
    if constexpr (std::same_as<T, slang::ast::SpecparamSymbol>)
      annotated = annotatedSpecparamValue(node);
    SET_OP_ATTR(ConstantValue,
                builder.getStringAttr(
                    annotated ? formatDataConstant(*annotated, twoState)
                              : formatDataConstant(node.getValue(), twoState)));
    if constexpr (std::same_as<T, slang::ast::UnbasedUnsizedIntegerLiteral>) {
      if (collectVPIReflection) {
        char spelling[] = {'\'', node.getLiteralValue().toChar()};
        attrs.set("unbased_literal_spelling",
                  builder.getStringAttr(StringRef(spelling, sizeof(spelling))));
      }
    }
    if (twoState) {
      // Wildcard comparisons consume a pattern, not a runtime X/Z value.
      // Preserve the source spelling of literals and of the constant
      // symbols that references resolve to while projecting executable
      // data.
      slang::ConstantValue source =
          annotated ? *annotated : slang::ConstantValue(node.getValue());
      if (source.isInteger() && source.integer().hasUnknown())
        attrs.set("two_state_pattern",
                  builder.getStringAttr(formatConstant(source)));
    }
  } else if constexpr (std::same_as<T, slang::ast::RealLiteral>) {
    SET_OP_ATTR(ConstantValue,
                builder.getStringAttr(formatReal(node.getValue())));
    if (auto spelling = literalTokenText(node.syntax); !spelling.empty())
      attrs.set("real_literal_spelling", builder.getStringAttr(spelling));
  } else if constexpr (std::same_as<T, slang::ast::TimeLiteral>) {
    // A time literal is a realtime value scaled to the current time unit.
    // IEEE 1800-2017 5.8 also rounds it to the current time precision;
    // IEEE 1800-2023 5.8 does not, leaving rounding to delays (3.14.1).
    double value = node.getValue();
    if (compilation.languageVersion() < slang::LanguageVersion::v1800_2023) {
      slang::TimeScale scale = node.getScale();
      // Keep the intermediate wider than f64 so that a decimal half-quantum
      // literal does not fall below the tie spuriously.
      long double stepsPerUnit = static_cast<long double>(
          getFemtoseconds(scale.base) / getFemtoseconds(scale.precision));
      value = static_cast<double>(
          std::round(static_cast<long double>(value) * stepsPerUnit) /
          stepsPerUnit);
    }
    SET_OP_ATTR(ConstantValue, builder.getStringAttr(formatReal(value)));
    SET_OP_ATTR(TimeScale, builder.getStringAttr(node.getScale().toString()));
    if (auto spelling = literalTokenText(node.syntax); !spelling.empty())
      attrs.set("time_literal_spelling", builder.getStringAttr(spelling));
  } else if constexpr (std::same_as<T, slang::ast::StringLiteral>) {
    SET_OP_ATTR(ConstantValue, builder.getStringAttr(node.getValue()));
  }

  if constexpr (std::same_as<T, slang::ast::IntegerLiteral>)
    if (node.isDeclaredUnsized)
      SET_OP_ATTR(IsDeclaredUnsized, builder.getBoolAttr(true));

  if constexpr (std::same_as<T, slang::ast::MinTypMaxExpression>) {
    attrs.set("selected_index", builder.getI64IntegerAttr(minTypMaxPhase()));
  }

  if constexpr (std::same_as<
                    T, slang::ast::StructuredAssignmentPatternExpression>) {
    SET_OP_ATTR(MemberSetterCount,
                builder.getI64IntegerAttr(node.memberSetters.size()));
    SmallVector<int64_t> memberOrdinals;
    memberOrdinals.reserve(node.memberSetters.size());
    for (const auto &setter : node.memberSetters)
      memberOrdinals.push_back(
          setter.member->template as<slang::ast::FieldSymbol>().fieldIndex);
    SET_OP_ATTR(MemberSetterOrdinals,
                builder.getDenseI64ArrayAttr(memberOrdinals));
    SET_OP_ATTR(TypeSetterCount,
                builder.getI64IntegerAttr(node.typeSetters.size()));
    SmallVector<Type> typeSetterTypes;
    typeSetterTypes.reserve(node.typeSetters.size());
    for (const auto &setter : node.typeSetters)
      typeSetterTypes.push_back(typeConverter.convert(*setter.type));
    SET_OP_ATTR(TypeSetterTypes, builder.getTypeArrayAttr(typeSetterTypes));
    SET_OP_ATTR(IndexSetterCount,
                builder.getI64IntegerAttr(node.indexSetters.size()));
    SET_OP_ATTR(HasDefaultSetter,
                builder.getBoolAttr(node.defaultSetter != nullptr));
  }

  if constexpr (std::same_as<T, slang::ast::StreamingConcatenationExpression>) {
    SET_OP_ATTR(SliceSize, builder.getI64IntegerAttr(node.getSliceSize()));
    SET_OP_ATTR(BitstreamWidth,
                builder.getI64IntegerAttr(node.getBitstreamWidth()));
    SET_OP_ATTR(StreamCount, builder.getI64IntegerAttr(node.streams().size()));
    SmallVector<int64_t> withFlags;
    withFlags.reserve(node.streams().size());
    for (const auto &stream : node.streams())
      withFlags.push_back(stream.withExpr != nullptr);
    SET_OP_ATTR(StreamWithFlags, builder.getDenseI64ArrayAttr(withFlags));
    SET_OP_ATTR(IsFixedSize, builder.getBoolAttr(node.isFixedSize()));
  }

  if constexpr (std::same_as<T, slang::ast::NamedValueExpression> ||
                std::same_as<T, slang::ast::HierarchicalValueExpression>) {
    const slang::ast::Symbol *symbol = &node.symbol;
    if (lexicalAssertionScope)
      if (auto *local =
              node.symbol.template as_if<slang::ast::LocalAssertionVarSymbol>();
          local && local->formalPort &&
          local->formalPort->getParentScope() == lexicalAssertionScope)
        symbol = local->formalPort;
    setReferencedSymbol<Op>(attrs, *symbol);
    if (node.symbol.kind == slang::ast::SymbolKind::ClockVar)
      addStaticClockingVariable(
          attrs, node.symbol.template as<slang::ast::ClockVarSymbol>());
  } else if constexpr (std::same_as<T, slang::ast::ArbitrarySymbolExpression>) {
    setReferencedSymbol<Op>(attrs, *node.symbol);
    if (node.symbol->kind == slang::ast::SymbolKind::ClockingBlock)
      addStaticClockingEvent(
          attrs, node.symbol->template as<slang::ast::ClockingBlockSymbol>());
  } else if constexpr (std::same_as<T, slang::ast::MemberAccessExpression>) {
    addMemberAccessAttributes(node, attrs);
  } else if constexpr (std::same_as<T, slang::ast::TaggedPattern>) {
    setReferencedSymbol<Op>(attrs, node.member);
    const auto &field = node.member.template as<slang::ast::FieldSymbol>();
    attrs.set("field_ordinal", builder.getI64IntegerAttr(field.fieldIndex));
    attrs.set("packed_offset", builder.getI64IntegerAttr(field.bitOffset));
  } else if constexpr (std::same_as<T, slang::ast::TaggedUnionExpression>) {
    const auto &field = node.member.template as<slang::ast::FieldSymbol>();
    attrs.set("field_ordinal", builder.getI64IntegerAttr(field.fieldIndex));
    attrs.set("packed_offset", builder.getI64IntegerAttr(field.bitOffset));
  } else if constexpr (std::same_as<T, slang::ast::VariablePattern>) {
    setReferencedSymbol<Op>(attrs, node.variable);
  } else if constexpr (std::same_as<T, slang::ast::VariableDeclStatement>) {
    setReferencedSymbol<Op>(attrs, node.symbol);
  } else if constexpr (std::same_as<T, slang::ast::CallExpression>) {
    addCallAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::InstanceBodySymbol>) {
    // IEEE 1800-2023 14.12. Separate default clocking directives do not
    // mark the selected block. Inheritance follows the lexical definition
    // parents of modules and interfaces.
    const auto *clocking = compilation.getDefaultClocking(node);
    if (!clocking && node.getDefinition().definitionKind !=
                         slang::ast::DefinitionKind::Program)
      for (const slang::ast::Scope *parent = node.getParentScope(); parent;
           parent = parent->asSymbol().getParentScope())
        if (parent->asSymbol().kind == slang::ast::SymbolKind::InstanceBody)
          if ((clocking = compilation.getDefaultClocking(*parent)))
            break;
    if (clocking)
      currentPendingReferences.push_back(
          {clocking, builder.getStringAttr(
                         sim::metadata::VpiDefaultClocking::getNameStr())});
  } else if constexpr (std::same_as<T, slang::ast::GenerateBlockSymbol>) {
    attrs.set("is_uninstantiated", builder.getBoolAttr(node.isUninstantiated));
    if (node.isUnnamed && !node.getArrayIndex())
      attrs.set(sim::metadata::VpiImplicitGenerate::getNameStr(),
                builder.getUnitAttr());
  } else if constexpr (std::same_as<T, slang::ast::InstanceSymbol>) {
    addInstanceAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::ContinuousAssignSymbol>) {
    auto [strength0, strength1] = node.getDriveStrength();
    if (strength0)
      SET_OP_ATTR(DriveStrength0,
                  slangir::DriveStrengthAttr::get(builder.getContext(),
                                                  convertEnum(*strength0)));
    if (strength1)
      SET_OP_ATTR(DriveStrength1,
                  slangir::DriveStrengthAttr::get(builder.getContext(),
                                                  convertEnum(*strength1)));
    if (const slang::ast::TimingControl *delay = node.getDelay();
        delay && !addPropagationDelay(attrs, delay, node)) {
      slang::SourceRange range = getSourceRange(*delay);
      if (range.start().valid() && range.end().valid() &&
          range.start().buffer() == range.end().buffer()) {
        std::string_view buffer =
            sourceManager.getSourceText(range.start().buffer());
        size_t begin = range.start().offset();
        size_t end = range.end().offset();
        if (begin <= end && end < buffer.size())
          SET_OP_ATTR(UnsupportedDelay, builder.getStringAttr(buffer.substr(
                                            begin, end - begin + 1)));
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::NetSymbol>) {
    addNetAttributes(node, attrs, operationName);
  }

  if constexpr (std::same_as<T, slang::ast::UnaryExpression>) {
    SET_OP_ATTR(OperatorKind, slangir::UnaryOperatorAttr::get(
                                  builder.getContext(), convertEnum(node.op)));
  } else if constexpr (std::same_as<T, slang::ast::BinaryExpression>) {
    SET_OP_ATTR(OperatorKind, slangir::BinaryOperatorAttr::get(
                                  builder.getContext(), convertEnum(node.op)));
    // IEEE 1800-2023 11.4.6: the right operand's x and z bits do not care.
    if (twoState && (node.op == slang::ast::BinaryOperator::WildcardEquality ||
                     node.op == slang::ast::BinaryOperator::WildcardInequality))
      twoStatePatternOperands.insert(&node.right());
  } else if constexpr (std::same_as<T, slang::ast::ConversionExpression>) {
    attrs.set("is_implicit", builder.getBoolAttr(node.isImplicit()));
    if (node.isConstCast)
      attrs.set("is_const_cast", builder.getBoolAttr(true));
    // IEEE 1800-2023 11.8.2: an operand of an expression extends its sign only
    // if the type propagated to it is signed. An assignment or a cast extends
    // by the sign of its source instead (11.8.3).
    if (node.conversionKind == slang::ast::ConversionKind::Propagated &&
        node.type->isIntegral() && node.operand().type->isIntegral() &&
        !node.type->isSigned() && isEffectivelySigned(node.operand()))
      attrs.set(zeroExtendsAttrName, builder.getUnitAttr());
  } else if constexpr (std::same_as<T, slang::ast::AssignmentExpression>) {
    if (node.op)
      SET_OP_ATTR(OperatorKind,
                  slangir::BinaryOperatorAttr::get(builder.getContext(),
                                                   convertEnum(*node.op)));
    SET_OP_ATTR(AssignmentKind,
                slangir::AssignmentKindAttr::get(
                    builder.getContext(),
                    node.isNonBlocking() ? slangir::AssignmentKind::Nonblocking
                                         : slangir::AssignmentKind::Blocking));
    SET_OP_ATTR(HasTimingControl,
                builder.getBoolAttr(node.timingControl != nullptr));
    // IEEE 1800-2023 14.16: the cycle delay of a synchronous drive counts
    // cycles of the target clockvar's own clocking block, never default
    // clocking. Lowering takes that block from the target.
    if (node.timingControl &&
        node.timingControl->kind == slang::ast::TimingControlKind::CycleDelay)
      synchronousDriveCycles.insert(node.timingControl);
  } else if constexpr (std::same_as<T, slang::ast::BlockStatement>) {
    SET_OP_ATTR(BlockKind,
                slangir::StatementBlockKindAttr::get(
                    builder.getContext(), convertEnum(node.blockKind)));
    if (node.blockSymbol) {
      if (const auto *syntax = node.blockSymbol->getSyntax()) {
        using namespace slang::syntax;
        bool assertionLabel =
            ImmediateAssertionStatementSyntax::isKind(syntax->kind) ||
            ConcurrentAssertionStatementSyntax::isKind(syntax->kind);
        if (assertionLabel ||
            node.body.kind == slang::ast::StatementKind::ImmediateAssertion ||
            node.body.kind == slang::ast::StatementKind::ConcurrentAssertion)
          attrs.set(sim::metadata::VpiAssertionLabel::getNameStr(),
                    builder.getBoolAttr(assertionLabel));
        bool loopScope =
            syntax->kind == slang::syntax::SyntaxKind::ForeachLoopStatement;
        if (syntax->kind == slang::syntax::SyntaxKind::ForLoopStatement) {
          const auto &loop =
              syntax->template as<slang::syntax::ForLoopStatementSyntax>();
          loopScope = !loop.initializers.empty() &&
                      loop.initializers[0]->kind ==
                          slang::syntax::SyntaxKind::ForVariableDeclaration;
        }
        if (loopScope)
          SET_OP_ATTR(IsImplicitLoopScope, builder.getUnitAttr());
      }
      setSymbolReference(attrs, *node.blockSymbol,
                         Op::getBlockSymbolAttrName(operationName),
                         Op::getBlockPathAttrName(operationName),
                         Op::getBlockDisplayPathAttrName(operationName));
      // Unnamed declaration scopes still have exact symbol identity. They
      // do not acquire the named control target carried by block_path.
      if (node.blockSymbol->name.empty()) {
        attrs.erase(Op::getBlockPathAttrName(operationName));
        attrs.erase(Op::getBlockDisplayPathAttrName(operationName));
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::DisableStatement>) {
    addDisableAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::WaitOrderStatement>) {
    SET_OP_ATTR(EventCount, builder.getI64IntegerAttr(node.events.size()));
    SET_OP_ATTR(HasSuccessAction, builder.getBoolAttr(node.ifTrue != nullptr));
    SET_OP_ATTR(HasFailureAction, builder.getBoolAttr(node.ifFalse != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::EventTriggerStatement>) {
    SET_OP_ATTR(IsNonblocking, builder.getBoolAttr(node.isNonBlocking));
    SET_OP_ATTR(HasTimingControl, builder.getBoolAttr(node.timing != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::RangeSelectExpression>) {
    SET_OP_ATTR(SelectionKind, slangir::RangeSelectionKindAttr::get(
                                   builder.getContext(),
                                   convertEnum(node.getSelectionKind())));
  } else if constexpr (std::same_as<T, slang::ast::NewClassExpression>) {
    SET_OP_ATTR(IsSuperClass, builder.getBoolAttr(node.isSuperClass));
  }

  if constexpr (std::same_as<T, slang::ast::PortSymbol> ||
                std::same_as<T, slang::ast::MultiPortSymbol> ||
                std::same_as<T, slang::ast::FormalArgumentSymbol>) {
    SET_OP_ATTR(Direction,
                slangir::ArgumentDirectionAttr::get(
                    builder.getContext(), convertEnum(node.direction)));
  } else if constexpr (std::same_as<T, slang::ast::DefinitionSymbol>) {
    SET_OP_ATTR(DefinitionKind,
                slangir::DefinitionKindAttr::get(
                    builder.getContext(), convertEnum(node.definitionKind)));
  } else if constexpr (std::same_as<T, slang::ast::ProceduralBlockSymbol>) {
    // IEEE 1800-2023 16.4.3: a static deferred assertion is treated as if it
    // were contained in an always_comb procedure. Slang models it as a plain
    // always, which has no event control and would never yield.
    auto procedureKind = node.procedureKind;
    if (node.isFromAssertion) {
      // A procedural checker instance moves these to its instantiation
      // (17.3), child checkers' included. No other design needs them marked.
      // A generate block can sit between them. A body's own parent scope is
      // that of the checker's declaration, so the walk goes through the
      // instance.
      const slang::ast::Scope *scope = node.getParentScope();
      while (scope) {
        const slang::ast::Symbol &symbol = scope->asSymbol();
        if (symbol.kind == slang::ast::SymbolKind::GenerateBlock ||
            symbol.kind == slang::ast::SymbolKind::GenerateBlockArray) {
          scope = symbol.getParentScope();
          continue;
        }
        const auto *body =
            symbol.as_if<slang::ast::CheckerInstanceBodySymbol>();
        if (!body || !body->parentInstance)
          break;
        if (body->isProcedural) {
          attrs.set("is_from_assertion", builder.getUnitAttr());
          break;
        }
        scope = body->parentInstance->getParentScope();
      }
      // A label wraps the assertion in an implicit block.
      const slang::ast::Statement *assertion = &node.getBody();
      while (const auto *block = assertion->as_if<slang::ast::BlockStatement>())
        assertion = &block->body;
      if (assertion->kind == slang::ast::StatementKind::ImmediateAssertion)
        procedureKind = slang::ast::ProceduralBlockKind::AlwaysComb;
    }
    SET_OP_ATTR(ProcedureKind,
                slangir::ProceduralBlockKindAttr::get(
                    builder.getContext(), convertEnum(procedureKind)));
  } else if constexpr (std::same_as<T, slang::ast::StatementBlockSymbol>) {
    SET_OP_ATTR(BlockKind,
                slangir::StatementBlockKindAttr::get(
                    builder.getContext(), convertEnum(node.blockKind)));
    if (collectVPIReflection && !node.name.empty()) {
      using namespace slang::syntax;
      if (const SyntaxNode *syntax = node.getSyntax();
          syntax && StatementSyntax::isKind(syntax->kind)) {
        const auto &statement = syntax->as<StatementSyntax>();
        slang::parsing::Token token;
        if (statement.label)
          token = statement.label->name;
        if (BlockStatementSyntax::isKind(syntax->kind))
          if (const auto *name = syntax->as<BlockStatementSyntax>().blockName)
            token = name->name;
        if (token && token.valueText() == node.name &&
            token.rawText().starts_with('\\'))
          attrs.set("vpi_statement_identifier",
                    builder.getStringAttr(std::string(token.rawText()) + ' '));
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::SubroutineSymbol> ||
                       std::same_as<T, slang::ast::MethodPrototypeSymbol>) {
    SET_OP_ATTR(SubroutineKind,
                slangir::SubroutineKindAttr::get(
                    builder.getContext(), convertEnum(node.subroutineKind)));
  }

  if constexpr (std::same_as<T, slang::ast::SubroutineSymbol> ||
                std::same_as<T, slang::ast::MethodPrototypeSymbol>) {
    using MF = slang::ast::MethodFlags;
    SET_OP_ATTR(MemberVisibility,
                slangir::VisibilityAttr::get(builder.getContext(),
                                             convertEnum(node.visibility)));
    if (node.isVirtual())
      SET_OP_ATTR(IsVirtual, builder.getUnitAttr());
    if (node.flags.has(MF::Virtual))
      SET_OP_ATTR(IsDeclaredVirtual, builder.getUnitAttr());
    if (node.flags.has(MF::Pure))
      SET_OP_ATTR(IsPure, builder.getUnitAttr());
    if (node.flags.has(MF::Static))
      SET_OP_ATTR(IsStatic, builder.getUnitAttr());
    if (node.flags.has(MF::Constructor))
      SET_OP_ATTR(IsConstructor, builder.getUnitAttr());
    if (node.flags.has(MF::InterfaceExtern))
      SET_OP_ATTR(IsInterfaceExtern, builder.getUnitAttr());
    if (node.flags.has(MF::ModportImport))
      SET_OP_ATTR(IsModportImport, builder.getUnitAttr());
    if (node.flags.has(MF::ModportExport))
      SET_OP_ATTR(IsModportExport, builder.getUnitAttr());
    if (node.flags.has(MF::DPIImport)) {
      hasDPIImports = true;
      SET_OP_ATTR(IsDpiImport, builder.getUnitAttr());
      StringRef cIdentifier = node.name;
      if (const auto *syntax = node.getSyntax()) {
        const auto &dpi = syntax->template as<slang::syntax::DPIImportSyntax>();
        if (dpi.specString.valueText() == "DPI")
          SET_OP_ATTR(DpiLegacy, builder.getUnitAttr());
        if (!dpi.c_identifier.valueText().empty())
          cIdentifier = dpi.c_identifier.valueText();
      }
      SET_OP_ATTR(DpiCIdentifier, builder.getStringAttr(cIdentifier));
    }
    if (node.flags.has(MF::DPIContext))
      SET_OP_ATTR(IsDpiContext, builder.getUnitAttr());
    if (node.flags.has(MF::BuiltIn))
      SET_OP_ATTR(IsBuiltin, builder.getUnitAttr());
    if (node.flags.has(MF::ForkJoin))
      SET_OP_ATTR(IsForkJoin, builder.getUnitAttr());
    if (node.flags.has(MF::DefaultedSuperArg))
      SET_OP_ATTR(HasDefaultedSuperArg, builder.getUnitAttr());
    if (node.flags.has(MF::Initial))
      SET_OP_ATTR(IsInitial, builder.getUnitAttr());
    if (node.flags.has(MF::Extends))
      SET_OP_ATTR(IsExtends, builder.getUnitAttr());
    if (node.flags.has(MF::Final))
      SET_OP_ATTR(IsFinal, builder.getUnitAttr());
  }

  if constexpr (std::same_as<T, slang::ast::SubroutineSymbol>) {
    using MF = slang::ast::MethodFlags;
    SET_OP_ATTR(DefaultLifetime,
                slangir::VariableLifetimeAttr::get(
                    builder.getContext(), convertEnum(node.defaultLifetime)));
    if (node.flags.has(MF::Randomize))
      SET_OP_ATTR(IsRandomize, builder.getUnitAttr());
    if (node.flags.has(MF::PrePostRandomize))
      SET_OP_ATTR(IsPrePostRandomize, builder.getUnitAttr());
    SET_OP_ATTR(
        OutOfBlockIndex,
        builder.getI64IntegerAttr(static_cast<uint32_t>(node.outOfBlockIndex)));
    if (const auto *overridden = node.getOverride())
      setSymbolReference(attrs, *overridden,
                         Op::getOverrideSymbolAttrName(operationName),
                         Op::getOverridePathAttrName(operationName));
    if (const auto *prototype = node.getPrototype())
      setSymbolReference(attrs, *prototype,
                         Op::getPrototypeSymbolAttrName(operationName),
                         Op::getPrototypePathAttrName(operationName));
    if (node.returnValVar)
      setSymbolReference(attrs, *node.returnValVar,
                         Op::getReturnVariableSymbolAttrName(operationName),
                         Op::getReturnVariablePathAttrName(operationName));
    if (node.thisVar)
      setSymbolReference(attrs, *node.thisVar,
                         Op::getThisVariableSymbolAttrName(operationName),
                         Op::getThisVariablePathAttrName(operationName));
  } else if constexpr (std::same_as<T, slang::ast::MethodPrototypeSymbol>) {
    if (const auto *subroutine = node.getSubroutine())
      setSymbolReference(attrs, *subroutine,
                         Op::getSubroutineSymbolAttrName(operationName),
                         Op::getSubroutinePathAttrName(operationName));
    if (const auto *overridden = node.getOverride())
      setSymbolReference(attrs, *overridden,
                         Op::getOverrideSymbolAttrName(operationName),
                         Op::getOverridePathAttrName(operationName));
    SmallVector<Attribute> implementationSymbols;
    SmallVector<Attribute> implementationPaths;
    for (const auto *implementation = node.getFirstExternImpl(); implementation;
         implementation = implementation->getNextImpl()) {
      const slang::ast::SubroutineSymbol &symbol = *implementation->impl;
      implementationSymbols.push_back(getSemanticSymbolReference(symbol));
      implementationPaths.push_back(
          builder.getStringAttr(getSymbolPath(symbol)));
    }
    SET_OP_ATTR(ExternImplementationCount,
                builder.getI64IntegerAttr(implementationSymbols.size()));
    SET_OP_ATTR(ExternImplementationSymbols,
                builder.getArrayAttr(implementationSymbols));
    SET_OP_ATTR(ExternImplementationPaths,
                builder.getArrayAttr(implementationPaths));
  }

  if constexpr (std::same_as<T, slang::ast::ConstraintBlockSymbol>) {
    using CF = slang::ast::ConstraintBlockFlags;
    if (node.flags.has(CF::Pure))
      SET_OP_ATTR(IsPure, builder.getUnitAttr());
    if (node.flags.has(CF::Static))
      SET_OP_ATTR(IsStatic, builder.getUnitAttr());
    if (node.flags.has(CF::Extern))
      SET_OP_ATTR(IsExtern, builder.getUnitAttr());
    if (node.flags.has(CF::ExplicitExtern))
      SET_OP_ATTR(IsExplicitExtern, builder.getUnitAttr());
    if (node.flags.has(CF::Initial))
      SET_OP_ATTR(IsInitial, builder.getUnitAttr());
    if (node.flags.has(CF::Extends))
      SET_OP_ATTR(IsExtends, builder.getUnitAttr());
    if (node.flags.has(CF::Final))
      SET_OP_ATTR(IsFinal, builder.getUnitAttr());
    // Resolving a prototype records the actual out-of-block definition's
    // index. The Extern flag alone also includes pure prototypes, which
    // have no external definition (IEEE 1800-2023 37.34).
    if (node.flags.has(CF::Extern))
      (void)node.getConstraints();
    SET_OP_ATTR(OutOfBlockIndex,
                builder.getI64IntegerAttr(
                    static_cast<uint32_t>(node.getOutOfBlockIndex())));
    if (node.thisVar)
      setSymbolReference(attrs, *node.thisVar,
                         Op::getThisVariableSymbolAttrName(operationName),
                         Op::getThisVariablePathAttrName(operationName));
  }

  if constexpr (std::same_as<T, slang::ast::FormalArgumentSymbol>) {
    if (const auto *mergedVariable = node.getMergedVariable())
      setSymbolReference(attrs, *mergedVariable,
                         Op::getMergedVariableSymbolAttrName(operationName),
                         Op::getMergedVariablePathAttrName(operationName));
  } else if constexpr (std::same_as<T, slang::ast::IteratorSymbol>) {
    SET_OP_ATTR(ArrayType,
                TypeAttr::get(typeConverter.convert(node.arrayType)));
    SET_OP_ATTR(IndexMethodName, builder.getStringAttr(node.indexMethodName));
  } else if constexpr (std::same_as<T, slang::ast::ClockVarSymbol>) {
    SET_OP_ATTR(Direction,
                slangir::ArgumentDirectionAttr::get(
                    builder.getContext(), convertEnum(node.direction)));
    SET_OP_ATTR(InputEdge,
                slangir::EdgeKindAttr::get(builder.getContext(),
                                           convertEnum(node.inputSkew.edge)));
    SET_OP_ATTR(OutputEdge,
                slangir::EdgeKindAttr::get(builder.getContext(),
                                           convertEnum(node.outputSkew.edge)));
    SET_OP_ATTR(HasInputDelay,
                builder.getBoolAttr(node.inputSkew.delay != nullptr));
    SET_OP_ATTR(HasOutputDelay,
                builder.getBoolAttr(node.outputSkew.delay != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::ModportPortSymbol>) {
    attrs.set("direction",
              slangir::ArgumentDirectionAttr::get(builder.getContext(),
                                                  convertEnum(node.direction)));
    if (const slang::syntax::SyntaxNode *syntax = node.getSyntax();
        syntax &&
        syntax->kind == slang::syntax::SyntaxKind::ModportExplicitPort)
      attrs.set("modport_explicit_connection", builder.getUnitAttr());
  } else if constexpr (std::same_as<T, slang::ast::ClockingBlockSymbol>) {
    SET_OP_ATTR(IsDefault, builder.getBoolAttr(node.isDefault));
    SET_OP_ATTR(IsGlobal, builder.getBoolAttr(node.isGlobal));
    auto retainDefaultEdge = [&](StringRef attr,
                                 slang::ast::ClockingSkew skew) {
      auto edge = convertEnum(skew.edge);
      if (edge != slangir::EdgeKind::None)
        attrs.set(attr, slangir::EdgeKindAttr::get(builder.getContext(), edge));
    };
    retainDefaultEdge("clocking_default_input_edge",
                      node.getDefaultInputSkew());
    retainDefaultEdge("clocking_default_output_edge",
                      node.getDefaultOutputSkew());
    uint32_t delaySides = (node.getDefaultInputSkew().delay ? 1 : 0) |
                          (node.getDefaultOutputSkew().delay ? 2 : 0);
    if (delaySides)
      attrs.set("clocking_default_delay_sides",
                builder.getI32IntegerAttr(delaySides));
    if (requiresClockingEventMonitor(node)) {
      attrs.set("clocking_event_monitor", builder.getUnitAttr());
      if (node.getEvent().template as_if<slang::ast::EventListControl>())
        attrs.set("clocking_event_list", builder.getUnitAttr());
    }
  } else if constexpr (std::same_as<T, slang::ast::AssertionPortSymbol>) {
    if (node.direction)
      SET_OP_ATTR(Direction,
                  slangir::ArgumentDirectionAttr::get(
                      builder.getContext(), convertEnum(*node.direction)));
    SET_OP_ATTR(HasDefaultValue,
                builder.getBoolAttr(node.defaultValueSyntax != nullptr));
    SET_OP_ATTR(IsLocalVariable, builder.getBoolAttr(node.isLocalVar()));
  } else if constexpr (std::same_as<T, slang::ast::SequenceSymbol> ||
                       std::same_as<T, slang::ast::PropertySymbol>) {
    SmallVector<Attribute> portSymbols;
    SmallVector<Attribute> portPaths;
    for (const slang::ast::AssertionPortSymbol *port : node.ports) {
      portSymbols.push_back(getSemanticSymbolReference(*port));
      portPaths.push_back(builder.getStringAttr(getSymbolPath(*port)));
    }
    SET_OP_ATTR(PortCount, builder.getI64IntegerAttr(node.ports.size()));
    SET_OP_ATTR(PortSymbols, builder.getArrayAttr(portSymbols));
    SET_OP_ATTR(PortPaths, builder.getArrayAttr(portPaths));
    SmallVector<const slang::ast::Symbol *> ports(node.ports.begin(),
                                                  node.ports.end());
    currentPendingReferenceArrays.push_back(
        {std::move(ports), Op::getPortSymbolsAttrName(operationName)});
    SET_OP_ATTR(HasDefaultInstance,
                builder.getBoolAttr(canMakeDefaultAssertionInstance(node)));
    addDefaultClocking<Op>(attrs, node.getParentScope());
  } else if constexpr (std::same_as<T, slang::ast::CheckerSymbol>) {
    SmallVector<Attribute> portSymbols;
    SmallVector<Attribute> portPaths;
    SmallVector<const slang::ast::Symbol *> ports;
    portSymbols.reserve(node.ports.size());
    portPaths.reserve(node.ports.size());
    ports.reserve(node.ports.size());
    for (const slang::ast::AssertionPortSymbol *port : node.ports) {
      portSymbols.push_back(getSemanticSymbolReference(*port));
      portPaths.push_back(builder.getStringAttr(getSymbolPath(*port)));
      ports.push_back(port);
    }
    SET_OP_ATTR(PortCount, builder.getI64IntegerAttr(node.ports.size()));
    SET_OP_ATTR(PortSymbols, builder.getArrayAttr(portSymbols));
    SET_OP_ATTR(PortPaths, builder.getArrayAttr(portPaths));
    currentPendingReferenceArrays.push_back(
        {std::move(ports), Op::getPortSymbolsAttrName(operationName)});
  } else if constexpr (std::same_as<T, slang::ast::CheckerInstanceSymbol>) {
    addCheckerInstanceAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::CheckerInstanceBodySymbol>) {
    setSymbolReference(attrs, node.checker,
                       Op::getReferencedCheckerSymbolAttrName(operationName),
                       Op::getReferencedCheckerPathAttrName(operationName));
    assert(node.parentInstance && "checker body has no parent instance");
    setSymbolReference(attrs, *node.parentInstance,
                       Op::getParentInstanceSymbolAttrName(operationName),
                       Op::getParentInstancePathAttrName(operationName));
    SET_OP_ATTR(InstanceDepth, builder.getI64IntegerAttr(node.instanceDepth));
    SET_OP_ATTR(InstanceFlags, builder.getI64IntegerAttr(node.flags.bits()));
    SET_OP_ATTR(IsProcedural, builder.getBoolAttr(node.isProcedural));
  } else if constexpr (std::same_as<T, slang::ast::LocalAssertionVarSymbol>) {
    if (node.formalPort)
      setSymbolReference(attrs, *node.formalPort,
                         Op::getFormalPortSymbolAttrName(operationName),
                         Op::getFormalPortPathAttrName(operationName));
    else if (auto source = assertionLocalSources.lookup(
                 {node.getParentScope(), node.getSyntax()});
             source && source != &node)
      currentPendingReferences.push_back(
          {source, builder.getStringAttr("assertion_local_source")});
  } else if constexpr (std::same_as<T, slang::ast::GenericClassDefSymbol>) {
    SET_OP_ATTR(IsInterface, builder.getBoolAttr(node.isInterface));
    if (const slang::syntax::SyntaxNode *syntax = node.getSyntax();
        collectVPIReflection && syntax) {
      const auto &declaration =
          syntax->as<slang::syntax::ClassDeclarationSyntax>();
      SET_OP_ATTR(IsAbstract, builder.getBoolAttr(
                                  declaration.virtualOrInterface.kind ==
                                  slang::parsing::TokenKind::VirtualKeyword));
    }
    SET_OP_ATTR(SpecializationCount,
                builder.getI64IntegerAttr(node.numSpecializations()));
    if (const auto *forwardDeclaration = node.getFirstForwardDecl())
      setSymbolReference(
          attrs, *forwardDeclaration,
          Op::getFirstForwardDeclarationSymbolAttrName(operationName),
          Op::getFirstForwardDeclarationPathAttrName(operationName));
  }

  if constexpr (std::same_as<T, slang::ast::SubroutineSymbol> ||
                std::same_as<T, slang::ast::MethodPrototypeSymbol>) {
    SmallVector<Type> inputs;
    for (const auto *argument : node.getArguments())
      inputs.push_back(typeConverter.convert(argument->getType()));
    SmallVector<Type> results;
    bool isTask = node.subroutineKind == slang::ast::SubroutineKind::Task;
    if (!isTask)
      results.push_back(typeConverter.convert(node.getReturnType()));
    auto signature = FunctionType::get(builder.getContext(), inputs, results);
    SET_OP_ATTR(SemanticType, TypeAttr::get(slangir::SubroutineType::get(
                                  builder.getContext(), signature, isTask)));
  }

  if constexpr (std::same_as<T, slang::ast::ClassType>) {
    addClassTypeAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::NetType>) {
    SET_OP_ATTR(NetKind, slangir::NetKindAttr::get(builder.getContext(),
                                                   convertEnum(node.netKind)));
    SET_OP_ATTR(DataType,
                TypeAttr::get(typeConverter.convert(node.getDataType())));
    SET_OP_ATTR(IsBuiltin, builder.getBoolAttr(node.isBuiltIn()));
    if (const auto *aliased = getDirectAliasedNetType(node))
      setSymbolReference(attrs, *aliased,
                         Op::getAliasedNettypeSymbolAttrName(operationName),
                         Op::getAliasedNettypePathAttrName(operationName));
    if (const auto *resolutionFunction = getEffectiveResolutionFunction(node))
      setSymbolReference(attrs, *resolutionFunction,
                         Op::getResolutionFunctionSymbolAttrName(operationName),
                         Op::getResolutionFunctionPathAttrName(operationName));
  } else if constexpr (std::same_as<T, slang::ast::CovergroupType>) {
    addCovergroupTypeAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::CovergroupBodySymbol>) {
    SET_OP_ATTR(OptionCount, builder.getI64IntegerAttr(node.options.size()));
  } else if constexpr (std::same_as<T, slang::ast::CoverpointSymbol>) {
    SET_OP_ATTR(HasIff, builder.getBoolAttr(node.getIffExpr() != nullptr));
    bool hasExplicitType = false;
    if (const auto *syntax =
            node.getSyntax()
                ? node.getSyntax()
                      ->template as_if<slang::syntax::CoverpointSyntax>()
                : nullptr) {
      const auto *implicit =
          syntax->type->template as_if<slang::syntax::ImplicitTypeSyntax>();
      hasExplicitType =
          !implicit || implicit->signing || !implicit->dimensions.empty();
    }
    SET_OP_ATTR(HasExplicitType, builder.getBoolAttr(hasExplicitType));
    SET_OP_ATTR(OptionCount, builder.getI64IntegerAttr(node.options.size()));
    SmallVector<Attribute> roles{slangir::CoverageExpressionRoleAttr::get(
        builder.getContext(), slangir::CoverageExpressionRole::Sample)};
    if (node.getIffExpr())
      roles.push_back(slangir::CoverageExpressionRoleAttr::get(
          builder.getContext(), slangir::CoverageExpressionRole::Iff));
    SET_OP_ATTR(ExpressionRoles, builder.getArrayAttr(roles));
  } else if constexpr (std::same_as<T, slang::ast::CoverCrossSymbol>) {
    SET_OP_ATTR(TargetCount, builder.getI64IntegerAttr(node.targets.size()));
    SET_OP_ATTR(TargetSymbols, builder.getArrayAttr({}));
    SmallVector<const slang::ast::Symbol *> targets;
    for (const slang::ast::CoverpointSymbol *target : node.targets)
      targets.push_back(target);
    currentPendingReferenceArrays.push_back(
        {std::move(targets), Op::getTargetSymbolsAttrName(operationName)});
    SET_OP_ATTR(HasIff, builder.getBoolAttr(node.getIffExpr() != nullptr));
    SET_OP_ATTR(OptionCount, builder.getI64IntegerAttr(node.options.size()));
    SmallVector<Attribute> roles;
    if (node.getIffExpr())
      roles.push_back(slangir::CoverageExpressionRoleAttr::get(
          builder.getContext(), slangir::CoverageExpressionRole::Iff));
    SET_OP_ATTR(ExpressionRoles, builder.getArrayAttr(roles));
  } else if constexpr (std::same_as<T, slang::ast::CoverageBinSymbol>) {
    addCoverageBinAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::NewCovergroupExpression>) {
    SET_OP_ATTR(ArgumentCount,
                builder.getI64IntegerAttr(node.arguments.size()));
    SmallVector<int64_t> defaultedArguments;
    defaultedArguments.reserve(node.arguments.size());
    const auto &covergroupType =
        node.type->getCanonicalType().template as<slang::ast::CovergroupType>();
    auto formalArguments = covergroupType.getArguments();
    for (auto [index, argument] : llvm::enumerate(node.arguments)) {
      bool isDefaulted =
          (index < formalArguments.size() &&
           formalArguments[index]->getDefaultValue() == argument) ||
          modportDefaultArguments.contains(argument);
      defaultedArguments.push_back(isDefaulted);
    }
    SET_OP_ATTR(DefaultedArguments,
                builder.getDenseI64ArrayAttr(defaultedArguments));
  } else if constexpr (std::same_as<T, slang::ast::ConditionalStatement>) {
    SET_OP_ATTR(CheckKind, slangir::UniquePriorityCheckAttr::get(
                               builder.getContext(), convertEnum(node.check)));
    SET_OP_ATTR(ConditionCount,
                builder.getI64IntegerAttr(node.conditions.size()));
    SmallVector<int64_t> patternFlags;
    patternFlags.reserve(node.conditions.size());
    for (const auto &condition : node.conditions)
      patternFlags.push_back(condition.pattern != nullptr);
    SET_OP_ATTR(ConditionPatternFlags,
                builder.getDenseI64ArrayAttr(patternFlags));
    SET_OP_ATTR(HasElse, builder.getBoolAttr(node.ifFalse != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::ConditionalExpression>) {
    SET_OP_ATTR(ConditionCount,
                builder.getI64IntegerAttr(node.conditions.size()));
    SmallVector<int64_t> patternFlags;
    patternFlags.reserve(node.conditions.size());
    for (const auto &condition : node.conditions)
      patternFlags.push_back(condition.pattern != nullptr);
    SET_OP_ATTR(ConditionPatternFlags,
                builder.getDenseI64ArrayAttr(patternFlags));
  } else if constexpr (std::same_as<T, slang::ast::ForLoopStatement>) {
    SET_OP_ATTR(HasLocalVariables, builder.getBoolAttr(!node.loopVars.empty()));
    SET_OP_ATTR(InitializerCount,
                builder.getI64IntegerAttr(node.initializers.size()));
    SET_OP_ATTR(HasCondition, builder.getBoolAttr(node.stopExpr != nullptr));
    SET_OP_ATTR(StepCount, builder.getI64IntegerAttr(node.steps.size()));
  } else if constexpr (std::same_as<T, slang::ast::CaseStatement>) {
    SET_OP_ATTR(ConditionKind,
                slangir::CaseConditionAttr::get(builder.getContext(),
                                                convertEnum(node.condition)));
    SET_OP_ATTR(CheckKind, slangir::UniquePriorityCheckAttr::get(
                               builder.getContext(), convertEnum(node.check)));
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.items.size()));
    SmallVector<int64_t> itemLabelCounts;
    itemLabelCounts.reserve(node.items.size());
    for (const auto &item : node.items)
      itemLabelCounts.push_back(item.expressions.size());
    SET_OP_ATTR(ItemLabelCounts, builder.getDenseI64ArrayAttr(itemLabelCounts));
    SET_OP_ATTR(HasDefault, builder.getBoolAttr(node.defaultCase != nullptr));
    // IEEE 1800-2023 12.5.1, 12.5.4: casez, casex and case inside items
    // spell do-not-care bits with z or x.
    if (twoState &&
        node.condition != slang::ast::CaseStatementCondition::Normal)
      for (const auto &item : node.items)
        twoStatePatternOperands.insert(item.expressions.begin(),
                                       item.expressions.end());
  } else if constexpr (std::same_as<T, slang::ast::PatternCaseStatement>) {
    SET_OP_ATTR(ConditionKind,
                slangir::CaseConditionAttr::get(builder.getContext(),
                                                convertEnum(node.condition)));
    SET_OP_ATTR(CheckKind, slangir::UniquePriorityCheckAttr::get(
                               builder.getContext(), convertEnum(node.check)));
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.items.size()));
    SmallVector<int64_t> filterFlags;
    filterFlags.reserve(node.items.size());
    for (const auto &item : node.items)
      filterFlags.push_back(item.filter != nullptr);
    SET_OP_ATTR(ItemFilterFlags, builder.getDenseI64ArrayAttr(filterFlags));
    SET_OP_ATTR(HasDefault, builder.getBoolAttr(node.defaultCase != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::RandCaseStatement>) {
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.items.size()));
  } else if constexpr (std::same_as<T, slang::ast::RandSequenceStatement>) {
    attrs.set("production_count",
              builder.getI64IntegerAttr(node.productions.size()));
    attrs.set("has_first_production",
              builder.getBoolAttr(node.firstProduction != nullptr));
    if (node.firstProduction) {
      attrs.set("first_production_path",
                builder.getStringAttr(getSymbolPath(*node.firstProduction)));
      currentPendingReferences.push_back(
          {node.firstProduction, builder.getStringAttr("first_production")});
    }
  } else if constexpr (std::same_as<T, slang::ast::RandSeqProductionSymbol>) {
    SmallVector<int64_t> itemCounts;
    SmallVector<int64_t> hasWeights;
    SmallVector<int64_t> hasWeightCodeBlocks;
    SmallVector<int64_t> isRandJoin;
    SmallVector<int64_t> hasRandJoinExpressions;
    SmallVector<const slang::ast::Symbol *> ruleBlocks;
    for (const auto &rule : node.getRules()) {
      itemCounts.push_back(rule.prods.size());
      hasWeights.push_back(rule.weightExpr != nullptr);
      hasWeightCodeBlocks.push_back(rule.codeBlock.has_value());
      isRandJoin.push_back(rule.isRandJoin);
      hasRandJoinExpressions.push_back(rule.randJoinExpr != nullptr);
      ruleBlocks.push_back(rule.ruleBlock);
    }
    attrs.set("argument_count",
              builder.getI64IntegerAttr(node.arguments.size()));
    attrs.set("rule_count", builder.getI64IntegerAttr(node.getRules().size()));
    attrs.set("rule_item_counts", builder.getDenseI64ArrayAttr(itemCounts));
    attrs.set("rule_has_weights", builder.getDenseI64ArrayAttr(hasWeights));
    attrs.set("rule_has_weight_code_blocks",
              builder.getDenseI64ArrayAttr(hasWeightCodeBlocks));
    attrs.set("rule_is_rand_join", builder.getDenseI64ArrayAttr(isRandJoin));
    attrs.set("rule_has_rand_join_expressions",
              builder.getDenseI64ArrayAttr(hasRandJoinExpressions));
    currentPendingReferenceArrays.push_back(
        {std::move(ruleBlocks), builder.getStringAttr("rule_blocks")});
  } else if constexpr (std::same_as<T, slang::ast::ProdItem>) {
    attrs.set("argument_count", builder.getI64IntegerAttr(node.args.size()));
    attrs.set("has_target", builder.getBoolAttr(node.target != nullptr));
    if (node.target) {
      attrs.set("target_path",
                builder.getStringAttr(getSymbolPath(*node.target)));
      currentPendingReferences.push_back(
          {node.target, builder.getStringAttr("target")});
    }
  } else if constexpr (std::same_as<T, slang::ast::CodeBlockProd>) {
    attrs.set("block_path", builder.getStringAttr(getSymbolPath(*node.block)));
    currentPendingReferences.push_back(
        {node.block, builder.getStringAttr("block")});
  } else if constexpr (std::same_as<T, slang::ast::IfElseProd>) {
    attrs.set("has_else", builder.getBoolAttr(node.elseItem.has_value()));
  } else if constexpr (std::same_as<T, slang::ast::CaseProd>) {
    SmallVector<int64_t> expressionCounts;
    expressionCounts.reserve(node.items.size());
    for (const auto &item : node.items)
      expressionCounts.push_back(item.expressions.size());
    attrs.set("item_count", builder.getI64IntegerAttr(node.items.size()));
    attrs.set("item_expression_counts",
              builder.getDenseI64ArrayAttr(expressionCounts));
    attrs.set("has_default", builder.getBoolAttr(node.defaultItem.has_value()));
  } else if constexpr (std::same_as<T, slang::ast::InsideExpression>) {
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.rangeList().size()));
    // IEEE 1800-2023 11.4.13: a singular item compares with ==?.
    if (twoState)
      twoStatePatternOperands.insert(node.rangeList().begin(),
                                     node.rangeList().end());
  } else if constexpr (std::same_as<T, slang::ast::ValueRangeExpression>) {
    SET_OP_ATTR(RangeKind, slangir::ValueRangeKindAttr::get(
                               builder.getContext(),
                               static_cast<slangir::ValueRangeKind>(
                                   static_cast<int>(node.rangeKind))));
  } else if constexpr (std::same_as<T, slang::ast::DistExpression>) {
    SmallVector<int64_t> hasWeight;
    SmallVector<int64_t> weightKinds;
    hasWeight.reserve(node.items().size());
    weightKinds.reserve(node.items().size());
    for (const auto &item : node.items()) {
      hasWeight.push_back(item.weight.has_value());
      weightKinds.push_back(
          item.weight && item.weight->kind ==
                             slang::ast::DistExpression::DistWeight::PerRange);
    }
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.items().size()));
    SET_OP_ATTR(ItemHasWeight, builder.getDenseI64ArrayAttr(hasWeight));
    SET_OP_ATTR(ItemWeightKinds, builder.getDenseI64ArrayAttr(weightKinds));
    const auto *defaultWeight = node.defaultWeight();
    SET_OP_ATTR(HasDefaultWeight,
                builder.getBoolAttr(defaultWeight != nullptr));
    SET_OP_ATTR(DefaultWeightKind,
                builder.getI64IntegerAttr(
                    defaultWeight &&
                    defaultWeight->kind ==
                        slang::ast::DistExpression::DistWeight::PerRange));
  } else if constexpr (std::same_as<T, slang::ast::StructurePattern>) {
    SmallVector<int64_t> ordinals;
    ordinals.reserve(node.patterns.size());
    for (const auto &pattern : node.patterns)
      ordinals.push_back(pattern.field->fieldIndex);
    SET_OP_ATTR(FieldOrdinals, builder.getDenseI64ArrayAttr(ordinals));
  } else if constexpr (std::same_as<T,
                                    slang::ast::ImmediateAssertionStatement>) {
    SET_OP_ATTR(AssertionKind,
                slangir::AssertionKindAttr::get(
                    builder.getContext(), convertEnum(node.assertionKind)));
    SET_OP_ATTR(IsDeferred, builder.getBoolAttr(node.isDeferred));
    SET_OP_ATTR(IsFinal, builder.getBoolAttr(node.isFinal));
    SET_OP_ATTR(HasPassAction, builder.getBoolAttr(node.ifTrue != nullptr));
    SET_OP_ATTR(HasFailAction, builder.getBoolAttr(node.ifFalse != nullptr));
  } else if constexpr (std::same_as<T,
                                    slang::ast::ConcurrentAssertionStatement>) {
    if (currentAssertionProcedure)
      cacheContextualAssertionClocks(*currentAssertionProcedure);
    else if (!currentProcedures.empty())
      cacheContextualAssertionClocks(*currentProcedures.back());
    bool isProcedural = proceduralAssertions.contains(&node);
    bool hasContextualClock = contextualAssertionClocks.contains(&node);
    SET_OP_ATTR(AssertionKind,
                slangir::AssertionKindAttr::get(
                    builder.getContext(), convertEnum(node.assertionKind)));
    SET_OP_ATTR(HasPassAction, builder.getBoolAttr(node.ifTrue != nullptr));
    SET_OP_ATTR(HasFailAction, builder.getBoolAttr(node.ifFalse != nullptr));
    if (isProcedural)
      SET_OP_ATTR(IsProcedural, builder.getBoolAttr(true));
    if (isProcedural && !currentProcedures.empty() &&
        isStaticTimeZeroEquivalent(*currentProcedures.back(), node))
      SET_OP_ATTR(IsStaticTimeZeroEquivalent, builder.getBoolAttr(true));
    if (isProcedural && !currentProcedures.empty() &&
        hasNamedOutermostProcessScope(*currentProcedures.back()))
      attrs.set("outer_process_scope_named", builder.getBoolAttr(true));
    if (hasContextualClock)
      SET_OP_ATTR(HasContextualClock, builder.getBoolAttr(true));
    else
      addDefaultClocking<Op>(attrs, getCurrentScope());
    if (proceduralAssertionsStartingOnCurrentClock.contains(&node))
      SET_OP_ATTR(StartsOnCurrentClock, builder.getBoolAttr(true));
    SET_OP_ATTR(
        HasDefaultDisable,
        builder.getBoolAttr(getAssertionDefaultDisable(node) != nullptr));
  } else if constexpr (std::same_as<T,
                                    slang::ast::ProceduralCheckerStatement>) {
    SmallVector<Attribute> instanceSymbols;
    SmallVector<Attribute> instancePaths;
    SmallVector<const slang::ast::Symbol *> instances;
    instanceSymbols.reserve(node.instances.size());
    instancePaths.reserve(node.instances.size());
    instances.reserve(node.instances.size());
    for (const slang::ast::Symbol *instance : node.instances) {
      instanceSymbols.push_back(getSemanticSymbolReference(*instance));
      instancePaths.push_back(builder.getStringAttr(getSymbolPath(*instance)));
      instances.push_back(instance);
    }
    // IEEE 1800-2023 17.3: a procedural instance's static assertions take the
    // clock of this context, as they are placed here. The child holds it, and
    // the attribute says that a matching assertion clock starts on this tick.
    if (!currentProcedures.empty())
      if (const slang::analysis::AnalyzedProcedure *procedure =
              getAnalyzedProcedure(*currentProcedures.back()))
        if (const slang::ast::TimingControl *clock =
                procedure->getInferredClock()) {
          const slang::analysis::SensitivityList &sensitivity =
              procedure->getSensitivityList();
          if (sensitivity.kind ==
                  slang::analysis::SensitivityList::Kind::Explicit &&
              sensitivity.timingControl &&
              (sensitivity.timingControl == clock ||
               sensitivity.timingControl->isEquivalentTo(*clock)))
            attrs.set("starts_on_current_clock", builder.getUnitAttr());
        }
    SET_OP_ATTR(InstanceCount,
                builder.getI64IntegerAttr(node.instances.size()));
    SET_OP_ATTR(InstanceSymbols, builder.getArrayAttr(instanceSymbols));
    SET_OP_ATTR(InstancePaths, builder.getArrayAttr(instancePaths));
    currentPendingReferenceArrays.push_back(
        {std::move(instances), Op::getInstanceSymbolsAttrName(operationName)});
  } else if constexpr (std::same_as<T, slang::ast::ProceduralAssignStatement>) {
    SET_OP_ATTR(IsForce, builder.getBoolAttr(node.isForce));
  } else if constexpr (std::same_as<T,
                                    slang::ast::ProceduralDeassignStatement>) {
    SET_OP_ATTR(IsRelease, builder.getBoolAttr(node.isRelease));
  } else if constexpr (std::same_as<T, slang::ast::Delay3Control>) {
    int64_t delayCount = node.expr3 ? 3 : node.expr2 ? 2 : 1;
    SET_OP_ATTR(DelayCount, builder.getI64IntegerAttr(delayCount));
  } else if constexpr (std::same_as<T, slang::ast::CycleDelayControl>) {
    if (const slang::ast::Scope *scope = getCurrentScope();
        scope && !synchronousDriveCycles.contains(&node))
      if (const slang::ast::Symbol *clocking =
              compilation.getDefaultClocking(*scope))
        addStaticClockingEventDescriptor(
            attrs, clocking->as<slang::ast::ClockingBlockSymbol>());
  } else if constexpr (std::same_as<T, slang::ast::SignalEventControl>) {
    SET_OP_ATTR(EdgeKind, slangir::EdgeKindAttr::get(builder.getContext(),
                                                     convertEnum(node.edge)));
    SET_OP_ATTR(HasIff, builder.getBoolAttr(node.iffCondition != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::EventListControl>) {
    SET_OP_ATTR(EventCount, builder.getI64IntegerAttr(node.events.size()));
  } else if constexpr (std::same_as<T, slang::ast::BlockEventListControl>) {
    SmallVector<Attribute> eventKinds;
    for (const auto &event : node.events)
      eventKinds.push_back(slangir::CoverageBlockEventKindAttr::get(
          builder.getContext(), event.isBegin
                                    ? slangir::CoverageBlockEventKind::Begin
                                    : slangir::CoverageBlockEventKind::End));
    SET_OP_ATTR(EventKinds, builder.getArrayAttr(eventKinds));
  }

  if constexpr (std::derived_from<T, slang::ast::BinsSelectExpr>) {
    const slang::ast::CoverCrossSymbol *cross = getCurrentCoverCross();
    if (!cross) {
      emitError(sourceLocation(getSourceRange(node).start()))
          << "coverage bin selector has no enclosing cross";
      sawInvalidNode = true;
    } else {
      attrs.set(Op::getEnclosingCrossSymbolAttrName(operationName),
                getSemanticSymbolReference(*cross));
      currentPendingReferences.push_back(
          {cross, Op::getEnclosingCrossSymbolAttrName(operationName)});
    }
  }
  if constexpr (std::same_as<T, slang::ast::ConditionBinsSelectExpr>) {
    SET_OP_ATTR(TargetSymbol, getSemanticSymbolReference(node.target));
    currentPendingReferences.push_back(
        {&node.target, Op::getTargetSymbolAttrName(operationName)});
    SET_OP_ATTR(IntersectCount,
                builder.getI64IntegerAttr(node.intersects.size()));
  } else if constexpr (std::same_as<T, slang::ast::UnaryBinsSelectExpr>) {
    SET_OP_ATTR(OperatorKind,
                slangir::CoverageSelectUnaryOperatorAttr::get(
                    builder.getContext(),
                    slangir::CoverageSelectUnaryOperator::Negation));
  } else if constexpr (std::same_as<T, slang::ast::BinaryBinsSelectExpr>) {
    SET_OP_ATTR(OperatorKind,
                slangir::CoverageSelectBinaryOperatorAttr::get(
                    builder.getContext(),
                    node.op == slang::ast::BinaryBinsSelectExpr::And
                        ? slangir::CoverageSelectBinaryOperator::And
                        : slangir::CoverageSelectBinaryOperator::Or));
  } else if constexpr (std::same_as<T, slang::ast::SetExprBinsSelectExpr> ||
                       std::same_as<T, slang::ast::BinSelectWithFilterExpr>) {
    SET_OP_ATTR(HasMatches, builder.getBoolAttr(node.matchesExpr != nullptr));
  }

  if constexpr (std::same_as<T, slang::ast::ConstraintList>) {
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.list.size()));
  } else if constexpr (std::same_as<T, slang::ast::ExpressionConstraint>) {
    SET_OP_ATTR(IsSoft, builder.getBoolAttr(node.isSoft));
  } else if constexpr (std::same_as<T, slang::ast::ConditionalConstraint>) {
    SET_OP_ATTR(HasElse, builder.getBoolAttr(node.elseBody != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::UniquenessConstraint>) {
    SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.items.size()));
  } else if constexpr (std::same_as<T, slang::ast::SolveBeforeConstraint>) {
    SET_OP_ATTR(SolveCount, builder.getI64IntegerAttr(node.solve.size()));
    SET_OP_ATTR(AfterCount, builder.getI64IntegerAttr(node.after.size()));
  } else if constexpr (std::same_as<T, slang::ast::ForeachConstraint> ||
                       std::same_as<T, slang::ast::ForeachLoopStatement>) {
    SmallVector<Attribute> dimensions;
    for (const auto &dimension : node.loopDims) {
      NamedAttrList attributes;
      attributes.set(foreach_metadata::hasStaticRange,
                     builder.getBoolAttr(dimension.range.has_value()));
      if (dimension.range) {
        attributes.set(foreach_metadata::left,
                       builder.getI64IntegerAttr(dimension.range->left));
        attributes.set(foreach_metadata::right,
                       builder.getI64IntegerAttr(dimension.range->right));
      }
      attributes.set(foreach_metadata::hasIterator,
                     builder.getBoolAttr(dimension.loopVar != nullptr));
      if (dimension.loopVar) {
        attributes.set(foreach_metadata::iteratorSymbol,
                       getSemanticSymbolReference(*dimension.loopVar));
        currentPendingReferences.push_back(
            {dimension.loopVar, builder.getStringAttr("loop_dimensions"),
             dimensions.size()});
        attributes.set(
            foreach_metadata::iteratorPath,
            builder.getStringAttr(getSymbolPath(*dimension.loopVar)));
        if (std::optional<Type> iteratorType =
                getSemanticType(*dimension.loopVar))
          attributes.set(foreach_metadata::iteratorType,
                         TypeAttr::get(*iteratorType));
      }
      dimensions.push_back(
          DictionaryAttr::get(builder.getContext(), attributes));
    }
    SET_OP_ATTR(LoopDimensions, builder.getArrayAttr(dimensions));
  }

  if constexpr (std::same_as<T, slang::ast::AssertionInstanceExpression>) {
    addAssertionInstanceAttributes(node, attrs, operationName);
  } else if constexpr (std::same_as<T, slang::ast::SimpleAssertionExpr>) {
    SET_OP_ATTR(IsNull, builder.getBoolAttr(node.isNullExpr));
    addRepetition<Op>(attrs, node.repetition,
                      lexicalAssertionTiming
                          ? lexicalAssertionTiming->ranges.lookup(&node)
                          : ArrayAttr{});
  } else if constexpr (std::same_as<T, slang::ast::SequenceConcatExpr>) {
    SmallVector<Attribute> delays;
    ArrayRef<ArrayAttr> lexicalBounds;
    if (lexicalAssertionTiming) {
      auto found = lexicalAssertionTiming->delays.find(&node);
      if (found != lexicalAssertionTiming->delays.end())
        lexicalBounds = found->second.bounds;
    }
    for (auto [index, element] : llvm::enumerate(node.elements)) {
      NamedAttrList delay;
      if (!lexicalBounds.empty() && lexicalBounds[index]) {
        delay.set("lexical_bounds", lexicalBounds[index]);
      } else {
        delay.set("min", builder.getI64IntegerAttr(element.delay.min));
        delay.set("is_unbounded", builder.getBoolAttr(!element.delay.max));
        if (element.delay.max)
          delay.set("max", builder.getI64IntegerAttr(*element.delay.max));
      }
      if (std::optional<TypeAttr> range = sourceRangeAttr(element.delayRange))
        delay.set("source_range", *range);
      delays.push_back(DictionaryAttr::get(builder.getContext(), delay));
    }
    SET_OP_ATTR(Delays, builder.getArrayAttr(delays));
  } else if constexpr (std::same_as<T, slang::ast::ClockingAssertionExpr>) {
    if (isSequenceInParentheses(node.syntax))
      attrs.set("clock_ends_at_parenthesis", builder.getUnitAttr());
  } else if constexpr (std::same_as<T, slang::ast::SequenceWithMatchExpr>) {
    SET_OP_ATTR(MatchItemCount,
                builder.getI64IntegerAttr(node.matchItems.size()));
    addRepetition<Op>(attrs, node.repetition,
                      lexicalAssertionTiming
                          ? lexicalAssertionTiming->ranges.lookup(&node)
                          : ArrayAttr{});
  } else if constexpr (std::same_as<T, slang::ast::UnaryAssertionExpr>) {
    SET_OP_ATTR(OperatorKind, slangir::AssertionUnaryOperatorAttr::get(
                                  builder.getContext(), convertEnum(node.op)));
    SET_OP_ATTR(HasRange, builder.getBoolAttr(node.range.has_value()));
    auto lexicalBounds = lexicalAssertionTiming
                             ? lexicalAssertionTiming->ranges.lookup(&node)
                             : ArrayAttr{};
    SET_OP_ATTR(
        RangeIsUnbounded,
        builder.getBoolAttr(!lexicalBounds && node.range && !node.range->max));
    if (lexicalBounds)
      SET_OP_ATTR(LexicalBounds, lexicalBounds);
    else if (node.range)
      addSequenceRange<Op>(attrs, *node.range);
  } else if constexpr (std::same_as<T, slang::ast::BinaryAssertionExpr>) {
    // IEEE 1800-2023 16.12.22 b), c): the antecedent of |-> shall be
    // nondegenerate and the antecedent of |=> shall admit at least one match.
    // A match is any word over the F.5 alphabet, whose letter T satisfies
    // every Boolean expression, so an always-false Boolean such as a disabled
    // parameter still admits one (F.5.2). Only a sequence no word satisfies,
    // such as an intersect of different lengths, breaks these rules. Slang
    // warns about both kinds, so the error is raised here.
    bool overlapped =
        node.op == slang::ast::BinaryAssertionOperator::OverlappedImplication;
    if (!lexicalAssertionScope &&
        (overlapped ||
         node.op ==
             slang::ast::BinaryAssertionOperator::NonOverlappedImplication)) {
      auto nondegeneracy = node.left.checkNondegeneracy();
      if (nondegeneracy.status.has(
              slang::ast::NondegeneracyStatus::AdmitsNoMatch) &&
          !nondegeneracy.isAlwaysFalse) {
        slang::SourceLocation where =
            node.left.syntax ? node.left.syntax->sourceRange().start()
                             : node.opRange.start();
        emitError(sourceLocation(where))
            << "IEEE 1800-2023 16.12.22: the antecedent of "
            << (overlapped ? "an overlapping implication must be nondegenerate"
                           : "a nonoverlapping implication must admit at "
                             "least one match");
        sawInvalidNode = true;
      }
    }
    SET_OP_ATTR(OperatorKind, slangir::AssertionBinaryOperatorAttr::get(
                                  builder.getContext(), convertEnum(node.op)));
    if (std::optional<TypeAttr> range = sourceRangeAttr(node.opRange))
      SET_OP_ATTR(OperatorRange, *range);
  } else if constexpr (std::same_as<T, slang::ast::FirstMatchAssertionExpr>) {
    SET_OP_ATTR(MatchItemCount,
                builder.getI64IntegerAttr(node.matchItems.size()));
  } else if constexpr (std::same_as<T, slang::ast::StrongWeakAssertionExpr>) {
    auto strength = node.strength == slang::ast::StrongWeakAssertionExpr::Strong
                        ? slangir::AssertionStrength::Strong
                        : slangir::AssertionStrength::Weak;
    SET_OP_ATTR(Strength, slangir::AssertionStrengthAttr::get(
                              builder.getContext(), strength));
  } else if constexpr (std::same_as<T, slang::ast::AbortAssertionExpr>) {
    auto action = node.action == slang::ast::AbortAssertionExpr::Accept
                      ? slangir::AssertionAbortAction::Accept
                      : slangir::AssertionAbortAction::Reject;
    SET_OP_ATTR(Action, slangir::AssertionAbortActionAttr::get(
                            builder.getContext(), action));
    SET_OP_ATTR(IsSynchronous, builder.getBoolAttr(node.isSync));
  } else if constexpr (std::same_as<T, slang::ast::ConditionalAssertionExpr>) {
    SET_OP_ATTR(HasElse, builder.getBoolAttr(node.elseExpr != nullptr));
  } else if constexpr (std::same_as<T, slang::ast::CaseAssertionExpr>) {
    SmallVector<Attribute> groupSizes;
    for (const auto &item : node.items)
      groupSizes.push_back(builder.getI64IntegerAttr(item.expressions.size()));
    SET_OP_ATTR(ItemGroupSizes, builder.getArrayAttr(groupSizes));
    SET_OP_ATTR(HasDefault, builder.getBoolAttr(node.defaultCase != nullptr));
  }
#undef SET_OP_ATTR
}

const slang::ast::CoverCrossSymbol *
SlangASTImporter::getCurrentCoverCross() const {
  for (const slang::ast::Scope *scope : llvm::reverse(currentScopes))
    if (scope->asSymbol().kind == slang::ast::SymbolKind::CoverCross)
      return &scope->asSymbol().as<slang::ast::CoverCrossSymbol>();
  return nullptr;
}

void SlangASTImporter::importCoverageOption(
    const slang::ast::CoverageOptionSetter &setter,
    const slang::ast::Symbol &owner,
    slangir::CoverageOptionOwnerKind ownerKind) {
  std::optional<slangir::CoverageOptionKind> optionKind =
      convertCoverageOptionName(setter.getName());
  const auto *assignment =
      setter.getExpression().as_if<slang::ast::AssignmentExpression>();
  if (!optionKind || !assignment) {
    emitError(sourceLocation(getSourceRange(setter.getExpression()).start()))
        << "cannot retain malformed coverage option setter '"
        << setter.getName() << "'";
    sawInvalidNode = true;
    return;
  }

  NamedAttrList attrs;
  OperationName operationName(slangir::CoverageOptionOp::getOperationName(),
                              builder.getContext());
  attrs.set(slangir::CoverageOptionOp::getNodeIdAttrName(operationName),
            builder.getI64IntegerAttr(nextNodeId++));
  slang::SourceRange range = getSourceRange(*assignment);
  if (std::optional<TypeAttr> expanded = sourceRangeAttr(range))
    attrs.set(slangir::CoverageOptionOp::getSourceRangeAttrName(operationName),
              *expanded);
  if (std::optional<TypeAttr> original =
          sourceRangeAttr(range, /*useOriginalLocations=*/true))
    attrs.set(slangir::CoverageOptionOp::getOriginalSourceRangeAttrName(
                  operationName),
              *original);
  if (ArrayAttr macroStack = macroExpansionStack(range.start());
      !macroStack.empty())
    attrs.set(slangir::CoverageOptionOp::getMacroExpansionStackAttrName(
                  operationName),
              macroStack);
  attrs.set(slangir::CoverageOptionOp::getOwnerKindAttrName(operationName),
            slangir::CoverageOptionOwnerKindAttr::get(builder.getContext(),
                                                      ownerKind));
  attrs.set(slangir::CoverageOptionOp::getScopeKindAttrName(operationName),
            slangir::CoverageOptionScopeKindAttr::get(
                builder.getContext(),
                setter.isTypeOption()
                    ? slangir::CoverageOptionScopeKind::Type
                    : slangir::CoverageOptionScopeKind::Instance));
  attrs.set(
      slangir::CoverageOptionOp::getOptionKindAttrName(operationName),
      slangir::CoverageOptionKindAttr::get(builder.getContext(), *optionKind));
  attrs.set(slangir::CoverageOptionOp::getOwnerSymbolAttrName(operationName),
            getSemanticSymbolReference(owner));

  // Type option definitions are constant expressions (19.7.1). Retain the
  // elaborator's value even for real and string expressions so preparation
  // can initialize the implicit static struct without executing the source
  // expression, or reevaluating a constant function at each new().
  if (setter.isTypeOption())
    if (const auto *constant = assignment->right().getConstant())
      attrs.set(cov::TypeOptionConstant::getNameStr(),
                builder.getStringAttr(constant->isReal()
                                          ? formatReal(constant->real())
                                          : formatConstant(*constant)));

  auto operation = slangir::CoverageOptionOp::create(
      builder, sourceLocation(range.start()), TypeRange{}, ValueRange{},
      attrs.getAttrs());
  operation.getBody().emplaceBlock();
  pendingReferences.push_back(
      {operation, &owner,
       slangir::CoverageOptionOp::getOwnerSymbolAttrName(operationName)});
  OpBuilder::InsertionGuard guard(builder);
  builder.setInsertionPointToStart(&operation.getBody().front());
  assignment->right().visit(*this);
}

const slang::ast::MethodPrototypeSymbol *SlangASTImporter::findModportPrototype(
    const slang::ast::CallExpression &call,
    const slang::ast::SubroutineSymbol &subroutine) const {
  const slang::ast::ModportSymbol *modport = nullptr;
  if (call.thisClass()) {
    if (const auto *virtualType =
            call.thisClass()
                ->type->getCanonicalType()
                .as_if<slang::ast::VirtualInterfaceType>())
      modport = virtualType->modport;
  } else if (call.syntax) {
    const slang::syntax::SyntaxNode *name = call.syntax;
    if (const auto *invocation =
            name->as_if<slang::syntax::InvocationExpressionSyntax>())
      name = invocation->left;
    const auto *scoped = name->as_if<slang::syntax::ScopedNameSyntax>();
    std::string_view portName;
    if (scoped) {
      if (const auto *left =
              scoped->left->as_if<slang::syntax::IdentifierNameSyntax>())
        portName = left->identifier.valueText();
      else if (const auto *selected =
                   scoped->left
                       ->as_if<slang::syntax::IdentifierSelectNameSyntax>())
        portName = selected->identifier.valueText();
    }
    if (!portName.empty() && !currentScopes.empty())
      if (const slang::ast::Symbol *port =
              slang::ast::Lookup::unqualified(*currentScopes.back(), portName))
        if (const auto *interfacePort =
                port->as_if<slang::ast::InterfacePortSymbol>())
          modport = interfacePort->getConnection().second;
  }
  if (!modport)
    return nullptr;
  // Scope::find would forward a prototype to its subroutine as well.
  for (const auto &prototype :
       modport->membersOfType<slang::ast::MethodPrototypeSymbol>())
    if (prototype.name == subroutine.name)
      return &prototype;
  return nullptr;
}

const slang::ast::CallExpression *
SlangASTImporter::withModportPrototypeDefaults(
    const slang::ast::CallExpression &call) {
  const auto *subroutine =
      std::get_if<const slang::ast::SubroutineSymbol *>(&call.subroutine);
  if (!subroutine)
    return nullptr;
  const slang::ast::MethodPrototypeSymbol *prototype =
      findModportPrototype(call, **subroutine);
  if (!prototype)
    return nullptr;
  auto formals = (*subroutine)->getArguments();
  auto overrides = prototype->getArguments();
  if (formals.size() != overrides.size() ||
      formals.size() != call.arguments().size())
    return nullptr;
  SmallVector<const slang::ast::Expression *> arguments(
      call.arguments().begin(), call.arguments().end());
  bool rebound = false;
  for (auto [index, argument] : llvm::enumerate(arguments)) {
    const slang::ast::Expression *replacement =
        overrides[index]->getDefaultValue();
    if (!replacement || argument != formals[index]->getDefaultValue())
      continue;
    argument = replacement;
    modportDefaultArguments.insert(replacement);
    rebound = true;
  }
  if (!rebound)
    return nullptr;
  auto &stored = modportCallArguments.emplace_back(std::move(arguments));
  auto &result = modportCalls.emplace_back(
      call.subroutine, *call.type, call.thisClass(),
      std::span<const slang::ast::Expression *>(stored.data(), stored.size()),
      slang::ast::LookupLocation::max, call.sourceRange);
  result.syntax = call.syntax;
  return &result;
}

void SlangASTImporter::appendVPIAttributes(
    std::span<const slang::ast::AttributeSymbol *const> source,
    SmallVectorImpl<Attribute> &result, bool onDefinition) {
  for (const auto *attribute : source) {
    const auto &value = attribute->getValue();
    Type type;
    if (value.isInteger()) {
      const auto &integer = value.integer();
      auto *syntax = attribute->getSyntax();
      const auto *spec =
          syntax ? syntax->as_if<slang::syntax::AttributeSpecSyntax>()
                 : nullptr;
      bool defaultValue = spec && !spec->value;
      type = slangir::IntegralType::get(
          builder.getContext(), integer.getBitWidth(), integer.isSigned(),
          integer.hasUnknown(), integer.getBitWidth() - 1, 0,
          defaultValue ? slangir::IntegralFlavor::Bit
                       : slangir::IntegralFlavor::Generic);
    } else if (value.isReal())
      type = slangir::RealType::get(builder.getContext());
    else if (value.isShortReal())
      type = slangir::ShortRealType::get(builder.getContext());
    else if (value.isString())
      type = slangir::StringType::get(builder.getContext());
    if (!type)
      continue;
    NamedAttrList fields;
    fields.set("name", builder.getStringAttr(attribute->name));
    fields.set("type", TypeAttr::get(type));
    fields.set("value", builder.getStringAttr(formatConstant(value)));
    fields.set("location", LocationAttr(sourceLocation(attribute->location)));
    if (onDefinition)
      fields.set("on_definition", builder.getUnitAttr());
    result.push_back(fields.getDictionary(builder.getContext()));
  }
}

template <typename Op, typename Node>
void SlangASTImporter::importNode(const Node &node,
                                  bool assertionLocalDeclaration) {
  using BareNode = std::remove_cvref_t<Node>;
  if constexpr (std::same_as<BareNode, slang::ast::CallExpression>) {
    if (const slang::ast::CallExpression *rebound =
            withModportPrototypeDefaults(node)) {
      importNode<Op>(*rebound);
      return;
    }
  }
  if constexpr (std::same_as<BareNode, slang::ast::TransparentMemberSymbol>) {
    // Enum members are injected into the surrounding lexical scope through
    // transparent wrappers. Import the real declaration there, preserving its
    // exact type identity and value instead of an empty wrapper.
    if (const auto *value =
            node.wrapped.template as_if<slang::ast::EnumValueSymbol>()) {
      importNode<slangir::EnumValueSymbolOp>(*value);
      return;
    }
  }
  if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
    if (emittedSymbolPaths.contains(&node))
      return;
  }
  // A modport that imports a task or function of its own interface refers to
  // that member (IEEE 1800-2023 25.7), which may be declared after the modport
  // and is imported where it is declared.
  if constexpr (std::same_as<BareNode, slang::ast::SubroutineSymbol>) {
    ArrayRef<const slang::ast::Scope *> scopes = currentScopes;
    if (scopes.size() >= 2 &&
        scopes.back()->asSymbol().kind ==
            slang::ast::SymbolKind::MethodPrototype &&
        scopes.drop_back().back()->asSymbol().kind ==
            slang::ast::SymbolKind::Modport &&
        node.getParentScope() ==
            scopes.drop_back().back()->asSymbol().getParentScope())
      return;
  }
  int64_t id = nextNodeId++;
  NamedAttrList attrs;
  OperationName operationName(Op::getOperationName(), builder.getContext());
#define SET_OP_ATTR(Name, Value)                                               \
  attrs.set(Op::get##Name##AttrName(operationName), (Value))
  SET_OP_ATTR(NodeId, builder.getI64IntegerAttr(id));

  slang::SourceRange range = getSourceRange(node);
  if constexpr (std::same_as<BareNode, slang::ast::ElementSelectExpression>) {
    indexExpressions.insert(&node.selector());
    if (!node.selector().getConstant() &&
        node.selector().kind != slang::ast::ExpressionKind::IntegerLiteral)
      selectIndices.insert(&node.selector());
    if (node.value().type->isAssociativeArray()) {
      // Each subscript ends at its own ']'. Slang gives each expansion
      // a separate buffer and reuses it when elaborating another instance
      // or specialization. The displayed location can be the same for
      // several of these reads (7.8.6).
      auto end = range.end();
      auto key = std::make_pair(end.buffer().getId(), end.offset());
      auto site = assocReadSites.try_emplace(key, assocReadSites.size() + 1);
      attrs.append(sim::named<sim::metadata::AssocReadSite>(
          builder.getI32IntegerAttr(site.first->second)));
    }
  }
  if constexpr (std::same_as<BareNode, slang::ast::RangeSelectExpression>) {
    indexExpressions.insert({&node.left(), &node.right()});
    if (!node.left().getConstant() &&
        node.getSelectionKind() != slang::ast::RangeSelectionKind::Simple)
      selectIndices.insert(&node.left());
  }
  if constexpr (std::same_as<
                    BareNode,
                    slang::ast::StructuredAssignmentPatternExpression>) {
    for (const auto &setter : node.indexSetters)
      indexExpressions.insert(setter.index);
  }
  if constexpr (std::same_as<BareNode, slang::ast::CallExpression>) {
    if (node.isSystemCall() && node.arguments().size() >= 2) {
      const slang::ast::Type &receiver =
          node.arguments()[0]->type->getCanonicalType();
      std::string_view name = node.getSubroutineName();
      if (receiver.isAssociativeArray() &&
          (name == "exists" || name == "delete")) {
        indexExpressions.insert(node.arguments()[1]);
      } else if (receiver.isQueue() && (name == "delete" || name == "insert")) {
        indexExpressions.insert(node.arguments()[1]);
      } else if (receiver.isString()) {
        if (name == "getc" || name == "putc") {
          indexExpressions.insert(node.arguments()[1]);
        } else if (name == "substr") {
          indexExpressions.insert(node.arguments()[1]);
          if (node.arguments().size() >= 3)
            indexExpressions.insert(node.arguments()[2]);
        }
      }
    }
  }
  if constexpr (std::same_as<BareNode, slang::ast::SequenceConcatExpr>) {
    if (!range.start().valid() && lexicalAssertionTiming) {
      auto found = lexicalAssertionTiming->delays.find(&node);
      if (found != lexicalAssertionTiming->delays.end())
        range = found->second.source;
    }
  }
  Location location = sourceLocation(range.start());
  if (range.start().valid() && !isCompilerOwned(range.start())) {
    if (std::optional<TypeAttr> expandedRange = sourceRangeAttr(range))
      SET_OP_ATTR(SourceRange, *expandedRange);
    if (std::optional<TypeAttr> originalRange =
            sourceRangeAttr(range, /*useOriginalLocations=*/true))
      SET_OP_ATTR(OriginalSourceRange, *originalRange);
    if (ArrayAttr macroStack = macroExpansionStack(range.start());
        !macroStack.empty())
      SET_OP_ATTR(MacroExpansionStack, macroStack);

    auto expanded = sourceManager.getFullyExpandedLoc(range.start());
    if (expanded.valid() && sourceManager.isFileLoc(expanded)) {
      SET_OP_ATTR(SourceFile,
                  builder.getStringAttr(sourceManager.getFileName(expanded)));
    }
    auto end = sourceManager.getFullyExpandedLoc(range.end());
    if (end.valid() && sourceManager.isFileLoc(end)) {
      SET_OP_ATTR(SourceEndLine, builder.getI64IntegerAttr(static_cast<int64_t>(
                                     sourceManager.getLineNumber(end))));
      SET_OP_ATTR(SourceEndColumn,
                  builder.getI64IntegerAttr(
                      static_cast<int64_t>(getColumnNumber(end))));
    }
    if (sourceManager.isMacroLoc(range.start())) {
      std::string_view macroName = sourceManager.getMacroName(range.start());
      if (!macroName.empty())
        SET_OP_ATTR(MacroName, builder.getStringAttr(macroName));
    }
  }

  if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
    StringAttr symbolName = getInternalSymbolName(node);
    SET_OP_ATTR(SymName, symbolName);
    if (!node.name.empty())
      SET_OP_ATTR(Name, builder.getStringAttr(node.name));
    SymbolPath path = getSymbolPaths(node);
    SET_OP_ATTR(HierarchicalName, builder.getStringAttr(path.compiler));
    if (path.authored != path.compiler)
      SET_OP_ATTR(DisplayHierarchicalName,
                  builder.getStringAttr(path.authored));
  }
  if constexpr (std::derived_from<Node, slang::ast::Symbol> ||
                std::derived_from<Node, slang::ast::Statement>) {
    // Preserve semantic attribute values on their actual owner. UPF model
    // attributes and instance overlays have different precedence; do not
    // recover them from source text or copy them onto inferred registers.
    NamedAttrList powerAttributes;
    auto authoredAttributes = compilation.getAttributes(node);
    for (const auto *attribute : authoredAttributes)
      if (enableUPF || attribute->name == "UPF_retention" ||
          attribute->name == "UPF_is_hard_macro" ||
          attribute->name == "UPF_is_soft_macro") {
        // A string literal in an untyped constant expression can be a
        // packed integral value. Reuse Slang's LRM 6.16 string conversion.
        const auto &constant = attribute->getValue();
        auto value = constant.hasUnknown() ? slang::ConstantValue{}
                                           : constant.convertToStr();
        bool predefined = attribute->name == "UPF_retention" ||
                          attribute->name == "UPF_simstate_behavior" ||
                          attribute->name == "UPF_is_hard_macro" ||
                          attribute->name == "UPF_is_soft_macro" ||
                          attribute->name == "UPF_is_power_aware_model" ||
                          attribute->name == "UPF_switch_cell_type";
        powerAttributes.set(
            attribute->name,
            value.isString() ? Attribute(builder.getStringAttr(value.str()))
            : predefined
                ? Attribute(builder.getUnitAttr())
                : Attribute(builder.getStringAttr(formatConstant(constant))));
      }
    if (!powerAttributes.empty())
      attrs.set("hdl_power_attributes",
                powerAttributes.getDictionary(builder.getContext()));
    // IEEE 1800-2023 5.12 and 37.83. Definition attributes are visible
    // through the elaborated instance, separately from its own attributes.
    SmallVector<Attribute> vpiAttributes;
    if constexpr (!std::same_as<BareNode, slang::ast::DefinitionSymbol>)
      appendVPIAttributes(authoredAttributes, vpiAttributes);
    if constexpr (std::same_as<BareNode, slang::ast::InstanceSymbol>)
      appendVPIAttributes(compilation.getAttributes(node.getDefinition()),
                          vpiAttributes, /*onDefinition=*/true);
    if (!vpiAttributes.empty())
      attrs.set("hdl_vpi_attributes", builder.getArrayAttr(vpiAttributes));
  } else if constexpr (std::derived_from<Node, slang::ast::Expression>) {
    SmallVector<Attribute> vpiAttributes;
    appendVPIAttributes(compilation.getAttributes(node), vpiAttributes);
    if (!vpiAttributes.empty())
      attrs.set("hdl_vpi_attributes", builder.getArrayAttr(vpiAttributes));
  }

  if (std::optional<Type> type = getSemanticType(node)) {
    if constexpr (requires { Op::getSemanticTypeAttrName(operationName); }) {
      SET_OP_ATTR(SemanticType, TypeAttr::get(*type));
    } else {
      llvm_unreachable(
          "semantic type produced for an operation without a type field");
    }
    if (const slang::ast::Type *source = getUncanonicalizedSemanticType(node)) {
      diagnoseUntaggedUnionStrings(*source);
      if (ArrayAttr layers = getVPITypedefLayers(*source))
        attrs.set("vpi_typedef_layers", layers);
    }
    if constexpr (std::derived_from<Node, slang::ast::Symbol>)
      if (node.kind == slang::ast::SymbolKind::Variable ||
          node.kind == slang::ast::SymbolKind::Net ||
          node.kind == slang::ast::SymbolKind::Port)
        if (const auto *source = getUncanonicalizedSemanticType(node))
          appendDeclaredSelections(*source, attrs);
    // A display name is not an enum identity: separate compilation units may
    // each legally declare `$unit::state_t`. Keep enum declaration
    // identity separate from the type-matching rules used by type queries.
    if (const slang::ast::Type *source = getUncanonicalizedSemanticType(node)) {
      const slang::ast::Type &identityType = unwrapTypeAliases(*source);
      bool retainIdentity = identityType.isEnum();
      if constexpr (std::same_as<BareNode, slang::ast::TypeAliasType> ||
                    std::same_as<BareNode, slang::ast::EnumValueSymbol>)
        retainIdentity = true;
      if (retainIdentity) {
        int64_t identity =
            vpiTypeIdentities
                .try_emplace(&identityType, vpiTypeIdentities.size())
                .first->second;
        attrs.set("vpi_source_type_identity",
                  builder.getI64IntegerAttr(identity));
      }
    }
  }
  if constexpr (std::derived_from<Node, slang::ast::Expression>)
    attrs.set("is_signed", builder.getBoolAttr(isEffectivelySigned(node)));
  currentPendingReferences.clear();
  currentPendingReferenceArrays.clear();
  addSpecificAttributes<Op>(node, attrs);
  if constexpr (std::same_as<BareNode, slang::ast::LocalAssertionVarSymbol>)
    if (assertionLocalDeclaration)
      attrs.set("assertion_local_declaration", builder.getUnitAttr());
#undef SET_OP_ATTR

  Op operation = Op::create(builder, location, TypeRange{}, ValueRange{},
                            attrs.getAttrs());
  Block &body = operation.getBody().emplaceBlock();

  if constexpr (std::derived_from<Node, slang::ast::TimingControl>) {
    if (isa_and_nonnull<slangir::ClockingBlockSymbolOp>(
            operation->getParentOp()))
      externalAssertionEvents[&node].block = operation;
    else if (isa_and_nonnull<slangir::ProceduralCheckerStatementOp>(
                 operation->getParentOp()) ||
             (!activeAssertionClock && checkerProcedureClocks.contains(&node)))
      externalAssertionEvents[&node].context = operation;
    if (activeAssertionClock) {
      const auto *clock = activeAssertionClock->event;
      if (&node == clock && !activeAssertionClock->exact) {
        activeAssertionClock->exact = operation;
      } else if (!activeAssertionClock->expanded &&
                 node.kind == slang::ast::TimingControlKind::EventList &&
                 matchesExpandedAssertionClock(node, *clock)) {
        activeAssertionClock->expanded = operation;
      }
    }
  }
  if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
    currentSymbolPath.push_back(getInternalSymbolName(node).getValue().str());
    emittedSymbolPaths.try_emplace(&node, currentSymbolPath);
    emittedSymbolOperations.try_emplace(&node, operation);
    if constexpr (std::same_as<BareNode, slang::ast::ExplicitImportSymbol> ||
                  std::same_as<BareNode, slang::ast::WildcardImportSymbol>)
      if (collectVPIReflection)
        queueImportScope(node);
  }
  for (const PendingReferenceSeed &pending : currentPendingReferences)
    pendingReferences.push_back(
        {operation, pending.target, pending.attributeName, pending.dimension});
  for (PendingReferenceArraySeed &pending : currentPendingReferenceArrays)
    pendingReferenceArrays.push_back(
        {operation, std::move(pending.targets), pending.attributeName});

  OpBuilder::InsertionGuard guard{builder};
  builder.setInsertionPointToStart(&body);
  using T = BareNode;
  if constexpr (std::derived_from<Node, slang::ast::Scope>)
    currentScopes.push_back(&node);
  bool pushedProcedure = false;
  const auto *savedAssertionProcedure = currentAssertionProcedure;
  if constexpr (std::same_as<T, slang::ast::ProceduralBlockSymbol>) {
    currentAssertionProcedure = &node;
    const slang::ast::Scope *scope = getProcedureAnalysisScope(node);
    const auto *checker =
        scope ? scope->asSymbol().as_if<slang::ast::CheckerInstanceBodySymbol>()
              : nullptr;
    // A checker procedure's sensitivity precedes its assertions. Index its
    // selected timing nodes before their import.
    if (checker && checker->isProcedural)
      cacheContextualAssertionClocks(node);
    if (!node.isFromAssertion) {
      currentProcedures.push_back(&node);
      pushedProcedure = true;
    }
  } else if constexpr (std::same_as<T, slang::ast::SubroutineSymbol>) {
    currentProcedures.push_back(&node);
    pushedProcedure = true;
  }
  constexpr bool isAssertionContext =
      std::same_as<T, slang::ast::SequenceSymbol> ||
      std::same_as<T, slang::ast::PropertySymbol> ||
      std::derived_from<T, slang::ast::AssertionExpr>;
  if constexpr (isAssertionContext)
    ++assertionContextDepth;
  if constexpr (std::same_as<T, slang::ast::CovergroupBodySymbol>) {
    const slang::ast::Symbol &owner = node.getParentScope()->asSymbol();
    for (const slang::ast::CoverageOptionSetter &option : node.options)
      importCoverageOption(option, owner,
                           slangir::CoverageOptionOwnerKind::Covergroup);
    for (const slang::ast::Symbol &member : node.members())
      member.visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::CovergroupType>) {
    // Slang exposes the effective inherited sampling event through
    // visitExprs(). Keep inheritance authoritative in base_group instead of
    // cloning the base timing subtree into every derived type.
    const auto *syntax =
        node.getSyntax()
            ? node.getSyntax()
                  ->template as_if<slang::syntax::CovergroupDeclarationSyntax>()
            : nullptr;
    if (syntax && syntax->extends) {
      for (const slang::ast::Symbol &member : node.members())
        member.visit(*this);
    } else {
      this->visitDefault(node);
    }
  } else if constexpr (std::same_as<T, slang::ast::CoverpointSymbol>) {
    node.getCoverageExpr().visit(*this);
    if (const slang::ast::Expression *iff = node.getIffExpr())
      iff->visit(*this);
    for (const slang::ast::CoverageOptionSetter &option : node.options)
      importCoverageOption(option, node,
                           slangir::CoverageOptionOwnerKind::Coverpoint);
    for (const slang::ast::Symbol &member : node.members())
      member.visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::CoverCrossSymbol>) {
    if (const slang::ast::Expression *iff = node.getIffExpr())
      iff->visit(*this);
    for (const slang::ast::CoverageOptionSetter &option : node.options)
      importCoverageOption(option, node,
                           slangir::CoverageOptionOwnerKind::Cross);
    for (const slang::ast::Symbol &member : node.members())
      member.visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::DefParamSymbol>) {
    const auto *target = collectVPIReflection ? node.getTarget() : nullptr;
    if (target) {
      pendingReferences.push_back(
          {operation, target, Op::getTargetAttrName(operationName)});
      const slang::ast::Expression *rhs = &node.getInitializer();
      while (const auto *conversion =
                 rhs->as_if<slang::ast::ConversionExpression>()) {
        if (!conversion->isImplicit())
          break;
        rhs = &conversion->operand();
      }
      rhs->visit(*this);
    }
  } else if constexpr (std::same_as<T, slang::ast::ParameterSymbol> ||
                       std::same_as<T, slang::ast::TypeParameterSymbol>) {
    // A synthetic virtual-interface type lifted out of an uninstantiated scope
    // already carries its folded constant_value; its override initializer was
    // bound in the erased scope and may reference symbols removed at
    // elaboration (IEEE 1800-2023 25.9, 27.5).
    bool skipLiftedOverride = false;
    if constexpr (std::same_as<T, slang::ast::ParameterSymbol>) {
      if (node.isOverridden()) {
        if (const auto *scope = node.getParentScope())
          if (const auto *body = scope->asSymbol()
                                     .template as_if<
                                         slang::ast::InstanceBodySymbol>())
            if (const auto *instance = body->parentInstance;
                instance &&
                getImportParent(*instance) !=
                    instance->getHierarchicalParent())
              skipLiftedOverride = true;
      }
    }
    if (!skipLiftedOverride)
      this->visitDefault(node);
    if (const auto *scope = node.getParentScope())
      importOriginalParameterDefault(node, originalParameterMap(*scope));
  } else if constexpr (std::same_as<T, slang::ast::GenericClassDefSymbol>) {
    if (&sourceClassDefinition(node) == &node)
      importSourceClassMembers(node);
    // Visiting a specialization may cache a nested generic and move the
    // map entries. Keep this iteration independent of that storage.
    SmallVector<const slang::ast::ClassType *> specializations(
        orderedSpecializations(node));
    for (const auto *specialization : specializations)
      specialization->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::ClassType>) {
    if (!node.genericClass && &sourceClassDefinition(node) == &node)
      importSourceClassExtends(node, node);
    this->visitDefault(node);
    if (const auto *baseConstructorCall = node.getBaseConstructorCall())
      baseConstructorCall->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::InstanceBodySymbol>) {
    this->visitDefault(node);
    importSourceParameterActuals(node);
  } else if constexpr (std::same_as<T, slang::ast::InstanceSymbol>) {
    importPortConnections(node);
    node.body.visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::NamedValueExpression> ||
                       std::same_as<T,
                                    slang::ast::HierarchicalValueExpression>) {
    this->visitDefault(node);
    if (node.symbol.kind == slang::ast::SymbolKind::ClockVar) {
      const auto &clockVar =
          node.symbol.template as<slang::ast::ClockVarSymbol>();
      const slang::ast::Expression *source = clockVar.getInitializer();
      if (source && !getDirectClockSignal(*source) &&
          clockVar.direction != slang::ast::ArgumentDirection::Out)
        source->visit(*this);
      const auto &clocking =
          clockVar.getParentScope()
              ->asSymbol()
              .template as<slang::ast::ClockingBlockSymbol>();
      if (const auto *event =
              clocking.getEvent()
                  .template as_if<slang::ast::SignalEventControl>();
          event && event->iffCondition &&
          !requiresClockingEventMonitor(clocking)) {
        event->expr.visit(*this);
        event->iffCondition->visit(*this);
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::BinaryExpression> ||
                       std::same_as<T, slang::ast::CaseStatement>) {
    llvm::SaveAndRestore guard(typeSelector);
    using Ref = slang::ast::TypeReferenceExpression;
    if constexpr (std::same_as<T, slang::ast::BinaryExpression>)
      typeSelector = node.left().template as_if<Ref>();
    else
      typeSelector = node.expr.template as_if<Ref>();
    this->visitDefault(node);
  } else if constexpr (std::same_as<T, slang::ast::MinTypMaxExpression>) {
    // Slang may wrap the active expression with a contextual conversion.
    // Its identity can differ from the authored operand in that slot.
    const slang::ast::Expression *alternatives[] = {&node.min(), &node.typ(),
                                                    &node.max()};
    alternatives[minTypMaxPhase()] = &node.selected();
    for (const auto *alternative : alternatives)
      alternative->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::MemberAccessExpression>) {
    this->visitDefault(node);
    if (node.member.kind == slang::ast::SymbolKind::ClockVar ||
        node.member.kind == slang::ast::SymbolKind::ClockingBlock) {
      const slang::ast::ClockingBlockSymbol *clocking = nullptr;
      if (node.member.kind == slang::ast::SymbolKind::ClockVar) {
        const auto &clockVar =
            node.member.template as<slang::ast::ClockVarSymbol>();
        const slang::ast::Expression *source = clockVar.getInitializer();
        if (source && !getClockingSignal(clockVar, *source) &&
            clockVar.direction != slang::ast::ArgumentDirection::Out)
          source->visit(*this);
        clocking = &clockVar.getParentScope()
                        ->asSymbol()
                        .template as<slang::ast::ClockingBlockSymbol>();
      } else {
        clocking = &node.member.template as<slang::ast::ClockingBlockSymbol>();
      }
      if (const auto *event =
              clocking->getEvent()
                  .template as_if<slang::ast::SignalEventControl>();
          event && event->iffCondition &&
          !requiresClockingEventMonitor(*clocking)) {
        event->expr.visit(*this);
        event->iffCondition->visit(*this);
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::ClockingEventExpression>) {
    if (const auto *clock = samplingClocks.lookup(&node))
      clock->visit(*this);
    else
      this->visitDefault(node);
  } else if constexpr (std::same_as<T, slang::ast::CallExpression>) {
    this->visitDefault(node);
    if (const slang::ast::TimingControl *clock =
            getImplicitSampledFunctionClock(node))
      clock->visit(*this);
    if (node.isSystemCall() && node.getSubroutineName() == "$inferred_disable")
      if (const slang::ast::Expression *disable =
              getInstantiationDefaultDisable())
        disable->visit(*this);
    if (const slang::ast::ClockingBlockSymbol *clocking =
            getGlobalClocking(node)) {
      if (const auto *event =
              clocking->getEvent()
                  .template as_if<slang::ast::SignalEventControl>();
          event && event->iffCondition &&
          !requiresClockingEventMonitor(*clocking)) {
        event->expr.visit(*this);
        event->iffCondition->visit(*this);
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::ArbitrarySymbolExpression>) {
    this->visitDefault(node);
    if (node.symbol &&
        node.symbol->kind == slang::ast::SymbolKind::ClockingBlock) {
      const auto &clocking =
          node.symbol->template as<slang::ast::ClockingBlockSymbol>();
      if (const auto *event =
              clocking.getEvent()
                  .template as_if<slang::ast::SignalEventControl>();
          event && event->iffCondition &&
          !requiresClockingEventMonitor(clocking)) {
        event->expr.visit(*this);
        event->iffCondition->visit(*this);
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::CycleDelayControl>) {
    this->visitDefault(node);
    if (const slang::ast::Scope *scope = getCurrentScope();
        scope && !synchronousDriveCycles.contains(&node))
      if (const slang::ast::Symbol *clocking =
              compilation.getDefaultClocking(*scope))
        if (const auto *event =
                clocking->as<slang::ast::ClockingBlockSymbol>()
                    .getEvent()
                    .template as_if<slang::ast::SignalEventControl>();
            event && event->iffCondition &&
            !requiresClockingEventMonitor(
                clocking->as<slang::ast::ClockingBlockSymbol>())) {
          event->expr.visit(*this);
          event->iffCondition->visit(*this);
        }
  } else if constexpr (std::same_as<T, slang::ast::VariableSymbol>) {
    this->visitDefault(node);
    if (!node.getInitializer()) {
      const slang::ast::Type &type = node.getType().getCanonicalType();
      if (type.kind == slang::ast::SymbolKind::UnpackedStructType)
        for (const slang::ast::FieldSymbol *field :
             type.as<slang::ast::UnpackedStructType>().fields)
          if (const slang::ast::Expression *initializer =
                  field->getInitializer())
            initializer->visit(*this);
    }
  } else if constexpr (std::same_as<T, slang::ast::PrimitiveInstanceSymbol> ||
                       std::same_as<T, slang::ast::InstanceArraySymbol>) {
    this->visitDefault(node);
    if constexpr (std::same_as<T, slang::ast::PrimitiveInstanceSymbol>) {
      if (sim::has<sim::metadata::RuntimePropagationUnitDelay>(operation))
        node.getDelay()->visit(*this);
    }
    if (collectVPIReflection)
      importPrimitiveDelay(node);
  } else if constexpr (std::same_as<T, slang::ast::TimingPathSymbol>) {
    // Slang intentionally treats specify-path expressions as resolved
    // metadata rather than ordinary symbol children. Keep the condition and
    // edge-path data source in semantic IR. The latter is analysis metadata
    // only under Clause 30.4.3 and is never evaluated by simulation.
    this->visitDefault(node);
    if (const slang::ast::Expression *condition = node.getConditionExpr())
      condition->visit(*this);
    if (const slang::ast::Expression *edgeSource = node.getEdgeSourceExpr())
      edgeSource->visit(*this);
    if (collectVPIReflection) {
      // The execution prefix is followed by the authored terminals and
      // delays, independent of the effective, possibly annotated delay tuple.
      for (const slang::ast::Expression *input : node.getInputs())
        input->visit(*this);
      for (const slang::ast::Expression *output : node.getOutputs())
        output->visit(*this);
      for (const slang::ast::Expression *delay : node.getDelays())
        delay->visit(*this);
    }
  } else if constexpr (std::same_as<T, slang::ast::SystemTimingCheckSymbol>) {
    // Slang stores resolved timing-check operands as ordered metadata, not
    // owned symbol children. Visit expression then &&& condition for each
    // formal slot; the aligned Clause 31 attributes above preserve holes
    // and exact boundaries without wrapper operations.
    for (const auto &argument : node.getArguments()) {
      if (argument.expr)
        argument.expr->visit(*this);
      if (argument.condition)
        argument.condition->visit(*this);
    }
  } else if constexpr (std::same_as<T, slang::ast::ClockingBlockSymbol>) {
    this->visitDefault(node);
    if (const auto *delay = node.getDefaultInputSkew().delay)
      delay->visit(*this);
    if (const auto *delay = node.getDefaultOutputSkew().delay)
      delay->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::ClockVarSymbol>) {
    this->visitDefault(node);
    if (node.inputSkew.delay)
      node.inputSkew.delay->visit(*this);
    if (node.outputSkew.delay && node.outputSkew.delay != node.inputSkew.delay)
      node.outputSkew.delay->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::ModportPortSymbol>) {
    // Slang keeps a modport port's resolved connection outside the symbol's
    // ordinary ownership walk. Preserve it in the symbol body so topology
    // analysis can distinguish `.alias(signal)` from an implicit `alias`.
    if (const slang::ast::Expression *connection = node.getConnectionExpr())
      connection->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::AssertionPortSymbol>) {
    if (assertionDefaults && node.defaultValueSyntax &&
        assertionDefaults->symbol == &node.getParentScope()->asSymbol()) {
      slang::ast::ASTContext binding(*node.getParentScope(),
                                     slang::ast::LookupLocation::after(node),
                                     slang::ast::ASTFlags::AssertionDefaultArg);
      bool retained = false;
      if (assertionDefaults->symbol->kind == slang::ast::SymbolKind::LetDecl)
        if (const auto *property =
                node.defaultValueSyntax
                    ->template as_if<slang::syntax::SimplePropertyExprSyntax>())
          if (const auto *sequence = property->expr->template as_if<
                                     slang::syntax::SimpleSequenceExprSyntax>();
              sequence && !sequence->repetition)
            retained = importLetSource(*sequence->expr, binding, true);
      if (!retained) {
        binding.assertionInstance = assertionDefaults;
        slang::ast::AssertionInstanceExpression::ActualArg operand;
        if (slang::ast::AssertionInstanceExpression::checkAssertionArg(
                *node.defaultValueSyntax, node, binding, operand, false))
          std::visit([&](const auto *value) { value->visit(*this); }, operand);
      }
    }
  } else if constexpr (std::same_as<T, slang::ast::LetDeclSymbol>) {
    if (!collectVPIReflection)
      this->visitDefault(node);
    else {
      slang::ast::ASTContext lexical(node, slang::ast::LookupLocation::max);
      slang::ast::AssertionInstanceDetails defaults;
      defaults.symbol = &node;
      defaults.prevContext = &lexical;
      for (const auto *formal : node.ports)
        defaults.argumentMap.emplace(formal, std::make_tuple(nullptr, lexical));
      const auto *previous = assertionDefaults;
      assertionDefaults = &defaults;
      this->visitDefault(node);
      assertionDefaults = previous;
      // With no formals, the bound body is the declaration's exact
      // expression. Binding with defaults would instead expand an instance.
      if (node.ports.empty()) {
        const auto &body =
            slang::ast::AssertionInstanceExpression::makeDefault(node);
        if (!body.bad())
          body.visit(*this);
      } else
        importLetSource(*node.exprSyntax, lexical, false);
    }
  } else if constexpr (std::same_as<T, slang::ast::PropertySymbol> ||
                       std::same_as<T, slang::ast::SequenceSymbol>) {
    // Bind declaration defaults without choosing any actual for their
    // formals. A dependent default must not substitute a call-site value.
    slang::ast::ASTContext lexical(node, slang::ast::LookupLocation::max);
    slang::ast::AssertionInstanceDetails defaults;
    defaults.symbol = &node;
    defaults.prevContext = &lexical;
    using Syntax =
        std::conditional_t<std::same_as<T, slang::ast::SequenceSymbol>,
                           slang::syntax::SequenceDeclarationSyntax,
                           slang::syntax::PropertyDeclarationSyntax>;
    const auto *source = node.getSyntax();
    const auto *syntax = source ? &source->template as<Syntax>() : nullptr;
    bool retainBody = collectVPIReflection && syntax && !node.ports.empty();
    if (retainBody || (syntax && !syntax->variables.empty()) ||
        llvm::any_of(node.ports, [](const auto *formal) {
          return formal->defaultValueSyntax != nullptr;
        }))
      for (const auto *formal : node.ports)
        defaults.argumentMap.emplace(formal, std::make_tuple(nullptr, lexical));
    const auto *previous = assertionDefaults;
    assertionDefaults = &defaults;
    this->visitDefault(node);
    assertionDefaults = previous;
    // IEEE 1800-2023 16.10. Import the written variable declarations
    // without binding their per-attempt initialization expressions.
    if (syntax) {
      auto typeContext = lexical;
      typeContext.assertionInstance = &defaults;
      auto &comp = lexical.getCompilation();
      if (retainBody || !syntax->variables.empty())
        for (const auto *formal : node.ports) {
          const auto &type = formal->declaredType.getType();
          // A type query of a data formal uses its declared type. The
          // proxy has no call-site value and stays outside the inventory.
          if (type.isValidForSequence() || type.isBitstreamType()) {
            auto &proxy =
                slang::ast::LocalAssertionVarSymbol::fromPort(node, *formal);
            defaults.localVars.emplace(proxy.name, &proxy);
          }
        }
      for (const auto *declaration : syntax->variables) {
        const auto &base = comp.getType(*declaration->type, typeContext);
        for (const auto *declarator : declaration->declarators) {
          const auto &type =
              base.isError() || declarator->dimensions.empty()
                  ? base
                  : comp.getType(base, declarator->dimensions, typeContext);
          auto *local =
              comp.template emplace<slang::ast::LocalAssertionVarSymbol>(
                  declarator->name.valueText(), declarator->name.location());
          local->setParent(node);
          local->setSyntax(*declarator);
          local->setAttributes(node, declaration->attributes);
          local->setType(type);
          // Later type queries can name an earlier local, even when
          // its type could not be resolved without an actual argument.
          defaults.localVars.emplace(local->name, local);
          if (type.isError() ||
              (!type.isValidForSequence() && !type.isBitstreamType()))
            continue;
          assertionLocalSources.try_emplace({&node, declarator}, local);
          importNode<slangir::LocalAssertionVarSymbolOp>(*local, true);
        }
      }
      if (collectVPIReflection) {
        if constexpr (std::same_as<T, slang::ast::SequenceSymbol>)
          importLexicalAssertionBody(*syntax->seqExpr, typeContext,
                                     node.ports.empty());
        else
          importLexicalAssertionBody(*syntax->propertySpec, typeContext,
                                     node.ports.empty());
      }
    }
    if (canMakeDefaultAssertionInstance(node))
      slang::ast::AssertionInstanceExpression::makeDefault(node).visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::SimpleAssertionExpr>) {
    auto formal = lexicalAssertionFormals
                      ? lexicalAssertionFormals->lookup(&node)
                      : LexicalAssertionFormal{};
    if (formal.formal)
      importLexicalAssertionFormal(formal);
    else
      this->visitDefault(node);
  } else if constexpr (std::same_as<T, slang::ast::LocalAssertionVarSymbol>) {
    if (!assertionLocalDeclaration)
      this->visitDefault(node);
  } else if constexpr (std::same_as<T,
                                    slang::ast::AssertionInstanceExpression>) {
    if (!node.isRecursiveProperty)
      node.body.visit(*this);
    for (const auto &[formal, actual] : node.arguments) {
      (void)formal;
      std::visit([&](const auto *value) { value->visit(*this); }, actual);
    }
    for (const slang::ast::LocalAssertionVarSymbol *local : node.localVars)
      if (const slang::ast::Expression *initializer = local->getInitializer())
        initializer->visit(*this);
  } else if constexpr (std::same_as<T,
                                    slang::ast::ProceduralCheckerStatement>) {
    if (!currentProcedures.empty())
      if (const slang::analysis::AnalyzedProcedure *procedure =
              getAnalyzedProcedure(*currentProcedures.back()))
        if (const slang::ast::TimingControl *clock =
                procedure->getInferredClock())
          clock->visit(*this);
  } else if constexpr (std::same_as<T,
                                    slang::ast::ConcurrentAssertionStatement>) {
    auto analysis = assertionClocks.lookup(&node);
    ImportedAssertionClock imported{analysis.event};
    auto *savedClock = activeAssertionClock;
    activeAssertionClock = imported.event ? &imported : nullptr;
    if (const slang::ast::Expression *disable =
            getAssertionDefaultDisable(node)) {
      ++assertionContextDepth;
      disable->visit(*this);
      --assertionContextDepth;
    }
    auto contextualClock = contextualAssertionClocks.find(&node);
    if (contextualClock != contextualAssertionClocks.end()) {
      contextualClock->second->visit(*this);
    } else {
      // Keep the resolved default clock event in the executable semantic
      // subtree.  The symbol reference above preserves declaration identity,
      // while this clone makes the event's signal references ordinary frozen
      // code-unit captures.  Explicit assertion clocks still take precedence
      // during monitor compilation.
      if (const slang::ast::Scope *scope = getCurrentScope())
        if (const slang::ast::Symbol *clocking =
                compilation.getDefaultClocking(*scope))
          clocking->as<slang::ast::ClockingBlockSymbol>().getEvent().visit(
              *this);
    }
    this->visitDefault(node);
    activeAssertionClock = savedClock;
    if (imported.event) {
      sim::set<sim::metadata::VpiAssertionClockOrigin>(
          operation, builder.getBoolAttr(analysis.inferred));
      if (analysis.contextual)
        sim::set<sim::metadata::VpiAssertionClockInferred>(
            operation, builder.getBoolAttr(true));
      if (Operation *timing =
              imported.exact ? imported.exact : imported.expanded)
        sim::set<sim::metadata::VpiAssertionClock>(
            operation, timing->getAttrOfType<IntegerAttr>("node_id"));
      else
        deferredAssertionClocks.emplace_back(operation, imported.event);
    }
  } else if constexpr (std::same_as<T, slang::ast::ConstraintBlockSymbol>) {
    // Importing the body placeholder of a prototype would reject the whole
    // compilation as invalid. Leave the body region empty instead and keep
    // the members (the implicit `this` variable); the declaration flags
    // already record that the block is pure or extern, and Prepare rejects
    // such a block only once it reaches an executable randomize().
    if (isBodylessConstraintPrototype(node)) {
      for (const slang::ast::Symbol &member : node.members())
        member.visit(*this);
    } else {
      this->visitDefault(node);
    }
  } else if constexpr (std::same_as<T, slang::ast::RandSeqProductionSymbol>) {
    // Rule blocks and formal arguments are ordinary owned symbols. The
    // production graph itself is lazily elaborated data, so ASTVisitor's
    // default ownership walk cannot see it. Preserve a deterministic flat
    // stream for each rule: optional weight, optional rand-join expression,
    // production items, and optional weight code block. The rule metadata
    // above provides the exact boundaries needed by semantic lowering.
    for (const slang::ast::Symbol &member : node.members())
      member.visit(*this);
    for (const auto &rule : node.getRules()) {
      if (rule.weightExpr)
        rule.weightExpr->visit(*this);
      if (rule.randJoinExpr)
        rule.randJoinExpr->visit(*this);
      for (const auto *production : rule.prods)
        production->visit(*this);
      if (rule.codeBlock)
        rule.codeBlock->visit(*this);
    }
  } else if constexpr (std::same_as<T, slang::ast::BlockEventListControl>) {
    for (const auto &event : node.events)
      if (event.target)
        event.target->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::ProdItem>) {
    node.visitExprs(*this);
  } else if constexpr (std::same_as<T, slang::ast::CodeBlockProd>) {
    if (const slang::ast::Statement *statement = node.block->tryGetStatement())
      statement->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::IfElseProd>) {
    node.expr->visit(*this);
    node.ifItem.visit(*this);
    if (node.elseItem)
      node.elseItem->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::RepeatProd>) {
    node.expr->visit(*this);
    node.item.visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::CaseProd>) {
    node.expr->visit(*this);
    for (const auto &item : node.items) {
      for (const auto *expression : item.expressions)
        expression->visit(*this);
      item.item.visit(*this);
    }
    if (node.defaultItem)
      node.defaultItem->visit(*this);
  } else if constexpr (std::same_as<T, slang::ast::StatementBlockSymbol>) {
    // A randsequence rule's block holds one compiler-generated variable per
    // value-returning production the rule invokes (IEEE 1800-2023 18.17.7).
    // Slang creates them in pointer-hash order, which changes between runs;
    // import them in name order, where the first of them stands, so the
    // output does not.
    const slang::syntax::SyntaxNode *syntax = node.getSyntax();
    if (!syntax || syntax->kind != slang::syntax::SyntaxKind::RsRule) {
      this->visitDefault(node);
    } else {
      auto isResult = [](const slang::ast::Symbol &member) {
        const auto *variable = member.as_if<slang::ast::VariableSymbol>();
        return variable && variable->flags.has(
                               slang::ast::VariableFlags::CompilerGenerated);
      };
      SmallVector<const slang::ast::Symbol *> results;
      for (const slang::ast::Symbol &member : node.members())
        if (isResult(member))
          results.push_back(&member);
      llvm::sort(results, [](const slang::ast::Symbol *lhs,
                             const slang::ast::Symbol *rhs) {
        return lhs->name < rhs->name;
      });
      bool resultsVisited = false;
      for (const slang::ast::Symbol &member : node.members()) {
        if (!isResult(member)) {
          member.visit(*this);
        } else if (!resultsVisited) {
          for (const slang::ast::Symbol *result : results)
            result->visit(*this);
          resultsVisited = true;
        }
      }
    }
  } else {
    this->visitDefault(node);
  }
  if constexpr (isAssertionContext)
    --assertionContextDepth;
  if (pushedProcedure)
    currentProcedures.pop_back();
  if constexpr (std::same_as<T, slang::ast::ProceduralBlockSymbol>)
    currentAssertionProcedure = savedAssertionProcedure;
  if constexpr (std::derived_from<Node, slang::ast::Scope>)
    currentScopes.pop_back();
  if constexpr (std::derived_from<Node, slang::ast::Symbol>)
    currentSymbolPath.pop_back();
}

StringAttr SlangASTImporter::getFoldedIntegerString(const slang::SVInt &value) {
  auto spell = [&] {
    return builder.getStringAttr(value.toString(slang::SVInt::MAX_BITS,
                                                /*exactUnknowns=*/true));
  };
  if (value.getBitWidth() <= 64)
    return spell();
  llvm::SmallString<128> key;
  llvm::raw_svector_ostream os(key);
  os << value.getBitWidth() << ':' << value.isSigned() << ':';
  os.write(reinterpret_cast<const char *>(value.getRawPtr()),
           value.getNumWords() * sizeof(uint64_t));
  auto [entry, inserted] = wideIntegerStrings.try_emplace(key);
  if (inserted)
    entry->second = spell();
  return entry->second;
}

} // namespace talos::frontend
