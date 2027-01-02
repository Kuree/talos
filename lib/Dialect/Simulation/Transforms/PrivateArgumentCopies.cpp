//===- PrivateArgumentCopies.cpp - Calls that must not write --------------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/EvaluationStorageAnalysis.h"
#include "talos/Analysis/PostponedChangeAnalysis.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Dialect/Simulation/Transforms/VerifyPostponedChanges.h"
#include "talos/Transforms/Passes.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Transforms/Passes.h"
#include "llvm/ADT/SetVector.h"

#include <algorithm>
#include <map>

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMPRIVATEARGUMENTCOPIESPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// Reports container-size watches on the original design containers inside
/// `value` before cloning them into an evaluation-local copy, so an observer
/// or `$monitor` still wakes on in-place mutations of the original container
/// (IEEE 1800-2023 4.4.2.9, 21.2.3).
void reportOriginalContainers(OpBuilder &builder, Location location,
                              Value context, Value value) {
  Type type = value.getType();
  if (!sim::containsSequentialContainer(type))
    return;
  if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType>(type)) {
    Value watch = sim::SimManagedWatchOp::create(
        builder, location, sim::ManagedWatchType::get(builder.getContext()),
        value, sim::ManagedWatchKind::ContainerSize);
    sim::SimObserverManagedReadOp::create(builder, location, context, watch);
    return;
  }
  unsigned count = sim::getAggregateNumElements(type);
  for (unsigned index = 0; index < count; ++index) {
    Type elementType = sim::getAggregateElementType(type, index);
    if (!sim::containsSequentialContainer(elementType))
      continue;
    Value element;
    if (isa<sim::UnpackedUnionType>(type))
      element = sim::SimUnionExtractOp::create(builder, location, elementType,
                                               value, index);
    else
      element = sim::SimAggregateExtractOp::create(builder, location,
                                                   elementType, value, index);
    reportOriginalContainers(builder, location, context, element);
  }
}

/// The code that a function can run before it returns.
class CallGraph {
public:
  CallGraph(SymbolTable &table,
            llvm::function_ref<analysis::ClassDispatchAnalysis &()> dispatch)
      : table(table), dispatch(dispatch) {}

  sim::SimFuncOp getDirectCallee(Operation *op) {
    if (!isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp>(op))
      return {};
    auto callee = op->getAttrOfType<FlatSymbolRefAttr>("callee");
    return callee ? table.lookup<sim::SimFuncOp>(callee.getAttr())
                  : sim::SimFuncOp{};
  }

  analysis::ClassDispatchAnalysis &getDispatch() { return dispatch(); }

  template <typename VirtualCallOp>
  SmallVector<sim::SimFuncOp> getTargets(VirtualCallOp call) {
    analysis::ClassDispatchAnalysis &classes = dispatch();
    auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
    constexpr bool isTask =
        std::is_same_v<VirtualCallOp, sim::SimClassVirtualTaskCallOp>;
    SmallVector<sim::SimFuncOp> targets;
    for (auto method :
         classes.compatibleImplementations(classes.lookup(type), call.getSlot(),
                                           call.getSignatureId(), isTask))
      if (auto target =
              table.lookup<sim::SimFuncOp>(*method.getImplementation()))
        targets.push_back(target);
    return targets;
  }

private:
  SymbolTable &table;
  llvm::function_ref<analysis::ClassDispatchAnalysis &()> dispatch;
};

StringRef getFunctionName(sim::SimFuncOp function) {
  if (auto name = sim::get<sim::metadata::HierarchicalName>(function))
    return name.getValue();
  return function.getSymName();
}

/// The block where one evaluation of `root` starts. For a persistent `$monitor`
/// loop this is the body entered when `monitor.current` is true, so each
/// display starts from the design's current values (IEEE 1800-2023 21.2.3).
Block *getEvaluationBlock(sim::SimFuncOp root) {
  sim::SimMonitorCurrentOp current;
  root.walk([&](sim::SimMonitorCurrentOp op) { current = op; });
  if (current && current->hasOneUse()) {
    if (auto condBr = dyn_cast<cf::CondBranchOp>(*current->user_begin());
        condBr && condBr.getCondition() == current.getResult())
      return condBr.getTrueDest();
  }
  return &root.getBody().front();
}

bool isSchedulerWatchUse(Operation *user) {
  return isa<sim::SimObserverBindOp, sim::SimSuspendChangeOp,
             sim::SimSuspendAnyOp, sim::SimSuspendObserveOp>(user);
}

/// The variable that holds what `reference` refers to, or a reference that
/// this function cannot look behind.
Value getReferencedStorage(Value reference) {
  while (Operation *source = reference.getDefiningOp()) {
    if (auto path = dyn_cast<sim::SimReferencePathAssocOp>(source))
      reference = path.getOwnerReference();
    else if (auto path = dyn_cast<sim::SimReferencePathIndexOp>(source);
             path && path.getOwnerReference())
      reference = path.getOwnerReference();
    else if (isa<sim::SimArgumentRefFromRefOp, sim::SimArgumentRefFromPathOp,
                 sim::SimArgumentRefRetypeOp, sim::SimRefSubelementOp>(source))
      reference = source->getOperand(0);
    else
      break;
  }
  return reference;
}

/// The reference that a store writes through that makes a container or an entry
/// for a reference to an element, or null for any other operation.
Value getMadeElement(Operation *op) {
  if (!sim::makesReferencedElement(op))
    return {};
  if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
    return store.getReference();
  if (auto store = dyn_cast<sim::SimArgumentRefStoreOp>(op))
    return store.getReference();
  return {};
}

/// Makes the elements that references to local variables and to the private
/// copies `copies` need directly in the containers, as an assignment of an
/// element does. A store through a reference counts as one to the design.
void makeElementsInCopies(sim::SimFuncOp function,
                          const DenseSet<Value> &copies) {
  SmallVector<sim::SimArgumentRefStoreOp> stores;
  function.walk([&](sim::SimArgumentRefStoreOp store) {
    Value element = getMadeElement(store);
    if (!element)
      return;
    Value storage = getReferencedStorage(element);
    if (copies.contains(storage) || storage.getDefiningOp<sim::SimRefAllocOp>())
      stores.push_back(store);
  });
  for (sim::SimArgumentRefStoreOp store : stores) {
    auto view =
        store.getReference().getDefiningOp<sim::SimArgumentRefFromPathOp>();
    Operation *path = view ? view.getInput().getDefiningOp() : nullptr;
    OpBuilder builder(store);
    if (auto entry = dyn_cast_or_null<sim::SimReferencePathAssocOp>(path))
      sim::SimAssocWriteOp::create(builder, store.getLoc(), entry.getArray(),
                                   entry.getKey(), store.getValue());
    else if (auto element =
                 dyn_cast_or_null<sim::SimReferencePathIndexOp>(path))
      sim::SimContainerWriteOp::create(builder, store.getLoc(),
                                       element.getContainer(),
                                       element.getIndex(), store.getValue());
    else
      continue;
    store.erase();
  }
}

/// Worklist step for a single reference use (IEEE 1800-2023 4.4.2.9, 13.5.2).
bool visitReferenceUse(OpOperand &use, bool checkContainerMutation,
                       analysis::ReferenceWriteAnalysis &refWrites,
                       CallGraph &calls, bool &makesElement,
                       SmallVectorImpl<Value> &refs,
                       SmallPtrSetImpl<Value> &seenRefs,
                       SmallVectorImpl<Value> &loadedValues) {
  auto pushRef = [&](Value next) {
    if (seenRefs.insert(next).second)
      refs.push_back(next);
  };
  Operation *user = use.getOwner();
  // Making the element that a reference needs (7.8.7) is no write of the
  // source. A write through that reference is.
  if (sim::makesReferencedElement(user)) {
    makesElement = true;
    return false;
  }
  if (auto load = dyn_cast<sim::SimRefLoadOp>(user)) {
    if (checkContainerMutation &&
        sim::containsSequentialContainer(load.getResult().getType()))
      loadedValues.push_back(load.getResult());
    return false;
  }
  if (auto load = dyn_cast<sim::SimArgumentRefLoadOp>(user)) {
    if (checkContainerMutation &&
        sim::containsSequentialContainer(load.getResult().getType()))
      loadedValues.push_back(load.getResult());
    return false;
  }
  if (isa<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp,
          sim::SimReferencePathStringCharacterOp,
          sim::SimReferencePathAggregateElementOp,
          sim::SimReferencePathAggregateSliceOp>(user)) {
    pushRef(user->getResult(0));
    return false;
  }
  if (auto call = dyn_cast<sim::SimClassDirectCallOp>(user)) {
    sim::SimFuncOp callee = calls.getDirectCallee(call);
    unsigned formal = use.getOperandNumber() + 1;
    if (!callee || callee.isExternal() || callee.getBody().empty() ||
        formal >= callee.getNumArguments())
      return true;
    pushRef(callee.getArgument(formal));
    return false;
  }
  if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(user)) {
    SmallVector<sim::SimFuncOp> targets = calls.getTargets(call);
    unsigned formal = use.getOperandNumber() + 1;
    if (targets.empty())
      return true;
    for (sim::SimFuncOp target : targets) {
      if (target.isExternal() || target.getBody().empty() ||
          formal >= target.getNumArguments())
        return true;
      pushRef(target.getArgument(formal));
    }
    return false;
  }
  return refWrites.visitUse(use, [&](Value next) {
    if (!analysis::ReferenceWriteAnalysis::isBoundFormal(next))
      pushRef(next);
  });
}

/// Worklist step for a single use of a value loaded from sequential storage.
bool visitLoadedContainerUse(OpOperand &use, SmallVectorImpl<Value> &refs,
                             SmallPtrSetImpl<Value> &seenRefs,
                             SmallVectorImpl<Value> &loadedValues) {
  Value value = use.get();
  Operation *user = use.getOwner();
  if (isa<sim::SimContainerCloneOp, sim::SimManagedIsNullOp,
          sim::SimManagedWatchOp, sim::SimReturnOp, sim::SimDisplayOp>(user) ||
      sim::makesReferencedElement(user))
    return false;
  if (isa<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp>(user)) {
    if (seenRefs.insert(user->getResult(0)).second)
      refs.push_back(user->getResult(0));
    return false;
  }
  if (auto branch = dyn_cast<BranchOpInterface>(user)) {
    for (unsigned successor = 0, end = branch->getNumSuccessors();
         successor != end; ++successor) {
      SuccessorOperands operands = branch.getSuccessorOperands(successor);
      for (unsigned index = 0, count = operands.size(); index != count; ++index)
        if (operands[index] == value)
          loadedValues.push_back(
              branch->getSuccessor(successor)->getArgument(index));
    }
    return false;
  }
  if (isPure(user)) {
    for (Value result : user->getResults())
      loadedValues.push_back(result);
    return false;
  }
  if (auto effects = dyn_cast<MemoryEffectOpInterface>(user);
      effects && !effects.hasEffect<MemoryEffects::Write>()) {
    for (Value result : user->getResults())
      loadedValues.push_back(result);
    return false;
  }
  return true;
}

bool drainStorageWorklist(bool checkContainerMutation,
                          analysis::ReferenceWriteAnalysis &refWrites,
                          CallGraph &calls, bool &makesElement,
                          SmallVectorImpl<Value> &refs,
                          SmallPtrSetImpl<Value> &seenRefs,
                          SmallVectorImpl<Value> &loadedValues,
                          SmallPtrSetImpl<Value> &seenValues) {
  while (!refs.empty() || !loadedValues.empty()) {
    while (!refs.empty()) {
      Value ref = refs.pop_back_val();
      for (OpOperand &use : ref.getUses())
        if (visitReferenceUse(use, checkContainerMutation, refWrites, calls,
                              makesElement, refs, seenRefs, loadedValues))
          return true;
    }
    while (!loadedValues.empty()) {
      Value value = loadedValues.pop_back_val();
      // A number holds no container.
      if (sim::getPackedWidth(value.getType()) ||
          !seenValues.insert(value).second)
        continue;
      for (OpOperand &use : value.getUses())
        if (visitLoadedContainerUse(use, refs, seenRefs, loadedValues))
          return true;
    }
  }
  return false;
}

/// Whether one use of a loaded sequential container may mutate or escape it.
bool loadedUseMutatesOrEscapes(OpOperand &initialUse,
                               bool checkContainerMutation,
                               analysis::ReferenceWriteAnalysis &refWrites,
                               CallGraph &calls, bool &makesElement) {
  SmallVector<Value> refs;
  SmallPtrSet<Value, 8> seenRefs;
  SmallVector<Value> loadedValues;
  SmallPtrSet<Value, 8> seenValues;
  if (visitLoadedContainerUse(initialUse, refs, seenRefs, loadedValues))
    return true;
  return drainStorageWorklist(checkContainerMutation, refWrites, calls,
                              makesElement, refs, seenRefs, loadedValues,
                              seenValues);
}

/// Whether one use of `storage` may write through it directly, via a `ref`
/// callee, or by in-place mutation of a loaded container handle (IEEE
/// 1800-2023 4.4.2.9, 13.5.2). `makesElement` tells whether this use can make
/// an element for a reference, here or in a callee.
bool refUseMutatesOrEscapes(OpOperand &initialUse, bool checkContainerMutation,
                            analysis::ReferenceWriteAnalysis &refWrites,
                            CallGraph &calls, bool &makesElement) {
  SmallVector<Value> refs;
  SmallPtrSet<Value, 8> seenRefs{initialUse.get()};
  SmallVector<Value> loadedValues;
  SmallPtrSet<Value, 8> seenValues;
  if (visitReferenceUse(initialUse, checkContainerMutation, refWrites, calls,
                        makesElement, refs, seenRefs, loadedValues))
    return true;
  return drainStorageWorklist(checkContainerMutation, refWrites, calls,
                              makesElement, refs, seenRefs, loadedValues,
                              seenValues);
}

struct StorageUsePlan {
  bool hasMutating = false;
  bool hasNonMutating = false;
  bool nonMutatingMakesElement = false;
  SmallVector<OpOperand *> directReplace;
  struct MixedLoad {
    sim::SimRefLoadOp load;
    SmallVector<OpOperand *> nonMutatingUses;
  };
  SmallVector<MixedLoad> mixedLoads;
};

/// Classifies each use of `storage` independently so a dead or separate write
/// on another path does not disable a private copy for a read-only element
/// reference (IEEE 1800-2023 4.4.2.9, 7.8.7).
StorageUsePlan analyzeStorageUses(
    Value storage, bool checkContainerMutation,
    analysis::ReferenceWriteAnalysis &refWrites, CallGraph &calls,
    llvm::function_ref<bool(Operation *)> canReplaceUser = nullptr) {
  StorageUsePlan plan;
  for (OpOperand &use : storage.getUses()) {
    Operation *user = use.getOwner();
    if (isSchedulerWatchUse(user))
      continue;
    if (canReplaceUser && !canReplaceUser(user))
      continue;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(user);
        load && checkContainerMutation &&
        sim::containsSequentialContainer(load.getResult().getType())) {
      bool loadMutates = false;
      bool loadNonMutatingMakesElement = false;
      SmallVector<OpOperand *> nonMutatingLoadUses;
      for (OpOperand &loadUse : load.getResult().getUses()) {
        bool useMakesElement = false;
        if (loadedUseMutatesOrEscapes(loadUse, checkContainerMutation,
                                      refWrites, calls, useMakesElement)) {
          loadMutates = true;
        } else {
          nonMutatingLoadUses.push_back(&loadUse);
          loadNonMutatingMakesElement |= useMakesElement;
        }
      }
      if (!loadMutates) {
        plan.hasNonMutating = true;
        plan.nonMutatingMakesElement |= loadNonMutatingMakesElement;
        plan.directReplace.push_back(&use);
      } else {
        plan.hasMutating = true;
        if (loadNonMutatingMakesElement) {
          plan.hasNonMutating = true;
          plan.nonMutatingMakesElement = true;
          plan.mixedLoads.push_back({load, std::move(nonMutatingLoadUses)});
        }
      }
      continue;
    }
    bool useMakesElement = false;
    if (refUseMutatesOrEscapes(use, checkContainerMutation, refWrites, calls,
                               useMakesElement)) {
      plan.hasMutating = true;
    } else {
      plan.hasNonMutating = true;
      plan.nonMutatingMakesElement |= useMakesElement;
      plan.directReplace.push_back(&use);
    }
  }
  return plan;
}

/// Applies `plan` to redirect only non-mutating uses of `storage` to `priv`,
/// leaving mutating uses on the original design storage so their checks stay.
void applyStorageUsePlan(const StorageUsePlan &plan, Value priv) {
  for (OpOperand *use : plan.directReplace)
    use->set(priv);
  for (const StorageUsePlan::MixedLoad &mixed : plan.mixedLoads) {
    sim::SimRefLoadOp load = mixed.load;
    OpBuilder builder(load);
    builder.setInsertionPointAfter(load);
    Value privValue = sim::SimRefLoadOp::create(
        builder, load.getLoc(), load.getResult().getType(), priv);
    for (OpOperand *loadUse : mixed.nonMutatingUses) {
      if (auto isNull =
              dyn_cast<sim::SimManagedIsNullOp>(loadUse->getOwner())) {
        // Keep `is_null` on the original load for mutating branches; clone it
        // on the private load for any branch that publishes a private element.
        SmallVector<OpOperand *> privNullUses;
        for (OpOperand &nullUse : isNull.getResult().getUses()) {
          auto branch = dyn_cast<cf::CondBranchOp>(nullUse.getOwner());
          if (!branch || branch.getCondition() != isNull.getResult())
            continue;
          bool makesInPriv =
              llvm::any_of(*branch.getTrueDest(), [&](Operation &op) {
                return sim::has<sim::metadata::MakesReferencedElement>(&op) &&
                       op.getNumOperands() >= 2 && op.getOperand(1) == priv;
              });
          if (makesInPriv)
            privNullUses.push_back(&nullUse);
        }
        if (privNullUses.empty())
          continue;
        if (privNullUses.size() ==
            static_cast<size_t>(std::distance(isNull.getResult().use_begin(),
                                              isNull.getResult().use_end()))) {
          loadUse->set(privValue);
        } else {
          OpBuilder nullBuilder(isNull);
          nullBuilder.setInsertionPointAfter(isNull);
          Value privNull = sim::SimManagedIsNullOp::create(
              nullBuilder, isNull.getLoc(), isNull.getType(), privValue);
          for (OpOperand *nullUse : privNullUses)
            nullUse->set(privNull);
        }
        continue;
      }
      loadUse->set(privValue);
    }
  }
}

struct VirtualDispatchEntry {
  sim::SimClassDeclOp concreteClass;
  sim::SimFuncOp target;
};

/// Resolves every compatible concrete class for a virtual call and orders them
/// most-derived-first so a sequential `class.is_instance` chain always picks
/// the exact dynamic override (IEEE 1800-2023 8.20).
template <typename VirtualCallOp>
SmallVector<VirtualDispatchEntry> collectVirtualDispatchEntries(
    VirtualCallOp call, analysis::ClassDispatchAnalysis &dispatch,
    SymbolTable &table, bool &incomplete) {
  constexpr bool isTask =
      std::is_same_v<VirtualCallOp, sim::SimClassVirtualTaskCallOp>;
  auto staticType = cast<sim::ClassHandleType>(call.getReceiver().getType());
  sim::SimClassDeclOp staticClass = dispatch.lookup(staticType);
  incomplete = !staticClass;
  SmallVector<sim::SimClassDeclOp> concrete =
      dispatch.compatibleConcreteClasses(staticClass);
  auto classDepth = [&](sim::SimClassDeclOp cls) -> unsigned {
    unsigned depth = 0;
    size_t limit = dispatch.getClasses().size();
    while (cls && depth < limit) {
      auto base = cls.getBase();
      if (!base)
        break;
      cls = dispatch.lookup(*base);
      ++depth;
    }
    return depth;
  };
  llvm::sort(concrete, [&](sim::SimClassDeclOp a, sim::SimClassDeclOp b) {
    unsigned da = classDepth(a);
    unsigned db = classDepth(b);
    if (da != db)
      return da > db;
    return a.getId() < b.getId();
  });
  SmallVector<VirtualDispatchEntry> entries;
  entries.reserve(concrete.size());
  for (sim::SimClassDeclOp cls : concrete) {
    sim::SimClassMethodDeclOp method =
        dispatch.resolve(cls, call.getSlot(), call.getSignatureId());
    if (!method || method.getIsPure() || method.getIsTask() != isTask ||
        !method.getImplementationAttr() || !method.getSignatureIdAttr() ||
        method.getSignatureId() != call.getSignatureId()) {
      incomplete = true;
      continue;
    }
    auto target = table.lookup<sim::SimFuncOp>(*method.getImplementation());
    if (!target || target.isExternal() || target.getBody().empty()) {
      incomplete = true;
      continue;
    }
    entries.push_back({cls, target});
  }
  return entries;
}

/// Replaces `call` with a guarded closed-world dispatch chain so private
/// storage references can be passed across virtual method boundaries while
/// preserving IEEE 1800-2023 8.4 null-handle errors and 8.20 dynamic dispatch.
template <typename Call>
void rewriteVirtualCall(
    Call call, ArrayRef<VirtualDispatchEntry> entries,
    const DenseMap<Operation *, SmallVector<uint64_t>> &neededSorted,
    const std::map<std::pair<Operation *, SmallVector<uint64_t>>,
                   sim::SimFuncOp> &clones,
    llvm::function_ref<Value(uint64_t)> lookupPrivateRef) {
  IRRewriter rewriter(call.getContext());
  Location loc = call.getLoc();
  Value receiver = call.getReceiver();
  SmallVector<Value> baseArgs(call.getArguments());
  constexpr bool task = std::is_same_v<Call, sim::SimClassVirtualTaskCallOp>;
  SmallVector<Type> resultTypes(call->getResultTypes());
  Block *head = call->getBlock();
  Region *region = head->getParent();

  rewriter.setInsertionPoint(call);
  Value isNull = sim::SimManagedIsNullOp::create(
      rewriter, loc, rewriter.getI1Type(), receiver);
  Block *continuation;
  if constexpr (task)
    continuation = call.getContinuation();
  else
    continuation = rewriter.splitBlock(head, call->getIterator());
  SmallVector<BlockArgument> mergedResults;
  for (Type type : resultTypes)
    mergedResults.push_back(continuation->addArgument(type, loc));

  Block *nullBlock = rewriter.createBlock(region, continuation->getIterator());
  rewriter.setInsertionPointToEnd(nullBlock);
  Value nullReceiver =
      sim::SimClassNullOp::create(rewriter, loc, receiver.getType());
  if constexpr (task) {
    SmallVector<Value> values(baseArgs);
    llvm::append_range(values, call.getContinuationOperands());
    sim::SimClassVirtualTaskCallOp::create(
        rewriter, loc, nullReceiver, call.getMethodAttr(), call.getSlotAttr(),
        call.getSignatureIdAttr(), values, call.getArgumentCountAttr(),
        call.getSiteAttr(), continuation);
  } else {
    auto fallback = sim::SimClassVirtualCallOp::create(
        rewriter, loc, resultTypes, nullReceiver, call.getMethodAttr(),
        call.getSlotAttr(), call.getSignatureIdAttr(), baseArgs);
    cf::BranchOp::create(rewriter, loc, continuation, fallback.getResults());
  }
  DenseMap<Operation *, Block *> targetBlocks;
  for (VirtualDispatchEntry entry : entries) {
    Operation *targetOp = entry.target.getOperation();
    auto [it, inserted] = targetBlocks.try_emplace(targetOp, nullptr);
    if (!inserted)
      continue;
    Block *targetBlock =
        rewriter.createBlock(region, continuation->getIterator());
    it->second = targetBlock;
    rewriter.setInsertionPointToEnd(targetBlock);

    const SmallVector<uint64_t> &targetNeeded = neededSorted.lookup(targetOp);
    sim::SimFuncOp callee = !neededSorted.contains(targetOp)
                                ? entry.target
                                : clones.at({targetOp, targetNeeded});
    Type expectedReceiver = callee.getFunctionType().getInput(1);
    Value adjustedReceiver = receiver;
    if (adjustedReceiver.getType() != expectedReceiver)
      adjustedReceiver = sim::SimClassCastOp::create(
          rewriter, loc, expectedReceiver, adjustedReceiver);
    SmallVector<Value> callArgs(baseArgs);
    for (uint64_t id : targetNeeded)
      callArgs.push_back(lookupPrivateRef(id));
    if constexpr (task) {
      auto caller = call->template getParentOfType<sim::SimFuncOp>();
      SmallVector<Value> operands{caller.getArgument(0), adjustedReceiver};
      llvm::append_range(operands, callArgs);
      auto count = rewriter.getI64IntegerAttr(operands.size());
      llvm::append_range(operands, call.getContinuationOperands());
      sim::SimTaskCallOp::create(rewriter, loc, FlatSymbolRefAttr::get(callee),
                                 operands, count, call.getSiteAttr(),
                                 continuation);
    } else {
      auto direct = sim::SimClassDirectCallOp::create(
          rewriter, loc, callee.getFunctionType().getResults(),
          FlatSymbolRefAttr::get(callee), adjustedReceiver, callArgs);
      SmallVector<Value> branchValues;
      branchValues.reserve(resultTypes.size());
      for (auto [res, expectedType] :
           llvm::zip_equal(direct.getResults(), resultTypes)) {
        if (res.getType() != expectedType)
          branchValues.push_back(
              sim::SimClassCastOp::create(rewriter, loc, expectedType, res));
        else
          branchValues.push_back(res);
      }
      cf::BranchOp::create(rewriter, loc, continuation, branchValues);
    }
  }

  // Build the chain from the default case backwards. Classes that
  // inherit the same implementation can share a destination (8.20).
  Block *dispatchEntry = targetBlocks.lookup(entries.back().target);
  for (VirtualDispatchEntry entry : llvm::reverse(entries.drop_back())) {
    Block *match = targetBlocks.lookup(entry.target);
    if (match == dispatchEntry)
      continue;
    Block *test = rewriter.createBlock(region, continuation->getIterator());
    Value isInst = sim::SimClassIsInstanceOp::create(
        rewriter, loc, rewriter.getI1Type(), receiver,
        FlatSymbolRefAttr::get(entry.concreteClass));
    cf::CondBranchOp::create(rewriter, loc, isInst, match, ValueRange{},
                             dispatchEntry, ValueRange{});
    dispatchEntry = test;
  }

  if constexpr (task)
    rewriter.setInsertionPoint(call);
  else
    rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, loc, isNull, nullBlock, ValueRange{},
                           dispatchEntry, ValueRange{});

  for (auto [result, merged] :
       llvm::zip_equal(call->getResults(), mergedResults))
    result.replaceAllUsesWith(merged);
  rewriter.eraseOp(call);
}

void rewriteDirectCall(Operation *op, sim::SimFuncOp newCallee,
                       ArrayRef<Value> extraArgs) {
  // The call site declaration still names the source subroutine.
  sim::remove<sim::metadata::VpiCallSite>(op);
  op->setAttr("callee", FlatSymbolRefAttr::get(newCallee));
  if (extraArgs.empty())
    return;
  if (auto call = dyn_cast<sim::SimCallOp>(op)) {
    call.getOperandsMutable().append(extraArgs);
  } else if (auto call = dyn_cast<sim::SimClassDirectCallOp>(op)) {
    call.getArgumentsMutable().append(extraArgs);
  } else if (auto call = dyn_cast<sim::SimTaskCallOp>(op)) {
    SmallVector<Value> newValues;
    newValues.reserve(call.getValues().size() + extraArgs.size());
    llvm::append_range(newValues, call.getArguments());
    llvm::append_range(newValues, extraArgs);
    llvm::append_range(newValues, call.getContinuationOperands());
    call.getValuesMutable().assign(newValues);
    call.setArgumentCount(call.getArgumentCount() + extraArgs.size());
  }
}

struct FunctionSummary {
  bool needsChecks = false;
  DenseSet<uint64_t> ownStaticArgs;
  DenseSet<uint64_t> writtenStaticArgs;
  DenseSet<uint64_t> nonOwnMutated;
  DenseSet<uint64_t> nonOwnReadable;
  // Variables with containers in which a read-only reference makes elements.
  DenseSet<uint64_t> madeElements;
  DenseMap<uint64_t, sim::RefType> storageTypes;
  DenseSet<uint64_t> capturedDescriptors;
  DenseSet<uint64_t> mismatchedDescriptors;
};

class TalosSimPrivateArgumentCopiesPass final
    : public impl::TalosSimPrivateArgumentCopiesPassBase<
          TalosSimPrivateArgumentCopiesPass> {
  void runOnOperation() override {
    auto functions = getOperation().getOps<sim::SimFuncOp>();
    bool makesElements = llvm::any_of(functions, [](sim::SimFuncOp function) {
      return function
          .walk([](Operation *op) {
            return sim::has<sim::metadata::MakesReferencedElement>(op)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted();
    });
    auto readOnlyRoots = analysis::postponedRoots(getOperation());
    if (!readOnlyRoots.empty()) {
      SymbolTable table(getOperation());
      auto dispatch = [&]() -> analysis::ClassDispatchAnalysis & {
        return getAnalysis<analysis::ClassDispatchAnalysis>();
      };
      CallGraph calls(table, dispatch);
      if (failed(createCopies(calls, table, readOnlyRoots, makesElements)))
        return signalPassFailure();
    } else if (failed(checkWrites()))
      return signalPassFailure();
    // From here on each store is one like any other.
    for (sim::SimFuncOp function : functions)
      sim::remove<sim::metadata::StaticArguments>(function);
    if (makesElements) {
      for (sim::SimFuncOp function : functions)
        function.walk([](Operation *op) {
          sim::remove<sim::metadata::MakesReferencedElement>(op);
        });
    }
    markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }

  /// Reports what changes a variable, net or object in the Postponed region
  /// (IEEE 1800-2023 4.4.2.9). This is the only place where an evaluation still
  /// has all its writes and already has its private copies: optimizations
  /// remove a write to what nothing reads.
  LogicalResult checkWrites() {
    if (failed(sim::verifyPostponedChanges(getOperation())))
      return failure();
    sim::mark<sim::metadata::PostponedChecked>(getOperation());
    return success();
  }

  LogicalResult createCopies(CallGraph &calls, SymbolTable &table,
                             MutableArrayRef<sim::SimFuncOp> roots,
                             bool makesElements) {
    // Summarize only functions reached from a read-only root.
    analysis::ReferenceWriteAnalysis refWrites(table);
    DenseMap<Operation *, FunctionSummary> summaries;
    auto getSummary = [&](sim::SimFuncOp function) -> const FunctionSummary & {
      auto [it, inserted] = summaries.try_emplace(function.getOperation());
      if (!inserted)
        return it->second;
      FunctionSummary &summary = it->second;
      summary.needsChecks = analysis::needsPostponedChecks(function);
      if (auto args = sim::get<sim::metadata::StaticArguments>(function))
        for (int64_t id : args.asArrayRef())
          summary.ownStaticArgs.insert(static_cast<uint64_t>(id));
      auto addStorage = [&](uint64_t id, Value storage) {
        auto type = dyn_cast<sim::RefType>(storage.getType());
        if (!type)
          return;
        auto [known, inserted] = summary.storageTypes.try_emplace(id, type);
        if (!inserted && known->second != type)
          summary.mismatchedDescriptors.insert(id);
        StorageUsePlan plan = analyzeStorageUses(
            storage, sim::containsSequentialContainer(type.getElementType()),
            refWrites, calls);
        if (plan.hasMutating)
          (summary.ownStaticArgs.contains(id) ? summary.writtenStaticArgs
                                              : summary.nonOwnMutated)
              .insert(id);
        if (plan.hasNonMutating && !summary.ownStaticArgs.contains(id))
          summary.nonOwnReadable.insert(id);
        if (plan.nonMutatingMakesElement)
          summary.madeElements.insert(id);
      };
      for (unsigned index = 0; index < function.getNumArguments(); ++index)
        if (auto id = sim::getCapturedDescriptor(function, index)) {
          if (!function.isExternal() && function.getArgument(index).use_empty())
            continue;
          summary.capturedDescriptors.insert(*id);
          if (!function.isExternal())
            addStorage(*id, function.getArgument(index));
        }
      function.walk([&](sim::SimContextStorageOp storage) {
        addStorage(storage.getId(), storage.getResult());
      });
      return summary;
    };

    bool overridesScanned = false;
    DenseMap<uint64_t, Operation *> overrides;
    Operation *unknownOverride = nullptr;
    auto ensureOverridesScanned = [&]() {
      if (overridesScanned)
        return;
      overridesScanned = true;
      for (auto function : getOperation().getOps<sim::SimFuncOp>()) {
        function.walk([&](Operation *op) {
          if (!isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp>(op))
            return;
          Value target = op->getOperand(0);
          if (!isa<sim::RefType>(target.getType()))
            return;
          if (auto id = sim::getNamedDescriptor(target))
            overrides.try_emplace(*id, op);
          else
            unknownOverride = op;
        });
      }
    };

    bool declarationsIndexed = false;
    DenseMap<uint64_t, sim::SimCodeUnitDeclOp> declarations;
    uint64_t nextID = 1;
    auto ensureDeclarationsIndexed = [&]() {
      if (declarationsIndexed)
        return;
      declarationsIndexed = true;
      for (auto decl : getOperation().getOps<sim::SimCodeUnitDeclOp>())
        declarations[decl.getId()] = decl;
    };

    using CloneKey = std::pair<Operation *, SmallVector<uint64_t>>;
    std::map<CloneKey, sim::SimFuncOp> clones;
    SmallVector<sim::SimFuncOp> created;

    auto allocateCopy = [&](sim::SimFuncOp function, ArrayRef<uint64_t> needed,
                            const DenseMap<uint64_t, sim::RefType> &types) {
      OpBuilder builder(function);
      auto copy = cast<sim::SimFuncOp>(function->clone());
      std::string baseName = (function.getSymName() + ".__private").str();
      std::string symName = baseName;
      for (unsigned suffix = 1; table.lookup(symName); ++suffix)
        symName = baseName + "_" + std::to_string(suffix);
      copy.setSymName(symName);
      copy.setVisibility(SymbolTable::Visibility::Private);
      table.insert(copy, std::next(function->getIterator()));
      sim::remove<sim::metadata::Bindings>(copy);
      sim::remove<sim::metadata::StaticArguments>(copy);
      sim::remove<sim::metadata::ClassMethod>(copy);
      sim::remove<sim::metadata::VoidFunction>(copy);
      sim::remove<sim::metadata::ThisArgument>(copy);
      sim::remove<sim::metadata::PassesWritableReference>(copy);
      for (NamedAttribute attribute :
           llvm::to_vector(copy->getDiscardableAttrs()))
        if (isa_and_nonnull<dpi::DPIDialect>(attribute.getNameDialect()))
          copy->removeDiscardableAttr(attribute.getName());
      if (auto id = function.getCodeUnitId())
        if (auto declaration = declarations.lookup(*id)) {
          while (declarations.contains(nextID))
            ++nextID;
          copy.setCodeUnitIdAttr(builder.getI64IntegerAttr(nextID));
          sim::SimCodeUnitDeclOp::create(
              builder, function.getLoc(), nextID++, declaration.getScopeId(),
              function.getEntryKind(), declaration.getHierarchicalName(),
              builder.getStringAttr("subroutine with private arguments"),
              builder.getUnitAttr());
        }

      // Append one !simulation.ref<T> parameter per privatized descriptor.
      MLIRContext *context = copy.getContext();
      SmallVector<Type> inputs(copy.getFunctionType().getInputs());
      SmallVector<Attribute> argAttrs;
      if (ArrayAttr existing = copy.getArgAttrsAttr())
        argAttrs.assign(existing.begin(), existing.end());
      else
        argAttrs.assign(inputs.size(), builder.getDictionaryAttr({}));
      DictionaryAttr formalAttr = builder.getDictionaryAttr(
          {sim::named<sim::metadata::CaptureKind>(
              sim::CaptureKindAttr::get(context, sim::CaptureKind::Formal))});
      Block &entry = copy.getBody().front();
      for (uint64_t id : needed) {
        sim::RefType refType = types.lookup(id);
        inputs.push_back(refType);
        argAttrs.push_back(formalAttr);
        entry.addArgument(refType, copy.getLoc());
      }
      copy.setFunctionType(FunctionType::get(
          context, inputs, copy.getFunctionType().getResults()));
      copy.setArgAttrsAttr(builder.getArrayAttr(argAttrs));
      created.push_back(copy);
      return copy;
    };

    // A block sampler can also run in Active, where calls use their
    // ordinary static arguments. Register the Postponed copy on a distinct
    // boundary so it and its callees can take private copies (4.4.2.9).
    analysis::DesignOrigins origins(getOperation());
    DenseMap<Operation *, sim::SimFuncOp> samplers;
    for (sim::SimFuncOp root : roots)
      if (sim::has<sim::metadata::CovergroupBlockEventSampleEvaluator>(root))
        samplers[root] = root;
    DenseMap<uint64_t, int64_t> boundaries;
    if (!samplers.empty()) {
      bool writes = false;
      for (auto [function, sampler] : samplers) {
        analysis::EvaluationStorageAnalysis graph(sampler, origins);
        for (auto &[callee, edges] : graph.getCallers())
          writes |= getSummary(cast<sim::SimFuncOp>(callee)).needsChecks;
      }
      if (writes) {
        ensureDeclarationsIndexed();
        for (auto &root : roots)
          if (samplers.contains(root)) {
            auto copy =
                allocateCopy(root, {}, DenseMap<uint64_t, sim::RefType>());
            samplers[root] = copy;
            root = copy;
          }
        DenseSet<int64_t> used;
        getOperation().walk([&](sim::SimCovergroupBlockEventFireOp fire) {
          used.insert(fire.getTargetId());
        });
        SmallVector<sim::SimCovergroupBlockEventRegisterOp> registrations;
        getOperation().walk([&](sim::SimCovergroupBlockEventRegisterOp op) {
          used.insert_range(op.getTargetIds());
          registrations.push_back(op);
        });
        int64_t next = 1;
        for (auto op : registrations) {
          auto bind = op.getSampler().getDefiningOp<sim::SimObserverBindOp>();
          auto sampler = samplers.lookup(table.lookup(bind.getEvaluator()));
          if (!sampler)
            continue;
          SmallVector<int64_t> ids;
          for (int64_t id : op.getTargetIds()) {
            auto &copy = boundaries[id];
            if (!copy) {
              while (used.contains(next))
                ++next;
              copy = next++;
            }
            ids.push_back(copy);
          }
          OpBuilder builder(op);
          auto binding = cast<sim::SimObserverBindOp>(builder.clone(*bind));
          binding.setEvaluatorAttr(FlatSymbolRefAttr::get(sampler));
          sim::SimCovergroupBlockEventRegisterOp::create(
              builder, op.getLoc(), op.getExecutionContext(), op.getHandle(),
              op.getReceiver(), binding.getResult(),
              builder.getDenseI64ArrayAttr(ids), op.getEventKindsAttr());
        }
      }
    }

    auto usesPrivateBoundary = [&](sim::SimFuncOp function) {
      return !boundaries.empty() &&
             llvm::any_of(function.getBody()
                              .getOps<sim::SimCovergroupBlockEventFireOp>(),
                          [&](auto fire) {
                            return boundaries.contains(fire.getTargetId());
                          });
    };
    bool invalid = false;
    for (sim::SimFuncOp root : roots) {
      // An impure import is checked before entry. Follow direct calls
      // and all compatible virtual methods, including recursive calls.
      SmallVector<sim::SimFuncOp> directList;
      DenseMap<Operation *, SmallVector<sim::SimFuncOp>> callers;
      DenseMap<Operation *, Operation *> callSiteFor;
      analysis::EvaluationStorageAnalysis graph(root, origins);
      for (auto &[callee, sites] : graph.getCallers()) {
        if (callee == root)
          continue;
        directList.push_back(cast<sim::SimFuncOp>(callee));
        callSiteFor[callee] = sites.front();
        for (auto *site : sites)
          callers[callee].push_back(site->getParentOfType<sim::SimFuncOp>());
      }

      // Compute the set of static descriptors written by direct or virtual
      // callees of `root`, and remember one writer per descriptor for
      // diagnostics.
      DenseMap<uint64_t, sim::SimFuncOp> writerOf;
      DenseSet<uint64_t> privSet;
      for (sim::SimFuncOp callee : directList) {
        const FunctionSummary &summary = getSummary(callee);
        for (uint64_t id : summary.writtenStaticArgs) {
          privSet.insert(id);
          writerOf.try_emplace(id, callee);
        }
      }

      // A reference to an element of a container can make the element
      // (7.8.7). It does so in a private copy too, unless something else keeps
      // the variable from having one.
      SmallVector<sim::SimFuncOp> reached(directList);
      reached.push_back(root);
      DenseSet<uint64_t> made;
      if (makesElements)
        for (sim::SimFuncOp function : reached)
          makeElementsInCopies(function, {});
      for (sim::SimFuncOp function : reached)
        for (uint64_t id : getSummary(function).madeElements)
          if (!privSet.contains(id))
            made.insert(id);
      if (!made.empty())
        ensureOverridesScanned();
      for (uint64_t id : made) {
        DenseSet<Type> types;
        bool blocked = unknownOverride || overrides.contains(id);
        for (sim::SimFuncOp function : reached) {
          const FunctionSummary &summary = getSummary(function);
          blocked |=
              summary.mismatchedDescriptors.contains(id) ||
              (function != root && summary.capturedDescriptors.contains(id));
          if (auto type = summary.storageTypes.find(id);
              type != summary.storageTypes.end())
            types.insert(type->second);
        }
        if (!blocked && types.size() == 1)
          privSet.insert(id);
      }

      // Isolate the checks from ordinary calls, including virtual calls on
      // the same receiver. A copy with no extra arguments carries only checks.
      llvm::SetVector<Operation *> checked;
      for (sim::SimFuncOp callee : directList)
        if (summaries[callee].needsChecks || usesPrivateBoundary(callee))
          checked.insert(callee);
      if (privSet.empty() && checked.empty())
        continue;
      for (size_t i = 0; i < checked.size(); ++i)
        for (sim::SimFuncOp caller : callers[checked[i]])
          if (caller != root)
            checked.insert(caller);

      ensureOverridesScanned();
      ensureDeclarationsIndexed();
      (void)getSummary(root);

      SmallVector<uint64_t> privDescriptors(privSet.begin(), privSet.end());
      llvm::sort(privDescriptors);

      // Verify overrides, captured-descriptor conflicts on callees, and uniform
      // storage types across every function that will use each privatized
      // descriptor.
      DenseMap<uint64_t, sim::RefType> privTypes;
      bool rootInvalid = false;
      auto emitConflict = [&](uint64_t id, Operation *overrideOp,
                              StringRef reason) {
        sim::SimFuncOp writer = writerOf.lookup(id);
        Operation *site = callSiteFor.lookup(writer);
        if (!site)
          site = root;
        auto diagnostic =
            site->emitError("the static ")
            << (writer && writer.getEntryKind() == sim::EntryKind::Task
                    ? "task '"
                    : "function '")
            << (writer ? getFunctionName(writer) : getFunctionName(root))
            << "' cannot be called where nothing may be written, because ";
        if (overrideOp) {
          diagnostic << "a force or a procedural continuous assignment "
                     << (overrideOp == unknownOverride ? "may hold its argument"
                                                       : "holds its argument");
        } else {
          diagnostic << reason;
        }
        diagnostic << " '" << getVariableName(id) << "'";
        if (overrideOp)
          diagnostic.attachNote(overrideOp->getLoc())
              << "the variable is overridden here";
        invalid = true;
        rootInvalid = true;
      };

      for (uint64_t id : privDescriptors) {
        if (Operation *overrideOp = overrides.lookup(id)) {
          emitConflict(id, overrideOp, "");
          continue;
        }
        if (unknownOverride) {
          emitConflict(id, unknownOverride, "");
          continue;
        }
        sim::RefType commonType;
        bool typeBad = false;
        auto checkFunction = [&](sim::SimFuncOp fn, bool isRoot) {
          const FunctionSummary &summary = summaries[fn];
          if (!isRoot && summary.capturedDescriptors.contains(id)) {
            emitConflict(id, nullptr, "a callee captures its variable");
            typeBad = true;
            return;
          }
          if (summary.mismatchedDescriptors.contains(id)) {
            emitConflict(id, nullptr, "its variable has incompatible types");
            typeBad = true;
            return;
          }
          if (auto found = summary.storageTypes.find(id);
              found != summary.storageTypes.end()) {
            if (!commonType)
              commonType = found->second;
            else if (commonType != found->second) {
              emitConflict(id, nullptr, "its variable has incompatible types");
              typeBad = true;
            }
          }
        };
        checkFunction(root, /*isRoot=*/true);
        for (sim::SimFuncOp callee : directList)
          if (!typeBad)
            checkFunction(callee, /*isRoot=*/false);
        if (!typeBad && !commonType) {
          emitConflict(id, nullptr, "its variable has no storage reference");
          typeBad = true;
        }
        if (!typeBad)
          privTypes[id] = commonType;
      }
      if (rootInvalid)
        continue;

      // Compute the subset of `privDescriptors` needed by each direct callee
      // (either used directly or needed by a transitive direct callee).
      DenseMap<Operation *, DenseSet<uint64_t>> neededSets;
      for (sim::SimFuncOp callee : directList) {
        const FunctionSummary &summary = summaries[callee];
        auto &needed = neededSets[callee];
        for (uint64_t id : privDescriptors)
          if (summary.storageTypes.contains(id) &&
              (summary.ownStaticArgs.contains(id) ||
               summary.nonOwnReadable.contains(id)))
            needed.insert(id);
      }
      for (uint64_t id : privDescriptors) {
        SmallVector<Operation *> work;
        for (sim::SimFuncOp callee : directList)
          if (neededSets[callee].contains(id))
            work.push_back(callee);
        while (!work.empty())
          for (sim::SimFuncOp caller : callers[work.pop_back_val()])
            if (caller != root && neededSets[caller].insert(id).second)
              work.push_back(caller);
      }
      DenseMap<Operation *, SmallVector<uint64_t>> neededSorted;
      for (sim::SimFuncOp callee : directList) {
        if (!checked.contains(callee) && neededSets[callee].empty())
          continue;
        auto &vec = neededSorted[callee];
        vec.assign(neededSets[callee].begin(), neededSets[callee].end());
        llvm::sort(vec);
      }

      auto virtualCallNeedsRewrite = [&](Operation *op) {
        auto needsCopy = [&](auto call) {
          return !call.getReceiver()
                      .template getDefiningOp<sim::SimClassNullOp>() &&
                 llvm::any_of(calls.getTargets(call),
                              [&](sim::SimFuncOp target) {
                                return neededSorted.contains(target);
                              });
        };
        if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op))
          return needsCopy(call);
        if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op))
          return needsCopy(call);
        return false;
      };

      // Create any clones not already cached for `(callee, needed)`.
      SmallVector<std::pair<sim::SimFuncOp, sim::SimFuncOp>> newlyCreated;
      for (sim::SimFuncOp callee : directList) {
        if (!neededSorted.contains(callee))
          continue;
        const SmallVector<uint64_t> &needed = neededSorted[callee];
        CloneKey key{callee.getOperation(), needed};
        auto [it, inserted] = clones.try_emplace(key);
        if (inserted) {
          sim::SimFuncOp copy = allocateCopy(callee, needed, privTypes);
          it->second = copy;
          newlyCreated.emplace_back(callee, copy);
        }
      }

      auto redirectCalls = [&](ArrayRef<Operation *> direct,
                               ArrayRef<Operation *> indirect,
                               const DenseMap<uint64_t, Value> &locals) {
        for (Operation *op : direct) {
          sim::SimFuncOp callee = calls.getDirectCallee(op);
          const auto &needed = neededSorted[callee];
          SmallVector<Value> args;
          for (uint64_t id : needed)
            args.push_back(locals.lookup(id));
          rewriteDirectCall(op, clones.at({callee, needed}), args);
        }
        auto rewrite = [&](auto call) {
          bool incomplete = false;
          auto entries = collectVirtualDispatchEntries(
              call, calls.getDispatch(), table, incomplete);
          if (!incomplete && !entries.empty())
            rewriteVirtualCall(call, entries, neededSorted, clones,
                               [&](uint64_t id) { return locals.lookup(id); });
        };
        for (Operation *op : indirect)
          if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op))
            rewrite(call);
          else
            rewrite(cast<sim::SimClassVirtualTaskCallOp>(op));
      };

      // Rewrite newly created clones: bind their privatized descriptors to the
      // appended parameters and forward those parameters to direct and virtual
      // callees.
      for (auto [orig, copy] : newlyCreated) {
        const SmallVector<uint64_t> &needed = neededSorted[orig];
        const FunctionSummary &summary = summaries[orig];
        unsigned baseArg = copy.getNumArguments() - needed.size();
        DenseMap<uint64_t, Value> paramOf;
        for (auto [offset, id] : llvm::enumerate(needed))
          paramOf[id] = copy.getArgument(baseArg + offset);

        SmallVector<sim::SimContextStorageOp> storagesToReplace;
        SmallVector<sim::SimContextStorageOp> partialStorages;
        SmallVector<Operation *> callsToRewrite;
        SmallVector<Operation *> virtualCallsToRewrite;
        copy.walk([&](Operation *op) {
          if (auto storage = dyn_cast<sim::SimContextStorageOp>(op)) {
            uint64_t id = storage.getId();
            if (paramOf.contains(id)) {
              if (summary.ownStaticArgs.contains(id) ||
                  !summary.nonOwnMutated.contains(id))
                storagesToReplace.push_back(storage);
              else if (summary.nonOwnReadable.contains(id))
                partialStorages.push_back(storage);
            }
          } else if (sim::SimFuncOp callee = calls.getDirectCallee(op)) {
            if (neededSorted.contains(callee))
              callsToRewrite.push_back(op);
          } else if (virtualCallNeedsRewrite(op)) {
            virtualCallsToRewrite.push_back(op);
          }
        });
        for (sim::SimContextStorageOp storage : storagesToReplace) {
          storage.getResult().replaceAllUsesWith(
              paramOf.lookup(storage.getId()));
          storage.erase();
        }
        for (sim::SimContextStorageOp storage : partialStorages) {
          auto type = cast<sim::RefType>(storage.getResult().getType());
          StorageUsePlan plan = analyzeStorageUses(
              storage.getResult(),
              sim::containsSequentialContainer(type.getElementType()),
              refWrites, calls);
          applyStorageUsePlan(plan, paramOf.lookup(storage.getId()));
          if (storage->use_empty())
            storage.erase();
        }
        DenseSet<Value> copies;
        for (auto &[id, parameter] : paramOf)
          copies.insert(parameter);
        makeElementsInCopies(copy, copies);
        redirectCalls(callsToRewrite, virtualCallsToRewrite, paramOf);
      }

      // Allocate one private copy per privatized descriptor for each evaluation
      // of `root`, initialized from the design's current values, and pass those
      // copies to every direct/virtual callee (and read-only use in `root`).
      Block *evalBlock = getEvaluationBlock(root);
      DominanceInfo dominance(root);
      SmallVector<Operation *> rootCalls;
      SmallVector<Operation *> rootVirtualCalls;
      SmallVector<sim::SimContextStorageOp> rootStorages;
      const FunctionSummary &rootSummary = summaries[root];
      bool evalDominatesAll = true;
      root.walk([&](Operation *op) {
        if (sim::SimFuncOp callee = calls.getDirectCallee(op)) {
          if (neededSorted.contains(callee)) {
            rootCalls.push_back(op);
            if (!dominance.dominates(evalBlock, op->getBlock()))
              evalDominatesAll = false;
          }
        } else if (virtualCallNeedsRewrite(op)) {
          rootVirtualCalls.push_back(op);
          if (!dominance.dominates(evalBlock, op->getBlock()))
            evalDominatesAll = false;
        } else if (auto storage = dyn_cast<sim::SimContextStorageOp>(op)) {
          uint64_t id = storage.getId();
          if (privTypes.contains(id) &&
              (!rootSummary.nonOwnMutated.contains(id) ||
               rootSummary.nonOwnReadable.contains(id))) {
            rootStorages.push_back(storage);
            if (!dominance.dominates(evalBlock, op->getBlock()))
              evalDominatesAll = false;
          }
        }
      });
      if (!evalDominatesAll)
        evalBlock = &root.getBody().front();

      // Place the snapshot after `observer.reads_begin` when present in the
      // evaluation block before all privatized uses, so managed container reads
      // recorded from the original storage belong to the upcoming wait
      // (IEEE 1800-2023 4.4.2.9, 21.2.3).
      sim::SimObserverReadsBeginOp readsBegin;
      for (Operation &op : *evalBlock) {
        if (auto begin = dyn_cast<sim::SimObserverReadsBeginOp>(&op)) {
          bool precedesAll = true;
          for (Operation *callOp : rootCalls)
            if (callOp->getBlock() == evalBlock &&
                callOp->isBeforeInBlock(begin))
              precedesAll = false;
          for (Operation *vop : rootVirtualCalls)
            if (vop->getBlock() == evalBlock && vop->isBeforeInBlock(begin))
              precedesAll = false;
          for (sim::SimContextStorageOp storage : rootStorages)
            if (storage->getBlock() == evalBlock &&
                storage->isBeforeInBlock(begin))
              precedesAll = false;
          if (precedesAll)
            readsBegin = begin;
          break;
        }
      }

      OpBuilder builder = readsBegin ? OpBuilder(readsBegin->getContext())
                                     : OpBuilder::atBlockBegin(evalBlock);
      if (readsBegin)
        builder.setInsertionPointAfter(readsBegin);
      const bool reportContainerReads =
          root.getEntryKind() == sim::EntryKind::Observer ||
          static_cast<bool>(readsBegin);
      DenseMap<uint64_t, Value> rootLocals;
      for (uint64_t id : privDescriptors) {
        sim::RefType refType = privTypes.lookup(id);
        Location loc = root.getLoc();
        Value source = sim::SimContextStorageOp::create(
            builder, loc, refType, root.getArgument(0), id);
        Value retained = sim::SimRefLoadOp::create(
            builder, loc, refType.getElementType(), source);
        if (reportContainerReads &&
            sim::containsSequentialContainer(refType.getElementType()))
          reportOriginalContainers(builder, loc, root.getArgument(0), retained);
        Value cloned = sim::cloneSequentialValue(builder, loc, retained);
        rootLocals[id] =
            sim::SimRefAllocOp::create(builder, loc, refType, cloned);
      }

      // Redirect read-only uses of privatized descriptors inside `root` itself
      // (e.g. `$strobe("%0d %0d", f(1), f.b)`) to the evaluation's private
      // copy, while leaving scheduler watch operands and explicit writes
      // pointing at design storage.
      for (sim::SimContextStorageOp storage : rootStorages) {
        uint64_t id = storage.getId();
        Value local = rootLocals.lookup(id);
        if (!rootSummary.nonOwnMutated.contains(id)) {
          storage.getResult().replaceUsesWithIf(local, [&](OpOperand &use) {
            return !isSchedulerWatchUse(use.getOwner());
          });
        } else {
          auto type = cast<sim::RefType>(storage.getResult().getType());
          StorageUsePlan plan = analyzeStorageUses(
              storage.getResult(),
              sim::containsSequentialContainer(type.getElementType()),
              refWrites, calls);
          applyStorageUsePlan(plan, local);
        }
        if (storage->use_empty())
          storage.erase();
      }
      for (unsigned index = 0; index < root.getNumArguments(); ++index) {
        auto id = sim::getCapturedDescriptor(root, index);
        if (!id || !rootLocals.contains(*id) ||
            (rootSummary.nonOwnMutated.contains(*id) &&
             !rootSummary.nonOwnReadable.contains(*id)))
          continue;
        Value local = rootLocals.lookup(*id);
        BlockArgument arg = root.getArgument(index);
        auto inEval = [&](Operation *user) {
          return dominance.dominates(evalBlock, user->getBlock());
        };
        if (!rootSummary.nonOwnMutated.contains(*id)) {
          arg.replaceUsesWithIf(local, [&](OpOperand &use) {
            Operation *user = use.getOwner();
            return !isSchedulerWatchUse(user) && inEval(user);
          });
        } else if (auto type = dyn_cast<sim::RefType>(arg.getType())) {
          StorageUsePlan plan = analyzeStorageUses(
              arg, sim::containsSequentialContainer(type.getElementType()),
              refWrites, calls, inEval);
          applyStorageUsePlan(plan, local);
        }
      }

      DenseSet<Value> copies;
      for (auto &[id, local] : rootLocals)
        copies.insert(local);
      makeElementsInCopies(root, copies);

      redirectCalls(rootCalls, rootVirtualCalls, rootLocals);
    }

    if (!boundaries.empty()) {
      auto redirect = [&](sim::SimFuncOp function) {
        function.walk([&](sim::SimCovergroupBlockEventFireOp fire) {
          if (auto id = boundaries.lookup(fire.getTargetId()))
            fire.setTargetId(id);
        });
      };
      for (auto root : roots)
        redirect(root);
      for (auto copy : created)
        redirect(copy);
    }

    if (invalid)
      return failure();

    if (failed(checkWrites()))
      return failure();

    // Clean up newly cloned private callees.
    OpPassManager cleanup(sim::SimFuncOp::getOperationName());
    cleanup.addPass(createMem2Reg());
    cleanup.addPass(createTalosCanonicalizePass());
    for (sim::SimFuncOp copy : created)
      if (failed(runPipeline(cleanup, copy)))
        return failure();
    return success();
  }

  StringRef getVariableName(uint64_t id) {
    for (auto variable : getOperation().getOps<sim::SimStorageDeclOp>())
      if (variable.getId() == id)
        if (auto name = variable.getHierarchicalName())
          return *name;
    return "";
  }
};
} // namespace
} // namespace talos
