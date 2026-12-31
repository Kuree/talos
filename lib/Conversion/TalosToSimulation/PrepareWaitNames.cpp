//===- PrepareWaitNames.cpp - Names in inferred event controls -----------===//

#include "PrepareCaptures.h"
#include "UnitLoweringInputs.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/Support/SaveAndRestore.h"

using namespace mlir;
namespace talos::simlowering {
namespace {
using analysis::NameSummary;
using analysis::NameUse;
using analysis::SourceName;
using namespace semantic;
using Direction = SVArgumentDirection;

static std::string readName(Operation *op) {
  if (auto text = op->getAttrOfType<StringAttr>("member_spelling")) {
    StringRef spelling = text.getValue();
    auto opens = spelling.count('('), closes = spelling.count(')');
    return std::string(closes > opens ? closes - opens : 0, '(') + text.str();
  }
  auto name = op->getAttrOfType<StringAttr>("referenced_path");
  StringRef leaf = name ? name.getValue().rsplit('.').second : StringRef{};
  if (leaf.empty() && name)
    leaf = name.getValue();
  if (leaf.contains("::"))
    leaf = leaf.rsplit("::").second;
  auto children = getChildren(op);
  // An item of a modport expression has the name of the port (25.5.4).
  if (!children.empty() &&
      isa<ir::SVEmptyArgumentExpressionOp>(children.front()) &&
      isa<ir::SVMemberAccessExpressionOp, ir::SVCallExpressionOp>(op))
    for (Operation *access = op->getParentOp(); access;
         access = access->getParentOp())
      if (isModportAccess(access))
        return readName(access);
  if (auto call = dyn_cast<ir::SVCallExpressionOp>(op)) {
    StringRef args = call.getArgumentCount() ? "(...)" : "()";
    std::string method = (call.getCalleeName() + args).str();
    if (call.getHasThisClass() && !children.empty())
      return readName(children.front()) + "." + method;
    return method;
  }
  if (isa<ir::SVElementSelectExpressionOp>(op) && children.size() == 2)
    return readName(children[0]) + "[" + readName(children[1]) + "]";
  if (isa<ir::SVMemberAccessExpressionOp>(op) && !children.empty()) {
    if (auto port = op->getAttrOfType<StringAttr>(modportPortNameAttrName))
      leaf = port.getValue();
    else if (auto member = op->getAttrOfType<StringAttr>("member_name"))
      leaf = member.getValue();
    std::string base = readName(children.front());
    if (auto block =
            op->getAttrOfType<StringAttr>("virtual_interface_clocking_block"))
      base += "." + block.getValue().str();
    return base + "." + leaf.str();
  }
  if (isa<ir::SVConversionExpressionOp>(op) && children.size() == 1)
    return readName(children.front());
  if (isa<ir::SVConditionalExpressionOp>(op) && children.size() == 3)
    return "(" + readName(children[0]) + " ? " + readName(children[1]) + " : " +
           readName(children[2]) + ")";
  if (auto spelling = getConstantSpelling(op))
    return spelling->str();
  return leaf.empty() ? "..." : leaf.str();
}

enum class Role { Read, Target, Update, Receiver, Address, Trigger };

struct Plan : NameSummary {
  Operation *owner = nullptr;
  bool star = false;
  SmallVector<Operation *, 0> omissions;
};

struct WaitNames {
  const PreparedUnits &units;
  const llvm::StringMap<DescriptorInfo> &descriptors;
  const llvm::StringMap<Operation *> &symbols;
  const ClassFields &fields;
  ArrayRef<std::pair<Operation *, Operation *>> overrides;
  const RandomizeHooks &hooks;
  llvm::MapVector<Operation *, std::unique_ptr<Plan>> plans;
  // A function shared by an implicit control and an assign has different
  // summaries. Only the latter follows receivers and keeps written inputs.
  bool procedural = false;
  Plan *plan = nullptr;
  bool silent = false, nba = false;
  Operation *sample = nullptr;

  Plan *get(Operation *source, Operation *owner = nullptr) {
    auto &slot = plans[source];
    if (!slot) {
      slot = std::make_unique<Plan>();
      slot->source = source;
      slot->owner = owner;
      slot->star = owner && owner != source;
    }
    return slot.get();
  }
  Operation *resolve(Operation *op) const {
    auto symbol = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
    return symbol ? symbols.lookup(symbol.getLeafReference()) : nullptr;
  }
  void omit(Operation *op) {
    if (!silent)
      plan->omissions.push_back(op);
  }
  LogicalResult solve(sim::SimDesignOp design);
  void visit(Operation *op, Role role = Role::Read);
  void call(SVCallExpressionOp op);
  void select(Operation *op, Role role);
  std::optional<SourceName> name(Operation *op, bool &fixed);
  std::optional<SourceName> withIndex(Operation *op, SourceName result);
  void record(SourceName value, Role role, bool fixed = true);
  void copy(Operation *target, Operation *value);
  ArrayAttr finish(Plan &control, PreparedCaptures &captures);
};

static Type typeOf(Operation *op) {
  auto type = op->getAttrOfType<TypeAttr>("semantic_type");
  return type ? type.getValue() : Type{};
}

static bool object(Operation *op) {
  return isa_and_nonnull<ClassHandleType, MailboxType, SemaphoreType,
                         ProcessType>(typeOf(op));
}

static bool handle(Operation *op) {
  return object(op) || isa_and_nonnull<VirtualInterfaceType>(typeOf(op));
}

std::optional<SourceName> WaitNames::withIndex(Operation *op,
                                               SourceName result) {
  if (isa<SVElementSelectExpressionOp>(op)) {
    // Only reload expressions made from the captured variables. An
    // automatic local is gone and a call must not execute a second time.
    Operation *index = getSelectIndex(op);
    analysis::SourcePurityAnalysis purity(
        [&](SymbolRefAttr ref) {
          return symbols.lookup(ref.getLeafReference());
        },
        readsRetainedStorage);
    SmallVector<Attribute> steps, indexNames;
    if (result.members)
      llvm::append_range(steps, result.members);
    auto captured = [&](Operation *read, Operation *, bool) {
      auto reference = getBindingReference(read);
      if (!reference)
        return false;
      if (!descriptors.contains(reference->path)) {
        auto path = StringAttr::get(op->getContext(), reference->path);
        llvm::append_values(indexNames, path, path);
      }
      return true;
    };
    if (index &&
        !index->walk([](SVCallExpressionOp) { return WalkResult::interrupt(); })
             .wasInterrupted() &&
        purity.isPureExpression(index, captured)) {
      indexNames.insert(indexNames.begin(),
                        index->getAttrOfType<IntegerAttr>("node_id"));
      steps.push_back(ArrayAttr::get(op->getContext(), indexNames));
    } else if (isa<VirtualInterfaceType>(typeOf(op)))
      steps.push_back(UnitAttr::get(op->getContext()));
    else {
      plan->reports = true;
      return {};
    }
    result.members = ArrayAttr::get(op->getContext(), steps);
  }
  return result;
}

// Resolve an identifier before considering a receiver. A static class
// property and a field of the executing object each have a name of their own.
std::optional<SourceName> WaitNames::name(Operation *op, bool &fixed) {
  Operation *base = op;
  while (isSelect(base) &&
         !sim::has<sim::metadata::StaticClassProperty>(base)) {
    auto children = getChildren(base);
    if (children.empty() || handle(children.front()))
      break;
    base = children.front();
  }
  Operation *symbol = resolve(base);
  if (procedural) {
    // Preserve the order of dereferences, including the receiver of a
    // method. A null symbol denotes the implicit receiver until the call
    // substitutes the actual object (8.11, 10.6).
    auto field = fields.lookup(symbol);
    auto member = dyn_cast<SVMemberAccessExpressionOp>(base);
    if (field && sim::has<sim::metadata::StaticClassProperty>(base))
      field = {};
    std::optional<std::string> key;
    if (member && !field) {
      key = getVirtualInterfaceClockingSampleKey(base);
      if (!key)
        if (auto id = base->getAttrOfType<StringAttr>("member_name"))
          key = getVirtualInterfaceKey(member, id.getValue());
    }
    if (field || key) {
      auto *receiver = member ? getChildren(member).front() : nullptr;
      SourceName root{nullptr,
                      base,
                      StringAttr::get(op->getContext(), "this"),
                      {},
                      NameUse::Value};
      fixed = true;
      if (receiver && !namesOwnObject(receiver)) {
        auto owner = name(receiver, fixed);
        if (!owner || (!fixed && !owner->members))
          return {};
        root = *owner;
      }
      SmallVector<Attribute> steps;
      if (root.members)
        llvm::append_range(steps, root.members);
      if (field)
        steps.push_back(field);
      else
        steps.push_back(StringAttr::get(op->getContext(), *key));
      Operation *prefix = op;
      if (op != base) {
        auto part = nameVariableRead(op, base, &prefix);
        if (!part.isWhole())
          steps.push_back(encodeVariableRead(op->getContext(), part));
      }
      root.members = ArrayAttr::get(op->getContext(), steps);
      if (prefix != op && handle(op))
        return withIndex(op, root);
      return root;
    }
    if (namesOwnObject(base)) {
      fixed = true;
      return SourceName{nullptr,
                        base,
                        StringAttr::get(op->getContext(), "this"),
                        {},
                        NameUse::Value};
    }
    if (isa<SVConversionExpressionOp>(base) && handle(base))
      return name(getChildren(base).front(), fixed);
  }
  if (!symbol && isa<sim::SimFuncOp>(plan->source))
    symbol = base;
  auto path = base->getAttrOfType<StringAttr>("referenced_path");
  if (!symbol || !path || namesOwnObject(base) ||
      isa<SVParameterSymbolOp, SVEnumValueSymbolOp, SVSpecparamSymbolOp,
          SVIteratorSymbolOp>(symbol) ||
      sim::has<sim::metadata::StoredParameter>(symbol))
    return {};
  bool property =
      fields.count(symbol) && !descriptors.contains(path.getValue());
  if (property && (!plan->star || !getOwningClass(plan->owner) ||
                   (isa<SVMemberAccessExpressionOp>(base) &&
                    !namesOwnObject(getChildren(base).front()))))
    return {};
  if (!property && !getBindingReference(base))
    return {};
  if (isa_and_nonnull<ChandleType>(typeOf(base)))
    return {};
  Operation *prefix;
  VariableRead part = nameVariableRead(op, base, &prefix);
  fixed = prefix == op;
  if (auto port = dyn_cast<SVModportPortSymbolOp>(symbol)) {
    // Single-view modports stay as aliases through preparation. Use the
    // declaration to recover both the base and the conversion of its bits.
    if (Operation *expr = getSingleRegionRoot(port.getBody())) {
      bool staticView;
      if (auto root = name(expr, staticView)) {
        root->source = op;
        root->part = selectVariableRead(root->part, part);
        fixed &= staticView;
        return root;
      }
    }
  }
  if (auto formal = getMergedFormalVariable(symbol))
    symbol = formal;
  NameUse use = sample ? NameUse::Sample : NameUse::Value;
  if (base->hasAttr(clockingVariableAttrName)) {
    path = StringAttr::get(base->getContext(),
                           getClockingSamplePath(path.getValue()));
    use = NameUse::Sample;
  }
  SourceName result{symbol, op, path, std::move(part), use, sample};
  if (procedural && !fixed && handle(op))
    if (auto indexed = withIndex(op, result))
      return indexed;
  return result;
}

void WaitNames::record(SourceName value, Role role, bool fixed) {
  if (procedural && value.members &&
      isa<ArrayAttr, UnitAttr>(value.members.getValue().back())) {
    auto steps = value.members.getValue().drop_back();
    value.members = steps.empty()
                        ? ArrayAttr()
                        : ArrayAttr::get(value.path.getContext(), steps);
  }
  if (procedural && (role == Role::Target || sample))
    return;
  if (role == Role::Address || role == Role::Receiver)
    return;
  if (role != Role::Target) {
    if (role == Role::Trigger)
      value.use = NameUse::Trigger;
    plan->add(value);
  }
  if (!procedural && !plan->star &&
      (role == Role::Target || role == Role::Update)) {
    value.use = !fixed ? NameUse::PossibleWrite
                : nba  ? NameUse::Nonblocking
                       : NameUse::Write;
    plan->add(std::move(value));
  }
}

void WaitNames::select(Operation *op, Role role) {
  // The base is spelled before its subscripts, including on a receiver.
  SmallVector<Operation *, 2> bounds;
  auto visitBounds = llvm::scope_exit([&] {
    for (auto *index : llvm::reverse(bounds))
      visit(index);
  });
  Operation *base = op;
  while (isSelect(base) &&
         !sim::has<sim::metadata::StaticClassProperty>(base)) {
    auto children = getChildren(base);
    if (children.empty())
      return;
    if (handle(children.front())) {
      if (procedural) {
        bool fixed;
        if (auto value = name(op, fixed))
          record(*value, role);
        else
          plan->reports = true;
        visit(children.front(), Role::Read);
        return;
      }
      if (!namesOwnObject(children.front())) {
        bool read = role != Role::Target && role != Role::Address;
        if (read)
          omit(base);
        visit(children.front(), !read ? Role::Address
                                : plan->star || !object(children.front())
                                    ? Role::Read
                                    : Role::Receiver);
        return;
      }
      break;
    }
    // Simple bounds and indexed widths are elaboration constants (11.5.1).
    if (Operation *index = getSelectIndex(base))
      bounds.push_back(index);
    base = children.front();
  }
  if (isa_and_nonnull<ChandleType>(typeOf(base)) && role != Role::Target &&
      role != Role::Address)
    omit(base);
  bool fixed;
  if (auto value = name(op, fixed)) {
    record(std::move(*value), role, fixed);
    return;
  }
  if (op == base || isSelect(base))
    return;
  // Only the selected operands of a modport expression appear at
  // its use. A star takes each of those identifiers whole (25.5.4).
  if (!procedural && (!plan->star || base->hasAttr(modportPortNameAttrName)) &&
      getSelectedAggregate(op)) {
    auto pieces = mapExpressionBits(op, getConstantIndex, true);
    if (resolvesBits(pieces, op)) {
      for (auto &piece : pieces) {
        if (!piece.operand)
          continue;
        if (!piece.width) {
          // Even a discarded operand evaluates its calls (11.3.5).
          // Their bodies and actuals still contribute to the list.
          piece.operand->walk<WalkOrder::PreOrder>(
              [&](SVCallExpressionOp invoke) {
                call(invoke);
                return WalkResult::skip();
              });
          continue;
        }
        if (auto value = name(piece.operand, fixed)) {
          VariableRead bits;
          bits.parts.front() = {piece.low, piece.width, piece.toBits};
          if (fixed)
            value->part = selectVariableRead(value->part, bits);
          record(std::move(*value), role, fixed);
        } else
          visit(piece.operand, role);
      }
      return;
    }
  }
  visit(base, role);
}

void WaitNames::copy(Operation *target, Operation *value) {
  if (plan->star || (!isa_and_nonnull<EventType>(typeOf(value)) &&
                     !(procedural && handle(value))))
    return;
  bool fixed;
  Operation *symbol = resolve(target);
  if (symbol && (!handle(value) || plan->locals.contains(symbol)))
    if (auto actual = name(value, fixed))
      plan->copies.push_back({symbol, *actual, fixed, false});
}

void WaitNames::call(SVCallExpressionOp op) {
  auto args = getChildren(op);
  StringRef method = op.getCalleeName();
  // The actuals of std::randomize are on the call itself.
  if (sim::has<sim::metadata::RandomizeScope>(op))
    if (auto props = sim::get<sim::metadata::RandomProperties>(op))
      for (auto prop : props.getAsRange<sim::RandomPropertyAttr>())
        if (prop.getSymbol() && prop.getPath())
          record({symbols.lookup(prop.getSymbol().getLeafReference()),
                  op,
                  prop.getPath(),
                  {},
                  NameUse::Value},
                 plan->star ? Role::Read : Role::Target);
  if (isConstantSizeQueryCall(op)) {
    if (plan->star || procedural) {
      llvm::SaveAndRestore quiet(silent, true);
      for (auto *arg : args)
        visit(arg);
    }
    return;
  }
  if (op.getIsSystemCall() && isSampledValueFunction(method) && !args.empty()) {
    llvm::SaveAndRestore history(sample, op.getOperation());
    visit(args.front());
    return;
  }
  if (op.getIsSystemCall() && method == "triggered" && !args.empty()) {
    visit(args.front(), Role::Trigger);
    return;
  }
  Operation *direct =
      op.getIsSystemCall() ? nullptr : units.resolveDirectCallee(op, symbols);
  auto targets = units.resolveVirtualInterfaceCallees(op);
  if (!direct && !targets.empty())
    direct = targets.front()->source;
  auto fn = dyn_cast_or_null<SVSubroutineSymbolOp>(direct);
  bool instance = fn && getOwningClass(fn) && !fn.getIsStatic().value_or(false);
  bool follow = !plan->star && fn && !fn.getIsDpiImport().value_or(false) &&
                fn.getSubroutineKind() == SVSubroutineKind::Function;
  Operation *receiver =
      op.getHasThisClass() && !args.empty() ? args.front() : nullptr;
  if (auto index = sim::get<sim::metadata::RandomReceiverIndex>(op);
      index && index.getUInt() < args.size())
    receiver = args[index.getUInt()];
  if (receiver &&
      !(fn && fn.getIsStatic().value_or(false) && getOwningClass(fn))) {
    if (!procedural && handle(receiver) && !namesOwnObject(receiver))
      omit(op);
    visit(receiver, !procedural && !plan->star && object(receiver)
                        ? Role::Receiver
                        : Role::Read);
  }

  // Arguments are in formal order, including defaults. Slang wraps each
  // copy-out destination in an assignment to an empty argument (13.5.1).
  SmallVector<SVFormalArgumentSymbolOp> formals;
  if (fn)
    for (Operation *child : getChildren(fn))
      if (auto formal = dyn_cast<SVFormalArgumentSymbolOp>(child))
        formals.push_back(formal);
  SmallVector<NameSummary::Binding, 1> bindings;
  if (procedural && instance && receiver) {
    bool fixed;
    if (auto actual = name(receiver, fixed);
        actual && (fixed || actual->members))
      bindings.push_back({nullptr, *actual, fixed, true});
    else
      plan->reports = true;
  }
  llvm::erase(args, receiver);
  auto order = op->getAttrOfType<DenseI64ArrayAttr>("argument_source_order");
  for (unsigned i = 0; i < args.size(); ++i) {
    unsigned n = order && order.size() == int64_t(args.size()) ? order[i] : i;
    Operation *arg = args[n];
    auto formal = n < formals.size() ? formals[n] : SVFormalArgumentSymbolOp{};
    auto dir = formal ? formal.getDirection() : Direction::In;
    bool out = dir == Direction::Out || dir == Direction::InOut;
    if ((out || !formal) && isa<SVAssignmentExpressionOp>(arg)) {
      auto operands = getChildren(arg);
      if (operands.size() == 2 && isa<SVEmptyArgumentExpressionOp>(operands[1]))
        arg = operands.front();
    }
    bool ref = dir == Direction::Ref;
    bool fixed;
    bool mapped = false;
    bool indirect = procedural && handle(arg);
    if (follow &&
        (procedural || ref || isa_and_nonnull<EventType>(typeOf(arg)))) {
      if (auto actual = name(arg, fixed);
          actual && (!indirect || fixed || actual->members)) {
        bindings.push_back({formal, *actual, fixed, ref || indirect});
        mapped = true;
      } else if (indirect)
        plan->reports = true;
    }
    Role role = Role::Read;
    if (!plan->star) {
      if (out)
        role = dir == Direction::InOut ? Role::Update : Role::Target;
      else if (!procedural && mapped && ref && !instance)
        role = Role::Address;
      else if (arg == getMutatedReceiver(op))
        role = Role::Update;
    }
    llvm::SaveAndRestore quiet(silent, silent || dir == Direction::Out);
    visit(arg, role);
  }
  if (!follow)
    return;
  auto &dispatch = plan->calls.emplace_back();
  auto add = [&](Operation *callee, StringRef receiverPath = {}) {
    auto &call = dispatch.emplace_back();
    call.callee = get(callee);
    call.method = instance && !procedural;
    call.receiver = receiverPath;
    if (procedural && receiver && !receiverPath.empty()) {
      bool fixed;
      auto owner = name(receiver, fixed);
      auto interface = dyn_cast_or_null<VirtualInterfaceType>(typeOf(receiver));
      if (owner && interface) {
        std::string key;
        llvm::raw_string_ostream(key) << interface.getInterfaceName() << "\n";
        call.interfaceKey = StringAttr::get(op.getContext(), key);
        call.interfaceHandle = std::make_unique<SourceName>(*owner);
      } else
        call.receiver = {};
    }
    // $sampled takes sampled arguments. A clocked history also reads the
    // external variables of the function at the tick (16.5.1, 16.9.3).
    if (sample &&
        cast<SVCallExpressionOp>(sample).getCalleeName() != "$sampled")
      call.history = sample;
    if (callee == direct)
      call.bindings = bindings;
    else {
      if (procedural)
        for (auto &binding : bindings)
          if (!binding.formal)
            call.bindings.push_back(binding);
      unsigned i = 0;
      for (auto *child : getChildren(callee))
        if (isa<SVFormalArgumentSymbolOp>(child)) {
          for (auto binding : bindings)
            if (i < formals.size() && formals[i] == binding.formal) {
              binding.formal = child;
              call.bindings.push_back(binding);
            }
          ++i;
        }
    }
  };
  if (targets.empty()) {
    add(direct);
    if (instance && !op.getIsSuperClass())
      for (unsigned i = 0; i < dispatch.size(); ++i)
        for (const auto &edge : overrides)
          if (edge.second == dispatch[i].callee->source &&
              llvm::none_of(dispatch, [&](const auto &c) {
                return c.callee->source == edge.first;
              }))
            add(edge.first);
  } else
    for (const auto *target : targets) {
      auto owner = getInterfaceMemberOwner(target->dispatchSource);
      add(target->source, owner ? getHierarchyName(owner) : StringRef());
    }
  if (!procedural && !instance && !silent)
    plan->omissions.push_back(direct);
}

void WaitNames::visit(Operation *op, Role role) {
  if (!op || op->getName().getStringRef().starts_with("talos.sv.timing.") ||
      sim::has<sim::metadata::RandomConstraintBlock>(op))
    return;
  if (procedural) {
    // A process started by a function has its own inputs (4.9.2).
    if (isa<SVProceduralAssignStatementOp, SVProceduralDeassignStatementOp>(op))
      return;
    if (auto block = dyn_cast<SVBlockStatementOp>(op);
        block && block.getBlockKind() == SVStatementBlockKind::JoinNone)
      return;
  }
  if (isSelect(op) ||
      isa<SVNamedValueExpressionOp, SVHierarchicalValueExpressionOp>(op))
    return select(op, role);
  if (auto invoke = dyn_cast<SVCallExpressionOp>(op))
    return call(invoke);
  if (isa<SVVariableDeclStatementOp>(op)) {
    Operation *var = resolve(op);
    auto decl = dyn_cast_or_null<SVVariableSymbolOp>(var);
    bool automatic = decl && decl.getLifetime() != SVVariableLifetime::Static;
    if (var && ((!procedural && !plan->star) || automatic))
      plan->locals.insert(var);
    if (automatic)
      for (auto *initializer : getChildren(var)) {
        copy(op, initializer);
        visit(initializer);
      }
    return;
  }
  if (isa<SymbolOpInterface>(op) && op != plan->source) {
    if (procedural && isa<SVVariableSymbolOp>(op) &&
        descriptors.contains(getHierarchyName(op)) &&
        !cast<SVVariableSymbolOp>(op).getIsCompilerGenerated())
      return;
    if (!plan->star && isa<SVVariableSymbolOp, SVFormalArgumentSymbolOp>(op))
      plan->locals.insert(op);
    return;
  }
  auto children = getChildren(op);
  if (children.empty())
    return;
  if (isa<SVEventTriggerStatementOp>(op))
    return visit(children.front(), Role::Address);
  if (isa<SVWaitStatementOp>(op)) {
    for (auto *child : llvm::drop_begin(children))
      visit(child);
    return;
  }
  if (auto loop = dyn_cast<SVForeachLoopStatementOp>(op);
      loop && !plan->star &&
      !foreach_metadata::hasRuntimeDimension(loop.getLoopDimensions()))
    return visit(children.back());
  if (isa<SVImmediateAssertionStatementOp>(op)) {
    visit(children.front());
    if (plan->star || procedural) {
      llvm::SaveAndRestore quiet(silent, true);
      for (auto *child : llvm::drop_begin(children))
        visit(child);
    }
    return;
  }
  bool statement = isa_and_nonnull<SVExpressionStatementOp>(op->getParentOp());
  if (auto loop = dyn_cast_or_null<SVForLoopStatementOp>(op->getParentOp()))
    statement = !loop.getHasCondition() ||
                getChildren(loop)[loop.getInitializerCount()] != op;
  if (auto assign = dyn_cast<SVAssignmentExpressionOp>(op)) {
    auto *target = children[assign.getHasTimingControl() ? 1 : 0];
    if (plan->star && !assign.getOperatorKind()) {
      visit(children.back());
      return visit(target, Role::Target);
    }
    {
      llvm::SaveAndRestore deferred(nba, assign.getAssignmentKind() ==
                                             SVAssignmentKind::Nonblocking);
      visit(target, assign.getOperatorKind() && (procedural || !statement)
                        ? Role::Update
                        : Role::Target);
    }
    copy(target, children.back());
    visit(children.back());
    return;
  }
  if (auto unary = dyn_cast<SVUnaryExpressionOp>(op)) {
    using K = SVUnaryOperator;
    auto k = unary.getOperatorKind();
    if (k == K::Preincrement || k == K::Postincrement || k == K::Predecrement ||
        k == K::Postdecrement)
      return visit(children.front(),
                   statement && !procedural ? Role::Target : Role::Update);
  }
  if (auto stream = dyn_cast<SVStreamingConcatenationExpressionOp>(op)) {
    unsigned i = 0;
    for (int64_t with : stream.getStreamWithFlags()) {
      visit(children[i++], role);
      if (with)
        visit(children[i++]);
    }
    return;
  }
  if (isConstCast(op)) {
    llvm::SaveAndRestore current(sample, static_cast<Operation *>(nullptr));
    return visit(children.front(), role);
  }
  for (auto [i, child] : llvm::enumerate(children)) {
    Role nested = Role::Read;
    if (isa<SVConcatenationExpressionOp, SVConversionExpressionOp,
            SVSimpleAssignmentPatternExpressionOp>(op))
      nested = role;
    if (isa<SVConditionalExpressionOp>(op) && i + 2 >= children.size())
      nested = role;
    visit(isa<SVSimpleAssignmentPatternExpressionOp>(op)
              ? getPatternOperand(child)
              : child,
          nested);
  }
}

// Compare paths in storage coordinates. A shorter written path covers
// every descendant, but a write below a whole read leaves a symbolic hole.
ArrayAttr WaitNames::finish(Plan &control, PreparedCaptures &captures) {
  Builder b(control.source->getContext());
  if (procedural) {
    // The holder and its contents can both change. Keep the path to each
    // member with its own root, including through ref and value arguments.
    llvm::SetVector<Attribute> paths;
    for (auto &read : control.names) {
      if (control.locals.contains(read.symbol) || read.mayWrite() ||
          read.sample)
        continue;
      if (!read.symbol) {
        auto method = control.source->getParentOfType<SVSubroutineSymbolOp>();
        if (!method || !method.getThisVariablePath())
          continue;
        read.path = method.getThisVariablePathAttr();
      }
      if (!read.members)
        continue;
      auto root = sim::WaitNameAttr::get(
          b.getContext(), read.path,
          encodeVariableRead(b.getContext(), read.part),
          b.getStringAttr(read.use == NameUse::Trigger ? "trigger" : "value"),
          getSemanticLocation(read.source), {}, {}, {});
      SmallVector<Attribute> path{root};
      for (Attribute step : read.members) {
        if (auto index = dyn_cast<ArrayAttr>(step))
          for (unsigned i = 2; i < index.size(); i += 2)
            if (!descriptors.contains(cast<StringAttr>(index[i]).getValue()))
              step = b.getUnitAttr();
        path.push_back(step);
      }
      if (isa<UnitAttr>(path.back()))
        continue;
      if (llvm::is_contained(path, b.getUnitAttr()) &&
          !llvm::any_of(path, llvm::IsaPred<StringAttr>)) {
        control.reports = true;
        continue;
      }
      paths.insert(b.getArrayAttr(path));
    }
    if (!paths.empty())
      sim::set<sim::metadata::CalleeReadCaptures>(
          control.source->getParentOp(), b.getArrayAttr(paths.getArrayRef()));
    llvm::erase_if(control.names, [&](const auto &n) {
      return n.members || n.sample || n.mayWrite() || !n.symbol;
    });
    // A single subscription suffices for several parts of one variable.
    // Keep trigger paths separate, since they also name the event itself.
    llvm::SmallDenseSet<StringAttr> seen, multiple;
    for (auto &n : control.names)
      if (n.use == NameUse::Value && !seen.insert(n.path).second)
        multiple.insert(n.path);
    for (auto &n : control.names)
      if (n.use == NameUse::Value && multiple.contains(n.path))
        n.part = {};
  }
  // A star names whole variables (9.4.2.2). If a member converts on
  // read, compare that name after conversion and the other names as
  // stored, including members reached through arrays (7.3.1).
  if (control.star) {
    llvm::SmallDenseSet<StringAttr> converted;
    for (auto &name : control.names)
      if (name.part.parts.back().toBits)
        converted.insert(name.path);
    for (auto &name : control.names)
      if (!converted.contains(name.path))
        name.part = {};
  }
  // Coalesce adjacent packed ranges, preserving gaps and conversions.
  // A whole read also covers every narrower read of the same kind.
  for (auto &a : control.names) {
    if (a.mayWrite() || a.part.nothing || !a.part.keys.empty())
      continue;
    auto &x = a.part.parts.front();
    for (auto &z : control.names) {
      auto &y = z.part.parts.front();
      if (&a == &z || z.part.nothing || z.path != a.path || z.use != a.use ||
          z.sample != a.sample || !z.part.keys.empty() || x.toBits != y.toBits)
        continue;
      if (x.offset + x.width < y.offset || y.offset + y.width < x.offset)
        continue;
      uint64_t high = std::max(x.offset + x.width, y.offset + y.width);
      x.offset = std::min(x.offset, y.offset);
      x.width = high - x.offset;
      z.part.nothing = true;
    }
  }
  SmallVector<Attribute> result;
  auto &roots = captures.descriptors[control.owner];
  for (auto &read : control.names) {
    if (read.mayWrite() || read.part.nothing ||
        control.locals.contains(read.symbol))
      continue;
    StringRef path = read.path.getValue();
    auto storage = descriptors.find(path);
    auto &last = read.part.parts.back();
    uint64_t width = last.width;
    if (width == UINT64_MAX && storage != descriptors.end() &&
        read.part.keys.empty())
      width = sim::getProvenanceSpan(storage->second.type).value_or(width);
    analysis::Ranges omitted;
    SmallVector<Attribute> except;
    for (auto &other : control.names) {
      if (&other == &read || other.part.nothing)
        continue;
      bool common = other.use == read.use && other.sample == read.sample;
      if (!other.writes() && !common &&
          !(other.use == NameUse::Trigger && read.use == NameUse::Value))
        continue;
      uint64_t a = 0, z = 0;
      if (other.path != read.path) {
        auto alias = descriptors.find(other.path.getValue());
        if (storage == descriptors.end() || alias == descriptors.end() ||
            alias->second.kind != storage->second.kind ||
            alias->second.id != storage->second.id ||
            alias->second.rootType != storage->second.rootType)
          continue;
        // viewOffset includes both the aggregate indices and packed offset.
        a = storage->second.viewOffset;
        z = alias->second.viewOffset;
      }
      auto &lhs = read.part;
      auto &rhs = other.part;
      unsigned level = 0;
      while (level < lhs.keys.size() && level < rhs.keys.size() &&
             lhs.keys[level] == rhs.keys[level] &&
             a + lhs.parts[level].offset == z + rhs.parts[level].offset) {
        ++level;
        a = z = 0;
      }
      if (level < rhs.keys.size()) {
        if (level == lhs.keys.size() && other.writes() &&
            z + rhs.parts[level].offset >= a + last.offset &&
            z + rhs.parts[level].offset - (a + last.offset) < width)
          except.push_back(encodeVariableRead(b.getContext(), rhs));
        continue;
      }
      if (!other.writes() && level == lhs.keys.size() && common &&
          (rhs.parts.back().toBits || !last.toBits))
        continue;
      auto interval = rhs.parts.back();
      auto desc = descriptors.find(other.path.getValue());
      if (interval.width == UINT64_MAX && !level && desc != descriptors.end())
        interval.width =
            sim::getProvenanceSpan(desc->second.type).value_or(UINT64_MAX);
      uint64_t low = z + interval.offset;
      uint64_t end = low + std::min(interval.width, UINT64_MAX - low);
      low = std::max(low, a);
      if (low >= end)
        continue;
      if (level < lhs.keys.size()) {
        if (low <= a + lhs.parts[level].offset &&
            end > a + lhs.parts[level].offset)
          omitted.push_back({0, 0, UINT64_MAX});
      } else
        omitted.push_back({0, low - a, end - low});
    }
    analysis::normalize(omitted);
    analysis::Ranges whole{{0, last.offset, width}};
    for (auto range : analysis::subtract(whole, omitted)) {
      VariableRead part = read.part;
      if (range.width != width)
        part.parts.back() = {range.low, range.width, last.toBits};
      auto field = storage == descriptors.end() ? fields.lookup(read.symbol)
                                                : FlatSymbolRefAttr();
      auto use = read.use == NameUse::Trigger  ? "trigger"
                 : read.use == NameUse::Sample ? "sample"
                                               : "value";
      if (read.sample &&
          (cast<SVCallExpressionOp>(read.sample).getCalleeName() !=
               "$sampled" ||
           readsDynamicContainerValueWithin(getChildren(read.sample).front())))
        use = "history";
      auto site = read.sample
                      ? read.sample->getAttrOfType<IntegerAttr>("node_id")
                      : IntegerAttr();
      auto attr = sim::WaitNameAttr::get(
          b.getContext(), read.path, encodeVariableRead(b.getContext(), part),
          b.getStringAttr(use), getSemanticLocation(read.source),
          except.empty() ? ArrayAttr() : b.getArrayAttr(except), field, site);
      if (llvm::none_of(result, [&](Attribute other) {
            auto old = cast<sim::WaitNameAttr>(other);
            return old.getRoot() == read.path &&
                   old.getPart() == attr.getPart() &&
                   old.getUse() == attr.getUse() && old.getSite() == site;
          }))
        result.push_back(attr);
      if (storage != descriptors.end() &&
          llvm::none_of(roots, [&](const auto &r) { return r.first == path; }))
        roots.emplace_back(path.str(), storage->second);
    }
  }
  // A write whose address was not proved excluded nothing. Suppress the
  // process's own stores if that write may overlap any watched input
  // (9.2.2.2.1, 11.5.3).
  auto overlapsWatch = [&](const SourceName &write, sim::WaitNameAttr read) {
    if (read.getSite())
      return false;
    uint64_t a = 0, z = 0;
    if (write.path != read.getRoot()) {
      auto lhs = descriptors.find(read.getRoot().getValue());
      auto rhs = descriptors.find(write.path.getValue());
      if (lhs == descriptors.end() || rhs == descriptors.end() ||
          lhs->second.kind != rhs->second.kind ||
          lhs->second.id != rhs->second.id ||
          lhs->second.rootType != rhs->second.rootType)
        return false;
      a = lhs->second.viewOffset;
      z = rhs->second.viewOffset;
    }
    auto rpart = decodeVariableRead(read.getPart());
    auto &wpart = write.part;
    unsigned depth = std::min(rpart.keys.size(), wpart.keys.size());
    for (unsigned i = 0; i < depth; ++i) {
      if (rpart.keys[i] != wpart.keys[i] ||
          a + rpart.parts[i].offset != z + wpart.parts[i].offset)
        return false;
      a = z = 0;
    }
    auto x = rpart.parts[depth], y = wpart.parts[depth];
    auto end = [](uint64_t base, analysis::SensitivityRead s) {
      uint64_t low = base + s.offset;
      return low + std::min(s.width, UINT64_MAX - low);
    };
    return std::max(a + x.offset, z + y.offset) <
           std::min(end(a, x), end(z, y));
  };
  if (!control.star &&
      llvm::any_of(control.names, [&](const SourceName &write) {
        return write.use == NameUse::PossibleWrite &&
               !control.locals.contains(write.symbol) &&
               llvm::any_of(result, [&](Attribute attr) {
                 return overlapsWatch(write, cast<sim::WaitNameAttr>(attr));
               });
      }))
    captures.passesWritableReference.insert(control.owner);
  return b.getArrayAttr(result);
}

LogicalResult WaitNames::solve(sim::SimDesignOp design) {
  SmallVector<NameSummary *> summaries;
  for (unsigned i = 0; i < plans.size(); ++i) {
    plan = plans.begin()[i].second.get();
    visit(plan->star ? plan->source->getNextNode() : plan->source);
    if (!plan->star) {
      summaries.push_back(plan);
      auto found = hooks.find(plan->source);
      if (found != hooks.end())
        for (auto &families : found->second) {
          auto &dispatch = plan->calls.emplace_back();
          for (auto &family : families) {
            if (family.empty()) {
              dispatch.clear();
              break;
            }
            for (auto [index, hook] : llvm::enumerate(family))
              dispatch.push_back({get(hook), {}, {}, true, index != 0});
          }
        }
    }
  }
  if (!summaries.empty() &&
      failed(analysis::resolveSourceNames(design, summaries)))
    return failure();
  return success();
}
} // namespace

LogicalResult
prepareWaitNames(sim::SimDesignOp design, const PreparedUnits &units,
                 const llvm::StringMap<DescriptorInfo> &descriptors,
                 const llvm::StringMap<Operation *> &symbols,
                 const ClassFields &fields,
                 ArrayRef<std::pair<Operation *, Operation *>> overrides,
                 const RandomizeHooks &hooks, PreparedCaptures &captures) {
  WaitNames analysis{units, descriptors, symbols, fields, overrides, hooks, {}};
  SmallVector<Operation *> assignments;
  for (const auto &unit : units.units) {
    if (unit.entryKind == sim::EntryKind::AlwaysComb ||
        unit.entryKind == sim::EntryKind::AlwaysLatch)
      analysis.get(unit.source, unit.source);
    else if (unit.entryKind == sim::EntryKind::Observer) {
      if (schedule::has<schedule::Field::OverrideEvaluator>(unit.source))
        assignments.push_back(unit.source);
    } else
      unit.source->walk<WalkOrder::PreOrder>([&](SVImplicitEventControlOp op) {
        if (op->getNextNode())
          analysis.get(op, unit.source);
      });
  }
  if (failed(analysis.solve(design)))
    return failure();
  struct Warning {
    Operation *first = nullptr;
    bool empty = true;
    StringRef kind;
  };
  llvm::MapVector<std::pair<Attribute, Attribute>, Warning> warnings;
  for (auto &entry : analysis.plans) {
    Plan &plan = *entry.second;
    if (!plan.owner)
      continue;
    auto names = analysis.finish(plan, captures);
    // A possible write cannot exclude the input. Suppress the process's
    // own stores when an override that writes it does run (9.2.2.2.1).
    if (!plan.calls.empty()) {
      llvm::SetVector<NameSummary *> reachable;
      reachable.insert(&plan);
      for (unsigned i = 0; i < reachable.size(); ++i)
        for (auto &dispatch : reachable[i]->calls)
          for (auto &call : dispatch) {
            reachable.insert(call.callee);
            if (dispatch.size() > 1 &&
                llvm::any_of(call.callee->names, [&](auto &write) {
                  return write.writes() &&
                         llvm::any_of(names.getAsRange<sim::WaitNameAttr>(),
                                      [&](auto read) {
                                        return read.getRoot() == write.path;
                                      });
                }))
              captures.passesWritableReference.insert(plan.owner);
          }
    }
    sim::set<sim::metadata::InferredWait>(plan.source, names);
    Attribute range = plan.source->getAttr("original_source_range");
    auto &warning = warnings[{range ? range : getSemanticLocation(plan.source),
                              plan.source->getAttr("macro_expansion_stack")}];
    warning.empty &= names.empty();
    if (warning.first || plan.omissions.empty())
      continue;
    warning.kind =
        plan.star ? "@*"
        : cast<SVProceduralBlockSymbolOp>(plan.source).getProcedureKind() ==
                SVProceduralBlockKind::AlwaysLatch
            ? "always_latch"
            : "always_comb";
    llvm::SmallPtrSet<Plan *, 8> visited;
    auto first = [&](auto &&self, Plan &body) -> Operation * {
      if (!visited.insert(&body).second)
        return nullptr;
      for (Operation *candidate : body.omissions) {
        auto found = analysis.plans.find(candidate);
        if (found == analysis.plans.end())
          return candidate;
        if (auto *omitted = self(self, *found->second))
          return omitted;
      }
      return nullptr;
    };
    warning.first = first(first, plan);
  }
  for (auto &item : warnings)
    if (auto *first = item.second.first) {
      auto warning = emitWarning(getSemanticLocation(first));
      if (!item.second.empty)
        warning << item.second.kind << " does";
      else if (item.second.kind == "@*")
        warning << "this block never runs, because it does";
      else
        warning << "this " << item.second.kind
                << " runs only once, because it does";
      warning << " not react to changes of '" << readName(first) << "'";
    }
  if (!assignments.empty()) {
    analysis.plans.clear();
    analysis.procedural = true;
    for (auto *source : assignments)
      analysis.get(source, source);
    if (failed(analysis.solve(design)))
      return failure();
    for (auto *source : assignments) {
      auto &plan = *analysis.get(source);
      auto names = analysis.finish(plan, captures);
      sim::set<sim::metadata::InferredWait>(source->getParentOp(), names);
      if (plan.reports)
        sim::mark<sim::metadata::ReportsManagedReads>(source);
    }
  }
  return success();
}
// An isolated simulation function can also be passed directly to the unit
// pass. Its bindings are the available declaration inventory.
ArrayAttr analyzeIsolatedWait(sim::SimFuncOp function) {
  PreparedUnits units;
  ClassFields fields;
  RandomizeHooks hooks;
  PreparedCaptures captures;
  llvm::StringMap<DescriptorInfo> descriptors;
  llvm::StringMap<Operation *> symbols;
  if (auto bindings = sim::get<sim::metadata::Bindings>(function))
    for (Attribute binding : bindings)
      if (auto arg = dyn_cast<sim::ArgumentBindingAttr>(binding)) {
        auto type = function.getArgument(arg.getArgument()).getType();
        if (auto ref = dyn_cast<sim::RefType>(type))
          descriptors[arg.getPath().getValue()] = {
              DescriptorInfo::Kind::Storage, arg.getArgument(), 0,
              ref.getElementType()};
      }
  WaitNames names{units, descriptors, symbols, fields, {}, hooks, {}};
  names.plan = names.get(function, function);
  names.visit(function);
  ArrayAttr result = names.finish(*names.plan, captures);
  if (captures.passesWritableReference.contains(function))
    sim::mark<sim::metadata::PassesWritableReference>(function);
  return result;
}
} // namespace talos::simlowering
