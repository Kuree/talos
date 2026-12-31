//===- PostponedChangeAnalysis.cpp - Changes that $strobe can't make -----===//

#include "talos/Analysis/PostponedChangeAnalysis.h"
#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::analysis {

using namespace sim;

namespace {

/// Whether `source` reads an element or member of its first operand.
bool isSelection(Operation *source) {
  return isa<SimContainerReadOp, SimAssocReadOp, SimAssocTryReadOp,
             SimAggregateExtractOp, SimArrayDynExtractOp, SimUnionExtractOp>(
      source);
}

/// Look through element selections. A new empty backing container on
/// the null edge still belongs to the variable being accessed.
Value arraySource(Value value) {
  while (Operation *source = value.getDefiningOp()) {
    if (isSelection(source)) {
      value = source->getOperand(0);
      continue;
    }
    if (isa<SimContainerCreateOp, SimAssocCreateOp>(source)) {
      Block *block = source->getBlock();
      Block *pred = block->getSinglePredecessor();
      auto test =
          pred ? dyn_cast<cf::CondBranchOp>(pred->getTerminator()) : nullptr;
      auto next = dyn_cast<cf::BranchOp>(block->getTerminator());
      if (test && next && test.getTrueDest() == block &&
          test.getFalseDest() == next.getDest())
        if (auto missing =
                test.getCondition().getDefiningOp<SimManagedIsNullOp>())
          for (auto [newValue, old] :
               llvm::zip(next.getDestOperands(), test.getFalseDestOperands()))
            if (newValue == value && old == missing.getInput())
              return old;
    }
    break;
  }
  return value;
}

Value loadedFrom(Value value) {
  auto source = value.getDefiningOp();
  if (isa_and_nonnull<SimRefLoadOp, SimArgumentRefLoadOp, SimManagedLoadOp,
                      SimManagedElementLoadOp>(source))
    return source->getOperand(0);
  return {};
}

template <typename Visit> void incomingArrays(BlockArgument arg, Visit visit) {
  Block *block = arg.getOwner();
  for (auto it = block->pred_begin(); it != block->pred_end(); ++it) {
    auto branch = cast<BranchOpInterface>((*it)->getTerminator());
    unsigned index = it.getSuccessorIndex();
    visit(branch, index,
          branch.getSuccessorOperands(index)[arg.getArgNumber()]);
  }
}

/// A null entry represents a private temporary or a by-value parameter.
llvm::SmallSetVector<Value, 4> arrayHolders(Value array) {
  llvm::SmallSetVector<Value, 4> holders;
  SmallVector<Value> pending{array};
  llvm::SmallPtrSet<Value, 8> seen;
  while (!pending.empty()) {
    Value value = arraySource(pending.pop_back_val());
    if (!seen.insert(value).second)
      continue;
    if (auto arg = dyn_cast<BlockArgument>(value);
        arg && !arg.getOwner()->isEntryBlock())
      incomingArrays(
          arg, [&](auto, unsigned, Value input) { pending.push_back(input); });
    else if (auto select = value.getDefiningOp<arith::SelectOp>()) {
      pending.push_back(select.getTrueValue());
      pending.push_back(select.getFalseValue());
    } else
      holders.insert(loadedFrom(value));
  }
  return holders;
}

Value asArgument(OpBuilder &builder, Location loc, Value target) {
  if (auto type = dyn_cast<ManagedRefType>(target.getType()))
    return SimArgumentRefFromManagedOp::create(
        builder, loc,
        ArgumentRefType::get(builder.getContext(), type.getElementType()),
        target);
  if (auto type = dyn_cast<RefType>(target.getType()))
    return SimArgumentRefFromRefOp::create(
        builder, loc,
        ArgumentRefType::get(builder.getContext(), type.getElementType()),
        target);
  return target;
}

/// Carry the selected owner alongside an array through the same joins.
/// Owners can have different types, so carry a null reference on paths
/// where this owner was not selected. A loop can feed its own argument.
Value selectedOwner(Value array, Value owner, Operation *at) {
  OpBuilder builder(owner.getContext());
  if (auto arg = dyn_cast<BlockArgument>(owner))
    builder.setInsertionPointToStart(arg.getOwner());
  else
    builder.setInsertionPointAfter(owner.getDefiningOp());
  Value reference = asArgument(builder, at->getLoc(), owner);
  auto type = cast<ArgumentRefType>(reference.getType());
  DenseMap<Value, Value> merged;
  auto project = [&](auto &self, Value value, Operation *before) -> Value {
    value = arraySource(value);
    if (loadedFrom(value) == owner)
      return reference;
    OpBuilder where(before);
    if (auto select = value.getDefiningOp<arith::SelectOp>()) {
      Value yes = self(self, select.getTrueValue(), before);
      Value no = self(self, select.getFalseValue(), before);
      return arith::SelectOp::create(where, before->getLoc(),
                                     select.getCondition(), yes, no);
    }
    if (auto arg = dyn_cast<BlockArgument>(value);
        arg && !arg.getOwner()->isEntryBlock()) {
      if (Value found = merged.lookup(arg))
        return found;
      Value result = arg.getOwner()->addArgument(type, arg.getLoc());
      merged[arg] = result;
      incomingArrays(
          arg, [&](BranchOpInterface branch, unsigned i, Value incoming) {
            Value input = self(self, incoming, branch.getOperation());
            branch.getSuccessorOperands(i).append(input);
          });
      return result;
    }
    Value absent = SimRefNullOp::create(
        where, before->getLoc(),
        RefType::get(where.getContext(), type.getElementType()));
    return asArgument(where, before->getLoc(), absent);
  };
  return project(project, array, at);
}

struct Effect {
  Value reference;
  StringRef action;
  bool scheduled = false;
};

Effect getEffect(Operation *operation, bool root) {
  // Only the monitor itself may wait for a new evaluation (21.2.3).
  if (isa<SimSuspendDelayOp>(operation) ||
      (!root && isTypedSuspensionOp(operation)))
    return {{}, "waits"};
  return llvm::TypeSwitch<Operation *, Effect>(operation)
      .Case<SimRefStoreOp, SimArgumentRefStoreOp, SimManagedStoreOp,
            SimManagedElementStoreOp, SimManagedBitsDynStoreOp,
            SimContainerNotifyOwnerOp>(
          [](auto store) { return Effect{store.getReference(), {}}; })
      .Case([](SimRefCopyOp op) { return Effect{op.getDestination(), {}}; })
      .Case<SimManagedNBAEnqueueOp, SimManagedNBAEnqueueMaskedOp,
            SimReferencePathNBAEnqueueOp, SimContinuousUpdateOp,
            SimDriverDriveOp, SimDriverDriveInertialOp,
            SimRefStoreProceduralPathOp, SimProceduralPathRegisterOp,
            SimDriverDriveInertialStrengthPairOp, SimDriverDriveDelayedNetOp,
            SimDriverDriveChangedOp, SimMosDriveDelayedOp, SimNBAEnqueueOp,
            SimNetWriteOp, SimOverrideOp, SimDynamicOverrideOp,
            SimReleaseOverrideOp>(
          [](Operation *) { return Effect{{}, {}, true}; })
      .Case([](SimEventTriggerOp) { return Effect{{}, "triggers an event"}; })
      .Case([](SimSpawnOp) { return Effect{{}, "starts a process"}; })
      .Case([](SimRandomSetStateOp) {
        return Effect{{}, "changes the state of a random number generator"};
      })
      .Case<SimProcessControlOp, SimProcessSetRandomStateOp>([](Operation *op) {
        if (!op->getOperand(0).getDefiningOp<SimProcessCurrentOp>())
          return Effect{};
        return Effect{{},
                      isa<SimProcessControlOp>(op)
                          ? "controls a process"
                          : "changes the state of a random number generator"};
      })
      // Built-in objects check the actual handle in their runtime entry points.
      .Case<SimContainerSwapOp, SimContainerDeleteOp, SimContainerWriteOp,
            SimContainerImportFixedOp, SimQueuePopOp, SimQueuePushBackOp>(
          [](auto op) { return Effect{op.getContainer(), {}}; })
      .Case<SimQueueDeleteOp, SimQueueInsertOp>(
          [](auto op) { return Effect{op.getQueue(), {}}; })
      .Case<SimAssocWriteOp, SimAssocDeleteOp, SimAssocSetDefaultOp>(
          [](auto op) { return Effect{op.getArray(), {}}; })
      .Default([](Operation *) { return Effect{}; });
}

/// An evaluation cannot write to the design (4.4.2.9). Reachability tells
/// us where to put checks. Only a direct, unconditional path to a known
/// design variable justifies an error before the simulation starts.
class PostponedChanges {
public:
  PostponedChanges(SimFuncOp root, DesignOrigins &design,
                   DenseSet<std::pair<Operation *, Value>> &guarded)
      : root(root), evaluation(root, design), guarded(guarded) {
    start = &root.getBody().front();
    root.walk([&](SimMonitorCurrentOp current) {
      if (current->hasOneUse())
        if (auto branch = dyn_cast<cf::CondBranchOp>(*current->user_begin());
            branch && branch.getCondition() == current.getResult())
          start = branch.getTrueDest();
    });
    if (has<metadata::PersistentMonitor>(root))
      report = "$monitor";
    else if (has<metadata::CovergroupStrobeSampleEvaluator>(root) ||
             has<metadata::CovergroupBlockEventSampleEvaluator>(root))
      report = "covergroup sampling";
    else if (!root.getBody().getOps<SimDeferredMatureOp>().empty())
      report = "a final assertion";
  }

  LogicalResult run() {
    for (auto &[function, calls] : evaluation.getCallers())
      cast<SimFuncOp>(function).getBody().walk(
          [&](Operation *operation) { check(operation); });
    return failure(changed);
  }

private:
  ArrayRef<Operation *> getCalls(Operation *function) {
    return evaluation.getCallers().find(function)->second;
  }

  bool unconditional(Operation *op) {
    if (has<metadata::CovergroupBlockEventSampleEvaluator>(root))
      return false;
    for (;;) {
      auto function = op->getParentOfType<SimFuncOp>();
      Block *entry = function == root ? start : &function.getBody().front();
      if (op->getParentOp() != function ||
          !dominance.postDominates(op->getBlock(), entry))
        return false;
      if (function == root)
        return true;
      // The first edge discovered leads towards the root even for recursion.
      op = getCalls(function).front();
      if (isa<SimClassVirtualCallOp, SimClassVirtualTaskCallOp>(op))
        return false;
    }
  }

  /// Follow an unambiguous formal binding for the name and early error only.
  /// The guard always takes the reference at the point of the write.
  Value actual(Value reference) {
    Value storage = getReferenceRoot(reference);
    while (auto arg = dyn_cast<BlockArgument>(storage)) {
      if (!arg.getOwner()->isEntryBlock() ||
          arg.getOwner()->getParentOp() == root)
        break;
      auto calls = getCalls(arg.getOwner()->getParentOp());
      if (calls.size() != 1)
        break;
      Value value = EvaluationStorageAnalysis::getActual(calls.front(),
                                                         arg.getArgNumber());
      if (!value)
        break;
      storage = getReferenceRoot(value);
    }
    return storage;
  }

  static bool isReference(Type type) {
    return isa<RefType, ManagedRefType, ArgumentRefType, ReferencePathType,
               DriverType, NetType>(type);
  }

  /// The first operand of `source` that is a reference, or null.
  static Value getReferenceOperand(Operation *source) {
    for (Value operand : source->getOperands())
      if (isReference(operand.getType()))
        return operand;
    return {};
  }

  /// The net that `value` is as a whole, if it is one.
  static std::optional<uint64_t> getNet(Value value) {
    if (!isa<NetType>(value.getType()))
      return std::nullopt;
    if (auto net = value.getDefiningOp<SimContextNetOp>())
      return net.getId();
    auto argument = dyn_cast<BlockArgument>(value);
    auto function =
        argument && argument.getOwner()->isEntryBlock()
            ? dyn_cast<SimFuncOp>(argument.getOwner()->getParentOp())
            : SimFuncOp{};
    return function ? getCapturedDescriptor(function, argument.getArgNumber())
                    : std::nullopt;
  }

  /// The name of the member that `reference` selects in the structure behind
  /// it, or empty.
  static StringRef getMember(Value reference) {
    while (Operation *source =
               reference ? reference.getDefiningOp() : nullptr) {
      if (auto part = dyn_cast<SimRefSubelementOp>(source))
        if (auto type = dyn_cast<UnpackedStructType>(
                cast<RefType>(part.getInput().getType()).getElementType()))
          return cast<FieldAttr>(type.getFields()[part.getIndices().front()])
              .getName()
              .getValue();
      reference = getReferenceOperand(source);
    }
    return {};
  }

  /// What a change of the variable or net `declaration` does, or empty if the
  /// source has no name for it.
  template <typename Declaration>
  static std::string describe(Declaration declaration, StringRef verb,
                              Value reference) {
    StringRef name = declaration.getDebugName().value_or("");
    StringRef path = declaration.getHierarchicalName().value_or(name);
    if ((path.contains(".$randc_") || path.contains(".$rand_member_")) &&
        name.starts_with("__talos_static_"))
      return "changes a random number generator";
    // The options of a covergroup type (19.7.1). A coverpoint or cross has an
    // identity that is not 0.
    auto [owner, identity] = path.split(".type_option.$coverage$");
    if (!identity.empty()) {
      std::string text = owner.str();
      if (!identity.ends_with("$0")) {
        auto [group, item] = owner.rsplit('.');
        text = (group + "::" + item).str();
      }
      StringRef member = getMember(reference);
      return (verb + "'" + text + "::type_option" +
              (member.empty() ? "" : ".") + member + "'")
          .str();
    }
    if (path.empty())
      return {};
    SmallString<64> resolved;
    if (auto design = declaration->template getParentOfType<SimDesignOp>())
      path = getDisplayPath(design, path, resolved);
    return (verb + "'" + path + "'").str();
  }

  /// What a change of the property `declaration` does.
  static std::string describe(SimClassFieldDeclOp declaration, StringRef verb) {
    StringRef name = declaration.getDebugName().value_or("");
    auto owner = SymbolTable::lookupNearestSymbolFrom<SimClassDeclOp>(
        declaration, declaration.getOwnerAttr());
    // A source identifier is never evidence of a change to random state.
    // Use the owner's field bindings and the generated member symbols.
    auto field = FlatSymbolRefAttr::get(declaration);
    if (owner && get<metadata::RandomModeField>(owner) == field)
      return "changes rand_mode";
    if (owner && get<metadata::ConstraintModeField>(owner) == field)
      return "changes constraint_mode";
    if (declaration.getSymName().ends_with("_element_modes") &&
        (name == "__talos_rand_element_modes" ||
         name == "__talos_random_member_state"))
      return "changes rand_mode";
    if ((owner && (get<metadata::RandomStateField>(owner) == field ||
                   get<metadata::RandomIncrementField>(owner) == field)) ||
        (declaration.getSymName().contains("_randc_") &&
         (name.starts_with("__talos_randc_") ||
          name == "__talos_random_member_state")))
      return "changes a random number generator";
    if (owner && owner.getBuiltinBase() == declaration.getSymName())
      return (verb + "an object of class '" +
              owner.getDebugName().value_or("") + "'")
          .str();
    if (name.empty())
      return {};
    return (verb + "object property '" + name + "' of the design").str();
  }

  /// What a change of the variable or property does that `reference` refers to,
  /// or that holds the element. Empty if the source has no name for it.
  static std::string describe(Value reference, StringRef verb) {
    auto design = reference.getParentRegion()->getParentOfType<SimDesignOp>();
    for (Value next = reference; next;) {
      std::optional<uint64_t> id = isa<RefType>(next.getType())
                                       ? getNamedDescriptor(next)
                                       : std::nullopt;
      if (id && design)
        for (auto storage : design.getOps<SimStorageDeclOp>())
          if (storage.getId() == *id)
            return describe(storage, verb, reference);
      if (std::optional<uint64_t> net = getNet(next); net && design)
        for (auto declaration : design.getOps<SimNetDeclOp>())
          if (declaration.getId() == *net)
            return describe(declaration, verb, reference);
      Operation *source = next.getDefiningOp();
      if (!source)
        return {};
      if (isa<SimCovergroupOptionReferenceOp>(source))
        return (verb + "a covergroup option of the design").str();
      if (auto field = dyn_cast<SimClassFieldRefOp>(source)) {
        auto declaration =
            SymbolTable::lookupNearestSymbolFrom<SimClassFieldDeclOp>(
                field, field.getFieldAttr());
        return declaration ? describe(declaration, verb) : std::string();
      }
      if (auto driver = dyn_cast<SimContextDriverOp>(source); driver && design)
        for (auto declaration : design.getOps<SimDriverDeclOp>())
          if (declaration.getId() == driver.getId())
            return describe(declaration, verb, reference);
      next = getReferenceOperand(source);
    }
    return {};
  }

  void protect(Operation *op, const Twine &effect, Value target = {},
               Value array = {}) {
    auto function = op->getParentOfType<SimFuncOp>();
    std::string text;
    if (function == root) {
      text = "this evaluation ";
    } else {
      auto path = get<metadata::HierarchicalName>(function);
      StringRef name = path ? path.getValue() : function.getSymName();
      if (name.contains('.'))
        name = name.rsplit('.').second;
      if (name.contains("::"))
        name = name.rsplit(':').second;
      text =
          function.getEntryKind() == EntryKind::Task ? "task '" : "function '";
      text += (name + "' ").str();
    }
    text += (effect + " during " + report).str();
    Location loc = op->getLoc();
    while (auto call = dyn_cast<CallSiteLoc>(loc))
      loc = call.getCallee();
    if (!target && unconditional(op)) {
      changed = true;
      emitError(loc) << text;
      return;
    }

    if (!guarded.insert({op, array ? target : Value{}}).second)
      return;
    OpBuilder builder(op);
    if (array)
      target = selectedOwner(array, target, op);
    else if (target)
      target = asArgument(builder, loc, target);
    if (auto position = loc->findInstanceOf<FileLineColLoc>())
      text =
          (position.getFilename().getValue() + ":" + Twine(position.getLine()) +
           ":" + Twine(position.getColumn()) + ": " + text)
              .str();
    SimCheckPostponedOp::create(builder, loc, text, target);
  }

  /// Whether every class object that `handle` can name was created in this
  /// evaluation and has not come from design storage, a property, a container
  /// or an unknown source (4.4.2.9).
  bool isOwnObject(Value handle) {
    SmallVector<Value> pending{handle};
    SmallPtrSet<Value, 8> seen;
    while (!pending.empty()) {
      Value value = pending.pop_back_val();
      if (!seen.insert(value).second)
        continue;
      if (auto arg = dyn_cast<BlockArgument>(value)) {
        Block *block = arg.getOwner();
        if (!block->isEntryBlock()) {
          for (auto it = block->pred_begin(), end = block->pred_end();
               it != end; ++it) {
            auto branch = dyn_cast<BranchOpInterface>((*it)->getTerminator());
            if (!branch)
              return false;
            pending.push_back(branch.getSuccessorOperands(
                it.getSuccessorIndex())[arg.getArgNumber()]);
          }
          continue;
        }
        auto function = dyn_cast<SimFuncOp>(block->getParentOp());
        if (!function || function == root ||
            getCapturedDescriptor(function, arg.getArgNumber()))
          return false;
        auto calls = getCalls(function);
        if (calls.empty())
          return false;
        for (Operation *call : calls) {
          Value incoming =
              EvaluationStorageAnalysis::getActual(call, arg.getArgNumber());
          if (!incoming)
            return false;
          pending.push_back(incoming);
        }
        continue;
      }
      Operation *source = value.getDefiningOp();
      if (!source)
        return false;
      if (isa<SimClassAllocOp, SimClassCopyOp, SimClassNullOp>(source))
        continue;
      if (auto cast = dyn_cast<SimClassCastOp>(source)) {
        pending.push_back(cast.getObject());
        continue;
      }
      if (auto select = dyn_cast<arith::SelectOp>(source)) {
        pending.push_back(select.getTrueValue());
        pending.push_back(select.getFalseValue());
        continue;
      }
      if (auto load = dyn_cast<SimRefLoadOp>(source)) {
        auto alloc = load.getReference().getDefiningOp<SimRefAllocOp>();
        if (!alloc)
          return false;
        pending.push_back(alloc.getInitialValue());
        for (OpOperand &use : alloc.getResult().getUses()) {
          Operation *user = use.getOwner();
          if (isa<SimRefLoadOp>(user))
            continue;
          if (auto store = dyn_cast<SimRefStoreOp>(user);
              store && store.getReference() == alloc.getResult()) {
            pending.push_back(store.getValue());
            continue;
          }
          return false;
        }
        continue;
      }
      if (auto targets = evaluation.getCompleteTargets(source)) {
        unsigned result = cast<OpResult>(value).getResultNumber();
        for (SimFuncOp callee : *targets)
          for (Block &block : callee.getBody())
            if (auto ret = dyn_cast<SimReturnOp>(block.getTerminator()))
              pending.push_back(ret->getOperand(result));
        continue;
      }
      return false;
    }
    return true;
  }

  void write(Operation *op, Value reference, Value array = {}) {
    Value storage = actual(reference);
    if (storage.getDefiningOp<SimRefAllocOp>() ||
        (isa<RefType>(storage.getType()) && isLocalAllocation(storage)))
      return;
    if (auto field = storage.getDefiningOp<SimClassFieldRefOp>();
        field && isOwnObject(field.getObject()))
      return;
    std::string effect =
        describe(storage == getReferenceRoot(reference) ? reference : storage,
                 "changes ");
    if (effect.empty())
      effect = "changes a variable or net of the design";
    if (!array && isa<RefType>(storage.getType())) {
      auto arg = dyn_cast<BlockArgument>(storage);
      bool capture = arg && arg.getOwner() == &root.getBody().front();
      if ((capture || getNamedDescriptor(storage)) &&
          (isa<RefType>(reference.getType()) || unconditional(op)))
        return protect(op, effect);
    }
    protect(op, effect, reference, array);
  }

  void check(Operation *op) {
    auto effect = getEffect(op, op->getParentOp() == root);
    if (Value ref = effect.reference) {
      if (isReference(ref.getType()))
        return write(op, ref);
      auto holders = arrayHolders(ref);
      for (Value holder : holders)
        if (holder)
          write(op, holder, holders.size() > 1 ? ref : Value{});
      return;
    }
    if (effect.scheduled)
      return checkScheduled(op);
    if (auto call = dyn_cast<SimDPICallOp>(op); call && !call.getIsPure())
      return protect(op,
                     "calls impure DPI import '" + call.getCIdentifier() + "'");
    if (!effect.action.empty())
      protect(op, effect.action);
  }

  // Even an NBA to a private object would schedule work in an earlier
  // region of this time slot (4.4.2.9).
  void checkScheduled(Operation *op) {
    if (isa<SimManagedNBAEnqueueOp, SimManagedNBAEnqueueMaskedOp,
            SimReferencePathNBAEnqueueOp>(op))
      return protect(op, "schedules a nonblocking assignment");
    for (Value operand : llvm::reverse(op->getOperands()))
      if (isReference(operand.getType())) {
        auto effect = describe(actual(operand), "schedules a write to ");
        if (!effect.empty())
          return protect(op, effect);
      }
    protect(op, "schedules a write");
  }

  SimFuncOp root;
  EvaluationStorageAnalysis evaluation;
  DenseSet<std::pair<Operation *, Value>> &guarded;
  PostDominanceInfo dominance;
  Block *start;
  StringRef report = "$strobe";
  bool changed = false;
};

} // namespace

bool needsPostponedChecks(SimFuncOp function) {
  return function.getBody()
      .walk([](Operation *op) {
        auto effect = getEffect(op, false);
        bool writes =
            effect.reference &&
            !getReferenceRoot(effect.reference).getDefiningOp<SimRefAllocOp>();
        if (auto call = dyn_cast<SimDPICallOp>(op))
          writes = !call.getIsPure();
        return writes || effect.scheduled || !effect.action.empty()
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

SmallVector<SimFuncOp> postponedRoots(SimDesignOp design) {
  SmallVector<SimFuncOp> roots;
  bool samples = false;
  for (auto function : design.getOps<SimFuncOp>()) {
    if (function.isExternal())
      continue;
    // Active code can also query monitor.current. Only the callback
    // evaluates the monitor arguments at the end of the slot (21.2.3).
    if (function.getHomeRegion() == EventRegion::Postponed ||
        has<metadata::CovergroupStrobeSampleEvaluator>(function) ||
        has<metadata::PersistentMonitor>(function))
      roots.push_back(function);
    samples |= has<metadata::CovergroupBlockEventSampleEvaluator>(function);
  }
  if (!samples || roots.empty())
    return roots;

  // Registration can happen in a different process. Even a sample can
  // trigger another block event. Match both the block and its boundary.
  SymbolTable symbols(design);
  DenseMap<std::pair<uint64_t, unsigned>, SmallVector<SimFuncOp>> observers;
  design.walk([&](SimCovergroupBlockEventRegisterOp op) {
    auto binding = op.getSampler().getDefiningOp<SimObserverBindOp>();
    auto sampler = symbols.lookup<SimFuncOp>(binding.getEvaluator());
    for (auto [id, kind] :
         llvm::zip_equal(op.getTargetIds(), op.getEventKinds()))
      observers[{id, kind}].push_back(sampler);
  });
  DesignOrigins origins(design);
  DenseSet<Operation *> seen;
  for (size_t i = 0; i < roots.size(); ++i) {
    EvaluationStorageAnalysis graph(roots[i], origins);
    for (auto &[fn, calls] : graph.getCallers())
      fn->walk([&](SimCovergroupBlockEventFireOp fire) {
        auto key =
            std::make_pair(fire.getTargetId(), unsigned(fire.getEventKind()));
        for (SimFuncOp sample : observers.lookup(key))
          if (seen.insert(sample).second)
            roots.push_back(sample);
      });
  }
  return roots;
}

LogicalResult verifyPostponedChanges(SimDesignOp design) {
  if (has<metadata::PostponedChecked>(design))
    return success();
  DesignOrigins origins(design);
  DenseSet<std::pair<Operation *, Value>> guarded;
  bool changed = false;
  for (SimFuncOp function : postponedRoots(design))
    changed |= failed(PostponedChanges(function, origins, guarded).run());
  return failure(changed);
}

} // namespace talos::analysis
