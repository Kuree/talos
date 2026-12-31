//===- FrontendSDF.cpp - Importer SDF annotation --------------------------===//
//
// Lists the objects that SDF can annotate (talos/Runtime/SDFTable.h) from the
// elaborated design, and applies the $sdf_annotate calls at the start of the
// simulation (talos/Runtime/SDFAnnotator.h). The import then reads the final
// delays, limits and specparams. The same list goes to the runtime for calls
// during simulation.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

using namespace mlir;

namespace talos::frontend {

namespace {

using namespace slang::ast;

/// Calls `visit` with each specparam that `node` names, also in the functions
/// that it calls.
template <typename Node, typename Visit>
void forEachSpecparam(const Node &node, Visit visit) {
  struct Finder : ASTVisitor<Finder, VisitFlags::AllGood> {
    Visit &callback;
    llvm::SmallPtrSet<const SubroutineSymbol *, 4> calls;
    explicit Finder(Visit &callback) : callback(callback) {}
    void handle(const NamedValueExpression &value) { found(value.symbol); }
    void handle(const HierarchicalValueExpression &value) {
      found(value.symbol);
    }
    void handle(const CallExpression &call) {
      this->visitDefault(call);
      if (const auto *callee =
              std::get_if<const SubroutineSymbol *>(&call.subroutine))
        if (calls.insert(*callee).second)
          (*callee)->getBody().visit(*this);
    }
    void found(const Symbol &symbol) {
      if (const auto *parameter = symbol.as_if<SpecparamSymbol>())
        callback(*parameter);
    }
  } finder(visit);
  node.visit(finder);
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
  case BinaryOperator::LogicalImplication:
    return "->";
  case BinaryOperator::LogicalEquivalence:
    return "<->";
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
  case UnaryOperator::BitwiseAnd:
    return "&";
  case UnaryOperator::BitwiseOr:
    return "|";
  case UnaryOperator::BitwiseXor:
    return "^";
  case UnaryOperator::BitwiseNand:
    return "~&";
  case UnaryOperator::BitwiseNor:
    return "~|";
  case UnaryOperator::BitwiseXnor:
    return "~^";
  default:
    return {};
  }
}

/// The specparams with a use other than the delay of a module path or another
/// specparam. The compiled design has their values there.
llvm::DenseSet<const SpecparamSymbol *>
findFixedSpecparams(const RootSymbol &root) {
  struct Uses : ASTVisitor<Uses, VisitFlags::AllGood> {
    llvm::function_ref<void(const SpecparamSymbol &)> fixed;
    Uses(llvm::function_ref<void(const SpecparamSymbol &)> fixed)
        : fixed(fixed) {}
    // The table has the delays of a path and the initializer of a specparam.
    void handle(const TimingPathSymbol &node) {
      if (const Expression *condition = node.getConditionExpr())
        condition->visit(*this);
    }
    void handle(const SpecparamSymbol &) {}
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
  llvm::DenseSet<const SpecparamSymbol *> result;
  auto insert = [&](const SpecparamSymbol &parameter) {
    result.insert(&parameter);
  };
  Uses uses(insert);
  root.visit(uses);
  return result;
}

uint32_t transitionsOf(const SystemTimingCheckSymbol::Arg &argument) {
  // 01, 0x, 10, 1x, x0 and x1, with z as x (31.5).
  if (argument.edgeDescriptors.empty())
    return argument.edge == EdgeKind::PosEdge     ? 0x23
           : argument.edge == EdgeKind::NegEdge   ? 0x1c
           : argument.edge == EdgeKind::BothEdges ? 0x3f
                                                  : 0;
  uint32_t result = 0;
  for (const auto &descriptor : argument.edgeDescriptors) {
    const char from = descriptor[0], to = descriptor[1];
    if (from == '0')
      result |= to == '1' ? 0x01 : 0x02;
    else if (from == '1')
      result |= to == '0' ? 0x04 : 0x08;
    else
      result |= to == '0' ? 0x10 : to == '1' ? 0x20 : 0;
  }
  return result;
}

sdf::Table::Check::Kind convertKind(SystemTimingCheckKind kind) {
  using To = sdf::Table::Check::Kind;
  switch (kind) {
  case SystemTimingCheckKind::Setup:
    return To::Setup;
  case SystemTimingCheckKind::Hold:
    return To::Hold;
  case SystemTimingCheckKind::SetupHold:
    return To::SetupHold;
  case SystemTimingCheckKind::Recovery:
    return To::Recovery;
  case SystemTimingCheckKind::Removal:
    return To::Removal;
  case SystemTimingCheckKind::RecRem:
    return To::RecRem;
  case SystemTimingCheckKind::Skew:
    return To::Skew;
  case SystemTimingCheckKind::TimeSkew:
    return To::TimeSkew;
  case SystemTimingCheckKind::FullSkew:
    return To::FullSkew;
  case SystemTimingCheckKind::Width:
    return To::Width;
  case SystemTimingCheckKind::Period:
    return To::Period;
  case SystemTimingCheckKind::NoChange:
    return To::NoChange;
  default:
    return To::Other;
  }
}

/// The name and select of a terminal in a specify block (30.4.1).
sdf::Table::Terminal describeTerminal(const Symbol &owner,
                                      const Expression *expression) {
  const Symbol *symbol =
      expression ? expression->getSymbolReference() : nullptr;
  if (!symbol)
    return {};
  sdf::Table::Terminal result{std::string(symbol->name), ""};
  EvalContext context(owner);
  auto number = [&](const Expression &index) -> std::string {
    slang::ConstantValue value = index.eval(context);
    auto integer = value.isInteger() ? value.integer().as<int64_t>()
                                     : std::optional<int64_t>();
    return integer ? std::to_string(*integer) : "?";
  };
  if (const auto *select = expression->as_if<ElementSelectExpression>()) {
    result.select = "[" + number(select->selector()) + "]";
  } else if (const auto *range = expression->as_if<RangeSelectExpression>()) {
    result.select =
        "[" + number(range->left()) + ":" + number(range->right()) + "]";
  }
  return result;
}

} // namespace

std::optional<sdf::LabelValue> toLabelValue(const slang::ConstantValue &value) {
  if (value.isReal())
    return sdf::LabelValue::makeReal(value.real());
  if (value.isShortReal())
    return sdf::LabelValue::makeReal(float(value.shortReal()), true);
  if (!value.isInteger() || value.integer().hasUnknown() ||
      value.integer().getBitWidth() > sdf::LabelValue::maxWidth)
    return std::nullopt;
  const slang::SVInt &integer = value.integer();
  const uint64_t *words = integer.getRawPtr();
  return sdf::LabelValue::makeInteger({words, words + integer.getNumWords()},
                                      integer.getBitWidth(),
                                      integer.isSigned());
}

static slang::ConstantValue toConstant(const sdf::LabelValue &value) {
  if (value.isShortReal())
    return slang::shortreal_t(static_cast<float>(value.toReal()));
  if (value.isReal())
    return slang::real_t(value.toReal());
  slang::SVInt result(value.width(), uint64_t{0}, value.isSigned());
  for (unsigned bit = 0; bit != value.width(); ++bit)
    if (value.bit(bit))
      result.set(static_cast<int32_t>(bit), static_cast<int32_t>(bit),
                 slang::SVInt(1, 1, false));
  return result;
}

static std::optional<sdf::LabelValue> evaluateConstant(StringRef text) {
  return sdf::LabelExpression::evaluate(
      text.str(), [](uint32_t) { return std::optional<sdf::LabelValue>(); });
}

struct SlangASTImporter::SDFDesign {
  struct PathRow {
    const TimingPathSymbol *path;
    const SpecparamSymbol *pulse;
  };

  sdf::Table table;
  std::vector<PathRow> paths;
  std::vector<const PortSymbol *> ports;
  std::vector<const PrimitiveInstanceSymbol *> gates;
  struct Slice {
    uint32_t row, low, width;
  };
  llvm::DenseMap<uint32_t, SmallVector<Slice>> slices;
  void partition(uint32_t row, const std::set<std::string> &selects);
  std::vector<const SpecparamSymbol *> specparams;
  std::vector<const SystemTimingCheckSymbol *> checks;
  /// The first row of each symbol.
  llvm::DenseMap<const Symbol *, uint32_t> rows;
  llvm::DenseMap<const CallExpression *, uint32_t> lateCalls;
  llvm::DenseMap<const CallExpression *, std::string> logs;
  /// What the calls at the start change at each corner of min:typ:max. Only VPI
  /// needs the corners that are not selected.
  std::array<std::optional<sdf::AnnotationState>, 3> states;
  /// The declared values of the specparams at each corner.
  std::array<std::vector<std::optional<sdf::LabelValue>>, 3> values;
  /// The table as text, for the preparation of the design.
  std::string text;

  std::optional<uint32_t> rowOf(const Symbol &symbol) const {
    auto found = rows.find(&symbol);
    return found == rows.end() ? std::nullopt : std::optional(found->second);
  }
};

/// Partition only at the boundaries named in SDF. Overlapping selections
/// and whole-port delays then update the same rows in file order (32.5).
void SlangASTImporter::SDFDesign::partition(
    uint32_t row, const std::set<std::string> &selects) {
  const auto &type = ports[row]->getType();
  const auto range = type.getFixedRange();
  const uint32_t width = type.getBitWidth();
  const uint32_t stride = width / range.width();
  std::set<uint32_t> boundaries{0, width};
  std::map<std::string, std::pair<uint32_t, uint32_t>> spans;
  for (StringRef select : selects) {
    auto [a, b] = select.drop_front().drop_back().split(':');
    int32_t left, right;
    if (a.getAsInteger(10, left) ||
        (b.empty() ? a : b).getAsInteger(10, right) ||
        !range.containsPoint(left) || !range.containsPoint(right))
      continue;
    uint32_t low = range.translateIndex(right) * stride;
    uint32_t high = (range.translateIndex(left) + 1) * stride;
    if (low >= high)
      continue;
    boundaries.insert(low);
    boundaries.insert(high);
    spans[select.str()] = {low, high};
  }
  if (spans.empty())
    return;
  spans[""] = {0, width};
  auto &pieces = slices[row];
  std::map<uint32_t, uint32_t> rows;
  uint32_t low = 0;
  for (uint32_t high : boundaries) {
    uint32_t next = table.ports.size();
    if (high) {
      pieces.push_back({next, low, high - low});
      // Only timing and registrations belong to the piece. The parent
      // retains the external name and the connection to its sources.
      auto &piece = table.ports.emplace_back();
      piece.instance = table.ports[row].instance;
      low = high;
    }
    rows[high] = table.ports.size();
  }
  for (auto &[name, span] : spans)
    table.selections.push_back(
        {row, name, rows.at(span.first), rows.at(span.second) - 1});
}

std::string SlangASTImporter::encodeLabel(const Expression &expression,
                                          const Symbol &owner, unsigned corner,
                                          bool selfDetermined) {
  SmallVector<uint32_t> names;
  forEachSpecparam(expression, [&](const SpecparamSymbol &parameter) {
    if (auto row = sdfDesign->rowOf(parameter);
        row && !llvm::is_contained(names, *row))
      names.push_back(*row);
  });
  if (names.empty()) {
    auto value =
        toLabelValue(evaluateTiming(expression, owner, corner, selfDetermined));
    return value ? value->encode() : "x0";
  }
  auto encode = [&](const Expression &operand) {
    return "\n" + encodeLabel(operand, owner, corner);
  };
  const slang::ast::Type &type = *expression.type;
  switch (expression.kind) {
  case ExpressionKind::NamedValue:
  case ExpressionKind::HierarchicalValue:
    return "p" + std::to_string(names[0]);
  case ExpressionKind::MinTypMax: {
    const auto &choice = expression.as<MinTypMaxExpression>();
    const Expression *arms[] = {&choice.min(), &choice.typ(), &choice.max()};
    const Expression &arm =
        corner == minTypMaxPhase() ? choice.selected() : *arms[corner];
    if (selfDetermined || arm.type->isMatching(type))
      return encodeLabel(arm, owner, corner, selfDetermined);
    break;
  }
  case ExpressionKind::Conversion: {
    const auto &conversion = expression.as<ConversionExpression>();
    if (type.isIntegral())
      return (conversion.conversionKind == ConversionKind::Propagated ? "e"
                                                                      : "c") +
             std::to_string(type.getBitWidth()) +
             (type.isSigned() ? ",s" : ",u") + encode(conversion.operand());
    if (type.isFloating())
      return (type.getBitWidth() == 32 ? "cf" : "cr") +
             encode(conversion.operand());
    break;
  }
  case ExpressionKind::UnaryOp: {
    const auto &unary = expression.as<UnaryExpression>();
    if (StringRef op = spelling(unary.op); !op.empty())
      return "u" + op.str() + encode(unary.operand());
    break;
  }
  case ExpressionKind::BinaryOp: {
    const auto &binary = expression.as<BinaryExpression>();
    if (StringRef op = spelling(binary.op); !op.empty())
      return "b" + op.str() + encode(binary.left()) + encode(binary.right());
    break;
  }
  case ExpressionKind::ConditionalOp: {
    const auto &conditional = expression.as<ConditionalExpression>();
    if (conditional.conditions.size() == 1 &&
        !conditional.conditions[0].pattern)
      return "?" + encode(*conditional.conditions[0].expr) +
             encode(conditional.left()) + encode(conditional.right());
    break;
  }
  default:
    break;
  }
  std::string unknown = "x" + std::to_string(names.size());
  for (uint32_t row : names)
    unknown += "\np" + std::to_string(row);
  return unknown;
}

/// Lists the objects without their values.
void SlangASTImporter::buildSDFTable() {
  SDFDesign &design = *sdfDesign;
  sdf::Table &table = design.table;
  table.precisionFs = 1;
  table.rejectPercent = pulseRejectPercent;
  table.errorPercent = pulseErrorPercent;
  const bool late = llvm::any_of(sdfCalls.calls,
                                 [](const SDFCall &call) { return call.late; });
  llvm::DenseSet<const SpecparamSymbol *> fixed;
  if (late)
    fixed = findFixedSpecparams(compilation.getRootNoFinalize());

  struct Objects : ASTVisitor<Objects, VisitFlags::AllGood> {
    SmallVector<const TimingPathSymbol *> paths;
    SmallVector<const PrimitiveInstanceSymbol *> gates;
    void handle(const PrimitiveInstanceSymbol &gate) { gates.push_back(&gate); }
    SmallVector<const SpecparamSymbol *> specparams;
    SmallVector<const SystemTimingCheckSymbol *> checks;
    void handle(const TimingPathSymbol &path) { paths.push_back(&path); }
    void handle(const SystemTimingCheckSymbol &check) {
      checks.push_back(&check);
    }
    void handle(const SpecparamSymbol &specparam) {
      if (!StringRef(specparam.name).starts_with("PATHPULSE$"))
        specparams.push_back(&specparam);
    }
    void handle(const InstanceSymbol &) {}
  };
  for (const InstanceSymbol *instance : sdfCalls.instances) {
    const auto row = static_cast<uint32_t>(table.instances.size());
    const auto scale =
        instance->body.getTimeScale().value_or(slang::TimeScale{});
    design.rows[instance] = row;
    table.instances.push_back(
        {instance->getHierarchicalPath(), std::string(instance->body.name),
         getFemtoseconds(scale.base), getFemtoseconds(scale.precision)});
    Objects objects;
    instance->body.visit(objects);

    for (const SpecparamSymbol *specparam : objects.specparams) {
      design.rows[specparam] = static_cast<uint32_t>(table.specparams.size());
      design.specparams.push_back(specparam);
      sdf::Table::Specparam &entry = table.specparams.emplace_back();
      entry.instance = row;
      entry.name = specparam->name;
      entry.fixed = fixed.contains(specparam);
    }

    for (const TimingPathSymbol *path : objects.paths) {
      auto inputs = path->getInputs();
      auto outputs = path->getOutputs();
      if (inputs.empty() || outputs.empty())
        continue;
      design.rows[path] = static_cast<uint32_t>(table.paths.size());
      sdf::Table::Path entry;
      entry.instance = row;
      entry.edge = path->edgeIdentifier == EdgeKind::PosEdge   ? 1
                   : path->edgeIdentifier == EdgeKind::NegEdge ? 2
                                                               : 0;
      if (const Expression *condition = path->getConditionExpr()) {
        entry.condition = 1;
        entry.guard = getSDFConditionText(*path, *condition);
      } else if (path->isStateDependent) {
        entry.condition = 2;
      }
      const int32_t mode = delayModeOf(*path);
      entry.disabled = mode == 3 || mode == 4 || mode == 5;
      // The first pair of the declaration selects PATHPULSE$ (30.7.1).
      const Symbol *source = inputs[0]->getSymbolReference();
      const Symbol *destination = outputs[0]->getSymbolReference();
      const SpecparamSymbol *pulse =
          source && destination ? findPathPulse(*path, getSymbolPath(*source),
                                                getSymbolPath(*destination))
                                : nullptr;
      entry.ownPulse = pulse != nullptr;
      for (const Expression *output : outputs)
        for (const Expression *input : inputs) {
          entry.input = describeTerminal(*path, input);
          entry.output = describeTerminal(*path, output);
          table.paths.push_back(entry);
          design.paths.push_back({path, pulse});
        }
    }

    for (const SystemTimingCheckSymbol *check : objects.checks) {
      design.rows[check] = static_cast<uint32_t>(table.checks.size());
      design.checks.push_back(check);
      sdf::Table::Check &entry = table.checks.emplace_back();
      entry.instance = row;
      entry.kind = convertKind(check->timingCheckKind);
      auto arguments = check->getArguments();
      auto conditionText = [&](const Expression *condition) {
        return condition ? getSDFConditionText(*check, *condition)
                         : std::string();
      };
      for (const auto &argument :
           arguments.first(std::min<size_t>(arguments.size(), 2)))
        entry.events.push_back({describeTerminal(*check, argument.expr),
                                transitionsOf(argument),
                                conditionText(argument.condition)});
      if (arguments.size() > 5)
        entry.timestamp = conditionText(arguments[5].expr);
      if (arguments.size() > 6)
        entry.timecheck = conditionText(arguments[6].expr);
    }

    // DEVICE without a matching specify path can set the propagation
    // delay of a single-output gate that drives a module output (32.4.1).
    for (const auto *gate : objects.gates) {
      StringRef kind = gate->primitiveType.name;
      auto pins = gate->getPortConnections();
      bool turnOff = kind == "bufif0" || kind == "bufif1" || kind == "notif0" ||
                     kind == "notif1";
      if (pins.empty() ||
          !(turnOff || ((kind == "buf" || kind == "not") && pins.size() == 2) ||
            kind == "and" || kind == "nand" || kind == "or" || kind == "nor" ||
            kind == "xor" || kind == "xnor"))
        continue;
      auto *assignment = pins.front()->as_if<AssignmentExpression>();
      if (!assignment)
        continue;
      const auto *ref = assignment->left()
                            .unwrapImplicitConversions()
                            .as_if<NamedValueExpression>();
      if (!ref)
        continue;
      for (const Symbol *symbol : instance->body.getPortList()) {
        const auto *port = symbol->as_if<PortSymbol>();
        if (!port || port->direction != ArgumentDirection::Out ||
            port->internalSymbol != &ref->symbol)
          continue;
        design.rows[gate] = static_cast<uint32_t>(table.gates.size());
        auto &entry = table.gates.emplace_back();
        entry.instance = row;
        entry.output = port->name;
        entry.turnOff = turnOff;
        design.gates.push_back(gate);
        break;
      }
    }

    for (const Symbol *symbol : instance->body.getPortList()) {
      if (symbol->kind != SymbolKind::Port &&
          symbol->kind != SymbolKind::MultiPort)
        continue;
      sdf::Table::Port &entry = table.ports.emplace_back();
      entry.instance = row;
      entry.name = symbol->name;
      const auto *port = symbol->as_if<PortSymbol>();
      design.ports.push_back(port);
      const PortConnection *connection =
          port ? instance->getPortConnection(*port) : nullptr;
      ArgumentDirection direction =
          port ? port->direction : symbol->as<MultiPortSymbol>().direction;
      bool drivenOnlyByInput = false;
      if (connection && port->isNetPort() &&
          direction != ArgumentDirection::InOut &&
          isPortCoercedToInOut(*instance, *connection, *port,
                               drivenOnlyByInput))
        direction = ArgumentDirection::InOut;
      design.rows[symbol] = static_cast<uint32_t>(table.ports.size() - 1);
      entry.direction =
          direction == ArgumentDirection::In    ? sdf::Table::Port::Input
          : direction == ArgumentDirection::Out ? sdf::Table::Port::Output
                                                : sdf::Table::Port::InOut;
      entry.connected = !port || (connection && connection->getExpression());
      entry.supported = port && port->internalSymbol &&
                        port->getType().isIntegral() &&
                        direction == ArgumentDirection::In;
      // A NETDELAY on a named net reaches every directly connected
      // input port (32.4.4). An expression has no such net name.
      if (entry.supported && entry.connected) {
        const Expression &actual =
            connection->getExpression()->unwrapImplicitConversions();
        auto *ref = actual.as_if<NamedValueExpression>();
        if (ref && ref->symbol.kind == SymbolKind::Net) {
          auto *body = ref->symbol.getParentScope()
                           ->asSymbol()
                           .as_if<InstanceBodySymbol>();
          if (body && body->parentInstance)
            if (auto source = design.rowOf(*body->parentInstance)) {
              auto &net = table.nets.emplace_back();
              net.instance = *source;
              net.port = design.rows.lookup(symbol);
              net.name = ref->symbol.name;
              auto rangeOf = [](const slang::ast::Type &type,
                                sdf::Table::Net::Range &to) {
                const auto range = type.getFixedRange();
                to = {
                    static_cast<uint32_t>(range.left),
                    static_cast<uint32_t>(range.right),
                    static_cast<uint32_t>(type.getBitWidth() / range.width())};
              };
              // A wider port repeats the sign of the net or adds zeros (10.7).
              const uint32_t width = port->getType().getBitWidth();
              if (ref->type->isIntegral())
                rangeOf(*ref->type, net.net);
              rangeOf(port->getType(), net.load);
              net.bits =
                  ref->type->isSigned()
                      ? width
                      : std::min<uint32_t>(width, ref->type->getBitWidth());
            }
        }
      }
    }
  }

  for (const SDFCall &call : sdfCalls.calls) {
    if (!call.late)
      continue;
    design.lateCalls[call.call] = static_cast<uint32_t>(table.calls.size());
    sdf::Table::Call &entry = table.calls.emplace_back();
    entry.scope = design.rows.lookup(call.scope);
    entry.corner = call.corner;
    entry.sourceCorner = call.sourceCorner.value_or(call.corner);
    entry.factor = call.factors[call.corner];
  }
}

std::optional<bool>
SlangASTImporter::sdfOutputCoercion(const PortSymbol &port) const {
  auto row = sdfDesign->rowOf(port);
  if (!row)
    return std::nullopt;
  return sdfDesign->table.ports[*row].direction == sdf::Table::Port::InOut;
}

/// Fills in the values and expressions of `table` at a corner of min:typ:max.
void SlangASTImporter::addSDFExpressions(sdf::Table &table, unsigned corner) {
  const SDFDesign &design = *sdfDesign;
  auto parameter = [&](uint32_t row) {
    return evaluateConstant(table.specparams[row].value);
  };
  // Expressions that this evaluator computes in another way than Slang would
  // give wrong delays after a LABEL. Such a value counts as unknown.
  auto encode = [&](const Expression &expression, const Symbol &owner,
                    bool selfDetermined) {
    std::string text = encodeLabel(expression, owner, corner, selfDetermined);
    auto expected =
        toLabelValue(evaluateTiming(expression, owner, corner, selfDetermined));
    if (sdf::LabelExpression::evaluate(text, parameter) == expected)
      return text;
    unsigned count = 0;
    std::string names;
    sdf::LabelExpression::forEachParameter(text, [&](uint32_t row) {
      ++count;
      names += "\np" + std::to_string(row);
    });
    return "x" + std::to_string(count) + names;
  };
  auto namesSpecparam = [](const std::string &text) {
    bool found = false;
    sdf::LabelExpression::forEachParameter(text,
                                           [&](uint32_t) { found = true; });
    return found;
  };

  for (auto [row, specparam] : llvm::enumerate(design.specparams)) {
    sdf::Table::Specparam &entry = table.specparams[row];
    slang::ConstantValue value = specparam->getValue();
    entry.value = entry.type = "x0";
    if (corner != minTypMaxPhase()) {
      const Expression *initializer = specparam->getInitializer();
      value = initializer ? evaluateTiming(*initializer, *specparam, corner)
                          : slang::ConstantValue();
    }
    if (auto known = toLabelValue(value))
      entry.value = entry.type = known->encode();
    else if (value.isInteger() &&
             value.integer().getBitWidth() <= sdf::LabelValue::maxWidth)
      // A LABEL can give a value to a specparam with x or z bits.
      entry.type =
          sdf::LabelValue::makeInteger({}, value.integer().getBitWidth(),
                                       value.integer().isSigned())
              .encode();
  }
  for (auto [row, specparam] : llvm::enumerate(design.specparams))
    if (const Expression *initializer = specparam->getInitializer())
      if (std::string text = encode(*initializer, *specparam, false);
          namesSpecparam(text))
        table.specparams[row].initializer = std::move(text);

  for (size_t row = 0; row != design.paths.size(); ++row) {
    const auto [path, pulse] = design.paths[row];
    sdf::Table::Path &entry = table.paths[row];
    if (row && design.paths[row - 1].path == path) {
      entry.delays = table.paths[row - 1].delays;
      entry.pulse = table.paths[row - 1].pulse;
      continue;
    }
    if (table.specparams.empty())
      continue;
    for (const Expression *delay : path->getDelays())
      entry.delays.push_back(encode(*delay, *path, true));
    if (pulse)
      for (const Expression *limit : pathPulseExpressions(*pulse, corner))
        entry.pulse.push_back(limit ? encode(*limit, *pulse, false) : "x0");
    for (std::vector<std::string> *texts : {&entry.delays, &entry.pulse})
      if (llvm::none_of(*texts, namesSpecparam))
        texts->clear();
  }
  for (auto [row, check] : llvm::enumerate(design.checks))
    for (auto [slot, argument] : llvm::enumerate(check->getArguments()))
      if (slot && slot < table.checks[row].limits.size() && argument.expr)
        if (std::string text = encode(*argument.expr, *check, true);
            namesSpecparam(text))
          table.checks[row].limits[slot] = std::move(text);
}

bool SlangASTImporter::annotateSDF(const SDFResourceLimits &limits) {
  if (sdfCalls.calls.empty())
    return true;
  sdfDesign = std::make_shared<SDFDesign>();
  SDFDesign &design = *sdfDesign;
  buildSDFTable();

  /// The authored values, and the messages of the compiler.
  struct Host final : sdf::Annotator::Host {
    SlangASTImporter &importer;
    unsigned corner;
    /// Empty if the messages are not for the user.
    std::string file;
    Host(SlangASTImporter &importer, unsigned corner)
        : importer(importer), corner(corner) {}

    void report(sdf::AnnotationSeverity severity, sdf::Position at,
                const std::string &message) override {
      if (!file.empty())
        llvm::errs() << file << ':' << at.line << ':' << at.column << ": "
                     << (severity == sdf::AnnotationSeverity::Warning
                             ? "warning: "
                             : "error: ")
                     << message << '\n';
    }
    sdf::AnnotatedTiming pathTiming(uint32_t row) override {
      const auto [path, pulse] = importer.sdfDesign->paths[row];
      return importer.authoredPathTiming(*path, pulse, corner);
    }
    sdf::AnnotatedTiming portTiming(uint32_t) override { return {}; }
    std::optional<sdf::AnnotatedTiming::Bank>
    gateTiming(uint32_t row) override {
      const auto &gate = *importer.sdfDesign->gates[row];
      NamedAttrList attrs;
      if (!importer.addStaticPropagationDelay(attrs, gate.getDelay(), gate,
                                              /*reflectPrimitive=*/false,
                                              corner))
        return std::nullopt;
      sdf::AnnotatedTiming::Bank result{};
      if (auto delay =
              dyn_cast_or_null<DenseI64ArrayAttr>(attrs.get("delay_fs"))) {
        result[0] = delay[0];
        result[1] = delay.size() < 2 ? delay[0] : delay[1];
        result[2] =
            delay.size() < 3 ? std::min(result[0], result[1]) : delay[2];
      }
      return result;
    }
    bool updateGate(uint32_t row, const std::set<uint32_t> &changed,
                    sdf::AnnotatedTiming::Bank &times) override {
      auto isChanged = [&](const Expression &delay) {
        bool found = false;
        forEachSpecparam(delay, [&](const SpecparamSymbol &specparam) {
          auto parameter = importer.sdfDesign->rowOf(specparam);
          found |= parameter && changed.count(*parameter);
        });
        return found;
      };
      const TimingControl *control = importer.sdfDesign->gates[row]->getDelay();
      std::array<const Expression *, 3> delays{};
      if (auto *delay = control ? control->as_if<DelayControl>() : nullptr)
        delays = {&delay->expr};
      else if (auto *delay =
                   control ? control->as_if<Delay3Control>() : nullptr)
        delays = {&delay->expr1, delay->expr2, delay->expr3};
      std::optional<sdf::AnnotatedTiming::Bank> present;
      for (size_t i = 0; i != delays.size(); ++i) {
        // One value holds for all transitions, and the lower of two for a
        // change to z (28.16).
        const Expression *delay = delays[i] ? delays[i] : delays[0];
        if (!delays[i] && delays[1]) {
          if (present)
            times[i] = std::min(times[0], times[1]);
          continue;
        }
        if (!delay || !isChanged(*delay))
          continue;
        if (!present && !(present = gateTiming(row))) {
          times.fill(sdf::AnnotatedTiming::unknown);
          return false;
        }
        times[i] = (*present)[i];
      }
      return true;
    }
    sdf::AnnotatedCheck checkTimes(uint32_t row) override {
      const SystemTimingCheckSymbol &check = *importer.sdfDesign->checks[row];
      const auto scale =
          check.getParentScope()->getTimeScale().value_or(slang::TimeScale{});
      sdf::AnnotatedCheck result;
      for (auto [slot, argument] : llvm::enumerate(check.getArguments()))
        if (slot && slot < result.size() && argument.expr)
          result[slot] = timeFemtoseconds(
              importer.evaluateTiming(*argument.expr, check, corner,
                                      /*selfDetermined=*/true),
              scale, /*isPathDelay=*/false);
      return result;
    }
  };

  SDFFileCache files(limits, sourceManager);
  const unsigned active = minTypMaxPhase();
  // Find the ranges before applying any whole-port or selected values.
  // Files without selects need no extra matching.
  std::map<uint32_t, std::set<std::string>> selections;
  std::optional<sdf::AnnotationIndex> selectionIndex;
  Host silent(*this, active);
  for (const SDFCall &call : sdfCalls.calls) {
    if (call.filename.empty())
      continue;
    auto file = files.read(call);
    if (!file && !call.late)
      return false;
    if (!file || !llvm::any_of(file->cells, [](const auto &cell) {
          return llvm::any_of(cell.records, [](const auto &record) {
            return record.isLoad() && !record.output->select.empty();
          });
        }))
      continue;
    if (!selectionIndex)
      selectionIndex.emplace(design.table);
    sdf::AnnotationState unused;
    sdf::Annotator annotator(
        *selectionIndex, unused, silent,
        {limits.maxApplicationWork, limits.maxMatchedUpdates});
    sdf::Annotator::Options options;
    options.call.scope = design.rows.lookup(call.scope);
    options.call.sourceCorner = call.sourceCorner.value_or(call.corner);
    options.collectPorts = true;
    annotator.annotate(*file, options);
    for (const auto &[row, names] : annotator.namedSelections)
      selections[row].insert(names.begin(), names.end());
  }
  selectionIndex.reset();
  for (const auto &[row, names] : selections)
    design.partition(row, names);

  sdf::Table structure;
  if (collectVPIReflection)
    structure = design.table;
  std::optional<sdf::AnnotationIndex> activeIndex;
  for (unsigned offset = 0; offset != (collectVPIReflection ? 3 : 1);
       ++offset) {
    const unsigned corner = (active + offset) % 3;
    sdf::Table alternate;
    if (offset)
      alternate = structure;
    sdf::Table &table = offset ? alternate : design.table;
    addSDFExpressions(table, corner);
    for (const sdf::Table::Specparam &specparam : table.specparams)
      design.values[corner].push_back(evaluateConstant(specparam.value));
    Host host(*this, corner);
    design.states[corner].emplace();
    std::optional<sdf::AnnotationIndex> otherIndex;
    auto &index = (offset ? otherIndex : activeIndex).emplace(table);
    sdf::Annotator annotator(
        index, *design.states[corner], host,
        {limits.maxApplicationWork, limits.maxMatchedUpdates});
    bool good = true;
    for (const SDFCall &call : sdfCalls.calls) {
      if (call.late || !good)
        continue;
      sdf::Annotator::Options options;
      options.call.scope = design.rows.lookup(call.scope);
      options.call.corner = call.followsTool ? corner : call.corner;
      options.call.sourceCorner =
          call.sourceCorner.value_or(options.call.corner);
      options.call.factor = call.factors[options.call.corner];
      options.file = call.filename;
      options.partial = offset != 0;
      if (!offset) {
        host.file = call.filename;
        if (!call.logPath.empty())
          options.log = &design.logs[call.call];
      }
      auto file = files.read(call);
      good = file && annotator.annotate(*file, options);
    }
    if (!good && !offset)
      return false;
    if (!good)
      design.states[corner].reset();
    // Overlapping scopes run exclusively at their procedural sites. Their
    // initial times at each VPI corner are therefore the authored ones.
    if (offset && !table.calls.empty() &&
        (!table.paths.empty() || !table.gates.empty())) {
      auto &other = design.table.corners.emplace_back();
      other.phase = corner;
      other.specparams = std::move(table.specparams);
      for (auto [row, source] : llvm::enumerate(design.paths)) {
        auto &entry = other.paths.emplace_back();
        entry.delays = std::move(table.paths[row].delays);
        entry.pulse = std::move(table.paths[row].pulse);
        auto timing = authoredPathTiming(*source.path, source.pulse, corner);
        size_t count = compactArity({&timing});
        for (auto *bank : {&timing.delays, &timing.reject, &timing.error})
          llvm::append_range(entry.banks, ArrayRef(*bank).take_front(count));
      }
      for (const SDFCall &call : sdfCalls.calls) {
        if (!call.late)
          continue;
        auto &site = other.calls.emplace_back();
        site.scope = design.rows.lookup(call.scope);
        site.corner = call.followsTool ? corner : call.corner;
        site.sourceCorner = call.sourceCorner.value_or(site.corner);
        site.factor = call.factors[site.corner];
      }
    }
  }

  // Only the ports with a delay get a net of their own. A file that can be
  // read now shows which ones a call during simulation will delay.
  sdf::Table &table = design.table;
  sdf::AnnotationState &state = *design.states[active];
  for (const auto &[row, timing] : state.ports) {
    table.ports[row].separate = true;
    table.ports[row].limits = timing.limits;
    table.ports[row].delayed =
        llvm::any_of(timing.delays, [](int64_t delay) { return delay != 0; });
  }
  for (const SDFCall &call : sdfCalls.calls) {
    if (!call.late || call.filename.empty())
      continue;
    auto file = files.read(call);
    if (!file)
      continue;
    auto &site = table.calls[design.lateCalls.lookup(call.call)];
    site.knownFile = true;
    sdf::AnnotationState unused;
    sdf::Annotator annotator(
        *activeIndex, unused, silent,
        {limits.maxApplicationWork, limits.maxMatchedUpdates});
    sdf::Annotator::Options options;
    options.site = &site;
    options.file = call.filename;
    options.collectPorts = true;
    annotator.annotate(*file, options);
    site.ports.assign(annotator.namedPorts.begin(), annotator.namedPorts.end());
    for (uint32_t row : annotator.namedPorts)
      table.ports[row].separate = true;
  }

  for (const auto &entry : design.slices) {
    auto &port = table.ports[entry.first];
    for (const auto &part : entry.second) {
      port.separate |= table.ports[part.row].separate;
      port.delayed |= table.ports[part.row].delayed;
    }
  }
  table.loads = state.loads;
  if (table.calls.empty() && table.loads.empty())
    return true;
  if (table.calls.empty()) {
    table.paths.clear();
    table.specparams.clear();
  }
  for (const auto &[row, timing] : state.paths)
    if (row < table.paths.size())
      table.paths[row].limits = timing.limits;
  for (const auto &[row, value] : state.specparams)
    if (row < table.specparams.size() && value)
      table.specparams[row].value = value->encode();
  design.text = table.encode();
  return true;
}

std::optional<slang::ConstantValue>
SlangASTImporter::annotatedSpecparamValue(const SpecparamSymbol &node) const {
  auto row = sdfDesign ? sdfDesign->rowOf(node) : std::nullopt;
  if (!row)
    return std::nullopt;
  const auto &values = sdfDesign->states[minTypMaxPhase()]->specparams;
  auto found = values.find(*row);
  if (found == values.end())
    return std::nullopt;
  return found->second ? toConstant(*found->second) : slang::ConstantValue();
}

std::optional<slang::ConstantValue>
SlangASTImporter::annotatedDelay(const Expression &expression,
                                 const Symbol &owner, unsigned corner) {
  if (!sdfDesign || !sdfDesign->states[corner])
    return std::nullopt;
  const auto &values = sdfDesign->states[corner]->specparams;
  bool annotated = false;
  if (!values.empty())
    forEachSpecparam(expression, [&](const SpecparamSymbol &specparam) {
      auto row = sdfDesign->rowOf(specparam);
      annotated |= row && values.count(*row);
    });
  if (!annotated)
    return std::nullopt;
  auto value = sdf::LabelExpression::evaluate(
      encodeLabel(expression, owner, corner, /*selfDetermined=*/true),
      [&](uint32_t row) {
        auto found = values.find(row);
        return found == values.end() ? sdfDesign->values[corner][row]
                                     : found->second;
      });
  return value ? toConstant(*value) : slang::ConstantValue();
}

bool SlangASTImporter::isSDFCornerKnown(unsigned corner) const {
  return !sdfDesign || sdfDesign->states[corner];
}

const sdf::AnnotatedTiming *
SlangASTImporter::annotatedPathTiming(const TimingPathSymbol &node, size_t pair,
                                      unsigned corner) const {
  auto row = sdfDesign ? sdfDesign->rowOf(node) : std::nullopt;
  if (!row || !sdfDesign->states[corner])
    return nullptr;
  const auto &paths = sdfDesign->states[corner]->paths;
  auto found = paths.find(*row + static_cast<uint32_t>(pair));
  return found == paths.end() ? nullptr : &found->second;
}

const sdf::AnnotatedCheck *
SlangASTImporter::annotatedCheck(const SystemTimingCheckSymbol &node,
                                 unsigned corner) const {
  auto row = sdfDesign ? sdfDesign->rowOf(node) : std::nullopt;
  if (!row || !sdfDesign->states[corner])
    return nullptr;
  const auto &checks = sdfDesign->states[corner]->checks;
  auto found = checks.find(*row);
  return found == checks.end() ? nullptr : &found->second;
}

void SlangASTImporter::applySDFDevice(NamedAttrList &attrs,
                                      const PrimitiveInstanceSymbol &gate) {
  auto row = sdfDesign->rowOf(gate);
  unsigned active = minTypMaxPhase();
  if (!row || !sdfDesign->states[active])
    return;
  if (!sdfDesign->table.calls.empty() && attrs.get("delay_fs"))
    addSDFRow(attrs, gate);
  auto &changes = sdfDesign->states[active]->gates;
  auto found = changes.find(*row);
  if (found == changes.end())
    return;
  size_t count = sdfDesign->table.gates[*row].turnOff ? 3 : 2;
  auto delays =
      builder.getDenseI64ArrayAttr(ArrayRef(found->second).take_front(count));
  attrs.set("delay_fs", delays);
  if (!attrs.get("vpi_primitive_delay_fs"))
    return;
  attrs.set("vpi_primitive_delay_fs", delays);
  attrs.erase("vpi_primitive_delay_banks_fs");
  SmallVector<int64_t> banks{static_cast<int64_t>(active)};
  for (const auto &state : sdfDesign->states) {
    if (!state || !state->gates.count(*row))
      return;
    llvm::append_range(banks,
                       ArrayRef(state->gates.at(*row)).take_front(count));
  }
  attrs.set("vpi_primitive_delay_banks_fs",
            builder.getDenseI64ArrayAttr(banks));
}

void SlangASTImporter::addSDFTable(NamedAttrList &attrs) {
  if (sdfDesign && !sdfDesign->text.empty())
    attrs.set("sdf_table", builder.getStringAttr(sdfDesign->text));
}

void SlangASTImporter::addSDFRow(NamedAttrList &attrs, const Symbol &symbol) {
  if (!sdfDesign || sdfDesign->text.empty())
    return;
  if (auto row = sdfDesign->rowOf(symbol))
    attrs.set("sdf_row", builder.getI32IntegerAttr(*row));
}

void SlangASTImporter::addSDFCall(NamedAttrList &attrs,
                                  const CallExpression &node) {
  auto found = llvm::find_if(
      sdfCalls.calls, [&](const SDFCall &call) { return call.call == &node; });
  if (found == sdfCalls.calls.end())
    return;
  if (found->late) {
    attrs.set("sdf_runtime",
              builder.getDictionaryAttr(
                  {builder.getNamedAttr(
                       "call", builder.getI32IntegerAttr(
                                   sdfDesign->lateCalls.lookup(&node))),
                   builder.getNamedAttr(
                       "log", builder.getStringAttr(found->logPath))}));
    return;
  }
  attrs.set("talos.sdf_compile_time_applied", builder.getUnitAttr());
  if (!found->logPath.empty())
    attrs.set("sdf_log",
              builder.getDictionaryAttr(
                  {builder.getNamedAttr("path",
                                        builder.getStringAttr(found->logPath)),
                   builder.getNamedAttr(
                       "entries",
                       builder.getStringAttr(sdfDesign->logs.lookup(&node)))}));
}

void SlangASTImporter::addInterconnectDelay(NamedAttrList &attrs,
                                            const PortSymbol &port) {
  addSDFRow(attrs, port);
  auto row = sdfDesign ? sdfDesign->rowOf(port) : std::nullopt;
  if (!row || !sdfDesign->table.ports[*row].separate)
    return;
  // The delays, reject limits and error limits of a path that starts at 0.
  const auto &ports = sdfDesign->states[minTypMaxPhase()]->ports;
  SmallVector<int64_t, 36> values;
  auto append = [&](uint32_t index) {
    auto found = ports.find(index);
    if (found == ports.end()) {
      values.append(36, 0);
      return;
    }
    const auto &timing = found->second;
    for (const auto *bank : {&timing.delays, &timing.reject, &timing.error})
      llvm::append_range(values, *bank);
  };
  auto parts = sdfDesign->slices.find(*row);
  if (parts == sdfDesign->slices.end())
    append(*row);
  else
    for (const auto &part : parts->second) {
      values.append({part.row, part.low, part.width});
      append(part.row);
    }
  attrs.set("sdf_interconnect", builder.getDenseI64ArrayAttr(values));
}

} // namespace talos::frontend
