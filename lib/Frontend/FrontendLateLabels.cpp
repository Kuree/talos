//===- FrontendLateLabels.cpp - Specparams that SDF changes late ----------===//
//
// A LABEL of an $sdf_annotate call that runs during simulation changes a
// specparam and what is computed from it (IEEE 1800-2023 32.4.3). Write the
// expressions of the module path delays and of the specparams for the runtime
// (talos/Runtime/SDFLabel.h), and mark the specparams that have other uses.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

#include <bit>

using namespace mlir;

namespace talos::frontend {

namespace {

using namespace slang::ast;

/// Calls `visit` with each specparam that `node` names.
template <typename Node, typename Visit>
void forEachSpecparam(const Node &node, Visit visit) {
  struct Finder : ASTVisitor<Finder, VisitFlags::AllGood> {
    Visit &callback;
    explicit Finder(Visit &callback) : callback(callback) {}
    void handle(const NamedValueExpression &value) { found(value.symbol); }
    void handle(const HierarchicalValueExpression &value) {
      found(value.symbol);
    }
    void found(const Symbol &symbol) {
      if (const auto *parameter = symbol.as_if<SpecparamSymbol>())
        callback(*parameter);
    }
  } finder(visit);
  node.visit(finder);
}

bool namesSpecparam(const Expression &expression) {
  bool found = false;
  forEachSpecparam(expression, [&](const SpecparamSymbol &) { found = true; });
  return found;
}

std::optional<std::string> labelConstant(const slang::ConstantValue &value) {
  auto real = [](double value) {
    return "r" + std::to_string(std::bit_cast<uint64_t>(value));
  };
  if (value.isReal())
    return real(value.real());
  if (value.isShortReal())
    return real(static_cast<double>(float(value.shortReal())));
  if (!value.isInteger() || value.integer().hasUnknown() ||
      value.integer().getBitWidth() > 64)
    return std::nullopt;
  const slang::SVInt &integer = value.integer();
  auto bits = slang::SVInt(integer.getBitWidth(), integer.getRawPtr()[0], false)
                  .as<uint64_t>();
  if (!bits)
    return std::nullopt;
  return "i" + std::to_string(integer.getBitWidth()) +
         (integer.isSigned() ? ",s," : ",u,") + std::to_string(*bits);
}

StringRef spelling(BinaryOperator op) {
  switch (op) {
  case BinaryOperator::Add:
    return "+";
  case BinaryOperator::Subtract:
    return "-";
  case BinaryOperator::Multiply:
    return "*";
  case BinaryOperator::Divide:
    return "/";
  case BinaryOperator::Mod:
    return "%";
  case BinaryOperator::Power:
    return "**";
  case BinaryOperator::BinaryAnd:
    return "&";
  case BinaryOperator::BinaryOr:
    return "|";
  case BinaryOperator::BinaryXor:
    return "^";
  case BinaryOperator::BinaryXnor:
    return "~^";
  case BinaryOperator::Equality:
  case BinaryOperator::CaseEquality:
    return "==";
  case BinaryOperator::Inequality:
  case BinaryOperator::CaseInequality:
    return "!=";
  case BinaryOperator::GreaterThan:
    return ">";
  case BinaryOperator::GreaterThanEqual:
    return ">=";
  case BinaryOperator::LessThan:
    return "<";
  case BinaryOperator::LessThanEqual:
    return "<=";
  case BinaryOperator::LogicalAnd:
    return "&&";
  case BinaryOperator::LogicalOr:
    return "||";
  case BinaryOperator::LogicalShiftLeft:
  case BinaryOperator::ArithmeticShiftLeft:
    return "<<";
  case BinaryOperator::LogicalShiftRight:
    return ">>";
  case BinaryOperator::ArithmeticShiftRight:
    return ">>>";
  default:
    return {};
  }
}

StringRef spelling(UnaryOperator op) {
  switch (op) {
  case UnaryOperator::Plus:
    return "+";
  case UnaryOperator::Minus:
    return "-";
  case UnaryOperator::BitwiseNot:
    return "~";
  case UnaryOperator::LogicalNot:
    return "!";
  default:
    return {};
  }
}

} // namespace

std::optional<std::string>
SlangASTImporter::encodeLabelExpression(const Expression &expression,
                                        const Symbol &owner) {
  if (!namesSpecparam(expression)) {
    EvalContext context(owner);
    return labelConstant(expression.eval(context));
  }
  auto join = [&](std::initializer_list<const Expression *> operands,
                  const Twine &operation) -> std::optional<std::string> {
    std::string text;
    for (const Expression *operand : operands) {
      auto encoded = encodeLabelExpression(*operand, owner);
      if (!encoded)
        return std::nullopt;
      text += *encoded + "\n";
    }
    return text + operation.str();
  };
  const slang::ast::Type &type = *expression.type;
  if (type.isIntegral() && type.getBitWidth() > 64)
    return std::nullopt;
  switch (expression.kind) {
  case ExpressionKind::NamedValue:
  case ExpressionKind::HierarchicalValue:
    return "p" + getSymbolPath(*expression.getSymbolReference());
  case ExpressionKind::MinTypMax:
    return encodeLabelExpression(
        expression.as<MinTypMaxExpression>().selected(), owner);
  case ExpressionKind::Conversion: {
    const Expression &operand = expression.as<ConversionExpression>().operand();
    if (type.isIntegral())
      return join({&operand}, "c" + Twine(type.getBitWidth()) +
                                  (type.isSigned() ? ",s" : ",u"));
    if (type.isFloating())
      return join({&operand}, type.getBitWidth() == 32 ? "cf" : "cr");
    return std::nullopt;
  }
  case ExpressionKind::UnaryOp: {
    const auto &unary = expression.as<UnaryExpression>();
    StringRef op = spelling(unary.op);
    return op.empty() ? std::nullopt : join({&unary.operand()}, "u" + op);
  }
  case ExpressionKind::BinaryOp: {
    const auto &binary = expression.as<BinaryExpression>();
    StringRef op = spelling(binary.op);
    return op.empty() ? std::nullopt
                      : join({&binary.left(), &binary.right()}, "b" + op);
  }
  case ExpressionKind::ConditionalOp: {
    const auto &conditional = expression.as<ConditionalExpression>();
    if (conditional.conditions.size() != 1 || conditional.conditions[0].pattern)
      return std::nullopt;
    return join({conditional.conditions[0].expr, &conditional.left(),
                 &conditional.right()},
                "?");
  }
  default:
    return std::nullopt;
  }
}

std::optional<ArrayAttr> SlangASTImporter::encodeLabelExpressions(
    ArrayRef<const Expression *> expressions, const Symbol &owner) {
  SmallVector<Attribute> texts;
  for (const Expression *expression : expressions) {
    auto text = expression ? encodeLabelExpression(*expression, owner)
                           : std::nullopt;
    if (!text)
      return std::nullopt;
    texts.push_back(builder.getStringAttr(*text));
  }
  return builder.getArrayAttr(texts);
}

const SlangASTImporter::LateLabels &SlangASTImporter::getLateLabels() {
  if (lateLabels)
    return *lateLabels;
  lateLabels.emplace();
  // Everything that the runtime can't compute again keeps its specparams.
  auto keep = [&](const auto &node) {
    forEachSpecparam(node, [&](const SpecparamSymbol &parameter) {
      lateLabels->fixed.insert(&parameter);
    });
  };
  struct Uses : ASTVisitor<Uses, VisitFlags::AllGood> {
    llvm::function_ref<void(const SpecparamSymbol &)> fixed;
    llvm::function_ref<void(const TimingPathSymbol &)> path;
    llvm::function_ref<void(const SpecparamSymbol &)> declaration;
    Uses(llvm::function_ref<void(const SpecparamSymbol &)> fixed,
         llvm::function_ref<void(const TimingPathSymbol &)> path,
         llvm::function_ref<void(const SpecparamSymbol &)> declaration)
        : fixed(fixed), path(path), declaration(declaration) {}
    void handle(const TimingPathSymbol &node) { path(node); }
    void handle(const SpecparamSymbol &node) { declaration(node); }
    // The visitor leaves out the expressions of these symbols.
    void handle(const PrimitiveInstanceSymbol &node) {
      if (const TimingControl *delay = node.getDelay())
        delay->visit(*this);
      visitDefault(node);
    }
    void handle(const SystemTimingCheckSymbol &node) {
      for (const SystemTimingCheckSymbol::Arg &argument : node.getArguments())
        for (const Expression *expression : {argument.expr, argument.condition})
          if (expression)
            expression->visit(*this);
    }
    void visitSkews(const ClockingSkew &input, const ClockingSkew &output) {
      for (const TimingControl *delay : {input.delay, output.delay})
        if (delay)
          delay->visit(*this);
    }
    void handle(const ClockingBlockSymbol &node) {
      visitSkews(node.getDefaultInputSkew(), node.getDefaultOutputSkew());
      visitDefault(node);
    }
    void handle(const ClockVarSymbol &node) {
      visitSkews(node.inputSkew, node.outputSkew);
      visitDefault(node);
    }
    void handle(const NamedValueExpression &value) { found(value.symbol); }
    void handle(const HierarchicalValueExpression &value) {
      found(value.symbol);
    }
    void found(const Symbol &symbol) {
      if (const auto *parameter = symbol.as_if<SpecparamSymbol>())
        fixed(*parameter);
    }
  };
  auto fixed = [&](const SpecparamSymbol &parameter) {
    lateLabels->fixed.insert(&parameter);
  };
  auto path = [&](const TimingPathSymbol &node) {
    if (const Expression *condition = node.getConditionExpr())
      keep(*condition);
    for (const Expression *delay : node.getDelays())
      if (!encodeLabelExpression(*delay, node))
        keep(*delay);
  };
  auto declaration = [&](const SpecparamSymbol &node) {
    auto [reject, error] = pathPulseExpressions(node, minTypMaxPhase());
    for (const Expression *value : {node.getInitializer(), reject, error})
      if (value && !encodeLabelExpression(*value, node))
        keep(*value);
  };
  Uses uses(fixed, path, declaration);
  compilation.getRootNoFinalize().visit(uses);
  return *lateLabels;
}

bool SlangASTImporter::isLabeledLate(const Symbol &symbol) const {
  if (!sdfAnnotations.hasRuntimeCalls())
    return false;
  const Scope *scope = symbol.getParentScope();
  while (scope) {
    const Symbol &parent = scope->asSymbol();
    if (const auto *body = parent.as_if<InstanceBodySymbol>())
      return body->parentInstance &&
             sdfAnnotations.isAnnotatedLate(*body->parentInstance);
    scope = parent.getParentScope();
  }
  return false;
}

void SlangASTImporter::addLateLabel(NamedAttrList &attrs,
                                    const SpecparamSymbol &node) {
  if (!isLabeledLate(node))
    return;
  auto value =
      labelConstant(annotatedSpecparamValue(node).value_or(node.getValue()));
  if (!value)
    return;
  const auto scale =
      node.getParentScope()->getTimeScale().value_or(slang::TimeScale{});
  const Expression *initializer = node.getInitializer();
  auto text = initializer && namesSpecparam(*initializer)
                  ? encodeLabelExpression(*initializer, node)
                  : std::nullopt;
  attrs.set("sdf_label_value", builder.getStringAttr(*value));
  attrs.set("sdf_label_expression", builder.getStringAttr(text.value_or("")));
  attrs.set("sdf_label_unit_fs",
            builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
  if (getLateLabels().fixed.contains(&node))
    attrs.set("sdf_label_fixed", builder.getUnitAttr());
}

void SlangASTImporter::addLateLabels(NamedAttrList &attrs,
                                     const TimingPathSymbol &node,
                                     const SpecparamSymbol *pulse) {
  auto delays = node.getDelays();
  bool dependent = llvm::any_of(
      delays, [](const Expression *delay) { return namesSpecparam(*delay); });
  // The limits of PATHPULSE$ replace those that follow the delays (30.7.1).
  std::optional<ArrayAttr> limits;
  if (pulse) {
    auto [reject, error] = pathPulseExpressions(*pulse, minTypMaxPhase());
    if (reject && error) {
      dependent |= namesSpecparam(*reject) || namesSpecparam(*error);
      limits = encodeLabelExpressions({reject, error}, *pulse);
    }
  }
  if (!dependent)
    return;
  const auto scale =
      node.getParentScope()->getTimeScale().value_or(slang::TimeScale{});
  auto encoded = encodeLabelExpressions(
      ArrayRef<const Expression *>(delays.data(), delays.size()), node);
  if (!encoded || (pulse && !limits))
    return;
  attrs.set("sdf_label_delays", *encoded);
  if (limits)
    attrs.set("sdf_label_pulse", *limits);
  attrs.set("sdf_label_unit_fs",
            builder.getI64IntegerAttr(getFemtoseconds(scale.base)));
}

} // namespace talos::frontend
