//===- Frontend.cpp - slang semantic AST to Slang dialect importer -------===//

#include "talos/Frontend/Frontend.h"

#include "SDF.h"

#include "talos/Dialect/ClassPath.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Slang/SlangOps.h"
#include "talos/Reflection/DesignReflection.h"
#include "talos/Reflection/VPIAssertionExpressionSlots.h"
#include "talos/Runtime/TimingPathDelays.h"

#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Verifier.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/FileSystem.h"
#include "llvm/Support/MemoryBuffer.h"
#include "llvm/Support/raw_ostream.h"

#include "slang/analysis/AnalysisManager.h"
#include "slang/analysis/ValueDriver.h"
#include "slang/ast/ASTContext.h"
#include "slang/ast/ASTVisitor.h"
#include "slang/ast/EvalContext.h"
#include "slang/ast/Lookup.h"
#include "slang/ast/SemanticFacts.h"
#include "slang/ast/SystemSubroutine.h"
#include "slang/ast/TypeProvider.h"
#include "slang/ast/expressions/ConversionExpression.h"
#include "slang/ast/expressions/Operator.h"
#include "slang/ast/symbols/PortSymbols.h"
#include "slang/ast/symbols/SubroutineSymbols.h"
#include "slang/ast/symbols/VariableSymbols.h"
#include "slang/ast/types/TypePrinter.h"
#include "slang/diagnostics/DeclarationsDiags.h"
#include "slang/driver/Driver.h"
#include "slang/numeric/Time.h"
#include "slang/syntax/AllSyntax.h"
#include "slang/syntax/SyntaxTree.h"
#include "slang/syntax/SyntaxVisitor.h"
#include "slang/util/OS.h"
#include "slang/util/String.h"
#include "slang/util/VersionInfo.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>
#include <cmath>
#include <concepts>
#include <deque>
#include <filesystem>
#include <functional>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <type_traits>
#include <variant>
#include <vector>

using namespace mlir;

// ASTVisitor dispatches these nested production classes by their unqualified
// names inside RandSeqProductionSymbol. Local aliases let the common inventory
// name both the exact C++ overload and its concrete ODS operation.
namespace slang::ast {
using ProdItem = RandSeqProductionSymbol::ProdItem;
using CodeBlockProd = RandSeqProductionSymbol::CodeBlockProd;
using IfElseProd = RandSeqProductionSymbol::IfElseProd;
using RepeatProd = RandSeqProductionSymbol::RepeatProd;
using CaseProd = RandSeqProductionSymbol::CaseProd;
} // namespace slang::ast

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
/// Finest precision any timeprecision, timeunit or `timescale in the source
/// declares, whether or not an elaborated scope uses it. Read back under the
/// same name by the simulation lowering.
constexpr llvm::StringLiteral declaredTimePrecisionAttrName =
    "declared_time_precision_fs";
// IEEE 1800-2017 20.7 query order cannot be reconstructed from a canonical
// storage type after unpacked-array typedef boundaries have been erased.
constexpr llvm::StringLiteral arrayQueryDimensionsAttrName =
    "talos.array_query_dimensions";
// Identity a type reference shares with every other reference to a matching
// type (IEEE 1800-2017 6.22.1), so that the comparisons 6.23 allows can be
// settled without re-implementing the matching rules downstream.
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

/// Whether every value of `type` is a fixed bit pattern: integral, real, or
/// a fixed unpacked array or unpacked struct of those.
bool isPlainDataType(const slang::ast::Type &type) {
  const slang::ast::Type &canonical = type.getCanonicalType();
  if (canonical.isIntegral() || canonical.isFloating())
    return true;
  if (canonical.kind == slang::ast::SymbolKind::FixedSizeUnpackedArrayType)
    return isPlainDataType(
        canonical.as<slang::ast::FixedSizeUnpackedArrayType>().elementType);
  if (canonical.kind == slang::ast::SymbolKind::UnpackedStructType)
    return llvm::all_of(canonical.as<slang::ast::UnpackedStructType>().fields,
                        [](const slang::ast::FieldSymbol *field) {
                          return isPlainDataType(field->getType());
                        });
  return false;
}

const slang::ast::Type &unwrapTypeAliases(const slang::ast::Type &type) {
  const slang::ast::Type *current = &type;
  while (current->kind == slang::ast::SymbolKind::TypeAlias)
    current = &current->as<slang::ast::TypeAliasType>().targetType.getType();
  return *current;
}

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

// Slang's canonical PackedArrayType inherits signedness from its element type.
// That loses the distinction between an explicitly signed packed declaration
// and an unsigned packed dimension wrapped around a signed typedef. Preserve
// that distinction by following the non-canonical type graph, where typedef
// boundaries remain visible.
bool isWholeTypeSigned(const slang::ast::Type &sourceType) {
  const slang::ast::Type &type = unwrapTypeAliases(sourceType);
  if (type.kind != slang::ast::SymbolKind::PackedArrayType)
    return type.isSigned();

  const slang::ast::Type *element =
      &type.as<slang::ast::PackedArrayType>().elementType;
  while (element->kind == slang::ast::SymbolKind::PackedArrayType)
    element = &element->as<slang::ast::PackedArrayType>().elementType;
  if (element->kind == slang::ast::SymbolKind::TypeAlias)
    return false;
  return element->isSigned();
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

uint64_t getFemtoseconds(slang::TimeScaleValue value) {
  uint64_t unit = 1;
  switch (value.unit) {
  case slang::TimeUnit::Seconds:
    unit = 1'000'000'000'000'000ULL;
    break;
  case slang::TimeUnit::Milliseconds:
    unit = 1'000'000'000'000ULL;
    break;
  case slang::TimeUnit::Microseconds:
    unit = 1'000'000'000ULL;
    break;
  case slang::TimeUnit::Nanoseconds:
    unit = 1'000'000ULL;
    break;
  case slang::TimeUnit::Picoseconds:
    unit = 1'000ULL;
    break;
  case slang::TimeUnit::Femtoseconds:
    unit = 1;
    break;
  }
  return unit * static_cast<uint64_t>(value.magnitude);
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

SmallVector<std::optional<int64_t>, 12>
expandTimingDelays(ArrayRef<std::optional<int64_t>> values) {
  using OptionalDelay = std::optional<int64_t>;
  auto minimum = [](OptionalDelay lhs, OptionalDelay rhs) -> OptionalDelay {
    return lhs && rhs ? OptionalDelay(std::min(*lhs, *rhs)) : std::nullopt;
  };
  auto maximum = [](OptionalDelay lhs, OptionalDelay rhs) -> OptionalDelay {
    return lhs && rhs ? OptionalDelay(std::max(*lhs, *rhs)) : std::nullopt;
  };
  if (!timing::isPathDelayCount(values.size()))
    return {};
  auto result =
      timing::expandPathDelays(values.data(), values.size(), minimum, maximum);
  return {result.begin(), result.end()};
}

static std::optional<int64_t>
pathDelayFemtoseconds(const slang::ConstantValue &value, uint64_t unit,
                      uint64_t precision) {
  if (!unit || !precision || unit % precision)
    return std::nullopt;
  if (value.isInteger()) {
    const slang::SVInt &integer = value.integer();
    if (integer.hasUnknown())
      return std::nullopt;
    // IEEE 1800-2023 30.5.1. Negative path delays are zero.
    if (integer.isSigned() && integer.isNegative())
      return 0;
    auto converted = integer.as<uint64_t>();
    if (!converted || *converted > uint64_t(INT64_MAX) / unit)
      return std::nullopt;
    return static_cast<int64_t>(*converted * unit);
  }
  long double amount;
  if (value.isReal())
    amount = static_cast<long double>(value.real());
  else if (value.isShortReal())
    amount = static_cast<long double>(value.shortReal());
  else
    return std::nullopt;
  if (!std::isfinite(amount))
    return std::nullopt;
  long double femtoseconds =
      std::round(std::max(0.0L, amount) *
                 static_cast<long double>(unit / precision)) *
      precision;
  if (femtoseconds >= 0x1p63L)
    return std::nullopt;
  return static_cast<int64_t>(femtoseconds);
}

namespace {
using PathAnnotation = SDFAnnotationDatabase::DelayAnnotation;

struct PathAnnotationEvent {
  enum Kind { Delay, Pulse, Label };
  const PathAnnotation *annotation;
  Kind kind;
  // LABEL's first element is a mask of canonical transitions and authored
  // pulse roles. Following elements give each affected value, or -1 when
  // it could not be evaluated.
  DenseI64ArrayAttr label;
};
} // namespace

static std::optional<SmallVector<int64_t, 12>> applySDFPathDelays(
    ArrayRef<std::optional<int64_t>> source,
    ArrayRef<PathAnnotationEvent> events, unsigned corner,
    unsigned activeCorner,
    const SDFAnnotationDatabase::DelayAnnotation **overflow = nullptr) {
  auto complete = [](ArrayRef<std::optional<int64_t>> fields)
      -> std::optional<SmallVector<int64_t, 12>> {
    if (!timing::isPathDelayCount(fields.size()) ||
        llvm::any_of(fields, [](auto value) { return !value; }))
      return std::nullopt;
    SmallVector<int64_t, 12> result;
    for (auto value : fields)
      result.push_back(*value);
    return result;
  };
  if (llvm::none_of(events, [](const PathAnnotationEvent &event) {
        return event.kind == PathAnnotationEvent::Delay ||
               (event.label && (event.label.asArrayRef().front() & 0xfff));
      }))
    return complete(source);
  if (events.size() == 1 && events.front().kind == PathAnnotationEvent::Delay &&
      events.front().annotation->kind == PathAnnotation::Kind::Absolute) {
    // Preserve the compact source arity of a dense ABSOLUTE update.
    auto fields =
        events.front().annotation->fieldsForCorner(corner, activeCorner);
    if (!fields)
      return std::nullopt;
    if (auto result = complete(*fields))
      return result;
  }
  SmallVector<std::optional<int64_t>, 12> current = expandTimingDelays(source);
  if (current.empty())
    current.resize(12);
  for (const auto &event : events) {
    if (event.kind == PathAnnotationEvent::Pulse)
      continue;
    if (event.kind == PathAnnotationEvent::Label) {
      ArrayRef<int64_t> fields = event.label.asArrayRef();
      uint64_t mask = fields.front();
      size_t next = 1;
      for (unsigned index = 0; index != current.size(); ++index) {
        if (!(mask & (1u << index)))
          continue;
        int64_t value = fields[next++];
        current[index] = value < 0 ? std::nullopt : std::optional(value);
      }
      continue;
    }
    const auto &annotation = *event.annotation;
    auto fields = annotation.fieldsForCorner(corner, activeCorner);
    if (!fields)
      return std::nullopt;
    auto expanded = expandTimingDelays(*fields);
    if (expanded.size() != current.size())
      return std::nullopt;
    for (auto [prior, update] : llvm::zip_equal(current, expanded)) {
      if (!update)
        continue; // IEEE 1800-2023 32.3. Preserve the previous value.
      if (annotation.kind == PathAnnotation::Kind::Absolute) {
        prior = update;
        continue;
      }
      if (!prior)
        continue;
      int64_t value = *prior, increment = *update;
      uint64_t decrease = increment < 0 ? uint64_t(0) - uint64_t(increment) : 0;
      if ((increment > 0 && value > INT64_MAX - increment) ||
          (increment < 0 && (value < 0 || uint64_t(value) < decrease))) {
        if (overflow)
          *overflow = &annotation;
        return std::nullopt;
      }
      prior = value + increment;
    }
  }
  auto result = complete(current);
  if (!result || !llvm::any_of(events, [](const auto &event) {
        return bool(event.label);
      }))
    return result;
  for (size_t arity : {1u, 2u, 3u, 6u}) {
    auto expanded = timing::expandPathDelays(result->data(), arity);
    if (llvm::equal(expanded, *result)) {
      result->resize(arity);
      break;
    }
  }
  return result;
}

// A plan remains in semantic IR only until Prepare seeds the path's pulse
// limits from PATHPULSE$ and the invocation percentages. Each field retains
// its source arity, so derived transitions use Table 32-4 after the default
// and explicit limits for that update have been combined.
static ArrayAttr buildSDFPulsePlan(Builder &builder,
                                   ArrayRef<std::optional<int64_t>> source,
                                   ArrayRef<PathAnnotationEvent> updates,
                                   unsigned corner, unsigned active) {
  auto bank = [&](ArrayRef<std::optional<int64_t>> values) {
    SmallVector<Attribute, 12> fields;
    for (auto value : values)
      fields.push_back(value ? Attribute(builder.getI64IntegerAttr(*value))
                             : Attribute(builder.getUnitAttr()));
    return builder.getArrayAttr(fields);
  };
  using Annotation = SDFAnnotationDatabase::DelayAnnotation;
  SmallVector<Attribute> records;
  records.push_back(bank(source));
  for (const auto &event : updates) {
    if (event.kind == PathAnnotationEvent::Label) {
      records.push_back(builder.getDictionaryAttr(
          {builder.getNamedAttr("label", event.label)}));
      continue;
    }
    auto *annotation = event.annotation;
    if (annotation->percentLimits) {
      SmallVector<Attribute, 2> fields;
      for (const auto &value : (*annotation->percentLimits)[corner])
        fields.push_back(value ? Attribute(builder.getStringAttr(*value))
                               : Attribute(builder.getUnitAttr()));
      records.push_back(builder.getDictionaryAttr(
          {builder.getNamedAttr("percent", builder.getArrayAttr(fields))}));
      continue;
    }
    auto values = annotation->fieldsForCorner(corner, active);
    if (!values)
      return {};
    NamedAttrList record;
    record.set(event.kind == PathAnnotationEvent::Delay ? "delay" : "limits",
               bank(*values));
    if (annotation->kind == Annotation::Kind::Increment)
      record.set("increment", builder.getUnitAttr());
    if (annotation->limits) {
      auto reject = (*annotation->limits)[0].fieldsForCorner(corner, active);
      auto error = (*annotation->limits)[1].fieldsForCorner(corner, active);
      if (!reject || !error)
        return {};
      record.set("explicit",
                 builder.getI32IntegerAttr(annotation->explicitPulseFields));
      record.set("reject", bank(*reject));
      record.set("error", bank(*error));
    }
    records.push_back(record.getDictionary(builder.getContext()));
  }
  return builder.getArrayAttr(records);
}

slangir::ArgumentDirection
convertEnum(slang::ast::ArgumentDirection direction) {
  switch (direction) {
  case slang::ast::ArgumentDirection::In:
    return slangir::ArgumentDirection::In;
  case slang::ast::ArgumentDirection::Out:
    return slangir::ArgumentDirection::Out;
  case slang::ast::ArgumentDirection::InOut:
    return slangir::ArgumentDirection::InOut;
  case slang::ast::ArgumentDirection::Ref:
    return slangir::ArgumentDirection::Ref;
  }
  llvm_unreachable("unknown slang argument direction");
}

slangir::DriveStrength convertEnum(slang::ast::DriveStrength strength) {
  switch (strength) {
  case slang::ast::DriveStrength::Supply:
    return slangir::DriveStrength::Supply;
  case slang::ast::DriveStrength::Strong:
    return slangir::DriveStrength::Strong;
  case slang::ast::DriveStrength::Pull:
    return slangir::DriveStrength::Pull;
  case slang::ast::DriveStrength::Weak:
    return slangir::DriveStrength::Weak;
  case slang::ast::DriveStrength::HighZ:
    return slangir::DriveStrength::HighZ;
  }
  llvm_unreachable("unknown slang drive strength");
}

slangir::ChargeStrength convertEnum(slang::ast::ChargeStrength strength) {
  switch (strength) {
  case slang::ast::ChargeStrength::Small:
    return slangir::ChargeStrength::Small;
  case slang::ast::ChargeStrength::Medium:
    return slangir::ChargeStrength::Medium;
  case slang::ast::ChargeStrength::Large:
    return slangir::ChargeStrength::Large;
  }
  llvm_unreachable("unknown slang charge strength");
}

slangir::DefinitionKind convertEnum(slang::ast::DefinitionKind kind) {
  switch (kind) {
  case slang::ast::DefinitionKind::Module:
    return slangir::DefinitionKind::Module;
  case slang::ast::DefinitionKind::Interface:
    return slangir::DefinitionKind::Interface;
  case slang::ast::DefinitionKind::Program:
    return slangir::DefinitionKind::Program;
  }
  llvm_unreachable("unknown slang definition kind");
}

slangir::ProceduralBlockKind convertEnum(slang::ast::ProceduralBlockKind kind) {
  switch (kind) {
  case slang::ast::ProceduralBlockKind::Initial:
    return slangir::ProceduralBlockKind::Initial;
  case slang::ast::ProceduralBlockKind::Final:
    return slangir::ProceduralBlockKind::Final;
  case slang::ast::ProceduralBlockKind::Always:
    return slangir::ProceduralBlockKind::Always;
  case slang::ast::ProceduralBlockKind::AlwaysComb:
    return slangir::ProceduralBlockKind::AlwaysComb;
  case slang::ast::ProceduralBlockKind::AlwaysLatch:
    return slangir::ProceduralBlockKind::AlwaysLatch;
  case slang::ast::ProceduralBlockKind::AlwaysFF:
    return slangir::ProceduralBlockKind::AlwaysFF;
  }
  llvm_unreachable("unknown slang procedural block kind");
}

slangir::StatementBlockKind convertEnum(slang::ast::StatementBlockKind kind) {
  switch (kind) {
  case slang::ast::StatementBlockKind::Sequential:
    return slangir::StatementBlockKind::Sequential;
  case slang::ast::StatementBlockKind::JoinAll:
    return slangir::StatementBlockKind::JoinAll;
  case slang::ast::StatementBlockKind::JoinAny:
    return slangir::StatementBlockKind::JoinAny;
  case slang::ast::StatementBlockKind::JoinNone:
    return slangir::StatementBlockKind::JoinNone;
  }
  llvm_unreachable("unknown slang statement block kind");
}

slangir::SubroutineKind convertEnum(slang::ast::SubroutineKind kind) {
  switch (kind) {
  case slang::ast::SubroutineKind::Function:
    return slangir::SubroutineKind::Function;
  case slang::ast::SubroutineKind::Task:
    return slangir::SubroutineKind::Task;
  }
  llvm_unreachable("unknown slang subroutine kind");
}

slangir::UnaryOperator convertEnum(slang::ast::UnaryOperator op) {
  static_assert(static_cast<int>(slang::ast::UnaryOperator::Plus) == 0 &&
                static_cast<int>(slang::ast::UnaryOperator::Postdecrement) ==
                    13);
#define MAP_UNARY(Name)                                                        \
  case slang::ast::UnaryOperator::Name:                                        \
    return slangir::UnaryOperator::Name
  switch (op) {
    MAP_UNARY(Plus);
    MAP_UNARY(Minus);
    MAP_UNARY(BitwiseNot);
    MAP_UNARY(BitwiseAnd);
    MAP_UNARY(BitwiseOr);
    MAP_UNARY(BitwiseXor);
    MAP_UNARY(BitwiseNand);
    MAP_UNARY(BitwiseNor);
    MAP_UNARY(BitwiseXnor);
    MAP_UNARY(LogicalNot);
    MAP_UNARY(Preincrement);
    MAP_UNARY(Predecrement);
    MAP_UNARY(Postincrement);
    MAP_UNARY(Postdecrement);
  }
#undef MAP_UNARY
  llvm_unreachable("unknown slang unary operator");
}

slangir::BinaryOperator convertEnum(slang::ast::BinaryOperator op) {
  static_assert(static_cast<int>(slang::ast::BinaryOperator::Add) == 0 &&
                static_cast<int>(slang::ast::BinaryOperator::Power) == 27);
#define MAP_BINARY(Name)                                                       \
  case slang::ast::BinaryOperator::Name:                                       \
    return slangir::BinaryOperator::Name
  switch (op) {
    MAP_BINARY(Add);
    MAP_BINARY(Subtract);
    MAP_BINARY(Multiply);
    MAP_BINARY(Divide);
    MAP_BINARY(Mod);
    MAP_BINARY(BinaryAnd);
    MAP_BINARY(BinaryOr);
    MAP_BINARY(BinaryXor);
    MAP_BINARY(BinaryXnor);
    MAP_BINARY(Equality);
    MAP_BINARY(Inequality);
    MAP_BINARY(CaseEquality);
    MAP_BINARY(CaseInequality);
    MAP_BINARY(GreaterThanEqual);
    MAP_BINARY(GreaterThan);
    MAP_BINARY(LessThanEqual);
    MAP_BINARY(LessThan);
    MAP_BINARY(WildcardEquality);
    MAP_BINARY(WildcardInequality);
    MAP_BINARY(LogicalAnd);
    MAP_BINARY(LogicalOr);
    MAP_BINARY(LogicalImplication);
    MAP_BINARY(LogicalEquivalence);
    MAP_BINARY(LogicalShiftLeft);
    MAP_BINARY(LogicalShiftRight);
    MAP_BINARY(ArithmeticShiftLeft);
    MAP_BINARY(ArithmeticShiftRight);
    MAP_BINARY(Power);
  }
#undef MAP_BINARY
  llvm_unreachable("unknown slang binary operator");
}

slangir::UniquePriorityCheck
convertEnum(slang::ast::UniquePriorityCheck check) {
  static_assert(static_cast<int>(slang::ast::UniquePriorityCheck::None) == 0 &&
                static_cast<int>(slang::ast::UniquePriorityCheck::Priority) ==
                    3);
  return static_cast<slangir::UniquePriorityCheck>(static_cast<int>(check));
}

slangir::CaseCondition
convertEnum(slang::ast::CaseStatementCondition condition) {
  static_assert(
      static_cast<int>(slang::ast::CaseStatementCondition::Normal) == 0 &&
      static_cast<int>(slang::ast::CaseStatementCondition::Inside) == 3);
  return static_cast<slangir::CaseCondition>(static_cast<int>(condition));
}

slangir::AssertionKind convertEnum(slang::ast::AssertionKind kind) {
  static_assert(static_cast<int>(slang::ast::AssertionKind::Assert) == 0 &&
                static_cast<int>(slang::ast::AssertionKind::Expect) == 5);
  return static_cast<slangir::AssertionKind>(static_cast<int>(kind));
}

slangir::CoverageBinKind
convertEnum(slang::ast::CoverageBinSymbol::BinKind kind) {
  static_assert(static_cast<int>(slang::ast::CoverageBinSymbol::Bins) == 0 &&
                static_cast<int>(slang::ast::CoverageBinSymbol::IgnoreBins) ==
                    2);
  return static_cast<slangir::CoverageBinKind>(static_cast<int>(kind));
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

slangir::EdgeKind convertEnum(slang::ast::EdgeKind edge) {
  switch (edge) {
  case slang::ast::EdgeKind::None:
    return slangir::EdgeKind::None;
  case slang::ast::EdgeKind::PosEdge:
    return slangir::EdgeKind::PosEdge;
  case slang::ast::EdgeKind::NegEdge:
    return slangir::EdgeKind::NegEdge;
  case slang::ast::EdgeKind::BothEdges:
    return slangir::EdgeKind::BothEdges;
  }
  llvm_unreachable("unknown slang edge kind");
}

slangir::RangeSelectionKind convertEnum(slang::ast::RangeSelectionKind kind) {
  static_assert(static_cast<int>(slang::ast::RangeSelectionKind::Simple) == 0 &&
                static_cast<int>(slang::ast::RangeSelectionKind::IndexedDown) ==
                    2);
  return static_cast<slangir::RangeSelectionKind>(static_cast<int>(kind));
}

slangir::VariableLifetime convertEnum(slang::ast::VariableLifetime lifetime) {
  static_assert(static_cast<int>(slang::ast::VariableLifetime::Automatic) ==
                    0 &&
                static_cast<int>(slang::ast::VariableLifetime::Static) == 1);
  return static_cast<slangir::VariableLifetime>(static_cast<int>(lifetime));
}

slangir::Visibility convertEnum(slang::ast::Visibility visibility) {
  static_assert(static_cast<int>(slang::ast::Visibility::Public) == 0 &&
                static_cast<int>(slang::ast::Visibility::Local) == 2);
  return static_cast<slangir::Visibility>(static_cast<int>(visibility));
}

slangir::RandMode convertEnum(slang::ast::RandMode mode) {
  static_assert(static_cast<int>(slang::ast::RandMode::None) == 0 &&
                static_cast<int>(slang::ast::RandMode::RandC) == 2);
  return static_cast<slangir::RandMode>(static_cast<int>(mode));
}

slangir::IntegralFlavor convertEnum(slang::ast::ScalarType::Kind kind) {
  switch (kind) {
  case slang::ast::ScalarType::Bit:
    return slangir::IntegralFlavor::Bit;
  case slang::ast::ScalarType::Logic:
    return slangir::IntegralFlavor::Logic;
  case slang::ast::ScalarType::Reg:
    return slangir::IntegralFlavor::Reg;
  }
  llvm_unreachable("unknown slang scalar type");
}

slangir::IntegralFlavor
convertEnum(slang::ast::PredefinedIntegerType::Kind kind) {
  switch (kind) {
  case slang::ast::PredefinedIntegerType::ShortInt:
    return slangir::IntegralFlavor::ShortInt;
  case slang::ast::PredefinedIntegerType::Int:
    return slangir::IntegralFlavor::Int;
  case slang::ast::PredefinedIntegerType::LongInt:
    return slangir::IntegralFlavor::LongInt;
  case slang::ast::PredefinedIntegerType::Byte:
    return slangir::IntegralFlavor::Byte;
  case slang::ast::PredefinedIntegerType::Integer:
    return slangir::IntegralFlavor::Integer;
  case slang::ast::PredefinedIntegerType::Time:
    return slangir::IntegralFlavor::Time;
  }
  llvm_unreachable("unknown slang predefined integer type");
}

slangir::NetKind convertEnum(slang::ast::NetType::NetKind kind) {
  static_assert(static_cast<int>(slang::ast::NetType::Unknown) == 0 &&
                static_cast<int>(slang::ast::NetType::UserDefined) == 14);
  return static_cast<slangir::NetKind>(static_cast<int>(kind));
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

slangir::CoverageTransitionRepeatKind
convertEnum(slang::ast::CoverageBinSymbol::TransRangeList::RepeatKind kind) {
  using Source = slang::ast::CoverageBinSymbol::TransRangeList;
  static_assert(static_cast<int>(Source::None) == 0 &&
                static_cast<int>(Source::Consecutive) == 1 &&
                static_cast<int>(Source::Nonconsecutive) == 2 &&
                static_cast<int>(Source::GoTo) == 3);
  return static_cast<slangir::CoverageTransitionRepeatKind>(
      static_cast<int>(kind));
}

slangir::NetExpansionHint
convertEnum(slang::ast::NetSymbol::ExpansionHint hint) {
  static_assert(static_cast<int>(slang::ast::NetSymbol::None) == 0 &&
                static_cast<int>(slang::ast::NetSymbol::Vectored) == 1 &&
                static_cast<int>(slang::ast::NetSymbol::Scalared) == 2);
  return static_cast<slangir::NetExpansionHint>(static_cast<int>(hint));
}

slangir::AssertionUnaryOperator
convertEnum(slang::ast::UnaryAssertionOperator op) {
  static_assert(
      static_cast<int>(slang::ast::UnaryAssertionOperator::Not) == 0 &&
      static_cast<int>(slang::ast::UnaryAssertionOperator::SEventually) == 6);
  return static_cast<slangir::AssertionUnaryOperator>(static_cast<int>(op));
}

slangir::AssertionBinaryOperator
convertEnum(slang::ast::BinaryAssertionOperator op) {
  static_assert(
      static_cast<int>(slang::ast::BinaryAssertionOperator::And) == 0 &&
      static_cast<int>(
          slang::ast::BinaryAssertionOperator::NonOverlappedFollowedBy) == 14);
  return static_cast<slangir::AssertionBinaryOperator>(static_cast<int>(op));
}

slangir::SequenceRepetitionKind
convertEnum(slang::ast::SequenceRepetition::Kind kind) {
  static_assert(static_cast<int>(slang::ast::SequenceRepetition::Consecutive) ==
                    0 &&
                static_cast<int>(slang::ast::SequenceRepetition::GoTo) == 2);
  return static_cast<slangir::SequenceRepetitionKind>(static_cast<int>(kind));
}

template <typename Node>
inline constexpr bool isInvalidSemanticNode =
    std::same_as<Node, slang::ast::InvalidTimingControl> ||
    std::same_as<Node, slang::ast::InvalidConstraint> ||
    std::same_as<Node, slang::ast::InvalidAssertionExpr> ||
    std::same_as<Node, slang::ast::InvalidBinsSelectExpr> ||
    std::same_as<Node, slang::ast::InvalidPattern> ||
    std::same_as<Node, slang::ast::ErrorType>;

/// Converts every slang semantic type that can occur on an elaborated AST node
/// into a concrete Slang dialect type. Aliases are represented by their own AST
/// operations while their semantic type points at the canonical target.
class SlangTypeConverter {
public:
  using SymbolReferenceBuilder =
      std::function<SymbolRefAttr(const slang::ast::Symbol &)>;

  SlangTypeConverter(MLIRContext *context,
                     SymbolReferenceBuilder buildSymbolReference, bool twoState)
      : context(context), twoState(twoState),
        buildSymbolReference(std::move(buildSymbolReference)) {}

  Type convert(const slang::ast::Type &sourceType) {
    const slang::ast::Type &type = sourceType.getCanonicalType();
    if (auto found = cache.find(&type); found != cache.end())
      return found->second;

    // Aggregate and class declarations are represented by symbolic identity,
    // so recursive source type graphs do not recurse through their fields.
    Type result;
    using SK = slang::ast::SymbolKind;
    switch (type.kind) {
    case SK::PredefinedIntegerType: {
      const auto &integer = type.as<slang::ast::PredefinedIntegerType>();
      // TimeType denotes the standard unsigned four-state time atom.
      if (integer.integerKind == slang::ast::PredefinedIntegerType::Time &&
          !twoState && !type.isSigned()) {
        result = slangir::TimeType::get(context);
        break;
      }
      auto range = type.getFixedRange();
      result = slangir::IntegralType::get(
          context, type.getBitWidth(), type.isSigned(),
          !twoState && type.isFourState(), range.left, range.right,
          convertEnum(integer.integerKind));
      break;
    }
    case SK::ScalarType: {
      auto range = type.getFixedRange();
      result = slangir::IntegralType::get(
          context, type.getBitWidth(), type.isSigned(),
          !twoState && type.isFourState(), range.left, range.right,
          convertEnum(type.as<slang::ast::ScalarType>().scalarKind));
      break;
    }
    case SK::FloatingType: {
      const auto &floating = type.as<slang::ast::FloatingType>();
      switch (floating.floatKind) {
      case slang::ast::FloatingType::Real:
        result = slangir::RealType::get(context);
        break;
      case slang::ast::FloatingType::ShortReal:
        result = slangir::ShortRealType::get(context);
        break;
      case slang::ast::FloatingType::RealTime:
        result = slangir::RealtimeType::get(context);
        break;
      }
      break;
    }
    case SK::EnumType: {
      const auto &enumeration = type.as<slang::ast::EnumType>();
      std::string name = type.getHierarchicalPath();
      if (name.empty())
        name = ("$anon.enum." + std::to_string(enumeration.systemId));
      result = slangir::EnumType::get(context, StringAttr::get(context, name),
                                      convert(enumeration.baseType));
      SmallVector<Attribute> values;
      SmallVector<Attribute> names;
      for (const slang::ast::EnumValueSymbol &value :
           enumeration.membersOfType<slang::ast::EnumValueSymbol>()) {
        values.push_back(StringAttr::get(
            context, formatDataConstant(value.getValue(), twoState)));
        names.push_back(StringAttr::get(context, value.name));
      }
      enumDomains.push_back(DictionaryAttr::get(
          context, {NamedAttribute(StringAttr::get(context, "type"),
                                   TypeAttr::get(result)),
                    NamedAttribute(StringAttr::get(context, "values"),
                                   ArrayAttr::get(context, values)),
                    NamedAttribute(StringAttr::get(context, "names"),
                                   ArrayAttr::get(context, names))}));
      break;
    }
    case SK::PackedArrayType: {
      const auto &array = type.as<slang::ast::PackedArrayType>();
      result =
          slangir::PackedArrayType::get(context, convert(array.elementType),
                                        array.range.left, array.range.right);
      break;
    }
    case SK::FixedSizeUnpackedArrayType: {
      const auto &array = type.as<slang::ast::FixedSizeUnpackedArrayType>();
      result =
          slangir::UnpackedArrayType::get(context, convert(array.elementType),
                                          array.range.left, array.range.right);
      break;
    }
    case SK::DynamicArrayType: {
      const auto &array = type.as<slang::ast::DynamicArrayType>();
      result =
          slangir::DynamicArrayType::get(context, convert(array.elementType));
      break;
    }
    case SK::DPIOpenArrayType: {
      const auto &array = type.as<slang::ast::DPIOpenArrayType>();
      result = slangir::OpenArrayType::get(context, convert(array.elementType),
                                           array.isPacked);
      break;
    }
    case SK::AssociativeArrayType: {
      const auto &array = type.as<slang::ast::AssociativeArrayType>();
      Type indexType = array.indexType
                           ? convert(*array.indexType)
                           : Type(slangir::UntypedType::get(context));
      result = slangir::AssociativeArrayType::get(
          context, convert(array.elementType), indexType,
          array.hasWildcardIndexType());
      break;
    }
    case SK::QueueType: {
      const auto &queue = type.as<slang::ast::QueueType>();
      result = slangir::QueueType::get(context, convert(queue.elementType),
                                       queue.maxBound);
      break;
    }
    case SK::PackedStructType:
    case SK::UnpackedStructType:
    case SK::PackedUnionType:
    case SK::UnpackedUnionType: {
      bool isPacked =
          type.kind == SK::PackedStructType || type.kind == SK::PackedUnionType;
      bool isUnion = type.kind == SK::PackedUnionType ||
                     type.kind == SK::UnpackedUnionType;
      bool isTagged = false;
      bool isSigned = false;
      bool isFourState = false;
      bool isSoft = false;
      uint64_t bitWidth = 0;
      uint64_t selectableWidth = 0;
      uint64_t bitstreamWidth = 0;
      uint32_t tagBits = 0;
      if (type.kind == SK::PackedUnionType) {
        const auto &value = type.as<slang::ast::PackedUnionType>();
        isTagged = value.isTagged;
        isSoft = value.isSoft;
        tagBits = value.tagBits;
      } else if (type.kind == SK::UnpackedUnionType) {
        const auto &value = type.as<slang::ast::UnpackedUnionType>();
        isTagged = value.isTagged;
        selectableWidth = value.selectableWidth;
        bitstreamWidth = value.bitstreamWidth;
      } else if (type.kind == SK::UnpackedStructType) {
        const auto &value = type.as<slang::ast::UnpackedStructType>();
        selectableWidth = value.selectableWidth;
        bitstreamWidth = value.bitstreamWidth;
      }
      if (isPacked) {
        bitWidth = type.getBitWidth();
        isSigned = type.isSigned();
        isFourState = !twoState && type.isFourState();
        selectableWidth = bitWidth;
        bitstreamWidth = bitWidth;
      }
      std::string name = type.getHierarchicalPath();
      if (name.empty())
        name = type.toString();

      const slang::ast::Scope *aggregateScope = nullptr;
      if (type.kind == SK::PackedStructType)
        aggregateScope = &type.as<slang::ast::PackedStructType>();
      else if (type.kind == SK::UnpackedStructType)
        aggregateScope = &type.as<slang::ast::UnpackedStructType>();
      else if (type.kind == SK::PackedUnionType)
        aggregateScope = &type.as<slang::ast::PackedUnionType>();
      else
        aggregateScope = &type.as<slang::ast::UnpackedUnionType>();
      SmallVector<Attribute> fields;
      for (const slang::ast::FieldSymbol &field :
           aggregateScope->membersOfType<slang::ast::FieldSymbol>()) {
        SmallVector<NamedAttribute, 6> entries{
            NamedAttribute(StringAttr::get(context, "name"),
                           StringAttr::get(context, field.name)),
            NamedAttribute(StringAttr::get(context, "type"),
                           TypeAttr::get(convert(field.getType()))),
            NamedAttribute(StringAttr::get(context, "ordinal"),
                           IntegerAttr::get(IntegerType::get(context, 32),
                                            field.fieldIndex)),
            NamedAttribute(StringAttr::get(context, "packed_offset"),
                           IntegerAttr::get(IntegerType::get(context, 64),
                                            isPacked ? field.bitOffset : 0)),
            NamedAttribute(
                StringAttr::get(context, "rand_mode"),
                IntegerAttr::get(IntegerType::get(context, 32),
                                 static_cast<uint32_t>(field.randMode))),
        };
        // IEEE 1800-2023 7.2.2: a member's constant initializer is part of
        // the unpacked struct type's default value, wherever that default
        // arises. Only plain data has a default that is a bit pattern.
        if (type.kind == SK::UnpackedStructType)
          if (const slang::ast::Expression *initializer =
                  field.getInitializer();
              initializer && isPlainDataType(field.getType())) {
            slang::ast::EvalContext evalContext(field);
            if (slang::ConstantValue value = initializer->eval(evalContext))
              entries.push_back(NamedAttribute(
                  StringAttr::get(context, "initializer"),
                  StringAttr::get(context,
                                  formatDataConstant(value, twoState))));
          }
        fields.push_back(DictionaryAttr::get(context, entries));
      }
      result = slangir::AggregateType::get(
          context, StringAttr::get(context, name), isPacked, isUnion, isTagged,
          isSigned, isFourState, isSoft, bitWidth, selectableWidth,
          bitstreamWidth, tagBits, ArrayAttr::get(context, fields));
      break;
    }
    case SK::ClassType: {
      result = slangir::ClassHandleType::get(
          context, buildSymbolReference(type.as<slang::ast::ClassType>()));
      break;
    }
    case SK::CovergroupType: {
      result = slangir::CovergroupHandleType::get(
          context, buildSymbolReference(type.as<slang::ast::CovergroupType>()));
      break;
    }
    case SK::VoidType:
      result = slangir::VoidType::get(context);
      break;
    case SK::NullType:
      result = slangir::NullType::get(context);
      break;
    case SK::CHandleType:
      result = slangir::ChandleType::get(context);
      break;
    case SK::StringType:
      result = slangir::StringType::get(context);
      break;
    case SK::EventType:
      result = slangir::EventType::get(context);
      break;
    case SK::UnboundedType:
      result = slangir::UnboundedType::get(context);
      break;
    case SK::TypeRefType:
      result = slangir::TypeReferenceType::get(context);
      break;
    case SK::UntypedType:
      result = slangir::UntypedType::get(context);
      break;
    case SK::SequenceType:
      result = slangir::SequenceType::get(context);
      break;
    case SK::PropertyType:
      result = slangir::PropertyType::get(context);
      break;
    case SK::VirtualInterfaceType: {
      const auto &interface = type.as<slang::ast::VirtualInterfaceType>();
      std::string_view modport =
          interface.modport ? interface.modport->name : std::string_view();
      SymbolRefAttr interfaceIdentity =
          getVirtualInterfaceIdentity(interface.iface.body, interface.iface);
      result = slangir::VirtualInterfaceType::get(
          context, interfaceIdentity, StringAttr::get(context, modport));
      break;
    }
    case SK::ErrorType:
      // Slang uses ErrorType in declarations that it type-checks but does not
      // elaborate, such as parameter-dependent members of an uninstantiated
      // definition. Preserve that unavailable type without treating it as an
      // error in the selected design. Invalid* nodes reached in elaborated
      // code are diagnosed separately by recordInvalidNode.
      result = slangir::ErrorType::get(context, /*invalid=*/false);
      break;
    default:
      llvm_unreachable("unhandled canonical slang semantic type");
    }

    cache.try_emplace(&type, result);
    return result;
  }

  SymbolRefAttr
  getVirtualInterfaceIdentity(const slang::ast::InstanceBodySymbol &body,
                              const slang::ast::InstanceSymbol &instance) {
    for (const auto &[candidate, identity] : virtualInterfaceIdentities)
      if (candidate->hasSameType(body))
        return identity;
    SymbolRefAttr identity = buildSymbolReference(instance);
    virtualInterfaceIdentities.emplace_back(&body, identity);
    return identity;
  }

  ArrayAttr getEnumDomains() const {
    return ArrayAttr::get(context, enumDomains);
  }

private:
  MLIRContext *context;
  bool twoState;
  SymbolReferenceBuilder buildSymbolReference;
  llvm::DenseMap<const slang::ast::Type *, Type> cache;
  SmallVector<Attribute> enumDomains;
  SmallVector<std::pair<const slang::ast::InstanceBodySymbol *, SymbolRefAttr>>
      virtualInterfaceIdentities;
};

// IEEE 1800-2023 16.16.1. Track only the origin of the semantic leading
// terms. Slang resolves the event itself, but equivalent leading events
// collapse to one pointer and cannot reveal which terms needed an outer clock.
class AssertionClockOrigin {
public:
  bool isInferred(const slang::ast::AssertionExpr &expr, bool incoming = true) {
    using namespace slang::ast;
    switch (expr.kind) {
    case AssertionExprKind::Invalid:
      return false;
    case AssertionExprKind::Simple: {
      const auto &primary = expr.as<SimpleAssertionExpr>().expr;
      if (auto *instance = primary.as_if<AssertionInstanceExpression>())
        return instanceOrigin(*instance, incoming);
      if (auto *call = primary.as_if<CallExpression>()) {
        auto name = call->getKnownSystemName();
        auto arguments = call->arguments();
        if ((name == slang::parsing::KnownSystemName::Triggered ||
             name == slang::parsing::KnownSystemName::Matched) &&
            !arguments.empty())
          if (auto *instance =
                  arguments.front()->as_if<AssertionInstanceExpression>())
            return instanceOrigin(*instance, incoming);
      }
      return incoming;
    }
    case AssertionExprKind::SequenceConcat: {
      const auto &elements = expr.as<SequenceConcatExpr>().elements;
      return !elements.empty() &&
             isInferred(*elements.front().sequence, incoming);
    }
    case AssertionExprKind::SequenceWithMatch:
      return isInferred(expr.as<SequenceWithMatchExpr>().expr, incoming);
    case AssertionExprKind::Unary: {
      const auto &unary = expr.as<UnaryAssertionExpr>();
      return unary.op == UnaryAssertionOperator::Not
                 ? isInferred(unary.expr, incoming)
                 : incoming;
    }
    case AssertionExprKind::Binary: {
      const auto &binary = expr.as<BinaryAssertionExpr>();
      switch (binary.op) {
      case BinaryAssertionOperator::And:
      case BinaryAssertionOperator::Or:
      case BinaryAssertionOperator::Intersect:
      case BinaryAssertionOperator::Throughout:
      case BinaryAssertionOperator::Within:
      case BinaryAssertionOperator::Iff:
      case BinaryAssertionOperator::Implies:
        return isInferred(binary.left, incoming) ||
               isInferred(binary.right, incoming);
      case BinaryAssertionOperator::OverlappedImplication:
      case BinaryAssertionOperator::NonOverlappedImplication:
      case BinaryAssertionOperator::OverlappedFollowedBy:
      case BinaryAssertionOperator::NonOverlappedFollowedBy:
        return isInferred(binary.left, incoming);
      case BinaryAssertionOperator::Until:
      case BinaryAssertionOperator::SUntil:
      case BinaryAssertionOperator::UntilWith:
      case BinaryAssertionOperator::SUntilWith:
        return incoming;
      }
      llvm_unreachable("unhandled assertion operator");
    }
    case AssertionExprKind::FirstMatch:
      return isInferred(expr.as<FirstMatchAssertionExpr>().seq, incoming);
    case AssertionExprKind::Clocking: {
      const auto &clocked = expr.as<ClockingAssertionExpr>();
      return isInferred(clocked.expr, eventOrigin(clocked.clocking));
    }
    case AssertionExprKind::StrongWeak:
      return isInferred(expr.as<StrongWeakAssertionExpr>().expr, incoming);
    case AssertionExprKind::Abort: {
      const auto &abort = expr.as<AbortAssertionExpr>();
      return abort.isSync ? incoming : isInferred(abort.expr, incoming);
    }
    case AssertionExprKind::Conditional:
    case AssertionExprKind::Case:
      return incoming;
    case AssertionExprKind::DisableIff:
      return isInferred(expr.as<DisableIffAssertionExpr>().expr, incoming);
    }
    llvm_unreachable("unhandled assertion expression");
  }

private:
  bool instanceOrigin(const slang::ast::AssertionInstanceExpression &instance,
                      bool incoming) {
    using namespace slang::ast;
    if (instance.isRecursiveProperty)
      return false;
    invocations.emplace_back(&instance.symbol, incoming);
    const auto *scope = instance.symbol.getParentScope();
    // 16.16(b)(1) gives a clocking-block declaration an explicit clock
    // even if that same event happens to be the ambient default.
    bool inferred = isInferred(
        instance.body, incoming && (!scope || scope->asSymbol().kind !=
                                                  SymbolKind::ClockingBlock));
    invocations.pop_back();
    return inferred;
  }

  bool eventOrigin(const slang::ast::TimingControl &clocking) const {
    using namespace slang::ast;
    if (auto *list = clocking.as_if<EventListControl>())
      return llvm::any_of(list->events, [&](const TimingControl *event) {
        return eventOrigin(*event);
      });
    auto *signal = clocking.as_if<SignalEventControl>();
    auto *call = signal ? signal->expr.as_if<CallExpression>() : nullptr;
    if (!call || call->getKnownSystemName() !=
                     slang::parsing::KnownSystemName::InferredClock)
      return false;
    auto *system =
        std::get_if<CallExpression::SystemCallInfo>(&call->subroutine);
    if (system && system->scope)
      for (const auto &[declaration, origin] : llvm::reverse(invocations))
        if (declaration == &system->scope->asSymbol())
          return origin;
    // A checker default refers to the instantiation clock (17.4).
    return true;
  }

  SmallVector<std::pair<const slang::ast::Symbol *, bool>, 4> invocations;
};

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

// IEEE 1800-2023 36.9.1 requires system-task registration to occur prior to
// elaboration or reference resolution. Talos deliberately binds these calls
// late because it loads the registering VPI library when the simulator starts.
// The call keeps its source arguments unevaluated (36.4, 37.42 detail 7), and
// an argument may be empty
// (37.42 detail 8) or name a scope such as an instance (37.42 vpiArgument).
class UserSystemTask final : public slang::ast::SystemSubroutine {
public:
  explicit UserSystemTask(std::string_view name)
      : SystemSubroutine(std::string(name), slang::ast::SubroutineKind::Task) {}

  bool isArgUnevaluated(size_t) const override { return true; }
  bool allowEmptyArgument(size_t) const override { return true; }

  const slang::ast::Expression &
  bindArgument(size_t argIndex, const slang::ast::ASTContext &context,
               const slang::syntax::ExpressionSyntax &syntax,
               const Args &args) const override {
    using namespace slang::ast;
    if (slang::syntax::NameSyntax::isKind(syntax.kind)) {
      // IEEE 1800-2023 23.8: "The name of a module or module instance is
      // sufficient to identify the module and its location in the
      // hierarchy." Resolve the name hierarchically, as $dumpvars resolves
      // a module argument (21.7.1.2).
      LookupResult result;
      Lookup::name(syntax.as<slang::syntax::NameSyntax>(), context,
                   LookupFlags::ForceHierarchical | LookupFlags::AllowRoot |
                       LookupFlags::AllowUnit,
                   result);
      if (result.found && !result.found->isValue() &&
          result.selectors.empty() &&
          (result.found->kind == SymbolKind::Instance ||
           result.found->kind == SymbolKind::InstanceArray ||
           result.found->kind == SymbolKind::Root ||
           result.found->kind == SymbolKind::CompilationUnit))
        return ArbitrarySymbolExpression::fromSyntax(
            context.getCompilation(), syntax.as<slang::syntax::NameSyntax>(),
            context, LookupFlags::AllowRoot | LookupFlags::AllowUnit);
    }
    return SystemSubroutine::bindArgument(argIndex, context, syntax, args);
  }

  const slang::ast::Type &
  checkArguments(const slang::ast::ASTContext &context, const Args &,
                 slang::SourceRange,
                 const slang::ast::Expression *) const override {
    return context.getCompilation().getVoidType();
  }

  slang::ConstantValue
  eval(slang::ast::EvalContext &context, const Args &, slang::SourceRange range,
       const slang::ast::CallExpression::SystemCallInfo &) const override {
    notConst(context, range);
    return {};
  }
};

// Slang resolves a system name only against subroutines registered before
// elaboration (tmp/slang-upstream/ISSUES.md row 3). Collect each unknown name
// written where a user-defined system task may be called: wherever a void
// function call may appear (IEEE 1800-2023 36.5, 13.4), that is, a statement,
// a for-loop step (12.7.1), or a sequence match item (16.11). Timing checks
// are not system tasks (36.3.2, 31.2).
class UserSystemTaskScan
    : public slang::syntax::SyntaxVisitor<UserSystemTaskScan> {
public:
  UserSystemTaskScan(const slang::ast::Compilation &compilation,
                     llvm::SetVector<StringRef> &names)
      : compilation(compilation), names(names) {}

  void handle(const slang::syntax::ExpressionStatementSyntax &statement) {
    note(*statement.expr);
    visitDefault(statement);
  }
  void handle(const slang::syntax::ForLoopStatementSyntax &loop) {
    for (const auto *step : loop.steps)
      note(*step);
    visitDefault(loop);
  }
  void handle(const slang::syntax::SequenceMatchListSyntax &list) {
    using namespace slang::syntax;
    for (const auto *item : list.items) {
      if (item->kind != SyntaxKind::SimplePropertyExpr)
        continue;
      const auto *sequence = item->as<SimplePropertyExprSyntax>().expr.get();
      if (sequence->kind != SyntaxKind::SimpleSequenceExpr ||
          sequence->as<SimpleSequenceExprSyntax>().repetition)
        continue;
      note(*sequence->as<SimpleSequenceExprSyntax>().expr);
    }
    visitDefault(list);
  }

private:
  void note(const slang::syntax::ExpressionSyntax &expression) {
    using namespace slang::syntax;
    const SyntaxNode *callee = &expression;
    if (expression.kind == SyntaxKind::InvocationExpression)
      callee = expression.as<InvocationExpressionSyntax>().left.get();
    if (callee->kind != SyntaxKind::SystemName)
      return;
    slang::parsing::Token name =
        callee->as<SystemNameSyntax>().systemIdentifier;
    StringRef text(name.valueText().data(), name.valueText().size());
    // IEEE 1800-2023 31.2 lists the system timing checks.
    static constexpr StringRef timingChecks[] = {
        "$setup",    "$hold",   "$setuphold", "$recovery",
        "$removal",  "$recrem", "$skew",      "$timeskew",
        "$fullskew", "$period", "$width",     "$nochange"};
    if (name.systemName() != slang::parsing::KnownSystemName::Unknown ||
        compilation.getSystemSubroutine(name.valueText()) ||
        llvm::is_contained(timingChecks, text))
      return;
    names.insert(text);
  }

  const slang::ast::Compilation &compilation;
  llvm::SetVector<StringRef> &names;
};

/// Exhaustive concrete visitor for the selected semantic AST. The macro expands
/// to 220 ordinary overload declarations; ASTVisitor has no generic handler to
/// fall back to in this class.
class SlangASTImporter
    : public slang::ast::ASTVisitor<SlangASTImporter,
                                    slang::ast::VisitFlags::AllGood |
                                        slang::ast::VisitFlags::Bad> {
public:
  SlangASTImporter(
      ModuleOp module, const slang::SourceManager &sourceManager,
      const slang::ast::Compilation &compilation,
      const slang::analysis::AnalysisManager &analysisManager,
      const SDFAnnotationDatabase &sdfAnnotations, bool twoState,
      ArrayRef<slang::BufferID> compilerBuffers, bool enableUPF,
      bool collectVPIReflection,
      const llvm::SmallPtrSetImpl<const slang::ast::SystemSubroutine *>
          &userSystemTasks)
      : builder(module.getContext()), moduleBody(*module.getBody()),
        sourceManager(sourceManager), compilation(compilation),
        analysisManager(analysisManager), sdfAnnotations(sdfAnnotations),
        twoState(twoState), compilerBuffers(compilerBuffers),
        enableUPF(enableUPF), collectVPIReflection(collectVPIReflection),
        userSystemTasks(userSystemTasks),
        typeConverter(
            module.getContext(),
            [this](const slang::ast::Symbol &symbol) {
              return getSemanticSymbolReference(symbol);
            },
            twoState) {
    builder.setInsertionPointToStart(module.getBody());
    llvm::StringSet<> classNames;
    for (auto [index, unit] :
         llvm::enumerate(compilation.getRootNoFinalize().compilationUnits)) {
      compilationUnitOrdinals[unit] = index + 1;
      for (const auto &member : unit->members()) {
        const auto *transparent =
            member.as_if<slang::ast::TransparentMemberSymbol>();
        const auto &declaration = transparent ? transparent->wrapped : member;
        if ((declaration.kind == slang::ast::SymbolKind::ClassType ||
             declaration.kind == slang::ast::SymbolKind::GenericClassDef) &&
            !classNames.insert(declaration.name).second)
          ambiguousUnitClassNames.insert(declaration.name);
      }
    }
  }

  [[nodiscard]] bool succeeded() const { return !sawInvalidNode; }

  LogicalResult checkDPIDeclarations() const;

  /// IEEE 1800-2023 Annex E: slang keeps the optional directives only as
  /// trivia of the token that follows them. Replay them over every syntax
  /// tree in compilation order, since a directive stays in force "for all
  /// modules that follow it in the source description" until `resetall, and
  /// record the state in force at each module, interface or program.
  void collectOptionalDirectives() {
    // A design without these directives does not pay for a walk over its
    // tokens, and carries no record of them.
    bool mentioned = false;
    for (slang::BufferID buffer : sourceManager.getAllBuffers()) {
      std::string_view text = sourceManager.getSourceText(buffer);
      mentioned |=
          text.find("`delay_mode_") != std::string_view::npos ||
          text.find("`default_decay_time") != std::string_view::npos ||
          text.find("`default_trireg_strength") != std::string_view::npos;
    }
    if (!mentioned)
      return;
    using slang::parsing::TokenKind;
    using slang::parsing::TriviaKind;
    using slang::syntax::SyntaxKind;
    struct Collector : slang::syntax::SyntaxVisitor<Collector> {
      explicit Collector(SlangASTImporter &importer) : importer(importer) {}
      SlangASTImporter &importer;
      OptionalDirectiveState state;
      slang::parsing::Token replayed;

      void replay(slang::parsing::Token token) {
        for (const slang::parsing::Trivia &trivia : token.trivia()) {
          if (trivia.kind != TriviaKind::Directive || !trivia.syntax())
            continue;
          const slang::syntax::SyntaxNode &directive = *trivia.syntax();
          switch (directive.kind) {
          case SyntaxKind::ResetAllDirective:
            state = {};
            break;
          // E.4 to E.7: each names the delay mode for the modules after it.
          case SyntaxKind::DelayModeDistributedDirective:
            state.delayMode = 3; // vpiDelayModeDistrib
            break;
          case SyntaxKind::DelayModePathDirective:
            state.delayMode = 2; // vpiDelayModePath
            break;
          case SyntaxKind::DelayModeUnitDirective:
            state.delayMode = 4; // vpiDelayModeUnit
            break;
          case SyntaxKind::DelayModeZeroDirective:
            state.delayMode = 5; // vpiDelayModeZero
            break;
          case SyntaxKind::DefaultDecayTimeDirective: {
            slang::parsing::Token time =
                directive.as<slang::syntax::DefaultDecayTimeDirectiveSyntax>()
                    .time;
            if (time.isMissing())
              break;
            if (time.kind == TokenKind::RealLiteral)
              state.decayTime = time.realValue();
            else if (time.kind == TokenKind::IntegerLiteral)
              state.decayTime = static_cast<double>(
                  time.intValue().as<uint64_t>().value_or(0));
            else
              state.decayTime = std::numeric_limits<double>::infinity();
            break;
          }
          case SyntaxKind::DefaultTriregStrengthDirective: {
            slang::parsing::Token strength =
                directive
                    .as<slang::syntax::DefaultTriregStrengthDirectiveSyntax>()
                    .strength;
            if (strength.isMissing())
              break;
            // E.3: "The integer constant shall be between 0 and 250."
            std::optional<uint64_t> value =
                strength.intValue().as<uint64_t>();
            if (!value || *value > 250) {
              mlir::emitError(importer.sourceLocation(strength.location()))
                  << "`default_trireg_strength must be between 0 and 250";
              importer.sawInvalidNode = true;
              break;
            }
            state.triregStrength = static_cast<int32_t>(*value);
            break;
          }
          default:
            break;
          }
        }
      }

      void visitToken(slang::parsing::Token token) {
        if (token.valid() && token.location() == replayed.location() &&
            token.rawText().data() == replayed.rawText().data())
          return;
        replay(token);
      }

      void handle(const slang::syntax::ModuleDeclarationSyntax &node) {
        // The declaration's first token carries the directives just before it.
        slang::parsing::Token first = node.getFirstToken();
        replay(first);
        replayed = first;
        importer.optionalDirectives[&node] = state;
        visitDefault(node);
      }
    } collector(*this);
    for (const std::shared_ptr<slang::syntax::SyntaxTree> &tree :
         compilation.getSyntaxTrees())
      tree->root().visit(collector);
  }

  ArrayAttr getEnumDomains() const { return typeConverter.getEnumDomains(); }

  void markDPIExport(const slang::ast::SubroutineSymbol &subroutine,
                     StringRef cIdentifier, bool legacy) {
    const slang::syntax::SyntaxNode *syntax = subroutine.getSyntax();
    if (syntax && !dpiExportSyntaxIndexBuilt) {
      for (auto [symbol, operation] : emittedSymbolOperations) {
        if (symbol->kind != slang::ast::SymbolKind::Subroutine)
          continue;
        const auto &candidate = symbol->as<slang::ast::SubroutineSymbol>();
        if (const slang::syntax::SyntaxNode *candidateSyntax =
                candidate.getSyntax())
          dpiExportOperationsBySyntax[candidateSyntax].push_back(operation);
      }
      dpiExportSyntaxIndexBuilt = true;
    }
    // Compilation::getDPIExports() may identify one elaborated clone of a
    // module declaration. Every clone shares the declaration syntax and needs
    // its own scope-specific export bridge downstream.
    bool found = false;
    auto mark = [&](Operation *operation) {
      auto sub = cast<slangir::SubroutineSymbolOp>(operation);
      sub.setDpiExportCIdentifierAttr(builder.getStringAttr(cIdentifier));
      if (legacy)
        sub.setDpiLegacyAttr(builder.getUnitAttr());
      found = true;
    };
    if (syntax) {
      if (auto clones = dpiExportOperationsBySyntax.find(syntax);
          clones != dpiExportOperationsBySyntax.end())
        for (Operation *operation : clones->second)
          mark(operation);
    } else if (auto operation = emittedSymbolOperations.find(&subroutine);
               operation != emittedSymbolOperations.end()) {
      mark(operation->second);
    }
    if (!found) {
      emitError(sourceLocation(subroutine.location))
          << "resolved DPI export subroutine was not imported";
      sawInvalidNode = true;
    }
  }

  // IEEE 1800-2023 35.5.3: export declarations in different scopes may use
  // one C identifier when their signatures match, and the scope active at the
  // call selects among them. Compilation::getDPIExports() keeps only the first
  // declaration per C identifier, so mark the subroutine of every other
  // export directive as well.
  void markSharedDPIExports(const slang::ast::Compilation &compilation) {
    struct Collector : slang::syntax::SyntaxVisitor<Collector> {
      void handle(const slang::syntax::DPIExportSyntax &syntax) {
        exports.push_back(&syntax);
      }
      SmallVector<const slang::syntax::DPIExportSyntax *> exports;
    } collector;
    for (const std::shared_ptr<slang::syntax::SyntaxTree> &tree :
         compilation.getSyntaxTrees())
      tree->root().visit(collector);
    for (const slang::syntax::DPIExportSyntax *directive : collector.exports) {
      std::string_view name = directive->name.valueText();
      std::string_view cIdentifier =
          directive->c_identifier ? directive->c_identifier.valueText() : name;
      for (auto [symbol, operation] : emittedSymbolOperations) {
        auto sub = dyn_cast<slangir::SubroutineSymbolOp>(operation);
        if (!sub || symbol->name != name || sub.getDpiExportCIdentifierAttr())
          continue;
        const slang::syntax::SyntaxNode *syntax = symbol->getSyntax();
        if (syntax && syntax->parent == directive->parent) {
          sub.setDpiExportCIdentifierAttr(builder.getStringAttr(cIdentifier));
          if (directive->specString.valueText() == "DPI")
            sub.setDpiLegacyAttr(builder.getUnitAttr());
        }
      }
    }
  }

  void queueImportScope(const slang::ast::Symbol &import) {
    const auto *scope = import.getParentScope();
    if (!scope || scope->isUninstantiated())
      return;
    Operation *owner = emittedSymbolOperations.lookup(&scope->asSymbol());
    if (isa_and_nonnull<
            slangir::CompilationUnitSymbolOp, slangir::PackageSymbolOp,
            slangir::InstanceBodySymbolOp, slangir::GenerateBlockSymbolOp,
            slangir::SubroutineSymbolOp, slangir::StatementBlockSymbolOp>(
            owner) &&
        queuedImportScopes.insert(scope).second)
      importScopesForVPI.emplace_back(scope, owner);
  }

  void collectScopeImports(const slang::ast::Scope &scope, Operation *owner) {
    using namespace slang::ast;
    using namespace slang::syntax;
    // IEEE 1800-2023 37.12 detail 4: an import iterates "only objects
    // actually referenced through the import", so an explicit import that no
    // reference resolves through has no vpiImport object. Slang keys explicit
    // uses by source syntax and records every name a wildcard import binds in
    // the scope; both can include uses that elaboration does not keep
    // (tmp/slang-upstream/ISSUES.md row 4).
    llvm::SmallPtrSet<const Symbol *, 8> imported;
    for (const ExplicitImportSymbol &item :
         scope.membersOfType<ExplicitImportSymbol>()) {
      const auto *syntax = item.getSyntax();
      if (!syntax)
        continue;
      auto [read, written] = compilation.isReferenced(*syntax);
      if (read || written)
        if (const Symbol *target = item.importedSymbol())
          imported.insert(target);
    }
    if (const auto *bindings = scope.getWildcardImportData())
      for (auto [name, target] : bindings->importedSymbols)
        imported.insert(target);

    // IEEE 1800-2023 26.6 and 37.12 detail 4. A named export references an
    // imported declaration. Star exports merely make bindings available.
    if (const auto *package = scope.asSymbol().as_if<PackageSymbol>()) {
      if (const auto *syntax = package->getSyntax())
        for (const auto *member :
             syntax->as<ModuleDeclarationSyntax>().members) {
          if (member->kind != SyntaxKind::PackageExportDeclaration)
            continue;
          for (const auto *item :
               member->as<PackageExportDeclarationSyntax>().items)
            if (item->item.kind != slang::parsing::TokenKind::Star)
              if (const Symbol *target =
                      package->findForImport(item->item.valueText()))
                imported.insert(target);
        }
    }
    if (imported.empty())
      return;
    SmallVector<const Symbol *, 4> targets(imported.begin(), imported.end());
    llvm::sort(targets, [](const Symbol *lhs, const Symbol *rhs) {
      return lhs->name < rhs->name;
    });
    llvm::append_range(semanticDependencies, targets);
    pendingReferenceArrays.push_back(
        {owner, std::move(targets),
         builder.getStringAttr("vpi_scope_imports")});
  }

  LogicalResult finalizeReferences() {
    // ASTVisitor follows ownership edges, while elaborated expressions can
    // reference semantic dependencies outside those roots (for example an
    // anonymous enum's members or declarations in the built-in std package).
    // Materialize that transitive closure beneath the real semantic parent so
    // every SymbolRefAttr remains both resolvable and hierarchically accurate.
    llvm::SmallPtrSet<const slang::ast::Symbol *, 32> scheduled;
    std::multimap<std::string, const slang::ast::Symbol *> worklist;
    size_t nextPending = 0;
    size_t nextDependency = 0;
    size_t nextImportScope = 0;
    auto schedule = [&](const slang::ast::Symbol *symbol) {
      if (!emittedSymbolPaths.contains(symbol) &&
          scheduled.insert(symbol).second) {
        std::string key;
        llvm::raw_string_ostream stream(key);
        // Resolve the importer path before ordering. This gives distinct,
        // deterministic shadow suffixes to Slang's synthesized foreach and
        // block variables that otherwise share name, kind, and source loc.
        stream << getSymbolPath(*symbol) << '\0'
               << static_cast<uint32_t>(symbol->kind) << '\0' << symbol->name
               << '\0';
        slang::SourceLocation location =
            sourceManager.getFullyExpandedLoc(symbol->location);
        if (location.valid() && sourceManager.isFileLoc(location))
          stream << sourceManager.getFileName(location) << ':'
                 << sourceManager.getLineNumber(location) << ':'
                 << sourceManager.getColumnNumber(location);
        else
          stream << location.buffer().getId() << ':' << location.offset();
        // Multiple synthesized semantic symbols can intentionally share this
        // complete visible key (foreach iterators are the common case).
        // std::multimap keeps their already-deterministic discovery order
        // within the equal-key range instead of dropping dependencies.
        worklist.emplace(std::move(key), symbol);
      }
    };

    // Imports append more references and type dependencies. Consume those
    // append-only vectors incrementally instead of rescanning their complete
    // contents for every newly discovered dependency layer.
    while (nextPending != pendingReferences.size() ||
           nextDependency != semanticDependencies.size() ||
           nextImportScope != importScopesForVPI.size() || !worklist.empty()) {
      while (nextImportScope != importScopesForVPI.size()) {
        auto [scope, owner] = importScopesForVPI[nextImportScope++];
        collectScopeImports(*scope, owner);
      }
      while (nextPending != pendingReferences.size())
        schedule(pendingReferences[nextPending++].target);
      while (nextDependency != semanticDependencies.size())
        schedule(semanticDependencies[nextDependency++]);
      if (worklist.empty())
        continue;

      auto next = worklist.begin();
      const slang::ast::Symbol *symbol = next->second;
      worklist.erase(next);
      if (emittedSymbolPaths.contains(symbol))
        continue;
      importReferencedSymbol(*symbol);
      if (!emittedSymbolPaths.contains(symbol)) {
        emitError(sourceLocation(symbol->location))
            << "referenced slang symbol was not imported: "
            << getSymbolPath(*symbol);
        sawInvalidNode = true;
      }
    }

    if (!deferredBoundFunctions.empty()) {
      AttrTypeReplacer exactReferences;
      exactReferences.addReplacement([&](SymbolRefAttr reference)
                                         -> std::optional<Attribute> {
        auto found = deferredBoundFunctions.find(reference);
        if (found == deferredBoundFunctions.end())
          return std::nullopt;
        auto target = emittedSymbolPaths.find(found->second);
        if (target == emittedSymbolPaths.end())
          return std::nullopt; // The dependency import already diagnosed it.
        ArrayRef<std::string> path = target->second;
        SmallVector<FlatSymbolRefAttr> nested;
        for (StringRef component : path.drop_front())
          nested.push_back(
              FlatSymbolRefAttr::get(builder.getContext(), component));
        return SymbolRefAttr::get(builder.getContext(), path.front(), nested);
      });
      for (auto body : moduleBody.getOps<slangir::AssertionBodyOp>())
        body->walk([&](Operation *operation) {
          exactReferences.replaceElementsIn(operation);
        });
    }

    for (const PendingReference &pending : pendingReferences) {
      auto target = emittedSymbolPaths.find(pending.target);
      if (target == emittedSymbolPaths.end()) {
        pending.operation->emitError()
            << "referenced slang symbol was not imported: "
            << getSymbolPath(*pending.target);
        sawInvalidNode = true;
        continue;
      }

      ArrayRef<std::string> targetPath = target->second;
      assert(!targetPath.empty() && "imported symbol has no symbol path");

      SmallVector<FlatSymbolRefAttr> nested;
      for (StringRef component : targetPath.drop_front())
        nested.push_back(
            FlatSymbolRefAttr::get(builder.getContext(), component));
      auto reference =
          SymbolRefAttr::get(builder.getContext(), targetPath.front(), nested);
      if (pending.dimension) {
        auto original =
            pending.operation->getAttrOfType<ArrayAttr>(pending.attributeName);
        SmallVector<Attribute> dimensions(original.begin(), original.end());
        NamedAttrList dimension(
            cast<DictionaryAttr>(dimensions[*pending.dimension]));
        dimension.set(foreach_metadata::iteratorSymbol, reference);
        dimensions[*pending.dimension] =
            dimension.getDictionary(builder.getContext());
        pending.operation->setAttr(pending.attributeName,
                                   builder.getArrayAttr(dimensions));
      } else {
        pending.operation->setAttr(pending.attributeName, reference);
      }
    }
    for (const PendingReferenceArray &pending : pendingReferenceArrays) {
      SmallVector<Attribute> references;
      references.reserve(pending.targets.size());
      for (const slang::ast::Symbol *symbol : pending.targets) {
        auto target = emittedSymbolPaths.find(symbol);
        if (target == emittedSymbolPaths.end()) {
          pending.operation->emitError()
              << "referenced slang symbol was not imported: "
              << getSymbolPath(*symbol);
          sawInvalidNode = true;
          continue;
        }
        ArrayRef<std::string> targetPath = target->second;
        SmallVector<FlatSymbolRefAttr> nested;
        for (StringRef component : targetPath.drop_front())
          nested.push_back(
              FlatSymbolRefAttr::get(builder.getContext(), component));
        references.push_back(SymbolRefAttr::get(builder.getContext(),
                                                targetPath.front(), nested));
      }
      pending.operation->setAttr(pending.attributeName,
                                 builder.getArrayAttr(references));
    }
    for (const auto &[symbol, operation] : emittedSymbolOperations) {
      if (!isa<slangir::ClassTypeOp, slangir::GenericClassDefSymbolOp>(
              operation))
        continue;
      const auto &definition = sourceClassDefinition(*symbol);
      if (&definition == symbol)
        continue;
      auto definingOp = emittedSymbolOperations.find(&definition);
      if (definingOp != emittedSymbolOperations.end() &&
          !isa<slangir::SourceClassDefinitionSymbolOp>(definingOp->second))
        continue;
      auto target = emittedSymbolPaths.find(&definition);
      if (target == emittedSymbolPaths.end()) {
        operation->emitError("nested class has no imported lexical definition");
        sawInvalidNode = true;
        continue;
      }
      SmallVector<FlatSymbolRefAttr> nested;
      for (StringRef component :
           ArrayRef<std::string>(target->second).drop_front())
        nested.push_back(
            FlatSymbolRefAttr::get(builder.getContext(), component));
      operation->setAttr("lexical_definition",
                         SymbolRefAttr::get(builder.getContext(),
                                            target->second.front(), nested));
    }
    for (auto [assertion, event] : deferredAssertionClocks) {
      auto source = externalAssertionEvents.lookup(event);
      Operation *timing = source.context ? source.context : source.block;
      if (!timing)
        continue;
      sim::set<sim::metadata::VpiAssertionClock>(
          assertion, timing->getAttrOfType<IntegerAttr>("node_id"));
      // Checker instantiations may import the same bound context more than
      // once. Preparation will select the local clone for each assertion.
      if (source.context)
        sim::set<sim::metadata::VpiAssertionClockInferred>(
            assertion, builder.getBoolAttr(true));
    }
    return success(!sawInvalidNode);
  }

#define SLANG_AST_NODE(Category, Kind, CppType)                                \
  void handle(const slang::ast::CppType &node) {                               \
    if constexpr (isInvalidSemanticNode<slang::ast::CppType>)                  \
      recordInvalidNode(node, #CppType);                                       \
    else                                                                       \
      importNode<slangir::CppType##Op>(node);                                  \
  }
#include "talos/Dialect/Slang/SlangASTNodes.def"
#undef SLANG_AST_NODE

  void handle(const slang::ast::InvalidStatement &node) {
    recordInvalidNode(node, "InvalidStatement");
  }
  void handle(const slang::ast::InvalidExpression &node) {
    recordInvalidNode(node, "InvalidExpression");
  }
  void handle(const slang::ast::InvalidSymbol &node) {
    recordInvalidNode(node, "InvalidSymbol");
  }

private:
  /// The number this type shares with every type it matches under IEEE
  /// 1800-2017 6.22.1. Matching is not an equivalence Slang exposes as a key,
  /// so representatives are collected and each new type is matched against
  /// them. Cache exact AST type pointers so all members of the same enum and
  /// repeated uses of a typedef pay for matching only once.
  int64_t matchingTypeIdentity(const slang::ast::Type &type) {
    if (auto found = matchingTypeIdentities.find(&type);
        found != matchingTypeIdentities.end())
      return found->second;
    for (auto [index, representative] :
         llvm::enumerate(matchingTypeRepresentatives))
      if (type.isMatching(*representative)) {
        int64_t identity = static_cast<int64_t>(index);
        matchingTypeIdentities.try_emplace(&type, identity);
        return identity;
      }
    matchingTypeRepresentatives.push_back(&type);
    int64_t identity =
        static_cast<int64_t>(matchingTypeRepresentatives.size()) - 1;
    matchingTypeIdentities.try_emplace(&type, identity);
    return identity;
  }

  /// slang represents code it deliberately never elaborates - the unselected
  /// arm of a generate condition, the body of an uninstantiated module, an
  /// unspecialized generic class - with Invalid* placeholders, and suppresses
  /// the diagnostics that would describe them because that code is not part of
  /// the design. Such a placeholder says nothing about the design's validity;
  /// only one reached through elaborated code makes the AST unusable.
  template <typename Node>
  void recordInvalidNode(const Node &node, StringRef kind) {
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

  void importReferencedSymbol(const slang::ast::Symbol &symbol) {
    if (emittedSymbolPaths.contains(&symbol))
      return;

    const slang::ast::Symbol *parentSymbol = nullptr;
    if (const auto *parent = symbol.getHierarchicalParent()) {
      const auto &candidate = parent->asSymbol();
      if (&candidate != &symbol)
        parentSymbol = &candidate;
    }
    if (parentSymbol && !emittedSymbolPaths.contains(parentSymbol))
      importReferencedSymbol(*parentSymbol);
    if (emittedSymbolPaths.contains(&symbol))
      return;

    OpBuilder::InsertionGuard guard(builder);
    SmallVector<std::string, 8> savedPath = std::move(currentSymbolPath);
    currentSymbolPath.clear();
    if (parentSymbol) {
      auto parentOperation = emittedSymbolOperations.find(parentSymbol);
      auto parentPath = emittedSymbolPaths.find(parentSymbol);
      if (parentOperation != emittedSymbolOperations.end() &&
          parentPath != emittedSymbolPaths.end()) {
        Operation *operation = parentOperation->second;
        assert(operation->getNumRegions() == 1 &&
               !operation->getRegion(0).empty());
        builder.setInsertionPointToEnd(&operation->getRegion(0).front());
        currentSymbolPath.assign(parentPath->second.begin(),
                                 parentPath->second.end());
      }
    }
    symbol.visit(*this);
    currentSymbolPath = std::move(savedPath);
  }

  bool isCompilerOwned(slang::SourceLocation location) const {
    if (!location.valid())
      return false;
    return llvm::is_contained(
        compilerBuffers, sourceManager.getFullyExpandedLoc(location).buffer());
  }

  Location fileLocation(slang::SourceLocation location) const {
    if (!location.valid())
      return UnknownLoc::get(builder.getContext());
    slang::SourceLocation fileLoc = sourceManager.getFullyExpandedLoc(location);
    if (!sourceManager.isFileLoc(fileLoc))
      fileLoc = sourceManager.getFullyOriginalLoc(location);
    if (!fileLoc.valid() || !sourceManager.isFileLoc(fileLoc) ||
        isCompilerOwned(fileLoc))
      return UnknownLoc::get(builder.getContext());
    return FileLineColLoc::get(builder.getContext(),
                               sourceManager.getFileName(fileLoc),
                               sourceManager.getLineNumber(fileLoc),
                               sourceManager.getColumnNumber(fileLoc));
  }

  Location sourceLocation(slang::SourceLocation location) const {
    Location expanded = fileLocation(location);
    if (!location.valid() || !sourceManager.isMacroLoc(location))
      return expanded;
    Location original =
        fileLocation(sourceManager.getFullyOriginalLoc(location));
    return CallSiteLoc::get(original, expanded);
  }

  std::optional<TypeAttr> sourceRangeAttr(slang::SourceRange range,
                                          bool useOriginalLocations = false) {
    slang::SourceLocation start = range.start();
    slang::SourceLocation end = range.end();
    if (useOriginalLocations) {
      start = sourceManager.getFullyOriginalLoc(start);
      end = sourceManager.getFullyOriginalLoc(end);
    } else {
      start = sourceManager.getFullyExpandedLoc(start);
      end = sourceManager.getFullyExpandedLoc(end);
    }
    if (!start.valid() || !end.valid() || !sourceManager.isFileLoc(start) ||
        !sourceManager.isFileLoc(end) || isCompilerOwned(start) ||
        isCompilerOwned(end))
      return std::nullopt;

    auto type = slangir::SourceRangeType::get(
        builder.getContext(),
        builder.getStringAttr(sourceManager.getFileName(start)),
        static_cast<uint32_t>(sourceManager.getLineNumber(start)),
        static_cast<uint32_t>(sourceManager.getColumnNumber(start)),
        builder.getStringAttr(sourceManager.getFileName(end)),
        static_cast<uint32_t>(sourceManager.getLineNumber(end)),
        static_cast<uint32_t>(sourceManager.getColumnNumber(end)),
        builder.getStringAttr(sourceManager.isMacroLoc(range.start())
                                  ? sourceManager.getMacroName(range.start())
                                  : std::string_view{}));
    return TypeAttr::get(type);
  }

  ArrayAttr macroExpansionStack(slang::SourceLocation location) {
    SmallVector<Attribute> frames;
    while (location.valid() && sourceManager.isMacroLoc(location)) {
      NamedAttrList frame;
      std::string_view name = sourceManager.getMacroName(location);
      if (!name.empty())
        frame.set("name", builder.getStringAttr(name));

      slang::SourceLocation original = sourceManager.getOriginalLoc(location);
      if (std::optional<TypeAttr> definition =
              sourceRangeAttr(slang::SourceRange(original, original),
                              /*useOriginalLocations=*/true))
        frame.set("definition", *definition);

      slang::SourceRange expansion = sourceManager.getExpansionRange(location);
      if (std::optional<TypeAttr> invocation = sourceRangeAttr(expansion))
        frame.set("invocation", *invocation);

      frames.push_back(DictionaryAttr::get(builder.getContext(), frame));
      location = sourceManager.getExpansionLoc(location);
    }
    return builder.getArrayAttr(frames);
  }

  struct ArrayQueryDimension {
    StringRef kind;
    bool unpacked;
    int64_t left = 0;
    int64_t right = 0;
    const slang::ast::Type *indexType = nullptr;
  };

  struct ArrayQueryDimensionInventory {
    SmallVector<ArrayQueryDimension, 4> unpacked;
    SmallVector<ArrayQueryDimension, 2> packed;
    bool sawAlias = false;
  };

  bool collectArrayQueryDimensions(
      const slang::ast::Type &type, ArrayQueryDimensionInventory &inventory,
      llvm::SmallPtrSetImpl<const slang::ast::Type *> &activeAliases) {
    using SK = slang::ast::SymbolKind;
    if (type.kind == SK::TypeAlias) {
      inventory.sawAlias = true;
      if (!activeAliases.insert(&type).second)
        return false;
      const auto &alias = type.as<slang::ast::TypeAliasType>();
      bool complete = collectArrayQueryDimensions(alias.targetType.getType(),
                                                  inventory, activeAliases);
      activeAliases.erase(&type);
      return complete;
    }

    // A run of dimensions written on one declaration keeps its outer-to-inner
    // order. The type named by that declaration is expanded first, however,
    // so recurse through a trailing alias before appending the whole run.
    SmallVector<ArrayQueryDimension, 4> localUnpacked;
    const slang::ast::Type *element = &type;
    while (true) {
      switch (element->kind) {
      case SK::FixedSizeUnpackedArrayType: {
        const auto &array =
            element->as<slang::ast::FixedSizeUnpackedArrayType>();
        localUnpacked.push_back(
            {"fixed", true, array.range.left, array.range.right});
        element = &array.elementType;
        continue;
      }
      case SK::DynamicArrayType: {
        const auto &array = element->as<slang::ast::DynamicArrayType>();
        localUnpacked.push_back({"dynamic", true});
        element = &array.elementType;
        continue;
      }
      case SK::AssociativeArrayType: {
        const auto &array = element->as<slang::ast::AssociativeArrayType>();
        if (!array.indexType)
          return false;
        localUnpacked.push_back({"associative", true, 0, 0, array.indexType});
        element = &array.elementType;
        continue;
      }
      case SK::QueueType: {
        const auto &array = element->as<slang::ast::QueueType>();
        localUnpacked.push_back({"queue", true});
        element = &array.elementType;
        continue;
      }
      case SK::DPIOpenArrayType: {
        const auto &array = element->as<slang::ast::DPIOpenArrayType>();
        if (array.isPacked)
          break;
        localUnpacked.push_back({"open", true});
        element = &array.elementType;
        continue;
      }
      default:
        break;
      }
      break;
    }
    if (!localUnpacked.empty()) {
      if (!collectArrayQueryDimensions(*element, inventory, activeAliases))
        return false;
      inventory.unpacked.append(localUnpacked);
      return true;
    }

    SmallVector<ArrayQueryDimension, 2> localPacked;
    element = &type;
    while (element->kind == SK::PackedArrayType ||
           (element->kind == SK::DPIOpenArrayType &&
            element->as<slang::ast::DPIOpenArrayType>().isPacked)) {
      if (element->kind == SK::PackedArrayType) {
        const auto &array = element->as<slang::ast::PackedArrayType>();
        localPacked.push_back(
            {"fixed", false, array.range.left, array.range.right});
        element = &array.elementType;
      } else {
        const auto &array = element->as<slang::ast::DPIOpenArrayType>();
        localPacked.push_back({"open", false});
        element = &array.elementType;
      }
    }
    if (!localPacked.empty()) {
      if (!collectArrayQueryDimensions(*element, inventory, activeAliases))
        return false;
      inventory.packed.append(localPacked);
      return true;
    }

    if (type.kind == SK::StringType) {
      inventory.packed.push_back({"string", false});
      return true;
    }
    if (type.kind == SK::EnumType) {
      uint64_t width = type.getBitWidth();
      if (width)
        inventory.packed.push_back(
            {"fixed", false, static_cast<int64_t>(width - 1), 0});
      return true;
    }
    if (type.kind == SK::PredefinedIntegerType) {
      slang::ConstantRange range = type.getFixedRange();
      inventory.packed.push_back({"fixed", false, range.left, range.right});
      return true;
    }
    if (type.kind == SK::PackedStructType || type.kind == SK::PackedUnionType) {
      uint64_t width = type.getBitWidth();
      if (width)
        inventory.packed.push_back(
            {"fixed", false, static_cast<int64_t>(width - 1), 0});
      return true;
    }
    // A scalar bit / logic / reg and every nonarray unpacked type contribute
    // no query dimension. Any alias layers above them have still been fully
    // inventoried.
    return !type.isArray();
  }

  ArrayAttr getArrayQueryDimensions(const slang::ast::Type &type) {
    if (auto found = arrayQueryDimensionCache.find(&type);
        found != arrayQueryDimensionCache.end())
      return found->second;

    ArrayQueryDimensionInventory inventory;
    llvm::SmallPtrSet<const slang::ast::Type *, 4> activeAliases;
    if (!collectArrayQueryDimensions(type, inventory, activeAliases) ||
        !inventory.sawAlias) {
      arrayQueryDimensionCache.try_emplace(&type, ArrayAttr{});
      return {};
    }

    SmallVector<Attribute> dimensions;
    dimensions.reserve(inventory.unpacked.size() + inventory.packed.size());
    auto append = [&](const ArrayQueryDimension &dimension) {
      NamedAttrList descriptor;
      descriptor.set("kind", builder.getStringAttr(dimension.kind));
      descriptor.set("unpacked", builder.getBoolAttr(dimension.unpacked));
      if (dimension.kind == "fixed") {
        descriptor.set("left", builder.getI64IntegerAttr(dimension.left));
        descriptor.set("right", builder.getI64IntegerAttr(dimension.right));
      }
      if (dimension.indexType)
        descriptor.set("index_type", TypeAttr::get(typeConverter.convert(
                                         *dimension.indexType)));
      dimensions.push_back(builder.getDictionaryAttr(descriptor));
    };
    llvm::for_each(inventory.unpacked, append);
    llvm::for_each(inventory.packed, append);
    ArrayAttr result = builder.getArrayAttr(dimensions);
    arrayQueryDimensionCache.try_emplace(&type, result);
    return result;
  }

  /// Freeze every typedef layer before SlangTypeConverter canonicalizes the
  /// type. Each descriptor names the VPI semantic-child path and the ordered
  /// alias chain written at that layer. Keeping paths separate from the type
  /// payload handles aliases nested below arrays and aggregate fields without
  /// introducing executable wrapper types.
  ArrayAttr getVPITypedefLayers(const slang::ast::Type &root) {
    if (auto found = vpiTypedefLayerCache.find(&root);
        found != vpiTypedefLayerCache.end())
      return found->second;

    SmallVector<Attribute> layers;
    SmallVector<int64_t, 8> path;
    llvm::SmallPtrSet<const slang::ast::Type *, 8> active;
    std::function<bool(const slang::ast::Type &)> collect =
        [&](const slang::ast::Type &type) -> bool {
      using SK = slang::ast::SymbolKind;
      if (!active.insert(&type).second)
        return false;
      SmallVector<Attribute, 2> aliases;
      const slang::ast::Type *current = &type;
      while (current->kind == SK::TypeAlias) {
        const auto &alias = current->as<slang::ast::TypeAliasType>();
        // Slang also uses TypeAliasType for a type parameter's effective
        // type. Only a declared typedef contributes a vpiTypedefAlias link
        // (IEEE 1800-2023 37.25, 37.28).
        const auto *scope = alias.getParentScope();
        const auto *syntax = alias.getSyntax();
        const auto *symbol =
            scope && (!syntax ||
                      syntax->kind !=
                          slang::syntax::SyntaxKind::TypedefDeclaration)
                ? scope->find(alias.name)
                : nullptr;
        if (!symbol || symbol->kind != SK::TypeParameter ||
            &symbol->as<slang::ast::TypeParameterSymbol>().getTypeAlias() !=
                &alias)
          aliases.push_back(getSemanticSymbolReference(alias));
        current = &alias.targetType.getType();
        if (!active.insert(current).second) {
          active.erase(&type);
          return false;
        }
      }
      if (!aliases.empty()) {
        NamedAttrList descriptor;
        descriptor.set("path", builder.getDenseI64ArrayAttr(path));
        descriptor.set("aliases", builder.getArrayAttr(aliases));
        layers.push_back(builder.getDictionaryAttr(descriptor));
      }

      auto descend = [&](int64_t child, const slang::ast::Type &nested) {
        path.push_back(child);
        bool complete = collect(nested);
        path.pop_back();
        return complete;
      };
      bool complete = true;
      switch (current->kind) {
      case SK::EnumType:
        complete = descend(0, current->as<slang::ast::EnumType>().baseType);
        break;
      case SK::PackedArrayType:
        complete =
            descend(0, current->as<slang::ast::PackedArrayType>().elementType);
        break;
      case SK::FixedSizeUnpackedArrayType:
        complete = descend(
            0,
            current->as<slang::ast::FixedSizeUnpackedArrayType>().elementType);
        break;
      case SK::DynamicArrayType:
        complete =
            descend(0, current->as<slang::ast::DynamicArrayType>().elementType);
        break;
      case SK::DPIOpenArrayType:
        complete =
            descend(0, current->as<slang::ast::DPIOpenArrayType>().elementType);
        break;
      case SK::QueueType:
        complete = descend(0, current->as<slang::ast::QueueType>().elementType);
        break;
      case SK::AssociativeArrayType: {
        const auto &array = current->as<slang::ast::AssociativeArrayType>();
        if (array.indexType)
          complete = descend(0, *array.indexType);
        if (complete)
          complete = descend(1, array.elementType);
        break;
      }
      case SK::PackedStructType:
      case SK::UnpackedStructType:
      case SK::PackedUnionType:
      case SK::UnpackedUnionType: {
        const slang::ast::Scope *scope = nullptr;
        if (current->kind == SK::PackedStructType)
          scope = &current->as<slang::ast::PackedStructType>();
        else if (current->kind == SK::UnpackedStructType)
          scope = &current->as<slang::ast::UnpackedStructType>();
        else if (current->kind == SK::PackedUnionType)
          scope = &current->as<slang::ast::PackedUnionType>();
        else
          scope = &current->as<slang::ast::UnpackedUnionType>();
        for (const slang::ast::FieldSymbol &field :
             scope->membersOfType<slang::ast::FieldSymbol>()) {
          if (!descend(field.fieldIndex, field.getType())) {
            complete = false;
            break;
          }
        }
        break;
      }
      default:
        break;
      }
      // The alias walk inserts every node it crosses; remove the whole chain
      // before returning so a legal repeated type in a sibling field is not
      // mistaken for recursion.
      current = &type;
      active.erase(current);
      while (current->kind == SK::TypeAlias) {
        current =
            &current->as<slang::ast::TypeAliasType>().targetType.getType();
        active.erase(current);
      }
      return complete;
    };
    if (!collect(root) || layers.empty()) {
      vpiTypedefLayerCache.try_emplace(&root, ArrayAttr{});
      return {};
    }
    ArrayAttr result = builder.getArrayAttr(layers);
    vpiTypedefLayerCache.try_emplace(&root, result);
    return result;
  }

  template <typename Node>
  const slang::ast::Type *getUncanonicalizedSemanticType(const Node &node) {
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

  void appendDeclaredSelections(const slang::ast::Type &source,
                                NamedAttrList &attrs) {
    if (!enableUPF || !source.isIntegral() || source.getBitWidth() > 4096)
      return;
    if (auto found = declaredSelectionsCache.find(&source);
        found != declaredSelectionsCache.end()) {
      attrs.set("declared_selection_types", found->second.first);
      attrs.set("declared_selection_signedness", found->second.second);
      return;
    }
    // IEEE 1801-2018 5.4 evaluates HDL selections with the HDL's types.
    // Canonical storage types erase typedef boundaries that affect both row
    // signedness and the bounds of subsequent packed selections. Freeze each
    // legal element-selection stage while Slang's declared types still exist.
    SmallVector<Attribute> types;
    SmallVector<bool> signs;
    slang::ast::TypeProvider provider(selectionTypeAllocator);
    const slang::ast::Type *current = &source;
    bool sign = isWholeTypeSigned(source);
    for (unsigned depth = 0; depth <= 256; ++depth) {
      types.push_back(TypeAttr::get(typeConverter.convert(*current)));
      signs.push_back(sign);
      const auto &type = unwrapTypeAliases(*current);
      if (type.kind == slang::ast::SymbolKind::PackedArrayType) {
        const auto &element =
            type.as<slang::ast::PackedArrayType>().elementType;
        bool named = element.kind == slang::ast::SymbolKind::TypeAlias;
        current = !named && isWholeTypeSigned(type)
                      ? &element.makeUnsigned(provider)
                      : &element;
        sign = named && isWholeTypeSigned(element);
      } else if (type.isIntegral() && !type.isScalar()) {
        current = type.isFourState() ? &compilation.getLogicType()
                                     : &compilation.getBitType();
        sign = false;
      } else {
        break;
      }
    }
    auto typeArray = builder.getArrayAttr(types);
    auto signArray = builder.getDenseBoolArrayAttr(signs);
    declaredSelectionsCache.try_emplace(&source, typeArray, signArray);
    attrs.set("declared_selection_types", typeArray);
    attrs.set("declared_selection_signedness", signArray);
  }

  template <typename Node>
  slang::SourceRange getSourceRange(const Node &node) const {
    if constexpr (requires { node.sourceRange; }) {
      return node.sourceRange;
    } else if constexpr (std::derived_from<Node, slang::ast::Symbol>) {
      if (const auto *syntax = node.getSyntax())
        return syntax->sourceRange();
      return {node.location, node.location};
    } else if constexpr (requires { node.syntax; }) {
      if (node.syntax)
        return node.syntax->sourceRange();
      return {};
    } else {
      return {};
    }
  }

  template <typename Node>
  std::optional<Type> getSemanticType(const Node &node) {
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

  void appendStableTypeIdentity(
      llvm::raw_ostream &stream, const slang::ast::Type &type,
      llvm::SmallPtrSetImpl<const slang::ast::Type *> &active) {
    const slang::ast::Type &canonical = type.getCanonicalType();
    std::string path = canonical.getHierarchicalPath();
    std::string spelling = canonical.toString();
    stream << static_cast<uint32_t>(canonical.kind) << ':' << path.size() << ':'
           << path << ':' << spelling.size() << ':' << spelling;
    if (const auto *scope = canonical.getParentScope())
      if (uint32_t unit =
              compilationUnitOrdinals.lookup(scope->getCompilationUnit()))
        stream << "[unit:" << unit << ']';
    if (!active.insert(&canonical).second)
      return;
    if (const auto *scope = canonical.getParentScope())
      if (const auto *owner =
              scope->asSymbol().as_if<slang::ast::ClassType>()) {
        stream << "[enclosing-class:";
        appendStableTypeIdentity(stream, *owner, active);
        stream << ']';
      }
    if (const slang::ast::Type *element = canonical.getArrayElementType()) {
      stream << "[element:";
      appendStableTypeIdentity(stream, *element, active);
      stream << ']';
    }
    if (const slang::ast::Type *index = canonical.getAssociativeIndexType()) {
      stream << "[index:";
      appendStableTypeIdentity(stream, *index, active);
      stream << ']';
    }
    if (canonical.kind == slang::ast::SymbolKind::ClassType) {
      const auto &classType = canonical.as<slang::ast::ClassType>();
      for (const slang::ast::Symbol *parameter : classType.genericParameters) {
        stream << "[parameter:" << static_cast<uint32_t>(parameter->kind)
               << ':';
        if (parameter->kind == slang::ast::SymbolKind::Parameter) {
          const auto &value = parameter->as<slang::ast::ParameterSymbol>();
          std::string valueString = value.getValue().toString(
              std::numeric_limits<slang::bitwidth_t>::max(), true, true);
          stream << valueString.size() << ':' << valueString;
        } else if (parameter->kind == slang::ast::SymbolKind::TypeParameter) {
          const auto &typeParameter =
              parameter->as<slang::ast::TypeParameterSymbol>();
          appendStableTypeIdentity(stream, typeParameter.targetType.getType(),
                                   active);
        }
        stream << ']';
      }
    }
    active.erase(&canonical);
  }

  std::string
  getStableSpecializationKey(const slang::ast::ClassType &specialization) {
    std::string key;
    llvm::raw_string_ostream stream(key);
    if (specialization.genericClass)
      stream << specialization.genericClass->getHierarchicalPath();
    llvm::SmallPtrSet<const slang::ast::Type *, 8> active;
    for (const slang::ast::Symbol *parameter :
         specialization.genericParameters) {
      stream << '\0' << static_cast<uint32_t>(parameter->kind) << ':';
      if (parameter->kind == slang::ast::SymbolKind::Parameter) {
        const auto &value = parameter->as<slang::ast::ParameterSymbol>();
        std::string valueString = value.getValue().toString(
            std::numeric_limits<slang::bitwidth_t>::max(), true, true);
        stream << valueString.size() << ':' << valueString;
      } else if (parameter->kind == slang::ast::SymbolKind::TypeParameter) {
        const auto &typeParameter =
            parameter->as<slang::ast::TypeParameterSymbol>();
        appendStableTypeIdentity(stream, typeParameter.targetType.getType(),
                                 active);
      }
    }
    return key;
  }

  ArrayRef<const slang::ast::ClassType *>
  orderedSpecializations(const slang::ast::GenericClassDefSymbol &generic) {
    auto [entry, inserted] = classSpecializations.try_emplace(&generic);
    if (inserted) {
      // Slang's specialization map has no iteration order. Sorting by
      // exact argument identity also disambiguates nominal arguments that
      // have identical display names in separate compilation units.
      SmallVector<std::pair<std::string, const slang::ast::ClassType *>> keyed;
      llvm::StringMap<unsigned> displayCounts;
      for (const auto &type : generic.specializations()) {
        const auto &specialization = type.as<slang::ast::ClassType>();
        keyed.emplace_back(getStableSpecializationKey(specialization),
                           &specialization);
        ++displayCounts[specialization.getHierarchicalPath()];
      }
      llvm::sort(keyed, [](const auto &lhs, const auto &rhs) {
        return lhs.first < rhs.first;
      });
      entry->second.reserve(keyed.size());
      for (auto [index, alternative] : llvm::enumerate(keyed)) {
        const auto *specialization = alternative.second;
        entry->second.push_back(specialization);
        if (displayCounts.lookup(specialization->getHierarchicalPath()) > 1)
          specializationOrdinals[specialization] = index + 1;
      }
    }
    return entry->second;
  }

  static const slang::ast::Scope *
  declarationScope(const slang::ast::Symbol &symbol) {
    const auto *parent = symbol.getParentScope();
    if (parent &&
        parent->asSymbol().kind == slang::ast::SymbolKind::AnonymousProgram)
      return parent->asSymbol().getParentScope();
    return parent;
  }

  /// Gives `path`, the authored spelling of `symbol`'s path, the separators of
  /// any unnamed program it passes through, and returns the private class
  /// discriminator segment of its compiler path, or an empty string.
  std::string qualifyClassAndProgramPath(const slang::ast::Symbol &symbol,
                                         std::string &path) {
    using slang::ast::SymbolKind;
    std::string discriminator;
    llvm::raw_string_ostream stream(discriminator);
    for (const auto *current = &symbol; current;) {
      const auto *parent = current->getParentScope();
      if (current->kind == SymbolKind::ClassType) {
        const auto &type = current->as<slang::ast::ClassType>();
        if (type.genericClass) {
          (void)orderedSpecializations(*type.genericClass);
          if (uint32_t ordinal = specializationOrdinals.lookup(&type))
            stream << 's' << ordinal;
        }
      }
      if ((current->kind == SymbolKind::ClassType ||
           current->kind == SymbolKind::GenericClassDef) &&
          ambiguousUnitClassNames.contains(current->name)) {
        const auto *declaring = declarationScope(*current);
        if (declaring)
          if (const auto *unit =
                  declaring->asSymbol()
                      .as_if<slang::ast::CompilationUnitSymbol>())
            stream << 'u' << compilationUnitOrdinals.lookup(unit);
      }
      if (!parent)
        break;
      // IEEE 1800-2023 24.6. An unnamed program shares the enclosing
      // namespace, including its separator in the authored path.
      if (current != &symbol && current->kind == SymbolKind::AnonymousProgram) {
        if (parent->asSymbol().kind == SymbolKind::CompilationUnit &&
            StringRef(path).starts_with(".")) {
          path.erase(0, 1);
        } else if (parent->asSymbol().kind == SymbolKind::Package) {
          std::string enclosing = parent->asSymbol().getHierarchicalPath();
          StringRef suffix(path);
          if (suffix.consume_front(enclosing) && suffix.starts_with("."))
            path.replace(enclosing.size(), 1, "::");
        }
      }
      current = &parent->asSymbol();
    }
    if (discriminator.empty())
      return {};
    return (privateClassPathPrefix + Twine(discriminator) + ".").str();
  }

  /// A symbol's compiler path, which identifies it in IR maps, and the
  /// authored spelling that user-visible output prints. They differ only by
  /// the private components of ClassPath.h.
  struct SymbolPath {
    std::string compiler;
    std::string authored;
  };

  std::string getSymbolPath(const slang::ast::Symbol &symbol) {
    return getSymbolPaths(symbol).compiler;
  }

  SymbolPath getSymbolPaths(const slang::ast::Symbol &symbol) {
    if (auto found = resolvedSymbolPaths.find(&symbol);
        found != resolvedSymbolPaths.end())
      return found->second;

    if (std::string authored = symbol.getHierarchicalPath();
        !authored.empty()) {
      std::string path = qualifyClassAndProgramPath(symbol, authored);
      path += authored;
      // Slang's display paths can omit lexical block and compilation-unit
      // identity. Bind references to an exact symbol and disambiguate the
      // corresponding compiler paths when two declarations share a spelling.
      auto isInCompilationUnit = [](const slang::ast::Symbol &declaration) {
        const auto *scope = declarationScope(declaration);
        return scope && scope->asSymbol().kind ==
                            slang::ast::SymbolKind::CompilationUnit;
      };
      bool needsExactPath =
          symbol.kind == slang::ast::SymbolKind::Variable ||
          ((symbol.kind == slang::ast::SymbolKind::Subroutine ||
            symbol.kind == slang::ast::SymbolKind::Net) &&
           isInCompilationUnit(symbol));
      if (symbol.kind == slang::ast::SymbolKind::FormalArgument)
        if (const auto *scope = symbol.getParentScope())
          needsExactPath =
              scope->asSymbol().kind == slang::ast::SymbolKind::Subroutine &&
              isInCompilationUnit(scope->asSymbol());
      if (needsExactPath) {
        // IEEE 1800-2023 9.3.4: the items of an unnamed block cannot be
        // referenced hierarchically, and the display path omits the block.
        // Such an item never takes the path of a member of the nearest
        // named scope, whichever declaration is visited first.
        const slang::ast::Scope *named = symbol.getParentScope();
        while (named &&
               named->asSymbol().kind ==
                   slang::ast::SymbolKind::StatementBlock &&
               named->asSymbol().name.empty())
          named = named->asSymbol().getParentScope();
        bool shadowed = false;
        if (const slang::ast::Symbol *member =
                named && named != symbol.getParentScope()
                    ? named->find(symbol.name)
                    : nullptr;
            member && member != &symbol) {
          shadowed = true;
        } else {
          auto [claimed, inserted] =
              claimedDeclarationPaths.try_emplace(path, &symbol);
          shadowed = !inserted && claimed->second != &symbol;
        }
        if (shadowed)
          path += (privateShadowPathComponent + Twine(nextShadowedSymbolId++))
                      .str();
      }
      return resolvedSymbolPaths
          .try_emplace(&symbol,
                       SymbolPath{std::move(path), std::move(authored)})
          .first->second;
    }

    SymbolPath path;
    if (const auto *parent = symbol.getHierarchicalParent()) {
      const auto &parentSymbol = parent->asSymbol();
      if (&parentSymbol != &symbol)
        path = getSymbolPaths(parentSymbol);
    }
    std::string anonymous = "$anon." + std::to_string(nextAnonymousSymbolId++);
    for (std::string *spelling : {&path.compiler, &path.authored}) {
      if (!spelling->empty())
        *spelling += '.';
      *spelling += anonymous;
    }
    return resolvedSymbolPaths.try_emplace(&symbol, std::move(path))
        .first->second;
  }

  /// Sets `pathName` to a compiler path and, where its authored spelling
  /// differs, `displayPathName` to that spelling.
  void setSymbolPath(NamedAttrList &attrs, const SymbolPath &path,
                     StringAttr pathName, StringAttr displayPathName) {
    attrs.set(pathName, builder.getStringAttr(path.compiler));
    if (path.authored != path.compiler)
      attrs.set(displayPathName, builder.getStringAttr(path.authored));
  }

  void setHierarchicalName(NamedAttrList &attrs, const SymbolPath &path) {
    setSymbolPath(attrs, path, builder.getStringAttr("hierarchical_name"),
                  builder.getStringAttr("display_hierarchical_name"));
  }

  void addClassSpecializationName(NamedAttrList &attrs,
                                  const slang::ast::ClassType &type) {
    using namespace slang::ast;
    if (!type.genericClass &&
        type.name.find_first_of(".:") == std::string_view::npos)
      return;
    std::string hierarchy = type.getHierarchicalPath();
    StringRef local(hierarchy);
    if (const Scope *scope = type.getParentScope()) {
      const Symbol &parent = scope->asSymbol();
      if (parent.kind != SymbolKind::CompilationUnit &&
          parent.kind != SymbolKind::Root) {
        if (parent.kind == SymbolKind::AnonymousProgram &&
            local.starts_with(".")) {
          local = local.drop_front();
        } else {
          std::string path = parent.getHierarchicalPath();
          if (!local.consume_front(path) ||
              (!local.consume_front("::") && !local.consume_front(".")))
            return;
        }
      }
    }
    std::string name = local.str();
    if (llvm::any_of(type.genericParameters, [](const Symbol *parameter) {
          const auto *value = parameter->as_if<ParameterSymbol>();
          return value && value->getValue().isString();
        })) {
      TypePrinter original;
      original.appendParameters(type.genericParameters, false);
      std::string parameters = original.toString();
      StringRef className(local);
      if (!className.consume_back(parameters))
        return;
      name = className.str();
      llvm::raw_string_ostream stream(name);
      stream << "#(";
      for (auto [index, parameter] : llvm::enumerate(type.genericParameters)) {
        if (index != 0)
          stream << ',';
        if (const auto *argument = parameter->as_if<TypeParameterSymbol>()) {
          TypePrinter printer;
          printer.append(argument->targetType.getType());
          stream << printer.toString();
          continue;
        }
        const auto &value = parameter->as<ParameterSymbol>().getValue();
        if (!value.isString()) {
          stream << value.toString();
          continue;
        }
        // ConstantValue::toString encloses string values in raw quotes.
        // Preserve the actual string with SystemVerilog literal escapes.
        stream << '"';
        for (unsigned char ch : value.str()) {
          if (ch == '\\' || ch == '"')
            stream << '\\' << char(ch);
          else if (ch < ' ' || ch > '~')
            stream << '\\' << (ch >> 6) << ((ch >> 3) & 7) << (ch & 7);
          else
            stream << char(ch);
        }
        stream << '"';
      }
      stream << ')';
    }
    // The image can derive ordinary local names from the hierarchy. Carry
    // the AST-derived spelling only when a separator would alter the result.
    StringRef full(hierarchy);
    size_t dot = full.rfind('.');
    size_t scope = full.rfind("::");
    size_t start = 0;
    if (scope != StringRef::npos && (dot == StringRef::npos || scope > dot))
      start = scope + 2;
    else if (dot != StringRef::npos)
      start = dot + 1;
    if (full.drop_front(start) != name)
      attrs.set(classVPILocalNameAttr, builder.getStringAttr(name));
  }

  StringAttr getInternalSymbolName(const slang::ast::Symbol &symbol) {
    if (auto found = internalSymbolNames.find(&symbol);
        found != internalSymbolNames.end())
      return found->second;

    std::string name = "s" + std::to_string(nextInternalSymbolId++);
    if (!symbol.name.empty()) {
      name += '.';
      name += symbol.name;
    }
    StringAttr attr = builder.getStringAttr(name);
    internalSymbolNames.try_emplace(&symbol, attr);
    return attr;
  }

  SymbolRefAttr getInternalSymbolReference(const slang::ast::Symbol &symbol) {
    SmallVector<StringAttr, 8> components;
    const slang::ast::Symbol *current = &symbol;
    while (current) {
      components.push_back(getInternalSymbolName(*current));
      const auto *parent = current->getHierarchicalParent();
      if (!parent)
        break;
      const auto &parentSymbol = parent->asSymbol();
      current = &parentSymbol == current ? nullptr : &parentSymbol;
    }
    std::ranges::reverse(components);
    assert(!components.empty());
    SmallVector<FlatSymbolRefAttr, 8> nested;
    for (StringAttr component : ArrayRef(components).drop_front())
      nested.push_back(FlatSymbolRefAttr::get(component));
    return SymbolRefAttr::get(components.front(), nested);
  }

  SymbolRefAttr getSemanticSymbolReference(const slang::ast::Symbol &symbol) {
    semanticDependencies.push_back(&symbol);
    return getInternalSymbolReference(symbol);
  }

  template <typename Op>
  void setReferencedSymbol(NamedAttrList &attrs,
                           const slang::ast::Symbol &symbol) {
    OperationName operationName(Op::getOperationName(), builder.getContext());
    setSymbolReference(attrs, symbol,
                       Op::getReferencedSymbolAttrName(operationName),
                       Op::getReferencedPathAttrName(operationName));
  }

  const slang::ast::Scope *getCurrentScope() const {
    return currentScopes.empty() ? nullptr : currentScopes.back();
  }

  const slang::ast::Expression *getAssertionDefaultDisable(
      const slang::ast::ConcurrentAssertionStatement &assertion) const {
    // Default disable iff applies to concurrent assertions (IEEE 1800-2023
    // 16.15, LRM 32213–32215). Expect is a procedural blocking statement
    // (16.17, LRM 32685–32687) and takes disable iff from its property_spec.
    if (assertion.assertionKind == slang::ast::AssertionKind::Expect)
      return nullptr;
    if (const slang::ast::Scope *scope = getCurrentScope())
      return compilation.getDefaultDisable(*scope);
    return nullptr;
  }

  /// The default disable a checker without its own takes from the context of
  /// its instantiation, for a formal defaulted to $inferred_disable (16.14.7,
  /// 17.2). A nested checker can take it from further out.
  const slang::ast::Expression *getInstantiationDefaultDisable() const {
    const slang::ast::Scope *scope = getCurrentScope();
    while (scope) {
      if (const slang::ast::Expression *disable =
              compilation.getDefaultDisable(*scope))
        return scope == getCurrentScope() ? nullptr : disable;
      const slang::ast::Symbol &symbol = scope->asSymbol();
      if (symbol.kind == slang::ast::SymbolKind::GenerateBlock ||
          symbol.kind == slang::ast::SymbolKind::GenerateBlockArray) {
        scope = symbol.getParentScope();
        continue;
      }
      const auto *body = symbol.as_if<slang::ast::CheckerInstanceBodySymbol>();
      if (!body || !body->parentInstance)
        return nullptr;
      scope = body->parentInstance->getParentScope();
    }
    return nullptr;
  }

  template <typename Op>
  void addDefaultClocking(NamedAttrList &attrs,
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

  static const slang::ast::Scope *
  getProcedureAnalysisScope(const slang::ast::Symbol &symbol) {
    const auto *scope = symbol.getParentScope();
    // Slang publishes generate members in their containing analyzed scope.
    while (scope &&
           (scope->asSymbol().kind == slang::ast::SymbolKind::GenerateBlock ||
            scope->asSymbol().kind == slang::ast::SymbolKind::GenerateBlockArray))
      scope = scope->asSymbol().getParentScope();
    return scope;
  }

  const slang::analysis::AnalyzedProcedure *
  getAnalyzedProcedure(const slang::ast::Symbol &symbol) {
    if (symbol.kind == slang::ast::SymbolKind::Subroutine)
      return analysisManager.getAnalyzedSubroutine(
          symbol.as<slang::ast::SubroutineSymbol>());

    const auto *scope = getProcedureAnalysisScope(symbol);
    if (!scope)
      return nullptr;
    if (indexedAnalysisScopes.insert(scope).second)
      if (const slang::analysis::AnalyzedScope *analyzed =
              analysisManager.getAnalyzedScope(*scope))
        for (const slang::analysis::AnalyzedProcedure &procedure :
             analyzed->procedures)
          analyzedProcedures.try_emplace(procedure.analyzedSymbol, &procedure);
    auto found = analyzedProcedures.find(&symbol);
    return found == analyzedProcedures.end() ? nullptr : found->second;
  }

  void cacheContextualAssertionClocks(const slang::ast::Symbol &symbol) {
    if (!analyzedAssertionProcedures.insert(&symbol).second)
      return;
    const slang::analysis::AnalyzedProcedure *procedure =
        getAnalyzedProcedure(symbol);
    const slang::ast::TimingControl *clock =
        procedure ? procedure->getInferredClock() : nullptr;
    const auto *block = symbol.as_if<slang::ast::ProceduralBlockSymbol>();
    bool isProcedural = !block || !block->isFromAssertion;
    for (const slang::analysis::AnalyzedAssertion *assertion :
         analysisManager.getAnalyzedAssertions(symbol)) {
      const auto *statement =
          std::get_if<const slang::ast::ConcurrentAssertionStatement *>(
              &assertion->astNode);
      if (!statement)
        continue;
      const slang::ast::TimingControl *semanticClock =
          assertion->getSemanticLeadingClock();
      if (semanticClock) {
        assertionClocks.try_emplace(
            *statement, AssertionClock{semanticClock, semanticClock == clock,
                                       AssertionClockOrigin{}.isInferred(
                                           assertion->getRoot())});
        if (!procedure)
          checkerProcedureClocks.insert(semanticClock);
      }
      if (!procedure || !isProcedural)
        continue;
      const auto &sensitivity = procedure->getSensitivityList();
      proceduralAssertions.insert(*statement);
      if (clock && semanticClock == clock)
        contextualAssertionClocks.try_emplace(*statement, clock);
      if (clock && semanticClock &&
          sensitivity.kind ==
              slang::analysis::SensitivityList::Kind::Explicit &&
          sensitivity.timingControl &&
          (sensitivity.timingControl == clock ||
           sensitivity.timingControl->isEquivalentTo(*clock)) &&
          semanticClock->isEquivalentTo(*clock))
        proceduralAssertionsStartingOnCurrentClock.insert(*statement);
    }
  }

  static bool
  matchesExpandedAssertionClock(const slang::ast::TimingControl &source,
                                const slang::ast::TimingControl &resolved) {
    if (&source == &resolved)
      return true;
    if (const auto *signal = source.as_if<slang::ast::SignalEventControl>())
      if (const auto *call = signal->expr.as_if<slang::ast::CallExpression>())
        return call->isSystemCall() &&
               call->getSubroutineName() == "$inferred_clock";
    // Slang's inferred-clock expansion rebuilds the list with the original
    // range. Match its ordered members to the bound source occurrence.
    auto *left = source.as_if<slang::ast::EventListControl>();
    auto *right = resolved.as_if<slang::ast::EventListControl>();
    if (!left || !right || !left->sourceRange.start().valid() ||
        left->sourceRange.start() != right->sourceRange.start() ||
        left->sourceRange.end() != right->sourceRange.end() ||
        left->events.size() != right->events.size())
      return false;
    for (auto [a, b] : llvm::zip_equal(left->events, right->events))
      if (!matchesExpandedAssertionClock(*a, *b))
        return false;
    return true;
  }

  static bool hasNamedOutermostProcessScope(const slang::ast::Symbol &symbol) {
    const auto *procedure = symbol.as_if<slang::ast::ProceduralBlockSymbol>();
    if (!procedure)
      return false;
    const slang::ast::Statement *body = &procedure->getBody();
    if (const auto *timed = body->as_if<slang::ast::TimedStatement>())
      body = &timed->stmt;
    const auto *block = body->as_if<slang::ast::BlockStatement>();
    return block && block->blockSymbol && !block->blockSymbol->name.empty();
  }

  static bool isStaticTimeZeroEquivalent(
      const slang::ast::Symbol &symbol,
      const slang::ast::ConcurrentAssertionStatement &assertion) {
    const auto *procedure = symbol.as_if<slang::ast::ProceduralBlockSymbol>();
    if (!procedure ||
        procedure->procedureKind != slang::ast::ProceduralBlockKind::Initial ||
        assertion.assertionKind == slang::ast::AssertionKind::Expect ||
        hasNamedOutermostProcessScope(symbol))
      return false;

    // A sole assertion reached by an unnamed initial process at time zero is
    // equivalent to a static monitor unless queue-time values must be saved.
    // The lowering verifies that latter condition before taking this path.
    const slang::ast::Statement *statement = &procedure->getBody();
    while (true) {
      if (const auto *block = statement->as_if<slang::ast::BlockStatement>()) {
        if (block->blockKind != slang::ast::StatementBlockKind::Sequential)
          return false;
        statement = &block->body;
        continue;
      }
      if (const auto *list = statement->as_if<slang::ast::StatementList>()) {
        if (list->list.size() != 1)
          return false;
        statement = list->list.front();
        continue;
      }
      return statement == &assertion;
    }
  }

  const slang::ast::ClockingBlockSymbol *
  getGlobalClocking(const slang::ast::CallExpression &call) {
    StringRef name = call.getSubroutineName();
    bool usesGlobalClock = name == "$global_clock" || name == "$past_gclk" ||
                           name == "$rose_gclk" || name == "$fell_gclk" ||
                           name == "$stable_gclk" || name == "$changed_gclk" ||
                           name == "$future_gclk" || name == "$rising_gclk" ||
                           name == "$falling_gclk" || name == "$steady_gclk" ||
                           name == "$changing_gclk";
    if (!call.isSystemCall() || !usesGlobalClock)
      return nullptr;
    const auto *system =
        std::get_if<slang::ast::CallExpression::SystemCallInfo>(
            &call.subroutine);
    if (!system || !system->scope)
      return nullptr;
    const slang::ast::Scope *scope = system->scope;
    while (scope) {
      for (const auto &clocking :
           scope->membersOfType<slang::ast::ClockingBlockSymbol>())
        if (clocking.isGlobal)
          return &clocking;
      scope = scope->asSymbol().getHierarchicalParent();
    }
    return nullptr;
  }

  unsigned minTypMaxPhase() const {
    switch (compilation.getOptions().minTypMax) {
    case slang::ast::MinTypMax::Min:
      return 0;
    case slang::ast::MinTypMax::Typ:
      return 1;
    case slang::ast::MinTypMax::Max:
      return 2;
    }
    llvm_unreachable("invalid timing phase");
  }

  bool requiresClockingEventMonitor(
      const slang::ast::ClockingBlockSymbol &clocking) const {
    const slang::ast::TimingControl &control = clocking.getEvent();
    if (control.as_if<slang::ast::EventListControl>())
      return true;
    const auto *event = control.as_if<slang::ast::SignalEventControl>();
    if (!event)
      return false;
    bool direct = event->expr.as_if<slang::ast::NamedValueExpression>() ||
                  event->expr.as_if<slang::ast::HierarchicalValueExpression>();
    return !direct || event->iffCondition;
  }

  void addStaticClockingEventDescriptor(
      NamedAttrList &attrs, const slang::ast::ClockingBlockSymbol &clocking) {
    if (requiresClockingEventMonitor(clocking)) {
      if (clocking.getEvent().as_if<slang::ast::EventListControl>())
        attrs.set("clocking_event_list", builder.getUnitAttr());
      attrs.set("clocking_event_monitor", builder.getUnitAttr());
      attrs.set("clocking_event_edge",
                slangir::EdgeKindAttr::get(builder.getContext(),
                                           slangir::EdgeKind::None));
      setSymbolReference(attrs, clocking,
                         builder.getStringAttr("clocking_event_symbol"),
                         builder.getStringAttr("clocking_event_path"));
      if (const auto *event =
              clocking.getEvent().as_if<slang::ast::SignalEventControl>()) {
        const slang::ast::Symbol *clockSymbol = nullptr;
        if (auto *named = event->expr.as_if<slang::ast::NamedValueExpression>())
          clockSymbol = &named->symbol;
        else if (auto *hierarchical =
                     event->expr
                         .as_if<slang::ast::HierarchicalValueExpression>())
          clockSymbol = &hierarchical->symbol;
        if (clockSymbol) {
          attrs.set("clocking_event_raw_edge",
                    slangir::EdgeKindAttr::get(builder.getContext(),
                                               convertEnum(event->edge)));
          setSymbolReference(attrs, *clockSymbol,
                             builder.getStringAttr("clocking_event_raw_symbol"),
                             builder.getStringAttr("clocking_event_raw_path"));
        }
      }
      return;
    }
    const auto *event =
        clocking.getEvent().as_if<slang::ast::SignalEventControl>();
    if (!event)
      return;
    attrs.set("clocking_event_edge",
              slangir::EdgeKindAttr::get(builder.getContext(),
                                         convertEnum(event->edge)));
    if (event->iffCondition)
      attrs.set("clocking_event_has_iff", builder.getUnitAttr());
    const slang::ast::Symbol *clockSymbol = nullptr;
    if (auto *named = event->expr.as_if<slang::ast::NamedValueExpression>())
      clockSymbol = &named->symbol;
    else if (auto *hierarchical =
                 event->expr.as_if<slang::ast::HierarchicalValueExpression>())
      clockSymbol = &hierarchical->symbol;
    if (!clockSymbol)
      return;
    setSymbolReference(attrs, *clockSymbol,
                       builder.getStringAttr("clocking_event_symbol"),
                       builder.getStringAttr("clocking_event_path"));
  }

  void addVirtualClockingEventDescriptor(
      NamedAttrList &attrs, const slang::ast::ClockingBlockSymbol &clocking) {
    if (requiresClockingEventMonitor(clocking)) {
      if (clocking.getEvent().as_if<slang::ast::EventListControl>())
        attrs.set("virtual_interface_clock_event_list", builder.getUnitAttr());
      attrs.set("virtual_interface_clock_event_monitor", builder.getUnitAttr());
      attrs.set("virtual_interface_clock_event_edge",
                slangir::EdgeKindAttr::get(builder.getContext(),
                                           slangir::EdgeKind::None));
      attrs.set("virtual_interface_clock_member",
                builder.getStringAttr(clocking.name));
      if (const auto *event =
              clocking.getEvent().as_if<slang::ast::SignalEventControl>()) {
        const slang::ast::Symbol *clockSymbol = nullptr;
        if (auto *named = event->expr.as_if<slang::ast::NamedValueExpression>())
          clockSymbol = &named->symbol;
        else if (auto *hierarchical =
                     event->expr
                         .as_if<slang::ast::HierarchicalValueExpression>())
          clockSymbol = &hierarchical->symbol;
        if (clockSymbol) {
          attrs.set("virtual_interface_clock_raw_event_edge",
                    slangir::EdgeKindAttr::get(builder.getContext(),
                                               convertEnum(event->edge)));
          attrs.set("virtual_interface_clock_raw_member",
                    builder.getStringAttr(clockSymbol->name));
        }
      }
      return;
    }
    const auto *event =
        clocking.getEvent().as_if<slang::ast::SignalEventControl>();
    if (!event)
      return;
    attrs.set("virtual_interface_clock_event_edge",
              slangir::EdgeKindAttr::get(builder.getContext(),
                                         convertEnum(event->edge)));
    const slang::ast::Symbol *clockSymbol = nullptr;
    if (auto *named = event->expr.as_if<slang::ast::NamedValueExpression>())
      clockSymbol = &named->symbol;
    else if (auto *hierarchical =
                 event->expr.as_if<slang::ast::HierarchicalValueExpression>())
      clockSymbol = &hierarchical->symbol;
    if (clockSymbol)
      attrs.set("virtual_interface_clock_member",
                builder.getStringAttr(clockSymbol->name));
    if (event->iffCondition)
      attrs.set("virtual_interface_clock_event_has_iff", builder.getUnitAttr());
  }

  /// Freeze the directly addressable event selected by an ordinary clocking
  /// block. Clocking-block references have void expression type in Slang;
  /// retaining the event signal separately lets executable lowering watch the
  /// actual storage while preserving the clocking block's symbol identity.
  void addStaticClockingEvent(NamedAttrList &attrs,
                              const slang::ast::ClockingBlockSymbol &clocking) {
    attrs.set("clocking_block_event", builder.getUnitAttr());
    addStaticClockingEventDescriptor(attrs, clocking);
  }

  void addStaticClockingSkew(NamedAttrList &attrs, StringRef prefix,
                             const slang::ast::ClockingSkew &skew,
                             bool defaultOneStep,
                             const slang::ast::ClockVarSymbol &clockVar) {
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
  }

  void addStaticClockingVariable(NamedAttrList &attrs,
                                 const slang::ast::ClockVarSymbol &clockVar) {
    attrs.set("clocking_variable", builder.getUnitAttr());
    attrs.set("clocking_access_direction",
              slangir::ArgumentDirectionAttr::get(
                  builder.getContext(), convertEnum(clockVar.direction)));
    const slang::ast::Expression *source = clockVar.getInitializer();
    const slang::ast::Symbol *sourceSymbol = nullptr;
    if (auto *named = source ? source->as_if<slang::ast::NamedValueExpression>()
                             : nullptr)
      sourceSymbol = &named->symbol;
    else if (auto *hierarchical =
                 source
                     ? source->as_if<slang::ast::HierarchicalValueExpression>()
                     : nullptr)
      sourceSymbol = &hierarchical->symbol;
    if (sourceSymbol)
      setSymbolReference(attrs, *sourceSymbol,
                         builder.getStringAttr("clocking_source_symbol"),
                         builder.getStringAttr("clocking_source_path"));
    else if (source && clockVar.direction != slang::ast::ArgumentDirection::Out)
      attrs.set("clocking_source_expression", builder.getUnitAttr());

    const auto &clocking = clockVar.getParentScope()
                               ->asSymbol()
                               .template as<slang::ast::ClockingBlockSymbol>();
    addStaticClockingEventDescriptor(attrs, clocking);
    slang::TimeScale scale =
        clockVar.getParentScope()->getTimeScale().value_or(slang::TimeScale{});
    attrs.set("clocking_time_unit_fs",
              builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
    attrs.set("clocking_time_precision_fs",
              builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
    slang::ast::ClockingSkew inputSkew = clockVar.inputSkew.hasValue()
                                             ? clockVar.inputSkew
                                             : clocking.getDefaultInputSkew();
    slang::ast::ClockingSkew outputSkew = clockVar.outputSkew.hasValue()
                                              ? clockVar.outputSkew
                                              : clocking.getDefaultOutputSkew();
    addStaticClockingSkew(attrs, "clocking_input_skew", inputSkew,
                          /*defaultOneStep=*/true, clockVar);
    addStaticClockingSkew(attrs, "clocking_output_skew", outputSkew,
                          /*defaultOneStep=*/false, clockVar);
  }

  template <typename Node>
  static bool canMakeDefaultAssertionInstance(const Node &node) {
    return std::ranges::all_of(node.ports, [](const auto *port) {
      return port->defaultValueSyntax != nullptr;
    });
  }

  /// A constraint prototype declares no body of its own: a `pure` constraint
  /// never has one (IEEE 1800-2017 18.5.2) and an extern prototype's body is
  /// defined out of block. slang represents that absence with the
  /// InvalidConstraint placeholder and separately diagnoses the prototypes
  /// whose required body is genuinely missing, so the placeholder alone does
  /// not mean the design is ill-formed.
  static bool
  isBodylessConstraintPrototype(const slang::ast::ConstraintBlockSymbol &node) {
    const slang::syntax::SyntaxNode *syntax = node.getSyntax();
    return syntax &&
           syntax->kind == slang::syntax::SyntaxKind::ConstraintPrototype &&
           node.getConstraints().kind == slang::ast::ConstraintKind::Invalid;
  }

  void setSymbolReference(NamedAttrList &attrs,
                          const slang::ast::Symbol &symbol,
                          StringAttr referenceName, StringAttr pathName) {
    attrs.set(pathName, builder.getStringAttr(getSymbolPath(symbol)));
    currentPendingReferences.push_back({&symbol, referenceName});
  }

  /// A symbol reference whose path reaches user-visible output, such as the
  /// scope that %m prints. `displayPathName` carries the authored spelling.
  void setSymbolReference(NamedAttrList &attrs,
                          const slang::ast::Symbol &symbol,
                          StringAttr referenceName, StringAttr pathName,
                          StringAttr displayPathName) {
    setSymbolPath(attrs, getSymbolPaths(symbol), pathName, displayPathName);
    currentPendingReferences.push_back({&symbol, referenceName});
  }

  template <typename Op>
  void addSequenceRange(NamedAttrList &attrs,
                        const slang::ast::SequenceRange &range) {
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
  void
  addRepetition(NamedAttrList &attrs,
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

  /// IEEE 1800-2023 32.4.3: the value of a specparam after SDF LABEL
  /// annotation, or nullopt when the specparam is not annotated. The SDF value
  /// is in femtoseconds and is converted to the declaring scope's time unit.
  std::optional<slang::ConstantValue>
  applySpecparamAnnotation(const slang::ast::SpecparamSymbol &node,
                           const slang::ConstantValue &base, unsigned corner,
                           const PathAnnotation &annotation) {
    auto fields = annotation.fieldsForCorner(corner, minTypMaxPhase());
    if (!fields)
      return std::nullopt;
    if (fields->empty() || !fields->front())
      return base;
    slang::TimeScale scale;
    if (const slang::ast::Scope *scope = node.getParentScope())
      scale = scope->getTimeScale().value_or(slang::TimeScale{});
    uint64_t unitFs = getFemtoseconds(scale.base);
    if (unitFs == 0 || !base)
      return std::nullopt;
    long double inUnits = static_cast<long double>(*fields->front()) / unitFs;
    if (annotation.kind == PathAnnotation::Kind::Increment) {
      if (base.isInteger()) {
        auto converted = base.integer().as<int64_t>();
        if (!converted)
          return std::nullopt;
        inUnits += static_cast<long double>(*converted);
      } else if (base.isReal()) {
        inUnits += static_cast<long double>(base.real());
      } else if (base.isShortReal()) {
        inUnits += static_cast<long double>(base.shortReal());
      } else {
        return std::nullopt;
      }
    }
    if (base.isReal()) {
      double real = static_cast<double>(inUnits);
      return std::isfinite(real)
                 ? std::optional(slang::ConstantValue(slang::real_t(real)))
                 : std::nullopt;
    }
    if (base.isShortReal()) {
      float real = static_cast<float>(inUnits);
      return std::isfinite(real)
                 ? std::optional(slang::ConstantValue(slang::shortreal_t(real)))
                 : std::nullopt;
    }
    if (!base.isInteger())
      return std::nullopt;
    long double rounded = std::round(inUnits);
    if (!(rounded >= -0x1p63L && rounded < 0x1p63L))
      return std::nullopt;
    const slang::SVInt &integer = base.integer();
    return slang::ConstantValue(slang::SVInt(
        integer.getBitWidth(), uint64_t(static_cast<int64_t>(rounded)),
        integer.isSigned()));
  }

  std::optional<slang::ConstantValue>
  annotatedSpecparamValue(const slang::ast::SpecparamSymbol &node) {
    if (!sdfAnnotations.hasSpecparamAnnotations())
      return std::nullopt;
    auto [cached, inserted] = selectedSpecparamValues.try_emplace(&node);
    if (!inserted)
      return cached->second;
    unsigned corner = minTypMaxPhase();
    auto dependencies = collectLabelDependencies({}, corner, &node);
    if (dependencies.updates.empty())
      return std::nullopt;
    LabeledSpecparams values;
    for (const auto &update : dependencies.updates)
      applyOrderedLabel(update, dependencies, corner, values);
    auto value = evaluateLabelParameter(node, corner, values);
    if (!value) {
      emitError(sourceLocation(node.location))
          << "cannot reevaluate this specparam after ordered SDF LABEL "
             "annotations";
      sawInvalidNode = true;
    }
    cached->second = std::move(value);
    return cached->second;
  }

  llvm::DenseMap<const slang::ast::SpecparamSymbol *,
                 std::optional<slang::ConstantValue>>
      selectedSpecparamValues;

  /// The modules, tasks, functions and named blocks that IEEE 1800-2023 D.6 and
  /// D.12 list, in hierarchy order with the first top-level module first, as
  /// parent path, name and source. Named blocks come from the syntax, since slang
  /// makes no symbol for one that declares nothing.
  void forEachListedObject(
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
    currentScopes.back()->getCompilation().getRoot().visit(slang::ast::makeVisitor(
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

  /// IEEE 1800-2023 D.6: $list "produces a listing of the module, task, function,
  /// or named block" given, or of the interactive scope selected at run time.
  /// The source text is only known here: the one named object's text, or the path
  /// and text of every object a scope can select.
  ArrayAttr listSource(const slang::ast::CallExpression &call) {
    SmallVector<Attribute> entries;
    auto textOf = [](const slang::syntax::SyntaxNode *syntax, StringRef name) {
      return syntax ? syntax->toString() : name.str();
    };
    if (!call.arguments().empty()) {
      if (const auto *named =
              call.arguments()[0]->as_if<slang::ast::ArbitrarySymbolExpression>()) {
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

  /// IEEE 1800-2023 D.12: the parent path and name of every listed object.
  ArrayAttr showScopesSource() {
    SmallVector<Attribute> entries;
    forEachListedObject([&](StringRef parent, StringRef name,
                            const slang::syntax::SyntaxNode *) {
      entries.push_back(builder.getStringAttr(parent));
      entries.push_back(builder.getStringAttr(name));
    });
    return builder.getArrayAttr(entries);
  }

  /// The vpiDelayMode constant in force for the design element holding `symbol`
  /// (IEEE 1800-2023 E.4 to E.7).
  int32_t delayModeOf(const slang::ast::Symbol &symbol) const {
    for (const slang::ast::Scope *scope = symbol.getParentScope(); scope;
         scope = scope->asSymbol().getParentScope())
      if (const auto *body =
              scope->asSymbol().as_if<slang::ast::InstanceBodySymbol>()) {
        auto found = optionalDirectives.find(body->getDefinition().getSyntax());
        return found == optionalDirectives.end() ? 1 : found->second.delayMode;
      }
    return 1;
  }

  /// IEEE 1800-2023 32.4.3: "Any expression containing one or more specparams
  /// is reevaluated when annotated to from an SDF file." Slang's evaluator
  /// reads a specparam's source value, so walk the arithmetic around one here.
  /// Null for a form this does not reevaluate.
  slang::ConstantValue
  reevaluateAnnotated(const slang::ast::Expression &expression,
                      slang::ast::EvalContext &context) {
    using slang::ast::BinaryOperator;
    using slang::ast::ExpressionKind;
    switch (expression.kind) {
    case ExpressionKind::NamedValue:
    case ExpressionKind::HierarchicalValue: {
      const slang::ast::Symbol *symbol = expression.getSymbolReference();
      if (symbol && symbol->kind == slang::ast::SymbolKind::Specparam)
        if (std::optional<slang::ConstantValue> annotated =
                annotatedSpecparamValue(
                    symbol->as<slang::ast::SpecparamSymbol>()))
          return std::move(*annotated);
      return expression.eval(context);
    }
    case ExpressionKind::Conversion: {
      const auto &conversion =
          expression.as<slang::ast::ConversionExpression>();
      return conversion.applyTo(
          context, reevaluateAnnotated(conversion.operand(), context));
    }
    case ExpressionKind::MinTypMax:
      return reevaluateAnnotated(
          expression.as<slang::ast::MinTypMaxExpression>().selected(), context);
    case ExpressionKind::UnaryOp: {
      const auto &unary = expression.as<slang::ast::UnaryExpression>();
      slang::ConstantValue value = reevaluateAnnotated(unary.operand(), context);
      if (!value)
        return {};
      if (unary.op == slang::ast::UnaryOperator::Plus)
        return value;
      if (unary.op != slang::ast::UnaryOperator::Minus)
        return {};
      if (value.isInteger())
        return slang::ConstantValue(-value.integer());
      if (value.isReal())
        return slang::ConstantValue(slang::real_t(-double(value.real())));
      return {};
    }
    case ExpressionKind::BinaryOp: {
      const auto &binary = expression.as<slang::ast::BinaryExpression>();
      slang::ConstantValue left = reevaluateAnnotated(binary.left(), context);
      slang::ConstantValue right = reevaluateAnnotated(binary.right(), context);
      if (!left || !right)
        return {};
      if (left.isInteger() && right.isInteger()) {
        const slang::SVInt &a = left.integer();
        const slang::SVInt &b = right.integer();
        switch (binary.op) {
        case BinaryOperator::Add:
          return slang::ConstantValue(a + b);
        case BinaryOperator::Subtract:
          return slang::ConstantValue(a - b);
        case BinaryOperator::Multiply:
          return slang::ConstantValue(a * b);
        case BinaryOperator::Divide:
          return slang::ConstantValue(a / b);
        default:
          return {};
        }
      }
      auto real = [](const slang::ConstantValue &value) -> std::optional<double> {
        if (value.isReal())
          return double(value.real());
        if (value.isInteger() && !value.integer().hasUnknown())
          return value.integer().toDouble();
        return std::nullopt;
      };
      std::optional<double> a = real(left), b = real(right);
      if (!a || !b)
        return {};
      switch (binary.op) {
      case BinaryOperator::Add:
        return slang::ConstantValue(slang::real_t(*a + *b));
      case BinaryOperator::Subtract:
        return slang::ConstantValue(slang::real_t(*a - *b));
      case BinaryOperator::Multiply:
        return slang::ConstantValue(slang::real_t(*a * *b));
      case BinaryOperator::Divide:
        return slang::ConstantValue(slang::real_t(*a / *b));
      default:
        return {};
      }
    }
    default:
      return expression.eval(context);
    }
  }

  /// A statically frozen delay or limit, with any annotated specparam in it at
  /// its annotated value.
  slang::ConstantValue evalFrozenDelay(const slang::ast::Expression &expression,
                                       slang::ast::EvalContext &context,
                                       const slang::ast::Symbol &owner) {
    if (!sdfAnnotations.hasSpecparamAnnotations())
      return expression.eval(context);
    if (collectLabelDependencies({&expression}, minTypMaxPhase())
            .updates.empty())
      return expression.eval(context);
    slang::ConstantValue value = reevaluateAnnotated(expression, context);
    if (!value) {
      emitError(sourceLocation(owner.location))
          << "IEEE 1800-2023 32.4.3: this delay or timing-check limit uses an "
             "SDF annotated specparam in a form other than +, - , * and /";
      sawInvalidNode = true;
    }
    return value;
  }

  struct LabeledSpecparams {
    using Parameter = const slang::ast::SpecparamSymbol *;
    llvm::DenseMap<Parameter, slang::ConstantValue> overrides;
    llvm::SmallPtrSet<Parameter, 8> reevaluated;
  };

  struct DelayCornerEvaluation {
    DelayCornerEvaluation(size_t steps, unsigned depth,
                          const LabeledSpecparams &labels)
        : labels(labels), remainingSteps(steps), depthLimit(depth) {}
    llvm::DenseMap<const slang::ast::Symbol *, slang::ConstantValue>
        initializers;
    const LabeledSpecparams &labels;
    size_t remainingSteps;
    unsigned depthLimit;
  };

  /// Evaluate exact inactive numeric syntax. Slang contextually converts its
  /// active min/typ/max branch, so a differently typed inactive operand cannot
  /// be reused inside an operator without separately binding that expression.
  slang::ConstantValue delayAtCorner(const slang::ast::Expression &expression,
                                     slang::ast::EvalContext &context,
                                     unsigned corner,
                                     DelayCornerEvaluation &state,
                                     unsigned depth = 0,
                                     bool selfDetermined = false) {
    if (depth >= state.depthLimit || !state.remainingSteps)
      return {};
    --state.remainingSteps;
    using namespace slang::ast;
    using Kind = ExpressionKind;
    auto numeric = [](const slang::ConstantValue &value) {
      return value.isInteger() || value.isReal() || value.isShortReal();
    };
    switch (expression.kind) {
    case Kind::IntegerLiteral:
    case Kind::UnbasedUnsizedIntegerLiteral:
    case Kind::RealLiteral:
    case Kind::TimeLiteral:
      return expression.eval(context);
    case Kind::MinTypMax: {
      const auto &mtm = expression.as<MinTypMaxExpression>();
      const Expression *choices[] = {&mtm.min(), &mtm.typ(), &mtm.max()};
      const Expression &choice =
          corner == minTypMaxPhase() ? mtm.selected() : *choices[corner];
      if (!selfDetermined && !choice.type->isMatching(*mtm.selected().type)) {
        // A leaf has no intermediate arithmetic that contextual propagation
        // could change. Reuse Slang's exact conversion when the active arm
        // shows how the context was applied to the matching source type.
        auto *conversion = mtm.selected().as_if<ConversionExpression>();
        if (!conversion || !conversion->isImplicit() ||
            &conversion->operand() != choices[minTypMaxPhase()] ||
            !choice.type->isMatching(*conversion->operand().type) ||
            (choice.kind != Kind::IntegerLiteral &&
             choice.kind != Kind::RealLiteral &&
             choice.kind != Kind::TimeLiteral))
          return {};
        return ConversionExpression::convert(
            context, *choice.type, *mtm.selected().type, choice.sourceRange,
            choice.eval(context), conversion->conversionKind);
      }
      return delayAtCorner(choice, context, corner, state, depth + 1,
                           selfDetermined);
    }
    case Kind::NamedValue:
    case Kind::HierarchicalValue: {
      const Symbol *reference = expression.getSymbolReference();
      if (!reference)
        return {};
      const Symbol &symbol = *reference;
      const ValueSymbol *declaration = nullptr;
      auto *specparam = symbol.as_if<SpecparamSymbol>();
      if (specparam) {
        if (auto override = state.labels.overrides.find(specparam);
            override != state.labels.overrides.end())
          return override->second;
        if (corner == minTypMaxPhase() &&
            !state.labels.reevaluated.contains(specparam))
          return specparam->getValue();
        declaration = specparam;
      } else if (auto *parameter = symbol.as_if<ParameterSymbol>()) {
        // Ordinary parameters cannot depend on specparams (6.20.5). Keep
        // the elaborated value, including an instance override, in this phase.
        if (corner == minTypMaxPhase())
          return parameter->getValue();
        if (parameter->isOverridden() || parameter->isFromGenvar())
          return {};
        declaration = parameter;
      } else
        return {};
      const Expression *init = declaration->getInitializer();
      if (!init || !init->type->isMatching(*expression.type))
        return {};
      // A declaration can have many references in one delay expression.
      // An empty entry also detects reentry before resolving its initializer.
      auto [entry, inserted] = state.initializers.try_emplace(&symbol);
      if (!inserted)
        return entry->second;
      EvalContext initializer(symbol);
      auto value = delayAtCorner(*init, initializer, corner, state, depth + 1);
      state.initializers[&symbol] = value;
      return value;
    }
    case Kind::Conversion: {
      const auto &conversion = expression.as<ConversionExpression>();
      auto value = delayAtCorner(conversion.operand(), context, corner, state,
                                 depth + 1);
      return numeric(value) ? conversion.applyTo(context, std::move(value))
                            : slang::ConstantValue{};
    }
    case Kind::BinaryOp: {
      const auto &binary = expression.as<BinaryExpression>();
      auto left =
          delayAtCorner(binary.left(), context, corner, state, depth + 1);
      if (!numeric(left))
        return {};
      // Match Slang's constant short-circuit semantics.
      if (binary.op == BinaryOperator::LogicalOr && left.isTrue())
        return slang::SVInt(true);
      if (binary.op == BinaryOperator::LogicalAnd && left.isFalse())
        return slang::SVInt(false);
      if (binary.op == BinaryOperator::LogicalImplication && left.isFalse())
        return slang::SVInt(true);
      auto right =
          delayAtCorner(binary.right(), context, corner, state, depth + 1);
      return numeric(right) ? OpInfo::eval(binary.op, left, right)
                            : slang::ConstantValue{};
    }
    case Kind::ConditionalOp: {
      const auto &conditional = expression.as<ConditionalExpression>();
      slang::ConstantValue predicate;
      for (const auto &condition : conditional.conditions) {
        if (condition.pattern)
          return {};
        predicate =
            delayAtCorner(*condition.expr, context, corner, state, depth + 1);
        if (!numeric(predicate))
          return {};
        if (!predicate.isTrue())
          break;
      }
      if (predicate.isInteger() && predicate.integer().hasUnknown()) {
        auto left = delayAtCorner(conditional.left(), context, corner, state,
                                  depth + 1);
        auto right = delayAtCorner(conditional.right(), context, corner, state,
                                   depth + 1);
        if (!numeric(left) || !numeric(right))
          return {};
        if (left.isInteger() && right.isInteger())
          return slang::SVInt::conditional(predicate.integer(), left.integer(),
                                           right.integer());
        auto equal = OpInfo::eval(BinaryOperator::Equality, left, right);
        return equal && equal.isTrue() ? left
                                       : expression.type->getDefaultValue();
      }
      const auto &arm =
          predicate.isTrue() ? conditional.left() : conditional.right();
      return delayAtCorner(arm, context, corner, state, depth + 1);
    }
    case Kind::UnaryOp: {
      const auto &unary = expression.as<UnaryExpression>();
      auto value =
          delayAtCorner(unary.operand(), context, corner, state, depth + 1);
      if (!numeric(value))
        return {};
      if (unary.op == UnaryOperator::Plus)
        return value;
      if (unary.op != UnaryOperator::Minus)
        return {};
      if (value.isInteger())
        return -value.integer();
      if (value.isReal())
        return slang::real_t(-double(value.real()));
      return slang::shortreal_t(-float(value.shortReal()));
    }
    default:
      // Slang already bound this syntax in the selected phase. Its original
      // evaluation remains exact for subexpressions with no applied LABEL.
      if (corner == minTypMaxPhase()) {
        if (state.labels.reevaluated.empty())
          return expression.eval(context);
        auto dependencies = collectLabelDependencies({&expression}, corner);
        if (llvm::none_of(dependencies.updates, [&](const auto &update) {
              return state.labels.reevaluated.contains(update.parameter);
            }))
          return expression.eval(context);
      }
      return {};
    }
  }

  struct OrderedLabel {
    const slang::ast::SpecparamSymbol *parameter;
    const PathAnnotation *annotation;
  };

  struct LabelDependencies {
    using Parameter = const slang::ast::SpecparamSymbol *;
    llvm::DenseMap<Parameter, SmallVector<Parameter, 2>> dependents;
    llvm::DenseMap<Parameter, uint16_t> fields;
    SmallVector<OrderedLabel, 4> updates;
  };

  LabelDependencies
  collectLabelDependencies(ArrayRef<const slang::ast::Expression *> expressions,
                           unsigned corner,
                           const slang::ast::SpecparamSymbol *root = nullptr) {
    if (!sdfAnnotations.hasSpecparamAnnotations())
      return LabelDependencies();
    using namespace slang::ast;
    struct Finder : ASTVisitor<Finder, VisitFlags::AllGood> {
      LabelDependencies result;
      llvm::DenseSet<const SpecparamSymbol *> seen;
      SmallVector<const SpecparamSymbol *, 4> pending;
      llvm::SmallPtrSet<const SubroutineSymbol *, 8> calls;
      const SpecparamSymbol *current = nullptr;
      uint16_t field = 0;
      unsigned corner;
      unsigned active;
      Finder(unsigned corner, unsigned active)
          : corner(corner), active(active) {}
      void add(const SpecparamSymbol *parameter) {
        if (seen.insert(parameter).second)
          pending.push_back(parameter);
      }
      void handleReference(const Symbol &symbol) {
        auto *parameter = symbol.as_if<SpecparamSymbol>();
        if (!parameter)
          return;
        if (current)
          result.dependents[parameter].push_back(current);
        else
          result.fields[parameter] |= field;
        add(parameter);
      }
      void handle(const NamedValueExpression &value) {
        handleReference(value.symbol);
      }
      void handle(const HierarchicalValueExpression &value) {
        handleReference(value.symbol);
      }
      void handle(const MinTypMaxExpression &value) {
        const Expression *arms[] = {&value.min(), &value.typ(), &value.max()};
        (corner == active ? value.selected() : *arms[corner]).visit(*this);
      }
      void handle(const CallExpression &value) {
        visitDefault(value);
        if (const auto *callee =
                std::get_if<const SubroutineSymbol *>(&value.subroutine))
          if (calls.insert(*callee).second)
            (*callee)->getBody().visit(*this);
      }
    } finder(corner, minTypMaxPhase());
    for (auto [index, expression] : llvm::enumerate(expressions)) {
      if (!expression)
        continue;
      finder.field = 1u << index;
      finder.calls.clear();
      expression->visit(finder);
    }
    if (root)
      finder.add(root);
    while (!finder.pending.empty()) {
      finder.current = finder.pending.pop_back_val();
      finder.calls.clear();
      if (auto *initializer = finder.current->getInitializer())
        initializer->visit(finder);
      if (auto *annotations =
              sdfAnnotations.getSpecparamAnnotations(*finder.current))
        for (const auto &annotation : *annotations) {
          auto fields = annotation.fieldsForCorner(corner, minTypMaxPhase());
          if (!fields || (!fields->empty() && fields->front()))
            finder.result.updates.push_back({finder.current, &annotation});
        }
    }
    llvm::stable_sort(finder.result.updates, [](auto left, auto right) {
      return left.annotation->precedes(*right.annotation);
    });
    return std::move(finder.result);
  }

  slang::ConstantValue
  evaluateLabelParameter(const slang::ast::SpecparamSymbol &parameter,
                         unsigned corner, const LabeledSpecparams &values,
                         bool ignoreOverride = false) {
    if (!ignoreOverride)
      if (auto found = values.overrides.find(&parameter);
          found != values.overrides.end())
        return found->second;
    if (corner == minTypMaxPhase() && !values.reevaluated.contains(&parameter))
      return parameter.getValue();
    if (const auto *initializer = parameter.getInitializer()) {
      slang::ast::EvalContext context(parameter);
      const auto &options = compilation.getOptions();
      DelayCornerEvaluation evaluation(options.maxConstexprSteps,
                                       options.maxConstexprDepth, values);
      return delayAtCorner(*initializer, context, corner, evaluation);
    }
    return {};
  }

  uint16_t applyOrderedLabel(const OrderedLabel &event,
                             const LabelDependencies &dependencies,
                             unsigned corner, LabeledSpecparams &values) {
    const auto &parameter = *event.parameter;
    auto base = evaluateLabelParameter(parameter, corner, values);
    // ABSOLUTE needs the type of the selected declaration, not its old
    // numeric value. Slang has already established that type for this build.
    if (!base && event.annotation->kind == PathAnnotation::Kind::Absolute) {
      base = evaluateLabelParameter(parameter, corner, values,
                                    /*ignoreOverride=*/true);
      if (!base && corner == minTypMaxPhase())
        base = parameter.getValue();
    }
    values.overrides[&parameter] =
        applySpecparamAnnotation(parameter, base, corner, *event.annotation)
            .value_or(slang::ConstantValue{});
    uint16_t affected = 0;
    SmallVector<const slang::ast::SpecparamSymbol *, 4> pending{&parameter};
    llvm::SmallPtrSet<const slang::ast::SpecparamSymbol *, 8> seen;
    while (!pending.empty()) {
      auto *changed = pending.pop_back_val();
      if (!seen.insert(changed).second)
        continue;
      affected |= dependencies.fields.lookup(changed);
      values.reevaluated.insert(changed);
      // An earlier explicit value of a dependent specparam is superseded
      // when a later LABEL reevaluates its authored initializer.
      if (changed != &parameter)
        values.overrides.erase(changed);
      auto dependents = dependencies.dependents.find(changed);
      if (dependents != dependencies.dependents.end())
        llvm::append_range(pending, dependents->second);
    }
    return affected;
  }

  slang::ConstantValue
  evaluateOrderedTiming(const slang::ast::Expression &expression,
                        const slang::ast::Symbol &owner, unsigned corner,
                        const LabeledSpecparams &values,
                        bool selfDetermined = false, bool original = false) {
    slang::ast::EvalContext context(owner);
    if (original && corner == minTypMaxPhase())
      return expression.eval(context);
    const auto &options = compilation.getOptions();
    DelayCornerEvaluation evaluation(options.maxConstexprSteps,
                                     options.maxConstexprDepth, values);
    return delayAtCorner(expression, context, corner, evaluation, 0,
                         selfDetermined);
  }

  using PulseExpressions = std::array<const slang::ast::Expression *, 2>;
  llvm::DenseMap<std::pair<const slang::ast::SpecparamSymbol *, unsigned>,
                 PulseExpressions>
      boundPathPulses;

  PulseExpressions pathPulseExpressions(const slang::ast::SpecparamSymbol &node,
                                        unsigned corner) {
    auto [entry, inserted] =
        boundPathPulses.try_emplace(std::pair(&node, corner));
    if (inserted)
      entry->second = bindPathPulse(node, corner);
    return entry->second;
  }

  PulseExpressions bindPathPulse(const slang::ast::SpecparamSymbol &node,
                                 unsigned corner) {
    using namespace slang::ast;
    using namespace slang::syntax;
    const auto *scope = node.getParentScope();
    const auto *declaration =
        node.getSyntax() ? node.getSyntax()->as_if<SpecparamDeclaratorSyntax>()
                         : nullptr;
    const auto *typeSyntax = node.getDeclaredType()->getTypeSyntax();
    if (!declaration || !typeSyntax || !node.getInitializer())
      return {};
    // An inferred type follows the selected reject expression. An explicit
    // packed range can be reused only when its dimensions are
    // phase-independent.
    struct StableRange : SyntaxVisitor<StableRange> {
      bool stable = true;
      void handle(const MinTypMaxExpressionSyntax &) { stable = false; }
      void visitToken(slang::parsing::Token token) {
        using slang::parsing::TokenKind;
        if (token.kind == TokenKind::Identifier ||
            token.kind == TokenKind::SystemIdentifier)
          stable = false;
      }
    } range;
    const auto *implicit = typeSyntax->as_if<ImplicitTypeSyntax>();
    if (implicit && corner != minTypMaxPhase())
      for (const auto *dimension : implicit->dimensions)
        dimension->visit(range);
    if (!range.stable)
      return {};

    auto selectSyntax = [](const ExpressionSyntax *value, unsigned corner) {
      // Bind the selected root arm in its real assignment context. Slang
      // only propagates that context into its current compilation's arm.
      for (;;) {
        if (const auto *paren = value->as_if<ParenthesizedExpressionSyntax>())
          value = paren->expression;
        else if (const auto *mtm = value->as_if<MinTypMaxExpressionSyntax>()) {
          const ExpressionSyntax *choices[] = {mtm->min, mtm->typ, mtm->max};
          value = choices[corner];
        } else
          return value;
      }
    };
    auto hasFixedCallType = [](const Expression *expression) {
      // The result value can be opaque while an explicit scalar function
      // return type still fixes the context for the second limit.
      while (const auto *conversion =
                 expression->as_if<ConversionExpression>()) {
        if (!conversion->isImplicit())
          return false;
        expression = &conversion->operand();
      }
      const auto *call = expression->as_if<CallExpression>();
      const auto *target =
          call ? std::get_if<const SubroutineSymbol *>(&call->subroutine)
               : nullptr;
      const auto *syntax =
          target ? (*target)->declaredReturnType.getTypeSyntax() : nullptr;
      const auto *integer =
          syntax ? syntax->as_if<IntegerTypeSyntax>() : nullptr;
      return integer && integer->dimensions.empty();
    };
    auto flags = ASTFlags::SpecparamInitializer | ASTFlags::UnevaluatedBranch;
    auto lookup = LookupLocation::before(node);
    ASTContext rejectContext(*scope, lookup,
                             flags | ASTFlags::SpecifyBlock |
                                 ASTFlags::StaticInitializer);
    ASTContext errorContext(*scope, lookup, flags);
    const auto *syntax = selectSyntax(declaration->value1, corner);
    const Expression *bound = node.getInitializer();
    const slang::ast::Type *type = &node.getType();
    if (corner != minTypMaxPhase() && syntax != declaration->value1) {
      if (implicit)
        std::tie(bound, type) = Expression::bindImplicitParam(
            *typeSyntax, *syntax, declaration->equals.range(), rejectContext,
            rejectContext);
      else
        bound = &Expression::bindRValue(
            *type, *syntax, declaration->equals.range(), rejectContext);
    }
    if (!bound || bound->bad() || !type || type->isError())
      return {};
    if (!declaration->value2)
      return {bound, bound};
    // An opaque initializer can still have a known assignment type.
    const LabeledSpecparams original;
    if (corner != minTypMaxPhase() &&
        !(implicit && !implicit->dimensions.empty()) &&
        !hasFixedCallType(bound) &&
        !evaluateOrderedTiming(*bound, node, corner, original))
      return {bound, nullptr};
    const auto &error = Expression::bindRValue(
        *type, *selectSyntax(declaration->value2, corner),
        declaration->equals.range(), errorContext);
    return {bound, error.bad() ? nullptr : &error};
  }

  struct PathPulseTerminals {
    const slang::ast::Symbol *source;
    const slang::ast::Symbol *destination;
  };
  llvm::DenseMap<const slang::ast::SpecparamSymbol *,
                 std::optional<PathPulseTerminals>>
      pathPulseTerminals;

  std::optional<PathPulseTerminals>
  resolvePathPulse(const slang::ast::SpecparamSymbol &node) {
    using namespace slang::ast;
    auto *scope = node.getParentScope();
    StringRef name(node.name);
    if (!scope || scope->asSymbol().kind != SymbolKind::SpecifyBlock ||
        !name.consume_front("PATHPULSE$"))
      return std::nullopt;
    auto [entry, inserted] = pathPulseTerminals.try_emplace(&node);
    if (!inserted)
      return entry->second;
    if (name.empty())
      return entry->second = PathPulseTerminals{nullptr, nullptr};
    auto [sourceName, destinationName] = name.split('$');
    const auto *instance = scope->asSymbol().getParentScope();
    const Symbol *source = node.isPathPulse ? node.getPathSource() : nullptr;
    const Symbol *dest = node.isPathPulse ? node.getPathDest() : nullptr;
    // Slang resolves terminals for the two-limit declaration. A
    // single-limit declaration has the same module-scope lookup rules.
    if (!node.isPathPulse && instance && !sourceName.empty() &&
        !destinationName.empty()) {
      using Direction = SpecifyBlockSymbol::SpecifyTerminalDir;
      auto lookup = [&](StringRef terminal, slang::SourceLocation loc,
                        Direction direction) -> const Symbol * {
        slang::SourceRange range(loc, loc + terminal.size());
        const auto *symbol = Lookup::unqualifiedAt(
            *instance, terminal, LookupLocation::after(scope->asSymbol()),
            range);
        const auto *value = symbol ? symbol->as_if<ValueSymbol>() : nullptr;
        if (!value ||
            !SpecifyBlockSymbol::checkPathTerminal(*value, value->getType(),
                                                   *instance, direction, range))
          return nullptr;
        return symbol;
      };
      auto location = node.location + StringRef("PATHPULSE$").size();
      source = lookup(sourceName, location, Direction::Input);
      dest = lookup(destinationName, location + sourceName.size() + 1,
                    Direction::Output);
    }
    if (!source || !dest) {
      emitError(sourceLocation(node.location))
          << "PATHPULSE$ requires valid module path input and output terminals";
      sawInvalidNode = true;
      return std::nullopt;
    }
    return entry->second = PathPulseTerminals{source, dest};
  }

  struct ModulePathPulses {
    const slang::ast::SpecparamSymbol *fallback = nullptr;
    llvm::DenseMap<std::pair<StringRef, StringRef>,
                   const slang::ast::SpecparamSymbol *>
        specific;
  };
  llvm::DenseMap<const slang::ast::Scope *, ModulePathPulses> modulePathPulses;

  const slang::ast::SpecparamSymbol *
  findPathPulse(const slang::ast::TimingPathSymbol &node, StringRef source,
                StringRef destination) {
    using namespace slang::ast;
    const auto *scope = node.getParentScope()->asSymbol().getParentScope();
    if (!scope)
      return nullptr;
    auto [entry, inserted] = modulePathPulses.try_emplace(scope);
    auto &rules = entry->second;
    if (inserted)
      for (const auto &specify : scope->membersOfType<SpecifyBlockSymbol>())
        for (const auto &pulse : specify.membersOfType<SpecparamSymbol>()) {
          auto terminals = resolvePathPulse(pulse);
          if (!terminals)
            continue;
          if (!terminals->source) {
            if (!rules.fallback)
              rules.fallback = &pulse;
          } else {
            auto pathKey = [&](const Symbol &terminal) {
              return builder.getStringAttr(getSymbolPath(terminal)).getValue();
            };
            rules.specific[{pathKey(*terminals->source),
                            pathKey(*terminals->destination)}] = &pulse;
          }
        }
    auto specific = rules.specific.find({source, destination});
    return specific != rules.specific.end() ? specific->second : rules.fallback;
  }

  void addAuthoredPathPulse(NamedAttrList &attrs,
                            const slang::ast::SpecparamSymbol &node) {
    auto terminals = resolvePathPulse(node);
    if (!terminals)
      return;
    const auto scale =
        node.getParentScope()->getTimeScale().value_or(slang::TimeScale{});
    auto freeze = [&](const slang::ConstantValue &value) {
      return pathDelayFemtoseconds(value, getFemtoseconds(scale.base),
                                   getFemtoseconds(scale.precision));
    };
    auto reject = freeze(node.getValue());
    auto error = node.isPathPulse ? freeze(node.getPulseErrorLimit()) : reject;
    attrs.set("path_pulse_name", builder.getStringAttr(node.name));
    if (!reject || !error)
      return;
    attrs.set("path_pulse_reject_fs", builder.getI64IntegerAttr(*reject));
    attrs.set("path_pulse_error_fs", builder.getI64IntegerAttr(*error));
    if (terminals->source) {
      attrs.set("path_pulse_input",
                builder.getStringAttr(getSymbolPath(*terminals->source)));
      attrs.set("path_pulse_output",
                builder.getStringAttr(getSymbolPath(*terminals->destination)));
    }
    if (!collectVPIReflection)
      return;

    const LabeledSpecparams original;
    const unsigned active = minTypMaxPhase();
    std::array<int64_t, 6> banks;
    banks.fill(-1);
    banks[active * 2] = *reject;
    banks[active * 2 + 1] = *error;
    for (unsigned corner = 0; corner != 3; ++corner) {
      if (corner == active)
        continue;
      auto expressions = pathPulseExpressions(node, corner);
      for (auto [index, expression] : llvm::enumerate(expressions))
        if (expression)
          banks[corner * 2 + index] =
              freeze(evaluateOrderedTiming(*expression, node, corner, original))
                  .value_or(-1);
    }
    if (banks == std::array<int64_t, 6>{*reject, *error, *reject, *error,
                                        *reject, *error})
      attrs.set("path_pulse_invariant", builder.getUnitAttr());
    else
      attrs.set("path_pulse_corners_fs", builder.getDenseI64ArrayAttr(banks));
  }

  struct OrderedPathTiming {
    SDFAnnotationDatabase::DelayVector source;
    SmallVector<PathAnnotationEvent, 4> events;
  };

  OrderedPathTiming
  prepareOrderedPathTiming(const slang::ast::TimingPathSymbol &path,
                           ArrayRef<const slang::ast::Expression *> delays,
                           const slang::ast::SpecparamSymbol *pulse,
                           unsigned corner, uint64_t unitFs,
                           uint64_t precisionFs,
                           ArrayRef<PathAnnotationEvent> sdfEvents) {
    const LabeledSpecparams original;
    OrderedPathTiming result;
    result.events.assign(sdfEvents.begin(), sdfEvents.end());
    auto freeze = [&](const slang::ast::Expression &expression,
                      const slang::ast::Symbol &owner,
                      const LabeledSpecparams &labels, bool selfDetermined) {
      return pathDelayFemtoseconds(
          evaluateOrderedTiming(expression, owner, corner, labels,
                                selfDetermined, labels.reevaluated.empty()),
          unitFs, precisionFs);
    };
    for (const auto *expression : delays)
      result.source.push_back(freeze(*expression, path, original, true));

    if (!sdfAnnotations.hasSpecparamAnnotations() ||
        !timing::isPathDelayCount(delays.size()))
      return result;
    std::array<const slang::ast::Expression *, 14> expressions{};
    llvm::copy(delays, expressions.begin());
    if (pulse) {
      auto [reject, error] = pathPulseExpressions(*pulse, corner);
      expressions[12] = reject;
      expressions[13] = error;
    }
    auto dependencies = collectLabelDependencies(expressions, corner);
    LabeledSpecparams values;
    SDFAnnotationDatabase::DelayVector authored = result.source;
    for (const auto &event : dependencies.updates) {
      uint16_t affected =
          applyOrderedLabel(event, dependencies, corner, values);
      if (!affected)
        continue;
      std::array<bool, 12> rawMask{};
      for (auto [index, expression] : llvm::enumerate(delays))
        if (affected & (1u << index)) {
          authored[index] = freeze(*expression, path, values, true);
          rawMask[index] = true;
        }
      // Derive the affected transitions and their new values independently.
      // A min/max expression uses the authored bank, even when an earlier
      // IOPATH replaced one of its input transitions.
      auto either = [](bool left, bool right) { return left || right; };
      auto changed = timing::expandPathDelays(rawMask.data(), delays.size(),
                                              either, either);
      auto replacement = expandTimingDelays(authored);
      SmallVector<int64_t, 15> record{0};
      for (auto [index, value] : llvm::enumerate(replacement))
        if (changed[index]) {
          record.front() |= 1u << index;
          record.push_back(value.value_or(-1));
        }
      for (unsigned index : {12, 13})
        if (affected & (1u << index)) {
          record.front() |= 1u << index;
          record.push_back(
              freeze(*expressions[index], *pulse, values, false).value_or(-1));
        }
      result.events.push_back({event.annotation, PathAnnotationEvent::Label,
                               builder.getDenseI64ArrayAttr(record)});
    }
    if (!dependencies.updates.empty())
      llvm::stable_sort(result.events, [](const auto &left, const auto &right) {
        return left.annotation->precedes(*right.annotation);
      });
    return result;
  }

  /// IEEE 1800-2023 32.4.4: an interconnect delay delays the signal that the
  /// load port's internal net receives. Fold the ordered annotations into the
  /// net's own propagation delay (rise, fall, turn-off).
  void addInterconnectDelay(
      NamedAttrList &attrs,
      const SDFAnnotationDatabase::DelayAnnotations &annotations,
      const slang::ast::NetSymbol &node) {
    using DelayAnnotation = SDFAnnotationDatabase::DelayAnnotation;
    if (attrs.get("unsupported_delay")) {
      emitError(sourceLocation(node.location))
          << "IEEE 1800-2023 32.4.4: SDF interconnect annotation of a net "
             "with a non-constant delay is not supported";
      sawInvalidNode = true;
      return;
    }
    std::array<int64_t, 3> current{0, 0, 0};
    if (auto existing =
            llvm::dyn_cast_if_present<DenseI64ArrayAttr>(attrs.get("delay_fs"))) {
      ArrayRef<int64_t> values = existing.asArrayRef();
      if (!values.empty() && values.size() <= 3)
        current = timing::expandGateDelays(values.data(), values.size());
    }
    for (const DelayAnnotation &annotation : annotations) {
      for (auto [index, update] : llvm::enumerate(annotation.delays)) {
        if (!update || index >= current.size())
          continue;
        if (annotation.kind == DelayAnnotation::Kind::Absolute) {
          current[index] = *update;
          continue;
        }
        int64_t sum;
        if (__builtin_add_overflow(current[index], *update, &sum) || sum < 0) {
          llvm::errs() << *annotation.filename << ':' << annotation.line << ':'
                       << annotation.column
                       << ": error: SDF INCREMENT produces a negative or "
                          "overflowing interconnect delay\n";
          sawInvalidNode = true;
          return;
        }
        current[index] = sum;
      }
    }
    attrs.set("delay_fs", builder.getDenseI64ArrayAttr(current));
  }

  void importPrimitiveDelay(const slang::ast::TimingControl *delay,
                            const slang::ast::Symbol &symbol) {
    if (!delay || (!delay->as_if<slang::ast::DelayControl>() &&
                   !delay->as_if<slang::ast::Delay3Control>()))
      return;
    // IEEE 1800-2023 37.3.4 (lrm-2023.txt:65984–65991) separates the
    // source constant delay inventory from executable propagation delays.
    NamedAttrList frozen;
    if (!addStaticPropagationDelay(frozen, delay, symbol))
      return;
    Block *block = builder.getInsertionBlock();
    Operation *previous = block->empty() ? nullptr : &block->back();
    delay->visit(*this);
    if (!block->empty() && &block->back() != previous)
      block->back().setAttr("vpi_primitive_authored_delay",
                            builder.getUnitAttr());
  }

  void importPrimitiveDelay(const slang::ast::PrimitiveInstanceSymbol &node) {
    const auto *parent = node.getHierarchicalParent();
    if (!parent ||
        parent->asSymbol().kind != slang::ast::SymbolKind::InstanceArray)
      importPrimitiveDelay(node.getDelay(), node);
  }

  void importPrimitiveDelay(const slang::ast::InstanceArraySymbol &node) {
    const auto *parent = node.getHierarchicalParent();
    if (parent &&
        parent->asSymbol().kind == slang::ast::SymbolKind::InstanceArray)
      return;
    // A primitive array has one source delay occurrence. Slang exposes
    // its bound delay on each elaborated leaf, rather than on the array.
    const slang::ast::Symbol *leaf = &node;
    while (const auto *array = leaf->as_if<slang::ast::InstanceArraySymbol>()) {
      if (array->elements.empty())
        return;
      leaf = array->elements.front();
    }
    if (const auto *primitive =
            leaf->as_if<slang::ast::PrimitiveInstanceSymbol>())
      importPrimitiveDelay(primitive->getDelay(), *primitive);
  }

  bool addPropagationDelay(NamedAttrList &attrs,
                           const slang::ast::TimingControl *control,
                           const slang::ast::Symbol &symbol,
                           bool reflectPrimitive = false) {
    if (addStaticPropagationDelay(attrs, control, symbol, reflectPrimitive))
      return true;
    if (!control || (!control->as_if<slang::ast::DelayControl>() &&
                     !control->as_if<slang::ast::Delay3Control>()))
      return false;
    // Preserve nonconstant expressions for evaluation at each transition
    // (IEEE 1800-2023 10.3.3 and 28.16, lrm-2023.txt:15962–15993,
    // 16007–16010,56472–56491). Path and zero modes omit distributed delay.
    int mode = delayModeOf(symbol);
    if (mode != 2 && mode != 5)
      attrs.set(sim::metadata::RuntimePropagationUnitDelay::getNameStr(),
                builder.getBoolAttr(mode == 4));
    return true;
  }

  bool addStaticPropagationDelay(NamedAttrList &attrs,
                                 const slang::ast::TimingControl *control,
                                 const slang::ast::Symbol &contextSymbol,
                                 bool reflectPrimitive = false) {
    if (!control && !reflectPrimitive)
      return true;
    SmallVector<const slang::ast::Expression *, 3> expressions;
    if (const auto *delay =
            control ? control->as_if<slang::ast::DelayControl>() : nullptr) {
      expressions.push_back(&delay->expr);
    } else if (const auto *delay =
                   control ? control->as_if<slang::ast::Delay3Control>()
                           : nullptr) {
      expressions.push_back(&delay->expr1);
      if (delay->expr2)
        expressions.push_back(delay->expr2);
      if (delay->expr3)
        expressions.push_back(delay->expr3);
    } else if (control) {
      return false;
    }

    slang::TimeScale scale;
    if (const slang::ast::Scope *scope = contextSymbol.getParentScope())
      scale = scope->getTimeScale().value_or(slang::TimeScale{});
    uint64_t unitFs = getFemtoseconds(scale.base);
    uint64_t precisionFs = getFemtoseconds(scale.precision);
    if (unitFs == 0 || precisionFs == 0 || unitFs < precisionFs ||
        unitFs % precisionFs != 0)
      return false;

    // IEEE 1800-2017 6.20.5 permits specparams in timing and delay
    // expressions. Slang deliberately excludes specparams from an ordinary
    // constant-evaluation context, so opt into them for the static
    // propagation-delay snapshot taken at elaboration.
    slang::ast::EvalContext evalContext(
        contextSymbol, slang::ast::EvalFlags::SpecparamsAllowed);
    auto freeze =
        [&](const slang::ConstantValue &value) -> std::optional<int64_t> {
      if (!value)
        return std::nullopt;
      long double amount = 0;
      if (value.isInteger()) {
        const slang::SVInt &integer = value.integer();
        if (!integer.hasUnknown() &&
            !(integer.isSigned() && integer.isNegative())) {
          std::optional<uint64_t> converted = integer.as<uint64_t>();
          if (!converted)
            return std::nullopt;
          amount = static_cast<long double>(*converted);
        }
      } else if (value.isReal()) {
        amount = static_cast<long double>(value.real());
      } else if (value.isShortReal()) {
        amount = static_cast<long double>(value.shortReal());
      } else {
        return std::nullopt;
      }
      if (!std::isfinite(amount))
        return std::nullopt;
      if (amount < 0)
        amount = 0;
      long double steps =
          amount * static_cast<long double>(unitFs / precisionFs);
      long double femtoseconds = std::round(steps) * precisionFs;
      if (!std::isfinite(femtoseconds) || femtoseconds < 0 ||
          femtoseconds >= 0x1p63L)
        return std::nullopt;
      return static_cast<int64_t>(femtoseconds);
    };
    // Annex E names the delay modes and leaves their meaning to the established
    // convention of its source tool: path mode ignores the distributed delays
    // on nets, gates and continuous assignments, zero mode every delay, and
    // unit mode makes a nonzero distributed delay one precision step.
    int32_t delayMode = delayModeOf(contextSymbol);
    bool disabled = delayMode == 2 || delayMode == 5;
    auto applyMode = [&](int64_t delay) {
      if (disabled)
        return int64_t{0};
      return delayMode == 4 && delay ? static_cast<int64_t>(precisionFs)
                                     : delay;
    };
    SmallVector<int64_t, 3> delays;
    for (const auto *expression : expressions) {
      auto delay =
          freeze(evalFrozenDelay(*expression, evalContext, contextSymbol));
      if (!delay)
        return false;
      delays.push_back(applyMode(*delay));
    }
    if (!disabled && control)
      attrs.set("delay_fs", builder.getDenseI64ArrayAttr(delays));
    if (!reflectPrimitive)
      return true;

    // Preserve the primitive's own value before path preparation can
    // compose it with a destination path delay.
    if (delays.empty())
      delays.push_back(0);
    attrs.set("vpi_primitive_delay_fs", builder.getDenseI64ArrayAttr(delays));
    unsigned active = minTypMaxPhase();
    attrs.set("vpi_primitive_delay_phase", builder.getI32IntegerAttr(active));
    if (!disabled && delayMode != 4)
      attrs.set("vpi_primitive_enable_delay_writes", builder.getUnitAttr());
    SmallVector<int64_t, 10> banks{static_cast<int64_t>(active)};
    for (unsigned phase = 0; phase != 3; ++phase) {
      if (phase == active || disabled || expressions.empty()) {
        llvm::append_range(banks, delays);
        continue;
      }
      for (const auto *expression : expressions) {
        auto dependencies = collectLabelDependencies({expression}, phase);
        LabeledSpecparams labels;
        for (const auto &update : dependencies.updates)
          applyOrderedLabel(update, dependencies, phase, labels);
        auto delay =
            freeze(evaluateOrderedTiming(*expression, contextSymbol, phase,
                                         labels, /*selfDetermined=*/true));
        if (!delay)
          return true;
        banks.push_back(applyMode(*delay));
      }
    }
    attrs.set("vpi_primitive_delay_banks_fs",
              builder.getDenseI64ArrayAttr(banks));
    return true;
  }

  // IEEE 1800-2023 7.3, 7.3.2: dynamic types shall not be used in untagged
  // unions. Slang rejects the chandle and dynamically sized array members but
  // admits string, which a typedef nobody uses still declares, so every semantic
  // type is checked when it is first seen.
  void diagnoseUntaggedUnionStrings(const slang::ast::Type &sourceType) {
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

  template <typename Op, typename Node>
  void addSpecificAttributes(const Node &node, NamedAttrList &attrs) {
    using T = std::remove_cvref_t<Node>;
    OperationName operationName(Op::getOperationName(), builder.getContext());
#define SET_OP_ATTR(Name, Value)                                               \
  attrs.set(Op::get##Name##AttrName(operationName), (Value))

    if constexpr (std::same_as<T, slang::ast::ProceduralBlockSymbol> ||
                  std::same_as<T, slang::ast::ContinuousAssignSymbol> ||
                  std::same_as<T, slang::ast::PrimitiveInstanceSymbol> ||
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
      using TimingPath = slang::ast::TimingPathSymbol;
      attrs.set("timing_connection_full",
                builder.getBoolAttr(node.connectionKind ==
                                    TimingPath::ConnectionKind::Full));
      attrs.set("timing_polarity",
                builder.getI32IntegerAttr(static_cast<int32_t>(node.polarity)));
      attrs.set(
          "timing_edge_polarity",
          builder.getI32IntegerAttr(static_cast<int32_t>(node.edgePolarity)));
      attrs.set(
          "timing_edge_identifier",
          builder.getI32IntegerAttr(static_cast<int32_t>(node.edgeIdentifier)));
      const slang::ast::Expression *edgeSource = node.getEdgeSourceExpr();
      if (edgeSource)
        attrs.set("timing_edge_sensitive", builder.getUnitAttr());
      attrs.set("timing_state_dependent",
                builder.getBoolAttr(node.isStateDependent));
      if (node.getConditionExpr())
        attrs.set("timing_condition", builder.getUnitAttr());
      else if (node.isStateDependent)
        attrs.set("timing_ifnone", builder.getUnitAttr());

      struct DirectTimingTerminal {
        std::string path;
        uint64_t rootWidth;
        uint64_t low;
        uint64_t width;
        uint64_t lsb;
      };
      slang::ast::EvalContext terminalEvalContext(node);
      auto directStaticTerminal = [&](const slang::ast::Expression *expression)
          -> std::optional<DirectTimingTerminal> {
        if (!expression || !expression->type)
          return std::nullopt;
        const slang::ast::Symbol *symbol = expression->getSymbolReference();
        if (!symbol)
          return std::nullopt;
        const auto *value = symbol->template as_if<slang::ast::ValueSymbol>();
        if (!value)
          return std::nullopt;
        uint64_t width = expression->type->getBitWidth();
        uint64_t rootWidth = value->getType().getBitWidth();
        if (width == 0 || rootWidth == 0 || width > rootWidth ||
            !value->getType().hasFixedRange())
          return std::nullopt;
        uint64_t low = 0;
        uint64_t lsb = 0;
        if (expression->kind == slang::ast::ExpressionKind::ElementSelect ||
            expression->kind == slang::ast::ExpressionKind::RangeSelect) {
          // Slang normalizes a packed selector into physical offsets from the
          // right-hand end of the declared root range. Preserve the normalized
          // right bound separately: Clause 30.4.3 samples that semantic LSB,
          // which is not necessarily the low storage offset for an ascending
          // or reversed selected descriptor.
          std::optional<slang::ConstantRange> selected =
              expression->evalSelector(terminalEvalContext,
                                       /*enforceBounds=*/false);
          if (!selected || selected->left < 0 || selected->right < 0 ||
              selected->fullWidth() != width)
            return std::nullopt;
          low = static_cast<uint64_t>(selected->lower());
          lsb = static_cast<uint64_t>(selected->right);
          if (low > rootWidth || width > rootWidth - low)
            return std::nullopt;
        } else if (width != rootWidth) {
          return std::nullopt;
        }
        return DirectTimingTerminal{getSymbolPath(*symbol), rootWidth, low,
                                    width, lsb};
      };

      auto inputs = node.getInputs();
      auto outputs = node.getOutputs();
      attrs.set("timing_input_count", builder.getI64IntegerAttr(inputs.size()));
      attrs.set("timing_output_count",
                builder.getI64IntegerAttr(outputs.size()));
      if (collectVPIReflection) {
        attrs.set("timing_source_terminals", builder.getUnitAttr());
        attrs.set("timing_source_delay_count",
                  builder.getI64IntegerAttr(node.getDelays().size()));
      }
      SmallVector<Attribute> inputPaths;
      SmallVector<int64_t> inputWidths;
      SmallVector<Attribute> inputTerminals;
      for (const slang::ast::Expression *input : inputs) {
        std::optional<DirectTimingTerminal> terminal =
            directStaticTerminal(input);
        if (!terminal) {
          inputPaths.clear();
          inputWidths.clear();
          inputTerminals.clear();
          break;
        }
        inputPaths.push_back(builder.getStringAttr(terminal->path));
        inputWidths.push_back(terminal->width);
        inputTerminals.push_back(builder.getDictionaryAttr({
            builder.getNamedAttr("path", builder.getStringAttr(terminal->path)),
            builder.getNamedAttr(
                "root_width", builder.getI64IntegerAttr(terminal->rootWidth)),
            builder.getNamedAttr("low",
                                 builder.getI64IntegerAttr(terminal->low)),
            builder.getNamedAttr("width",
                                 builder.getI64IntegerAttr(terminal->width)),
            builder.getNamedAttr("lsb",
                                 builder.getI64IntegerAttr(terminal->lsb)),
        }));
      }
      if (inputPaths.size() == inputs.size()) {
        attrs.set("timing_input_paths", builder.getArrayAttr(inputPaths));
        attrs.set("timing_input_widths",
                  builder.getDenseI64ArrayAttr(inputWidths));
        attrs.set("timing_input_terminals",
                  builder.getArrayAttr(inputTerminals));
        if (inputs.size() == 1)
          attrs.set("timing_input_path", cast<StringAttr>(inputPaths.front()));
      }
      std::optional<DirectTimingTerminal> output;
      if (outputs.size() == 1)
        output = directStaticTerminal(outputs.front());
      if (output) {
        attrs.set("timing_output_path", builder.getStringAttr(output->path));
        attrs.set("timing_output_width",
                  builder.getI64IntegerAttr(output->width));
        attrs.set(
            "timing_output_terminal",
            builder.getDictionaryAttr({
                builder.getNamedAttr("path",
                                     builder.getStringAttr(output->path)),
                builder.getNamedAttr(
                    "root_width", builder.getI64IntegerAttr(output->rootWidth)),
                builder.getNamedAttr("low",
                                     builder.getI64IntegerAttr(output->low)),
                builder.getNamedAttr("width",
                                     builder.getI64IntegerAttr(output->width)),
                builder.getNamedAttr("lsb",
                                     builder.getI64IntegerAttr(output->lsb)),
            }));
      }

      slang::TimeScale scale;
      if (const slang::ast::Scope *scope = node.getParentScope())
        scale = scope->getTimeScale().value_or(slang::TimeScale{});
      uint64_t unitFs = getFemtoseconds(scale.base);
      uint64_t precisionFs = getFemtoseconds(scale.precision);
      auto authored = node.getDelays();
      ArrayRef<const slang::ast::Expression *> expressions(authored.data(),
                                                           authored.size());
      const auto *annotations = sdfAnnotations.getTimingPathAnnotations(node);
      const auto *pulses = sdfAnnotations.getPathPulseAnnotations(node);
      SmallVector<PathAnnotationEvent, 4> sdfEvents;
      if (annotations)
        for (const auto &annotation : *annotations)
          sdfEvents.push_back({&annotation, PathAnnotationEvent::Delay, {}});
      if (pulses)
        for (const auto &pulse : *pulses)
          sdfEvents.push_back({&pulse, PathAnnotationEvent::Pulse, {}});
      llvm::stable_sort(sdfEvents, [](const auto &left, const auto &right) {
        return left.annotation->precedes(*right.annotation);
      });
      const slang::ast::SpecparamSymbol *authoredPulse = nullptr;
      if (sdfAnnotations.hasSpecparamAnnotations() && output &&
          !inputPaths.empty())
        authoredPulse =
            findPathPulse(node, cast<StringAttr>(inputPaths.front()).getValue(),
                          output->path);

      const unsigned activeCorner = minTypMaxPhase();
      auto selected = prepareOrderedPathTiming(node, expressions, authoredPulse,
                                               activeCorner, unitFs,
                                               precisionFs, sdfEvents);
      bool hasDelayUpdates =
          llvm::any_of(selected.events, [](const auto &event) {
            return event.kind == PathAnnotationEvent::Delay ||
                   (event.label && (event.label.asArrayRef().front() & 0xfff));
          });
      const PathAnnotation *overflow = nullptr;
      auto active = applySDFPathDelays(selected.source, selected.events,
                                       activeCorner, activeCorner, &overflow);
      bool staticDelays = bool(active);
      SmallVector<int64_t, 12> delays;
      if (active) {
        delays = std::move(*active);
      } else if (hasDelayUpdates) {
        if (overflow)
          llvm::errs() << *overflow->filename << ':' << overflow->line << ':'
                       << overflow->column
                       << ": error: SDF INCREMENT produces a negative "
                          "or overflowing path delay\n";
        else
          emitError(sourceLocation(node.location))
              << "static SDF sparse or incremental delay fields require "
                 "constant current path delays";
        sawInvalidNode = true;
      }
      attrs.set("timing_delay_count",
                builder.getI64IntegerAttr(
                    hasDelayUpdates ? delays.size() : node.getDelays().size()));
      // Only path mode and the default use the delays of module paths (see
      // addStaticPropagationDelay). A zero path delay leaves the distributed
      // delay in force (30.6).
      int32_t delayMode = delayModeOf(node);
      bool disabled = delayMode == 3 || delayMode == 4 || delayMode == 5;
      if (staticDelays && disabled)
        llvm::fill(delays, int64_t{0});
      if (staticDelays)
        attrs.set("timing_delay_fs", builder.getDenseI64ArrayAttr(delays));

      bool literalDelays =
          llvm::all_of(expressions, [](const auto *expression) {
            using Kind = slang::ast::ExpressionKind;
            return expression->kind == Kind::IntegerLiteral ||
                   expression->kind == Kind::RealLiteral ||
                   expression->kind == Kind::TimeLiteral;
          });
      ArrayAttr plan;
      if (staticDelays && !disabled && !selected.events.empty())
        plan = buildSDFPulsePlan(builder, selected.source, selected.events,
                                 activeCorner, activeCorner);
      if (staticDelays && (disabled || (literalDelays && !hasDelayUpdates)))
        attrs.set("timing_delay_invariant", builder.getUnitAttr());

      if (staticDelays && !disabled && collectVPIReflection &&
          (plan || hasDelayUpdates || !literalDelays || authoredPulse)) {
        std::array<SmallVector<int64_t, 12>, 3> banks;
        std::array<ArrayAttr, 3> candidates;
        bool exact = true, sameArity = true;
        bool needsPlan = bool(plan);
        banks[activeCorner] = delays;
        for (unsigned corner = 0; corner != 3; ++corner) {
          if (corner == activeCorner)
            continue;
          auto alternate =
              prepareOrderedPathTiming(node, expressions, authoredPulse, corner,
                                       unitFs, precisionFs, sdfEvents);
          auto bank = applySDFPathDelays(alternate.source, alternate.events,
                                         corner, activeCorner);
          if (!bank) {
            exact = false;
            break;
          }
          sameArity &= bank->size() == delays.size();
          banks[corner] = std::move(*bank);
          needsPlan |= !alternate.events.empty();
          candidates[corner] =
              buildSDFPulsePlan(builder, alternate.source, alternate.events,
                                corner, activeCorner);
        }
        if (exact) {
          if (!sameArity)
            for (auto &bank : banks) {
              auto expanded =
                  timing::expandPathDelays(bank.data(), bank.size());
              bank.assign(expanded.begin(), expanded.end());
            }
          if (llvm::all_of(banks, [&](const auto &bank) {
                return bank == banks[activeCorner];
              })) {
            attrs.set("timing_delay_invariant", builder.getUnitAttr());
          } else {
            SmallVector<int64_t, 36> corners;
            for (const auto &bank : banks)
              llvm::append_range(corners, bank);
            attrs.set("timing_delay_corners_fs",
                      builder.getDenseI64ArrayAttr(corners));
          }
          if (needsPlan) {
            if (!plan)
              plan =
                  buildSDFPulsePlan(builder, selected.source, selected.events,
                                    activeCorner, activeCorner);
            candidates[activeCorner] = plan;
            if (llvm::all_of(candidates, [](ArrayAttr candidate) {
                  return bool(candidate);
                })) {
              SmallVector<Attribute, 4> plans{
                  builder.getI32IntegerAttr(activeCorner)};
              for (ArrayAttr candidate : candidates)
                plans.push_back(candidate == plan
                                    ? Attribute(builder.getUnitAttr())
                                    : Attribute(candidate));
              attrs.set("sdf_pulse_corner_plans", builder.getArrayAttr(plans));
            }
          }
        }
      }
      if (plan) {
        attrs.set("sdf_pulse_plan", plan);
      } else if (pulses) {
        // IEEE 1800-2023 30.7.3 gives SDF PATHPULSE the final precedence over
        // the specparam and default limits; an empty SDF field keeps the
        // value from earlier annotations.
        std::optional<int64_t> reject, error;
        for (const auto &pulse : *pulses) {
          if (pulse.inactive)
            attrs.set("sdf_unselected_pulse_limits", builder.getUnitAttr());
          if (pulse.percentLimits) {
            // The disabled path has zero delay at every transition.
            if ((*pulse.percentLimits)[activeCorner][0])
              reject = 0;
            if ((*pulse.percentLimits)[activeCorner][1])
              error = 0;
            continue;
          }
          if (pulse.delays[0])
            reject = pulse.delays[0];
          if (pulse.delays[1])
            error = pulse.delays[1];
        }
        if (reject)
          attrs.set("sdf_pulse_reject_fs", builder.getI64IntegerAttr(*reject));
        if (error)
          attrs.set("sdf_pulse_error_fs", builder.getI64IntegerAttr(*error));
      }

      bool shapeSupported = false;
      if (inputTerminals.size() == inputs.size() && output) {
        if (node.connectionKind == TimingPath::ConnectionKind::Parallel)
          shapeSupported =
              inputs.size() == 1 &&
              static_cast<uint64_t>(inputWidths.front()) == output->width;
        else
          shapeSupported = !inputs.empty();
      }
      // IEEE 1800-2017 30.4.7 makes path polarity a declaration of the
      // expected relationship between source and destination transitions; it
      // does not invert data or alter which destination transition-delay bank
      // is selected. All three legal simple-path polarities can therefore use
      // the same frozen driver-delay representation.
      bool supportedCandidate =
          shapeSupported && outputs.size() == 1 && staticDelays &&
          (!edgeSource || !node.isStateDependent || node.getConditionExpr()) &&
          (edgeSource || (node.edgePolarity == TimingPath::Polarity::Unknown &&
                          node.edgeIdentifier == slang::ast::EdgeKind::None)) &&
          (hasDelayUpdates || delays.size() == node.getDelays().size()) &&
          (delays.size() == 1 || delays.size() == 2 || delays.size() == 3 ||
           delays.size() == 6 || delays.size() == 12);
      if (supportedCandidate)
        attrs.set("talos.simple_timing_path", builder.getUnitAttr());
    }

    if constexpr (std::same_as<T, slang::ast::SystemTimingCheckSymbol>) {
      auto arguments = node.getArguments();
      attrs.set("timing_check_kind",
                builder.getI32IntegerAttr(
                    static_cast<int32_t>(node.timingCheckKind)));
      attrs.set("timing_check_arg_count",
                builder.getI64IntegerAttr(arguments.size()));
      SmallVector<int64_t> hasExpression;
      SmallVector<int64_t> hasCondition;
      SmallVector<int64_t> expressionChildren;
      SmallVector<int64_t> conditionChildren;
      SmallVector<Attribute> edges;
      SmallVector<Attribute> descriptors;
      SmallVector<int32_t> effectiveEdges;
      SmallVector<int32_t> conditionPredicates;
      SmallVector<int64_t> isTime;
      hasExpression.reserve(arguments.size());
      hasCondition.reserve(arguments.size());
      expressionChildren.reserve(arguments.size());
      conditionChildren.reserve(arguments.size());
      edges.reserve(arguments.size());
      descriptors.reserve(arguments.size());
      effectiveEdges.reserve(arguments.size());
      conditionPredicates.reserve(arguments.size());
      isTime.reserve(arguments.size());
      slang::TimeScale scale;
      if (const slang::ast::Scope *scope = node.getParentScope())
        scale = scope->getTimeScale().value_or(slang::TimeScale{});
      uint64_t unitFs = getFemtoseconds(scale.base);
      uint64_t precisionFs = getFemtoseconds(scale.precision);
      slang::ast::EvalContext evalContext(node);
      int64_t nextChild = 0;
      const bool knownScale = unitFs != 0 && precisionFs != 0 &&
                              unitFs >= precisionFs &&
                              unitFs % precisionFs == 0;
      // Only the first four syntax slots can carry times. Keep each value
      // independently, so a known SDF replacement can cover an unavailable
      // authored value without discarding other slots.
      using TimeFields = std::array<std::optional<int64_t>, 4>;
      TimeFields selectedTimes{};
      std::array<const slang::ast::Expression *, 4> timeExpressions{};
      auto isTimeSlot = [&](size_t index) {
        using Kind = slang::ast::SystemTimingCheckKind;
        switch (node.timingCheckKind) {
        case Kind::Setup:
        case Kind::Hold:
        case Kind::Recovery:
        case Kind::Removal:
        case Kind::Skew:
        case Kind::TimeSkew:
          return index == 2;
        case Kind::SetupHold:
        case Kind::RecRem:
        case Kind::FullSkew:
          return index == 2 || index == 3;
        case Kind::Period:
          return index == 1;
        case Kind::Width:
          return index == 1 || index == 2;
        case Kind::NoChange:
          return index == 2 || index == 3;
        default:
          return false;
        }
      };
      auto roundLimit =
          [&](const slang::ConstantValue &value) -> std::optional<int64_t> {
        long double amount = 0;
        if (value.isInteger()) {
          const slang::SVInt &integer = value.integer();
          if (integer.hasUnknown())
            return std::nullopt;
          std::optional<int64_t> converted = integer.as<int64_t>();
          if (!converted)
            return std::nullopt;
          amount = static_cast<long double>(*converted);
        } else if (value.isReal()) {
          amount = static_cast<long double>(value.real());
        } else if (value.isShortReal()) {
          amount = static_cast<long double>(value.shortReal());
        } else {
          return std::nullopt;
        }
        // IEEE 1800-2017 3.14.1 rounds delay/time values to the declaring
        // design element's time precision before simulation; freeze this
        // Clause 31 limit in that precision here.
        long double steps =
            amount * static_cast<long double>(unitFs / precisionFs);
        long double femtoseconds = std::round(steps) * precisionFs;
        if (!std::isfinite(femtoseconds) ||
            femtoseconds <
                static_cast<long double>(std::numeric_limits<int64_t>::min()) ||
            femtoseconds >= 0x1p63L)
          return std::nullopt;
        return static_cast<int64_t>(femtoseconds);
      };
      using CheckKind = slang::ast::SystemTimingCheckKind;
      auto unwrapImplicitConversions = [](const slang::ast::Expression *expr) {
        while (const auto *conversion =
                   expr ? expr->as_if<slang::ast::ConversionExpression>()
                        : nullptr) {
          if (!conversion->isImplicit())
            break;
          expr = &conversion->operand();
        }
        return expr;
      };
      auto classifyCondition = [&](const slang::ast::Expression *condition) {
        if (!condition)
          return int32_t{-1};
        const slang::ast::Expression *expression =
            unwrapImplicitConversions(condition);
        if (const auto *unary =
                expression->as_if<slang::ast::UnaryExpression>()) {
          // IEEE 1800-2017 31.7 applies this outer operator after reducing
          // the conditioning expression to its LSB. Freeze the operator even
          // when its operand needs a compiled observer later.
          if (unary->op == slang::ast::UnaryOperator::BitwiseNot)
            return int32_t{1}; // known zero
          return int32_t{0};
        }
        const auto *binary = expression->as_if<slang::ast::BinaryExpression>();
        if (!binary)
          return int32_t{0};
        slang::ConstantValue constant = binary->right().eval(evalContext);
        if (!constant.isInteger() || constant.integer().hasUnknown())
          return int32_t{0};
        std::optional<uint64_t> value = constant.integer().as<uint64_t>();
        if (!value || *value > 1)
          return int32_t{0};
        int32_t base = -1;
        switch (binary->op) {
        case slang::ast::BinaryOperator::Equality:
          base = 2;
          break;
        case slang::ast::BinaryOperator::Inequality:
          base = 4;
          break;
        case slang::ast::BinaryOperator::CaseEquality:
          base = 6;
          break;
        case slang::ast::BinaryOperator::CaseInequality:
          base = 8;
          break;
        default:
          return int32_t{0};
        }
        return base + static_cast<int32_t>(*value);
      };
      for (auto [index, argument] : llvm::enumerate(arguments)) {
        hasExpression.push_back(argument.expr != nullptr);
        hasCondition.push_back(argument.condition != nullptr);
        expressionChildren.push_back(argument.expr ? nextChild++ : -1);
        conditionChildren.push_back(argument.condition ? nextChild++ : -1);
        edges.push_back(slangir::EdgeKindAttr::get(builder.getContext(),
                                                   convertEnum(argument.edge)));
        SmallVector<Attribute> encoded;
        encoded.reserve(argument.edgeDescriptors.size());
        uint32_t descriptorMask = 0;
        for (const auto &descriptor : argument.edgeDescriptors) {
          encoded.push_back(builder.getStringAttr(
              StringRef(descriptor.data(), descriptor.size())));
          auto lowerDescriptor = [](char value) {
            return value == 'X' || value == 'Z' ? value + ('a' - 'A') : value;
          };
          char from = lowerDescriptor(descriptor[0]);
          char to = lowerDescriptor(descriptor[1]);
          if (from == '0' && to == '1')
            descriptorMask |= 1u << 0;
          else if (from == '0' && (to == 'x' || to == 'z'))
            descriptorMask |= 1u << 1;
          else if (from == '1' && to == '0')
            descriptorMask |= 1u << 2;
          else if (from == '1' && (to == 'x' || to == 'z'))
            descriptorMask |= 1u << 3;
          else if ((from == 'x' || from == 'z') && to == '0')
            descriptorMask |= 1u << 4;
          else if ((from == 'x' || from == 'z') && to == '1')
            descriptorMask |= 1u << 5;
        }
        descriptors.push_back(builder.getArrayAttr(encoded));
        int32_t effectiveEdge =
            static_cast<int32_t>(convertEnum(argument.edge));
        if (!argument.edgeDescriptors.empty()) {
          // IEEE 1800-2017 31.5 treats Z as X in transition descriptors.
          // Canonical sets keep their standard-edge spelling; proper subsets
          // freeze their six classes into the existing clock-entry edge word.
          effectiveEdge =
              descriptorMask == 0x23
                  ? static_cast<int32_t>(slangir::EdgeKind::PosEdge)
              : descriptorMask == 0x1c
                  ? static_cast<int32_t>(slangir::EdgeKind::NegEdge)
              : descriptorMask == 0x3f
                  ? static_cast<int32_t>(slangir::EdgeKind::BothEdges)
                  : static_cast<int32_t>(0x100 | descriptorMask);
        }
        effectiveEdges.push_back(effectiveEdge);
        conditionPredicates.push_back(classifyCondition(argument.condition));
        bool time = isTimeSlot(index);
        isTime.push_back(time);
        if (!time)
          continue;
        timeExpressions[index] = argument.expr;
        bool omittedThreshold = node.timingCheckKind == CheckKind::Width &&
                                index == 2 && !argument.expr &&
                                (arguments.size() <= 3 || !arguments[3].expr);
        if (omittedThreshold)
          selectedTimes[index] = 0;
        else if (argument.expr && knownScale)
          selectedTimes[index] = roundLimit(argument.expr->eval(evalContext));
      }

      const unsigned active = minTypMaxPhase();
      const auto *annotations = sdfAnnotations.getTimingCheckAnnotations(node);
      ArrayRef<PathAnnotation> timingUpdates =
          annotations ? ArrayRef(*annotations) : ArrayRef<PathAnnotation>();
      bool activeLabel = false;
      auto replay = [&](unsigned corner, TimeFields &times) {
        auto labels = collectLabelDependencies(timeExpressions, corner);
        if (corner == active)
          activeLabel = !labels.updates.empty();
        LabeledSpecparams values;
        auto timing = timingUpdates.begin();
        auto label = labels.updates.begin();
        // Clause 32.5 orders constructs even when their kinds differ. A
        // LABEL changes just the expressions that depend on it. An empty
        // TIMINGCHECK field leaves the value established by earlier updates.
        while (timing != timingUpdates.end() || label != labels.updates.end()) {
          if (label != labels.updates.end() &&
              (timing == timingUpdates.end() ||
               label->annotation->precedes(*timing))) {
            uint16_t affected =
                applyOrderedLabel(*label++, labels, corner, values);
            for (auto [slot, expression] : llvm::enumerate(timeExpressions))
              if (affected & (1u << slot))
                times[slot] = roundLimit(
                    evaluateOrderedTiming(*expression, node, corner, values,
                                          /*selfDetermined=*/true));
          } else {
            auto fields = timing++->fieldsForCorner(corner, active);
            if (!fields)
              return false; // A present field could not be rounded.
            for (auto [slot, value] : llvm::enumerate(*fields))
              if (value)
                times[slot] = value;
          }
        }
        return true;
      };
      auto completeTimes = [&](const TimeFields &times) {
        for (size_t slot = 0; slot != std::min(arguments.size(), times.size());
             ++slot)
          if (isTime[slot] && !times[slot])
            return false;
        return true;
      };
      bool staticTimes = knownScale && replay(active, selectedTimes) &&
                         completeTimes(selectedTimes);
      if (!staticTimes && (annotations || activeLabel)) {
        emitError(sourceLocation(node.location))
            << "SDF annotation of a timing check requires constant effective "
               "limits";
        sawInvalidNode = true;
      }
      SmallVector<int64_t> timeFs(arguments.size(), 0);
      for (size_t slot = 0;
           slot != std::min(timeFs.size(), selectedTimes.size()); ++slot)
        timeFs[slot] = selectedTimes[slot].value_or(0);

      if (collectVPIReflection) {
        // Role-based conditions can change the executable event ABI below.
        // VPI represents each authored &&& expression on its original term.
        attrs.set("vpi_timing_check_conditions",
                  builder.getDenseI64ArrayAttr(conditionChildren));
        attrs.set("vpi_timing_check_selected_phase",
                  builder.getI32IntegerAttr(active));
        if (staticTimes) {
          const LabeledSpecparams original;
          SmallVector<int64_t, 7> corners{static_cast<int64_t>(active)};
          bool exact = true;
          for (unsigned corner = 0; corner != 3 && exact; ++corner) {
            TimeFields values = selectedTimes;
            if (corner != active) {
              for (auto [slot, expression] : llvm::enumerate(timeExpressions))
                if (expression)
                  values[slot] = roundLimit(
                      evaluateOrderedTiming(*expression, node, corner, original,
                                            /*selfDetermined=*/true));
              exact = replay(corner, values) && completeTimes(values);
              // A width threshold is an authored argument rather than a VPI
              // limit. A negative threshold still invalidates this corner.
              if (node.timingCheckKind == CheckKind::Width && values[2] &&
                  *values[2] < 0)
                exact = false;
            }
            if (!exact)
              break;
            for (auto [slot, expression] : llvm::enumerate(timeExpressions))
              if (expression &&
                  (node.timingCheckKind != CheckKind::Width || slot != 2))
                corners.push_back(*values[slot]);
          }
          if (exact)
            attrs.set("vpi_timing_check_limit_corners_fs",
                      builder.getDenseI64ArrayAttr(corners));
        }
      }
      // IEEE 1800-2023 31.9.2: slots 5 and 6 of $setuphold and $recrem are the
      // timestamp and timecheck conditions, for the event that transitions first
      // and second. `&&&` on the events has no defined combination with them.
      bool combinedCheck =
          node.timingCheckKind == slang::ast::SystemTimingCheckKind::SetupHold ||
          node.timingCheckKind == slang::ast::SystemTimingCheckKind::RecRem;
      bool roleConditionsRepresentable =
          combinedCheck && timeFs.size() > 3 && !arguments[0].condition &&
          !arguments[1].condition && (timeFs[2] >= 0 || timeFs[3] >= 0);
      bool hasRoleConditions = false;
      if (roleConditionsRepresentable)
        for (size_t slot : {size_t{5}, size_t{6}})
          hasRoleConditions |= slot < arguments.size() && arguments[slot].expr;
      if (hasRoleConditions && timeFs[2] >= 0 && timeFs[3] >= 0) {
        // Either event can come first, so lowering keeps both roles.
        attrs.set("timing_check_role_conditions", builder.getUnitAttr());
        for (size_t slot : {size_t{5}, size_t{6}}) {
          if (slot >= arguments.size() || !arguments[slot].expr)
            continue;
          conditionChildren[slot] = expressionChildren[slot];
          conditionPredicates[slot] = classifyCondition(arguments[slot].expr);
        }
      } else if (hasRoleConditions) {
        // One negative limit fixes the order. The event whose limit is negative
        // in Table 31-3 or 31-6 is only a timestamp event: the reference event
        // for a negative setup or removal limit, the data event otherwise.
        bool setupHold = node.timingCheckKind ==
                         slang::ast::SystemTimingCheckKind::SetupHold;
        bool dataSecond = setupHold ? timeFs[2] < 0 : timeFs[3] < 0;
        for (size_t slot : {size_t{5}, size_t{6}}) {
          if (slot >= arguments.size() || !arguments[slot].expr)
            continue;
          size_t event = ((slot == 6) == dataSecond) ? 1 : 0;
          hasCondition[event] = 1;
          conditionChildren[event] = expressionChildren[slot];
          conditionPredicates[event] = classifyCondition(arguments[slot].expr);
        }
      }
      // IEEE 1800-2017 31.2 gives every check an ordered formal argument
      // ABI, including explicit optional holes, event-local conditions, and
      // transition descriptors. Preserve dense aligned metadata so later
      // lowering never reparses source text or builds a runtime check table.
      attrs.set("timing_check_arg_has_expression",
                builder.getDenseI64ArrayAttr(hasExpression));
      attrs.set("timing_check_arg_has_condition",
                builder.getDenseI64ArrayAttr(hasCondition));
      attrs.set("timing_check_arg_expression_children",
                builder.getDenseI64ArrayAttr(expressionChildren));
      attrs.set("timing_check_arg_condition_children",
                builder.getDenseI64ArrayAttr(conditionChildren));
      attrs.set("timing_check_arg_edges", builder.getArrayAttr(edges));
      attrs.set("timing_check_arg_edge_descriptors",
                builder.getArrayAttr(descriptors));
      attrs.set("timing_check_arg_effective_edges",
                builder.getDenseI32ArrayAttr(effectiveEdges));
      // IEEE 1800-2017 31.7 samples the conditioned expression at the timing
      // event. Freeze only its small deterministic/nondeterministic predicate;
      // the existing direct handle remains the publication-time operand.
      if (llvm::any_of(conditionPredicates,
                       [](int32_t predicate) { return predicate > 0; }))
        attrs.set("timing_check_arg_condition_predicates",
                  builder.getDenseI32ArrayAttr(conditionPredicates));
      attrs.set("timing_check_arg_is_time",
                builder.getDenseI64ArrayAttr(isTime));
      if (staticTimes)
        attrs.set("timing_check_arg_time_fs",
                  builder.getDenseI64ArrayAttr(timeFs));
      attrs.set("time_unit_fs", builder.getI64IntegerAttr(unitFs));
      attrs.set("time_precision_fs", builder.getI64IntegerAttr(precisionFs));

      using Kind = slang::ast::SystemTimingCheckKind;
      bool singleLimit = node.timingCheckKind == Kind::Setup ||
                         node.timingCheckKind == Kind::Hold ||
                         node.timingCheckKind == Kind::Recovery ||
                         node.timingCheckKind == Kind::Removal;
      bool combined = node.timingCheckKind == Kind::SetupHold ||
                      node.timingCheckKind == Kind::RecRem;
      bool skew = node.timingCheckKind == Kind::Skew;
      bool timeSkew = node.timingCheckKind == Kind::TimeSkew;
      bool fullSkew = node.timingCheckKind == Kind::FullSkew;
      bool period = node.timingCheckKind == Kind::Period;
      bool width = node.timingCheckKind == Kind::Width;
      bool noChange = node.timingCheckKind == Kind::NoChange;
      size_t requiredArguments = combined || fullSkew || noChange ? 4
                                 : period || width                ? 2
                                                                  : 3;
      bool unsupportedCombinedOption = false;
      if (combined) {
        // IEEE 1800-2017 31.3.3/.6 assign slots 5--8 to negative-check
        // conditions and delayed signals. Keep the positive, unconditioned
        // actor pay-for-play: retain those forms semantically for the later
        // Clause 31.9 tranche instead of silently ignoring them here.
        for (size_t index = 5; index < arguments.size(); ++index) {
          // IEEE 1800-2023 31.3.3/.6, 31.9.1: slots 7 and 8 name the delayed
          // reference and data signals. Their executable form is decided in
          // simulation preparation, once the delayed-signal delays are known.
          if (index >= 7 && index <= 8 && arguments[index].expr &&
              !arguments[index].condition) {
            attrs.set("talos.delayed_signal_args", builder.getUnitAttr());
            continue;
          }
          // IEEE 1800-2023 31.9.2: the timestamp and timecheck conditions were
          // assigned to their events or roles above.
          if (index >= 5 && index <= 6 && arguments[index].expr &&
              !arguments[index].condition && roleConditionsRepresentable)
            continue;
          unsupportedCombinedOption |= arguments[index].expr != nullptr ||
                                       arguments[index].condition != nullptr;
        }
      }
      bool hasRequiredArguments = arguments.size() >= requiredArguments;
      bool representableConditions = hasRequiredArguments;
      bool representableEvents = hasRequiredArguments &&
                                 effectiveEdges[0] >= 0 &&
                                 (period || width || effectiveEdges[1] >= 0);
      bool customControlledEdge = hasRequiredArguments &&
                                  (effectiveEdges[0] & ~0x3f) == 0x100 &&
                                  (effectiveEdges[0] & 0x3f) != 0;
      // IEEE 1800-2023 31.4.4: the $width data event is the reference signal
      // with the opposite edge, which a descriptor set defines only when none
      // of its transitions is also the opposite of another.
      bool oppositeEdgeDefined = false;
      if (width && customControlledEdge) {
        uint32_t mask = effectiveEdges[0] & 0x3f;
        uint32_t opposite = (mask & 0x3) << 2 | (mask & 0xc) >> 2 |
                            (mask & 0x10) << 1 | (mask & 0x20) >> 1;
        oppositeEdgeDefined = (mask & opposite) == 0;
      }
      bool controlledEdge =
          hasRequiredArguments &&
          (effectiveEdges[0] ==
               static_cast<int32_t>(slangir::EdgeKind::PosEdge) ||
           effectiveEdges[0] ==
               static_cast<int32_t>(slangir::EdgeKind::NegEdge) ||
           oppositeEdgeDefined ||
           (period && (effectiveEdges[0] ==
                           static_cast<int32_t>(slangir::EdgeKind::BothEdges) ||
                       customControlledEdge)));
      bool nonnegativeTimes =
          llvm::all_of(llvm::zip_equal(timeFs, isTime), [](auto valueAndTime) {
            auto [value, time] = valueAndTime;
            return !time || value >= 0;
          });
      bool negativeCombined =
          combined && timeFs.size() > 3 && (timeFs[2] < 0 || timeFs[3] < 0);
      __int128 combinedWindow =
          negativeCombined ? static_cast<__int128>(timeFs[2]) + timeFs[3] : 0;
      bool validNegativeWindow =
          negativeCombined &&
          combinedWindow > static_cast<__int128>(precisionFs);
      if (negativeCombined)
        attrs.set("talos.negative_timing_check", builder.getUnitAttr());
      if (negativeCombined && !validNegativeWindow)
        attrs.set("talos.invalid_negative_timing_window",
                  builder.getUnitAttr());
      auto freezeFlag = [&](size_t index) -> std::optional<bool> {
        if (index >= arguments.size() || !arguments[index].expr)
          return false;
        slang::ConstantValue value = arguments[index].expr->eval(evalContext);
        if (!value)
          return std::nullopt;
        if (value.isInteger()) {
          if (value.integer().hasUnknown())
            return std::nullopt;
        } else if (!value.isReal() && !value.isShortReal()) {
          return std::nullopt;
        }
        return value.isTrue();
      };
      std::optional<bool> eventBased;
      std::optional<bool> remainActive;
      if (timeSkew || fullSkew) {
        eventBased = freezeFlag(fullSkew ? 5 : 4);
        remainActive = freezeFlag(fullSkew ? 6 : 5);
      }
      // IEEE 1800-2017 31.4.1, 31.4.4, and 31.4.5 make these
      // clock/control checks static event-distance comparisons. Canonical
      // $skew events reuse every existing standard-edge subscription;
      // $period requires a controlled edge, while $width additionally needs
      // a unique posedge/negedge inverse for its implicit timecheck event.
      bool noChangeReference =
          !noChange || (arguments[0].edgeDescriptors.empty() && controlledEdge);
      // IEEE 1800-2017 31.4.6 uniquely permits signed start/end offsets and
      // requires the reference to name only posedge or negedge, without an
      // edge-control descriptor. Its data event retains the ordinary direct
      // canonical edge/change forms and Clause 31.7 condition sampling.
      if ((singleLimit || combined || skew || timeSkew || fullSkew || period ||
           width || noChange) &&
          staticTimes &&
          (noChange || nonnegativeTimes || validNegativeWindow) &&
          hasRequiredArguments && arguments[0].expr &&
          ((period || width) || arguments[1].expr) && representableConditions &&
          representableEvents && noChangeReference &&
          (!(period || width) || controlledEdge) &&
          (!width || effectiveEdges[0] !=
                         static_cast<int32_t>(slangir::EdgeKind::BothEdges)) &&
          (!(timeSkew || fullSkew) || (eventBased && remainActive)) &&
          !unsupportedCombinedOption) {
        attrs.set(sim::metadata::BasicTimingCheck::getNameStr(),
                  builder.getUnitAttr());
        if (timeSkew || fullSkew) {
          // IEEE 1800-2017 31.4.2/.3 default to timer mode when the optional
          // event_based_flag is absent or zero. Freeze both mode flags here:
          // lowering must never select timer/event behavior at run time.
          attrs.set("timing_check_event_based",
                    builder.getBoolAttr(*eventBased));
          attrs.set("timing_check_remain_active",
                    builder.getBoolAttr(*remainActive));
        }
      }
    }

    if constexpr (std::same_as<T, slang::ast::PulseStyleSymbol>) {
      attrs.set(
          "pulse_style_kind",
          builder.getI32IntegerAttr(static_cast<int32_t>(node.pulseStyleKind)));
      SmallVector<Attribute> terminals;
      slang::ast::EvalContext evalContext(node);
      for (const slang::ast::Expression *expression : node.getTerminals()) {
        if (!expression || !expression->type)
          continue;
        const slang::ast::Symbol *symbol = expression->getSymbolReference();
        const auto *value =
            symbol ? symbol->template as_if<slang::ast::ValueSymbol>()
                   : nullptr;
        if (!value || !value->getType().hasFixedRange())
          continue;
        uint64_t rootWidth = value->getType().getBitWidth();
        uint64_t width = expression->type->getBitWidth();
        uint64_t low = 0;
        if (rootWidth == 0 || width == 0 || width > rootWidth)
          continue;
        if (expression->kind == slang::ast::ExpressionKind::ElementSelect ||
            expression->kind == slang::ast::ExpressionKind::RangeSelect) {
          std::optional<slang::ConstantRange> selected =
              expression->evalSelector(evalContext, /*enforceBounds=*/false);
          if (!selected || selected->left < 0 || selected->right < 0 ||
              selected->fullWidth() != width)
            continue;
          low = static_cast<uint64_t>(selected->lower());
          if (low > rootWidth || width > rootWidth - low)
            continue;
        } else if (width != rootWidth) {
          continue;
        }
        terminals.push_back(builder.getDictionaryAttr({
            builder.getNamedAttr("path",
                                 builder.getStringAttr(getSymbolPath(*symbol))),
            builder.getNamedAttr("root_width",
                                 builder.getI64IntegerAttr(rootWidth)),
            builder.getNamedAttr("low", builder.getI64IntegerAttr(low)),
            builder.getNamedAttr("width", builder.getI64IntegerAttr(width)),
        }));
      }
      attrs.set("pulse_style_terminal_count",
                builder.getI64IntegerAttr(node.getTerminals().size()));
      if (terminals.size() == node.getTerminals().size())
        attrs.set("pulse_style_terminals", builder.getArrayAttr(terminals));
    }

    if constexpr (std::same_as<T, slang::ast::SpecparamSymbol>)
      addAuthoredPathPulse(attrs, node);

    if constexpr (std::same_as<T, slang::ast::RootSymbol>) {
      if (std::optional<uint64_t> precision =
              getDeclaredTimePrecision(compilation))
        attrs.set(declaredTimePrecisionAttrName,
                  builder.getI64IntegerAttr(*precision));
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
      slang::TimeScale scale = node.getTimeScale().value_or(slang::TimeScale{});
      attrs.set("time_unit_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
      attrs.set("time_precision_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
      if (node.parentInstance && node.parentInstance->isInterface())
        attrs.set("virtual_interface_identity",
                  typeConverter.getVirtualInterfaceIdentity(
                      node, *node.parentInstance));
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
        if (const slang::syntax::SyntaxNode *declaration =
                definition.getSyntax()) {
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
        if (const slang::ast::Scope *parent =
                node.parentInstance->getParentScope())
          for (const slang::ast::Symbol &member : parent->members())
            isScopeMember |= &member == node.parentInstance;
        if (!isScopeMember)
          attrs.set("is_virtual_interface_type_instance",
                    builder.getBoolAttr(true));
      }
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
        metadata.push_back(builder.getNamedAttr(
            "name", builder.getStringAttr(primitive.name)));
        metadata.push_back(builder.getNamedAttr(
            "port_names", builder.getArrayAttr(portNames)));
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
            "is_edge_sensitive",
            builder.getBoolAttr(primitive.isEdgeSensitive)));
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
      attrs.set("primitive_name",
                builder.getStringAttr(node.primitiveType.name));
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
      if ((delay || reflectDelay) &&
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
                  slangir::VariableLifetimeAttr::get(
                      builder.getContext(), convertEnum(node.lifetime)));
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

    // Elaboration already folds the expressions that SystemVerilog requires to
    // be constant - a part-select bound, a replication count - and caches the
    // result on the node. Carrying that value across means those reach lowering
    // as the constants they are, instead of re-implementing constant evaluation
    // against the imported tree. Nodes that carry their own literal value are
    // left alone; the folded attribute is only for what is computed.
    // IEEE 1800-2017 6.23: a type reference may be compared with another type
    // reference, and 6.22.1 settles that comparison by whether the referenced
    // types match. Number each distinct matching type so those comparisons can
    // be resolved later by comparing numbers.
    // A `type(type(...))` reference targets the type-reference type itself,
    // which names no data type to match against, so it stays unnumbered and
    // its comparisons are refused rather than silently resolved.
    if constexpr (std::same_as<T, slang::ast::TypeReferenceExpression>)
      if (node.targetType.kind != slang::ast::SymbolKind::TypeRefType)
        attrs.set(
            typeReferenceIdentityAttrName,
            builder.getI64IntegerAttr(matchingTypeIdentity(node.targetType)));

    // IEEE 1800-2023 32.4.3 reevaluates every expression containing an SDF
    // annotated specparam; the frontend folds of such expressions are stale.
    if constexpr (std::same_as<T, slang::ast::NamedValueExpression>)
      if (node.symbol.kind == slang::ast::SymbolKind::Specparam &&
          annotatedSpecparamValue(
              node.symbol.template as<slang::ast::SpecparamSymbol>()))
        attrs.set("sdf_annotated_specparam", builder.getUnitAttr());

    constexpr bool carriesOwnLiteralValue =
        std::same_as<T, slang::ast::IntegerLiteral> ||
        std::same_as<T, slang::ast::UnbasedUnsizedIntegerLiteral>;
    if constexpr (std::derived_from<T, slang::ast::Expression> &&
                  !carriesOwnLiteralValue) {
      if (const slang::ConstantValue *folded = node.getConstant();
          folded && folded->isInteger())
        // Slang evaluated this using the source four-state semantics. Keep
        // it for elaboration-only bounds/counts, but let executable expressions
        // be folded again after their operands enter the two-state domain.
        attrs.set(twoState ? "elaborated_constant" : foldedConstantAttrName,
                  getFoldedIntegerString(folded->integer()));
    }

    if constexpr (std::same_as<T, slang::ast::ParameterSymbol> ||
                  std::same_as<T, slang::ast::TypeParameterSymbol>) {
      if (node.isLocalParam())
        SET_OP_ATTR(IsLocalParam, builder.getUnitAttr());
    }

    if constexpr (std::same_as<T, slang::ast::ParameterSymbol>) {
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
          hasExplicitRange =
              !typeSyntax->as<slang::syntax::StructUnionTypeSyntax>()
                   .dimensions.empty();
        else if (typeSyntax->kind == slang::syntax::SyntaxKind::EnumType)
          hasExplicitRange = !typeSyntax->as<slang::syntax::EnumTypeSyntax>()
                                  .dimensions.empty();
        else if (typeSyntax->kind == slang::syntax::SyntaxKind::ImplicitType)
          hasExplicitRange =
              !typeSyntax->as<slang::syntax::ImplicitTypeSyntax>()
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
                                : formatDataConstant(node.getValue(),
                                                     twoState)));
      if constexpr (std::same_as<T, slang::ast::UnbasedUnsizedIntegerLiteral>) {
        if (collectVPIReflection) {
          char spelling[] = {'\'', node.getLiteralValue().toChar()};
          attrs.set(
              "unbased_literal_spelling",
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

    if constexpr (std::same_as<T,
                               slang::ast::StreamingConcatenationExpression>) {
      SET_OP_ATTR(SliceSize, builder.getI64IntegerAttr(node.getSliceSize()));
      SET_OP_ATTR(BitstreamWidth,
                  builder.getI64IntegerAttr(node.getBitstreamWidth()));
      SET_OP_ATTR(StreamCount,
                  builder.getI64IntegerAttr(node.streams().size()));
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
                node.symbol
                    .template as_if<slang::ast::LocalAssertionVarSymbol>();
            local && local->formalPort &&
            local->formalPort->getParentScope() == lexicalAssertionScope)
          symbol = local->formalPort;
      setReferencedSymbol<Op>(attrs, *symbol);
      if (node.symbol.kind == slang::ast::SymbolKind::ClockVar)
        addStaticClockingVariable(
            attrs, node.symbol.template as<slang::ast::ClockVarSymbol>());
    } else if constexpr (std::same_as<T,
                                      slang::ast::ArbitrarySymbolExpression>) {
      setReferencedSymbol<Op>(attrs, *node.symbol);
      if (node.symbol->kind == slang::ast::SymbolKind::ClockingBlock)
        addStaticClockingEvent(
            attrs, node.symbol->template as<slang::ast::ClockingBlockSymbol>());
    } else if constexpr (std::same_as<T, slang::ast::MemberAccessExpression>) {
      setReferencedSymbol<Op>(attrs, node.member);
      attrs.set("member_name", builder.getStringAttr(node.member.name));
      if (node.member.kind == slang::ast::SymbolKind::ModportPort) {
        const auto &port =
            node.member.template as<slang::ast::ModportPortSymbol>();
        attrs.set("virtual_interface_access_direction",
                  slangir::ArgumentDirectionAttr::get(
                      builder.getContext(), convertEnum(port.direction)));
        if (const slang::ast::Scope *scope = port.getParentScope())
          attrs.set("virtual_interface_modport",
                    builder.getStringAttr(scope->asSymbol().name));
      } else if (node.member.kind == slang::ast::SymbolKind::ClockVar) {
        const auto &clockVar =
            node.member.template as<slang::ast::ClockVarSymbol>();
        if (const slang::ast::Expression *source = clockVar.getInitializer()) {
          const slang::ast::Symbol *sourceSymbol = nullptr;
          if (auto *named = source->as_if<slang::ast::NamedValueExpression>())
            sourceSymbol = &named->symbol;
          else if (auto *hierarchical =
                       source->as_if<slang::ast::HierarchicalValueExpression>())
            sourceSymbol = &hierarchical->symbol;
          if (sourceSymbol)
            attrs.set("virtual_interface_clocking_signal_member",
                      builder.getStringAttr(sourceSymbol->name));
          else if (clockVar.direction != slang::ast::ArgumentDirection::Out)
            attrs.set("virtual_interface_clocking_source_expression",
                      builder.getUnitAttr());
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
          attrs.set("virtual_interface_clocking_block",
                    builder.getStringAttr(scope->asSymbol().name));
          const auto &clocking =
              scope->asSymbol().as<slang::ast::ClockingBlockSymbol>();
          addVirtualClockingEventDescriptor(attrs, clocking);

          slang::TimeScale scale =
              scope->getTimeScale().value_or(slang::TimeScale{});
          attrs.set("virtual_interface_clock_time_unit_fs",
                    builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
          attrs.set(
              "virtual_interface_clock_time_precision_fs",
              builder.getI64IntegerAttr(getFemtoseconds(scale.precision)));
        }
        auto addSkew = [&](StringRef prefix,
                           const slang::ast::ClockingSkew &skew,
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
          if (const auto *delay =
                  skew.delay->as_if<slang::ast::DelayControl>()) {
            slang::ast::EvalContext evalContext(clockVar);
            slang::ConstantValue value = delay->expr.eval(evalContext);
            if (value) {
              attrs.set((prefix + "_delay").str(),
                        builder.getStringAttr(formatConstant(value)));
              attrs.set(
                  (prefix + "_delay_is_real").str(),
                  builder.getBoolAttr(value.isReal() || value.isShortReal()));
            }
          }
        };
        const auto &clocking =
            clockVar.getParentScope()
                ->asSymbol()
                .template as<slang::ast::ClockingBlockSymbol>();
        slang::ast::ClockingSkew inputSkew =
            clockVar.inputSkew.hasValue() ? clockVar.inputSkew
                                          : clocking.getDefaultInputSkew();
        slang::ast::ClockingSkew outputSkew =
            clockVar.outputSkew.hasValue() ? clockVar.outputSkew
                                           : clocking.getDefaultOutputSkew();
        addSkew("virtual_interface_clock_input_skew", inputSkew,
                /*defaultOneStep=*/true);
        addSkew("virtual_interface_clock_output_skew", outputSkew,
                /*defaultOneStep=*/false);
      } else if (node.member.kind == slang::ast::SymbolKind::ClockingBlock) {
        const auto &clocking =
            node.member.template as<slang::ast::ClockingBlockSymbol>();
        attrs.set("virtual_interface_clocking_block_event",
                  builder.getUnitAttr());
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
      SET_OP_ATTR(SubroutineKind, slangir::SubroutineKindAttr::get(
                                      builder.getContext(),
                                      convertEnum(node.getSubroutineKind())));
      SET_OP_ATTR(ArgumentCount,
                  builder.getI64IntegerAttr(node.arguments().size()));
      SET_OP_ATTR(HasThisClass,
                  builder.getBoolAttr(node.thisClass() != nullptr));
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
      if (const auto *runtimeSDF = sdfAnnotations.getRuntimeCall(node))
        SET_OP_ATTR(
            SdfRuntime,
            builder.getDictionaryAttr({
                builder.getNamedAttr(
                    "scope",
                    builder.getStringAttr(getSymbolPath(*runtimeSDF->scope))),
                builder.getNamedAttr(
                    "corner", builder.getI64IntegerAttr(runtimeSDF->corner)),
                builder.getNamedAttr(
                    "source_corner",
                    builder.getI64IntegerAttr(runtimeSDF->sourceCorner)),
                builder.getNamedAttr(
                    "factor", builder.getStringAttr(runtimeSDF->factor)),
                builder.getNamedAttr(
                    "log", builder.getStringAttr(
                               runtimeSDF->logPath.value_or(std::string()))),
            }));
      if (sdfAnnotations.isAppliedCall(node))
        attrs.set("talos.sdf_compile_time_applied", builder.getUnitAttr());
      if (const auto *log = sdfAnnotations.getLog(node))
        SET_OP_ATTR(
            SdfLog,
            builder.getDictionaryAttr(
                {builder.getNamedAttr("path", builder.getStringAttr(log->path)),
                 builder.getNamedAttr("entries",
                                      builder.getStringAttr(log->entries))}));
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
          isSuperClass =
              spelling.size() >= 6 && spelling.substr(0, 6) == "super.";
        }
      }
      SET_OP_ATTR(IsSuperClass, builder.getBoolAttr(isSuperClass));
      SET_OP_ATTR(HasOutputArguments,
                  builder.getBoolAttr(node.hasOutputArgs()));
      SET_OP_ATTR(HasIteratorExpression, builder.getBoolAttr(false));
      SET_OP_ATTR(HasInlineConstraints, builder.getBoolAttr(false));
      SET_OP_ATTR(ConstraintRestrictions, builder.getArrayAttr({}));
      bool isArrayQuery =
          node.isSystemCall() &&
          llvm::StringSwitch<bool>(node.getSubroutineName())
              .Cases({"$dimensions", "$unpacked_dimensions", "$left", "$right",
                      "$low", "$high", "$increment", "$size"},
                     true)
              .Default(false);
      if (isArrayQuery && !node.arguments().empty() && node.arguments().front())
        if (ArrayAttr dimensions =
                getArrayQueryDimensions(*node.arguments().front()->type))
          attrs.set(arrayQueryDimensionsAttrName, dimensions);
      if (const slang::ast::ClockingBlockSymbol *clocking =
              getGlobalClocking(node))
        addStaticClockingEvent(attrs, *clocking);
      SmallVector<int64_t> defaultedArguments;
      defaultedArguments.reserve(node.arguments().size());
      const slang::ast::SubroutineSymbol *calledSubroutine = nullptr;
      if (const auto *subroutine =
              std::get_if<const slang::ast::SubroutineSymbol *>(
                  &node.subroutine))
        calledSubroutine = *subroutine;
      if (node.thisClass()) {
        const slang::ast::Type &receiverType = *node.thisClass()->type;
        if (receiverType.isVirtualInterface()) {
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
                attrs.set("virtual_interface_call_import",
                          builder.getUnitAttr());
              if (prototype.flags.has(slang::ast::MethodFlags::ModportExport))
                attrs.set("virtual_interface_call_export",
                          builder.getUnitAttr());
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
      SET_OP_ATTR(DefaultedArguments,
                  builder.getDenseI64ArrayAttr(defaultedArguments));
      if (node.isSystemCall() && node.getSubroutineName() == "$typename" &&
          node.arguments().size() == 1) {
        slang::ast::TypePrinter printer;
        printer.append(*node.arguments().front()->type);
        SET_OP_ATTR(TypenameSpelling,
                    builder.getStringAttr(printer.toString()));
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
          bool interfaceCast =
              (source.isInterface || destination.isInterface) &&
              !source.isFinal && !destination.isFinal;
          kind = sourceType.isAssignmentCompatible(destinationType) ||
                         interfaceCast
                     ? slangir::DynamicCastKind::ClassRuntime
                     : slangir::DynamicCastKind::AlwaysFail;
        }
        SET_OP_ATTR(DynamicCastKind, slangir::DynamicCastKindAttr::get(
                                         builder.getContext(), kind));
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
            &node.arguments()[node.getSubroutineName().starts_with("$s") ? 0
                                                                          : 1]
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
              std::get_if<const slang::ast::SubroutineSymbol *>(
                  &node.subroutine);
          subroutine && *subroutine)
        setReferencedSymbol<Op>(attrs, **subroutine);
      if (const auto *system =
              std::get_if<slang::ast::CallExpression::SystemCallInfo>(
                  &node.subroutine)) {
        const slang::ast::Symbol &scope = system->scope->asSymbol();
        setSymbolReference(
            attrs, scope, Op::getSystemScopeSymbolAttrName(operationName),
            Op::getSystemScopePathAttrName(operationName),
            Op::getSystemScopeDisplayPathAttrName(operationName));
        StringRef systemName = node.getSubroutineName();
        if (systemName == "$printtimescale" || systemName == "$timeunit" ||
            systemName == "$timeprecision") {
          if (std::optional<slang::TimeScale> scale =
                  system->scope->getTimeScale()) {
            attrs.set("system_scope_time_unit_fs",
                      builder.getI64IntegerAttr(getFemtoseconds(scale->base)));
            attrs.set(
                "system_scope_time_precision_fs",
                builder.getI64IntegerAttr(getFemtoseconds(scale->precision)));
          }
          // IEEE 1800-2023 20.4.1, 20.4.2: an explicit $unit names the
          // compilation unit, which elaborates to no instance scope.
          if (!node.arguments().empty())
            if (const auto *target =
                    node.arguments()[0]
                        ->template as_if<
                            slang::ast::ArbitrarySymbolExpression>();
                target && target->symbol &&
                target->symbol->kind ==
                    slang::ast::SymbolKind::CompilationUnit) {
              slang::TimeScale scale =
                  target->symbol
                      ->template as<slang::ast::CompilationUnitSymbol>()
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
                timeScopeSymbol.kind ==
                    slang::ast::SymbolKind::CompilationUnit) {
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
            setSymbolReference(
                attrs, *iterator->iterVar,
                Op::getIteratorVariableSymbolAttrName(operationName),
                Op::getIteratorVariablePathAttrName(operationName));
        } else if (const auto *randomize = std::get_if<
                       slang::ast::CallExpression::RandomizeCallInfo>(
                       &system->extraInfo)) {
          SET_OP_ATTR(
              HasInlineConstraints,
              builder.getBoolAttr(randomize->inlineConstraints != nullptr));
          SmallVector<Attribute> restrictions;
          for (StringRef restriction : randomize->constraintRestrictions)
            restrictions.push_back(builder.getStringAttr(restriction));
          SET_OP_ATTR(ConstraintRestrictions,
                      builder.getArrayAttr(restrictions));
        }
      }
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
      attrs.set("is_uninstantiated",
                builder.getBoolAttr(node.isUninstantiated));
      if (node.isUnnamed && !node.getArrayIndex())
        attrs.set(sim::metadata::VpiImplicitGenerate::getNameStr(),
                  builder.getUnitAttr());
    } else if constexpr (std::same_as<T, slang::ast::InstanceSymbol>) {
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
          llvm::any_of(node.body.members(),
                       [](const slang::ast::Symbol &member) {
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
        attrs.set("configuration",
                  builder.getStringAttr(getQualifiedLibraryCell(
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
        setSymbolReference(
            attrs, *resolutionFunction,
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
      if (const auto *annotations =
              sdfAnnotations.getInterconnectAnnotations(node))
        addInterconnectDelay(attrs, *annotations, node);
    }

    if constexpr (std::same_as<T, slang::ast::UnaryExpression>) {
      SET_OP_ATTR(OperatorKind,
                  slangir::UnaryOperatorAttr::get(builder.getContext(),
                                                  convertEnum(node.op)));
    } else if constexpr (std::same_as<T, slang::ast::BinaryExpression>) {
      SET_OP_ATTR(OperatorKind,
                  slangir::BinaryOperatorAttr::get(builder.getContext(),
                                                   convertEnum(node.op)));
    } else if constexpr (std::same_as<T, slang::ast::ConversionExpression>) {
      attrs.set("is_implicit", builder.getBoolAttr(node.isImplicit()));
      if (node.isConstCast)
        attrs.set("is_const_cast", builder.getBoolAttr(true));
    } else if constexpr (std::same_as<T, slang::ast::AssignmentExpression>) {
      if (node.op)
        SET_OP_ATTR(OperatorKind,
                    slangir::BinaryOperatorAttr::get(builder.getContext(),
                                                     convertEnum(*node.op)));
      SET_OP_ATTR(AssignmentKind, slangir::AssignmentKindAttr::get(
                                      builder.getContext(),
                                      node.isNonBlocking()
                                          ? slangir::AssignmentKind::Nonblocking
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
      const slang::ast::Symbol *targetSymbol = node.target.getSymbolReference();
      if (targetSymbol)
        setSymbolReference(attrs, *targetSymbol,
                           Op::getTargetSymbolAttrName(operationName),
                           Op::getTargetPathAttrName(operationName));
      const auto &targetExpression =
          node.target.template as<slang::ast::ArbitrarySymbolExpression>();
      SET_OP_ATTR(
          IsHierarchical,
          builder.getBoolAttr(targetExpression.hierRef.target != nullptr));
      // Slang resolves `module_instance.interface_port.extern_task` to the
      // interface stub symbol. For a fork/join extern, however, IEEE 25.7.4
      // defines that spelling as the one provider activation owned by the
      // module instance. Preserve the resolved symbol dependency but freeze
      // the provider task's elaborated path for control-target assignment.
      const auto *targetSubroutine =
          targetSymbol &&
                  targetSymbol->kind == slang::ast::SymbolKind::Subroutine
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
    } else if constexpr (std::same_as<T, slang::ast::WaitOrderStatement>) {
      SET_OP_ATTR(EventCount, builder.getI64IntegerAttr(node.events.size()));
      SET_OP_ATTR(HasSuccessAction,
                  builder.getBoolAttr(node.ifTrue != nullptr));
      SET_OP_ATTR(HasFailureAction,
                  builder.getBoolAttr(node.ifFalse != nullptr));
    } else if constexpr (std::same_as<T, slang::ast::EventTriggerStatement>) {
      SET_OP_ATTR(IsNonblocking, builder.getBoolAttr(node.isNonBlocking));
      SET_OP_ATTR(HasTimingControl,
                  builder.getBoolAttr(node.timing != nullptr));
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
        while (const auto *block =
                   assertion->as_if<slang::ast::BlockStatement>())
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
            attrs.set(
                "vpi_statement_identifier",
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
          const auto &dpi =
              syntax->template as<slang::syntax::DPIImportSyntax>();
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
      SET_OP_ATTR(OutOfBlockIndex,
                  builder.getI64IntegerAttr(
                      static_cast<uint32_t>(node.outOfBlockIndex)));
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
      for (const auto *implementation = node.getFirstExternImpl();
           implementation; implementation = implementation->getNextImpl()) {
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
                  slangir::EdgeKindAttr::get(
                      builder.getContext(), convertEnum(node.outputSkew.edge)));
      SET_OP_ATTR(HasInputDelay,
                  builder.getBoolAttr(node.inputSkew.delay != nullptr));
      SET_OP_ATTR(HasOutputDelay,
                  builder.getBoolAttr(node.outputSkew.delay != nullptr));
    } else if constexpr (std::same_as<T, slang::ast::ModportPortSymbol>) {
      attrs.set("direction",
                slangir::ArgumentDirectionAttr::get(
                    builder.getContext(), convertEnum(node.direction)));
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
          attrs.set(attr,
                    slangir::EdgeKindAttr::get(builder.getContext(), edge));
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
      setSymbolReference(attrs, node.body.checker,
                         Op::getReferencedCheckerSymbolAttrName(operationName),
                         Op::getReferencedCheckerPathAttrName(operationName));

      const auto flags = node.body.flags;
      bool fromBind = flags.has(slang::ast::InstanceFlags::FromBind);
      bool belowBind =
          !fromBind && flags.has(slang::ast::InstanceFlags::ParentFromBind);
      bool bindTarget =
          flags.has(slang::ast::InstanceFlags::TargetedByBind) &&
          llvm::any_of(node.body.members(),
                       [](const slang::ast::Symbol &member) {
                         return containsDirectBoundInstance(member);
                       });
      if (fromBind)
        attrs.set("is_from_bind", builder.getBoolAttr(true));
      if (belowBind)
        attrs.set("is_below_bind", builder.getBoolAttr(true));
      if (bindTarget)
        attrs.set("is_bind_target", builder.getBoolAttr(true));
      if (fromBind || belowBind || bindTarget)
        attrs.set("selected_cell",
                  builder.getStringAttr(getQualifiedLibraryCell(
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
        hasOutputInitial.push_back(connection.getOutputInitialExpr() !=
                                   nullptr);
        attributeCounts.push_back(connection.attributes.size());
      }
      SET_OP_ATTR(ConnectionCount,
                  builder.getI64IntegerAttr(connections.size()));
      SET_OP_ATTR(ConnectionFormalSymbols, builder.getArrayAttr(formalSymbols));
      SET_OP_ATTR(ConnectionFormalPaths, builder.getArrayAttr(formalPaths));
      SET_OP_ATTR(ConnectionActualKinds,
                  builder.getDenseI64ArrayAttr(actualKinds));
      SET_OP_ATTR(ConnectionHasActual, builder.getDenseI64ArrayAttr(hasActual));
      SET_OP_ATTR(ConnectionHasOutputInitial,
                  builder.getDenseI64ArrayAttr(hasOutputInitial));
      SET_OP_ATTR(ConnectionAttributeCounts,
                  builder.getDenseI64ArrayAttr(attributeCounts));
      SET_OP_ATTR(IsProcedural, builder.getBoolAttr(node.body.isProcedural));
      currentPendingReferenceArrays.push_back(
          {std::move(formals),
           Op::getConnectionFormalSymbolsAttrName(operationName)});
    } else if constexpr (std::same_as<T,
                                      slang::ast::CheckerInstanceBodySymbol>) {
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
        parameterPaths.push_back(
            builder.getStringAttr(getSymbolPath(*parameter)));
      }
      SET_OP_ATTR(GenericParameterSymbols,
                  builder.getArrayAttr(parameterSymbols));
      SET_OP_ATTR(GenericParameterPaths, builder.getArrayAttr(parameterPaths));

      if (node.thisVar)
        setSymbolReference(attrs, *node.thisVar,
                           Op::getThisVariableSymbolAttrName(operationName),
                           Op::getThisVariablePathAttrName(operationName));
      if (const auto *constructor = node.getConstructor())
        setSymbolReference(attrs, *constructor,
                           Op::getConstructorSymbolAttrName(operationName),
                           Op::getConstructorPathAttrName(operationName));
      SET_OP_ATTR(
          HasBaseConstructorCall,
          builder.getBoolAttr(node.getBaseConstructorCall() != nullptr));
      SET_OP_ATTR(BitstreamWidth,
                  builder.getI64IntegerAttr(node.getBitstreamWidth()));
      SET_OP_ATTR(HasCycles, builder.getBoolAttr(node.hasCycles()));
    } else if constexpr (std::same_as<T, slang::ast::NetType>) {
      SET_OP_ATTR(NetKind,
                  slangir::NetKindAttr::get(builder.getContext(),
                                            convertEnum(node.netKind)));
      SET_OP_ATTR(DataType,
                  TypeAttr::get(typeConverter.convert(node.getDataType())));
      SET_OP_ATTR(IsBuiltin, builder.getBoolAttr(node.isBuiltIn()));
      if (const auto *aliased = getDirectAliasedNetType(node))
        setSymbolReference(attrs, *aliased,
                           Op::getAliasedNettypeSymbolAttrName(operationName),
                           Op::getAliasedNettypePathAttrName(operationName));
      if (const auto *resolutionFunction = getEffectiveResolutionFunction(node))
        setSymbolReference(
            attrs, *resolutionFunction,
            Op::getResolutionFunctionSymbolAttrName(operationName),
            Op::getResolutionFunctionPathAttrName(operationName));
    } else if constexpr (std::same_as<T, slang::ast::CovergroupType>) {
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
          {std::move(sampleFormals),
           Op::getSampleFormalsAttrName(operationName)});

      slangir::CoverageEventKind eventKind = slangir::CoverageEventKind::None;
      if (const auto *syntax =
              node.getSyntax()
                  ? node.getSyntax()
                        ->template as_if<
                            slang::syntax::CovergroupDeclarationSyntax>()
                  : nullptr) {
        if (syntax->extends)
          eventKind = slangir::CoverageEventKind::Inherited;
        else if (syntax->event &&
                 syntax->event->kind ==
                     slang::syntax::SyntaxKind::WithFunctionSample)
          eventKind = slangir::CoverageEventKind::CustomSample;
        else if (syntax->event &&
                 syntax->event->kind ==
                     slang::syntax::SyntaxKind::BlockCoverageEvent)
          eventKind = slangir::CoverageEventKind::Block;
        else if (syntax->event)
          eventKind = slangir::CoverageEventKind::Clocking;
      }
      SET_OP_ATTR(CoverageEventKind, slangir::CoverageEventKindAttr::get(
                                         builder.getContext(), eventKind));
      SET_OP_ATTR(HasCoverageEvent,
                  builder.getBoolAttr(node.getCoverageEvent() != nullptr));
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
      SET_OP_ATTR(BinsKind,
                  slangir::CoverageBinKindAttr::get(
                      builder.getContext(), convertEnum(node.binsKind)));
      SET_OP_ATTR(IsArray, builder.getBoolAttr(node.isArray));
      SET_OP_ATTR(IsWildcard, builder.getBoolAttr(node.isWildcard));
      SET_OP_ATTR(IsDefault, builder.getBoolAttr(node.isDefault));
      SET_OP_ATTR(IsDefaultSequence,
                  builder.getBoolAttr(node.isDefaultSequence));
      SET_OP_ATTR(HasIff, builder.getBoolAttr(node.getIffExpr() != nullptr));
      SET_OP_ATTR(HasNumberOfBins,
                  builder.getBoolAttr(node.getNumberOfBinsExpr() != nullptr));
      SET_OP_ATTR(HasSetCoverage,
                  builder.getBoolAttr(node.getSetCoverageExpr() != nullptr));
      SET_OP_ATTR(HasWith, builder.getBoolAttr(node.getWithExpr() != nullptr));
      SET_OP_ATTR(ValueCount,
                  builder.getI64IntegerAttr(node.getValues().size()));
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
      for ([[maybe_unused]] const slang::ast::Expression *value :
           node.getValues())
        addRole(slangir::CoverageBinChildRole::Value);

      SmallVector<int64_t> transitionSetRangeCounts;
      SmallVector<int64_t> transitionRangeItemCounts;
      SmallVector<int64_t> transitionRangeRepeatKinds;
      SmallVector<int64_t> transitionRangeHasRepeatFrom;
      SmallVector<int64_t> transitionRangeHasRepeatTo;
      // IEEE 1800-2023 19.5.2: a transition of length 0, one value range that
      // is not repeated or can be repeated exactly once, is illegal. A count
      // that depends on a covergroup argument is checked when the bin is
      // built.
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
            (range.repeatKind == RepeatKind::Consecutive && range.repeatFrom &&
             evaluatesToOne(range.repeatFrom))) {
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
          for ([[maybe_unused]] const slang::ast::Expression *item :
               range.items)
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
    } else if constexpr (std::same_as<T, slang::ast::NewCovergroupExpression>) {
      SET_OP_ATTR(ArgumentCount,
                  builder.getI64IntegerAttr(node.arguments.size()));
      SmallVector<int64_t> defaultedArguments;
      defaultedArguments.reserve(node.arguments.size());
      const auto &covergroupType =
          node.type->getCanonicalType()
              .template as<slang::ast::CovergroupType>();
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
      SET_OP_ATTR(CheckKind,
                  slangir::UniquePriorityCheckAttr::get(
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
      SET_OP_ATTR(HasLocalVariables,
                  builder.getBoolAttr(!node.loopVars.empty()));
      SET_OP_ATTR(InitializerCount,
                  builder.getI64IntegerAttr(node.initializers.size()));
      SET_OP_ATTR(HasCondition, builder.getBoolAttr(node.stopExpr != nullptr));
      SET_OP_ATTR(StepCount, builder.getI64IntegerAttr(node.steps.size()));
    } else if constexpr (std::same_as<T, slang::ast::CaseStatement>) {
      SET_OP_ATTR(ConditionKind,
                  slangir::CaseConditionAttr::get(builder.getContext(),
                                                  convertEnum(node.condition)));
      SET_OP_ATTR(CheckKind,
                  slangir::UniquePriorityCheckAttr::get(
                      builder.getContext(), convertEnum(node.check)));
      SET_OP_ATTR(ItemCount, builder.getI64IntegerAttr(node.items.size()));
      SmallVector<int64_t> itemLabelCounts;
      itemLabelCounts.reserve(node.items.size());
      for (const auto &item : node.items)
        itemLabelCounts.push_back(item.expressions.size());
      SET_OP_ATTR(ItemLabelCounts,
                  builder.getDenseI64ArrayAttr(itemLabelCounts));
      SET_OP_ATTR(HasDefault, builder.getBoolAttr(node.defaultCase != nullptr));
    } else if constexpr (std::same_as<T, slang::ast::PatternCaseStatement>) {
      SET_OP_ATTR(ConditionKind,
                  slangir::CaseConditionAttr::get(builder.getContext(),
                                                  convertEnum(node.condition)));
      SET_OP_ATTR(CheckKind,
                  slangir::UniquePriorityCheckAttr::get(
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
      attrs.set("rule_count",
                builder.getI64IntegerAttr(node.getRules().size()));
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
      attrs.set("block_path",
                builder.getStringAttr(getSymbolPath(*node.block)));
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
      attrs.set("has_default",
                builder.getBoolAttr(node.defaultItem.has_value()));
    } else if constexpr (std::same_as<T, slang::ast::InsideExpression>) {
      SET_OP_ATTR(ItemCount,
                  builder.getI64IntegerAttr(node.rangeList().size()));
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
            item.weight &&
            item.weight->kind ==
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
    } else if constexpr (std::same_as<
                             T, slang::ast::ImmediateAssertionStatement>) {
      SET_OP_ATTR(AssertionKind,
                  slangir::AssertionKindAttr::get(
                      builder.getContext(), convertEnum(node.assertionKind)));
      SET_OP_ATTR(IsDeferred, builder.getBoolAttr(node.isDeferred));
      SET_OP_ATTR(IsFinal, builder.getBoolAttr(node.isFinal));
      SET_OP_ATTR(HasPassAction, builder.getBoolAttr(node.ifTrue != nullptr));
      SET_OP_ATTR(HasFailAction, builder.getBoolAttr(node.ifFalse != nullptr));
    } else if constexpr (std::same_as<
                             T, slang::ast::ConcurrentAssertionStatement>) {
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
        instancePaths.push_back(
            builder.getStringAttr(getSymbolPath(*instance)));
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
          {std::move(instances),
           Op::getInstanceSymbolsAttrName(operationName)});
    } else if constexpr (std::same_as<T,
                                      slang::ast::ProceduralAssignStatement>) {
      SET_OP_ATTR(IsForce, builder.getBoolAttr(node.isForce));
    } else if constexpr (std::same_as<
                             T, slang::ast::ProceduralDeassignStatement>) {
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
      SET_OP_ATTR(ArgumentCount,
                  builder.getI64IntegerAttr(node.arguments.size()));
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
      SET_OP_ATTR(HasExpandedBody,
                  builder.getBoolAttr(!node.isRecursiveProperty));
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
          {std::move(locals),
           Op::getLocalVariableSymbolsAttrName(operationName)});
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
    } else if constexpr (std::same_as<T, slang::ast::SequenceWithMatchExpr>) {
      SET_OP_ATTR(MatchItemCount,
                  builder.getI64IntegerAttr(node.matchItems.size()));
      addRepetition<Op>(attrs, node.repetition,
                        lexicalAssertionTiming
                            ? lexicalAssertionTiming->ranges.lookup(&node)
                            : ArrayAttr{});
    } else if constexpr (std::same_as<T, slang::ast::UnaryAssertionExpr>) {
      SET_OP_ATTR(OperatorKind,
                  slangir::AssertionUnaryOperatorAttr::get(
                      builder.getContext(), convertEnum(node.op)));
      SET_OP_ATTR(HasRange, builder.getBoolAttr(node.range.has_value()));
      auto lexicalBounds = lexicalAssertionTiming
                               ? lexicalAssertionTiming->ranges.lookup(&node)
                               : ArrayAttr{};
      SET_OP_ATTR(RangeIsUnbounded,
                  builder.getBoolAttr(!lexicalBounds && node.range &&
                                      !node.range->max));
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
      SET_OP_ATTR(OperatorKind,
                  slangir::AssertionBinaryOperatorAttr::get(
                      builder.getContext(), convertEnum(node.op)));
      if (std::optional<TypeAttr> range = sourceRangeAttr(node.opRange))
        SET_OP_ATTR(OperatorRange, *range);
    } else if constexpr (std::same_as<T, slang::ast::FirstMatchAssertionExpr>) {
      SET_OP_ATTR(MatchItemCount,
                  builder.getI64IntegerAttr(node.matchItems.size()));
    } else if constexpr (std::same_as<T, slang::ast::StrongWeakAssertionExpr>) {
      auto strength =
          node.strength == slang::ast::StrongWeakAssertionExpr::Strong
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
    } else if constexpr (std::same_as<T,
                                      slang::ast::ConditionalAssertionExpr>) {
      SET_OP_ATTR(HasElse, builder.getBoolAttr(node.elseExpr != nullptr));
    } else if constexpr (std::same_as<T, slang::ast::CaseAssertionExpr>) {
      SmallVector<Attribute> groupSizes;
      for (const auto &item : node.items)
        groupSizes.push_back(
            builder.getI64IntegerAttr(item.expressions.size()));
      SET_OP_ATTR(ItemGroupSizes, builder.getArrayAttr(groupSizes));
      SET_OP_ATTR(HasDefault, builder.getBoolAttr(node.defaultCase != nullptr));
    }
#undef SET_OP_ATTR
  }

  const slang::ast::CoverCrossSymbol *getCurrentCoverCross() const {
    for (const slang::ast::Scope *scope : llvm::reverse(currentScopes))
      if (scope->asSymbol().kind == slang::ast::SymbolKind::CoverCross)
        return &scope->asSymbol().as<slang::ast::CoverCrossSymbol>();
    return nullptr;
  }

  void importCoverageOption(const slang::ast::CoverageOptionSetter &setter,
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
      attrs.set(
          slangir::CoverageOptionOp::getSourceRangeAttrName(operationName),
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
    attrs.set(slangir::CoverageOptionOp::getOptionKindAttrName(operationName),
              slangir::CoverageOptionKindAttr::get(builder.getContext(),
                                                   *optionKind));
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

  using OriginalParameterMap =
      llvm::DenseMap<const slang::ast::Symbol *, FlatSymbolRefAttr>;

  OriginalParameterMap originalParameterMap(const slang::ast::Scope &scope) {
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
        parameters[&member.as<slang::ast::TypeParameterSymbol>()
                        .getTypeAlias()] = reference;
      }
    }
    return parameters;
  }

  NamedAttrList originalSourceAttributes(slang::SourceRange range) {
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

  struct OriginalValueName {
    enum Kind { Unavailable, Parameter, Formal, Bound };
    Kind kind;
    FlatSymbolRefAttr symbol;
    OriginalValueName(FlatSymbolRefAttr parameter)
        : kind(parameter ? Parameter : Unavailable), symbol(parameter) {}
    OriginalValueName(Kind kind, FlatSymbolRefAttr symbol = {})
        : kind(kind), symbol(symbol) {}
    explicit operator bool() const { return kind != Unavailable; }
  };
  using OriginalValueReference =
      llvm::function_ref<OriginalValueName(const slang::syntax::NameSyntax &)>;

  bool canImportOriginalValueExpression(const slang::syntax::SyntaxNode &syntax,
                                        OriginalValueReference valueReference,
                                        bool let = false,
                                        bool allowReal = false) {
    using SyntaxKind = slang::syntax::SyntaxKind;
    auto supported = [&](auto &&self,
                         const slang::syntax::SyntaxNode &node) -> bool {
      if (auto *paren =
              node.as_if<slang::syntax::ParenthesizedExpressionSyntax>())
        return self(self, *paren->expression);
      if (auto *unary =
              node.as_if<slang::syntax::PrefixUnaryExpressionSyntax>())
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
               self(self, *conditional->left) &&
               self(self, *conditional->right);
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
             (let &&
              (node.kind == SyntaxKind::UnbasedUnsizedLiteralExpression ||
               node.kind == SyntaxKind::TimeLiteralExpression));
    };
    return supported(supported, syntax);
  }

  void importOriginalValueExpression(const slang::syntax::SyntaxNode &syntax,
                                     const slang::ast::ASTContext &context,
                                     OriginalValueReference valueReference,
                                     bool let = false) {
    using SyntaxKind = slang::syntax::SyntaxKind;
    auto emit = [&](auto &&self,
                    const slang::syntax::SyntaxNode &node) -> void {
      if (auto *paren =
              node.as_if<slang::syntax::ParenthesizedExpressionSyntax>()) {
        self(self, *paren->expression);
        return;
      }
      auto exprAttrs = originalSourceAttributes(node.sourceRange());
      auto location = sourceLocation(node.sourceRange().start());
      if (auto *unary =
              node.as_if<slang::syntax::PrefixUnaryExpressionSyntax>()) {
        exprAttrs.set(
            "operator_kind",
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
        exprAttrs.set(
            "operator_kind",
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
            replication
                ? *replication->concatenation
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
              builder, location, TypeRange{}, ValueRange{},
              exprAttrs.getAttrs());
          operation.getBody().emplaceBlock();
        } else if (reference.kind == OriginalValueName::Parameter) {
          exprAttrs.set("parameter", reference.symbol);
          auto operation = slangir::SourceParameterReferenceOp::create(
              builder, location, TypeRange{}, ValueRange{},
              exprAttrs.getAttrs());
          operation.getBody().emplaceBlock();
        } else {
          assert(reference.kind == OriginalValueName::Bound);
          slang::ast::Expression::bind(
              node.as<slang::syntax::ExpressionSyntax>(), context)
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

  bool importLetSource(const slang::syntax::ExpressionSyntax &syntax,
                       const slang::ast::ASTContext &context,
                       bool defaultExpr) {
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
        ValueRange{},
        originalSourceAttributes(syntax.sourceRange()).getAttrs());
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(&node.getBody().emplaceBlock());
    importOriginalValueExpression(syntax, context, valueReference, true);
    return true;
  }

  struct LexicalAssertionFormal {
    const slang::ast::AssertionPortSymbol *formal;
    slang::SourceRange range;
  };
  using LexicalAssertionFormals =
      llvm::DenseMap<const slang::ast::SimpleAssertionExpr *,
                     LexicalAssertionFormal>;
  struct LexicalAssertionTiming {
    struct Concatenation {
      SmallVector<ArrayAttr> bounds;
      slang::SourceRange source;
    };
    llvm::DenseMap<const slang::ast::SequenceConcatExpr *, Concatenation>
        delays;
    llvm::DenseMap<const slang::ast::AssertionExpr *, ArrayAttr> ranges;
    llvm::SmallPtrSet<const slang::ast::InvalidAssertionExpr *, 4> recovered;
  };

  void importLexicalAssertionFormal(LexicalAssertionFormal reference) {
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
  void importLexicalAssertionBody(const Syntax &syntax,
                                  const slang::ast::ASTContext &context,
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
        nested.push_back(
            FlatSymbolRefAttr::get(builder.getContext(), component));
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
      auto *sequence = property
                           ? property->expr->as_if<SimpleSequenceExprSyntax>()
                           : nullptr;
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
          if (!bound || !bound->isSystemCall() ||
              bound->arguments().size() != 1)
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
          captured.set("type",
                       TypeAttr::get(typeConverter.convert(returnType)));
          captured.set("arguments", builder.getArrayAttr({actual}));
          captured.set("location",
                       sourceLocation(source.sourceRange().start()));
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
            if (auto *ordered =
                    argument->template as_if<OrderedArgumentSyntax>())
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
            ast::ASTContext defaultContext(
                *formal->getParentScope(),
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
        } else if (auto *unbased = value.template as_if<
                                   ast::UnbasedUnsizedIntegerLiteral>()) {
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
      } else if (auto *binary =
                     source.template as_if<BinaryExpressionSyntax>()) {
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
        bitmask<ast::ASTFlags> flags =
            ast::ASTFlags::AssertionDelayOrRepetition;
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
      else if (const auto *range =
                   selector->template as_if<RangeSelectSyntax>())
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
        } else if (auto *paren = node->template as_if<
                                 ParenthesizedSequenceExprSyntax>()) {
          if (paren->matchList || paren->repetition)
            break;
          node = paren->expr;
        } else if (auto *paren = node->template as_if<
                                 ParenthesizedPropertyExprSyntax>()) {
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
                     source
                         ->template as_if<ParenthesizedSequenceExprSyntax>()) {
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

  // Bind literal syntax only. References preserve their exact declaration;
  // operators preserve their original operand tree without evaluating any
  // generic parameter or replacing an overridden default with its initializer.
  void importOriginalParameterDefault(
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
              syntax ? syntax->as_if<slang::syntax::DeclaratorSyntax>()
                     : nullptr)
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
      if (const auto *integer =
              syntax->as_if<slang::syntax::IntegerTypeSyntax>())
        independent = integer->dimensions.empty();
      if (syntax->as_if<slang::syntax::KeywordTypeSyntax>())
        independent = syntax->kind != slang::syntax::SyntaxKind::Untyped;
      if (independent) {
        const auto &type = slang::ast::Type::fromSyntax(
            scope->getCompilation(),
            syntax->as<slang::syntax::DataTypeSyntax>(), context, nullptr);
        if (!type.isError()) {
          attrs.set("semantic_type",
                    TypeAttr::get(typeConverter.convert(type)));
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

  void
  importSourceParameterActuals(const slang::ast::InstanceBodySymbol &body) {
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
            independent =
                expression->kind != slang::syntax::SyntaxKind::Untyped;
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

  void importSourceDeclaredType(const slang::ast::DeclaredType &declared,
                                const slang::ast::Symbol &symbol,
                                const OriginalParameterMap &types) {
    const auto *syntax = declared.getTypeSyntax();
    const auto *dimensions = declared.getDimensionSyntax();
    const bool noDimensions = !dimensions || dimensions->empty();
    const auto *scope = symbol.getParentScope();
    auto range = syntax ? syntax->sourceRange() : getSourceRange(symbol);
    auto attrs = originalSourceAttributes(range);
    if (syntax && scope && noDimensions) {
      slang::ast::ASTContext context(
          *scope, slang::ast::LookupLocation::before(symbol));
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
      if (const auto *integer =
              syntax->as_if<slang::syntax::IntegerTypeSyntax>())
        independent = integer->dimensions.empty();
      if (syntax->as_if<slang::syntax::KeywordTypeSyntax>())
        independent = syntax->kind != slang::syntax::SyntaxKind::Untyped;
      if (independent) {
        const auto &type = slang::ast::Type::fromSyntax(
            scope->getCompilation(), *syntax, context, nullptr);
        if (!type.isError()) {
          attrs.set("semantic_type",
                    TypeAttr::get(typeConverter.convert(type)));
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

  llvm::DenseMap<const slang::ast::Symbol *, const slang::ast::Symbol *>
      sourceClassDefinitions;
  llvm::DenseMap<
      std::pair<const slang::ast::Symbol *, const slang::syntax::SyntaxNode *>,
      const slang::ast::Symbol *>
      nestedSourceClasses;
  llvm::DenseMap<const slang::ast::Symbol *, SymbolPath> sourceClassPaths;
  llvm::DenseMap<const slang::ast::Symbol *, const slang::ast::ClassType *>
      sourceClassSyntaxOwners;

  const slang::ast::Symbol &
  sourceClassDefinition(const slang::ast::Symbol &symbol) const {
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

  SymbolPath sourceClassPath(const slang::ast::Symbol &symbol) {
    auto found = sourceClassPaths.find(&symbol);
    return found == sourceClassPaths.end() ? getSymbolPaths(symbol)
                                           : found->second;
  }

  /// The path of a member of a source class definition.
  SymbolPath sourceClassMemberPath(const slang::ast::Symbol &definition,
                                   std::string_view member) {
    SymbolPath path = sourceClassPath(definition);
    for (std::string *spelling : {&path.compiler, &path.authored})
      *spelling += "::" + std::string(member);
    return path;
  }

  void importSourceNestedClass(const slang::ast::Symbol &definition,
                               const slang::ast::Symbol &member) {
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

  void importSourceClassDataMember(const slang::ast::Symbol &member,
                                   const slang::ast::Symbol &definition,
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

  void importSourceClassExtends(const slang::ast::Symbol &definition,
                                const slang::ast::ClassType &source) {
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
    if (const auto *qualified =
            name->as_if<slang::syntax::ScopedNameSyntax>()) {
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
                  ? !member->as<slang::ast::TypeParameterSymbol>()
                         .isLocalParam()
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
                  argument
                      ->as_if<slang::syntax::NamedParamAssignmentSyntax>()) {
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
      const auto *identifier =
          name.as_if<slang::syntax::IdentifierNameSyntax>();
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
      bool isType =
          actual.formal->kind == slang::ast::SymbolKind::TypeParameter;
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
              expression->as<slang::syntax::DataTypeSyntax>(), context,
              nullptr);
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

  void importSourceClassConstraint(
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
      external = body &&
                 body->kind == slang::syntax::SyntaxKind::ConstraintDeclaration;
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
  void importSourceClassMethod(const Method &method,
                               const slang::ast::Symbol &definition) {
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

  // The invalid specialization supplies source declaration identity and syntax
  // only. Never bind its signatures, bodies, parameter types, or values.
  void importSourceClassMembers(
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

  void importSourceClassMembers(const slang::ast::Symbol &definition,
                                const slang::ast::ClassType &source) {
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
      setHierarchicalName(attrs,
                          sourceClassMemberPath(definition, member.name));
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

  // The modport prototype a call to an interface subroutine goes through, if
  // any. Slang's lookup forwards a prototype straight to its subroutine, so the
  // call only records the prototype's modport in its receiver or its syntax.
  const slang::ast::MethodPrototypeSymbol *
  findModportPrototype(const slang::ast::CallExpression &call,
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
        if (const slang::ast::Symbol *port = slang::ast::Lookup::unqualified(
                *currentScopes.back(), portName))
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

  // IEEE 1800-2023 25.7: when both a modport prototype and the declaration
  // specify a default for an argument, the call uses the prototype's. Returns
  // the call with those defaults bound, or null when it uses none of them.
  const slang::ast::CallExpression *
  withModportPrototypeDefaults(const slang::ast::CallExpression &call) {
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

  void appendVPIAttributes(
      std::span<const slang::ast::AttributeSymbol *const> source,
      SmallVectorImpl<Attribute> &result, bool onDefinition = false) {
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
  void importNode(const Node &node, bool assertionLocalDeclaration = false) {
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
    int64_t id = nextNodeId++;
    NamedAttrList attrs;
    OperationName operationName(Op::getOperationName(), builder.getContext());
#define SET_OP_ATTR(Name, Value)                                               \
  attrs.set(Op::get##Name##AttrName(operationName), (Value))
    SET_OP_ATTR(NodeId, builder.getI64IntegerAttr(id));

    slang::SourceRange range = getSourceRange(node);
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
        SET_OP_ATTR(SourceEndLine,
                    builder.getI64IntegerAttr(static_cast<int64_t>(
                        sourceManager.getLineNumber(end))));
        SET_OP_ATTR(SourceEndColumn,
                    builder.getI64IntegerAttr(static_cast<int64_t>(
                        sourceManager.getColumnNumber(end))));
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
      if (const slang::ast::Type *source =
              getUncanonicalizedSemanticType(node)) {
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
      if (const slang::ast::Type *source =
              getUncanonicalizedSemanticType(node)) {
        const slang::ast::Type &identityType = unwrapTypeAliases(*source);
        bool retainIdentity = identityType.isEnum();
        if constexpr (std::same_as<BareNode, slang::ast::TypeAliasType> ||
                      std::same_as<BareNode, slang::ast::EnumValueSymbol>)
          retainIdentity = true;
        if (retainIdentity) {
          int64_t identity = 0;
          if (auto *enumeration =
                  identityType.template as_if<slang::ast::EnumType>()) {
            identity = enumTypeIdentities
                           .try_emplace(enumeration, enumTypeIdentities.size())
                           .first->second;
          } else {
            identity = matchingTypeIdentity(identityType);
          }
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
               (!activeAssertionClock &&
                checkerProcedureClocks.contains(&node)))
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
      pendingReferences.push_back({operation, pending.target,
                                   pending.attributeName, pending.dimension});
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
          scope
              ? scope->asSymbol().as_if<slang::ast::CheckerInstanceBodySymbol>()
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
                    ->template as_if<
                        slang::syntax::CovergroupDeclarationSyntax>()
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
                         std::same_as<
                             T, slang::ast::HierarchicalValueExpression>) {
      this->visitDefault(node);
      if (node.symbol.kind == slang::ast::SymbolKind::ClockVar) {
        const auto &clockVar =
            node.symbol.template as<slang::ast::ClockVarSymbol>();
        const slang::ast::Expression *source = clockVar.getInitializer();
        if (source &&
            !source->template as_if<slang::ast::NamedValueExpression>() &&
            !source
                 ->template as_if<slang::ast::HierarchicalValueExpression>() &&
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
          if (source &&
              !source->template as_if<slang::ast::NamedValueExpression>() &&
              !source->template as_if<
                  slang::ast::HierarchicalValueExpression>() &&
              clockVar.direction != slang::ast::ArgumentDirection::Out)
            source->visit(*this);
          clocking = &clockVar.getParentScope()
                          ->asSymbol()
                          .template as<slang::ast::ClockingBlockSymbol>();
        } else {
          clocking =
              &node.member.template as<slang::ast::ClockingBlockSymbol>();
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
    } else if constexpr (std::same_as<T, slang::ast::CallExpression>) {
      this->visitDefault(node);
      if (node.isSystemCall() &&
          node.getSubroutineName() == "$inferred_disable")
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
    } else if constexpr (std::same_as<T,
                                      slang::ast::ArbitrarySymbolExpression>) {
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
      if (node.outputSkew.delay &&
          node.outputSkew.delay != node.inputSkew.delay)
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
        slang::ast::ASTContext binding(
            *node.getParentScope(), slang::ast::LookupLocation::after(node),
            slang::ast::ASTFlags::AssertionDefaultArg);
        bool retained = false;
        if (assertionDefaults->symbol->kind == slang::ast::SymbolKind::LetDecl)
          if (const auto *property = node.defaultValueSyntax->template as_if<
                                     slang::syntax::SimplePropertyExprSyntax>())
            if (const auto *sequence =
                    property->expr->template as_if<
                        slang::syntax::SimpleSequenceExprSyntax>();
                sequence && !sequence->repetition)
              retained = importLetSource(*sequence->expr, binding, true);
        if (!retained) {
          binding.assertionInstance = assertionDefaults;
          slang::ast::AssertionInstanceExpression::ActualArg operand;
          if (slang::ast::AssertionInstanceExpression::checkAssertionArg(
                  *node.defaultValueSyntax, node, binding, operand, false))
            std::visit([&](const auto *value) { value->visit(*this); },
                       operand);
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
          defaults.argumentMap.emplace(formal,
                                       std::make_tuple(nullptr, lexical));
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
          defaults.argumentMap.emplace(formal,
                                       std::make_tuple(nullptr, lexical));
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
    } else if constexpr (std::same_as<
                             T, slang::ast::AssertionInstanceExpression>) {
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
    } else if constexpr (std::same_as<
                             T, slang::ast::ConcurrentAssertionStatement>) {
      auto analysis = assertionClocks.lookup(&node);
      ImportedAssertionClock imported{analysis.event};
      auto *savedClock = activeAssertionClock;
      activeAssertionClock = imported.event ? &imported : nullptr;
      if (const slang::ast::Expression *disable =
              getAssertionDefaultDisable(node))
        disable->visit(*this);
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
      if (const slang::ast::Statement *statement =
              node.block->tryGetStatement())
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
    } else {
      this->visitDefault(node);
    }
    if (pushedProcedure)
      currentProcedures.pop_back();
    if constexpr (std::same_as<T, slang::ast::ProceduralBlockSymbol>)
      currentAssertionProcedure = savedAssertionProcedure;
    if constexpr (std::derived_from<Node, slang::ast::Scope>)
      currentScopes.pop_back();
    if constexpr (std::derived_from<Node, slang::ast::Symbol>)
      currentSymbolPath.pop_back();
  }

  slangir::PortConnectionKind
  getConnectionProvenance(const slang::ast::InstanceSymbol &instance,
                          const slang::ast::PortConnection &connection,
                          const slang::ast::Symbol &externalPort,
                          size_t resolvedOrdinal) {
    using Kind = slangir::PortConnectionKind;
    if (connection.isWildcard)
      return Kind::Wildcard;
    if (connection.isImplicit)
      return Kind::Implicit;

    const slang::syntax::SyntaxNode *syntax = instance.getSyntax();
    if (!syntax ||
        syntax->kind != slang::syntax::SyntaxKind::HierarchicalInstance)
      return connection.getExpression() ? Kind::Ordered : Kind::Omitted;
    const auto &connections =
        syntax->as<slang::syntax::HierarchicalInstanceSyntax>().connections;
    bool named = false;
    for (const slang::syntax::PortConnectionSyntax *candidate : connections) {
      if (candidate->kind == slang::syntax::SyntaxKind::NamedPortConnection ||
          candidate->kind ==
              slang::syntax::SyntaxKind::WildcardPortConnection) {
        named = true;
        break;
      }
    }

    bool hasDefault = false;
    if (externalPort.kind == slang::ast::SymbolKind::Port) {
      const auto &port = externalPort.as<slang::ast::PortSymbol>();
      hasDefault = port.direction == slang::ast::ArgumentDirection::In &&
                   port.hasInitializer() &&
                   connection.getExpression() == port.getInitializer();
    }
    if (!named) {
      if (resolvedOrdinal >= connections.size())
        return hasDefault ? Kind::Default : Kind::Omitted;
      return connections[resolvedOrdinal]->kind ==
                     slang::syntax::SyntaxKind::EmptyPortConnection
                 ? Kind::ExplicitOpen
                 : Kind::Ordered;
    }

    for (const slang::syntax::PortConnectionSyntax *candidate : connections) {
      if (candidate->kind != slang::syntax::SyntaxKind::NamedPortConnection)
        continue;
      const auto &namedConnection =
          candidate->as<slang::syntax::NamedPortConnectionSyntax>();
      if (namedConnection.name.valueText() != externalPort.name)
        continue;
      if (!namedConnection.openParen)
        return Kind::Implicit;
      return namedConnection.expr ? Kind::Named : Kind::ExplicitOpen;
    }
    for (const slang::syntax::PortConnectionSyntax *candidate : connections)
      if (candidate->kind ==
              slang::syntax::SyntaxKind::WildcardPortConnection &&
          connection.getExpression())
        return Kind::Wildcard;
    return hasDefault ? Kind::Default : Kind::Omitted;
  }

  void importPortConnections(const slang::ast::InstanceSymbol &instance) {
    std::span<const slang::ast::PortConnection *const> connections =
        instance.getPortConnections();
    std::span<const slang::ast::Symbol *const> externalPorts =
        instance.body.getPortList();

    // The formal list preserves header order. In non-ANSI declarations the
    // port symbol can point at the inner reference or body declarator.
    const slang::syntax::PortListSyntax *formalList = nullptr;
    if (const auto *syntax = instance.body.getDefinition().getSyntax())
      if (const auto *declaration =
              syntax->as_if<slang::syntax::ModuleDeclarationSyntax>())
        formalList = declaration->header->ports;
    auto hasExplicitName = [&](size_t ordinal) {
      if (!formalList)
        return false;
      using namespace slang::syntax;
      if (const auto *ansi = formalList->as_if<AnsiPortListSyntax>())
        return ordinal < ansi->ports.size() &&
               ansi->ports[ordinal]->kind == SyntaxKind::ExplicitAnsiPort;
      if (const auto *nonAnsi = formalList->as_if<NonAnsiPortListSyntax>())
        return ordinal < nonAnsi->ports.size() &&
               nonAnsi->ports[ordinal]->kind == SyntaxKind::ExplicitNonAnsiPort;
      return false;
    };

    llvm::DenseMap<const slang::ast::PortSymbol *, const slang::ast::Symbol *>
        leafToExternal;
    llvm::DenseMap<const slang::ast::Symbol *, size_t> externalOrdinals;
    for (auto [externalOrdinal, port] : llvm::enumerate(externalPorts)) {
      externalOrdinals[port] = externalOrdinal;
      if (port->kind == slang::ast::SymbolKind::Port)
        leafToExternal[&port->as<slang::ast::PortSymbol>()] = port;
      else if (port->kind == slang::ast::SymbolKind::MultiPort)
        for (const slang::ast::PortSymbol *leaf :
             port->as<slang::ast::MultiPortSymbol>().ports)
          leafToExternal[leaf] = port;
    }

    for (auto [ordinal, connection] : llvm::enumerate(connections)) {
      const slang::ast::Symbol &formal = connection->port;
      const slang::ast::Symbol *external = &formal;
      if (formal.kind == slang::ast::SymbolKind::Port)
        if (auto found =
                leafToExternal.find(&formal.as<slang::ast::PortSymbol>());
            found != leafToExternal.end())
          external = found->second;

      slang::ast::ArgumentDirection direction =
          slang::ast::ArgumentDirection::InOut;
      Type formalType = slangir::UntypedType::get(builder.getContext());
      bool isNet = false;
      bool isAnsi = false;
      bool drivenOnlyByInput = false;
      const slang::ast::Expression *internal = nullptr;
      if (formal.kind == slang::ast::SymbolKind::Port) {
        const auto &port = formal.as<slang::ast::PortSymbol>();
        direction = port.direction;
        formalType = typeConverter.convert(port.getType());
        isNet = port.isNetPort();
        isAnsi = port.isAnsiPort;
        internal = port.getInternalExpr();
        if (isNet && direction != slang::ast::ArgumentDirection::InOut &&
            isPortCoercedToInOut(instance, *connection, port,
                                 drivenOnlyByInput))
          direction = slang::ast::ArgumentDirection::InOut;
      }

      NamedAttrList attrs;
      attrs.set("node_id", builder.getI64IntegerAttr(nextNodeId++));
      SmallVector<Attribute> vpiAttributes;
      appendVPIAttributes(compilation.getAttributes(*connection),
                          vpiAttributes);
      appendVPIAttributes(compilation.getAttributes(formal), vpiAttributes,
                          /*onDefinition=*/true);
      if (!vpiAttributes.empty())
        attrs.set("hdl_vpi_attributes", builder.getArrayAttr(vpiAttributes));
      attrs.set("formal_path", builder.getStringAttr(getSymbolPath(formal)));
      attrs.set("formal_ordinal", builder.getI64IntegerAttr(ordinal));
      if (!formal.name.empty())
        attrs.set("formal_name", builder.getStringAttr(formal.name));
      attrs.set("direction", slangir::ArgumentDirectionAttr::get(
                                 builder.getContext(), convertEnum(direction)));
      attrs.set("formal_type", TypeAttr::get(formalType));
      if (formal.kind == slang::ast::SymbolKind::Port) {
        const auto &port = formal.as<slang::ast::PortSymbol>();
        if (ArrayAttr layers = getVPITypedefLayers(port.getType()))
          attrs.set("vpi_typedef_layers", layers);
        // IEEE 1800-2023 32.4.4: an annotated load port keeps its own net, so
        // the connection must stay a delayed driver instead of collapsing.
        if (port.internalSymbol &&
            sdfAnnotations.getInterconnectAnnotations(*port.internalSymbol))
          attrs.set("sdf_interconnect", builder.getUnitAttr());
      }
      attrs.set("is_net", builder.getBoolAttr(isNet));
      if (drivenOnlyByInput)
        attrs.set("driven_only_by_input_port", builder.getUnitAttr());
      attrs.set("is_ansi", builder.getBoolAttr(isAnsi));
      bool actualIsConstant = false;
      if (const slang::ast::Expression *actual = connection->getExpression()) {
        // Ask Slang's evaluator instead of inferring constness from the
        // imported expression shape. In particular, a call can read design
        // state through its callee even when the actual has no named-value
        // node of its own.
        slang::ast::EvalContext evalContext(instance);
        actualIsConstant = static_cast<bool>(actual->eval(evalContext));
      }
      if (direction == slang::ast::ArgumentDirection::In &&
          !connection->getExpression()) {
        switch (instance.body.getDefinition().unconnectedDrive) {
        case slang::ast::UnconnectedDrive::Pull0:
          attrs.set("unconnected_drive_value", builder.getBoolAttr(false));
          actualIsConstant = true;
          break;
        case slang::ast::UnconnectedDrive::Pull1:
          attrs.set("unconnected_drive_value", builder.getBoolAttr(true));
          actualIsConstant = true;
          break;
        case slang::ast::UnconnectedDrive::None:
          break;
        }
      }
      attrs.set("actual_is_constant", builder.getBoolAttr(actualIsConstant));
      if (hasExplicitName(externalOrdinals.lookup(external)))
        attrs.set("formal_explicit_name", builder.getUnitAttr());
      attrs.set("provenance", slangir::PortConnectionKindAttr::get(
                                  builder.getContext(),
                                  getConnectionProvenance(
                                      instance, *connection, *external,
                                      externalOrdinals.lookup(external))));

      currentPendingReferences.clear();
      setSymbolReference(attrs, formal, builder.getStringAttr("formal_symbol"),
                         builder.getStringAttr("formal_path"));
      if (formal.kind == slang::ast::SymbolKind::Port) {
        const auto &port = formal.as<slang::ast::PortSymbol>();
        if (port.internalSymbol)
          setSymbolReference(attrs, *port.internalSymbol,
                             builder.getStringAttr("internal_symbol"),
                             builder.getStringAttr("internal_path"));
      }
      auto [interfaceInstance, modport] = connection->getIfaceConn();
      // For an interface array Slang's convenience connection points at a
      // synthetic element-shaped symbol. The resolved arbitrary-symbol
      // expression retains the actual array instance and its full hierarchy.
      if (const slang::ast::Expression *actual = connection->getExpression())
        if (const auto *arbitrary =
                actual->as_if<slang::ast::ArbitrarySymbolExpression>())
          interfaceInstance = arbitrary->symbol;
      if (interfaceInstance) {
        setSymbolReference(attrs, *interfaceInstance,
                           builder.getStringAttr("interface_instance_symbol"),
                           builder.getStringAttr("interface_instance_path"));
      }
      if (modport)
        attrs.set("selected_modport", builder.getStringAttr(modport->name));
      if (formal.kind == slang::ast::SymbolKind::InterfacePort) {
        const auto &port = formal.as<slang::ast::InterfacePortSymbol>();
        if (auto shape = port.getDeclaredRange()) {
          SmallVector<int64_t> bounds;
          for (const slang::ConstantRange &range : *shape) {
            bounds.push_back(range.left);
            bounds.push_back(range.right);
          }
          attrs.set("interface_shape", builder.getDenseI64ArrayAttr(bounds));
        }
      }

      Location location = sourceLocation(instance.location);
      auto record = slangir::PortConnectionOp::create(
          builder, location, TypeRange{}, ValueRange{}, attrs.getAttrs());
      record.getInternal().emplaceBlock();
      record.getActual().emplaceBlock();
      for (const PendingReferenceSeed &pending : currentPendingReferences)
        pendingReferences.push_back(
            {record, pending.target, pending.attributeName, pending.dimension});

      if (internal) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(&record.getInternal().front());
        internal->visit(*this);
      }
      if (const slang::ast::Expression *actual = connection->getExpression()) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(&record.getActual().front());
        actual->visit(*this);
      }
    }
  }

  // Slang analyzes one body per equivalent instance. Descendants of a skipped
  // body may have no canonical-body pointer of their own. Follow the lexical
  // path through the ancestor's canonical copy to find their driver facts.
  const slang::ast::Scope *
  analyzedPortScope(const slang::ast::Scope &scope) const {
    using namespace slang::ast;
    if (analysisManager.getAnalyzedScope(scope))
      return &scope;
    auto found = analyzedPortScopes.find(&scope);
    if (found != analyzedPortScopes.end())
      return found->second;

    const Symbol &symbol = scope.asSymbol();
    const auto *body = symbol.as_if<InstanceBodySymbol>();
    const Symbol *member = body ? body->parentInstance : &symbol;
    const Scope *result = nullptr;
    if (member) {
      const Scope *owner = member->getParentScope();
      const Scope *mappedOwner = owner ? analyzedPortScope(*owner) : nullptr;
      if (owner && mappedOwner != owner) {
        const Symbol *counterpart = nullptr;
        if (mappedOwner)
          for (const Symbol &candidate : mappedOwner->members())
            if (candidate.kind == member->kind &&
                candidate.name == member->name &&
                candidate.getIndex() == member->getIndex() &&
                candidate.getSyntax() == member->getSyntax()) {
              if (counterpart) {
                counterpart = nullptr;
                break;
              }
              counterpart = &candidate;
            }
        member = counterpart;
      }
      if (member && body) {
        const auto &instance = member->as<InstanceSymbol>();
        result = instance.getCanonicalBody();
        if (!result)
          result = &instance.body;
      } else if (member) {
        result = member->as_if<Scope>();
      }
    }
    analyzedPortScopes.try_emplace(&scope, result);
    return result;
  }

  bool isPortCoercedToInOut(const slang::ast::InstanceSymbol &instance,
                            const slang::ast::PortConnection &connection,
                            const slang::ast::PortSymbol &port,
                            bool &drivenOnlyByInput) const {
    using slang::analysis::DriverFlags;
    using slang::analysis::ValueDriver;
    using slang::ast::ArgumentDirection;
    using slang::ast::ValueSymbol;

    SmallVector<const ValueSymbol *> endpoints;
    if (port.direction == ArgumentDirection::In) {
      if (port.internalSymbol &&
          slang::ast::ValueSymbol::isKind(port.internalSymbol->kind))
        endpoints.push_back(&port.internalSymbol->as<ValueSymbol>());
      else if (const slang::ast::Expression *expression =
                   port.getInternalExpr()) {
        slang::ast::EvalContext context(instance.body);
        slang::ast::ValuePath::visitPaths(
            *expression, context,
            [&](const slang::ast::ValuePath &path) {
              if (const ValueSymbol *symbol = path.rootSymbol())
                endpoints.push_back(symbol);
            },
            /*skipSelectors=*/true);
      }
      // Slang analyzes one canonical body for equivalent instances. Query its
      // corresponding endpoint as well so coercion is preserved on every
      // elaborated instance, not only the canonical representative.
      if (const slang::ast::Scope *canonical = analyzedPortScope(instance.body);
          canonical && canonical != &instance.body)
        if (const slang::ast::Symbol *canonicalPortSymbol =
                canonical->asSymbol()
                    .as<slang::ast::InstanceBodySymbol>()
                    .findPort(port.name))
          if (canonicalPortSymbol->kind == slang::ast::SymbolKind::Port) {
            const auto &canonicalPort =
                canonicalPortSymbol->as<slang::ast::PortSymbol>();
            if (canonicalPort.internalSymbol &&
                slang::ast::ValueSymbol::isKind(
                    canonicalPort.internalSymbol->kind))
              endpoints.push_back(
                  &canonicalPort.internalSymbol->as<ValueSymbol>());
          }
    } else if (port.direction == ArgumentDirection::Out) {
      const slang::ast::Expression *expression = connection.getExpression();
      if (expression &&
          expression->kind == slang::ast::ExpressionKind::Assignment)
        expression = &expression->as<slang::ast::AssignmentExpression>().left();
      if (expression) {
        slang::ast::EvalContext context(instance);
        slang::ast::ValuePath::visitPaths(
            *expression, context,
            [&](const slang::ast::ValuePath &path) {
              if (const ValueSymbol *symbol = path.rootSymbol())
                endpoints.push_back(symbol);
            },
            /*skipSelectors=*/true);
      }
    } else {
      return false;
    }

    const DriverFlags portFlag = port.direction == ArgumentDirection::In
                                     ? DriverFlags::InputPort
                                     : DriverFlags::OutputPort;
    auto overlaps = [](const ValueDriver &lhs, const ValueDriver &rhs) {
      auto lhsBounds = lhs.getBounds();
      auto rhsBounds = rhs.getBounds();
      return lhsBounds.first <= rhsBounds.second &&
             rhsBounds.first <= lhsBounds.second;
    };
    bool sawInputDriver = false;
    bool sawOtherDriver = false;
    for (const ValueSymbol *endpoint : endpoints) {
      std::vector<const ValueDriver *> drivers =
          analysisManager.getDrivers(*endpoint);
      if (drivers.size() > 1)
        sawOtherDriver = true;
      for (const ValueDriver *portDriver : drivers) {
        sawInputDriver |= portDriver->isInputPort();
        sawOtherDriver |= !portDriver->isInputPort();
        if (!portDriver->flags.has(portFlag))
          continue;
        if (port.direction == ArgumentDirection::Out &&
            portDriver->containingSymbol != &instance)
          continue;
        for (const ValueDriver *other : drivers)
          if (other != portDriver && !other->isUnidirectionalPort() &&
              overlaps(*portDriver, *other))
            return true;
      }
    }
    drivenOnlyByInput = port.direction == ArgumentDirection::In &&
                        sawInputDriver && !sawOtherDriver;
    return false;
  }

  struct PendingReference {
    Operation *operation;
    const slang::ast::Symbol *target;
    StringAttr attributeName;
    std::optional<size_t> dimension = std::nullopt;
  };

  struct PendingReferenceSeed {
    const slang::ast::Symbol *target;
    StringAttr attributeName;
    std::optional<size_t> dimension = std::nullopt;
  };

  struct PendingReferenceArray {
    Operation *operation;
    SmallVector<const slang::ast::Symbol *, 4> targets;
    StringAttr attributeName;
  };

  struct PendingReferenceArraySeed {
    SmallVector<const slang::ast::Symbol *, 4> targets;
    StringAttr attributeName;
  };

  struct OptionalDirectiveState {
    int32_t delayMode = 1; // vpiDelayModeNone
    std::optional<double> decayTime;
    std::optional<int32_t> triregStrength;
  };
  llvm::DenseMap<const slang::syntax::SyntaxNode *, OptionalDirectiveState>
      optionalDirectives;
  llvm::DenseMap<
      std::pair<const slang::ast::Scope *, const slang::syntax::SyntaxNode *>,
      const slang::ast::LocalAssertionVarSymbol *>
      assertionLocalSources;

  OpBuilder builder;
  Block &moduleBody;
  const slang::SourceManager &sourceManager;
  const slang::ast::Compilation &compilation;
  const slang::analysis::AnalysisManager &analysisManager;
  mutable llvm::DenseMap<const slang::ast::Scope *, const slang::ast::Scope *>
      analyzedPortScopes;
  const SDFAnnotationDatabase &sdfAnnotations;
  bool twoState;
  // Synthesized packages have no user-authored coverage obligations. Track
  // actual source buffers so a user's file name can never trigger exclusion.
  ArrayRef<slang::BufferID> compilerBuffers;
  bool enableUPF;
  bool collectVPIReflection;
  const llvm::SmallPtrSetImpl<const slang::ast::SystemSubroutine *>
      &userSystemTasks;
  SlangTypeConverter typeConverter;
  // Type conversion caches source type pointers; keep projected types alive
  // throughout import, including repeated references to one declared type.
  slang::BumpAllocator selectionTypeAllocator;
  llvm::DenseMap<const slang::ast::Type *,
                 std::pair<ArrayAttr, DenseBoolArrayAttr>>
      declaredSelectionsCache;
  /// Slang prints an integer one whole-value shift per digit, which is
  /// quadratic in its width, and a wide parameter folds at every reference to
  /// it. Spell each distinct wide value once.
  StringAttr getFoldedIntegerString(const slang::SVInt &value) {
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
  /// Exact bits, width and signedness of a wide integer, to its spelling.
  llvm::StringMap<StringAttr> wideIntegerStrings;
  llvm::DenseMap<const slang::ast::SystemSubroutine *, bool> builtinMethodCache;
  llvm::DenseMap<const slang::ast::Type *, ArrayAttr> arrayQueryDimensionCache;
  llvm::DenseMap<const slang::ast::Type *, ArrayAttr> vpiTypedefLayerCache;
  llvm::DenseMap<const slang::ast::Symbol *, SymbolPath> resolvedSymbolPaths;
  llvm::DenseMap<const slang::ast::CompilationUnitSymbol *, uint32_t>
      compilationUnitOrdinals;
  llvm::StringSet<> ambiguousUnitClassNames;
  llvm::DenseMap<const slang::ast::GenericClassDefSymbol *,
                 SmallVector<const slang::ast::ClassType *, 4>>
      classSpecializations;
  llvm::DenseMap<const slang::ast::ClassType *, uint32_t>
      specializationOrdinals;
  llvm::StringMap<const slang::ast::Symbol *> claimedDeclarationPaths;
  llvm::DenseMap<const slang::ast::Symbol *, StringAttr> internalSymbolNames;
  llvm::DenseMap<const slang::ast::Symbol *, SmallVector<std::string, 8>>
      emittedSymbolPaths;
  struct AssertionClock {
    const slang::ast::TimingControl *event = nullptr;
    bool contextual = false;
    bool inferred = false;
  };
  struct ImportedAssertionClock {
    const slang::ast::TimingControl *event;
    Operation *exact = nullptr;
    Operation *expanded = nullptr;
  };
  const slang::ast::ProceduralBlockSymbol *currentAssertionProcedure = nullptr;
  ImportedAssertionClock *activeAssertionClock = nullptr;
  const slang::ast::AssertionInstanceDetails *assertionDefaults = nullptr;
  const slang::ast::Scope *lexicalAssertionScope = nullptr;
  const LexicalAssertionFormals *lexicalAssertionFormals = nullptr;
  const LexicalAssertionTiming *lexicalAssertionTiming = nullptr;
  llvm::DenseMap<const slang::ast::ConcurrentAssertionStatement *,
                 AssertionClock>
      assertionClocks;
  struct ExternalAssertionEvent {
    Operation *block = nullptr;
    Operation *context = nullptr;
  };
  llvm::DenseMap<const slang::ast::TimingControl *, ExternalAssertionEvent>
      externalAssertionEvents;
  llvm::SmallPtrSet<const slang::ast::TimingControl *, 8>
      checkerProcedureClocks;
  SmallVector<std::pair<Operation *, const slang::ast::TimingControl *>>
      deferredAssertionClocks;
  llvm::DenseMap<const slang::ast::ConcurrentAssertionStatement *,
                 const slang::ast::TimingControl *>
      contextualAssertionClocks;
  llvm::SmallPtrSet<const slang::ast::ConcurrentAssertionStatement *, 16>
      proceduralAssertions;
  llvm::SmallPtrSet<const slang::ast::ConcurrentAssertionStatement *, 16>
      proceduralAssertionsStartingOnCurrentClock;
  llvm::SmallPtrSet<const slang::ast::Scope *, 16> indexedAnalysisScopes;
  llvm::DenseMap<const slang::ast::Symbol *,
                 const slang::analysis::AnalyzedProcedure *>
      analyzedProcedures;
  llvm::SmallPtrSet<const slang::ast::Symbol *, 16> analyzedAssertionProcedures;
  llvm::DenseMap<const slang::ast::Symbol *, Operation *>
      emittedSymbolOperations;
  // Calls rebuilt with modport prototype defaults, and those defaults. The
  // elements must stay put while the import holds pointers to them.
  std::deque<SmallVector<const slang::ast::Expression *>> modportCallArguments;
  std::deque<slang::ast::CallExpression> modportCalls;
  llvm::SmallPtrSet<const slang::ast::Expression *, 8> modportDefaultArguments;
  llvm::SmallPtrSet<const slang::ast::Type *, 16> checkedUnionTypes;
  llvm::DenseMap<const slang::syntax::SyntaxNode *, SmallVector<Operation *, 1>>
      dpiExportOperationsBySyntax;
  bool dpiExportSyntaxIndexBuilt = false;
  bool hasDPIImports = false;
  SmallVector<std::string, 8> currentSymbolPath;
  SmallVector<const slang::ast::Scope *, 8> currentScopes;
  SmallVector<const slang::ast::Symbol *, 4> currentProcedures;
  llvm::SmallPtrSet<const slang::ast::TimingControl *, 4>
      synchronousDriveCycles;
  SmallVector<PendingReference, 0> pendingReferences;
  SmallVector<PendingReferenceArray, 0> pendingReferenceArrays;
  SmallVector<std::pair<const slang::ast::Scope *, Operation *>, 0>
      importScopesForVPI;
  llvm::SmallPtrSet<const slang::ast::Scope *, 8> queuedImportScopes;
  SmallVector<const slang::ast::Symbol *, 0> semanticDependencies;
  llvm::DenseMap<SymbolRefAttr, const slang::ast::SubroutineSymbol *>
      deferredBoundFunctions;
  SmallVector<PendingReferenceSeed, 2> currentPendingReferences;
  SmallVector<PendingReferenceArraySeed, 2> currentPendingReferenceArrays;
  llvm::DenseMap<const slang::ast::Type *, int64_t> matchingTypeIdentities;
  llvm::DenseMap<const slang::ast::EnumType *, int64_t> enumTypeIdentities;
  SmallVector<const slang::ast::Type *, 4> matchingTypeRepresentatives;
  int64_t nextNodeId = 0;
  uint64_t nextAnonymousSymbolId = 0;
  uint64_t nextShadowedSymbolId = 0;
  uint64_t nextInternalSymbolId = 0;
  bool sawInvalidNode = false;
};

static void appendFlag(std::vector<std::string> &arguments, StringRef flag,
                       bool enabled) {
  if (enabled)
    arguments.emplace_back(flag);
}

template <typename Range>
static void appendValues(std::vector<std::string> &arguments, StringRef flag,
                         const Range &values) {
  for (const auto &value : values) {
    arguments.emplace_back(flag);
    arguments.emplace_back(value);
  }
}

static std::vector<std::string>
buildSlangArguments(ArrayRef<std::string> inputs,
                    const FrontendOptions &options) {
  std::vector<std::string> result;
  result.emplace_back("talos");
  result.emplace_back("--std");
  result.emplace_back(options.languageVersion == LanguageVersion::IEEE1800_2017
                          ? "1800-2017"
                          : "1800-2023");

  // IEEE 1800-2023 22.4: a quoted relative `include searches the compiler's
  // current working directory, and optionally user-specified locations.
  // Slang itself searches the including file's directory first.
  llvm::SmallString<256> workingDirectory;
  if (!llvm::sys::fs::current_path(workingDirectory)) {
    result.emplace_back("-I");
    result.emplace_back(workingDirectory.str());
  }
  appendValues(result, "-I", options.includeDirs);
  appendValues(result, "--isystem", options.includeSystemDirs);
  appendValues(result, "-D", options.defines);
  appendValues(result, "-U", options.undefines);
  appendValues(result, "-y", options.libDirs);
  appendValues(result, "-Y", options.libExts);
  for (const LibraryInput &input : options.libraryInputs) {
    result.emplace_back(input.kind == LibraryInputKind::File ? "-v"
                                                             : "--libmap");
    result.push_back(input.path);
  }
  appendValues(result, "--top", options.topModules);
  appendValues(result, "-G", options.paramOverrides);
  // IEEE 1800-2023 11.5.1 and 7.4.5 define what an out-of-range select reads
  // and writes, so simulating one is conforming rather than an error. Slang
  // raises these to errors by default; put the downgrade ahead of the user's
  // own options so `-Werror=range-oob` still wins.
  for (llvm::StringRef warning :
       {"index-oob", "range-oob", "range-width-oob", "format-too-many-args"})
    result.emplace_back(("-Wno-error=" + warning).str());
  // IEEE 1800-2023 11.4.12 forbids unsized constants in concatenations, so
  // the width slang guesses for one is a user error. Like the downgrades
  // above, the user's own -W options come later and still win.
  result.emplace_back("-Werror=unsized-concat");
  appendValues(result, "-W", options.warningOptions);
  // Clause 34 decryption is outside the frontend's supported surface. Use
  // Slang's ordinary diagnostic policy instead of silently skipping source,
  // after the user's options so that no warning option can skip it either.
  result.emplace_back("-Werror=protected-envelope");
  appendValues(result, "--suppress-warnings", options.suppressWarningsPaths);

  appendFlag(result, "--single-unit", options.singleUnit);
  appendFlag(result, "--libraries-inherit-macros",
             options.librariesInheritMacros);
  appendFlag(result, "--allow-use-before-declare",
             options.allowUseBeforeDeclare);
  appendFlag(result, "--ignore-unknown-modules", options.ignoreUnknownModules);

  if (options.maxIncludeDepth) {
    result.emplace_back("--max-include-depth");
    result.push_back(std::to_string(*options.maxIncludeDepth));
  }
  if (options.errorLimit) {
    result.emplace_back("--error-limit");
    result.push_back(std::to_string(*options.errorLimit));
  }
  if (options.timeScale) {
    result.emplace_back("--timescale");
    result.push_back(*options.timeScale);
  }
  result.emplace_back("--timing");
  switch (options.minTypMax) {
  case MinTypMax::Min:
    result.emplace_back("min");
    break;
  case MinTypMax::Typ:
    result.emplace_back("typ");
    break;
  case MinTypMax::Max:
    result.emplace_back("max");
    break;
  }
  if (options.numThreads) {
    result.emplace_back("-j");
    result.push_back(std::to_string(*options.numThreads));
  }
  result.insert(result.end(), options.slangArgs.begin(),
                options.slangArgs.end());

  // Make filenames beginning with '-' unambiguously positional.
  result.emplace_back("--");
  result.insert(result.end(), inputs.begin(), inputs.end());
  return result;
}

/// Slang reads standard input for the input '-' only under the name
/// weakly_canonical("-"), and libc++ resolves that to a file in the working
/// directory. Cache standard input under that name instead, so slang's own
/// load still reads it in input order.
static bool cacheStandardInput(slang::driver::Driver &driver,
                               ArrayRef<std::string> inputs,
                               const FrontendOptions &options) {
  if (!llvm::is_contained(inputs, "-"))
    return true;
  std::error_code error;
  std::filesystem::path name = std::filesystem::weakly_canonical("-", error);
  // Slang reports a resolution failure itself.
  if (error)
    return true;
  std::optional<std::string> *cache = options.standardInputCache;
  if (cache && *cache) {
    driver.sourceManager.assignText(slang::getU8Str(name), **cache);
    return true;
  }
  // Slang can read it itself when nothing else will need it.
  if (name == "-" && !cache)
    return true;
  llvm::ErrorOr<std::unique_ptr<llvm::MemoryBuffer>> text =
      llvm::MemoryBuffer::getSTDIN();
  if (!text) {
    llvm::errs() << "error: could not read standard input: "
                 << text.getError().message() << '\n';
    return false;
  }
  if (cache)
    *cache = (*text)->getBuffer().str();
  driver.sourceManager.assignText(slang::getU8Str(name), (*text)->getBuffer());
  return true;
}

// The DPI interprets an enum according to its base type (35.5.6).
static const slang::ast::Type &dpiBaseType(const slang::ast::Type &type) {
  const auto &canonical = type.getCanonicalType();
  if (auto *enumeration = canonical.as_if<slang::ast::EnumType>())
    return dpiBaseType(enumeration->baseType);
  return canonical;
}

// 35.5.4 requires the bounds of every declared array dimension even when
// Slang considers two types equivalent by width. H.7.3 and H.7.4 also
// distinguish a packed vector from a scalar C integer of the same width.
static bool sameDPIShape(const slang::ast::Type &lhs,
                         const slang::ast::Type &rhs,
                         bool insidePacked = false) {
  using namespace slang::ast;
  const auto &a = dpiBaseType(lhs);
  const auto &b = dpiBaseType(rhs);
  if (&a == &b)
    return true;
  if (a.kind != b.kind) {
    // 6.22.1(e): a predefined integer and an explicitly ranged simple vector
    // can be matching types. Integer and time already use a vector in C.
    // A two-state atom has the same C representation only inside packed data.
    auto *atom = a.as_if<PredefinedIntegerType>();
    auto *packed = b.as_if<PackedArrayType>();
    if (!atom) {
      atom = b.as_if<PredefinedIntegerType>();
      packed = a.as_if<PackedArrayType>();
    }
    return atom && packed && (atom->isFourState || insidePacked) &&
           atom->isMatching(*packed);
  }
  if (auto *left = a.as_if<DPIOpenArrayType>()) {
    auto &right = b.as<DPIOpenArrayType>();
    return left->isPacked == right.isPacked &&
           sameDPIShape(left->elementType, right.elementType, left->isPacked);
  }
  if (auto *left = a.as_if<FixedSizeUnpackedArrayType>()) {
    auto &right = b.as<FixedSizeUnpackedArrayType>();
    return left->range == right.range &&
           sameDPIShape(left->elementType, right.elementType);
  }
  if (auto *left = a.as_if<PackedArrayType>()) {
    auto &right = b.as<PackedArrayType>();
    return left->range == right.range && a.isSigned() == b.isSigned() &&
           sameDPIShape(left->elementType, right.elementType, true);
  }
  if (a.isStruct() || a.isUnion()) {
    if (!a.isEquivalent(b))
      return false;
    auto fields = [](const slang::ast::Type &type) {
      return type.as<Scope>().membersOfType<FieldSymbol>();
    };
    return llvm::equal(
        fields(a), fields(b), [&](const FieldSymbol &l, const FieldSymbol &r) {
          return sameDPIShape(l.getType(), r.getType(), a.isIntegral());
        });
  }
  return a.isMatching(b);
}

LogicalResult SlangASTImporter::checkDPIDeclarations() const {
  if (!hasDPIImports && compilation.getDPIExports().empty())
    return success();
  using Source = slang::ast::SubroutineSymbol;
  struct Declaration {
    slangir::SubroutineSymbolOp op;
    const Source *source;
    StringAttr name;
  };
  SmallVector<Declaration> declarations;
  for (const auto &[symbol, operation] : emittedSymbolOperations) {
    auto sub = dyn_cast<slangir::SubroutineSymbolOp>(operation);
    if (!sub)
      continue;
    StringAttr name = sub.getDpiCIdentifierAttr();
    if (!name)
      name = sub.getDpiExportCIdentifierAttr();
    if (name && !symbol->getParentScope()->isUninstantiated())
      declarations.push_back({sub, &symbol->as<Source>(), name});
  }
  // Retain elaboration order in diagnostics across hash-table iteration and
  // across the multiple declarations from parameterized instances.
  llvm::sort(declarations, [](Declaration a, Declaration b) {
    return a.op.getNodeId() < b.op.getNodeId();
  });
  llvm::DenseMap<StringAttr, Declaration *> first;
  bool invalid = false;
  for (auto &decl : declarations) {
    auto [it, inserted] = first.try_emplace(decl.name, &decl);
    if (inserted)
      continue;
    auto &previous = *it->second;
    // Slang has already checked directions and subroutine properties. Use the
    // declared source types before any --two-state projection changes them.
    if (decl.op.getDpiLegacy() == previous.op.getDpiLegacy() &&
        sameDPIShape(decl.source->getReturnType(),
                     previous.source->getReturnType()) &&
        llvm::equal(decl.source->getArguments(),
                    previous.source->getArguments(), [](auto *l, auto *r) {
                      return sameDPIShape(l->getType(), r->getType());
                    }))
      continue;
    auto diagnostic = emitError(decl.op.getLoc())
                      << "DPI declarations for C identifier '"
                      << decl.name.getValue()
                      << "' must have matching types, array dimensions and DPI "
                         "version strings";
    diagnostic.attachNote(previous.op.getLoc()) << "previous declaration here";
    invalid = true;
  }
  return failure(invalid);
}

struct DPIImportNames
    : slang::ast::ASTVisitor<DPIImportNames, slang::ast::VisitFlags::Statements> {
  llvm::StringSet<> names;

  void handle(const slang::ast::SubroutineSymbol &sub) {
    if (sub.flags.has(slang::ast::MethodFlags::DPIImport) &&
        !sub.getParentScope()->isUninstantiated()) {
      const auto &syntax = sub.getSyntax()->as<slang::syntax::DPIImportSyntax>();
      StringRef name = syntax.c_identifier.valueText();
      names.insert(name.empty() ? StringRef(sub.name) : name);
    }
    visitDefault(sub);
  }
};

} // namespace

FailureOr<std::string>
preprocessSystemVerilog(ArrayRef<std::string> inputFilenames,
                        const FrontendOptions &options) {
  slang::driver::Driver driver;
  driver.addStandardArgs();

  std::vector<std::string> arguments =
      buildSlangArguments(inputFilenames, options);
  SmallVector<const char *> argv;
  argv.reserve(arguments.size());
  for (const std::string &argument : arguments)
    argv.push_back(argument.c_str());

  bool succeeded = false;
  std::string output;
  std::string diagnostics;
  {
    auto capture = slang::OS::captureOutput();
    slang::bitmask<slang::driver::PreprocessOutputFlags> flags;
    succeeded =
        driver.parseCommandLine(static_cast<int>(argv.size()), argv.data()) &&
        driver.processOptions() &&
        cacheStandardInput(driver, inputFilenames, options);
    if (succeeded) {
      succeeded = driver.runPreprocessor(flags);
    }
    output = slang::OS::capturedStdout;
    diagnostics = slang::OS::capturedStderr;
  }
  if (!diagnostics.empty())
    llvm::errs() << diagnostics;
  if (!succeeded)
    return failure();
  return output;
}

FailureOr<OwningOpRef<ModuleOp>>
importSystemVerilog(ArrayRef<std::string> inputFilenames, MLIRContext &context,
                    const FrontendOptions &options, bool verifyIR,
                    llvm::function_ref<bool(const llvm::StringSet<> &)>
                        hasVPIReader) {
  slang::driver::Driver driver;
  driver.addStandardArgs();
  driver.diagEngine.setMessage(
      slang::diag::DPISpecDisallowed,
      "'DPI' is deprecated and should be replaced with 'DPI-C', which may "
      "require changes to the application's C code");

  std::vector<std::string> arguments =
      buildSlangArguments(inputFilenames, options);
  SmallVector<const char *> argv;
  argv.reserve(arguments.size());
  for (const std::string &argument : arguments)
    argv.push_back(argument.c_str());

  if (!driver.parseCommandLine(static_cast<int>(argv.size()), argv.data()) ||
      !driver.processOptions() ||
      !cacheStandardInput(driver, inputFilenames, options))
    return failure();
  if (!driver.parseAllSources())
    return failure();

  std::unique_ptr<slang::ast::Compilation> compilation =
      driver.createCompilation();
  SmallVector<slang::BufferID, 1> compilerBuffers;
  if (options.enableUPF) {
    // IEEE 1801-2018 11.2.3.3.4/.5: the public functions retain normal SV
    // argument binding/defaults. The private intrinsic is nonconstant and is
    // lowered as an effectful simulation operation, never as DPI or Tcl.
    // Adding a timed package to an untimed design (or the reverse) triggers
    // Slang's MissingTimeScale diagnostic. Reuse an existing design element's
    // complete scale, if any, before bodies/imports are bound. This neither
    // introduces a time scale in an untimed design nor tightens its precision.
    std::optional<slang::TimeScale> scale;
    for (const auto *symbol : compilation->getDefinitions())
      if (const auto *definition =
              symbol->as_if<slang::ast::DefinitionSymbol>();
          definition && definition->timeScale)
        scale = definition->timeScale;
    for (const auto *package : compilation->getPackages())
      if (package->timeScale)
        scale = package->timeScale;
    std::string package = "package UPF;\n";
    if (scale)
      package += "timeunit " + scale->base.toString() + "; timeprecision " +
                 scale->precision.toString() + ";\n";
    package += R"sv(
  typedef bit upfBooleanT;
  typedef string upfStringT;
  typedef real upfRealT;
  // IEEE 1801-2018 11.2.2/11.2.4: public state and voltage are signed32
  // fields. This packed64 layout differs from the simulator's private root.
  typedef int upfIntegerT;
  typedef enum {OFF, FULL_ON, PARTIAL_ON, UNDETERMINED} upfSupplyStateE;
  typedef struct packed {
    upfSupplyStateE state;
    upfIntegerT voltage;
  } upfSupplyTypeT;
  typedef upfSupplyStateE state;
  typedef upfSupplyTypeT supply_net_type;

  // 11.2.3.5.4/.5: ordinary SV conversions, including integer rounding.
  function automatic upfIntegerT upf_convert_real_volts_to_int_uvolts(upfRealT volt);
    return volt * 1.0E6;
  endfunction
  function automatic upfRealT upf_convert_int_uvolts_to_real_volts(upfIntegerT uvolt);
    return uvolt / 1.0E6;
  endfunction
  // 11.2.3.2.6-.9: query once, then expose the sampled value through value
  // accessors. PARTIAL_ON interpretation is known only after UPF execution
  // (6.47), so that branch consults a nonconstant compiler intrinsic.
  function automatic upfSupplyTypeT get_supply_value(string name);
    bit [63:0] raw;
    upfSupplyTypeT result;
    raw = $talos_upf_supply_read(name);
    result.state = upfSupplyStateE'(raw[1:0]);
    result.voltage = raw[33:2];
    return result;
  endfunction
  function automatic upfRealT get_supply_voltage(upfSupplyTypeT arg);
    return upf_convert_int_uvolts_to_real_volts(arg.voltage);
  endfunction
  function automatic upfSupplyStateE get_supply_state(upfSupplyTypeT arg);
    return arg.state;
  endfunction
  function automatic upfBooleanT get_supply_on_state(upfSupplyTypeT arg);
    if (arg.state === FULL_ON) return 1'b1;
    if (arg.state === PARTIAL_ON) return $talos_upf_partial_on_is_on();
    return 1'b0;
  endfunction

  // IEEE 1801-2018 11.2.3.3.7 (upf.txt:21243-21259).
  function automatic upfBooleanT set_supply_state(upfStringT object_name,
                                                 upfSupplyStateE supply_state);
    return $talos_upf_supply_set_state(object_name, int'(supply_state));
  endfunction

  // IEEE 1801-2018 11.2.3.3.9 (upf.txt:21375-21391).
  function automatic upfBooleanT set_power_state(upfStringT object_name,
                                                upfStringT power_state);
    return $talos_upf_set_power_state(object_name, power_state);
  endfunction

  function automatic upfBooleanT supply_on(upfStringT supply_name, upfRealT value = 1.0);
    return $talos_upf_supply_control(supply_name, value, FULL_ON);
  endfunction
  function automatic upfBooleanT supply_off(upfStringT supply_name);
    return $talos_upf_supply_control(supply_name, 0.0, OFF);
  endfunction
  function automatic upfBooleanT supply_partial_on(upfStringT supply_name, upfRealT value = 1.0);
    return $talos_upf_supply_control(supply_name, value, PARTIAL_ON);
  endfunction
endpackage
)sv";
    auto tree = slang::syntax::SyntaxTree::fromText(
        package, driver.sourceManager, "<talos-UPF>");
    for (auto buffer : tree->getSourceBufferIds())
      compilerBuffers.push_back(buffer);
    compilation->addSyntaxTree(tree);
  }

  if (options.enableUPF) {
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_supply_control", compilation->getBitType(), 3,
            std::vector<const slang::ast::Type *>{&compilation->getStringType(),
                                                  &compilation->getRealType(),
                                                  &compilation->getIntType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_supply_set_state", compilation->getBitType(), 2,
            std::vector<const slang::ast::Type *>{&compilation->getStringType(),
                                                  &compilation->getIntType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_set_power_state", compilation->getBitType(), 2,
            std::vector<const slang::ast::Type *>{
                &compilation->getStringType(), &compilation->getStringType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_supply_read", compilation->getType(64, {}), 1,
            std::vector<const slang::ast::Type *>{
                &compilation->getStringType()}));
    compilation->addSystemSubroutine(
        std::make_shared<slang::ast::NonConstantFunction>(
            "$talos_upf_partial_on_is_on", compilation->getBitType(), 0,
            std::vector<const slang::ast::Type *>{}));
  }
  llvm::SmallPtrSet<const slang::ast::SystemSubroutine *, 4> userSystemTasks;
  if (options.deferUserSystemTasks) {
    llvm::SetVector<StringRef> names;
    UserSystemTaskScan scan(*compilation, names);
    for (const auto &tree : compilation->getSyntaxTrees())
      tree->root().visit(scan);
    for (StringRef name : names) {
      auto task = std::make_shared<UserSystemTask>(
          std::string_view(name.data(), name.size()));
      userSystemTasks.insert(task.get());
      compilation->addSystemSubroutine(task);
    }
  }
  driver.reportCompilation(*compilation, /*quiet=*/true);

  // Slang's value-driver checks are part of semantic analysis rather than
  // AST construction. Run them through the driver so their diagnostics cross
  // the frontend boundary as well; otherwise illegal mixed procedural /
  // continuous assignments and multiple continuous assignments to variables
  // are silently imported as executable IR.
  std::unique_ptr<slang::analysis::AnalysisManager> analysisManager =
      driver.runAnalysis(*compilation);
  if (!driver.reportDiagnostics(/*quiet=*/true))
    return failure();

  bool collectVPIReflection = options.collectVPIReflection;
  if (collectVPIReflection && hasVPIReader) {
    DPIImportNames imports;
    compilation->getRoot().visit(imports);
    collectVPIReflection = hasVPIReader(imports.names);
  }

  std::unique_ptr<SDFAnnotationDatabase> sdfAnnotations =
      buildSDFAnnotationDatabase(*compilation, driver.sourceManager,
                                 options.sdfLimits, collectVPIReflection);
  if (!sdfAnnotations)
    return failure();

  OwningOpRef<ModuleOp> module(ModuleOp::create(UnknownLoc::get(&context)));
  cov::set<cov::LanguageVersion>(
      (*module),
      IntegerAttr::get(IntegerType::get(&context, 32),
                       options.languageVersion == LanguageVersion::IEEE1800_2017
                           ? 2017
                           : 2023));
  if (options.collectCoverageSourceFiles) {
    llvm::StringSet<> uniquePaths;
    SmallVector<std::string> paths;
    for (auto buffer : driver.sourceManager.getAllBuffers()) {
      if (llvm::is_contained(compilerBuffers, buffer))
        continue;
      slang::SourceManager::BufferKind kind =
          driver.sourceManager.getBufferKind(buffer);
      if (kind == slang::SourceManager::BufferKind::Macro ||
          kind == slang::SourceManager::BufferKind::MacroArg)
        continue;
      std::string path =
          driver.sourceManager.getFullPath(buffer).generic_string();
      if (path.empty())
        path = std::string(driver.sourceManager.getRawFileName(buffer));
      if (!path.empty() && uniquePaths.insert(path).second)
        paths.push_back(std::move(path));
    }
    llvm::sort(paths);
    SmallVector<Attribute> attributes;
    attributes.reserve(paths.size());
    for (const std::string &path : paths)
      attributes.push_back(StringAttr::get(&context, path));
    cov::set<cov::SourceFiles>((*module), ArrayAttr::get(&context, attributes));
  }
  SlangASTImporter importer(*module, driver.sourceManager, *compilation,
                            *analysisManager, *sdfAnnotations, options.twoState,
                            compilerBuffers, options.enableUPF,
                            collectVPIReflection, userSystemTasks);
  // Definitions are kept in Compilation's deterministic definition map and
  // are not children of RootSymbol. Import them explicitly so modules,
  // interfaces, programs, and primitives remain represented even when they
  // have no elaborated instance.
  importer.collectOptionalDirectives();
  for (const slang::ast::Symbol *definition : compilation->getDefinitions())
    definition->visit(importer);
  compilation->getRoot().visit(importer);
  if (failed(importer.finalizeReferences()) || !importer.succeeded())
    return failure();
  for (const slang::ast::Compilation::DPIExport &entry :
       compilation->getDPIExports())
    importer.markDPIExport(*entry.subroutine, entry.cIdentifier,
                           entry.syntax->specString.valueText() == "DPI");
  importer.markSharedDPIExports(*compilation);
  if (!importer.succeeded() || failed(importer.checkDPIDeclarations()))
    return failure();

  // Anonymous and typedef enums need not have an imported declaration node.
  // Preserve their exact domains before releasing the elaborated AST.
  if (ArrayAttr domains = importer.getEnumDomains(); !domains.empty())
    (*module)->setAttr("talos.enum_domains", domains);

  if (verifyIR && failed(verify(*module))) {
    emitError(UnknownLoc::get(&context))
        << "imported Slang dialect IR failed verification";
    return failure();
  }
  return module;
}

std::string getSlangVersion() {
  return "slang version " + slang::VersionInfo::getVersionString();
}

} // namespace talos::frontend
