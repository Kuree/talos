//===- PrepareWaitNames.cpp - Names in inferred event controls -----------===//

#include "PrepareCaptures.h"
#include "UnitLoweringInputs.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/SourcePurityAnalysis.h"
#include "talos/Dialect/ForeachLoopMetadata.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/SaveAndRestore.h"

using namespace mlir;
namespace talos::simlowering {
namespace {
using analysis::NameSummary;
using analysis::NameUse;
using analysis::SourceName;
using namespace semantic;
using Direction = SVArgumentDirection;

static bool containsCallWithArguments(Operation *op) {
  bool found = false;
  op->walk([&](ir::SVCallExpressionOp call) {
    if (call.getArgumentCount()) {
      found = true;
      return WalkResult::interrupt();
    }
    return WalkResult::advance();
  });
  return found;
}

static std::string readName(Operation *op) {
  if (auto text = op->getAttrOfType<StringAttr>("member_spelling");
      text && !containsCallWithArguments(op)) {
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
  bool star = false, callsTask = false;
  // Whether some of the code runs after the rest has suspended.
  bool startsLater = false;
  llvm::SmallDenseSet<StringAttr> modified;
  SmallVector<Operation *, 0> omissions;
};

struct WaitNames {
  const PreparedUnits &units;
  const llvm::StringMap<DescriptorInfo> &descriptors;
  const llvm::StringMap<Operation *> &symbols;
  const ClassFields &fields;
  ArrayRef<std::pair<Operation *, Operation *>> overrides;
  const RandomizeHooks &hooks;
  const CallEdges &callEdges;
  const llvm::DenseSet<Operation *> &runsForeignCode;
  llvm::MapVector<Operation *, std::unique_ptr<Plan>> plans;
  // A function shared by an implicit control and an assign has different
  // summaries. Only the latter follows receivers and keeps written inputs.
  bool procedural = false;
  Plan *plan = nullptr;
  bool silent = false, deferred = false, widen = false;
  bool writesOnly = false;
  sim::WaitSampleContext sampleContext = sim::WaitSampleContext::Live;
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
  void writeUnnamed() {
    (deferred ? plan->defersUnnamed : plan->writesUnnamed) = true;
  }
  void writeMember(Role role);
  void addOverrides(NameSummary::Dispatch &dispatch,
                    llvm::function_ref<void(Operation *)> add);
  void addHiddenCalls(ArrayRef<Operation *> exports);
  bool taskUpdatesLater(const Plan &control);
  LogicalResult solve(sim::SimDesignOp design);
  void visit(Operation *op, Role role = Role::Read);
  void call(SVCallExpressionOp op);
  void select(Operation *op, Role role);
  std::optional<SourceName> name(Operation *op, bool &fixed);
  std::optional<SourceName> withIndices(Operation *op, Operation *prefix,
                                        SourceName result);
  Operation *returnedName(Operation *expr);
  SourceName anyObject(Operation *op) const {
    return {plan->source,
            op,
            StringAttr::get(op->getContext(), ""),
            {},
            NameUse::Read};
  }
  SourceName receiver(Operation *op, bool &fixed);
  bool reloadable(Operation *expr,
                  SmallVectorImpl<Attribute> *locals = nullptr);
  void record(SourceName value, Role role, bool fixed = true);
  void copy(Operation *target, Operation *value = nullptr);
  void bindSources(Operation *formal, Operation *expr, bool fixedPrefix,
                   SmallVectorImpl<NameSummary::Binding> &out);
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

// Slang wraps most actuals that a built-in subroutine writes in an assignment.
// The seeds of random functions (20.14) and the messages that a mailbox method
// returns (15.4) stay bare.
static bool writesBareArgument(SVCallExpressionOp op, unsigned index) {
  StringRef name = op.getCalleeName();
  if (op.getIsSystemCall())
    return index == 0 && (name == "$random" || name.starts_with("$dist_"));
  return op.getIsBuiltinMethod() && op.getHasOutputArguments();
}

static bool handle(Operation *op) {
  return object(op) || isa_and_nonnull<VirtualInterfaceType>(typeOf(op));
}

// Only these expressions read just their operands or have a dedicated
// visitor below. A new expression may have additional dependencies (4.9.2).
static bool knownExpression(Operation *op) {
  if (!isa<SVNamedValueExpressionOp, SVHierarchicalValueExpressionOp,
           SVElementSelectExpressionOp, SVRangeSelectExpressionOp,
           SVMemberAccessExpressionOp, SVCallExpressionOp,
           SVAssignmentExpressionOp, SVBinaryExpressionOp, SVUnaryExpressionOp,
           SVConditionalExpressionOp, SVConversionExpressionOp,
           SVConcatenationExpressionOp, SVReplicationExpressionOp,
           SVStreamingConcatenationExpressionOp,
           SVSimpleAssignmentPatternExpressionOp,
           SVStructuredAssignmentPatternExpressionOp,
           SVReplicatedAssignmentPatternExpressionOp, SVIntegerLiteralOp,
           SVUnbasedUnsizedIntegerLiteralOp, SVNullLiteralOp, SVStringLiteralOp,
           SVRealLiteralOp, SVTimeLiteralOp, SVUnboundedLiteralOp,
           SVEmptyArgumentExpressionOp, SVLValueReferenceExpressionOp>(op))
    return false;
  Type type = typeOf(op);
  if (!type)
    return false;
  AttrTypeWalker walker;
  walker.addWalk([](Type t) {
    if (isa<IntegralType, TimeType, RealType, RealtimeType, ShortRealType,
            StringType, NullType, VoidType, UnboundedType, ClassHandleType,
            VirtualInterfaceType, EventType, IntegerType>(t))
      return WalkResult::skip();
    if (isa<EnumType, RangedPackedArrayType, RangedUnpackedArrayType,
            SourceAggregateType, DynArrayType, QueueType, AssocArrayType>(t))
      return WalkResult::advance();
    return WalkResult::interrupt();
  });
  return !walker.walk(type).wasInterrupted();
}

// A direct return of a captured variable supplies a name even when
// the call is skipped. Never execute a call while constructing a wait.
Operation *WaitNames::returnedName(Operation *expr) {
  auto call = dyn_cast<SVCallExpressionOp>(expr);
  if (!call || call.getIsSystemCall() || call.getHasThisClass())
    return expr;
  Operation *fn = units.resolveDirectCallee(call, symbols);
  if (!fn)
    return expr;
  Operation *result = nullptr;
  if (fn->walk([&](SVReturnStatementOp ret) {
          auto children = getChildren(ret);
          if (result || children.size() != 1)
            return WalkResult::interrupt();
          result = children.front();
          return WalkResult::advance();
        }).wasInterrupted() ||
      !result)
    return expr;
  auto ref = getBindingReference(result);
  return ref && descriptors.contains(ref->path) &&
                 typeOf(result) == typeOf(expr)
             ? result
             : expr;
}

bool WaitNames::reloadable(Operation *expr,
                           SmallVectorImpl<Attribute> *locals) {
  analysis::SourcePurityAnalysis purity(
      [&](SymbolRefAttr ref) { return symbols.lookup(ref.getLeafReference()); },
      readsRetainedStorage);
  auto captured = [&](Operation *read, Operation *, bool) {
    auto reference = getBindingReference(read);
    if (!reference)
      return false;
    if (descriptors.contains(reference->path))
      return true;
    auto path = StringAttr::get(expr->getContext(), reference->path);
    if (!locals || plan->modified.contains(path))
      return false;
    llvm::append_values(*locals, path, path);
    return true;
  };
  // The value of $ depends on the queue that it indexes (7.10.1).
  return !expr->walk([](Operation *op) {
                return isa<SVCallExpressionOp, SVUnboundedLiteralOp>(op)
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted() &&
         purity.isPureExpression(expr, captured);
}

std::optional<SourceName>
WaitNames::withIndices(Operation *op, Operation *prefix, SourceName result) {
  SmallVector<Operation *> indices;
  for (; op != prefix; op = getChildren(op).front()) {
    if (!isa<SVElementSelectExpressionOp>(op) || !getSelectIndex(op)) {
      plan->complete = false;
      return {};
    }
    indices.push_back(returnedName(getSelectIndex(op)));
  }
  SmallVector<Attribute> steps;
  if (result.members)
    llvm::append_range(steps, result.members);
  for (auto *index : llvm::reverse(indices)) {
    SmallVector<Attribute> names{index->getAttr("node_id")};
    if (reloadable(index, &names))
      steps.push_back(ArrayAttr::get(op->getContext(), names));
    else {
      plan->complete = false;
      steps.push_back(UnitAttr::get(op->getContext()));
    }
  }
  result.members = ArrayAttr::get(op->getContext(), steps);
  return result;
}

// No name shows some handles, such as the result of a function with several
// returns. A member behind one can be that of any instance of the interface
// (4.9.2, 25.9).
SourceName WaitNames::receiver(Operation *op, bool &fixed) {
  if (auto known = name(op, fixed); known && (fixed || known->members))
    return *known;
  plan->complete = false;
  fixed = true;
  return anyObject(op);
}

// Resolve an identifier before considering a receiver. A static class
// property and a field of the executing object each have a name of their own.
std::optional<SourceName> WaitNames::name(Operation *op, bool &fixed) {
  // In the expression of a modport port an empty argument stands for the
  // virtual interface that the access selects from (25.5.4).
  if (procedural && isa<SVEmptyArgumentExpressionOp>(op) && handle(op))
    for (auto *access = op->getParentOp(); access;
         access = access->getParentOp())
      if (isModportAccess(access)) {
        op = getChildren(access).front();
        break;
      }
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
    if (base == op && handle(base)) {
      if (auto *returned = returnedName(base); returned != base)
        return name(returned, fixed);
      if (isa<SVArbitrarySymbolExpressionOp>(base) && symbol) {
        fixed = true;
        return SourceName{symbol,
                          base,
                          base->getAttrOfType<StringAttr>("referenced_path"),
                          {},
                          NameUse::Read};
      }
      if (isa<SVConditionalExpressionOp>(base)) {
        // Use the same substitution for a choice of receivers as for a
        // local initialized by that choice (13.5.1).
        if (plan->locals.insert(base).second)
          bindSources(base, base, true, plan->copies);
        fixed = true;
        return SourceName{base,
                          base,
                          StringAttr::get(base->getContext(), ""),
                          {},
                          NameUse::Read};
      }
    }
    // Preserve the order of dereferences, including the receiver of a
    // method. A null symbol denotes the implicit receiver until the call
    // substitutes the actual object (8.11, 10.6).
    auto field = fields.lookup(symbol);
    auto member = dyn_cast<SVMemberAccessExpressionOp>(base);
    if (field && sim::has<sim::metadata::StaticClassProperty>(base))
      field = {};
    std::optional<std::string> key;
    if (member && !field && !isModportAccess(base)) {
      key = getVirtualInterfaceClockingSampleKey(base);
      if (!key)
        if (auto id = base->getAttrOfType<StringAttr>("member_name"))
          key = getVirtualInterfaceKey(member, id.getValue());
    }
    std::optional<SourceName> port;
    if (isModportAccess(base)) {
      port = name(getChildren(base).back(), fixed);
      if (!port || !port->members)
        return {};
    }
    if (field || key || port) {
      auto *holder = member ? getChildren(member).front() : nullptr;
      SourceName root{nullptr,
                      base,
                      StringAttr::get(op->getContext(), "this"),
                      {},
                      NameUse::Read};
      fixed = true;
      if (port)
        root = *port;
      else if (sim::has<sim::metadata::VirtualInterfaceReceiverMembers>(base))
        root = anyObject(base); // An interface inside of the selected one.
      else if (holder && !namesOwnObject(holder))
        root = receiver(holder, fixed);
      SmallVector<Attribute> steps;
      if (root.members)
        llvm::append_range(steps, root.members);
      if (field)
        steps.push_back(field);
      else if (key)
        steps.push_back(StringAttr::get(op->getContext(), *key));
      Operation *prefix = op;
      if (op != base) {
        auto part = nameVariableRead(op, base, &prefix);
        if (auto outer = dyn_cast<sim::VariableReadAttr>(steps.back()))
          part =
              selectVariableRead(decodeVariableRead(cast<sim::VariableReadAttr>(
                                     steps.pop_back_val())),
                                 part);
        if (!part.isWhole())
          steps.push_back(encodeVariableRead(op->getContext(), part));
      }
      root.members = ArrayAttr::get(op->getContext(), steps);
      if (prefix != op && handle(op))
        return withIndices(op, prefix, root);
      return root;
    }
    if (namesOwnObject(base)) {
      fixed = true;
      return SourceName{nullptr,
                        base,
                        StringAttr::get(op->getContext(), "this"),
                        {},
                        NameUse::Read};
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
  sim::WaitReadKind readKind = sim::WaitReadKind::Variable;
  if (base->hasAttr(clockingVariableAttrName)) {
    path = StringAttr::get(base->getContext(),
                           getClockingSamplePath(path.getValue()));
    readKind = sim::WaitReadKind::ClockingInput;
  } else if (auto var = dyn_cast<SVVariableSymbolOp>(symbol);
             var && var.getLifetime() != SVVariableLifetime::Static) {
    readKind = sim::WaitReadKind::Automatic;
  } else if (isa<SVPatternVarSymbolOp>(symbol)) {
    readKind = sim::WaitReadKind::Automatic;
  } else if (auto formal = dyn_cast<SVFormalArgumentSymbolOp>(symbol);
             formal && formal.getDirection() != Direction::Ref &&
             !isStaticFormal(formal)) {
    readKind = sim::WaitReadKind::Automatic;
  }
  sim::WaitSampleContext ctx = sampleContext;
  if (ctx == sim::WaitSampleContext::Sampled ||
      ctx == sim::WaitSampleContext::ValueChange) {
    if (readsDynamicContainerValue(op))
      ctx = sim::WaitSampleContext::DynamicSampled;
  }
  SourceName result{
      symbol,        op,
      path,          std::move(part),
      NameUse::Read, readKind,
      ctx,           ctx == sim::WaitSampleContext::Live ? nullptr : sample};
  if (procedural && !fixed && handle(op))
    if (auto indexed = withIndices(op, prefix, result))
      return indexed;
  return result;
}

void WaitNames::record(SourceName value, Role role, bool fixed) {
  if (procedural && value.members &&
      isa<ArrayAttr, UnitAttr>(value.members.getValue().back())) {
    auto steps = value.members.getValue();
    while (!steps.empty() && isa<ArrayAttr, UnitAttr>(steps.back()))
      steps = steps.drop_back();
    value.members = steps.empty()
                        ? ArrayAttr()
                        : ArrayAttr::get(value.path.getContext(), steps);
  }
  if (procedural && (role == Role::Target || role == Role::Update) &&
      isa_and_nonnull<SVFormalArgumentSymbolOp>(value.symbol)) {
    plan->modified.insert(value.path);
    plan->complete = false;
  }
  if (procedural && (role == Role::Target || sample))
    return;
  if (role == Role::Address || role == Role::Receiver)
    return;
  if (role != Role::Target && !writesOnly) {
    if (role == Role::Trigger) {
      value.readKind = sim::WaitReadKind::Trigger;
      if (value.members)
        plan->complete = false;
    }
    // In @*, even an out-of-range constant selection still names its whole
    // variable (IEEE 1800-2023 9.4.2.2). An unknown expression can make a
    // procedural assign or force depend on more than its operands show. For
    // always_comb only the selections that are read count (9.2.2.2.1): with
    // the rest of a struct two blocks could wake each other for ever.
    if ((plan->star && value.part.nothing) ||
        (procedural && widen && !value.members)) {
      auto whole = value;
      whole.part = {};
      plan->add(std::move(whole));
    } else
      plan->add(value);
  }
  if (!procedural && !plan->star &&
      (role == Role::Target || role == Role::Update)) {
    value.use = !fixed ? NameUse::PossibleWrite : NameUse::Write;
    value.deferred = deferred;
    value.readKind = sim::WaitReadKind::Variable;
    value.sampleContext = sim::WaitSampleContext::Live;
    value.sample = nullptr;
    plan->add(std::move(value));
  }
}

// The list has no member behind a virtual interface, but the block can also
// read the same variable by its own name (9.2.2.2.1, 25.9).
void WaitNames::writeMember(Role role) {
  if (role == Role::Target || role == Role::Update)
    writeUnnamed();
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
    if (!procedural && sim::has<sim::metadata::VirtualInterfaceStorage>(base))
      return writeMember(role), omit(base);
    auto children = getChildren(base);
    if (children.empty())
      return;
    if (!knownExpression(children.front())) {
      plan->complete = false;
      widen = true;
    }
    if (handle(children.front())) {
      if (procedural) {
        bool fixed;
        if (isModportAccess(base))
          visit(children.back(), role);
        else if (auto value = name(op, fixed))
          record(*value, role);
        else
          plan->complete = false;
        visit(children.front(), Role::Read);
        return;
      }
      if (!namesOwnObject(children.front())) {
        bool read = role != Role::Target && role != Role::Address;
        if (!object(children.front()))
          writeMember(role);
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
    // Simple bounds and indexed widths are elaboration constants (11.5.1),
    // except queue slice bounds which are run-time expressions (7.10.1).
    if (Operation *index = getSelectIndex(base))
      bounds.push_back(index);
    else if (isQueueSlice(base) && children.size() == 3) {
      bounds.push_back(children[2]);
      bounds.push_back(children[1]);
    }
    base = children.front();
  }
  if (!procedural && sim::has<sim::metadata::VirtualInterfaceStorage>(base))
    return writeMember(role), omit(base);
  if (isa_and_nonnull<ChandleType>(typeOf(base)) && role != Role::Target &&
      role != Role::Address)
    omit(base);
  bool fixed;
  if (auto value = name(op, fixed)) {
    record(std::move(*value), role, fixed);
    return;
  }
  if (op == base || isSelect(base)) {
    auto *symbol = resolve(base);
    if (!isa_and_nonnull<SVParameterSymbolOp, SVEnumValueSymbolOp,
                         SVSpecparamSymbolOp, SVIteratorSymbolOp>(symbol) &&
        !namesOwnObject(base)) {
      plan->complete = false;
      if (auto ref = getBindingReference(base);
          ref && descriptors.contains(ref->path) &&
          !isa_and_nonnull<ChandleType>(typeOf(base)))
        record({symbol,
                base,
                StringAttr::get(base->getContext(), ref->path),
                {},
                NameUse::Read},
               role);
    }
    return;
  }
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

// Copying an aggregate also copies every object or event handle inside it.
static bool containsHandle(Type type, bool procedural) {
  if (!type)
    return false;
  if (!procedural)
    return containsEventHandle(type);
  AttrTypeWalker walker;
  walker.addWalk([](Type t) {
    return isa<EventType, ClassHandleType, VirtualInterfaceType, ProcessType,
               MailboxType, SemaphoreType>(t)
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  return walker.walk(type).wasInterrupted();
}

void WaitNames::bindSources(Operation *formal, Operation *expr,
                            bool fixedPrefix,
                            SmallVectorImpl<NameSummary::Binding> &out) {
  if (!formal || !expr)
    return;
  Type exprType = typeOf(expr);
  if (!containsHandle(exprType, procedural))
    return;
  if (auto cond = dyn_cast<SVConditionalExpressionOp>(expr)) {
    auto children = getChildren(cond);
    if (children.size() >= 3) {
      bindSources(formal, children[children.size() - 2], fixedPrefix, out);
      bindSources(formal, children[children.size() - 1], fixedPrefix, out);
    }
    return;
  }
  if (isa<SVConversionExpressionOp>(expr)) {
    auto children = getChildren(expr);
    if (children.size() == 1)
      bindSources(formal, children.front(), fixedPrefix, out);
    return;
  }
  if (isa<SVSimpleAssignmentPatternExpressionOp,
          SVStructuredAssignmentPatternExpressionOp,
          SVReplicatedAssignmentPatternExpressionOp,
          SVConcatenationExpressionOp, SVReplicationExpressionOp>(expr)) {
    for (Operation *child : getChildren(expr))
      bindSources(formal, getPatternOperand(child), /*fixedPrefix=*/false, out);
    return;
  }
  bool fixed = false;
  if (auto actual = name(expr, fixed))
    out.push_back({formal, *actual, fixedPrefix && fixed, /*byRef=*/false});
  else if (procedural && !isa<SVNullLiteralOp>(expr))
    out.push_back({formal, receiver(expr, fixed), true, /*byRef=*/false});
  else
    plan->complete = false;
}

// Without a value, no name shows which handle the target gets.
void WaitNames::copy(Operation *target, Operation *value) {
  if (!target || !containsHandle(typeOf(value ? value : target), procedural))
    return;
  Operation *base = target;
  while (isSelect(base) &&
         !sim::has<sim::metadata::StaticClassProperty>(base)) {
    auto children = getChildren(base);
    if (children.empty() || handle(children.front()))
      break;
    base = children.front();
  }
  Operation *symbol = resolve(base);
  if (auto formal = getMergedFormalVariable(symbol))
    symbol = formal;
  bool local = plan->locals.contains(symbol) ||
               isa_and_nonnull<SVFormalArgumentSymbolOp>(symbol);
  if (value && (local || !handle(value)))
    bindSources(symbol, value, base == target, plan->copies);
  else if (!value && local) {
    plan->complete = false;
    plan->copies.push_back(
        {symbol, anyObject(target), /*fixed=*/true, /*byRef=*/false});
  }
}

void WaitNames::call(SVCallExpressionOp op) {
  auto args = getChildren(op);
  StringRef method = op.getCalleeName();
  // The actuals of std::randomize are on the call itself, and so are the
  // static properties that another randomize() call can write (18.4, 18.8).
  bool scopeRandomize = sim::has<sim::metadata::RandomizeScope>(op);
  if (auto props = sim::get<sim::metadata::RandomProperties>(op))
    for (auto prop : props.getAsRange<sim::RandomPropertyAttr>())
      if (prop.getPath() &&
          (scopeRandomize ? bool(prop.getSymbol()) : !plan->star))
        record({prop.getSymbol()
                    ? symbols.lookup(prop.getSymbol().getLeafReference())
                    : nullptr,
                op,
                prop.getPath(),
                {},
                NameUse::Read},
               plan->star ? Role::Read : Role::Target,
               /*fixed=*/scopeRandomize);
  if (isConstantSizeQueryCall(op)) {
    if (plan->star || procedural) {
      llvm::SaveAndRestore quiet(silent, true);
      for (auto *arg : args)
        visit(arg);
    }
    return;
  }
  if (op.getIsSystemCall() && isSampledValueFunction(method) && !args.empty()) {
    sim::WaitSampleContext nextContext = sampleContext;
    Operation *nextSample = sample;
    if (method == "$sampled") {
      if (sampleContext == sim::WaitSampleContext::Live) {
        nextContext = sim::WaitSampleContext::Sampled;
        nextSample = op.getOperation();
      }
    } else if (method == "$past") {
      if (sampleContext == sim::WaitSampleContext::Live ||
          sampleContext == sim::WaitSampleContext::Sampled) {
        nextContext = sim::WaitSampleContext::Past;
        nextSample = op.getOperation();
      } else if (sampleContext == sim::WaitSampleContext::ValueChange) {
        nextContext = sim::WaitSampleContext::Past;
      }
    } else if (sampleContext == sim::WaitSampleContext::Live ||
               sampleContext == sim::WaitSampleContext::Sampled) {
      nextContext = sim::WaitSampleContext::ValueChange;
      nextSample = op.getOperation();
    }
    llvm::SaveAndRestore savedContext(sampleContext, nextContext);
    llvm::SaveAndRestore savedSample(sample, nextSample);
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
  if (!op.getIsSystemCall() && op.getSubroutineKind() == SVSubroutineKind::Task)
    plan->callsTask = true;
  // The body of a task or an @* call is outside the inferred list.
  // Unknown builtins may inspect more than their explicit arguments.
  bool argumentsOnly = fn && !fn.getIsDpiImport().value_or(false) &&
                       (plan->star || (!procedural && !follow));
  // An isolated simulation function can already have a frozen call
  // contract. With no captures its inputs are the actual arguments.
  if (auto captures = sim::get<sim::metadata::CalleeCaptures>(op);
      !procedural && captures && captures.empty() &&
      sim::has<sim::metadata::CalleeFormals>(op))
    argumentsOnly = true;
  if (op.getIsSystemCall())
    argumentsOnly =
        analysis::SourcePurityAnalysis::isPureSystemFunction(method) ||
        isContainerQueryMethod(op) || method == "sum" || method == "$time" ||
        method == "$realtime" || method == "$display" ||
        method == "$sformatf" || (!procedural && method == "$countdrivers") ||
        // Inline constraints are explicit operands (18.7).
        (!procedural && method == "randomize");
  if (!follow && !argumentsOnly) {
    plan->complete = false;
    widen = true;
  }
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
    auto actual = this->receiver(receiver, fixed);
    bindings.push_back({nullptr, std::move(actual), fixed, true});
  }
  llvm::erase(args, receiver);
  auto order = op->getAttrOfType<DenseI64ArrayAttr>("argument_source_order");
  for (unsigned i = 0; i < args.size(); ++i) {
    unsigned n = order && order.size() == int64_t(args.size()) ? order[i] : i;
    Operation *arg = args[n];
    auto formal = n < formals.size() ? formals[n] : SVFormalArgumentSymbolOp{};
    auto dir = formal ? formal.getDirection() : Direction::In;
    bool out = dir == Direction::Out || dir == Direction::InOut;
    bool assigned = false;
    if ((out || !formal) && isa<SVAssignmentExpressionOp>(arg)) {
      auto operands = getChildren(arg);
      assigned =
          operands.size() == 2 && isa<SVEmptyArgumentExpressionOp>(operands[1]);
      if (assigned)
        arg = operands.front();
    }
    bool ref = dir == Direction::Ref;
    bool fixed;
    bool mapped = false;
    bool indirect = procedural && handle(arg);
    if (follow && !ref && containsHandle(typeOf(arg), procedural))
      bindSources(formal, arg, true, bindings);
    else if (follow && (procedural || ref)) {
      if (auto actual = name(arg, fixed);
          actual && (!indirect || fixed || actual->members)) {
        if (ref || indirect || !plan->modified.contains(actual->path)) {
          bindings.push_back({formal, *actual, fixed, ref || indirect});
          mapped = true;
        }
      } else if (indirect)
        bindings.push_back({formal, this->receiver(arg, fixed), true, true});
      else if (procedural && formal && !ref && typeOf(arg) == typeOf(formal) &&
               reloadable(arg)) {
        // An unnamed actual can still supply an index. Its node id, not
        // its value on entry, is needed to follow a later replacement.
        bindings.push_back(
            {formal, {nullptr, arg, {}, {}, NameUse::Read}, true, false});
      }
    }
    if (Operation *mutated = getMutatedReceiver(op);
        mutated && arg != mutated && containsEventHandle(typeOf(mutated)) &&
        containsEventHandle(typeOf(arg)))
      copy(mutated, arg);
    // The callee or the method chooses the handles that this variable holds.
    if (procedural && (out || ref || assigned || (!fn && !argumentsOnly) ||
                       arg == getMutatedReceiver(op)))
      copy(arg);
    Role role = Role::Read;
    if (!plan->star) {
      if (out)
        role = dir == Direction::InOut ? Role::Update : Role::Target;
      else if (mapped && ref && (procedural || !instance))
        role = Role::Address;
      else if (arg == getMutatedReceiver(op) ||
               (!procedural && !formal &&
                (assigned || writesBareArgument(op, n))))
        role = Role::Update;
      // The callee can write an actual that has no name here.
      if (ref && !mapped)
        writeUnnamed();
    }
    llvm::SaveAndRestore quiet(silent, silent || dir == Direction::Out);
    visit(arg, role);
  }
  if (!follow)
    return;
  auto &dispatch = plan->calls.emplace_back();
  auto add = [&](Operation *callee, Operation *body = nullptr) {
    auto &call = dispatch.emplace_back();
    call.callee = get(callee);
    call.method = (instance && !procedural) || writesOnly;
    call.deferred = deferred;
    if (body)
      call.receiver = getHierarchyName(body);
    if (procedural && receiver && body) {
      bool fixed;
      auto owner = name(receiver, fixed);
      auto interface = dyn_cast_or_null<VirtualInterfaceType>(typeOf(receiver));
      // Read the variables of every instance for a method of an interface
      // inside of the selected one.
      if (owner && (fixed || owner->members) && interface &&
          !sim::has<sim::metadata::VirtualInterfaceReceiverMembers>(op)) {
        std::string key;
        llvm::raw_string_ostream(key) << interface.getInterfaceName() << "\n";
        call.interfaceBody = body;
        call.interfaceKey = StringAttr::get(op.getContext(), key);
        call.interfaceHandle = std::make_unique<SourceName>(*owner);
      } else
        call.receiver = {};
    }
    // $sampled takes sampled arguments. A clocked history also reads the
    // external variables of the function at the tick (16.5.1, 16.9.3).
    if (sample && (sampleContext == sim::WaitSampleContext::Past ||
                   sampleContext == sim::WaitSampleContext::ValueChange)) {
      call.sampleContext = sampleContext;
      call.history = sample;
    }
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
      addOverrides(dispatch, add);
  } else
    for (const auto *target : targets)
      add(target->source, getInterfaceMemberOwner(target->dispatchSource));
  if (!procedural && !instance && !silent)
    plan->omissions.push_back(direct);
}

// Add each method that overrides one in the dispatch.
void WaitNames::addOverrides(NameSummary::Dispatch &dispatch,
                             llvm::function_ref<void(Operation *)> add) {
  for (unsigned i = 0; i < dispatch.size(); ++i)
    for (const auto &edge : overrides)
      if (edge.second == dispatch[i].callee->source &&
          llvm::none_of(dispatch, [&](const auto &c) {
            return c.callee->source == edge.first;
          }))
        add(edge.first);
}

// Some code runs without a call in the source: the hooks of a random member
// (18.6.2), an implicit constructor and the initializers of properties (8.7),
// what a covergroup evaluates (19.5), and the subroutines that foreign code
// calls (35.5.3). The block can write there what it also reads (9.2.2.2.1).
// Whether that code runs is not known here, so no such write is certain.
void WaitNames::addHiddenCalls(ArrayRef<Operation *> exports) {
  llvm::SmallPtrSet<Operation *, 8> known;
  for (const auto &dispatch : plan->calls)
    for (const auto &call : dispatch)
      known.insert(call.callee->source);
  SmallVector<Operation *> targets = callEdges.lookup(plan->source);
  if (runsForeignCode.contains(plan->source)) {
    plan->writesUnnamed = true;
    llvm::append_range(targets, exports);
  }
  for (Operation *target : targets) {
    // The body of a task is outside of the list, and an import has none.
    if (auto fn = dyn_cast<SVSubroutineSymbolOp>(target);
        fn && (fn.getIsDpiImport().value_or(false) ||
               fn.getSubroutineKind() == SVSubroutineKind::Task))
      continue;
    if (!known.insert(target).second)
      continue;
    for (bool later : {false, true}) {
      if (later && !plan->startsLater)
        continue;
      auto &dispatch = plan->calls.emplace_back();
      dispatch.mayDoNothing = true;
      auto add = [&](Operation *callee) {
        auto &call = dispatch.emplace_back();
        call.callee = get(callee);
        call.method = true;
        call.deferred = later;
      };
      add(target);
      addOverrides(dispatch, add);
    }
  }
}

// Whether a task that the block calls can update a variable that the block
// reads after the block has suspended: with <= (10.4.2), in a process of its
// own (9.3.2), in the action of a deferred assertion (16.4.1) or in foreign
// code. A trigger of an event is no update, so it always starts the block
// again.
bool WaitNames::taskUpdatesLater(const Plan &control) {
  llvm::SetVector<Operation *> reached;
  for (Operation *callee : callEdges.lookup(control.owner))
    if (auto fn = dyn_cast<SVSubroutineSymbolOp>(callee);
        fn && fn.getSubroutineKind() == SVSubroutineKind::Task)
      reached.insert(callee);
  if (reached.empty())
    return true;
  llvm::DenseSet<uint64_t> reads;
  for (const SourceName &name : control.names) {
    if (name.mayWrite() || name.isTrigger() ||
        control.locals.contains(name.symbol))
      continue;
    auto found = name.path ? descriptors.find(name.path) : descriptors.end();
    if (found != descriptors.end()) {
      reads.insert(found->second.id);
      continue;
    }
    // The list has no property of an object, only the static ones.
    auto property = dyn_cast_or_null<SVClassPropertySymbolOp>(name.symbol);
    if (!property || property.getLifetime() == SVVariableLifetime::Static)
      return true;
  }
  // Only a variable that is no part of an object has a descriptor.
  auto mayRead = [&](Operation *target) {
    while (isSelect(target) && !getChildren(target).empty()) {
      target = getChildren(target).front();
      if (handle(target))
        return true;
    }
    auto path = target->getAttrOfType<StringAttr>("referenced_path");
    auto found = path ? descriptors.find(path) : descriptors.end();
    return found == descriptors.end() || reads.contains(found->second.id);
  };
  for (unsigned i = 0; i < reached.size(); ++i) {
    Operation *unit = reached[i];
    if (runsForeignCode.contains(unit))
      return true;
    auto later = unit->walk([&](Operation *op) {
      bool found = false;
      if (auto assign = dyn_cast<SVAssignmentExpressionOp>(op))
        found = assign.getAssignmentKind() == SVAssignmentKind::Nonblocking &&
                mayRead(getChildren(op).front());
      else if (auto block = dyn_cast<SVBlockStatementOp>(op))
        found = block.getBlockKind() != SVStatementBlockKind::Sequential;
      else if (auto assertion = dyn_cast<SVImmediateAssertionStatementOp>(op))
        found = assertion.getIsDeferred();
      return found ? WalkResult::interrupt() : WalkResult::advance();
    });
    if (later.wasInterrupted())
      return true;
    for (Operation *callee : callEdges.lookup(unit))
      reached.insert(callee);
    for (const auto &edge : overrides)
      if (edge.second == unit)
        reached.insert(edge.first);
  }
  return false;
}

void WaitNames::visit(Operation *op, Role role) {
  if (!op || op->getName().getStringRef().starts_with("talos.sv.timing.") ||
      sim::has<sim::metadata::RandomConstraintBlock>(op))
    return;
  // The selected instance is behind the handle that the source names.
  if (!procedural && sim::has<sim::metadata::VirtualInterfaceStorage>(op))
    return writeMember(role), omit(op);
  if (auto block = dyn_cast<SVBlockStatementOp>(op);
      block && block.getBlockKind() == SVStatementBlockKind::JoinNone) {
    // A process started by a function has its own inputs (4.9.2).
    if (procedural)
      return;
    // Statements inside fork...join_none run after the enclosing procedure has
    // suspended (9.3.2, 13.4.4), so their writes are deferred like NBAs.
    llvm::SaveAndRestore deferredScope(deferred, true);
    plan->startsLater = true;
    for (Operation *child : getChildren(op))
      visit(child);
    return;
  }
  if (procedural &&
      isa<SVProceduralAssignStatementOp, SVProceduralDeassignStatementOp>(op))
    return;
  bool unknown =
      op->hasTrait<OpTrait::SemanticExpressionNode>() && !knownExpression(op);
  if (unknown)
    plan->complete = false;
  llvm::SaveAndRestore whole(widen, widen || unknown);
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
  // A pattern gives its variables values and no process writes them later, so
  // only the value that is matched is waited for (9.2.2.2.1, 12.6).
  if (isa<SVVariablePatternOp>(op)) {
    if (Operation *var = resolve(op)) {
      plan->locals.insert(var);
      copy(op);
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
  if (auto assertion = dyn_cast<SVImmediateAssertionStatementOp>(op)) {
    visit(children.front());
    // The list leaves out what an action block reads, but the block also
    // writes what its action blocks write (9.2.2.2.1). Those of a deferred
    // assertion run later (16.4.1).
    llvm::SaveAndRestore quiet(silent, true);
    llvm::SaveAndRestore unread(writesOnly,
                                writesOnly || !(plan->star || procedural));
    llvm::SaveAndRestore later(deferred, deferred || assertion.getIsDeferred());
    plan->startsLater |= deferred;
    for (auto *child : llvm::drop_begin(children))
      visit(child);
    return;
  }
  bool statement = isa_and_nonnull<SVExpressionStatementOp>(op->getParentOp());
  if (auto loop = dyn_cast_or_null<SVForLoopStatementOp>(op->getParentOp()))
    statement = !loop.getHasCondition() ||
                getChildren(loop)[loop.getInitializerCount()] != op;
  if (auto assign = dyn_cast<SVAssignmentExpressionOp>(op)) {
    auto *target = children[assign.getHasTimingControl() ? 1 : 0];
    if (plan->star && !assign.getOperatorKind()) {
      copy(target, children.back());
      visit(children.back());
      return visit(target, Role::Target);
    }
    {
      llvm::SaveAndRestore deferredScope(
          deferred, deferred || assign.getAssignmentKind() ==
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
      if (with) {
        // Streaming with-range bounds and widths are run-time expressions
        // (11.4.14.4).
        Operation *range = children[i++];
        if (isa<SVElementSelectExpressionOp, SVRangeSelectExpressionOp>(
                range)) {
          SmallVector<Operation *> operands = getChildren(range);
          for (Operation *bound : llvm::drop_begin(operands))
            visit(bound);
        } else {
          visit(range);
        }
      }
    }
    return;
  }
  if (isConstCast(op)) {
    llvm::SaveAndRestore savedContext(sampleContext,
                                      sim::WaitSampleContext::Live);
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

// A straight-line, read-only evaluation visits every member it names
// and cannot rebind its receivers (4.9.2). For an indexed property this
// lets the evaluator supply the actual field without compiling the index
// a second time. Short circuiting, writes and dispatch need the full path.
static bool eagerReads(Operation *op) {
  if (auto binary = dyn_cast<SVBinaryExpressionOp>(op)) {
    using K = SVBinaryOperator;
    auto kind = binary.getOperatorKind();
    if (kind == K::LogicalAnd || kind == K::LogicalOr ||
        kind == K::LogicalImplication)
      return false;
  } else if (!isa<SVConversionExpressionOp, SVMemberAccessExpressionOp,
                  SVElementSelectExpressionOp, SVRangeSelectExpressionOp,
                  SVNamedValueExpressionOp, SVHierarchicalValueExpressionOp,
                  SVIntegerLiteralOp, SVUnbasedUnsizedIntegerLiteralOp,
                  SVConcatenationExpressionOp, SVReturnStatementOp>(op))
    return false;
  return llvm::all_of(getChildren(op), eagerReads);
}

static bool reportsAllFields(Plan &control) {
  auto call = dyn_cast<SVCallExpressionOp>(control.source);
  if (!call || call.getHasThisClass() || call.getArgumentCount() ||
      control.calls.size() != 1 || control.calls.front().size() != 1)
    return false;
  auto body = getChildren(control.calls.front().front().callee->source);
  llvm::erase_if(body, [](Operation *op) {
    auto var = dyn_cast<SVVariableSymbolOp>(op);
    return var && var.getIsCompilerGenerated() && getChildren(var).empty();
  });
  return body.size() == 1 && isa<SVReturnStatementOp>(body.front()) &&
         eagerReads(body.front());
}

// Compare paths in storage coordinates. A written path that covers a read
// excludes it. A partial write below a container or element read keeps the
// whole container or element as an input and suppresses the block's own
// writes to it (9.2.2.2.1).
ArrayAttr WaitNames::finish(Plan &control, PreparedCaptures &captures) {
  Builder b(control.source->getContext());
  if (procedural) {
    // The holder and its contents can both change. Keep the path to each
    // member with its own root, including through ref and value arguments.
    std::optional<bool> eager;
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
      if (read.path.empty()) {
        // The evaluator reports what it reads up to the first interface.
        read.source = control.source;
        auto steps = read.members.getValue().drop_while(
            [](Attribute step) { return !isa<StringAttr>(step); });
        if (steps.empty())
          continue;
        read.members = b.getArrayAttr(steps);
      }
      if (isa<FlatSymbolRefAttr>(read.members.getValue().back()) &&
          llvm::any_of(read.members, llvm::IsaPred<ArrayAttr>)) {
        if (!eager)
          eager = reportsAllFields(control);
        if (*eager) {
          control.complete = false;
          continue;
        }
      }
      auto subscription =
          sim::waitSubscriptionFor(read.readKind, read.sampleContext);
      auto root = sim::WaitNameAttr::get(
          b.getContext(), read.path,
          encodeVariableRead(b.getContext(), read.part),
          b.getStringAttr(sim::waitUseSpec(subscription.use).attrName),
          getSemanticLocation(read.source), {}, {});
      SmallVector<Attribute> path{root};
      for (Attribute step : read.members) {
        if (auto index = dyn_cast<ArrayAttr>(step))
          for (unsigned i = 2; i < index.size(); i += 2)
            if (auto path = dyn_cast<StringAttr>(index[i]);
                path && !descriptors.contains(path.getValue()))
              step = b.getUnitAttr();
        path.push_back(step);
      }
      if (llvm::is_contained(path, b.getUnitAttr())) {
        control.complete = false;
        if (isa<UnitAttr>(path.back()))
          continue;
      }
      paths.insert(b.getArrayAttr(path));
    }
    if (!paths.empty())
      sim::set<sim::metadata::CalleeReadCaptures>(
          control.source->getParentOp(), b.getArrayAttr(paths.getArrayRef()));
    llvm::erase_if(control.names, [&](const auto &n) {
      return n.members || n.sample || n.mayWrite() || !n.symbol ||
             n.path.empty();
    });
    // A single subscription suffices for several parts of one variable.
    // Keep trigger paths separate, since they also name the event itself.
    llvm::SmallDenseSet<StringAttr> seen, multiple;
    for (auto &n : control.names)
      if (!n.isTrigger() && !seen.insert(n.path).second)
        multiple.insert(n.path);
    for (auto &n : control.names)
      if (!n.isTrigger() && multiple.contains(n.path))
        n.part = {};
  }
  // A star names whole variables, also when a member of a union converts the
  // bits that it reads (7.3.1, 9.4.2.2).
  if (control.star)
    for (auto &name : control.names)
      name.part = {};
  // Expand each read through the wait-read table so coalescing, write
  // exclusion, and serialization share one definition of wait kinds
  // (15.5.3, 16.5.1, 16.9.3).
  struct Entry {
    Operation *symbol, *source;
    StringAttr path;
    VariableRead part;
    bool writes = false;
    bool deferred = false;
    sim::WaitUse use = sim::WaitUse::Value;
    Operation *site = nullptr;
  };
  SmallVector<Entry> entries;
  auto addEntry = [&](const SourceName &name, sim::WaitUse use) {
    const auto &spec = sim::waitUseSpec(use);
    entries.push_back({name.symbol, name.source, name.path, name.part,
                       /*writes=*/false, /*deferred=*/false, use,
                       spec.requiresSite ? name.sample : nullptr});
  };
  // A task that a block calls writes in the same process, but not for the
  // block (9.2.2.2.1), so the wait cannot tell the later updates of the two
  // apart. Such a block does not wait for what it may write with <= itself.
  bool callsTask = control.callsTask && control.owner && !control.star;
  bool dropsTargets = callsTask && taskUpdatesLater(control);
  // The list leaves out each variable that is declared in a function that the
  // block calls (9.2.2.2.1 a). Only a hierarchical name reaches one from here.
  // A function that the block only might call takes nothing out, but may write
  // its variable.
  llvm::SmallPtrSet<const NameSummary *, 8> called, maybeCalled;
  SmallVector<const SourceName *> calleeWrites;
  auto collectCalled = [&](auto &reached, bool certain) {
    SmallVector<const NameSummary *> pending{&control};
    reached.insert(&control);
    while (!pending.empty())
      for (const auto &dispatch : pending.pop_back_val()->calls) {
        if (certain && (dispatch.mayDoNothing ||
                        llvm::count_if(dispatch, [](const auto &call) {
                          return !call.sameAlternative;
                        }) != 1))
          continue;
        for (const auto &call : dispatch)
          if (reached.insert(call.callee).second)
            pending.push_back(call.callee);
      }
  };
  auto declaredInCallee = [&](Operation *symbol) {
    auto function =
        symbol ? symbol->getParentOfType<SVSubroutineSymbolOp>() : nullptr;
    if (!function || control.star || procedural)
      return false;
    if (called.empty()) {
      collectCalled(called, /*certain=*/true);
      collectCalled(maybeCalled, /*certain=*/false);
    }
    auto declares = [&](const NameSummary *callee) {
      return callee->source == function;
    };
    if (llvm::any_of(called, declares))
      return true;
    for (const NameSummary *callee :
         llvm::make_filter_range(maybeCalled, declares))
      for (const SourceName &write : callee->names)
        if (write.mayWrite() && write.symbol == symbol)
          calleeWrites.push_back(&write);
    return false;
  };
  if (dropsTargets)
    captures.callsTask.insert(control.owner);
  else if (callsTask)
    captures.passesWritableReference.insert(control.owner);
  for (auto &name : control.names) {
    if (name.part.nothing)
      continue;
    if (name.use == NameUse::PossibleWrite && !(dropsTargets && name.deferred))
      continue;
    if (name.mayWrite()) {
      entries.push_back({name.symbol, name.source, name.path, name.part,
                         /*writes=*/true, name.deferred, sim::WaitUse::Value,
                         nullptr});
      continue;
    }
    if (control.locals.contains(name.symbol) || declaredInCallee(name.symbol))
      continue;
    auto ctx = name.sampleContext;
    if (ctx == sim::WaitSampleContext::Sampled ||
        ctx == sim::WaitSampleContext::ValueChange) {
      auto storage = descriptors.find(name.path.getValue());
      if (!name.part.keys.empty() ||
          (storage != descriptors.end() &&
           sim::containsSequentialContainer(storage->second.type)))
        ctx = sim::WaitSampleContext::DynamicSampled;
    }
    auto subscription = sim::waitSubscriptionFor(name.readKind, ctx);
    addEntry(name, subscription.use);
    if (subscription.alsoHistory)
      addEntry(name, sim::WaitUse::History);
  }
  // Coalesce adjacent packed ranges, preserving gaps and conversions.
  // A whole read also covers every narrower read of the same kind.
  using CoalesceKey = std::tuple<const void *, uint8_t, const void *>;
  llvm::DenseMap<CoalesceKey, SmallVector<size_t, 2>> coalesceGroups;
  for (size_t i = 0; i < entries.size(); ++i) {
    auto &a = entries[i];
    if (a.writes || a.part.nothing || !a.part.keys.empty())
      continue;
    uint8_t flags = (static_cast<uint8_t>(a.use) << 1) |
                    uint8_t(a.part.parts.front().toBits);
    CoalesceKey key{a.path.getAsOpaquePointer(), flags, a.site};
    coalesceGroups[key].push_back(i);
  }
  for (auto &groupEntry : coalesceGroups) {
    auto &group = groupEntry.second;
    if (group.size() < 2)
      continue;
    llvm::sort(group, [&](size_t lhsIdx, size_t rhsIdx) {
      const auto &x = entries[lhsIdx].part.parts.front();
      const auto &y = entries[rhsIdx].part.parts.front();
      if (x.offset != y.offset)
        return x.offset < y.offset;
      return x.width > y.width;
    });
    size_t curIdx = group[0];
    auto rangeEnd = [](const analysis::SensitivityRead &r) {
      return r.offset + std::min(r.width, UINT64_MAX - r.offset);
    };
    uint64_t curEnd = rangeEnd(entries[curIdx].part.parts.front());
    for (size_t k = 1; k < group.size(); ++k) {
      size_t nextIdx = group[k];
      auto &x = entries[curIdx].part.parts.front();
      auto &y = entries[nextIdx].part.parts.front();
      if (y.offset <= curEnd) {
        uint64_t nextEnd = rangeEnd(y);
        if (nextEnd > curEnd) {
          curEnd = nextEnd;
          if (x.width != UINT64_MAX || x.offset != 0)
            x.width = curEnd - x.offset;
        }
        entries[nextIdx].part.nothing = true;
      } else {
        curIdx = nextIdx;
        curEnd = rangeEnd(y);
      }
    }
  }

  // Bucket entries by canonical storage identity so disjoint variables never
  // compare pairwise.
  using StorageKey = std::tuple<unsigned, uint64_t, const void *>;
  struct EntryInfo {
    const DescriptorInfo *desc = nullptr;
    uint64_t span = UINT64_MAX;
    StorageKey storageKey{0, 0, nullptr};
  };
  SmallVector<EntryInfo> infos(entries.size());
  llvm::DenseMap<StorageKey, SmallVector<size_t, 2>> buckets;
  buckets.reserve(entries.size());
  for (size_t i = 0; i < entries.size(); ++i) {
    if (entries[i].part.nothing)
      continue;
    auto &info = infos[i];
    auto found = descriptors.find(entries[i].path.getValue());
    if (found != descriptors.end()) {
      info.desc = &found->second;
      info.span = sim::getProvenanceSpan(info.desc->type).value_or(UINT64_MAX);
      info.storageKey = {static_cast<unsigned>(info.desc->kind) + 1,
                         info.desc->id,
                         info.desc->rootType.getAsOpaquePointer()};
    } else {
      info.storageKey = {0, 0, entries[i].path.getAsOpaquePointer()};
    }
    buckets[info.storageKey].push_back(i);
  }

  // For large buckets on one storage (e.g. thousands of bit-selects of one
  // vector), pre-normalize finite key-less writes and raw/trigger reads into
  // sorted range lists for O(log K) queries.
  struct LargeBucketIndex {
    analysis::Ranges rootWrites;
    analysis::Ranges deferredRootWrites;
    analysis::Ranges triggerReads;
    llvm::DenseMap<std::pair<uint8_t, const void *>, analysis::Ranges> rawReads;
    SmallVector<size_t, 0> special;
    llvm::DenseMap<Attribute, SmallVector<size_t, 1>> keyedReads;
  };
  llvm::DenseMap<StorageKey, LargeBucketIndex> largeBuckets;
  auto getLargeBucket =
      [&](const StorageKey &key,
          ArrayRef<size_t> bucket) -> const LargeBucketIndex & {
    auto [it, inserted] = largeBuckets.try_emplace(key);
    if (!inserted)
      return it->second;
    LargeBucketIndex &idx = it->second;
    for (size_t otherIdx : bucket) {
      const auto &other = entries[otherIdx];
      const auto &otherInfo = infos[otherIdx];
      if (!other.part.keys.empty()) {
        if (other.writes)
          idx.special.push_back(otherIdx);
        else
          idx.keyedReads[other.part.keys.front()].push_back(otherIdx);
        continue;
      }
      auto interval = other.part.parts.back();
      if (interval.width == UINT64_MAX && otherInfo.desc)
        interval.width = otherInfo.span;
      if (interval.width == UINT64_MAX) {
        idx.special.push_back(otherIdx);
        continue;
      }
      uint64_t z = otherInfo.desc ? otherInfo.desc->viewOffset : 0;
      uint64_t low = z + interval.offset;
      uint64_t end = low + std::min(interval.width, UINT64_MAX - low);
      if (low >= end)
        continue;
      analysis::Range r{0, low, end - low};
      if (other.writes) {
        idx.rootWrites.push_back(r);
        if (other.deferred)
          idx.deferredRootWrites.push_back(r);
      } else {
        if (!interval.toBits)
          idx.rawReads[{static_cast<uint8_t>(other.use), other.site}].push_back(
              r);
        if (other.use == sim::WaitUse::Trigger)
          idx.triggerReads.push_back(r);
      }
    }
    analysis::normalize(idx.rootWrites);
    analysis::normalize(idx.deferredRootWrites);
    analysis::normalize(idx.triggerReads);
    for (auto &rawEntry : idx.rawReads)
      analysis::normalize(rawEntry.second);
    return idx;
  };

  SmallVector<Attribute> result;
  using ResultKey = std::tuple<Attribute, Attribute, Attribute, Attribute>;
  llvm::DenseSet<ResultKey> seenResult;
  auto &roots = captures.descriptors[control.owner];
  llvm::StringSet<> seenRoots;
  for (const auto &r : roots)
    seenRoots.insert(r.first);

  for (size_t readIdx = 0; readIdx < entries.size(); ++readIdx) {
    auto &read = entries[readIdx];
    if (read.writes || read.part.nothing)
      continue;
    StringRef path = read.path.getValue();
    const auto &readInfo = infos[readIdx];
    const DescriptorInfo *storage = readInfo.desc;
    auto &last = read.part.parts.back();
    uint64_t width = last.width;
    if (width == UINT64_MAX && storage && read.part.keys.empty())
      width = readInfo.span;
    analysis::Ranges omitted;
    bool selfWritten = false;
    bool selfWrittenDeferred = false;
    auto compareOther = [&](size_t otherIdx) {
      if (otherIdx == readIdx)
        return;
      const auto &other = entries[otherIdx];
      if (other.part.nothing)
        return;
      bool common = other.use == read.use && other.site == read.site;
      if (!other.writes && !common &&
          !(other.use == sim::WaitUse::Trigger &&
            read.use == sim::WaitUse::Value))
        return;
      uint64_t a = 0, z = 0;
      if (other.path != read.path) {
        const DescriptorInfo *alias = infos[otherIdx].desc;
        if (!storage || !alias || alias->kind != storage->kind ||
            alias->id != storage->id || alias->rootType != storage->rootType)
          return;
        // viewOffset includes both the aggregate indices and packed offset.
        a = storage->viewOffset;
        z = alias->viewOffset;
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
        if (other.writes &&
            (level > 0 ||
             (level == lhs.keys.size()
                  ? z + rhs.parts[0].offset >= a + last.offset &&
                        z + rhs.parts[0].offset - (a + last.offset) < width
                  : a + lhs.parts[0].offset == z + rhs.parts[0].offset))) {
          selfWritten = true;
          selfWrittenDeferred |= other.deferred;
        }
        return;
      }
      if (!other.writes && level == lhs.keys.size() && common &&
          (rhs.parts.back().toBits || !last.toBits))
        return;
      auto interval = rhs.parts.back();
      if (interval.width == UINT64_MAX && !level && infos[otherIdx].desc)
        interval.width = infos[otherIdx].span;
      uint64_t low = z + interval.offset;
      uint64_t end = low + std::min(interval.width, UINT64_MAX - low);
      low = std::max(low, a);
      if (low >= end)
        return;
      if (level < lhs.keys.size()) {
        if (low <= a + lhs.parts[level].offset &&
            end > a + lhs.parts[level].offset)
          omitted.push_back({0, 0, UINT64_MAX});
      } else if (!lhs.keys.empty() || width == UINT64_MAX) {
        uint64_t readEnd =
            last.offset + std::min(width, UINT64_MAX - last.offset);
        uint64_t relLow = low - a;
        uint64_t relEnd = end - a;
        if (relLow <= last.offset && relEnd >= readEnd)
          omitted.push_back({0, 0, UINT64_MAX});
        else if (other.writes && relLow < readEnd && relEnd > last.offset) {
          selfWritten = true;
          selfWrittenDeferred |= other.deferred;
        }
      } else
        omitted.push_back({0, low - a, end - low});
    };

    const auto &bucket = buckets[readInfo.storageKey];
    if (bucket.size() <= 16) {
      for (size_t otherIdx : bucket)
        compareOther(otherIdx);
    } else {
      const LargeBucketIndex &idx = getLargeBucket(readInfo.storageKey, bucket);
      for (size_t otherIdx : idx.special)
        compareOther(otherIdx);
      if (!read.part.keys.empty()) {
        auto keyedIt = idx.keyedReads.find(read.part.keys.front());
        if (keyedIt != idx.keyedReads.end())
          for (size_t otherIdx : keyedIt->second)
            compareOther(otherIdx);
      }
      uint64_t a = storage ? storage->viewOffset : 0;
      auto queryRanges = [&](const analysis::Ranges &ranges, bool isWrite,
                             bool deferredWrite = false) {
        if (ranges.empty())
          return;
        if (!read.part.keys.empty()) {
          uint64_t pt = a + read.part.parts[0].offset;
          auto it =
              std::lower_bound(ranges.begin(), ranges.end(), pt,
                               [](const analysis::Range &r, uint64_t target) {
                                 return r.low + r.width <= target;
                               });
          if (it != ranges.end() && it->low <= pt && pt < it->low + it->width)
            omitted.push_back({0, 0, UINT64_MAX});
          return;
        }
        uint64_t readLow = a + last.offset;
        uint64_t readEnd = readLow + std::min(width, UINT64_MAX - readLow);
        auto it =
            std::lower_bound(ranges.begin(), ranges.end(), readLow,
                             [](const analysis::Range &r, uint64_t target) {
                               return r.low + r.width <= target;
                             });
        for (; it != ranges.end() && it->low < readEnd; ++it) {
          uint64_t low = std::max(it->low, a);
          uint64_t end = it->low + it->width;
          if (low >= end)
            continue;
          if (width == UINT64_MAX) {
            uint64_t relLow = low - a;
            uint64_t relEnd = end - a;
            if (relLow <= last.offset && relEnd >= UINT64_MAX) {
              if (!deferredWrite)
                omitted.push_back({0, 0, UINT64_MAX});
            } else if (isWrite && relLow < UINT64_MAX && relEnd > last.offset) {
              selfWritten = true;
              selfWrittenDeferred |= deferredWrite;
            }
          } else if (!deferredWrite) {
            omitted.push_back({0, low - a, end - low});
          }
        }
      };
      queryRanges(idx.rootWrites, /*isWrite=*/true);
      if (!idx.deferredRootWrites.empty() && width == UINT64_MAX)
        queryRanges(idx.deferredRootWrites, /*isWrite=*/true,
                    /*deferredWrite=*/true);
      if (last.toBits || !read.part.keys.empty()) {
        auto rawIt =
            idx.rawReads.find({static_cast<uint8_t>(read.use), read.site});
        if (rawIt != idx.rawReads.end())
          queryRanges(rawIt->second, /*isWrite=*/false);
      }
      if (read.use == sim::WaitUse::Value)
        queryRanges(idx.triggerReads, /*isWrite=*/false);
    }
    analysis::normalize(omitted);
    analysis::Ranges whole{{0, last.offset, width}};
    analysis::Ranges remaining = analysis::subtract(whole, omitted);
    if (selfWritten && !remaining.empty() && control.owner) {
      captures.passesWritableReference.insert(control.owner);
      if (selfWrittenDeferred && !dropsTargets)
        captures.ignoresOwnUpdates.insert(control.owner);
    }
    const auto &spec = sim::waitUseSpec(read.use);
    auto site = spec.requiresSite && read.site
                    ? read.site->getAttrOfType<IntegerAttr>("node_id")
                    : IntegerAttr();
    for (auto range : remaining) {
      VariableRead part = read.part;
      if (range.width != width)
        part.parts.back() = {range.low, range.width, last.toBits};
      auto field = !storage ? fields.lookup(read.symbol) : FlatSymbolRefAttr();
      auto attr = sim::WaitNameAttr::get(
          b.getContext(), read.path, encodeVariableRead(b.getContext(), part),
          b.getStringAttr(spec.attrName), getSemanticLocation(read.source),
          field, site);
      if (seenResult.insert({read.path, attr.getPart(), attr.getUse(), site})
              .second)
        result.push_back(attr);
      if (storage && seenRoots.insert(path).second)
        roots.emplace_back(path.str(), *storage);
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
  if (!control.star && !procedural && control.owner && !result.empty()) {
    bool overlapsBlocking = control.writesUnnamed,
         overlapsDeferred = control.defersUnnamed;
    for (const SourceName &write : control.names)
      if (write.use == NameUse::PossibleWrite &&
          !control.locals.contains(write.symbol))
        calleeWrites.push_back(&write);
    for (const SourceName *pending : calleeWrites) {
      const SourceName &write = *pending;
      if (llvm::any_of(result, [&](Attribute attr) {
            return overlapsWatch(write, cast<sim::WaitNameAttr>(attr));
          })) {
        if (write.deferred)
          overlapsDeferred = true;
        else
          overlapsBlocking = true;
      }
    }
    if (overlapsBlocking || overlapsDeferred)
      captures.passesWritableReference.insert(control.owner);
    if (overlapsDeferred && !dropsTargets)
      captures.ignoresOwnUpdates.insert(control.owner);
  }
  return b.getArrayAttr(result);
}

LogicalResult WaitNames::solve(sim::SimDesignOp design) {
  SmallVector<NameSummary *> summaries;
  SmallVector<Operation *> exports;
  for (const auto &unit : units.units)
    if (unit.source->hasAttr("dpi_export_c_identifier"))
      exports.push_back(unit.source);
  for (unsigned i = 0; i < plans.size(); ++i) {
    plan = plans.begin()[i].second.get();
    plan->complete = true;
    visit(plan->star ? plan->source->getNextNode() : plan->source);
    if (!plan->star || !plan->copies.empty())
      summaries.push_back(plan);
    if (!plan->star) {
      auto found = hooks.find(plan->source);
      if (found != hooks.end())
        for (auto &families : found->second) {
          auto &dispatch = plan->calls.emplace_back();
          for (auto &family : families) {
            dispatch.mayDoNothing |= family.empty();
            for (auto [index, hook] : llvm::enumerate(family))
              dispatch.push_back({get(hook), {}, {}, true, index != 0});
          }
        }
      if (!procedural)
        addHiddenCalls(exports);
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
                 const RandomizeHooks &hooks, const CallEdges &callEdges,
                 PreparedCaptures &captures) {
  WaitNames analysis{
      units,     descriptors, symbols,   fields,
      overrides, hooks,       callEdges, captures.mayRunForeignCode,
      {}};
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
      if (!plan.complete)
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
  CallEdges callEdges;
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
  WaitNames names{units, descriptors, symbols,   fields,
                  {},    hooks,       callEdges, captures.mayRunForeignCode,
                  {}};
  names.plan = names.get(function, function);
  names.visit(function);
  ArrayAttr result = names.finish(*names.plan, captures);
  if (captures.passesWritableReference.contains(function))
    sim::mark<sim::metadata::PassesWritableReference>(function);
  if (captures.callsTask.contains(function))
    sim::mark<sim::metadata::CallsTask>(function);
  if (captures.ignoresOwnUpdates.contains(function))
    ::talos::schedule::set<schedule::metadata::ownUpdatesIgnoredWait>(
        function, OpBuilder(function).getUnitAttr());
  return result;
}
} // namespace talos::simlowering
