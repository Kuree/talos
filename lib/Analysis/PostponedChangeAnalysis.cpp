//===- PostponedChangeAnalysis.cpp - Changes that $strobe can't make -----===//

#include "talos/Analysis/PostponedChangeAnalysis.h"
#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::analysis {

using namespace sim;

namespace {

/// What the evaluation of a function in the Postponed region changes in the
/// design (IEEE 1800-2023 4.4.2.9): each variable and net, each property of an
/// object that the evaluation may not have made, and each mailbox, semaphore
/// and other built-in object that a variable of the design surely holds. The
/// runtime checks the other built-in objects.
class PostponedChanges {
public:
  PostponedChanges(SimFuncOp root, DesignOrigins &design)
      : root(root), evaluation(root, design) {}

  /// Reports each change. Fails if there is one.
  LogicalResult report() {
    for (auto &[function, calls] : evaluation.getCallers())
      cast<SimFuncOp>(function).getBody().walk([&](Operation *operation) {
        if (isa<SimFuncOp>(operation))
          return WalkResult::skip();
        check(operation);
        return WalkResult::advance();
      });
    return failure(changed);
  }

private:
  /// A variable of the design, and the operation of the evaluation itself that
  /// leads to its change.
  struct Target {
    Value reference;
    Operation *site;
  };

  ArrayRef<Operation *> getCalls(Operation *function) {
    return evaluation.getCallers().find(function)->second;
  }

  /// The operation of the evaluation itself that leads to `operation`.
  Operation *getSite(Operation *operation) {
    while (true) {
      ArrayRef<Operation *> calls =
          getCalls(operation->getParentOfType<SimFuncOp>());
      if (calls.empty())
        return operation;
      operation = calls.front();
    }
  }

  /// Adds the variables of the design that `reference`, which `user` uses, can
  /// refer to. `seen` has the arguments of calls that were followed.
  void addTargets(Value reference, Operation *user,
                  SmallVectorImpl<Target> &targets,
                  llvm::DenseSet<std::pair<Operation *, unsigned>> &seen) {
    if (evaluation.isPrivate(reference))
      return;
    if (auto argument = dyn_cast<BlockArgument>(getReferenceRoot(reference));
        argument && argument.getOwner()->isEntryBlock()) {
      ArrayRef<Operation *> calls =
          getCalls(argument.getOwner()->getParentOp());
      unsigned index = argument.getArgNumber();
      for (Operation *call : calls)
        if (seen.insert({call, index}).second)
          addTargets(EvaluationStorageAnalysis::getActual(call, index), call,
                     targets, seen);
      if (!calls.empty())
        return;
    }
    targets.push_back({reference, getSite(user)});
  }

  SmallVector<Target> getTargets(Value reference, Operation *user) {
    SmallVector<Target> targets;
    llvm::DenseSet<std::pair<Operation *, unsigned>> seen;
    addTargets(reference, user, targets, seen);
    return targets;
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

  /// What a change of the state does that the compiler adds for a feature, in
  /// the words of the source. `symbol` tells states with one name apart. Empty
  /// if there are no words for it.
  static StringRef describeState(StringRef name, StringRef symbol) {
    if (name.starts_with("__talos_rand_") || symbol.ends_with("_element_modes"))
      return "changes a rand_mode";
    if (name == "__talos_constraint_mode")
      return "changes a constraint_mode";
    // The generator of an object (18.14) and the values that a randc variable
    // had (18.4.2).
    if (name.starts_with("__talos_rng") || name.contains("randc") ||
        name == "__talos_random_member_state")
      return "changes the state of a random number generator";
    return {};
  }

  /// What a change of the variable or net `declaration` does, or empty if the
  /// source has no name for it.
  template <typename Declaration>
  static std::string describe(Declaration declaration, StringRef verb,
                              Value reference) {
    StringRef name = declaration.getDebugName().value_or("");
    StringRef path = declaration.getHierarchicalName().value_or(name);
    if (StringRef state = describeState(name, path); !state.empty())
      return state.str();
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
    if (path.empty() || name.starts_with("__talos") || path.contains("__talos"))
      return {};
    SmallString<64> resolved;
    if (auto design = declaration->template getParentOfType<SimDesignOp>())
      path = getDisplayPath(design, path, resolved);
    return (verb + "'" + path + "'").str();
  }

  /// What a change of the property `declaration` does.
  static std::string describe(SimClassFieldDeclOp declaration, StringRef verb) {
    StringRef name = declaration.getDebugName().value_or("");
    if (StringRef state = describeState(name, declaration.getSymName());
        !state.empty())
      return state.str();
    auto owner = SymbolTable::lookupNearestSymbolFrom<SimClassDeclOp>(
        declaration, declaration.getOwnerAttr());
    if (owner && owner.getBuiltinBase() == declaration.getSymName())
      return (verb + "an object of class '" +
              owner.getDebugName().value_or("") + "'")
          .str();
    if (name.empty() || name.starts_with("__talos"))
      return {};
    return (verb + "'" + name + "'").str();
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

  /// Reports at the operation of the evaluation itself. The note tells where
  /// the change is.
  void refuse(Operation *operation, Operation *site, const Twine &effect) {
    changed = true;
    // An inlined call stands at the call site.
    Location outer = site->getLoc(), inner = operation->getLoc();
    while (auto call = dyn_cast<CallSiteLoc>(outer))
      outer = call.getCaller();
    while (auto call = dyn_cast<CallSiteLoc>(inner))
      inner = call.getCallee();
    // One write in the source can take several operations.
    auto text = StringAttr::get(operation->getContext(), effect);
    if (!reported.insert({LocationAttr(outer), LocationAttr(inner), text})
             .second)
      return;
    InFlightDiagnostic error = emitError(outer)
                               << "this " << text.getValue()
                               << ", which is not allowed in the Postponed "
                                  "region";
    if (outer != inner)
      error.attachNote(inner) << "it happens here";
  }

  void refuse(Operation *operation, const Twine &effect) {
    refuse(operation, getSite(operation), effect);
  }

  /// Reports that `operation` changes what `reference` refers to, once for each
  /// variable. `verb` says how.
  void refuseWrite(Operation *operation, Value reference,
                   StringRef verb = "changes ") {
    llvm::StringSet<> effects;
    for (Target target : getTargets(reference, operation)) {
      std::string effect = describe(target.reference, verb);
      if (effect.empty())
        effect = isa<ManagedRefType>(target.reference.getType())
                     ? "changes a property of an object"
                     : "changes a variable or net";
      if (effects.insert(effect).second)
        refuse(operation, target.site, effect);
    }
  }

  /// A reference to the variable or property that holds `array`, or null if it
  /// is one of the evaluation. A variable holds its own copy of an array, and
  /// a caller passes a copy.
  Value getArrayHolder(Value array) {
    SmallVector<Value> pending{array};
    llvm::SmallPtrSet<Value, 8> seen;
    while (!pending.empty()) {
      Value value = pending.pop_back_val();
      if (!seen.insert(value).second)
        continue;
      if (auto argument = dyn_cast<BlockArgument>(value)) {
        if (argument.getOwner()->isEntryBlock())
          continue;
        for (Block *block : argument.getOwner()->getPredecessors())
          if (auto branch = dyn_cast<BranchOpInterface>(block->getTerminator()))
            for (auto [index, successor] :
                 llvm::enumerate(block->getSuccessors()))
              if (successor == argument.getOwner())
                if (Value incoming = branch.getSuccessorOperands(
                        index)[argument.getArgNumber()])
                  pending.push_back(incoming);
        continue;
      }
      Operation *source = value.getDefiningOp();
      if (isa<SimRefLoadOp, SimArgumentRefLoadOp, SimManagedLoadOp,
              SimManagedElementLoadOp>(source)) {
        if (!evaluation.isPrivate(source->getOperand(0)))
          return source->getOperand(0);
      } else if (isSelection(source)) {
        pending.push_back(source->getOperand(0));
      } else if (auto select = dyn_cast<arith::SelectOp>(source)) {
        pending.push_back(select.getTrueValue());
        pending.push_back(select.getFalseValue());
      }
    }
    return {};
  }

  /// Whether `source` reads an element or member of its first operand.
  static bool isSelection(Operation *source) {
    return isa<SimContainerReadOp, SimAssocReadOp, SimAssocTryReadOp,
               SimAggregateExtractOp, SimArrayDynExtractOp, SimUnionExtractOp>(
        source);
  }

  /// A reference to the variable of the design that the handle `object` comes
  /// from directly, or null.
  Value getHandleHolder(Value object) {
    while (Operation *source = object.getDefiningOp()) {
      if (isa<SimRefLoadOp, SimArgumentRefLoadOp>(source))
        return evaluation.isPrivate(source->getOperand(0))
                   ? Value{}
                   : source->getOperand(0);
      if (!isSelection(source) &&
          !isa<SimClassCastOp, SimClassBuiltinUpcastOp, SimCovergroupCastOp>(
              source))
        break;
      object = source->getOperand(0);
    }
    return {};
  }

  /// Reports a change of the object behind `object` if a variable of the design
  /// surely holds it.
  void checkObject(Operation *operation, Value object,
                   StringRef verb = "changes ") {
    if (Value holder = getHandleHolder(object))
      refuseWrite(operation, holder, verb);
  }

  /// Reports a change of the process behind `process` if it is surely one.
  void checkProcess(Operation *operation, Value process, StringRef effect) {
    if (process.getDefiningOp<SimProcessCurrentOp>())
      return refuse(operation, effect);
    checkObject(operation, process, "changes the process in ");
  }

  void checkArray(Operation *operation, Value array) {
    if (Value holder = getArrayHolder(array))
      refuseWrite(operation, holder);
  }

  void check(Operation *operation) {
    // The empty array that a reference to an element needs changes no value,
    // and the runtime refuses to make a missing entry of an array of the design
    // (7.8.7). What writes through the reference is an error of its own.
    if (makesReferencedElement(operation))
      return;
    // A final deferred assertion may call a task (IEEE 1800-2023 16.4).
    // Its callees must finish without suspending (4.4.2.9). The root
    // itself may be a monitor waiting for the next change (21.2.3).
    if (isa<SimSuspendDelayOp>(operation) ||
        (operation->getParentOfType<SimFuncOp>() != root &&
         isTypedSuspensionOp(operation)))
      return refuse(operation, "waits");
    if (evaluation.callsUnknown(operation))
      return refuse(
          operation,
          isa<SimClassVirtualCallOp, SimClassVirtualTaskCallOp>(operation)
              ? "calls a method that may change variables"
              : "calls a subroutine that may change variables");
    llvm::TypeSwitch<Operation *>(operation)
        .Case([&](SimRefStoreOp store) {
          // A monitor keeps the values of its last line in private storage
          // (4.4.2.9, 21.2.3).
          if (operation->getParentOfType<SimFuncOp>() == root &&
              has<metadata::PersistentMonitor>(root) &&
              isLocalAllocation(store.getReference()))
            return;
          refuseWrite(operation, store.getReference());
        })
        .Case([&](SimRefCopyOp copy) {
          refuseWrite(operation, copy.getDestination());
        })
        .Case<SimArgumentRefStoreOp, SimManagedStoreOp,
              SimManagedElementStoreOp, SimManagedBitsDynStoreOp,
              SimContainerNotifyOwnerOp>(
            [&](auto store) { refuseWrite(operation, store.getReference()); })
        .Case<SimManagedNBAEnqueueOp, SimManagedNBAEnqueueMaskedOp,
              SimReferencePathNBAEnqueueOp, SimContinuousUpdateOp,
              SimDriverDriveOp, SimDriverDriveInertialOp,
              SimRefStoreProceduralPathOp, SimProceduralPathRegisterOp,
              SimDriverDriveInertialStrengthPairOp, SimDriverDriveDelayedNetOp,
              SimDriverDriveChangedOp, SimMosDriveDelayedOp, SimNBAEnqueueOp,
              SimNetWriteOp, SimOverrideOp, SimDynamicOverrideOp,
              SimReleaseOverrideOp>(
            [&](Operation *) { checkScheduled(operation); })
        .Case(
            [&](SimEventTriggerOp) { refuse(operation, "triggers an event"); })
        .Case([&](SimSpawnOp) { refuse(operation, "starts a process"); })
        .Case([&](SimRandomSetStateOp) {
          refuse(operation, "changes the state of a random number generator");
        })
        // An evaluation starts no process, so each belongs to the design.
        .Case([&](SimProcessControlOp control) {
          checkProcess(control, control.getProcess(), "controls a process");
        })
        .Case([&](SimProcessSetRandomStateOp set) {
          checkProcess(set, set.getProcess(),
                       "changes the state of a random number generator");
        })
        // Methods change arrays, mailboxes and semaphores in place.
        .Case<SimContainerSwapOp, SimContainerDeleteOp, SimContainerWriteOp,
              SimContainerImportFixedOp, SimQueuePopOp, SimQueuePushBackOp>(
            [&](auto op) { checkArray(operation, op.getContainer()); })
        .Case<SimQueueDeleteOp, SimQueueInsertOp>(
            [&](auto op) { checkArray(operation, op.getQueue()); })
        .Case<SimAssocWriteOp, SimAssocDeleteOp, SimAssocSetDefaultOp>(
            [&](auto op) { checkArray(operation, op.getArray()); })
        .Case<SimMailboxTryPutOp, SimMailboxTryGetOp>(
            [&](auto op) { checkObject(operation, op.getMailbox()); })
        .Case<SimSemaphorePutOp, SimSemaphoreTryGetOp>(
            [&](auto op) { checkObject(operation, op.getSemaphore()); })
        .Case([&](SimWeakClearOp op) { checkObject(operation, op.getWeak()); })
        .Case<SimCovergroupSetNameOp, SimCovergroupSetIntegerOptionOp,
              SimCovergroupSetStringOptionOp>([&](auto op) {
          checkObject(operation, op.getHandle(), "changes an option of ");
        })
        .Case([&](SimCovergroupStartOp op) {
          checkObject(operation, op.getHandle(), "starts ");
        })
        .Case([&](SimCovergroupStopOp op) {
          checkObject(operation, op.getHandle(), "stops ");
        })
        .Case([&](SimDPICallOp call) {
          if (!call.getIsPure())
            refuse(operation, "calls '" + call.getCIdentifier() +
                                  "', an import that is not pure");
        })
        .Default([](Operation *) {});
  }

  /// Reports a write that no local variable can have.
  void checkScheduled(Operation *operation) {
    for (Value operand : operation->getOperands())
      if (auto option =
              operand.getDefiningOp<SimCovergroupOptionReferenceOp>()) {
        if (Value holder = getHandleHolder(option.getHandle()))
          return refuseWrite(operation, holder, "changes an option of ");
        return refuse(operation, "changes a covergroup option");
      }
    for (Value operand : llvm::reverse(operation->getOperands()))
      if (isReference(operand.getType()) && !evaluation.isPrivate(operand))
        return refuseWrite(operation, operand);
    refuse(operation, "changes a variable or net");
  }

  SimFuncOp root;
  EvaluationStorageAnalysis evaluation;
  /// The places and the text of each error.
  llvm::DenseSet<std::tuple<Attribute, Attribute, Attribute>> reported;
  bool changed = false;
};

} // namespace

LogicalResult verifyPostponedChanges(SimDesignOp design) {
  if (has<metadata::PostponedChecked>(design))
    return success();
  bool changed = false;
  DesignOrigins origins(design);
  for (auto function : design.getOps<SimFuncOp>())
    if (function.getHomeRegion() == EventRegion::Postponed ||
        has<metadata::CovergroupStrobeSampleEvaluator>(function))
      changed |= failed(PostponedChanges(function, origins).report());
  return failure(changed);
}

} // namespace talos::analysis
