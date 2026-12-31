//===- FrontendTiming.cpp - Importer specify timing and delays ------------===//
//
// Specify timing: the min:typ:max phase, the delay mode, specparam annotation,
// delays at each corner, ordered path labels, path pulse limits, interconnect,
// primitive and propagation delays, the SDF path-delay application, and the
// attributes of module paths, system timing checks and pulse style
// declarations.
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

namespace {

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

} // namespace

std::optional<SmallVector<int64_t, 12>>
applySDFPathDelays(ArrayRef<std::optional<int64_t>> source,
                   ArrayRef<PathAnnotationEvent> events, unsigned corner,
                   unsigned activeCorner,
                   const SDFAnnotationDatabase::DelayAnnotation **overflow) {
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
      if (increment < 0 && uint64_t(value) < decrease) {
        prior = 0; // 30.5.1
        continue;
      }
      if (increment > 0 && value > INT64_MAX - increment) {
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
ArrayAttr buildSDFPulsePlan(Builder &builder,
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

std::optional<slang::ConstantValue> SlangASTImporter::applySpecparamAnnotation(
    const slang::ast::SpecparamSymbol &node, const slang::ConstantValue &base,
    unsigned corner, const PathAnnotation &annotation) {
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

std::optional<slang::ConstantValue> SlangASTImporter::annotatedSpecparamValue(
    const slang::ast::SpecparamSymbol &node) {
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
SlangASTImporter::reevaluateAnnotated(const slang::ast::Expression &expression,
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
    const auto &conversion = expression.as<slang::ast::ConversionExpression>();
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

slang::ConstantValue
SlangASTImporter::evalFrozenDelay(const slang::ast::Expression &expression,
                                  slang::ast::EvalContext &context,
                                  const slang::ast::Symbol &owner) {
  if (!sdfAnnotations.hasSpecparamAnnotations())
    return expression.eval(context);
  if (collectLabelDependencies({&expression}, minTypMaxPhase()).updates.empty())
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

SlangASTImporter::LabelDependencies SlangASTImporter::collectLabelDependencies(
    ArrayRef<const slang::ast::Expression *> expressions, unsigned corner,
    const slang::ast::SpecparamSymbol *root) {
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
    Finder(unsigned corner, unsigned active) : corner(corner), active(active) {}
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

slang::ConstantValue SlangASTImporter::evaluateLabelParameter(
    const slang::ast::SpecparamSymbol &parameter, unsigned corner,
    const LabeledSpecparams &values, bool ignoreOverride) {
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

uint16_t SlangASTImporter::applyOrderedLabel(
    const OrderedLabel &event, const LabelDependencies &dependencies,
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

slang::ConstantValue SlangASTImporter::evaluateOrderedTiming(
    const slang::ast::Expression &expression, const slang::ast::Symbol &owner,
    unsigned corner, const LabeledSpecparams &values, bool selfDetermined,
    bool original) {
  slang::ast::EvalContext context(owner);
  if (original && corner == minTypMaxPhase())
    return expression.eval(context);
  const auto &options = compilation.getOptions();
  DelayCornerEvaluation evaluation(options.maxConstexprSteps,
                                   options.maxConstexprDepth, values);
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
  const LabeledSpecparams original;
  if (corner != minTypMaxPhase() &&
      !(implicit && !implicit->dimensions.empty()) &&
      !hasFixedCallType(bound) &&
      !evaluateOrderedTiming(*bound, node, corner, original))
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
  if (banks ==
      std::array<int64_t, 6>{*reject, *error, *reject, *error, *reject, *error})
    attrs.set("path_pulse_invariant", builder.getUnitAttr());
  else
    attrs.set("path_pulse_corners_fs", builder.getDenseI64ArrayAttr(banks));
}

SlangASTImporter::OrderedPathTiming SlangASTImporter::prepareOrderedPathTiming(
    const slang::ast::TimingPathSymbol &path,
    ArrayRef<const slang::ast::Expression *> delays,
    const slang::ast::SpecparamSymbol *pulse, unsigned corner, uint64_t unitFs,
    uint64_t precisionFs, ArrayRef<PathAnnotationEvent> sdfEvents) {
  const LabeledSpecparams original;
  OrderedPathTiming result;
  result.events.assign(sdfEvents.begin(), sdfEvents.end());
  auto freeze = [&](const slang::ast::Expression &expression,
                    const slang::ast::Symbol &owner,
                    const LabeledSpecparams &labels, bool selfDetermined) {
    return pathDelayFemtoseconds(
        evaluateOrderedTiming(expression, owner, corner, labels, selfDetermined,
                              labels.reevaluated.empty()),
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
    uint16_t affected = applyOrderedLabel(event, dependencies, corner, values);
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
    auto changed =
        timing::expandPathDelays(rawMask.data(), delays.size(), either, either);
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

void SlangASTImporter::addInterconnectDelay(
    NamedAttrList &attrs, const slang::ast::InstanceSymbol &instance,
    const slang::ast::PortSymbol &port,
    slang::ast::ArgumentDirection direction) {
  using slang::ast::ArgumentDirection;
  if (!port.internalSymbol || direction == ArgumentDirection::Out ||
      direction == ArgumentDirection::Ref)
    return;
  const auto *annotations =
      sdfAnnotations.getInterconnectAnnotations(*port.internalSymbol);
  if (!annotations &&
      !sdfAnnotations.isAnnotatedLate(instance, /*interconnect=*/true))
    return;
  if (!port.getType().isIntegral() || direction != ArgumentDirection::In) {
    if (annotations) {
      emitError(sourceLocation(port.location))
          << "an SDF interconnect delay needs an input port of an integral "
             "type";
      sawInvalidNode = true;
    }
    attrs.set("sdf_interconnect_unsupported", builder.getUnitAttr());
    return;
  }
  // The delay is a path with one delay of 0 that annotations change. The
  // sources are in the order of the annotations; an empty one means all.
  SmallVector<PathAnnotationEvent> events;
  SmallVector<Attribute> sources;
  if (annotations)
    for (const PathAnnotation &annotation : *annotations) {
      events.push_back({&annotation, PathAnnotationEvent::Delay, {}});
      sources.push_back(builder.getStringAttr(
          annotation.source ? getSymbolPath(*annotation.source) : ""));
    }
  const std::optional<int64_t> zero = 0;
  const unsigned corner = minTypMaxPhase();
  ArrayAttr plan = buildSDFPulsePlan(builder, zero, events, corner, corner);
  if (!plan) {
    sawInvalidNode = true;
    return;
  }
  attrs.set("sdf_interconnect", plan);
  attrs.set("sdf_interconnect_sources", builder.getArrayAttr(sources));
}

void SlangASTImporter::importPrimitiveDelay(
    const slang::ast::TimingControl *delay, const slang::ast::Symbol &symbol) {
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

bool SlangASTImporter::addStaticPropagationDelay(
    NamedAttrList &attrs, const slang::ast::TimingControl *control,
    const slang::ast::Symbol &contextSymbol, bool reflectPrimitive) {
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

  // Propagation delays on nets, continuous assignments, and primitives are
  // evaluated at run time, not as constant expressions (IEEE 1800-2023 10.3.3,
  // 28.16). Do not freeze a delay that calls a user subroutine, so static
  // functions run or are diagnosed consistently instead of evaluating with
  // fresh elaboration locals.
  auto hasUserSubroutineCall = [](const slang::ast::Expression &expr) {
    struct Visitor
        : slang::ast::ASTVisitor<Visitor, slang::ast::VisitFlags::Expressions> {
      bool found = false;
      void handle(const slang::ast::CallExpression &call) {
        if (std::holds_alternative<const slang::ast::SubroutineSymbol *>(
                call.subroutine)) {
          found = true;
          return;
        }
        visitDefault(call);
      }
    } visitor;
    expr.visit(visitor);
    return visitor.found;
  };
  for (const auto *expression : expressions)
    if (hasUserSubroutineCall(*expression))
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
  slang::ast::EvalContext evalContext(contextSymbol,
                                      slang::ast::EvalFlags::SpecparamsAllowed);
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
      auto delay = freeze(evaluateOrderedTiming(
          *expression, contextSymbol, phase, labels, /*selfDetermined=*/true));
      if (!delay)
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
  if (isLabeledLate(node))
    addLateLabels(attrs, node,
                  findPathPulse(node,
                                cast<StringAttr>(inputPaths.front()).getValue(),
                                output->path));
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
  auto freeze = [&](NamedAttrList &attrs, unsigned in, unsigned out) {
    SmallVector<PathAnnotationEvent, 4> sdfEvents;
    auto collect = [&](const auto *updates, auto kind) {
      if (updates)
        for (const auto &event : *updates)
          if ((event.inputs.empty() || llvm::is_contained(event.inputs, in)) &&
              (event.outputs.empty() || llvm::is_contained(event.outputs, out)))
            sdfEvents.push_back({&event, kind, {}});
    };
    collect(annotations, PathAnnotationEvent::Delay);
    collect(pulses, PathAnnotationEvent::Pulse);
    llvm::stable_sort(sdfEvents, [](const auto &left, const auto &right) {
      return left.annotation->precedes(*right.annotation);
    });
    const slang::ast::SpecparamSymbol *authoredPulse = nullptr;
    if (sdfAnnotations.hasSpecparamAnnotations() && output &&
        !inputPaths.empty())
      authoredPulse = findPathPulse(
          node, cast<StringAttr>(inputPaths.front()).getValue(), output->path);

    const unsigned activeCorner = minTypMaxPhase();
    auto selected =
        prepareOrderedPathTiming(node, expressions, authoredPulse, activeCorner,
                                 unitFs, precisionFs, sdfEvents);
    bool hasDelayUpdates = llvm::any_of(selected.events, [](const auto &event) {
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
        llvm::errs()
            << *overflow->filename << ':' << overflow->line << ':'
            << overflow->column
            << ": error: SDF INCREMENT makes the path delay too large\n";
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

    bool literalDelays = llvm::all_of(expressions, [](const auto *expression) {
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
        candidates[corner] = buildSDFPulsePlan(
            builder, alternate.source, alternate.events, corner, activeCorner);
      }
      if (exact) {
        if (!sameArity)
          for (auto &bank : banks) {
            auto expanded = timing::expandPathDelays(bank.data(), bank.size());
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
            plan = buildSDFPulsePlan(builder, selected.source, selected.events,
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
        shapeSupported && staticDelays &&
        (!edgeSource || !node.isStateDependent || node.getConditionExpr()) &&
        (edgeSource || (node.edgePolarity == TimingPath::Polarity::Unknown &&
                        node.edgeIdentifier == slang::ast::EdgeKind::None)) &&
        (hasDelayUpdates || delays.size() == node.getDelays().size()) &&
        (delays.size() == 1 || delays.size() == 2 || delays.size() == 3 ||
         delays.size() == 6 || delays.size() == 12);
    if (supportedCandidate)
      attrs.set("talos.simple_timing_path", builder.getUnitAttr());
  };
  freeze(attrs, 0, 0);
  // Retain the authored first pair for PATHPULSE$ (30.7.1). The executable
  // rules below have independent delay and pulse banks (30.4.6).
  if (outputs.size() > 1 || (inputs.size() > 1 && (annotations || pulses))) {
    SmallVector<Attribute> pairs;
    for (unsigned j = 0; j < outputs.size(); ++j)
      for (unsigned i = 0; i < inputs.size(); ++i) {
        NamedAttrList pair;
        freeze(pair, i, j);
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
    long double steps = amount * static_cast<long double>(unitFs / precisionFs);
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
        uint16_t affected = applyOrderedLabel(*label++, labels, corner, values);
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
