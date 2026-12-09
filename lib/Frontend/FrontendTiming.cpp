//===- FrontendTiming.cpp - Importer specify timing and delays ------------===//
//
// Specify timing: the min:typ:max phase, the delay mode, specparam annotation,
// delays at each corner, ordered path labels, path pulse limits, interconnect,
// primitive and propagation delays, and the SDF path-delay application.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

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
    long double steps = amount * static_cast<long double>(unitFs / precisionFs);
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

} // namespace talos::frontend
