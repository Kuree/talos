//===- EvaluationStorageAnalysis.cpp - What an evaluation owns ------------===//

#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/TypeSwitch.h"

using namespace mlir;

namespace talos::analysis {

Value getReferenceRoot(Value reference) {
  while (Operation *source = reference.getDefiningOp()) {
    if (isa<sim::SimArgumentRefFromRefOp, sim::SimArgumentRefFromManagedOp,
            sim::SimArgumentRefRetypeOp, sim::SimArgumentRefFromPathOp>(
            source)) {
      reference = source->getOperand(0);
      continue;
    }
    // An element belongs to the array that the owner reference names.
    Value owner =
        llvm::TypeSwitch<Operation *, Value>(source)
            .Case<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp,
                  sim::SimReferencePathStringCharacterOp,
                  sim::SimReferencePathAggregateElementOp,
                  sim::SimReferencePathAggregateSliceOp>(
                [](auto path) -> Value { return path.getOwnerReference(); })
            .Default([](Operation *) { return Value{}; });
    if (owner) {
      reference = owner;
      continue;
    }
    if (!isPure(source) || source->getNumOperands() == 0 ||
        !isa<sim::RefType, sim::ArgumentRefType>(
            source->getOperand(0).getType()))
      break;
    reference = source->getOperand(0);
  }
  return reference;
}

/// Whether a value of `type` is or has a class handle.
static bool holdsHandle(Type type) {
  return type.walk([](sim::ClassHandleType) { return WalkResult::interrupt(); })
      .wasInterrupted();
}

static bool isCall(Operation *operation) {
  return isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp,
             sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(
      operation);
}

/// The argument of a callee that takes `use`, an operand of a call, or nothing
/// if the operand goes to the continuation.
static std::optional<unsigned> getFormal(OpOperand &use) {
  unsigned index = use.getOperandNumber();
  return llvm::TypeSwitch<Operation *, std::optional<unsigned>>(use.getOwner())
      .Case([&](sim::SimCallOp) { return index; })
      .Case([&](sim::SimTaskCallOp call) {
        return index < call.getArguments().size() ? std::optional(index)
                                                  : std::nullopt;
      })
      // The context comes before the object.
      .Case<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp>(
          [&](auto) { return index + 1; })
      .Case([&](sim::SimClassVirtualTaskCallOp call) {
        return index <= call.getArguments().size() ? std::optional(index + 1)
                                                   : std::nullopt;
      })
      .Default([](Operation *) { return std::nullopt; });
}

/// The class properties and arrays that some functions use.
struct EvaluationStorageAnalysis::Accesses {
  /// The references to each property.
  llvm::StringMap<SmallVector<Value>> fields;
  /// The values with class handles that go into arrays. A store through a
  /// reference can go into one too.
  SmallVector<Value> elements;
  /// The objects that `new` copies (8.12).
  SmallVector<Value> copied;

  void add(Operation *operation) {
    if (auto field = dyn_cast<sim::SimClassFieldRefOp>(operation)) {
      fields[field.getField()].push_back(field.getResult());
      return;
    }
    if (auto copy = dyn_cast<sim::SimClassCopyOp>(operation)) {
      copied.push_back(copy.getSource());
      return;
    }
    Value value =
        llvm::TypeSwitch<Operation *, Value>(operation)
            .Case<sim::SimContainerWriteOp, sim::SimQueueInsertOp,
                  sim::SimQueuePushBackOp, sim::SimAssocWriteOp,
                  sim::SimAssocSetDefaultOp, sim::SimArgumentRefStoreOp>(
                [](auto op) { return op.getValue(); })
            .Case(
                [](sim::SimContainerImportFixedOp op) { return op.getInput(); })
            .Default([](Operation *) { return Value{}; });
    if (value && holdsHandle(value.getType()))
      elements.push_back(value);
  }
};

struct DesignOrigins::Index {
  explicit Index(sim::SimDesignOp design)
      : symbols(design), writes(symbols), design(design) {}

  /// The classes and their methods.
  ClassDispatchAnalysis &getDispatch() {
    if (!dispatch)
      dispatch.emplace(design);
    return *dispatch;
  }

  /// The parts that only the search for the class of an object needs.
  struct Whole {
    /// The calls of each function, and those with each virtual signature.
    llvm::DenseMap<Operation *, SmallVector<Operation *>> calls;
    llvm::DenseMap<uint64_t, SmallVector<Operation *>> virtualCalls;
    /// The virtual signatures that each function implements.
    llvm::DenseMap<Operation *, SmallVector<uint64_t, 1>> signatures;
    /// Functions that something else can call.
    llvm::DenseSet<Operation *> open;
    /// The references to each variable.
    llvm::DenseMap<uint64_t, SmallVector<Value>> variables;
    EvaluationStorageAnalysis::Accesses accesses;
  };

  Whole &getWhole() {
    if (whole)
      return *whole;
    whole.emplace();
    design.getBody().walk([&](Operation *operation) {
      if (auto function = dyn_cast<sim::SimFuncOp>(operation)) {
        for (BlockArgument argument : function.isExternal()
                                          ? ArrayRef<BlockArgument>()
                                          : function.getBody().getArguments())
          if (auto id =
                  sim::getCapturedDescriptor(function, argument.getArgNumber());
              id && isa<sim::RefType>(argument.getType()))
            whole->variables[*id].push_back(argument);
        return;
      }
      if (auto storage = dyn_cast<sim::SimContextStorageOp>(operation)) {
        whole->variables[storage.getId()].push_back(storage.getResult());
        return;
      }
      if (auto method = dyn_cast<sim::SimClassMethodDeclOp>(operation)) {
        if (method.getImplementation() && method.getSignatureId())
          if (Operation *function = symbols.lookup(*method.getImplementation()))
            whole->signatures[function].push_back(*method.getSignatureId());
        return;
      }
      if (isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp>(
              operation)) {
        whole->calls[getCallee(operation)].push_back(operation);
        return;
      }
      llvm::TypeSwitch<Operation *>(operation)
          .Case<sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(
              [&](auto call) {
                whole->virtualCalls[call.getSignatureId()].push_back(call);
              })
          .Default([&](Operation *) { whole->accesses.add(operation); });
    });
    if (std::optional<SymbolTable::UseRange> uses =
            SymbolTable::getSymbolUses(&design.getBody()))
      for (SymbolTable::SymbolUse use : *uses)
        if (!isCall(use.getUser()) &&
            !isa<sim::SimClassMethodDeclOp>(use.getUser()))
          whole->open.insert(
              symbols.lookup(use.getSymbolRef().getLeafReference()));
    return *whole;
  }

  /// The function that a call that names it runs, or null.
  sim::SimFuncOp getCallee(Operation *call) {
    return symbols.lookup<sim::SimFuncOp>(
        call->getAttrOfType<FlatSymbolRefAttr>("callee").getAttr());
  }

  SymbolTable symbols;
  ReferenceWriteAnalysis writes;
  sim::SimDesignOp design;

private:
  std::optional<ClassDispatchAnalysis> dispatch;
  std::optional<Whole> whole;
};

DesignOrigins::DesignOrigins(sim::SimDesignOp design) : design(design) {}
DesignOrigins::~DesignOrigins() = default;

DesignOrigins::Index &DesignOrigins::getIndex() {
  if (!index)
    index = std::make_unique<Index>(design);
  return *index;
}

/// Follows values back to where they come from. One walk answers either of two
/// questions: whether only the evaluation can have made what the value holds or
/// refers to, or which classes the objects have.
struct EvaluationStorageAnalysis::Walk {
  /// What to find out about a value.
  enum class Kind : uint8_t {
    /// Where the class handles in it come from.
    Handles,
    /// Where the class handles come from in what it refers to.
    Contents,
    /// Which storage it refers to.
    Storage,
  };
  struct Item {
    Value value;
    Kind kind;
    /// Whether the value is one of a run of the evaluation. Other code can call
    /// the same functions.
    bool inside;
  };

  Walk(EvaluationStorageAnalysis &analysis, bool findClasses)
      : analysis(analysis), index(analysis.design.getIndex()),
        findClasses(findClasses) {}

  void push(Value value, Kind kind, bool inside) {
    if (kind == Kind::Handles && !holdsHandle(value.getType()))
      return;
    if (seen.insert({value, 2 * unsigned(kind) + inside}).second)
      pending.push_back({value, kind, inside});
  }

  /// Returns false if the answer is not known, or if what is found is not of
  /// the evaluation.
  bool run(Value value, Kind kind) {
    push(value, kind, true);
    while (!pending.empty())
      if (!visit(pending.pop_back_val()))
        return false;
    return true;
  }

  bool visit(Item item) {
    if (item.kind == Kind::Handles)
      return visitHandles(item);
    Value storage = getReferenceRoot(item.value);
    if (auto argument = dyn_cast<BlockArgument>(storage))
      return visitArgument(argument, item);
    Operation *source = storage.getDefiningOp();
    if (auto allocation = dyn_cast<sim::SimRefAllocOp>(source)) {
      if (item.kind == Kind::Storage)
        return true;
      push(allocation.getInitialValue(), Kind::Handles, item.inside);
      return pushStored(storage, item.inside);
    }
    if (auto field = dyn_cast<sim::SimClassFieldRefOp>(source)) {
      if (!findClasses)
        push(field.getObject(), Kind::Handles, item.inside);
      return item.kind == Kind::Storage || pushProperty(field.getField());
    }
    if (auto variable = dyn_cast<sim::SimContextStorageOp>(source))
      return findClasses && pushVariable(variable.getId());
    return false;
  }

  bool visitArgument(BlockArgument argument, Item item) {
    unsigned number = argument.getArgNumber();
    Block *block = argument.getOwner();
    if (!block->isEntryBlock()) {
      for (auto it = block->pred_begin(), end = block->pred_end(); it != end;
           ++it) {
        auto branch = dyn_cast<BranchOpInterface>((*it)->getTerminator());
        Value incoming =
            branch ? branch.getSuccessorOperands(it.getSuccessorIndex())[number]
                   : Value{};
        if (!incoming)
          return false;
        push(incoming, item.kind, item.inside);
      }
      return true;
    }
    auto function = dyn_cast<sim::SimFuncOp>(block->getParentOp());
    if (!function)
      return false;
    if (std::optional<uint64_t> id =
            sim::getCapturedDescriptor(function, number))
      return findClasses && item.kind == Kind::Contents && pushVariable(*id);
    auto pushActual = [&](Operation *call) {
      Value actual = getActual(call, number);
      if (actual)
        push(actual, item.kind, item.inside);
      return actual != nullptr;
    };
    if (item.inside) {
      ArrayRef<Operation *> calls =
          analysis.callers.find(function.getOperation())->second;
      return !calls.empty() && llvm::all_of(calls, pushActual);
    }
    DesignOrigins::Index::Whole &whole = index.getWhole();
    if (whole.open.contains(function) ||
        !llvm::all_of(whole.calls.lookup(function), pushActual))
      return false;
    for (uint64_t signature : whole.signatures.lookup(function))
      if (!llvm::all_of(whole.virtualCalls.lookup(signature), pushActual))
        return false;
    return true;
  }

  bool visitHandles(Item item) {
    if (auto argument = dyn_cast<BlockArgument>(item.value))
      return visitArgument(argument, item);
    Operation *source = item.value.getDefiningOp();
    if (isCall(source)) {
      Targets found = item.inside ? analysis.targets.lookup(source)
                                  : analysis.resolve(source, false);
      if (found.incomplete)
        return false;
      unsigned number = cast<OpResult>(item.value).getResultNumber();
      for (sim::SimFuncOp function : found.functions)
        for (Block &block : function.getBody())
          if (auto result = dyn_cast<sim::SimReturnOp>(block.getTerminator()))
            push(result->getOperand(number), Kind::Handles, item.inside);
      return true;
    }
    if (isa<sim::SimClassAllocOp>(source)) {
      if (!findClasses)
        return true;
      sim::SimClassDeclOp made = index.getDispatch().lookup(
          cast<sim::ClassHandleType>(item.value.getType()));
      if (made)
        classes.insert(made);
      return made != nullptr;
    }
    if (auto copy = dyn_cast<sim::SimClassCopyOp>(source)) {
      // A copy has the class of its source (8.12).
      if (findClasses)
        push(copy.getSource(), Kind::Handles, item.inside);
      return true;
    }
    if (isa<sim::SimContainerCreateOp, sim::SimContainerCreateLikeOp,
            sim::SimAssocCreateOp>(source))
      return true;
    if (isa<sim::SimRefLoadOp, sim::SimArgumentRefLoadOp, sim::SimManagedLoadOp,
            sim::SimManagedElementLoadOp>(source)) {
      push(source->getOperand(0), Kind::Contents, item.inside);
      return true;
    }
    if (isa<sim::SimContainerReadOp, sim::SimAssocReadOp,
            sim::SimAssocTryReadOp, sim::SimQueuePopOp>(source)) {
      push(source->getOperand(0), Kind::Handles, item.inside);
      // Methods and writes change an array in place. An array of the design
      // counts only in the search for classes, and any code can change it.
      for (Value element : getAccesses(!findClasses).elements)
        push(element, Kind::Handles, !findClasses);
      return true;
    }
    if (!isPure(source) &&
        !isa<sim::SimClassCastOp, sim::SimContainerCloneOp>(source))
      return false;
    for (Value operand : source->getOperands())
      push(operand, Kind::Handles, item.inside);
    return true;
  }

  Accesses &getAccesses(bool inside) {
    return inside ? *analysis.accesses : index.getWhole().accesses;
  }

  /// Pushes what is stored into any variable with the identity `id`.
  bool pushVariable(uint64_t id) {
    return llvm::all_of(
        index.getWhole().variables.lookup(id),
        [&](Value reference) { return pushStored(reference, false); });
  }

  /// Pushes what is stored into the property `name` of any object. Nothing but
  /// the evaluation stores into the objects that it makes.
  bool pushProperty(StringRef name) {
    if (!findClasses)
      for (Value object : analysis.accesses->copied)
        push(object, Kind::Handles, true);
    Accesses &used = getAccesses(!findClasses);
    auto found = used.fields.find(name);
    return found == used.fields.end() ||
           llvm::all_of(found->second, [&](Value reference) {
             return pushStored(reference, !findClasses);
           });
  }

  /// Pushes what is stored through `reference` and the references made from it.
  /// Returns false if something else can write there.
  bool pushStored(Value reference, bool inside) {
    SmallVector<Value> references;
    auto follow = [&](Value next) {
      if (!ReferenceWriteAnalysis::isBoundFormal(next) &&
          followed.insert({next, unsigned(inside)}).second)
        references.push_back(next);
    };
    if (followed.insert({reference, unsigned(inside)}).second)
      references.push_back(reference);
    while (!references.empty()) {
      Value next = references.pop_back_val();
      for (OpOperand &use : next.getUses())
        if (!visitUse(use, inside, follow))
          return false;
    }
    return true;
  }

  bool visitUse(OpOperand &use, bool inside,
                llvm::function_ref<void(Value)> follow) {
    Operation *user = use.getOwner();
    if (isa<sim::SimRefStoreOp, sim::SimArgumentRefStoreOp,
            sim::SimManagedStoreOp, sim::SimManagedElementStoreOp,
            sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
            sim::SimManagedNBAEnqueueMaskedOp,
            sim::SimReferencePathNBAEnqueueOp>(user)) {
      push(user->getOperand(0), Kind::Handles, inside);
      return true;
    }
    if (auto copy = dyn_cast<sim::SimRefCopyOp>(user)) {
      push(copy.getSource(), Kind::Contents, inside);
      return true;
    }
    if (isa<sim::SimRefLoadOp, sim::SimManagedLoadOp,
            sim::SimManagedElementLoadOp, sim::SimContainerNotifyOwnerOp,
            sim::SimManagedWatchOp, sim::SimRefReleaseOwnerOp>(user))
      return true;
    if (isa<sim::SimArgumentRefFromManagedOp, sim::SimReferencePathIndexOp,
            sim::SimReferencePathAssocOp,
            sim::SimReferencePathStringCharacterOp,
            sim::SimReferencePathAggregateElementOp,
            sim::SimReferencePathAggregateSliceOp>(user)) {
      follow(user->getResult(0));
      return true;
    }
    if (std::optional<unsigned> formal = getFormal(use)) {
      Targets found = inside ? analysis.targets.lookup(user)
                             : analysis.resolve(user, false);
      for (sim::SimFuncOp function : found.functions)
        follow(function.getArgument(*formal));
      return !found.incomplete;
    }
    return !index.writes.visitUse(use, follow);
  }

  EvaluationStorageAnalysis &analysis;
  DesignOrigins::Index &index;
  bool findClasses;
  SmallVector<Item> pending;
  llvm::DenseSet<std::pair<Value, unsigned>> seen, followed;
  llvm::SetVector<sim::SimClassDeclOp> classes;
};

Value EvaluationStorageAnalysis::getActual(Operation *call, unsigned index) {
  for (OpOperand &operand : call->getOpOperands())
    if (getFormal(operand) == index)
      return operand.get();
  return {};
}

EvaluationStorageAnalysis::Targets
EvaluationStorageAnalysis::resolve(Operation *operation, bool narrow) {
  DesignOrigins::Index &index = design.getIndex();
  Targets result;
  auto add = [&](sim::SimFuncOp function) {
    if (!function || function.isExternal())
      result.incomplete = true;
    else if (!llvm::is_contained(result.functions, function))
      result.functions.push_back(function);
  };
  auto addMethods = [&](auto call) {
    // A null handle has an error of its own before any method runs (8.4).
    if (call.getReceiver().template getDefiningOp<sim::SimClassNullOp>())
      return;
    constexpr bool isTask =
        std::is_same_v<decltype(call), sim::SimClassVirtualTaskCallOp>;
    auto addMethod = [&](sim::SimClassMethodDeclOp method) {
      if (!method || method.getIsPure() || method.getIsTask() != isTask ||
          !method.getImplementation() ||
          method.getSignatureId() != call.getSignatureId())
        result.incomplete = true;
      else
        add(index.symbols.lookup<sim::SimFuncOp>(*method.getImplementation()));
    };
    if (narrow)
      if (auto classes = getClasses(call.getReceiver())) {
        for (sim::SimClassDeclOp made : *classes)
          addMethod(index.getDispatch().resolve(made, call.getSlot(),
                                                call.getSignatureId()));
        return;
      }
    for (sim::SimClassMethodDeclOp method :
         index.getDispatch().compatibleImplementations(
             index.getDispatch().lookup(call.getReceiver().getType()),
             call.getSlot(), call.getSignatureId(), isTask, &result.incomplete))
      addMethod(method);
  };
  llvm::TypeSwitch<Operation *>(operation)
      .Case<sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(
          addMethods)
      .Default([&](Operation *call) { add(index.getCallee(call)); });
  return result;
}

void EvaluationStorageAnalysis::findCallees(bool narrow) {
  Callers foundCallers;
  llvm::DenseMap<Operation *, Targets> foundTargets;
  auto foundAccesses = std::make_shared<Accesses>();
  SmallVector<Operation *> calls;
  auto addFunction = [&](sim::SimFuncOp function) {
    function.getBody().walk([&](Operation *operation) {
      if (isa<sim::SimFuncOp>(operation))
        return WalkResult::skip();
      if (isCall(operation))
        calls.push_back(operation);
      else
        foundAccesses->add(operation);
      return WalkResult::advance();
    });
  };
  foundCallers.insert({root.getOperation(), {}});
  addFunction(root);
  for (size_t next = 0; next != calls.size(); ++next) {
    Operation *call = calls[next];
    Targets found = resolve(call, narrow);
    for (sim::SimFuncOp function : found.functions) {
      auto [entry, inserted] =
          foundCallers.insert({function.getOperation(), {}});
      entry->second.push_back(call);
      if (inserted)
        addFunction(function);
    }
    foundTargets.try_emplace(call, std::move(found));
  }
  callers = std::move(foundCallers);
  targets = std::move(foundTargets);
  accesses = std::move(foundAccesses);
}

EvaluationStorageAnalysis::EvaluationStorageAnalysis(sim::SimFuncOp root,
                                                     DesignOrigins &design)
    : root(root), design(design) {
  findCallees(/*narrow=*/false);
  // With fewer callers more objects have a known class, and with those there
  // are fewer callees. Each round starts from callers that cannot be too few.
  auto countVirtualTargets = [&]() {
    size_t count = 0;
    for (const auto &[call, found] : targets)
      if (isa<sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp>(call))
        count += found.functions.size() + found.incomplete;
    return count;
  };
  for (size_t count = countVirtualTargets(), before = 0;
       count != 0 && count != before;) {
    before = count;
    findCallees(/*narrow=*/true);
    count = countVirtualTargets();
  }
}

std::optional<SmallVector<sim::SimClassDeclOp>>
EvaluationStorageAnalysis::getClasses(Value handle) {
  Walk walk(*this, /*findClasses=*/true);
  if (!walk.run(handle, Walk::Kind::Handles))
    return std::nullopt;
  return walk.classes.takeVector();
}

bool EvaluationStorageAnalysis::isPrivateObject(Value handle) {
  assert(isa<sim::ClassHandleType>(handle.getType()));
  Walk walk(*this, /*findClasses=*/false);
  return walk.run(handle, Walk::Kind::Handles);
}

bool EvaluationStorageAnalysis::isPrivate(Value reference) {
  Value storage = getReferenceRoot(reference);
  if (storage.getDefiningOp<sim::SimRefAllocOp>())
    return true;
  if (storage.getDefiningOp<sim::SimContextStorageOp>())
    return false;
  if (auto known = knownPrivate.find(storage); known != knownPrivate.end())
    return known->second;
  Walk walk(*this, /*findClasses=*/false);
  bool result = walk.run(storage, Walk::Kind::Storage);
  knownPrivate.try_emplace(storage, result);
  return result;
}

} // namespace talos::analysis
