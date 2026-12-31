//===- PrivateArgumentCopies.cpp - Calls that must not write --------------===//

#include "../SimulationVerifiers.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Transforms/Passes.h"

#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Transforms/Passes.h"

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
    Value element = sim::SimAggregateExtractOp::create(
        builder, location, elementType, value, index);
    reportOriginalContainers(builder, location, context, element);
  }
}

/// The code that a function can run before it returns.
class CallGraph {
public:
  CallGraph(sim::SimDesignOp design, SymbolTable &table,
            llvm::function_ref<analysis::ClassDispatchAnalysis &()> dispatch)
      : table(table), dispatch(dispatch) {
    for (auto function : design.getOps<sim::SimFuncOp>())
      if (dpi::has<dpi::Export>(function))
        exports.push_back(function);
  }

  sim::SimFuncOp getDirectCallee(Operation *op) {
    if (!isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimClassDirectCallOp>(op))
      return {};
    auto callee = op->getAttrOfType<FlatSymbolRefAttr>("callee");
    return callee ? table.lookup<sim::SimFuncOp>(callee.getAttr())
                  : sim::SimFuncOp{};
  }

  analysis::ClassDispatchAnalysis &getDispatch() { return dispatch(); }

  template <typename VirtualCallOp>
  SmallVector<sim::SimFuncOp> getTargets(VirtualCallOp call,
                                         bool *incomplete = nullptr) {
    analysis::ClassDispatchAnalysis &classes = dispatch();
    auto type = cast<sim::ClassHandleType>(call.getReceiver().getType());
    constexpr bool isTask =
        std::is_same_v<VirtualCallOp, sim::SimClassVirtualTaskCallOp>;
    SmallVector<sim::SimFuncOp> targets;
    for (auto method : classes.compatibleImplementations(
             classes.lookup(type), call.getSlot(), call.getSignatureId(),
             isTask, incomplete))
      if (auto target =
              table.lookup<sim::SimFuncOp>(*method.getImplementation()))
        targets.push_back(target);
      else if (incomplete)
        *incomplete = true;
    return targets;
  }

  /// Calls `visit` for each function or task that `op` can run.
  void forEachCallee(Operation *op,
                     llvm::function_ref<void(sim::SimFuncOp)> visit) {
    if (sim::SimFuncOp callee = getDirectCallee(op))
      return visit(callee);
    if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
      for (sim::SimFuncOp target : getTargets(call))
        visit(target);
    } else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
      for (sim::SimFuncOp target : getTargets(call))
        visit(target);
    } else if (auto call = dyn_cast<sim::SimDPICallOp>(op)) {
      // Foreign code can call each exported function (35.5.3).
      if (!call.getIsPure())
        for (sim::SimFuncOp function : exports)
          visit(function);
    } else if (auto binding = dyn_cast<sim::SimObserverBindOp>(op)) {
      // The event of a covergroup runs its evaluators later.
      if (!llvm::all_of(binding->getUsers(), [](Operation *user) {
            return isa<sim::SimCovergroupBlockEventRegisterOp,
                       sim::SimCovergroupClockEventRegisterOp,
                       sim::SimProceduralPathRegisterOp>(user);
          }))
        if (auto evaluator =
                table.lookup<sim::SimFuncOp>(binding.getEvaluator()))
          visit(evaluator);
    }
  }

  /// Calls `visit` for each indirect target of `op` (virtual or impure DPI).
  void forEachIndirectTarget(Operation *op,
                             llvm::function_ref<void(sim::SimFuncOp)> visit) {
    if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
      for (sim::SimFuncOp target : getTargets(call))
        visit(target);
    } else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
      for (sim::SimFuncOp target : getTargets(call))
        visit(target);
    } else if (auto call = dyn_cast<sim::SimDPICallOp>(op)) {
      if (!call.getIsPure())
        for (sim::SimFuncOp function : exports)
          visit(function);
    }
  }

private:
  SymbolTable &table;
  llvm::function_ref<analysis::ClassDispatchAnalysis &()> dispatch;
  SmallVector<sim::SimFuncOp> exports;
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

/// Whether a monitor waits at `suspend` for $monitoron (21.2.3).
bool waitsForMonitorFlag(Operation *suspend) {
  Block *before = suspend->getBlock()->getSinglePredecessor();
  auto branch =
      before ? dyn_cast<cf::CondBranchOp>(before->getTerminator()) : nullptr;
  return branch &&
         branch.getCondition().getDefiningOp<sim::SimMonitorEnabledOp>();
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
  if (!sim::has<sim::metadata::MakesReferencedElement>(op))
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

/// Whether `storage` may be written through directly, via a `ref` callee, or
/// (for sequential containers) by in-place mutation of a loaded container
/// handle (IEEE 1800-2023 4.4.2.9, 13.5.2).
bool mutatesOrEscapesStorage(Value storage, bool checkContainerMutation,
                             analysis::ReferenceWriteAnalysis &refWrites,
                             CallGraph &calls) {
  SmallVector<Value> refs{storage};
  SmallPtrSet<Value, 8> seenRefs{storage};
  SmallVector<Value> loadedValues;
  SmallPtrSet<Value, 8> seenValues;
  auto pushRef = [&](Value next) {
    if (seenRefs.insert(next).second)
      refs.push_back(next);
  };
  while (!refs.empty() || !loadedValues.empty()) {
    while (!refs.empty()) {
      Value ref = refs.pop_back_val();
      for (OpOperand &use : ref.getUses()) {
        Operation *user = use.getOwner();
        // Making the element that a reference needs (7.8.7) is no write of the
        // source. A write through that reference is.
        if (sim::has<sim::metadata::MakesReferencedElement>(user))
          continue;
        if (auto load = dyn_cast<sim::SimRefLoadOp>(user)) {
          if (checkContainerMutation &&
              sim::containsSequentialContainer(load.getResult().getType()))
            loadedValues.push_back(load.getResult());
          continue;
        }
        if (auto load = dyn_cast<sim::SimArgumentRefLoadOp>(user)) {
          if (checkContainerMutation &&
              sim::containsSequentialContainer(load.getResult().getType()))
            loadedValues.push_back(load.getResult());
          continue;
        }
        if (isa<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp,
                sim::SimReferencePathStringCharacterOp,
                sim::SimReferencePathAggregateElementOp,
                sim::SimReferencePathAggregateSliceOp>(user)) {
          pushRef(user->getResult(0));
          continue;
        }
        if (auto call = dyn_cast<sim::SimClassDirectCallOp>(user)) {
          sim::SimFuncOp callee = calls.getDirectCallee(call);
          unsigned formal = use.getOperandNumber() + 1;
          if (!callee || callee.isExternal() || callee.getBody().empty() ||
              formal >= callee.getNumArguments())
            return true;
          pushRef(callee.getArgument(formal));
          continue;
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
          continue;
        }
        if (refWrites.visitUse(use, [&](Value next) {
              if (!analysis::ReferenceWriteAnalysis::isBoundFormal(next))
                pushRef(next);
            }))
          return true;
      }
    }
    while (!loadedValues.empty()) {
      Value value = loadedValues.pop_back_val();
      // A number holds no container.
      if (sim::getPackedWidth(value.getType()) ||
          !seenValues.insert(value).second)
        continue;
      for (OpOperand &use : value.getUses()) {
        Operation *user = use.getOwner();
        if (isa<sim::SimContainerCloneOp, sim::SimManagedIsNullOp,
                sim::SimManagedWatchOp, sim::SimReturnOp, sim::SimDisplayOp>(
                user) ||
            sim::has<sim::metadata::MakesReferencedElement>(user))
          continue;
        if (isa<sim::SimReferencePathIndexOp, sim::SimReferencePathAssocOp>(
                user)) {
          pushRef(user->getResult(0));
          continue;
        }
        if (auto branch = dyn_cast<BranchOpInterface>(user)) {
          for (unsigned successor = 0, end = branch->getNumSuccessors();
               successor != end; ++successor) {
            SuccessorOperands operands = branch.getSuccessorOperands(successor);
            for (unsigned index = 0, count = operands.size(); index != count;
                 ++index)
              if (operands[index] == value)
                loadedValues.push_back(
                    branch->getSuccessor(successor)->getArgument(index));
          }
          continue;
        }
        if (isPure(user)) {
          for (Value result : user->getResults())
            loadedValues.push_back(result);
          continue;
        }
        if (auto effects = dyn_cast<MemoryEffectOpInterface>(user);
            effects && !effects.hasEffect<MemoryEffects::Write>()) {
          for (Value result : user->getResults())
            loadedValues.push_back(result);
          continue;
        }
        return true;
      }
    }
  }
  return false;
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
void rewriteVirtualCall(
    sim::SimClassVirtualCallOp call, ArrayRef<VirtualDispatchEntry> entries,
    const DenseMap<Operation *, SmallVector<uint64_t>> &neededSorted,
    const std::map<std::pair<Operation *, SmallVector<uint64_t>>,
                   sim::SimFuncOp> &clones,
    llvm::function_ref<Value(uint64_t)> lookupPrivateRef) {
  IRRewriter rewriter(call.getContext());
  Location loc = call.getLoc();
  Value receiver = call.getReceiver();
  SmallVector<Value> baseArgs(call.getArguments());
  SmallVector<Type> resultTypes(call.getResultTypes());
  Block *head = call->getBlock();
  Region *region = head->getParent();

  rewriter.setInsertionPoint(call);
  Value isNull = sim::SimManagedIsNullOp::create(
      rewriter, loc, rewriter.getI1Type(), receiver);
  Block *continuation = rewriter.splitBlock(head, call->getIterator());
  SmallVector<BlockArgument> mergedResults;
  for (Type type : resultTypes)
    mergedResults.push_back(continuation->addArgument(type, loc));

  Block *nullBlock = rewriter.createBlock(region, continuation->getIterator());
  rewriter.setInsertionPointToEnd(nullBlock);
  Value nullReceiver =
      sim::SimClassNullOp::create(rewriter, loc, receiver.getType());
  auto fallback = sim::SimClassVirtualCallOp::create(
      rewriter, loc, resultTypes, nullReceiver, call.getMethodAttr(),
      call.getSlotAttr(), call.getSignatureIdAttr(), baseArgs);
  cf::BranchOp::create(rewriter, loc, continuation, fallback.getResults());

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
    sim::SimFuncOp callee =
        targetNeeded.empty() ? entry.target
                             : clones.at({targetOp, targetNeeded});
    Type expectedReceiver = callee.getFunctionType().getInput(1);
    Value adjustedReceiver = receiver;
    if (adjustedReceiver.getType() != expectedReceiver)
      adjustedReceiver = sim::SimClassCastOp::create(
          rewriter, loc, expectedReceiver, adjustedReceiver);
    SmallVector<Value> callArgs(baseArgs);
    for (uint64_t id : targetNeeded)
      callArgs.push_back(lookupPrivateRef(id));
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

  auto tailTarget = [&](size_t start) -> Block * {
    Operation *first = entries[start].target;
    for (size_t i = start + 1; i != entries.size(); ++i)
      if (Operation *other = entries[i].target; other != first)
        return nullptr;
    return targetBlocks.lookup(first);
  };

  Block *dispatchEntry = tailTarget(0);
  if (!dispatchEntry) {
    dispatchEntry = rewriter.createBlock(region, continuation->getIterator());
    Block *curCheck = dispatchEntry;
    for (size_t i = 0; i != entries.size(); ++i) {
      rewriter.setInsertionPointToEnd(curCheck);
      Block *matchBlock = targetBlocks.lookup(entries[i].target);
      Block *nextBlock =
          i + 1 < entries.size() ? tailTarget(i + 1) : nullptr;
      if (!nextBlock)
        nextBlock = rewriter.createBlock(region, continuation->getIterator());
      Value isInst = sim::SimClassIsInstanceOp::create(
          rewriter, loc, rewriter.getI1Type(), receiver,
          FlatSymbolRefAttr::get(entries[i].concreteClass));
      cf::CondBranchOp::create(rewriter, loc, isInst, matchBlock, ValueRange{},
                               nextBlock, ValueRange{});
      if (i + 1 < entries.size() && tailTarget(i + 1))
        break;
      curCheck = nextBlock;
    }
  }

  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, loc, isNull, nullBlock, ValueRange{},
                           dispatchEntry, ValueRange{});

  for (auto [result, merged] :
       llvm::zip_equal(call.getResults(), mergedResults))
    result.replaceAllUsesWith(merged);
  rewriter.eraseOp(call);
}

void rewriteVirtualTaskCall(
    sim::SimClassVirtualTaskCallOp call, ArrayRef<VirtualDispatchEntry> entries,
    const DenseMap<Operation *, SmallVector<uint64_t>> &neededSorted,
    const std::map<std::pair<Operation *, SmallVector<uint64_t>>,
                   sim::SimFuncOp> &clones,
    llvm::function_ref<Value(uint64_t)> lookupPrivateRef) {
  IRRewriter rewriter(call.getContext());
  Location loc = call.getLoc();
  auto caller = call->getParentOfType<sim::SimFuncOp>();
  Value callerContext = caller.getBody().front().getArgument(0);
  Value receiver = call.getReceiver();
  SmallVector<Value> baseArgs(call.getArguments());
  SmallVector<Value> contOperands(call.getContinuationOperands());
  Block *continuation = call.getContinuation();
  Block *head = call->getBlock();
  Region *region = head->getParent();

  rewriter.setInsertionPoint(call);
  Value isNull = sim::SimManagedIsNullOp::create(
      rewriter, loc, rewriter.getI1Type(), receiver);

  Block *nullBlock = rewriter.createBlock(region, continuation->getIterator());
  rewriter.setInsertionPointToEnd(nullBlock);
  Value nullReceiver =
      sim::SimClassNullOp::create(rewriter, loc, receiver.getType());
  SmallVector<Value> fallbackValues(baseArgs);
  llvm::append_range(fallbackValues, contOperands);
  sim::SimClassVirtualTaskCallOp::create(
      rewriter, loc, nullReceiver, call.getMethodAttr(), call.getSlotAttr(),
      call.getSignatureIdAttr(), fallbackValues, call.getArgumentCountAttr(),
      call.getSiteAttr(), continuation);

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
    sim::SimFuncOp callee =
        targetNeeded.empty() ? entry.target
                             : clones.at({targetOp, targetNeeded});
    Type expectedReceiver = callee.getFunctionType().getInput(1);
    Value adjustedReceiver = receiver;
    if (adjustedReceiver.getType() != expectedReceiver)
      adjustedReceiver = sim::SimClassCastOp::create(
          rewriter, loc, expectedReceiver, adjustedReceiver);
    SmallVector<Value> operands{callerContext, adjustedReceiver};
    llvm::append_range(operands, baseArgs);
    for (uint64_t id : targetNeeded)
      operands.push_back(lookupPrivateRef(id));
    uint64_t argCount = operands.size();
    llvm::append_range(operands, contOperands);
    sim::SimTaskCallOp::create(rewriter, loc, FlatSymbolRefAttr::get(callee),
                               operands, rewriter.getI64IntegerAttr(argCount),
                               call.getSiteAttr(), continuation);
  }

  auto tailTarget = [&](size_t start) -> Block * {
    Operation *first = entries[start].target;
    for (size_t i = start + 1; i != entries.size(); ++i)
      if (Operation *other = entries[i].target; other != first)
        return nullptr;
    return targetBlocks.lookup(first);
  };

  Block *dispatchEntry = tailTarget(0);
  if (!dispatchEntry) {
    dispatchEntry = rewriter.createBlock(region, continuation->getIterator());
    Block *curCheck = dispatchEntry;
    for (size_t i = 0; i != entries.size(); ++i) {
      rewriter.setInsertionPointToEnd(curCheck);
      Block *matchBlock = targetBlocks.lookup(entries[i].target);
      Block *nextBlock =
          i + 1 < entries.size() ? tailTarget(i + 1) : nullptr;
      if (!nextBlock)
        nextBlock = rewriter.createBlock(region, continuation->getIterator());
      Value isInst = sim::SimClassIsInstanceOp::create(
          rewriter, loc, rewriter.getI1Type(), receiver,
          FlatSymbolRefAttr::get(entries[i].concreteClass));
      cf::CondBranchOp::create(rewriter, loc, isInst, matchBlock, ValueRange{},
                               nextBlock, ValueRange{});
      if (i + 1 < entries.size() && tailTarget(i + 1))
        break;
      curCheck = nextBlock;
    }
  }

  rewriter.setInsertionPoint(call);
  cf::CondBranchOp::create(rewriter, loc, isNull, nullBlock, ValueRange{},
                           dispatchEntry, ValueRange{});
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
  DenseSet<uint64_t> ownStaticArgs;
  DenseSet<uint64_t> writtenStaticArgs;
  DenseSet<uint64_t> nonOwnMutated;
  // Variables with containers in which the function makes elements for
  // references to them.
  DenseSet<uint64_t> madeElements;
  DenseMap<uint64_t, sim::RefType> storageTypes;
  DenseSet<uint64_t> capturedDescriptors;
  DenseSet<uint64_t> mismatchedDescriptors;
};

struct PrivatizedRootInfo {
  SmallVector<uint64_t> descriptors;
  DenseMap<uint64_t, sim::RefType> types;
};

class TalosSimPrivateArgumentCopiesPass final
    : public impl::TalosSimPrivateArgumentCopiesPassBase<
          TalosSimPrivateArgumentCopiesPass> {
  void runOnOperation() override {
    auto functions = getOperation().getOps<sim::SimFuncOp>();
    // Check final assertion tasks before inlining or dead store elimination
    // can hide a write in a task body (IEEE 1800-2023 16.4, 4.4.2.9).
    SymbolTableCollection symbols;
    for (sim::SimFuncOp function : functions)
      if (function.getHomeRegion() == sim::EventRegion::Postponed &&
          function
              .walk([](Operation *op) {
                return isa<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(
                           op)
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted() &&
          failed(function.verifySymbolUses(symbols)))
        return signalPassFailure();
    bool makesElements = llvm::any_of(functions, [](sim::SimFuncOp function) {
      return function
          .walk([](Operation *op) {
            return sim::has<sim::metadata::MakesReferencedElement>(op)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted();
    });
    if (!makesElements && llvm::none_of(functions, [](sim::SimFuncOp function) {
          return sim::has<sim::metadata::StaticArguments>(function);
        }))
      return;
    // Only analyze designs that actually have a read-only postponed, monitor,
    // or net-delay evaluation root.
    bool hasReadOnlyRoot = false;
    for (sim::SimFuncOp function : functions) {
      sim::EntryKind kind = function.getEntryKind();
      bool subroutine =
          kind == sim::EntryKind::Function || kind == sim::EntryKind::Task;
      if ((!subroutine &&
           function.getHomeRegion() == sim::EventRegion::Postponed) ||
          sim::has<sim::metadata::CovergroupStrobeSampleEvaluator>(function)) {
        hasReadOnlyRoot = true;
        break;
      }
      if (!subroutine &&
          function
              .walk([](Operation *op) {
                return isa<sim::SimMonitorCurrentOp,
                           sim::SimNetAttachDelayEvaluatorOp>(op)
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted()) {
        hasReadOnlyRoot = true;
        break;
      }
    }
    if (hasReadOnlyRoot) {
      SymbolTable table(getOperation());
      auto dispatch = [&]() -> analysis::ClassDispatchAnalysis & {
        return getAnalysis<analysis::ClassDispatchAnalysis>();
      };
      CallGraph calls(getOperation(), table, dispatch);
      DenseSet<Operation *> readOnlyRoots = getReadOnlyRoots(table);
      if (!readOnlyRoots.empty() &&
          failed(createCopies(calls, table, readOnlyRoots, makesElements)))
        return signalPassFailure();
    }
    // From here on each store is one like any other, which the verifier refuses
    // where nothing may be written.
    for (sim::SimFuncOp function : functions)
      sim::remove<sim::metadata::StaticArguments>(function);
    if (!makesElements)
      return;
    for (sim::SimFuncOp function : functions)
      if (hasReadOnlyRoot &&
          function.getHomeRegion() == sim::EventRegion::Postponed &&
          failed(sim::verifyPostponedReadOnly(function,
                                              /*makesElements=*/false)))
        return signalPassFailure();
    for (sim::SimFuncOp function : functions)
      function.walk([](Operation *op) {
        sim::remove<sim::metadata::MakesReferencedElement>(op);
      });
  }

  /// The functions that must not write: what runs in the Postponed region,
  /// strobe covergroup samplers, and the delay evaluators of nets.
  DenseSet<Operation *> getReadOnlyRoots(SymbolTable &table) {
    DenseSet<Operation *> roots;
    for (auto function : getOperation().getOps<sim::SimFuncOp>()) {
      sim::EntryKind kind = function.getEntryKind();
      bool subroutine =
          kind == sim::EntryKind::Function || kind == sim::EntryKind::Task;
      if (!subroutine &&
          function.getHomeRegion() == sim::EventRegion::Postponed)
        roots.insert(function);
      if (sim::has<sim::metadata::CovergroupStrobeSampleEvaluator>(function))
        roots.insert(function);
      // A $monitor displays at the end of a time slot, whenever it computes
      // what it displays (IEEE 1800-2023 21.2.3).
      bool monitor = false;
      function.walk([&](Operation *op) {
        monitor |= isa<sim::SimMonitorCurrentOp>(op);
        if (auto attach = dyn_cast<sim::SimNetAttachDelayEvaluatorOp>(op))
          roots.insert(table.lookup(attach.getEvaluator()));
      });
      if (monitor) {
        roots.insert(function);
        function.walk([&](sim::SimObserverBindOp binding) {
          roots.insert(table.lookup(binding.getEvaluator()));
        });
      }
    }
    return roots;
  }

  LogicalResult createCopies(CallGraph &calls, SymbolTable &table,
                             const DenseSet<Operation *> &readOnlyRoots,
                             bool makesElements) {
    // Collect roots in deterministic design order.
    SmallVector<sim::SimFuncOp> roots;
    for (auto function : getOperation().getOps<sim::SimFuncOp>())
      if (readOnlyRoots.contains(function))
        roots.push_back(function);
    if (roots.empty())
      return success();

    // Summarize only functions reached from a read-only root.
    analysis::ReferenceWriteAnalysis refWrites(table);
    DenseMap<Operation *, FunctionSummary> summaries;
    auto getSummary = [&](sim::SimFuncOp function) -> const FunctionSummary & {
      auto [it, inserted] = summaries.try_emplace(function.getOperation());
      if (!inserted)
        return it->second;
      FunctionSummary &summary = it->second;
      if (auto args = sim::get<sim::metadata::StaticArguments>(function))
        for (int64_t id : args.asArrayRef())
          summary.ownStaticArgs.insert(static_cast<uint64_t>(id));
      for (unsigned index = 0; index < function.getNumArguments(); ++index) {
        if (auto id = sim::getCapturedDescriptor(function, index)) {
          if (!function.isExternal() && function.getArgument(index).use_empty())
            continue;
          summary.capturedDescriptors.insert(*id);
          if (!function.isExternal()) {
            Value arg = function.getArgument(index);
            if (auto refType = dyn_cast<sim::RefType>(arg.getType())) {
              auto [typeIt, typeInserted] =
                  summary.storageTypes.try_emplace(*id, refType);
              if (!typeInserted && typeIt->second != refType)
                summary.mismatchedDescriptors.insert(*id);
              bool container =
                  sim::containsSequentialContainer(refType.getElementType());
              if (summary.ownStaticArgs.contains(*id)) {
                if (mutatesOrEscapesStorage(arg, container, refWrites, calls))
                  summary.writtenStaticArgs.insert(*id);
              } else if (mutatesOrEscapesStorage(arg, container, refWrites,
                                                 calls)) {
                summary.nonOwnMutated.insert(*id);
              }
            }
          }
        }
      }
      function.walk([&](Operation *op) {
        if (Value element = getMadeElement(op)) {
          Value storage = getReferencedStorage(element);
          if (isa<sim::RefType>(storage.getType()))
            if (auto id = sim::getNamedDescriptor(storage))
              summary.madeElements.insert(*id);
        }
      });
      function.walk([&](sim::SimContextStorageOp storage) {
        uint64_t id = storage.getId();
        if (auto refType = dyn_cast<sim::RefType>(storage.getType())) {
          auto [typeIt, typeInserted] =
              summary.storageTypes.try_emplace(id, refType);
          if (!typeInserted && typeIt->second != refType)
            summary.mismatchedDescriptors.insert(id);
          bool container =
              sim::containsSequentialContainer(refType.getElementType());
          if (summary.ownStaticArgs.contains(id)) {
            if (mutatesOrEscapesStorage(storage.getResult(), container,
                                        refWrites, calls))
              summary.writtenStaticArgs.insert(id);
          } else if (mutatesOrEscapesStorage(storage.getResult(), container,
                                             refWrites, calls)) {
            summary.nonOwnMutated.insert(id);
          }
        }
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
    DenseMap<Operation *, PrivatizedRootInfo> rootPrivatized;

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

    bool invalid = false;
    for (sim::SimFuncOp root : roots) {
      // Discover all direct and virtual-method callees reachable from `root`,
      // plus impure DPI calls that cannot cross private-copy parameters.
      SmallVector<sim::SimFuncOp> directList;
      DenseSet<Operation *> directVisited;
      DenseMap<Operation *, SmallVector<sim::SimFuncOp>> directEdges;
      DenseMap<Operation *, Operation *> callSiteFor;
      SmallVector<Operation *> impureDPICalls;
      SmallVector<Operation *> incompleteVirtualCalls;
      SmallVector<sim::SimFuncOp> bfs{root};
      directVisited.insert(root);
      auto recordEdge = [&](sim::SimFuncOp caller, sim::SimFuncOp callee,
                            Operation *site) {
        directEdges[caller].push_back(callee);
        callSiteFor.try_emplace(callee, site);
        if (directVisited.insert(callee).second) {
          directList.push_back(callee);
          bfs.push_back(callee);
        }
      };
      while (!bfs.empty()) {
        sim::SimFuncOp current = bfs.pop_back_val();
        current.walk([&](Operation *op) {
          if (sim::SimFuncOp callee = calls.getDirectCallee(op)) {
            recordEdge(current, callee, op);
            return;
          }
          if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
            if (call.getReceiver().getDefiningOp<sim::SimClassNullOp>())
              return;
            bool incomplete = false;
            for (sim::SimFuncOp target : calls.getTargets(call, &incomplete))
              recordEdge(current, target, op);
            if (incomplete)
              incompleteVirtualCalls.push_back(op);
            return;
          }
          if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
            if (call.getReceiver().getDefiningOp<sim::SimClassNullOp>())
              return;
            bool incomplete = false;
            for (sim::SimFuncOp target : calls.getTargets(call, &incomplete))
              recordEdge(current, target, op);
            if (incomplete)
              incompleteVirtualCalls.push_back(op);
            return;
          }
          if (auto dpi = dyn_cast<sim::SimDPICallOp>(op);
              dpi && !dpi.getIsPure())
            impureDPICalls.push_back(op);
        });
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
              summary.nonOwnMutated.contains(id) ||
              summary.mismatchedDescriptors.contains(id) ||
              (function != root && summary.capturedDescriptors.contains(id));
          if (auto type = summary.storageTypes.find(id);
              type != summary.storageTypes.end())
            types.insert(type->second);
        }
        if (!blocked && types.size() == 1)
          privSet.insert(id);
      }

      // Impure DPI calls cannot receive private copy parameters across the
      // foreign C ABI, so refuse if they reach static writes or privatized
      // variables of this evaluation.
      for (Operation *dpiOp : impureDPICalls) {
        SmallVector<sim::SimFuncOp> work;
        DenseSet<Operation *> seen;
        calls.forEachIndirectTarget(dpiOp, [&](sim::SimFuncOp target) {
          if (seen.insert(target).second)
            work.push_back(target);
        });
        bool reported = false;
        while (!work.empty() && !reported) {
          sim::SimFuncOp target = work.pop_back_val();
          const FunctionSummary &summary = getSummary(target);
          if (!summary.writtenStaticArgs.empty()) {
            dpiOp->emitError(
                "a DPI import called where nothing may be written can't call the static subroutine '")
                << getFunctionName(target) << "'";
            invalid = true;
            reported = true;
            break;
          }
          for (uint64_t id : privSet) {
            if (summary.storageTypes.contains(id) ||
                summary.capturedDescriptors.contains(id)) {
              dpiOp->emitError(
                  "a DPI import called where nothing may be written can't use the static variable '")
                  << getVariableName(id) << "'";
              invalid = true;
              reported = true;
              break;
            }
          }
          if (reported)
            break;
          target.walk([&](Operation *nested) {
            calls.forEachCallee(nested, [&](sim::SimFuncOp next) {
              if (seen.insert(next).second)
                work.push_back(next);
            });
          });
        }
      }

      if (privSet.empty())
        continue;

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
            << "' can't be called where nothing may be written, because ";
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
               !summary.nonOwnMutated.contains(id)))
            needed.insert(id);
      }
      bool changed = true;
      while (changed) {
        changed = false;
        for (sim::SimFuncOp callee : directList) {
          auto &callerNeeded = neededSets[callee];
          for (sim::SimFuncOp target : directEdges.lookup(callee))
            for (uint64_t id : neededSets[target])
              if (callerNeeded.insert(id).second)
                changed = true;
        }
      }
      DenseMap<Operation *, SmallVector<uint64_t>> neededSorted;
      for (sim::SimFuncOp callee : directList) {
        auto &vec = neededSorted[callee];
        vec.assign(neededSets[callee].begin(), neededSets[callee].end());
        llvm::sort(vec);
      }

      auto virtualCallNeedsRewrite = [&](Operation *op) -> bool {
        if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(op)) {
          if (call.getReceiver().getDefiningOp<sim::SimClassNullOp>())
            return false;
          for (sim::SimFuncOp target : calls.getTargets(call))
            if (!neededSorted.lookup(target).empty())
              return true;
          return false;
        }
        if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(op)) {
          if (call.getReceiver().getDefiningOp<sim::SimClassNullOp>())
            return false;
          for (sim::SimFuncOp target : calls.getTargets(call))
            if (!neededSorted.lookup(target).empty())
              return true;
          return false;
        }
        return false;
      };

      for (Operation *vop : incompleteVirtualCalls) {
        if (virtualCallNeedsRewrite(vop)) {
          vop->emitError("can't tell which method this virtual call runs");
          invalid = true;
          rootInvalid = true;
        }
      }
      if (rootInvalid)
        continue;

      // Create any clones not already cached for `(callee, needed)`.
      SmallVector<std::pair<sim::SimFuncOp, sim::SimFuncOp>> newlyCreated;
      for (sim::SimFuncOp callee : directList) {
        const SmallVector<uint64_t> &needed = neededSorted[callee];
        if (needed.empty())
          continue;
        CloneKey key{callee.getOperation(), needed};
        auto [it, inserted] = clones.try_emplace(key);
        if (inserted) {
          sim::SimFuncOp copy = allocateCopy(callee, needed, privTypes);
          it->second = copy;
          newlyCreated.emplace_back(callee, copy);
        }
      }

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
        SmallVector<Operation *> callsToRewrite;
        SmallVector<Operation *> virtualCallsToRewrite;
        copy.walk([&](Operation *op) {
          if (auto storage = dyn_cast<sim::SimContextStorageOp>(op)) {
            uint64_t id = storage.getId();
            if (paramOf.contains(id) &&
                (summary.ownStaticArgs.contains(id) ||
                 !summary.nonOwnMutated.contains(id)))
              storagesToReplace.push_back(storage);
          } else if (sim::SimFuncOp callee = calls.getDirectCallee(op)) {
            if (!neededSorted[callee].empty())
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
        DenseSet<Value> copies;
        for (auto &[id, parameter] : paramOf)
          copies.insert(parameter);
        makeElementsInCopies(copy, copies);
        for (Operation *callOp : callsToRewrite) {
          sim::SimFuncOp callee = calls.getDirectCallee(callOp);
          const SmallVector<uint64_t> &calleeNeeded = neededSorted[callee];
          SmallVector<Value> extraArgs;
          extraArgs.reserve(calleeNeeded.size());
          for (uint64_t id : calleeNeeded)
            extraArgs.push_back(paramOf.lookup(id));
          sim::SimFuncOp targetCopy =
              clones.at(CloneKey{callee.getOperation(), calleeNeeded});
          rewriteDirectCall(callOp, targetCopy, extraArgs);
        }
        for (Operation *vop : virtualCallsToRewrite) {
          bool incomplete = false;
          if (auto vcall = dyn_cast<sim::SimClassVirtualCallOp>(vop)) {
            auto entries = collectVirtualDispatchEntries(
                vcall, calls.getDispatch(), table, incomplete);
            if (!incomplete && !entries.empty())
              rewriteVirtualCall(vcall, entries, neededSorted, clones,
                                 [&](uint64_t id) { return paramOf.lookup(id); });
          } else if (auto vtask =
                         dyn_cast<sim::SimClassVirtualTaskCallOp>(vop)) {
            auto entries = collectVirtualDispatchEntries(
                vtask, calls.getDispatch(), table, incomplete);
            if (!incomplete && !entries.empty())
              rewriteVirtualTaskCall(
                  vtask, entries, neededSorted, clones,
                  [&](uint64_t id) { return paramOf.lookup(id); });
          }
        }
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
          if (!neededSorted[callee].empty()) {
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
              !rootSummary.nonOwnMutated.contains(id)) {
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
      // copy, while leaving scheduler watch operands pointing at design
      // storage.
      for (sim::SimContextStorageOp storage : rootStorages) {
        Value local = rootLocals.lookup(storage.getId());
        storage.getResult().replaceUsesWithIf(local, [&](OpOperand &use) {
          return !isSchedulerWatchUse(use.getOwner());
        });
        if (storage->use_empty())
          storage.erase();
      }
      for (unsigned index = 0; index < root.getNumArguments(); ++index) {
        auto id = sim::getCapturedDescriptor(root, index);
        if (!id || !rootLocals.contains(*id) ||
            rootSummary.nonOwnMutated.contains(*id))
          continue;
        Value local = rootLocals.lookup(*id);
        BlockArgument arg = root.getArgument(index);
        arg.replaceUsesWithIf(local, [&](OpOperand &use) {
          Operation *user = use.getOwner();
          return !isSchedulerWatchUse(user) &&
                 dominance.dominates(evalBlock, user->getBlock());
        });
      }

      DenseSet<Value> copies;
      for (auto &[id, local] : rootLocals)
        copies.insert(local);
      makeElementsInCopies(root, copies);

      for (Operation *callOp : rootCalls) {
        sim::SimFuncOp callee = calls.getDirectCallee(callOp);
        const SmallVector<uint64_t> &calleeNeeded = neededSorted[callee];
        SmallVector<Value> extraArgs;
        extraArgs.reserve(calleeNeeded.size());
        for (uint64_t id : calleeNeeded)
          extraArgs.push_back(rootLocals.lookup(id));
        sim::SimFuncOp targetCopy =
            clones.at(CloneKey{callee.getOperation(), calleeNeeded});
        rewriteDirectCall(callOp, targetCopy, extraArgs);
      }

      for (Operation *vop : rootVirtualCalls) {
        bool incomplete = false;
        if (auto vcall = dyn_cast<sim::SimClassVirtualCallOp>(vop)) {
          auto entries = collectVirtualDispatchEntries(
              vcall, calls.getDispatch(), table, incomplete);
          if (!incomplete && !entries.empty())
            rewriteVirtualCall(
                vcall, entries, neededSorted, clones,
                [&](uint64_t id) { return rootLocals.lookup(id); });
        } else if (auto vtask = dyn_cast<sim::SimClassVirtualTaskCallOp>(vop)) {
          auto entries = collectVirtualDispatchEntries(
              vtask, calls.getDispatch(), table, incomplete);
          if (!incomplete && !entries.empty())
            rewriteVirtualTaskCall(
                vtask, entries, neededSorted, clones,
                [&](uint64_t id) { return rootLocals.lookup(id); });
        }
      }

      rootPrivatized[root.getOperation()] = {std::move(privDescriptors),
                                             std::move(privTypes)};
    }

    if (invalid)
      return failure();

    // IEEE 1800-2023 21.2.3: an observer that reads a static subroutine
    // variable through a private copy still depends on the original storage,
    // so external updates to the real variable wake the monitor.
    for (sim::SimFuncOp root : roots) {
      root.walk([&](sim::SimObserverBindOp binding) {
        sim::SimFuncOp evaluator =
            table.lookup<sim::SimFuncOp>(binding.getEvaluator());
        auto found = rootPrivatized.find(evaluator.getOperation());
        if (found == rootPrivatized.end())
          return;
        DenseSet<uint64_t> existingDeps;
        bool hasManagedDep = false;
        for (Value dependency : binding.getDependencies()) {
          if (isa<sim::ManagedWatchType>(dependency.getType())) {
            hasManagedDep = true;
            continue;
          }
          if (isa<sim::RefType>(dependency.getType()))
            if (auto id = sim::getNamedDescriptor(dependency))
              existingDeps.insert(*id);
        }
        OpBuilder bindBuilder(binding);
        SmallVector<Value> extraDeps;
        bool needsManagedSlot = false;
        for (uint64_t id : found->second.descriptors) {
          sim::RefType refType = found->second.types.lookup(id);
          if (sim::containsSequentialContainer(refType.getElementType()))
            needsManagedSlot = true;
          if (!existingDeps.insert(id).second)
            continue;
          Value original = sim::SimContextStorageOp::create(
              bindBuilder, binding.getLoc(), refType, root.getArgument(0), id);
          extraDeps.push_back(original);
        }
        if (needsManagedSlot && !hasManagedDep)
          extraDeps.push_back(sim::SimManagedWatchNullOp::create(
              bindBuilder, binding.getLoc()));
        if (!extraDeps.empty())
          binding.getValuesMutable().append(extraDeps);
      });

      // Fallback persistent `$monitor` waits that watch storage handles
      // directly instead of an observer evaluator must also watch the original
      // storage of any privatized descriptor.
      if (!sim::has<sim::metadata::PersistentMonitor>(root))
        continue;
      auto foundRoot = rootPrivatized.find(root.getOperation());
      if (foundRoot == rootPrivatized.end())
        continue;
      SmallVector<Operation *> fallbackSuspends;
      root.walk([&](Operation *op) {
        if (isa<sim::SimSuspendForeverOp, sim::SimSuspendChangeOp,
                sim::SimSuspendAnyOp>(op) &&
            !waitsForMonitorFlag(op))
          fallbackSuspends.push_back(op);
      });
      for (Operation *suspend : fallbackSuspends) {
        DenseSet<uint64_t> watchedIds;
        SmallVector<Value> watched;
        SmallVector<int32_t> edges;
        ValueRange contOperands;
        schedule::ContinuationSiteAttr site;
        sim::EventRegionAttr resumeRegion;
        Block *dest = nullptr;
        if (auto change = dyn_cast<sim::SimSuspendChangeOp>(suspend)) {
          watched.push_back(change.getWatched());
          edges.push_back(static_cast<int32_t>(sim::EdgeKind::Change));
          if (auto id = sim::getNamedDescriptor(change.getWatched()))
            watchedIds.insert(*id);
          contOperands = change.getContinuationOperands();
          site = change.getSiteAttr();
          resumeRegion = change.getResumeRegionAttr();
          dest = change.getContinuation();
        } else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(suspend)) {
          llvm::append_range(watched, any.getWatched());
          llvm::append_range(edges, any.getEdges());
          for (Value handle : any.getWatched())
            if (auto id = sim::getNamedDescriptor(handle))
              watchedIds.insert(*id);
          contOperands = any.getContinuationOperands();
          site = any.getSiteAttr();
          resumeRegion = any.getResumeRegionAttr();
          dest = any.getContinuation();
        } else if (auto forever = dyn_cast<sim::SimSuspendForeverOp>(suspend)) {
          contOperands = forever.getContinuationOperands();
          site = forever.getSiteAttr();
          resumeRegion = forever.getResumeRegionAttr();
          dest = forever.getContinuation();
        }
        OpBuilder suspendBuilder(suspend);
        bool added = false;
        for (uint64_t id : foundRoot->second.descriptors) {
          if (!watchedIds.insert(id).second)
            continue;
          sim::RefType refType = foundRoot->second.types.lookup(id);
          Value original = sim::SimContextStorageOp::create(
              suspendBuilder, suspend->getLoc(), refType, root.getArgument(0),
              id);
          watched.push_back(original);
          edges.push_back(static_cast<int32_t>(sim::EdgeKind::Change));
          added = true;
        }
        if (!added)
          continue;
        if (watched.size() == 1) {
          sim::SimSuspendChangeOp::create(suspendBuilder, suspend->getLoc(),
                                          watched.front(), contOperands, site,
                                          resumeRegion, dest);
        } else {
          SmallVector<Value> values(watched);
          llvm::append_range(values, contOperands);
          sim::SimSuspendAnyOp::create(
              suspendBuilder, suspend->getLoc(), values,
              suspendBuilder.getDenseI32ArrayAttr(edges), site, resumeRegion,
              dest);
        }
        suspend->erase();
      }
    }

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
