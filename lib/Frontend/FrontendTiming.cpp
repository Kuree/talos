//===- FrontendTiming.cpp - Importer specify timing and delays ------------===//
//
// Specify timing: the min:typ:max phase, the delay mode, delays at each corner,
// path pulse limits, primitive and propagation delays, and the attributes of
// module paths, system timing checks and pulse style declarations.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"
#include "talos/Runtime/TimingPathDelays.h"

using namespace mlir;

namespace talos::frontend {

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

std::optional<int64_t> timeFemtoseconds(const slang::ConstantValue &value,
                                        slang::TimeScale scale,
                                        bool isPathDelay) {
  // A folded integer is already a value. Only the scaled time has to fit,
  // irrespective of the size of the expression that produced it (30.5.1).
  if (value.isInteger()) {
    const slang::SVInt &integer = value.integer();
    if (integer.hasUnknown())
      return std::nullopt;
    if (isPathDelay && integer.isSigned() && integer.isNegative())
      return 0;
    auto ticks = integer.as<int64_t>();
    int64_t unit = getFemtoseconds(scale.base);
    if (!ticks || (!integer.isSigned() && *ticks < 0) ||
        *ticks > INT64_MAX / unit || *ticks < INT64_MIN / unit)
      return std::nullopt;
    return *ticks * unit;
  }
  auto number = toLabelValue(value);
  return number ? sdf::labelFemtoseconds(*number, getFemtoseconds(scale.base),
                                         getFemtoseconds(scale.precision),
                                         isPathDelay)
                : std::nullopt;
}

size_t compactArity(ArrayRef<const sdf::AnnotatedTiming *> timings) {
  for (size_t arity : {1, 2, 3, 6}) {
    auto fits = [&](const sdf::AnnotatedTiming::Bank &bank) {
      return timing::expandPathDelays(bank.data(), arity) == bank;
    };
    if (llvm::all_of(timings, [&](const sdf::AnnotatedTiming *timing) {
          return fits(timing->delays) && fits(timing->reject) &&
                 fits(timing->error);
        }))
      return arity;
  }
  return 12;
}

static slang::TimeScale timeScaleOf(const slang::ast::Symbol &symbol) {
  const slang::ast::Scope *scope = symbol.getParentScope();
  return scope ? scope->getTimeScale().value_or(slang::TimeScale{})
               : slang::TimeScale{};
}

unsigned SlangASTImporter::minTypMaxPhase() const {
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

int32_t SlangASTImporter::delayModeOf(const slang::ast::Symbol &symbol) const {
  for (const slang::ast::Scope *scope = symbol.getParentScope(); scope;
       scope = scope->asSymbol().getParentScope())
    if (const auto *body =
            scope->asSymbol().as_if<slang::ast::InstanceBodySymbol>()) {
      auto found = optionalDirectives.find(body->getDefinition().getSyntax());
      return found == optionalDirectives.end() ? 1 : found->second.delayMode;
    }
  return 1;
}

slang::ConstantValue
SlangASTImporter::delayAtCorner(const slang::ast::Expression &expression,
                                slang::ast::EvalContext &context,
                                unsigned corner, DelayCornerEvaluation &state,
                                unsigned depth, bool selfDetermined) {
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
      if (corner == minTypMaxPhase())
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
    auto value =
        delayAtCorner(conversion.operand(), context, corner, state, depth + 1);
    return numeric(value) ? conversion.applyTo(context, std::move(value))
                          : slang::ConstantValue{};
  }
  case Kind::BinaryOp: {
    const auto &binary = expression.as<BinaryExpression>();
    auto left = delayAtCorner(binary.left(), context, corner, state, depth + 1);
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
      auto left =
          delayAtCorner(conditional.left(), context, corner, state, depth + 1);
      auto right =
          delayAtCorner(conditional.right(), context, corner, state, depth + 1);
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
    // Slang already bound this syntax in the selected phase.
    return corner == minTypMaxPhase() ? expression.eval(context)
                                      : slang::ConstantValue{};
  }
}

slang::ConstantValue
SlangASTImporter::evaluateTiming(const slang::ast::Expression &expression,
                                 const slang::ast::Symbol &owner,
                                 unsigned corner, bool selfDetermined) {
  slang::ast::EvalContext context(owner,
                                  slang::ast::EvalFlags::SpecparamsAllowed);
  if (corner == minTypMaxPhase())
    return expression.eval(context);
  const auto &options = compilation.getOptions();
  DelayCornerEvaluation evaluation;
  evaluation.remainingSteps = options.maxConstexprSteps;
  evaluation.depthLimit = options.maxConstexprDepth;
  return delayAtCorner(expression, context, corner, evaluation, 0,
                       selfDetermined);
}

SlangASTImporter::PulseExpressions
SlangASTImporter::pathPulseExpressions(const slang::ast::SpecparamSymbol &node,
                                       unsigned corner) {
  auto [entry, inserted] =
      boundPathPulses.try_emplace(std::pair(&node, corner));
  if (inserted)
    entry->second = bindPathPulse(node, corner);
  return entry->second;
}

SlangASTImporter::PulseExpressions
SlangASTImporter::bindPathPulse(const slang::ast::SpecparamSymbol &node,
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
    while (const auto *conversion = expression->as_if<ConversionExpression>()) {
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
    const auto *integer = syntax ? syntax->as_if<IntegerTypeSyntax>() : nullptr;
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
  if (corner != minTypMaxPhase() &&
      !(implicit && !implicit->dimensions.empty()) &&
      !hasFixedCallType(bound) && !evaluateTiming(*bound, node, corner))
    return {bound, nullptr};
  const auto &error =
      Expression::bindRValue(*type, *selectSyntax(declaration->value2, corner),
                             declaration->equals.range(), errorContext);
  return {bound, error.bad() ? nullptr : &error};
}

std::optional<SlangASTImporter::PathPulseTerminals>
SlangASTImporter::resolvePathPulse(const slang::ast::SpecparamSymbol &node) {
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
          *instance, terminal, LookupLocation::after(scope->asSymbol()), range);
      const auto *value = symbol ? symbol->as_if<ValueSymbol>() : nullptr;
      if (!value || !SpecifyBlockSymbol::checkPathTerminal(
                        *value, value->getType(), *instance, direction, range))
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

const slang::ast::SpecparamSymbol *
SlangASTImporter::findPathPulse(const slang::ast::TimingPathSymbol &node,
                                StringRef source, StringRef destination) {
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

void SlangASTImporter::addAuthoredPathPulse(
    NamedAttrList &attrs, const slang::ast::SpecparamSymbol &node) {
  auto terminals = resolvePathPulse(node);
  if (!terminals)
    return;
  auto freeze = [&](const slang::ConstantValue &value) {
    return timeFemtoseconds(value, timeScaleOf(node), /*isPathDelay=*/true);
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
            freeze(evaluateTiming(*expression, node, corner)).value_or(-1);
  }
  if (banks ==
      std::array<int64_t, 6>{*reject, *error, *reject, *error, *reject, *error})
    attrs.set("path_pulse_invariant", builder.getUnitAttr());
  else
    attrs.set("path_pulse_corners_fs", builder.getDenseI64ArrayAttr(banks));
}

sdf::AnnotatedTiming
SlangASTImporter::authoredPathTiming(const slang::ast::TimingPathSymbol &node,
                                     const slang::ast::SpecparamSymbol *pulse,
                                     unsigned corner) {
  using Timing = sdf::AnnotatedTiming;
  const slang::TimeScale scale = timeScaleOf(node);
  auto freeze = [&](const slang::ConstantValue &value) {
    return timeFemtoseconds(value, scale, /*isPathDelay=*/true)
        .value_or(Timing::unknown);
  };
  Timing result;
  result.delays.fill(Timing::unknown);
  SmallVector<int64_t, 12> delays;
  for (const slang::ast::Expression *delay : node.getDelays())
    delays.push_back(
        freeze(evaluateTiming(*delay, node, corner, /*selfDetermined=*/true)));
  if (timing::isPathDelayCount(delays.size())) {
    auto pick = [](bool larger) {
      return [larger](int64_t left, int64_t right) {
        if (left == Timing::unknown || right == Timing::unknown)
          return Timing::unknown;
        return larger ? std::max(left, right) : std::min(left, right);
      };
    };
    result.delays = timing::expandPathDelays(delays.data(), delays.size(),
                                             pick(false), pick(true));
  }
  if (pulse) {
    // IEEE 1800-2023 30.7.1.
    std::array<int64_t, 2> limits{Timing::unknown, Timing::unknown};
    if (corner == minTypMaxPhase()) {
      limits[0] = freeze(pulse->getValue());
      limits[1] =
          pulse->isPathPulse ? freeze(pulse->getPulseErrorLimit()) : limits[0];
    } else {
      for (auto [index, limit] :
           llvm::enumerate(pathPulseExpressions(*pulse, corner)))
        if (limit)
          limits[index] = freeze(evaluateTiming(*limit, *pulse, corner));
    }
    result.reject.fill(limits[0]);
    result.error.fill(limits[1]);
    return result;
  }
  const uint64_t precisionFs = getFemtoseconds(scale.precision);
  for (auto [delay, reject, error] :
       llvm::zip_equal(result.delays, result.reject, result.error)) {
    reject = sdf::percentOfDelay(delay, pulseRejectPercent, precisionFs)
                 .value_or(Timing::unknown);
    error = sdf::percentOfDelay(delay, pulseErrorPercent, precisionFs)
                .value_or(Timing::unknown);
  }
  return result;
}

void SlangASTImporter::importPrimitiveDelay(
    const slang::ast::TimingControl *delay, const slang::ast::Symbol &symbol) {
  if (!delay || (!delay->as_if<slang::ast::DelayControl>() &&
                 !delay->as_if<slang::ast::Delay3Control>()))
    return;
  // IEEE 1800-2023 37.3.4 separates the source constant delay inventory from
  // executable propagation delays.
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

void SlangASTImporter::importPrimitiveDelay(
    const slang::ast::PrimitiveInstanceSymbol &node) {
  const auto *parent = node.getHierarchicalParent();
  if (!parent ||
      parent->asSymbol().kind != slang::ast::SymbolKind::InstanceArray)
    importPrimitiveDelay(node.getDelay(), node);
}

void SlangASTImporter::importPrimitiveDelay(
    const slang::ast::InstanceArraySymbol &node) {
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

bool SlangASTImporter::addPropagationDelay(
    NamedAttrList &attrs, const slang::ast::TimingControl *control,
    const slang::ast::Symbol &symbol, bool reflectPrimitive) {
  if (addStaticPropagationDelay(attrs, control, symbol, reflectPrimitive)) {
    if (sdfDesign)
      if (auto *gate = symbol.as_if<slang::ast::PrimitiveInstanceSymbol>())
        applySDFDevice(attrs, *gate);
    return true;
  }
  if (!control || (!control->as_if<slang::ast::DelayControl>() &&
                   !control->as_if<slang::ast::Delay3Control>()))
    return false;
  // Preserve nonconstant expressions for evaluation at each transition
  // (IEEE 1800-2023 10.3.3 and 28.16). Path and zero modes omit distributed
  // delay.
  int mode = delayModeOf(symbol);
  if (mode != 2 && mode != 5)
    attrs.set(sim::metadata::RuntimePropagationUnitDelay::getNameStr(),
              builder.getBoolAttr(mode == 4));
  return true;
}

bool SlangASTImporter::addStaticPropagationDelay(
    NamedAttrList &attrs, const slang::ast::TimingControl *control,
    const slang::ast::Symbol &contextSymbol, bool reflectPrimitive,
    std::optional<unsigned> corner) {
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

  // A net or continuous assignment keeps its delay expression alongside
  // the candidate constant until the inventory can check all callees and
  // observers (10.3.3, 13.4.2, 28.16). Primitive calls require the switch
  // checks at the point of evaluation.
  struct Calls
      : slang::ast::ASTVisitor<Calls, slang::ast::VisitFlags::Expressions> {
    bool found = false;
    void handle(const slang::ast::CallExpression &call) {
      if (!call.isSystemCall())
        found = true;
      else
        visitDefault(call);
    }
  } calls;
  for (const auto *expression : expressions)
    expression->visit(calls);
  if (calls.found &&
      contextSymbol.kind == slang::ast::SymbolKind::PrimitiveInstance)
    return false;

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
      contextSymbol, slang::ast::EvalFlags::SpecparamsAllowed |
                         slang::ast::EvalFlags::RequireConstant);
  auto freeze =
      [&](const slang::ConstantValue &value) -> std::optional<int64_t> {
    if (!value)
      return std::nullopt;
    bool assignment =
        contextSymbol.kind == slang::ast::SymbolKind::ContinuousAssign;
    if (value.isInteger()) {
      const auto &integer = value.integer();
      if (integer.hasUnknown())
        return 0;
      // Lowering distinguishes delay_control from net propagation.
      if (integer.isSigned() && integer.isNegative())
        return assignment ? std::nullopt : std::optional<int64_t>(0);
      auto amount = integer.as<uint64_t>();
      if (!amount || *amount > INT64_MAX / unitFs)
        return std::nullopt;
      return *amount * unitFs;
    }
    if (!value.isReal() && !value.isShortReal())
      return std::nullopt;
    double amount =
        value.isReal() ? double(value.real()) : double(value.shortReal());
    if (!std::isfinite(amount) || (assignment && amount < 0))
      return std::nullopt;
    auto fs = timing::realDelayTicks(amount, unitFs, precisionFs);
    if (fs > INT64_MAX)
      return std::nullopt;
    return fs;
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
    return delayMode == 4 && delay ? static_cast<int64_t>(precisionFs) : delay;
  };
  SmallVector<int64_t, 3> delays;
  const bool other = corner && *corner != minTypMaxPhase();
  for (const auto *expression : expressions) {
    auto annotated = annotatedDelay(*expression, contextSymbol,
                                    corner.value_or(minTypMaxPhase()));
    auto delay =
        freeze(annotated ? *annotated
               : other   ? evaluateTiming(*expression, contextSymbol, *corner,
                                          /*selfDetermined=*/true)
                         : expression->eval(evalContext));
    if (!delay && annotated && !other) {
      emitError(sourceLocation(contextSymbol.location))
          << "this delay has no known value after SDF LABEL annotation";
      sawInvalidNode = true;
    }
    if (!delay)
      return false;
    delays.push_back(applyMode(*delay));
  }
  if (!disabled && control) {
    attrs.set("delay_fs", builder.getDenseI64ArrayAttr(delays));
    if (calls.found)
      attrs.set(sim::metadata::RuntimePropagationUnitDelay::getNameStr(),
                builder.getBoolAttr(delayMode == 4));
  }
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
      auto annotated = annotatedDelay(*expression, contextSymbol, phase);
      auto delay =
          freeze(annotated ? *annotated
                           : evaluateTiming(*expression, contextSymbol, phase,
                                            /*selfDetermined=*/true));
      if (!delay || !isSDFCornerKnown(phase))
        return true;
      banks.push_back(applyMode(*delay));
    }
  }
  attrs.set("vpi_primitive_delay_banks_fs",
            builder.getDenseI64ArrayAttr(banks));
  return true;
}

void SlangASTImporter::addTimingPathAttributes(
    const slang::ast::TimingPathSymbol &node, NamedAttrList &attrs) {
  using TimingPath = slang::ast::TimingPathSymbol;
  attrs.set("timing_connection_full",
            builder.getBoolAttr(node.connectionKind ==
                                TimingPath::ConnectionKind::Full));
  attrs.set("timing_polarity",
            builder.getI32IntegerAttr(static_cast<int32_t>(node.polarity)));
  attrs.set("timing_edge_polarity",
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
    bool selected;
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
    const bool selected =
        expression->kind == slang::ast::ExpressionKind::ElementSelect ||
        expression->kind == slang::ast::ExpressionKind::RangeSelect;
    if (selected) {
      // Slang normalizes a packed selector into physical offsets from the
      // right-hand end of the declared root range. Preserve the normalized
      // right bound separately: Clause 30.4.3 samples that semantic LSB,
      // which is not necessarily the low storage offset for an ascending
      // or reversed selected descriptor.
      std::optional<slang::ConstantRange> range =
          expression->evalSelector(terminalEvalContext,
                                   /*enforceBounds=*/false);
      if (!range || range->left < 0 || range->right < 0 ||
          range->fullWidth() != width)
        return std::nullopt;
      low = static_cast<uint64_t>(range->lower());
      lsb = static_cast<uint64_t>(range->right);
      if (low > rootWidth || width > rootWidth - low)
        return std::nullopt;
    } else if (width != rootWidth) {
      return std::nullopt;
    }
    return DirectTimingTerminal{getSymbolPath(*symbol), rootWidth, low, width,
                                lsb, selected};
  };

  auto inputs = node.getInputs();
  auto outputs = node.getOutputs();
  attrs.set("timing_input_count", builder.getI64IntegerAttr(inputs.size()));
  attrs.set("timing_output_count", builder.getI64IntegerAttr(outputs.size()));
  if (collectVPIReflection) {
    attrs.set("timing_source_terminals", builder.getUnitAttr());
    attrs.set("timing_source_delay_count",
              builder.getI64IntegerAttr(node.getDelays().size()));
  }
  SmallVector<Attribute> inputPaths;
  SmallVector<int64_t> inputWidths;
  SmallVector<Attribute> inputTerminals;
  auto describe = [&](const DirectTimingTerminal &terminal,
                      const slang::ast::Expression *expr) {
    NamedAttrList fields;
    fields.set("path", builder.getStringAttr(terminal.path));
    fields.set("root_width", builder.getI64IntegerAttr(terminal.rootWidth));
    fields.set("low", builder.getI64IntegerAttr(terminal.low));
    fields.set("width", builder.getI64IntegerAttr(terminal.width));
    fields.set("lsb", builder.getI64IntegerAttr(terminal.lsb));
    // A bit of a vector of one bit has a select too (32.4.1).
    if (terminal.selected) {
      auto range = expr->getSymbolReference()
                       ->as<slang::ast::ValueSymbol>()
                       .getType()
                       .getFixedRange();
      auto index = [&](int64_t offset) {
        return std::to_string(range.right +
                              (range.left >= range.right ? offset : -offset));
      };
      std::string select = "[";
      if (terminal.width > 1)
        select += index(terminal.low + terminal.width - 1) + ":";
      select += index(terminal.low) + "]";
      fields.set("select", builder.getStringAttr(select));
    }
    return fields.getDictionary(builder.getContext());
  };
  for (auto *input : inputs) {
    auto terminal = directStaticTerminal(input);
    if (!terminal)
      return;
    inputPaths.push_back(builder.getStringAttr(terminal->path));
    inputWidths.push_back(terminal->width);
    inputTerminals.push_back(describe(*terminal, input));
  }
  attrs.set("timing_input_paths", builder.getArrayAttr(inputPaths));
  attrs.set("timing_input_widths", builder.getDenseI64ArrayAttr(inputWidths));
  attrs.set("timing_input_terminals", builder.getArrayAttr(inputTerminals));
  if (inputs.size() == 1)
    attrs.set("timing_input_path", inputPaths.front());
  SmallVector<Attribute> outputTerminals;
  for (auto *expr : outputs) {
    auto terminal = directStaticTerminal(expr);
    if (!terminal)
      return;
    outputTerminals.push_back(describe(*terminal, expr));
  }
  if (inputs.empty() || outputs.empty())
    return;
  auto output = directStaticTerminal(outputs.front());
  attrs.set("timing_output_path", builder.getStringAttr(output->path));
  attrs.set("timing_output_width", builder.getI64IntegerAttr(output->width));
  attrs.set("timing_output_terminal", outputTerminals.front());
  if (auto *guard = node.getConditionExpr())
    attrs.set("timing_guard",
              builder.getStringAttr(getSDFConditionText(node, *guard)));
  addSDFRow(attrs, node);
  auto authored = node.getDelays();
  ArrayRef<const slang::ast::Expression *> expressions(authored.data(),
                                                       authored.size());
  const slang::ast::SpecparamSymbol *pulse =
      sdfDesign
          ? findPathPulse(node, cast<StringAttr>(inputPaths.front()).getValue(),
                          output->path)
          : nullptr;
  const unsigned active = minTypMaxPhase();
  // Only path mode and the default use the delays of module paths (see
  // addStaticPropagationDelay). A zero path delay leaves the distributed delay
  // in force (30.6).
  const int32_t delayMode = delayModeOf(node);
  const bool disabled = delayMode == 3 || delayMode == 4 || delayMode == 5;
  const bool literalDelays =
      llvm::all_of(expressions, [](const auto *expression) {
        using Kind = slang::ast::ExpressionKind;
        return expression->kind == Kind::IntegerLiteral ||
               expression->kind == Kind::RealLiteral ||
               expression->kind == Kind::TimeLiteral;
      });
  const slang::TimeScale scale = timeScaleOf(node);

  auto isAnnotated = [&](size_t pair) {
    return llvm::any_of(llvm::seq(3u), [&](unsigned corner) {
      return annotatedPathTiming(node, pair, corner) != nullptr;
    });
  };
  /// The declared delays at a corner; empty if one is not known.
  auto declaredDelays = [&](unsigned corner) {
    SmallVector<int64_t, 12> delays;
    for (const auto *expression : expressions) {
      auto delay = timeFemtoseconds(
          evaluateTiming(*expression, node, corner, /*selfDetermined=*/true),
          scale, /*isPathDelay=*/true);
      if (!delay)
        return SmallVector<int64_t, 12>();
      delays.push_back(*delay);
    }
    return timing::isPathDelayCount(delays.size()) ? delays
                                                   : SmallVector<int64_t, 12>();
  };
  auto setDelayCorners =
      [&](NamedAttrList &attrs,
          const std::array<SmallVector<int64_t, 12>, 3> &banks) {
        if (banks[0] == banks[1] && banks[0] == banks[2]) {
          attrs.set("timing_delay_invariant", builder.getUnitAttr());
          return;
        }
        SmallVector<int64_t, 36> corners;
        for (const auto &bank : banks)
          llvm::append_range(corners, bank);
        attrs.set("timing_delay_corners_fs",
                  builder.getDenseI64ArrayAttr(corners));
      };

  /// The delays without SDF. Returns whether they are known.
  auto freezeDeclared = [&](NamedAttrList &attrs) {
    attrs.set("timing_delay_count", builder.getI64IntegerAttr(authored.size()));
    std::array<SmallVector<int64_t, 12>, 3> banks;
    banks[active] = declaredDelays(active);
    if (banks[active].empty())
      return false;
    if (disabled)
      llvm::fill(banks[active], int64_t{0});
    attrs.set("timing_delay_fs", builder.getDenseI64ArrayAttr(banks[active]));
    if (disabled || literalDelays) {
      attrs.set("timing_delay_invariant", builder.getUnitAttr());
      return true;
    }
    if (!collectVPIReflection)
      return true;
    for (unsigned corner = 0; corner != 3; ++corner)
      if (corner != active) {
        banks[corner] = declaredDelays(corner);
        if (banks[corner].empty() || !isSDFCornerKnown(corner))
          return true;
      }
    setDelayCorners(attrs, banks);
    return true;
  };

  /// The final delays and pulse limits after SDF.
  auto freezeAnnotated = [&](NamedAttrList &attrs, size_t pair) {
    std::array<sdf::AnnotatedTiming, 3> timings;
    for (unsigned corner = 0; corner != 3; ++corner)
      if (const auto *timing = annotatedPathTiming(node, pair, corner))
        timings[corner] = *timing;
      else if (corner == active || collectVPIReflection)
        timings[corner] = authoredPathTiming(node, pulse, corner);
    const sdf::AnnotatedTiming &timing = timings[active];
    if (!timing.isKnown()) {
      if (annotatedPathTiming(node, pair, active)) {
        emitError(sourceLocation(node.location))
            << "SDF annotation of a module path requires constant delays";
        sawInvalidNode = true;
      }
      return false;
    }
    const size_t arity = compactArity({&timing});
    auto setBank = [&](StringRef name, const sdf::AnnotatedTiming::Bank &bank) {
      attrs.set(name, builder.getDenseI64ArrayAttr(
                          ArrayRef<int64_t>(bank).take_front(arity)));
    };
    attrs.set("timing_delay_count", builder.getI64IntegerAttr(arity));
    setBank("timing_delay_fs", timing.delays);
    setBank("timing_reject_fs", timing.reject);
    setBank("timing_error_fs", timing.error);
    if (!collectVPIReflection)
      return true;
    using Bank = sdf::AnnotatedTiming::Bank;
    auto known = [&](Bank sdf::AnnotatedTiming::*bank) {
      return llvm::all_of(llvm::seq(3u), [&](unsigned corner) {
        return isSDFCornerKnown(corner) &&
               !llvm::is_contained(timings[corner].*bank,
                                   sdf::AnnotatedTiming::unknown);
      });
    };
    if (!known(&sdf::AnnotatedTiming::delays))
      return true;
    const bool limitsKnown = known(&sdf::AnnotatedTiming::reject) &&
                             known(&sdf::AnnotatedTiming::error);
    const size_t cornerArity =
        compactArity({&timings[0], &timings[1], &timings[2]}) <= arity ? arity
                                                                       : 12;
    auto select = [&](Bank sdf::AnnotatedTiming::*bank) {
      std::array<SmallVector<int64_t, 12>, 3> banks;
      for (unsigned corner = 0; corner != 3; ++corner)
        llvm::append_range(
            banks[corner],
            ArrayRef(timings[corner].*bank).take_front(cornerArity));
      return banks;
    };
    setDelayCorners(attrs, select(&sdf::AnnotatedTiming::delays));
    if (limitsKnown)
      for (auto [name, bank] : {std::pair("timing_reject_corners_fs",
                                          &sdf::AnnotatedTiming::reject),
                                std::pair("timing_error_corners_fs",
                                          &sdf::AnnotatedTiming::error)}) {
        SmallVector<int64_t, 36> corners;
        for (const auto &values : select(bank))
          llvm::append_range(corners, values);
        attrs.set(name, builder.getDenseI64ArrayAttr(corners));
      }
    return true;
  };

  auto freeze = [&](NamedAttrList &attrs, size_t pair) {
    const bool staticDelays = isAnnotated(pair) ? freezeAnnotated(attrs, pair)
                                                : freezeDeclared(attrs);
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
        shapeSupported && staticDelays &&
        (!edgeSource || !node.isStateDependent || node.getConditionExpr()) &&
        (edgeSource || (node.edgePolarity == TimingPath::Polarity::Unknown &&
                        node.edgeIdentifier == slang::ast::EdgeKind::None));
    if (supportedCandidate)
      attrs.set("talos.simple_timing_path", builder.getUnitAttr());
  };
  freeze(attrs, 0);
  // Retain the authored first pair for PATHPULSE$ (30.7.1). The executable
  // rules below have independent delay and pulse banks (30.4.6).
  if (outputs.size() > 1 ||
      (inputs.size() > 1 &&
       llvm::any_of(llvm::seq(inputs.size()), isAnnotated))) {
    SmallVector<Attribute> pairs;
    for (unsigned j = 0; j < outputs.size(); ++j)
      for (unsigned i = 0; i < inputs.size(); ++i) {
        NamedAttrList pair;
        freeze(pair, j * inputs.size() + i);
        pair.set("input", inputTerminals[i]);
        pair.set("output", outputTerminals[j]);
        pairs.push_back(pair.getDictionary(builder.getContext()));
      }
    attrs.set("timing_port_pairs", builder.getArrayAttr(pairs));
  }
}

void SlangASTImporter::addSystemTimingCheckAttributes(
    const slang::ast::SystemTimingCheckSymbol &node, NamedAttrList &attrs) {
  auto arguments = node.getArguments();
  attrs.set("timing_check_kind", builder.getI32IntegerAttr(static_cast<int32_t>(
                                     node.timingCheckKind)));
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
                          unitFs >= precisionFs && unitFs % precisionFs == 0;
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
  auto roundLimit = [&](const slang::ConstantValue &value) {
    return timeFemtoseconds(value, scale, /*isPathDelay=*/false);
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
    if (const auto *unary = expression->as_if<slang::ast::UnaryExpression>()) {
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
    int32_t effectiveEdge = static_cast<int32_t>(convertEnum(argument.edge));
    if (!argument.edgeDescriptors.empty()) {
      // IEEE 1800-2017 31.5 treats Z as X in transition descriptors.
      // Canonical sets keep their standard-edge spelling; proper subsets
      // freeze their six classes into the existing clock-entry edge word.
      effectiveEdge = descriptorMask == 0x23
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
  const sdf::AnnotatedCheck *annotated = annotatedCheck(node, active);
  if (annotated)
    for (size_t slot = 0; slot != selectedTimes.size(); ++slot)
      if (timeExpressions[slot])
        selectedTimes[slot] = (*annotated)[slot];
  auto completeTimes = [&](const TimeFields &times) {
    for (size_t slot = 0; slot != std::min(arguments.size(), times.size());
         ++slot)
      if (isTime[slot] && !times[slot])
        return false;
    return true;
  };
  bool staticTimes = knownScale && completeTimes(selectedTimes);
  if (!staticTimes && annotated) {
    emitError(sourceLocation(node.location))
        << "SDF annotation of a timing check requires constant effective "
           "limits";
    sawInvalidNode = true;
  }
  SmallVector<int64_t> timeFs(arguments.size(), 0);
  for (size_t slot = 0; slot != std::min(timeFs.size(), selectedTimes.size());
       ++slot)
    timeFs[slot] = selectedTimes[slot].value_or(0);

  if (collectVPIReflection) {
    // Role-based conditions can change the executable event ABI below.
    // VPI represents each authored &&& expression on its original term.
    attrs.set("vpi_timing_check_conditions",
              builder.getDenseI64ArrayAttr(conditionChildren));
    attrs.set("vpi_timing_check_selected_phase",
              builder.getI32IntegerAttr(active));
    if (staticTimes) {
      SmallVector<int64_t, 7> corners{static_cast<int64_t>(active)};
      bool exact = true;
      for (unsigned corner = 0; corner != 3 && exact; ++corner) {
        TimeFields values = selectedTimes;
        if (corner != active) {
          const sdf::AnnotatedCheck *other = annotatedCheck(node, corner);
          for (auto [slot, expression] : llvm::enumerate(timeExpressions))
            if (expression)
              values[slot] =
                  other ? (*other)[slot]
                        : roundLimit(evaluateTiming(*expression, node, corner,
                                                    /*selfDetermined=*/true));
          exact = isSDFCornerKnown(corner) && completeTimes(values);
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
    bool setupHold =
        node.timingCheckKind == slang::ast::SystemTimingCheckKind::SetupHold;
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
  attrs.set("timing_check_arg_is_time", builder.getDenseI64ArrayAttr(isTime));
  if (staticTimes)
    attrs.set("timing_check_arg_time_fs", builder.getDenseI64ArrayAttr(timeFs));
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
  bool representableEvents = hasRequiredArguments && effectiveEdges[0] >= 0 &&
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
      (effectiveEdges[0] == static_cast<int32_t>(slangir::EdgeKind::PosEdge) ||
       effectiveEdges[0] == static_cast<int32_t>(slangir::EdgeKind::NegEdge) ||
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
      negativeCombined && combinedWindow > static_cast<__int128>(precisionFs);
  if (negativeCombined)
    attrs.set("talos.negative_timing_check", builder.getUnitAttr());
  if (negativeCombined && !validNegativeWindow)
    attrs.set("talos.invalid_negative_timing_window", builder.getUnitAttr());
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
      staticTimes && (noChange || nonnegativeTimes || validNegativeWindow) &&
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
      attrs.set("timing_check_event_based", builder.getBoolAttr(*eventBased));
      attrs.set("timing_check_remain_active",
                builder.getBoolAttr(*remainActive));
    }
  }
}

void SlangASTImporter::addPulseStyleAttributes(
    const slang::ast::PulseStyleSymbol &node, NamedAttrList &attrs) {
  attrs.set("pulse_style_kind", builder.getI32IntegerAttr(
                                    static_cast<int32_t>(node.pulseStyleKind)));
  SmallVector<Attribute> terminals;
  slang::ast::EvalContext evalContext(node);
  for (const slang::ast::Expression *expression : node.getTerminals()) {
    if (!expression || !expression->type)
      continue;
    const slang::ast::Symbol *symbol = expression->getSymbolReference();
    const auto *value =
        symbol ? symbol->template as_if<slang::ast::ValueSymbol>() : nullptr;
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

} // namespace talos::frontend
