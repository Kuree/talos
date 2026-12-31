//===- FrontendClocking.cpp - Importer clocking and assertion context -----===//
//
// The clocking context of assertions: default disable conditions, procedure
// analysis scopes, contextual and global clocks, and clocking block events,
// skews and variables.
//
//===----------------------------------------------------------------------===//

#include "SlangASTImporter.h"

using namespace mlir;

namespace talos::frontend {

namespace {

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

} // namespace

const slang::ast::Expression *SlangASTImporter::getAssertionDefaultDisable(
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

const slang::ast::Expression *
SlangASTImporter::getInstantiationDefaultDisable() const {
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

const slang::ast::Scope *
SlangASTImporter::getProcedureAnalysisScope(const slang::ast::Symbol &symbol) {
  const auto *scope = symbol.getParentScope();
  // Slang publishes generate members in their containing analyzed scope.
  while (scope &&
         (scope->asSymbol().kind == slang::ast::SymbolKind::GenerateBlock ||
          scope->asSymbol().kind == slang::ast::SymbolKind::GenerateBlockArray))
    scope = scope->asSymbol().getParentScope();
  return scope;
}

const slang::analysis::AnalyzedProcedure *
SlangASTImporter::getAnalyzedProcedure(const slang::ast::Symbol &symbol) {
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

void SlangASTImporter::cacheContextualAssertionClocks(
    const slang::ast::Symbol &symbol) {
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
        sensitivity.kind == slang::analysis::SensitivityList::Kind::Explicit &&
        sensitivity.timingControl &&
        (sensitivity.timingControl == clock ||
         sensitivity.timingControl->isEquivalentTo(*clock)) &&
        semanticClock->isEquivalentTo(*clock))
      proceduralAssertionsStartingOnCurrentClock.insert(*statement);
  }
}

bool SlangASTImporter::matchesExpandedAssertionClock(
    const slang::ast::TimingControl &source,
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

bool SlangASTImporter::hasNamedOutermostProcessScope(
    const slang::ast::Symbol &symbol) {
  const auto *procedure = symbol.as_if<slang::ast::ProceduralBlockSymbol>();
  if (!procedure)
    return false;
  const slang::ast::Statement *body = &procedure->getBody();
  if (const auto *timed = body->as_if<slang::ast::TimedStatement>())
    body = &timed->stmt;
  const auto *block = body->as_if<slang::ast::BlockStatement>();
  return block && block->blockSymbol && !block->blockSymbol->name.empty();
}

bool SlangASTImporter::isStaticTimeZeroEquivalent(
    const slang::ast::Symbol &symbol,
    const slang::ast::ConcurrentAssertionStatement &assertion) {
  const auto *procedure = symbol.as_if<slang::ast::ProceduralBlockSymbol>();
  if (!procedure ||
      procedure->procedureKind != slang::ast::ProceduralBlockKind::Initial ||
      assertion.assertionKind == slang::ast::AssertionKind::Expect)
    return false;

  // A sole assertion reached by an initial process at time zero is equivalent
  // to a static monitor that begins one attempt (IEEE 1800-2023 16.14.6),
  // unless queue-time values must be saved, which the lowering verifies, or a
  // disable names a block around it (16.14.6.4), which Prepare verifies.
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
SlangASTImporter::getDefaultClockingBlock() const {
  const slang::ast::Scope *scope = getCurrentScope();
  if (!scope)
    return nullptr;
  if (const slang::ast::Symbol *clocking =
          compilation.getDefaultClocking(*scope))
    return &clocking->as<slang::ast::ClockingBlockSymbol>();
  // IEEE 1800-2023 14.12: nested modules and interfaces inherit default
  // clocking from their enclosing instance body, while programs do not.
  const slang::ast::InstanceBodySymbol *body = scope->getContainingInstance();
  if (!body || body->getDefinition().definitionKind ==
                   slang::ast::DefinitionKind::Program)
    return nullptr;
  for (const slang::ast::Scope *parent = body->getParentScope(); parent;
       parent = parent->asSymbol().getParentScope())
    if (parent->asSymbol().kind == slang::ast::SymbolKind::InstanceBody)
      if (const slang::ast::Symbol *clocking =
              compilation.getDefaultClocking(*parent))
        return &clocking->as<slang::ast::ClockingBlockSymbol>();
  return nullptr;
}

const slang::ast::TimingControl *
SlangASTImporter::getImplicitSampledFunctionClock(
    const slang::ast::CallExpression &call) {
  if (assertionContextDepth != 0 || !call.isSystemCall())
    return nullptr;
  StringRef name = call.getSubroutineName();
  bool isPast = name == "$past";
  if (!isPast && name != "$rose" && name != "$fell" && name != "$stable" &&
      name != "$changed")
    return nullptr;
  auto arguments = call.arguments();
  size_t clockIndex = isPast ? 3u : 1u;
  if (arguments.size() > clockIndex && arguments[clockIndex] &&
      arguments[clockIndex]->kind != slang::ast::ExpressionKind::EmptyArgument)
    return nullptr;
  // IEEE 1800-2023 16.9.3, 16.14.6.1: an action block of a concurrent
  // assertion resolves an omitted clocking event to the assertion's leading
  // clocking event.
  if (activeAssertionClock && activeAssertionClock->event &&
      !activeAssertionClock->event->bad())
    return activeAssertionClock->event;
  // IEEE 1800-2023 16.9.3, 16.14.6: outside assertions, infer the clock from
  // the enclosing procedure when possible; otherwise use default clocking
  // (14.12). Subroutines and continuous assignments infer no procedural clock
  // and therefore resolve to default clocking.
  if (!currentProcedures.empty())
    if (const slang::analysis::AnalyzedProcedure *procedure =
            getAnalyzedProcedure(*currentProcedures.back()))
      if (const slang::ast::TimingControl *clock =
              procedure->getInferredClock();
          clock && !clock->bad())
        return clock;
  if (const slang::ast::ClockingBlockSymbol *clocking =
          getDefaultClockingBlock()) {
    const slang::ast::TimingControl &event = clocking->getEvent();
    if (!event.bad())
      return &event;
  }
  return nullptr;
}

const slang::ast::ClockingBlockSymbol *
SlangASTImporter::getGlobalClocking(const slang::ast::CallExpression &call) {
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
      std::get_if<slang::ast::CallExpression::SystemCallInfo>(&call.subroutine);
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

const slang::ast::Symbol *
getDirectClockSignal(const slang::ast::Expression &expression) {
  const auto *named = expression.as_if<slang::ast::ValueExpressionBase>();
  return named && named->symbol.kind != slang::ast::SymbolKind::ClockVar
             ? &named->symbol
             : nullptr;
}

/// The outermost packed value that the constant packed selects of `source`
/// select from, and the lowest bit of it that they select.
static std::optional<std::pair<const slang::ast::Expression *, uint64_t>>
getSelectedPackedValue(const slang::ast::Symbol &location,
                       const slang::ast::Expression &source) {
  if (!source.type->isIntegral())
    return std::nullopt;
  slang::ast::EvalContext context(location);
  const slang::ast::Expression *expression = &source;
  uint64_t low = 0;
  while (true) {
    if (expression->as_if<slang::ast::ValueExpressionBase>())
      return std::pair{expression, low};
    const slang::ast::Expression *base = nullptr;
    if (const auto *member =
            expression->as_if<slang::ast::MemberAccessExpression>()) {
      if (member->member.kind != slang::ast::SymbolKind::Field)
        return std::nullopt;
      base = &member->value();
      if (!base->type->isIntegral())
        return std::pair{expression, low};
      low += member->member.as<slang::ast::FieldSymbol>().bitOffset;
    } else {
      if (const auto *element =
              expression->as_if<slang::ast::ElementSelectExpression>())
        base = &element->value();
      else if (const auto *range =
                   expression->as_if<slang::ast::RangeSelectExpression>())
        base = &range->value();
      else
        return std::nullopt;
      if (!base->type->isIntegral())
        return std::pair{expression, low};
      std::optional<slang::ConstantRange> bits =
          expression->evalSelector(context, /*enforceBounds=*/true);
      if (!bits || bits->lower() < 0 ||
          bits->fullWidth() != expression->type->getBitWidth())
        return std::nullopt;
      low += static_cast<uint64_t>(bits->lower());
    }
    expression = base;
  }
}

std::optional<std::pair<const slang::ast::ValueExpressionBase *, uint64_t>>
SlangASTImporter::getConstantPackedBits(const slang::ast::Symbol &location,
                                        const slang::ast::Expression &source) {
  auto selected = getSelectedPackedValue(location, source);
  const auto *named =
      selected ? selected->first->as_if<slang::ast::ValueExpressionBase>()
               : nullptr;
  if (!named)
    return std::nullopt;
  return std::pair{named, selected->second};
}

/// The elements and members that select `source` from an unpacked variable or
/// net, outermost first, and that variable or net.
static const slang::ast::Expression *
getConstantElements(const slang::ast::Symbol &location,
                    const slang::ast::Expression &source,
                    SmallVectorImpl<int64_t> &elements) {
  slang::ast::EvalContext context(location);
  const slang::ast::Expression *expression = &source;
  while (!expression->as_if<slang::ast::ValueExpressionBase>()) {
    if (const auto *member =
            expression->as_if<slang::ast::MemberAccessExpression>()) {
      if (member->member.kind != slang::ast::SymbolKind::Field ||
          !member->value().type->isUnpackedStruct())
        return nullptr;
      elements.push_back(
          member->member.as<slang::ast::FieldSymbol>().fieldIndex);
      expression = &member->value();
      continue;
    }
    const auto *element =
        expression->as_if<slang::ast::ElementSelectExpression>();
    if (!element || !element->value().type->isUnpackedArray() ||
        !element->value().type->hasFixedRange())
      return nullptr;
    slang::ConstantValue index = element->selector().eval(context);
    std::optional<int32_t> position =
        index.isInteger() ? index.integer().as<int32_t>() : std::nullopt;
    slang::ConstantRange range = element->value().type->getFixedRange();
    if (!position || !range.containsPoint(*position))
      return nullptr;
    elements.push_back(std::abs(int64_t(*position) - int64_t(range.left)));
    expression = &element->value();
  }
  std::reverse(elements.begin(), elements.end());
  return expression;
}

namespace {
/// The signal whose edge a skew edge names, with the elements of it and the bit
/// of the element that the clocking event selects.
struct SkewEdgeClock {
  const slang::ast::Symbol *signal = nullptr;
  SmallVector<int64_t> elements;
  std::optional<uint64_t> bit;
};
} // namespace

static SkewEdgeClock
getSkewEdgeClock(const slang::ast::ClockingBlockSymbol &clocking,
                 const slang::ast::Expression &expression) {
  if (const auto *signal = getDirectClockSignal(expression))
    return {signal, {}, std::nullopt};
  auto bits = getSelectedPackedValue(clocking, expression);
  if (!bits)
    return {};
  SkewEdgeClock clock;
  const slang::ast::Expression *named =
      getConstantElements(clocking, *bits->first, clock.elements);
  // A 2-state member of a 4-state structure reads as the conversion of its bits
  // (IEEE 1800-2023 7.2.1), whose edges are not those of the bits.
  if (!named || !getDirectClockSignal(*named) ||
      expression.type->isFourState() != bits->first->type->isFourState())
    return {};
  clock.signal = getDirectClockSignal(*named);
  if (bits->first != &expression)
    clock.bit = bits->second;
  return clock;
}

bool SlangASTImporter::requiresClockingEventMonitor(
    const slang::ast::ClockingBlockSymbol &clocking) const {
  const slang::ast::TimingControl &control = clocking.getEvent();
  if (control.as_if<slang::ast::EventListControl>())
    return true;
  const auto *event = control.as_if<slang::ast::SignalEventControl>();
  if (!event)
    return false;
  bool direct = getDirectClockSignal(event->expr) != nullptr;
  // A named event occurs where it is triggered; the clocking block event it
  // starts is triggered in the Observed region (IEEE 1800-2023 14.10).
  return !direct || event->iffCondition || event->expr.type->isEvent();
}

void SlangASTImporter::addStaticClockingEventDescriptor(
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
      SkewEdgeClock clock = getSkewEdgeClock(clocking, event->expr);
      if (clock.signal) {
        if (!clock.elements.empty())
          attrs.set("clocking_event_raw_elements",
                    builder.getDenseI64ArrayAttr(clock.elements));
        if (clock.bit)
          attrs.set("clocking_event_raw_bit",
                    builder.getI64IntegerAttr(*clock.bit));
        attrs.set("clocking_event_raw_edge",
                  slangir::EdgeKindAttr::get(builder.getContext(),
                                             convertEnum(event->edge)));
        setSymbolReference(attrs, *clock.signal,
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
  const slang::ast::Symbol *clockSymbol = getDirectClockSignal(event->expr);
  if (!clockSymbol)
    return;
  setSymbolReference(attrs, *clockSymbol,
                     builder.getStringAttr("clocking_event_symbol"),
                     builder.getStringAttr("clocking_event_path"));
}

void SlangASTImporter::addVirtualClockingEventDescriptor(
    NamedAttrList &attrs, const slang::ast::ClockingBlockSymbol &clocking) {
  if (requiresClockingEventMonitor(clocking)) {
    if (clocking.getEvent().as_if<slang::ast::EventListControl>())
      attrs.set("virtual_interface_clock_event_list", builder.getUnitAttr());
    attrs.set("virtual_interface_clock_event_monitor", builder.getUnitAttr());
    attrs.set("virtual_interface_clock_event_edge",
              slangir::EdgeKindAttr::get(builder.getContext(),
                                         slangir::EdgeKind::None));
    attrs.set("virtual_interface_clock_member",
              builder.getStringAttr(getInterfaceMemberPath(clocking)));
    if (const auto *event =
            clocking.getEvent().as_if<slang::ast::SignalEventControl>()) {
      SkewEdgeClock clock = getSkewEdgeClock(clocking, event->expr);
      if (clock.signal) {
        if (!clock.elements.empty())
          attrs.set("virtual_interface_clock_raw_elements",
                    builder.getDenseI64ArrayAttr(clock.elements));
        if (clock.bit)
          attrs.set("virtual_interface_clock_raw_bit",
                    builder.getI64IntegerAttr(*clock.bit));
        attrs.set("virtual_interface_clock_raw_event_edge",
                  slangir::EdgeKindAttr::get(builder.getContext(),
                                             convertEnum(event->edge)));
        attrs.set("virtual_interface_clock_raw_member",
                  builder.getStringAttr(getInterfaceMemberPath(*clock.signal)));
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
  const slang::ast::Symbol *clockSymbol = getDirectClockSignal(event->expr);
  if (clockSymbol)
    attrs.set("virtual_interface_clock_member",
              builder.getStringAttr(getInterfaceMemberPath(*clockSymbol)));
  if (event->iffCondition)
    attrs.set("virtual_interface_clock_event_has_iff", builder.getUnitAttr());
}

void SlangASTImporter::addStaticClockingEvent(
    NamedAttrList &attrs, const slang::ast::ClockingBlockSymbol &clocking) {
  attrs.set("clocking_block_event", builder.getUnitAttr());
  addStaticClockingEventDescriptor(attrs, clocking);
}

void SlangASTImporter::addStaticClockingSkew(
    NamedAttrList &attrs, StringRef prefix,
    const slang::ast::ClockingSkew &skew, bool defaultOneStep,
    const slang::ast::ClockVarSymbol &clockVar) {
  attrs.set(
      (prefix + "_edge").str(),
      slangir::EdgeKindAttr::get(builder.getContext(), convertEnum(skew.edge)));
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

void SlangASTImporter::addStaticClockingVariable(
    NamedAttrList &attrs, const slang::ast::ClockVarSymbol &clockVar) {
  attrs.set("clocking_variable", builder.getUnitAttr());
  attrs.set("clocking_access_direction",
            slangir::ArgumentDirectionAttr::get(
                builder.getContext(), convertEnum(clockVar.direction)));
  const slang::ast::Expression *source = clockVar.getInitializer();
  const slang::ast::Symbol *sourceSymbol =
      source ? getDirectClockSignal(*source) : nullptr;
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

} // namespace talos::frontend
