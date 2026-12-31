//===- PrepareObjectWrites.cpp - Writes of external objects --------------===//

#include "PrepareObjectWrites.h"

#include "Detail.h"
#include "PrepareDeclarations.h"
#include "PrepareTopology.h"

#include "mlir/Analysis/DataFlowFramework.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallSet.h"

using namespace mlir;

namespace talos::simlowering {

namespace {

/// Where the value of a handle can come from, as seen by one unit: position
/// zero is the unit's own object, i + 1 the actual of its formal i.
constexpr unsigned kExternalObject = ~0u;
/// What a unit writes, next to the positions of its result and formals.
constexpr unsigned kWrittenObjects = ~0u;

/// The final value of a result or formal of a unit, or the objects it writes.
class HandleAnchor final
    : public GenericLatticeAnchorBase<HandleAnchor,
                                      std::pair<Operation *, unsigned>> {
public:
  using Base::Base;
  Location getLoc() const override { return getValue().first->getLoc(); }
  void print(raw_ostream &os) const override {
    os << "handle " << getValue().second << " of "
       << getValue().first->getName();
  }
};

/// A set of origins. A new object and null have none.
class OriginState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  ChangeResult add(unsigned origin) {
    return origins.insert(origin).second ? ChangeResult::Change
                                         : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    llvm::interleaveComma(origins, os);
  }

  llvm::SmallSet<unsigned, 4> origins;
};

} // namespace

/// Each visit computes the origins of one unit's results, written formals and
/// written objects from its assignments and from the states of its callees.
/// The arguments of each call replace the callee's formals (13.5), so two calls
/// of one function do not mix.
class HandleDataflow final : public DataFlowAnalysis {
public:
  HandleDataflow(DataFlowSolver &solver, const ObjectWrites &facts,
                 const llvm::StringMap<Operation *> &symbols)
      : DataFlowAnalysis(solver), facts(facts), symbols(symbols) {
    registerAnchorKind<HandleAnchor>();
    external.insert(kExternalObject);
  }

  LogicalResult initialize(Operation *) override {
    for (const auto &unit : facts.units)
      visitUnit(unit.first);
    return success();
  }
  LogicalResult visit(ProgramPoint *point) override {
    visitUnit(point->getNextOp());
    return success();
  }

private:
  using Source = ObjectWrites::Source;
  using Origins = llvm::SmallSet<unsigned, 4>;

  void visitUnit(Operation *unit);
  void follow(Operation *unit, SmallVector<Source> pending, Origins &origins);
  void replaceOrigin(Operation *unit, unsigned origin,
                     const ObjectWrites::Call &call,
                     SmallVectorImpl<Source> &pending, Origins &origins);
  void addOwnObject(Operation *unit, Origins &origins);
  const Origins &read(Operation *user, Operation *unit, unsigned position) {
    if (!facts.units.contains(unit))
      return external;
    return getOrCreateFor<OriginState>(
               getProgramPointBefore(user),
               getLatticeAnchor<HandleAnchor>(
                   std::pair<Operation *, unsigned>(unit, position)))
        ->origins;
  }
  void update(Operation *unit, unsigned position, const Origins &origins) {
    auto *state = getOrCreate<OriginState>(getLatticeAnchor<HandleAnchor>(
        std::pair<Operation *, unsigned>(unit, position)));
    ChangeResult changed = ChangeResult::NoChange;
    for (unsigned origin : origins)
      changed |= state->add(origin);
    propagateIfChanged(state, changed);
  }

  const ObjectWrites &facts;
  const llvm::StringMap<Operation *> &symbols;
  Origins external;
};

/// The class whose constructor runs `unit`, which is not a subroutine: an
/// initializer, or the class itself for an implicit constructor.
static semantic::SVClassTypeOp getConstructedClass(Operation *unit) {
  if (auto type = dyn_cast<semantic::SVClassTypeOp>(unit))
    return type;
  return unit->getParentOfType<semantic::SVClassTypeOp>();
}

/// Whether code of `unit` runs for an object.
static bool hasOwnObject(Operation *unit) {
  if (auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(unit))
    return getOwningClass(method) && !method.getIsStatic().value_or(false);
  return getConstructedClass(unit) != nullptr;
}

static std::optional<StringRef> getOwnObjectPath(Operation *unit) {
  if (auto method = dyn_cast<semantic::SVSubroutineSymbolOp>(unit))
    return method.getThisVariablePath();
  auto owner = getConstructedClass(unit);
  return owner ? owner.getThisVariablePath() : std::nullopt;
}

static SmallVector<semantic::SVFormalArgumentSymbolOp>
getFormals(Operation *unit) {
  SmallVector<semantic::SVFormalArgumentSymbolOp> formals;
  if (isa<semantic::SVSubroutineSymbolOp>(unit))
    for (Operation *child : getChildren(unit))
      if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child))
        formals.push_back(formal);
  return formals;
}

/// The expression that an output or inout actual assigns to (13.5.1). Its
/// argument stands for the formal.
static bool isCopiedOut(Operation *value) {
  while (isa_and_nonnull<semantic::SVConversionExpressionOp>(value)) {
    auto children = getChildren(value);
    value = children.empty() ? nullptr : children.back();
  }
  return isa_and_nonnull<semantic::SVEmptyArgumentExpressionOp>(value);
}

void HandleDataflow::addOwnObject(Operation *unit, Origins &origins) {
  origins.insert(hasOwnObject(unit) ? 0 : kExternalObject);
}

/// Adds what `unit` passes for the origin `origin` of the callee.
void HandleDataflow::replaceOrigin(Operation *unit, unsigned origin,
                                   const ObjectWrites::Call &site,
                                   SmallVectorImpl<Source> &pending,
                                   Origins &origins) {
  semantic::SVCallExpressionOp call = site.call;
  if (origin == kExternalObject) {
    origins.insert(kExternalObject);
    return;
  }
  if (!call) {
    // A constructor runs those of its base classes for its own object (8.15).
    if (origin || site.receiver == ObjectWrites::Receiver::Unknown)
      origins.insert(kExternalObject);
    else if (site.receiver == ObjectWrites::Receiver::Own)
      addOwnObject(unit, origins);
    return;
  }
  const bool hasReceiver = call.getHasThisClass();
  if (!origin && !hasReceiver) {
    auto construct =
        dyn_cast<semantic::SVNewClassExpressionOp>(call->getParentOp());
    if (!construct || construct.getIsSuperClass())
      addOwnObject(unit, origins);
    return;
  }
  // The receiver precedes the actuals. Named and defaulted arguments are
  // already in formal order.
  SmallVector<Operation *> actuals = getChildren(call);
  size_t index = origin ? origin - 1 + hasReceiver : 0;
  Operation *actual = index < actuals.size() ? actuals[index] : nullptr;
  if (auto copy =
          dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(actual)) {
    SmallVector<Operation *> children = getChildren(copy);
    if (children.size() == 2 && isCopiedOut(children.back()))
      actual = children.front();
  }
  pending.push_back({actual});
}

static bool isOwnAutomaticVariable(Operation *symbol, Operation *unit) {
  auto var = dyn_cast_or_null<semantic::SVVariableSymbolOp>(symbol);
  return var && var.getLifetime() == semantic::SVVariableLifetime::Automatic &&
         !isStaticReturnVariable(var) && unit->isAncestor(var);
}

static bool isSequentialBlock(Operation *op) {
  if (isa<semantic::SVStatementListOp>(op))
    return true;
  auto block = dyn_cast<semantic::SVBlockStatementOp>(op);
  return block &&
         block.getBlockKind() == semantic::SVStatementBlockKind::Sequential;
}

/// Whether a definition at `defSite` (or `unit` for a formal's entry value)
/// reaches `useSite` without an unconditional direct assignment in between.
static bool reachesUse(Operation *defSite, Operation *useSite, Operation *unit,
                       llvm::function_ref<bool(Operation *)> isKill) {
  if (!defSite || !useSite || !unit->isAncestor(useSite) ||
      (defSite != unit && !unit->isAncestor(defSite)))
    return true;
  Operation *outerLoop = nullptr;
  for (Operation *p = useSite->getParentOp(); p && p != unit;
       p = p->getParentOp())
    if (isa<semantic::SVForLoopStatementOp, semantic::SVWhileLoopStatementOp,
            semantic::SVDoWhileLoopStatementOp,
            semantic::SVRepeatLoopStatementOp,
            semantic::SVForeachLoopStatementOp,
            semantic::SVForeverLoopStatementOp>(p))
      outerLoop = p;
  for (Operation *cur = useSite, *parent = cur->getParentOp();
       parent && cur != unit; cur = parent, parent = parent->getParentOp()) {
    if (!isSequentialBlock(parent))
      continue;
    Operation *kill = nullptr;
    for (Operation *p = cur->getPrevNode(); p; p = p->getPrevNode())
      if (isKill(p)) {
        kill = p;
        break;
      }
    bool inLoop =
        outerLoop && (parent == outerLoop || outerLoop->isAncestor(parent));
    if (!kill && inLoop)
      continue;
    if (defSite == unit || !parent->isAncestor(defSite)) {
      if (kill)
        return false;
      continue;
    }
    Operation *d = defSite;
    while (d->getParentOp() != parent)
      d = d->getParentOp();
    if (cur->isBeforeInBlock(d) || (kill && d->isBeforeInBlock(kill)))
      return false;
    if (kill)
      return true;
  }
  return true;
}

/// Adds the origins of all `pending` values, skipping definitions of automatic
/// locals and value formals killed before the use site.
void HandleDataflow::follow(Operation *unit, SmallVector<Source> pending,
                            Origins &origins) {
  llvm::SmallDenseSet<std::pair<Operation *, Operation *>> visited;
  // An automatic initializer lives on its symbol, but runs at its decl (6.21).
  auto siteOf = [&](Operation *op) -> Operation * {
    auto owner = op ? op->getParentOfType<semantic::SVVariableSymbolOp>()
                    : semantic::SVVariableSymbolOp{};
    return owner ? facts.declarations.lookup(owner) : op;
  };
  auto addSymbol = [&](Operation *symbol, Operation *useSite) {
    if (auto merged = getMergedFormalVariable(symbol))
      symbol = merged;
    if (!symbol)
      return;
    if (facts.unknown.contains(symbol)) {
      origins.insert(kExternalObject);
      return;
    }
    if (auto prop = dyn_cast<semantic::SVClassPropertySymbolOp>(symbol)) {
      if (prop.getLifetime() == semantic::SVVariableLifetime::Static)
        origins.insert(kExternalObject);
      else
        addOwnObject(unit, origins);
      return;
    }
    // Only automatic variables owned by `unit` are private to this call; design
    // variables, static locals, and static return variables are external
    // (6.6.7).
    if (auto variable = dyn_cast<semantic::SVVariableSymbolOp>(symbol);
        variable && !isOwnAutomaticVariable(variable, unit)) {
      origins.insert(kExternalObject);
      return;
    }
    Operation *site = siteOf(useSite);
    if (!visited.insert({symbol, site}).second)
      return;
    auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(symbol);
    bool filterFlow =
        site &&
        (isOwnAutomaticVariable(symbol, unit) ||
         (formal && formal->getParentOp() == unit && !isStaticFormal(formal) &&
          formal.getDirection() != semantic::SVArgumentDirection::Ref));
    auto found = facts.sources.find(symbol);
    Operation *decl = facts.declarations.lookup(symbol);
    auto isDirect = [&](Operation *stmt) {
      return stmt == decl || (isa<semantic::SVExpressionStatementOp>(stmt) &&
                              found != facts.sources.end() &&
                              llvm::any_of(found->second, [&](const Source &s) {
                                return s.site == stmt;
                              }));
    };
    if (found != facts.sources.end())
      for (const Source &source : found->second)
        if (!filterFlow ||
            reachesUse(siteOf(source.site), site, unit, isDirect))
          pending.push_back(source);
    if (formal) {
      auto formals = getFormals(unit);
      auto position = llvm::find(formals, formal);
      if (position == formals.end())
        origins.insert(kExternalObject);
      else if (formal.getDirection() != semantic::SVArgumentDirection::Out) {
        if (!filterFlow || reachesUse(unit, site, unit, isDirect))
          origins.insert(position - formals.begin() + 1);
      } else if (isStaticFormal(
                     formal)) // It can keep an earlier value (13.3.1).
        origins.insert(kExternalObject);
    }
  };
  while (!pending.empty()) {
    Source source = pending.pop_back_val();
    Operation *op = source.op;
    if (source.position == ObjectWrites::kExpression) {
      if (isa_and_nonnull<semantic::SVNewClassExpressionOp,
                          semantic::SVCopyClassExpressionOp,
                          semantic::SVNullLiteralOp>(op))
        continue;
      if (isa_and_nonnull<semantic::SVFormalArgumentSymbolOp,
                          semantic::SVVariableSymbolOp>(op)) {
        addSymbol(op, /*useSite=*/nullptr);
        continue;
      }
      if (isa_and_nonnull<semantic::SVConversionExpressionOp,
                          semantic::SVConditionalExpressionOp>(op)) {
        SmallVector<Operation *> children = getChildren(op);
        size_t count = isa<semantic::SVConditionalExpressionOp>(op) ? 2 : 1;
        if (children.size() >= count) {
          for (Operation *child : ArrayRef(children).take_back(count))
            pending.push_back({child});
          continue;
        }
      }
      if (auto assign =
              dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(op)) {
        auto children = getChildren(assign);
        if (children.size() == 2 && !isCopiedOut(children.back()))
          pending.push_back({children.back()});
        continue;
      }
      if (isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                          semantic::SVHierarchicalValueExpressionOp>(op)) {
        auto binding = getBindingReference(op);
        if (binding && hasOwnObject(unit) &&
            getOwnObjectPath(unit) == binding->path)
          origins.insert(0);
        else
          addSymbol(binding && binding->symbol
                        ? symbols.lookup(binding->symbol.getLeafReference())
                        : nullptr,
                    op);
        continue;
      }
      if (auto member =
              dyn_cast_or_null<semantic::SVMemberAccessExpressionOp>(op)) {
        auto ref = member->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        Operation *target =
            ref ? symbols.lookup(ref.getLeafReference()) : nullptr;
        auto prop = dyn_cast_or_null<semantic::SVClassPropertySymbolOp>(target);
        if ((prop &&
             prop.getLifetime() == semantic::SVVariableLifetime::Static) ||
            isa_and_nonnull<semantic::SVModportPortSymbolOp>(target))
          origins.insert(kExternalObject);
        else if (isa_and_nonnull<semantic::SVVariableSymbolOp>(target))
          addSymbol(target, op);
        else if (auto children = getChildren(member); !children.empty())
          pending.push_back({children.front()});
        continue;
      }
      if (isa_and_nonnull<semantic::SVElementSelectExpressionOp>(op)) {
        if (auto children = getChildren(op); !children.empty())
          pending.push_back({children.front()});
        continue;
      }
      if (!isa_and_nonnull<semantic::SVCallExpressionOp>(op))
        continue;
      source.position = 0;
    }
    auto targets = facts.callees.find(op);
    if (targets == facts.callees.end()) {
      if (auto call = dyn_cast_or_null<semantic::SVCallExpressionOp>(op);
          call && call.getIsBuiltinMethod())
        if (auto children = getChildren(call); !children.empty())
          pending.push_back({children.front()});
      continue;
    }
    for (Operation *target : targets->second)
      for (unsigned origin : read(unit, target, source.position))
        replaceOrigin(unit, origin,
                      {target, cast<semantic::SVCallExpressionOp>(op)}, pending,
                      origins);
  }
}

void HandleDataflow::visitUnit(Operation *unit) {
  auto found = facts.units.find(unit);
  if (found == facts.units.end())
    return;
  const ObjectWrites::Unit &uses = found->second;
  Origins written;
  SmallVector<Source> bases;
  for (Operation *handle : uses.writes)
    if (handle)
      bases.push_back({handle});
    else
      addOwnObject(unit, written);
  for (const ObjectWrites::Call &call : uses.calls)
    for (unsigned origin : read(unit, call.target, kWrittenObjects))
      replaceOrigin(unit, origin, call, bases, written);
  for (Operation *method : uses.overrides)
    for (unsigned origin : read(unit, method, kWrittenObjects))
      written.insert(origin);
  follow(unit, std::move(bases), written);
  update(unit, kWrittenObjects, written);

  auto function = dyn_cast<semantic::SVSubroutineSymbolOp>(unit);
  if (!function)
    return;
  // The caller sees the result and what the function leaves in each formal
  // that is a reference or copied back. An override has the same formals
  // (8.20).
  auto updateValue = [&](unsigned position, SmallVector<Source> values) {
    Origins origins;
    for (Operation *method : uses.overrides)
      for (unsigned origin : read(unit, method, position))
        origins.insert(origin);
    follow(unit, std::move(values), origins);
    update(unit, position, origins);
  };
  if (auto result = facts.results.find(unit); result != facts.results.end()) {
    SmallVector<Source> values;
    for (Operation *value : result->second)
      values.push_back({value});
    updateValue(0, std::move(values));
  } else {
    updateValue(0, {});
  }
  for (auto [index, formal] : llvm::enumerate(getFormals(unit)))
    if (formal.getDirection() != semantic::SVArgumentDirection::In &&
        ObjectWrites::isHandle(formal))
      updateValue(index + 1, {{formal.getOperation()}});
}

bool ObjectWrites::isHandle(Operation *symbol) {
  if (auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(symbol))
    return isa_and_nonnull<semantic::ClassHandleType>(
        variable.getSemanticType().value_or(Type{}));
  auto formal = dyn_cast_or_null<semantic::SVFormalArgumentSymbolOp>(symbol);
  return formal && isa_and_nonnull<semantic::ClassHandleType>(
                       formal.getSemanticType().value_or(Type{}));
}

void ObjectWrites::addWrittenHandle(Operation *symbol, Operation *destination) {
  auto assignment =
      dyn_cast<semantic::SVAssignmentExpressionOp>(destination->getParentOp());
  if (!assignment || assignment.getOperatorKind())
    return addUnknownSource(symbol);
  SmallVector<Operation *> children = getChildren(assignment);
  if (!isCopiedOut(children.back())) {
    Operation *stmt = assignment->getParentOp();
    bool kills = isa<semantic::SVExpressionStatementOp>(stmt) &&
                 assignment.getAssignmentKind() ==
                     semantic::SVAssignmentKind::Blocking &&
                 !assignment.getHasTimingControl();
    return addSource(symbol, children.back(), kills ? stmt : assignment);
  }
  auto call =
      dyn_cast_or_null<semantic::SVCallExpressionOp>(assignment->getParentOp());
  if (!call)
    return addUnknownSource(symbol);
  SmallVector<Operation *> actuals = getChildren(call);
  // $cast assigns its second argument or nothing (8.16).
  if (call.getIsSystemCall() && call.getCalleeName() == "$cast" &&
      actuals.size() == 2)
    return addSource(symbol, actuals.back(), call);
  size_t index = llvm::find(actuals, assignment.getOperation()) -
                 actuals.begin() - call.getHasThisClass();
  addSource(symbol, call, index + 1, call);
}

bool ObjectWrites::hasCall(Operation *caller, Operation *target) const {
  auto found = units.find(caller);
  return found != units.end() &&
         llvm::any_of(found->second.calls,
                      [&](const Call &call) { return call.target == target; });
}

llvm::DenseSet<Operation *> ObjectWrites::findExternalWriters(
    const llvm::StringMap<Operation *> &symbols) const {
  llvm::DenseSet<Operation *> writers;
  if (units.empty())
    return writers;
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<HandleDataflow>(*this, symbols);
  Operation *top = units.front().first;
  while (Operation *parent = top->getParentOp())
    top = parent;
  // The analysis cannot fail. Without a result every unit is a writer.
  const bool solved = succeeded(solver.initializeAndRun(top));
  for (const auto &unit : units) {
    const auto *written = solved ? solver.lookupState<OriginState>(
                                       solver.getLatticeAnchor<HandleAnchor>(
                                           std::pair<Operation *, unsigned>(
                                               unit.first, kWrittenObjects)))
                                 : nullptr;
    if (!solved || (written && written->origins.contains(kExternalObject)))
      writers.insert(unit.first);
  }
  return writers;
}

} // namespace talos::simlowering
