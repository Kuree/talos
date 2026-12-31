//===- EvaluationStorageAnalysis.cpp - What an evaluation owns ------------===//

#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "llvm/ADT/DenseSet.h"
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
};

DesignOrigins::DesignOrigins(sim::SimDesignOp design) : design(design) {}
DesignOrigins::~DesignOrigins() = default;

DesignOrigins::Index &DesignOrigins::getIndex() {
  if (!index)
    index = std::make_unique<Index>(design);
  return *index;
}

/// Follow the handles in a sampled expression back to their origins.
struct EvaluationStorageAnalysis::Walk {
  /// What to find out about a value.
  enum class Kind : uint8_t {
    /// Where the class handles in it come from.
    Handles,
    /// Where the class handles come from in what it refers to.
    Contents,
  };
  struct Item {
    Value value;
    Kind kind;
  };

  explicit Walk(EvaluationStorageAnalysis &analysis)
      : analysis(analysis), index(analysis.design.getIndex()) {}

  void push(Value value, Kind kind) {
    if (kind == Kind::Handles && !holdsHandle(value.getType()))
      return;
    if (seen.insert({value, unsigned(kind)}).second)
      pending.push_back({value, kind});
  }

  /// Returns false if the answer is not known, or if what is found is not of
  /// the evaluation.
  bool run(Value value, Kind kind) {
    push(value, kind);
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
      push(allocation.getInitialValue(), Kind::Handles);
      return pushStored(storage);
    }
    if (auto field = dyn_cast<sim::SimClassFieldRefOp>(source)) {
      push(field.getObject(), Kind::Handles);
      return pushProperty(field.getField());
    }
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
        push(incoming, item.kind);
      }
      return true;
    }
    auto function = dyn_cast<sim::SimFuncOp>(block->getParentOp());
    if (!function)
      return false;
    if (sim::getCapturedDescriptor(function, number))
      return false;
    auto pushActual = [&](Operation *call) {
      Value actual = getActual(call, number);
      if (actual)
        push(actual, item.kind);
      return actual != nullptr;
    };
    ArrayRef<Operation *> calls =
        analysis.callers.find(function.getOperation())->second;
    return !calls.empty() && llvm::all_of(calls, pushActual);
  }

  bool visitHandles(Item item) {
    if (auto argument = dyn_cast<BlockArgument>(item.value))
      return visitArgument(argument, item);
    Operation *source = item.value.getDefiningOp();
    if (isCall(source)) {
      Targets found = analysis.targets.lookup(source);
      if (found.incomplete)
        return false;
      unsigned number = cast<OpResult>(item.value).getResultNumber();
      for (sim::SimFuncOp function : found.functions)
        for (Block &block : function.getBody())
          if (auto result = dyn_cast<sim::SimReturnOp>(block.getTerminator()))
            push(result->getOperand(number), Kind::Handles);
      return true;
    }
    if (isa<sim::SimClassAllocOp, sim::SimClassCopyOp,
            sim::SimContainerCreateOp, sim::SimContainerCreateLikeOp,
            sim::SimAssocCreateOp>(source))
      return true;
    if (isa<sim::SimRefLoadOp, sim::SimArgumentRefLoadOp, sim::SimManagedLoadOp,
            sim::SimManagedElementLoadOp>(source)) {
      push(source->getOperand(0), Kind::Contents);
      return true;
    }
    if (isa<sim::SimContainerReadOp, sim::SimAssocReadOp,
            sim::SimAssocTryReadOp, sim::SimQueuePopOp>(source)) {
      push(source->getOperand(0), Kind::Handles);
      for (Value element : analysis.accesses->elements)
        push(element, Kind::Handles);
      return true;
    }
    if (!isPure(source) &&
        !isa<sim::SimClassCastOp, sim::SimContainerCloneOp>(source))
      return false;
    for (Value operand : source->getOperands())
      push(operand, Kind::Handles);
    return true;
  }

  /// Pushes what is stored into the property `name` of any object. Nothing but
  /// the evaluation stores into the objects that it makes.
  bool pushProperty(StringRef name) {
    for (Value object : analysis.accesses->copied)
      push(object, Kind::Handles);
    auto &fields = analysis.accesses->fields;
    auto found = fields.find(name);
    return found == fields.end() || llvm::all_of(found->second, [&](Value ref) {
             return pushStored(ref);
           });
  }

  /// Pushes what is stored through `reference` and the references made from it.
  /// Returns false if something else can write there.
  bool pushStored(Value reference) {
    SmallVector<Value> references;
    auto follow = [&](Value next) {
      if (!ReferenceWriteAnalysis::isBoundFormal(next) &&
          followed.insert(next).second)
        references.push_back(next);
    };
    if (followed.insert(reference).second)
      references.push_back(reference);
    while (!references.empty()) {
      Value next = references.pop_back_val();
      for (OpOperand &use : next.getUses())
        if (!visitUse(use, follow))
          return false;
    }
    return true;
  }

  bool visitUse(OpOperand &use, llvm::function_ref<void(Value)> follow) {
    Operation *user = use.getOwner();
    if (isa<sim::SimRefStoreOp, sim::SimArgumentRefStoreOp,
            sim::SimManagedStoreOp, sim::SimManagedElementStoreOp,
            sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
            sim::SimManagedNBAEnqueueMaskedOp,
            sim::SimReferencePathNBAEnqueueOp>(user)) {
      push(user->getOperand(0), Kind::Handles);
      return true;
    }
    if (auto copy = dyn_cast<sim::SimRefCopyOp>(user)) {
      push(copy.getSource(), Kind::Contents);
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
      Targets found = analysis.targets.lookup(user);
      for (sim::SimFuncOp function : found.functions)
        follow(function.getArgument(*formal));
      return !found.incomplete;
    }
    return !index.writes.visitUse(use, follow);
  }

  EvaluationStorageAnalysis &analysis;
  DesignOrigins::Index &index;
  SmallVector<Item> pending;
  llvm::DenseSet<std::pair<Value, unsigned>> seen;
  llvm::DenseSet<Value> followed;
};

Value EvaluationStorageAnalysis::getActual(Operation *call, unsigned index) {
  for (OpOperand &operand : call->getOpOperands())
    if (getFormal(operand) == index)
      return operand.get();
  return {};
}

EvaluationStorageAnalysis::Targets
EvaluationStorageAnalysis::resolve(Operation *operation) {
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

EvaluationStorageAnalysis::EvaluationStorageAnalysis(sim::SimFuncOp root,
                                                     DesignOrigins &design)
    : design(design) {
  SmallVector<Operation *> calls;
  auto addFunction = [&](sim::SimFuncOp function) {
    function.getBody().walk([&](Operation *operation) {
      if (isa<sim::SimFuncOp>(operation))
        return WalkResult::skip();
      if (isCall(operation))
        calls.push_back(operation);
      return WalkResult::advance();
    });
  };
  callers.insert({root.getOperation(), {}});
  addFunction(root);
  for (size_t next = 0; next != calls.size(); ++next) {
    Operation *call = calls[next];
    Targets found = resolve(call);
    for (sim::SimFuncOp function : found.functions) {
      auto [entry, inserted] = callers.insert({function.getOperation(), {}});
      entry->second.push_back(call);
      if (inserted)
        addFunction(function);
    }
    targets.try_emplace(call, std::move(found));
  }
}

std::optional<llvm::ArrayRef<sim::SimFuncOp>>
EvaluationStorageAnalysis::getCompleteTargets(Operation *call) const {
  auto found = targets.find(call);
  if (found == targets.end() || found->second.incomplete ||
      found->second.functions.empty())
    return std::nullopt;
  return llvm::ArrayRef<sim::SimFuncOp>(found->second.functions);
}

bool EvaluationStorageAnalysis::isPrivateObject(Value handle) {
  assert(isa<sim::ClassHandleType>(handle.getType()));
  if (!accesses) {
    accesses = std::make_shared<Accesses>();
    for (auto &[function, calls] : callers)
      function->walk([&](Operation *op) { accesses->add(op); });
  }
  Walk walk(*this);
  return walk.run(handle, Walk::Kind::Handles);
}

} // namespace talos::analysis
