//===- DevirtualizeClassCalls.cpp - Resolve exact class dispatches -------===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/SparseAnalysis.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Builders.h"
#include "mlir/Pass/PassManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMDEVIRTUALIZECLASSCALLSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

namespace sim = ::talos::sim;
namespace semantic = ::talos::ir;

/// Symbol DCE may remove every implementation of an unreachable virtual
/// family. Renumber the surviving families densely within each inheritance
/// tree before managed layout construction, and update the prepared call
/// contracts in lockstep. Interface dispatch uses its reserved ABI slot and
/// is intentionally unaffected.
void compactPreparedVirtualSlots(sim::SimDesignOp design) {
  llvm::StringMap<sim::SimClassDeclOp> classes;
  sim::forEachDesignOp(design, [&](sim::SimClassDeclOp declaration) {
    classes[declaration.getSymName()] = declaration;
  });

  llvm::StringMap<std::string> roots;
  std::function<StringRef(StringRef)> findRoot = [&](StringRef name) {
    auto cached = roots.find(name);
    if (cached != roots.end())
      return StringRef(cached->second);
    auto found = classes.find(name);
    if (found == classes.end() || !found->second.getBase()) {
      roots[name] = name.str();
      return StringRef(roots.find(name)->second);
    }
    StringRef root = findRoot(*found->second.getBase());
    roots[name] = root.str();
    return StringRef(roots.find(name)->second);
  };

  llvm::StringMap<SmallVector<uint64_t>> slotsByRoot;
  llvm::StringMap<sim::SimClassMethodDeclOp> methods;
  sim::forEachDesignOp(design, [&](sim::SimClassMethodDeclOp method) {
    methods[method.getSymName()] = method;
    if (!method.getSlot() ||
        *method.getSlot() ==
            analysis::ClassDispatchAnalysis::getInterfaceDispatchSlot())
      return;
    slotsByRoot[findRoot(method.getOwner())].push_back(*method.getSlot());
  });

  llvm::StringMap<DenseMap<uint64_t, uint64_t>> remapped;
  for (auto &entry : slotsByRoot) {
    llvm::sort(entry.second);
    entry.second.erase(std::unique(entry.second.begin(), entry.second.end()),
                       entry.second.end());
    DenseMap<uint64_t, uint64_t> &mapping = remapped[entry.first()];
    for (auto [next, old] : llvm::enumerate(entry.second))
      mapping[old] = next;
  }

  Builder builder(design.getContext());
  for (auto &entry : methods) {
    sim::SimClassMethodDeclOp method = entry.second;
    if (!method.getSlot() ||
        *method.getSlot() ==
            analysis::ClassDispatchAnalysis::getInterfaceDispatchSlot())
      continue;
    method.setSlotAttr(builder.getI64IntegerAttr(
        remapped[findRoot(method.getOwner())].lookup(*method.getSlot())));
  }

  design.walk([&](semantic::SVCallExpressionOp call) {
    auto slot = sim::get<sim::metadata::ClassSlot>(call);
    auto reference = sim::get<sim::metadata::ClassMethod>(call);
    auto found = reference ? methods.find(reference.getValue()) : methods.end();
    if (!slot || found == methods.end() ||
        slot.getValue().getZExtValue() ==
            analysis::ClassDispatchAnalysis::getInterfaceDispatchSlot())
      return;
    uint64_t old = slot.getValue().getZExtValue();
    auto root = remapped.find(findRoot(found->second.getOwner()));
    if (root != remapped.end())
      if (auto mapped = root->second.find(old); mapped != root->second.end())
        sim::set<sim::metadata::ClassSlot>(
            call, builder.getI64IntegerAttr(mapped->second));
  });
}

bool isDirectTarget(sim::SimClassMethodDeclOp method, uint64_t signatureId,
                    bool isTask) {
  return method && method.getSignatureIdAttr() &&
         method.getSignatureId() == signatureId && !method.getIsPure() &&
         method.getIsTask() == isTask && method.getImplementationAttr();
}

struct CachedMethod {
  bool computed = false;
  sim::SimClassMethodDeclOp method;
};

/// Cache immutable closed-world dispatch facts shared by thousands of UVM
/// call sites with the same receiver type and method slot.
class MonomorphicResolver {
public:
  explicit MonomorphicResolver(const analysis::ClassDispatchAnalysis &dispatch)
      : dispatch(dispatch) {}

  sim::SimClassMethodDeclOp resolveEffective(sim::SimClassDeclOp dynamicClass,
                                             uint64_t slot,
                                             uint64_t signatureId) {
    // The persistent tables already bound lookup by the 64-bit key width.
    // Retaining every candidate/slot result expands a small call inventory
    // into the Cartesian product of descendants and queried methods.
    return dispatch.resolve(dynamicClass, slot, signatureId);
  }

  sim::SimClassMethodDeclOp resolveMonomorphic(sim::SimClassDeclOp staticClass,
                                               uint64_t slot,
                                               uint64_t signatureId,
                                               bool isTask) {
    auto key = std::make_pair(slot, signatureId);
    auto &byKind = monomorphic[staticClass.getOperation()][key];
    CachedMethod &cached = isTask ? byKind.task : byKind.function;
    if (cached.computed)
      return cached.method;
    cached.computed = true;

    for (sim::SimClassDeclOp candidate :
         dispatch.compatibleConcreteClasses(staticClass)) {
      sim::SimClassMethodDeclOp method =
          resolveEffective(candidate, slot, signatureId);
      if (!isDirectTarget(method, signatureId, isTask)) {
        cached.method = {};
        return {};
      }
      if (!cached.method)
        cached.method = method;
      else if (cached.method.getImplementationAttr() !=
               method.getImplementationAttr()) {
        cached.method = {};
        return {};
      }
    }
    return cached.method;
  }

private:
  struct CachedByKind {
    CachedMethod function;
    CachedMethod task;
  };
  using Slot = std::pair<uint64_t, uint64_t>;

  const analysis::ClassDispatchAnalysis &dispatch;
  DenseMap<Operation *, DenseMap<Slot, CachedByKind>> monomorphic;
};

struct ExactClassFact {
  bool initialized = false;
  sim::SimClassDeclOp dynamicClass;
  bool operator==(const ExactClassFact &rhs) const {
    return initialized == rhs.initialized && dynamicClass == rhs.dynamicClass;
  }
  static ExactClassFact join(ExactClassFact lhs, ExactClassFact rhs) {
    if (!lhs.initialized)
      return rhs;
    if (!rhs.initialized || lhs == rhs)
      return lhs;
    return {true, {}};
  }
  void print(raw_ostream &os) const {
    os << (!initialized ? "bottom" : dynamicClass ? "exact" : "unknown");
  }
};
using ExactClassLattice = dataflow::Lattice<ExactClassFact>;

class ExactClassAnalysis
    : public dataflow::SparseForwardDataFlowAnalysis<ExactClassLattice> {
public:
  ExactClassAnalysis(DataFlowSolver &solver,
                     const analysis::ClassDispatchAnalysis &dispatch)
      : SparseForwardDataFlowAnalysis(solver), dispatch(dispatch) {}
  LogicalResult visitOperation(Operation *op,
                               ArrayRef<const ExactClassLattice *> operands,
                               ArrayRef<ExactClassLattice *> results) override {
    ExactClassFact fact{true, {}};
    if (auto allocation = dyn_cast<sim::SimClassAllocOp>(op)) {
      fact.dynamicClass = dispatch.lookup(
          cast<sim::ClassHandleType>(allocation.getResult().getType()));
    } else if (isa<sim::SimClassBuiltinUpcastOp>(op)) {
      fact = operands.front()->getValue();
    } else if (isa<sim::SimClassCopyOp>(op)) {
      // LRM 8.12: a shallow copy retains the dynamic class of its source.
      fact = operands[1]->getValue();
    } else if (auto castOp = dyn_cast<sim::SimClassCastOp>(op)) {
      fact = operands.front()->getValue();
      sim::SimClassDeclOp target = dispatch.lookup(
          cast<sim::ClassHandleType>(castOp.getResult().getType()));
      if (fact.initialized && !dispatch.isInstanceOf(fact.dynamicClass, target))
        fact.dynamicClass = {};
    }
    for (ExactClassLattice *result : results)
      propagateIfChanged(result, result->join(fact));
    return success();
  }

private:
  void setToEntryState(ExactClassLattice *state) override {
    propagateIfChanged(state, state->join({true, {}}));
  }
  const analysis::ClassDispatchAnalysis &dispatch;
};

class ExactClassResolver {
public:
  ExactClassResolver(const analysis::ClassDispatchAnalysis &dispatch,
                     ArrayRef<sim::SimFuncOp> functions) {
    // The analysis is intraprocedural. Analyze only functions with queried
    // receivers, and freeze their facts before rewriting any call or CFG.
    for (sim::SimFuncOp function : functions) {
      DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
      solver.load<dataflow::DeadCodeAnalysis>();
      solver.load<dataflow::SparseConstantPropagation>();
      solver.load<ExactClassAnalysis>(dispatch);
      if (failed(solver.initializeAndRun(function)))
        continue;
      auto record = [&](Value value) {
        if (!isa<sim::ClassHandleType>(value.getType()))
          return;
        if (const auto *state = solver.lookupState<ExactClassLattice>(value))
          if (auto dynamicClass = state->getValue().dynamicClass)
            exactClasses[value] = dynamicClass;
      };
      function.walk([&](Operation *op) {
        for (Value value : op->getResults())
          record(value);
        for (Region &region : op->getRegions())
          for (Block &block : region)
            for (Value value : block.getArguments())
              record(value);
      });
    }
  }
  sim::SimClassDeclOp resolve(Value value) const {
    return exactClasses.lookup(value);
  }

private:
  DenseMap<Value, sim::SimClassDeclOp> exactClasses;
};

// Snapshot symbol contracts before function passes run. A worker must not
// inspect a sibling function while that function's CFG is being rewritten.
struct ClassCallTarget {
  sim::EntryKind kind;
  FunctionType type;
  FlatSymbolRefAttr symbol;
};
struct ClassCallTargets {
  // The dispatch index returns typed classes and methods. Build it over a
  // private inventory so following a method to its implementation never
  // dereferences a live sibling, even on the exact-class path.
  static OwningOpRef<sim::SimDesignOp> snapshot(Operation *operation) {
    auto copy = cast<sim::SimDesignOp>(operation->cloneWithoutRegions());
    Block &body = copy.getBody().emplaceBlock();
    for (Operation &op : cast<sim::SimDesignOp>(operation).getBody().front())
      if (isa<sim::SimClassDeclOp, sim::SimClassMethodDeclOp>(op))
        body.push_back(op.clone());
    return copy;
  }

  explicit ClassCallTargets(Operation *operation)
      : declarations(snapshot(operation)), dispatch(*declarations) {
    auto design = cast<sim::SimDesignOp>(operation);
    for (sim::SimFuncOp function : design.getBody().getOps<sim::SimFuncOp>())
      functions.try_emplace(
          function.getSymName(),
          ClassCallTarget{function.getEntryKind(), function.getFunctionType(),
                          FlatSymbolRefAttr::get(operation->getContext(),
                                                 function.getSymName())});
  }
  const ClassCallTarget *lookup(StringRef name) const {
    auto found = functions.find(name);
    return found == functions.end() ? nullptr : &found->second;
  }
  OwningOpRef<sim::SimDesignOp> declarations;
  analysis::ClassDispatchAnalysis dispatch;
  llvm::StringMap<ClassCallTarget> functions;
};

FailureOr<sim::SimCallOp>
createDirectCall(IRRewriter &rewriter, Operation *operation,
                 const ClassCallTarget *implementation, Value receiver,
                 ValueRange arguments, TypeRange resultTypes) {
  sim::SimFuncOp caller = operation->getParentOfType<sim::SimFuncOp>();
  if (!caller || caller.getBody().empty() ||
      caller.getBody().front().getNumArguments() == 0 || !implementation ||
      implementation->kind != sim::EntryKind::Function ||
      implementation->type.getNumInputs() < 2)
    return failure();

  Type expectedReceiver = implementation->type.getInput(1);
  Value adjusted = receiver;
  if (adjusted.getType() != expectedReceiver)
    adjusted = sim::SimClassCastOp::create(rewriter, operation->getLoc(),
                                           expectedReceiver, adjusted);

  SmallVector<Value> operands{caller.getBody().front().getArgument(0),
                              adjusted};
  llvm::append_range(operands, arguments);
  auto callee = implementation->symbol;
  auto direct =
      sim::SimCallOp::create(rewriter, operation->getLoc(), resultTypes, callee,
                             operands, ArrayAttr{}, ArrayAttr{});
  if (auto site = sim::get<sim::metadata::VpiCallSite>(operation))
    sim::set<sim::metadata::VpiCallSite>(direct, site);
  return direct;
}

LogicalResult createGuardedDirectCall(IRRewriter &rewriter,
                                      sim::SimClassVirtualCallOp call,
                                      sim::SimClassMethodDeclOp method,
                                      const ClassCallTarget *implementation) {
  Location location = call.getLoc();
  Value receiver = call.getReceiver();
  SmallVector<Value> arguments(call.getArguments());
  SmallVector<Type> resultTypes(call.getResultTypes());
  Block *head = call->getBlock();

  rewriter.setInsertionPoint(call);
  Value isNull = sim::SimManagedIsNullOp::create(
      rewriter, location, rewriter.getI1Type(), receiver);
  Block *continuation = rewriter.splitBlock(head, call->getIterator());
  SmallVector<BlockArgument> mergedResults;
  for (Type type : resultTypes)
    mergedResults.push_back(continuation->addArgument(type, location));

  Region *region = head->getParent();
  Block *nullBlock = rewriter.createBlock(region, continuation->getIterator());
  Block *directBlock =
      rewriter.createBlock(region, continuation->getIterator());

  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, location, isNull, nullBlock, ValueRange{},
                           directBlock, ValueRange{});

  rewriter.setInsertionPointToEnd(nullBlock);
  Value nullReceiver =
      sim::SimClassNullOp::create(rewriter, location, receiver.getType());
  auto fallback = sim::SimClassVirtualCallOp::create(
      rewriter, location, resultTypes, nullReceiver, call.getMethodAttr(),
      call.getSlotAttr(), call.getSignatureIdAttr(), arguments);
  cf::BranchOp::create(rewriter, location, continuation, fallback.getResults());

  rewriter.setInsertionPointToEnd(directBlock);
  FailureOr<sim::SimCallOp> direct = createDirectCall(
      rewriter, call, implementation, receiver, arguments, resultTypes);
  if (failed(direct))
    return failure();
  cf::BranchOp::create(rewriter, location, continuation, direct->getResults());

  for (auto [result, merged] :
       llvm::zip_equal(call.getResults(), mergedResults))
    result.replaceAllUsesWith(merged);
  rewriter.eraseOp(call);
  return success();
}

FailureOr<sim::SimTaskCallOp>
createDirectTaskCall(IRRewriter &rewriter, sim::SimClassVirtualTaskCallOp call,
                     sim::SimClassMethodDeclOp method,
                     const ClassCallTarget *implementation) {
  sim::SimFuncOp caller = call->getParentOfType<sim::SimFuncOp>();
  if (!caller || caller.getBody().empty() ||
      caller.getBody().front().getNumArguments() == 0 || !implementation ||
      implementation->kind != sim::EntryKind::Task ||
      implementation->type.getNumInputs() < 2)
    return failure();

  Value receiver = call.getReceiver();
  Type expectedReceiver = implementation->type.getInput(1);
  if (receiver.getType() != expectedReceiver)
    receiver = sim::SimClassCastOp::create(rewriter, call.getLoc(),
                                           expectedReceiver, receiver);

  SmallVector<Value> operands{caller.getBody().front().getArgument(0),
                              receiver};
  llvm::append_range(operands, call.getArguments());
  uint64_t argumentCount = operands.size();
  llvm::append_range(operands, call.getContinuationOperands());
  auto callee = implementation->symbol;
  auto direct =
      sim::SimTaskCallOp::create(rewriter, call.getLoc(), callee, operands,
                                 rewriter.getI64IntegerAttr(argumentCount),
                                 call.getSiteAttr(), call.getContinuation());
  if (auto site = sim::get<sim::metadata::VpiCallSite>(call))
    sim::set<sim::metadata::VpiCallSite>(direct, site);
  return direct;
}

LogicalResult createGuardedDirectTaskCall(
    IRRewriter &rewriter, sim::SimClassVirtualTaskCallOp call,
    sim::SimClassMethodDeclOp method, const ClassCallTarget *implementation) {
  Location location = call.getLoc();
  Value receiver = call.getReceiver();
  SmallVector<Value> arguments(call.getArguments());
  SmallVector<Value> continuationOperands(call.getContinuationOperands());
  Block *continuation = call.getContinuation();
  Block *head = call->getBlock();
  Region *region = head->getParent();

  rewriter.setInsertionPoint(call);
  Value isNull = sim::SimManagedIsNullOp::create(
      rewriter, location, rewriter.getI1Type(), receiver);
  Block *nullBlock = rewriter.createBlock(region, continuation->getIterator());
  Block *directBlock =
      rewriter.createBlock(region, continuation->getIterator());

  SmallVector<Value> fallbackValues(arguments);
  llvm::append_range(fallbackValues, continuationOperands);
  rewriter.setInsertionPointToEnd(nullBlock);
  Value nullReceiver =
      sim::SimClassNullOp::create(rewriter, location, receiver.getType());
  sim::SimClassVirtualTaskCallOp::create(
      rewriter, location, nullReceiver, call.getMethodAttr(),
      call.getSlotAttr(), call.getSignatureIdAttr(), fallbackValues,
      call.getArgumentCountAttr(), call.getSiteAttr(), continuation);

  rewriter.setInsertionPointToEnd(directBlock);
  if (failed(createDirectTaskCall(rewriter, call, method, implementation)))
    return failure();

  rewriter.setInsertionPoint(call);
  cf::CondBranchOp::create(rewriter, location, isNull, nullBlock, ValueRange{},
                           directBlock, ValueRange{});
  rewriter.eraseOp(call);
  return success();
}

class DevirtualizeFunctionCallsPass final
    : public PassWrapper<DevirtualizeFunctionCallsPass,
                         OperationPass<sim::SimFuncOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(DevirtualizeFunctionCallsPass)
  DevirtualizeFunctionCallsPass() = default;
  DevirtualizeFunctionCallsPass(const DevirtualizeFunctionCallsPass &other)
      : PassWrapper(other) {}
  StringRef getArgument() const final {
    return "talos-sim-devirtualize-function-calls";
  }
  void runOnOperation() override;

private:
  Statistic exactCalls{this, "exact-calls",
                       "virtual calls resolved from exact non-null classes"};
  Statistic monomorphicCalls{
      this, "monomorphic-calls",
      "virtual calls resolved from closed-world monomorphic hierarchies"};
  Statistic guardedCalls{
      this, "guarded-calls",
      "monomorphic calls guarded to preserve null-dispatch failure"};
  Statistic directCalls{this, "direct-calls",
                        "managed direct calls normalized to ordinary calls"};
  Statistic unresolvedCalls{this, "unresolved-calls",
                            "virtual calls retained conservatively"};
  Statistic exactTaskCalls{
      this, "exact-task-calls",
      "virtual task calls resolved from exact non-null classes"};
  Statistic monomorphicTaskCalls{
      this, "monomorphic-task-calls",
      "virtual task calls resolved from closed-world monomorphic hierarchies"};
  Statistic guardedTaskCalls{
      this, "guarded-task-calls",
      "monomorphic task calls guarded to preserve null-dispatch failure"};
  Statistic unresolvedTaskCalls{this, "unresolved-task-calls",
                                "virtual task calls retained conservatively"};
};

void DevirtualizeFunctionCallsPass::runOnOperation() {
  sim::SimFuncOp function = getOperation();
  auto design = function->getParentOfType<sim::SimDesignOp>();
  auto cached = getCachedParentAnalysis<ClassCallTargets>(design);
  if (!cached) {
    function.emitError("class call rewriting requires frozen design targets");
    return signalPassFailure();
  }
  const ClassCallTargets &targets = cached->get();
  const auto &dispatch = targets.dispatch;
  MonomorphicResolver monomorphic(dispatch);
  IRRewriter rewriter(function.getContext());
  auto lookupImplementation = [&](sim::SimClassMethodDeclOp method) {
    return method && method.getImplementationAttr()
               ? targets.lookup(*method.getImplementation())
               : nullptr;
  };

  SmallVector<sim::SimClassVirtualCallOp> virtualCalls;
  SmallVector<sim::SimClassVirtualTaskCallOp> virtualTaskCalls;
  function.walk([&](Operation *operation) {
    if (auto call = dyn_cast<sim::SimClassVirtualCallOp>(operation))
      virtualCalls.push_back(call);
    else if (auto call = dyn_cast<sim::SimClassVirtualTaskCallOp>(operation))
      virtualTaskCalls.push_back(call);
  });
  SmallVector<sim::SimFuncOp, 1> receiverFunctions;
  if (!virtualCalls.empty() || !virtualTaskCalls.empty())
    receiverFunctions.push_back(function);
  ExactClassResolver resolver(dispatch, receiverFunctions);
  for (sim::SimClassVirtualCallOp call : virtualCalls) {
    sim::SimClassDeclOp dynamicClass = resolver.resolve(call.getReceiver());
    if (dynamicClass) {
      sim::SimClassMethodDeclOp method = monomorphic.resolveEffective(
          dynamicClass, call.getSlot(), call.getSignatureId());
      if (!isDirectTarget(method, call.getSignatureId(), /*isTask=*/false)) {
        ++unresolvedCalls;
        continue;
      }
      rewriter.setInsertionPoint(call);
      const ClassCallTarget *implementation = lookupImplementation(method);
      FailureOr<sim::SimCallOp> replacement =
          createDirectCall(rewriter, call, implementation, call.getReceiver(),
                           call.getArguments(), call.getResultTypes());
      if (failed(replacement)) {
        call.emitError(
            "resolved virtual method has no valid function implementation");
        return signalPassFailure();
      }
      rewriter.replaceOp(call, replacement->getResults());
      ++exactCalls;
      continue;
    }

    if (call.getReceiver().getDefiningOp<sim::SimClassNullOp>()) {
      ++unresolvedCalls;
      continue;
    }

    auto staticType = cast<sim::ClassHandleType>(call.getReceiver().getType());
    sim::SimClassMethodDeclOp method = monomorphic.resolveMonomorphic(
        dispatch.lookup(staticType), call.getSlot(), call.getSignatureId(),
        /*isTask=*/false);
    if (!method) {
      ++unresolvedCalls;
      continue;
    }
    if (failed(createGuardedDirectCall(rewriter, call, method,
                                       lookupImplementation(method)))) {
      call.emitError(
          "monomorphic virtual method has no valid function implementation");
      return signalPassFailure();
    }
    ++monomorphicCalls;
    ++guardedCalls;
  }

  for (sim::SimClassVirtualTaskCallOp call : virtualTaskCalls) {
    sim::SimClassDeclOp dynamicClass = resolver.resolve(call.getReceiver());
    if (dynamicClass) {
      sim::SimClassMethodDeclOp method = monomorphic.resolveEffective(
          dynamicClass, call.getSlot(), call.getSignatureId());
      if (!isDirectTarget(method, call.getSignatureId(), /*isTask=*/true)) {
        ++unresolvedTaskCalls;
        continue;
      }
      rewriter.setInsertionPoint(call);
      if (failed(createDirectTaskCall(rewriter, call, method,
                                      lookupImplementation(method)))) {
        call.emitError(
            "resolved virtual task has no valid task implementation");
        return signalPassFailure();
      }
      rewriter.eraseOp(call);
      ++exactTaskCalls;
      continue;
    }

    if (call.getReceiver().getDefiningOp<sim::SimClassNullOp>()) {
      ++unresolvedTaskCalls;
      continue;
    }

    auto staticType = cast<sim::ClassHandleType>(call.getReceiver().getType());
    sim::SimClassMethodDeclOp method = monomorphic.resolveMonomorphic(
        dispatch.lookup(staticType), call.getSlot(), call.getSignatureId(),
        /*isTask=*/true);
    if (!method) {
      ++unresolvedTaskCalls;
      continue;
    }
    if (failed(createGuardedDirectTaskCall(rewriter, call, method,
                                           lookupImplementation(method)))) {
      call.emitError(
          "monomorphic virtual task has no valid task implementation");
      return signalPassFailure();
    }
    ++monomorphicTaskCalls;
    ++guardedTaskCalls;
  }

  SmallVector<sim::SimClassDirectCallOp> calls;
  function.walk([&](sim::SimClassDirectCallOp call) { calls.push_back(call); });
  for (sim::SimClassDirectCallOp call : calls) {
    const ClassCallTarget *target = targets.lookup(call.getCallee());
    if (!target || target->kind != sim::EntryKind::Function) {
      call.emitError(
          "direct class call does not reference a zero-time function");
      return signalPassFailure();
    }
    if (function.getBody().empty() ||
        function.getBody().front().getNumArguments() == 0 ||
        !isa<sim::ContextType>(
            function.getBody().front().getArgument(0).getType())) {
      call.emitError("direct class call has no dominating simulation context");
      return signalPassFailure();
    }
    SmallVector<Value> operands{function.getBody().front().getArgument(0),
                                call.getReceiver()};
    llvm::append_range(operands, call.getArguments());
    rewriter.setInsertionPoint(call);
    auto replacement = sim::SimCallOp::create(
        rewriter, call.getLoc(), call.getResultTypes(), target->symbol,
        operands, ArrayAttr{}, ArrayAttr{});
    if (auto site = sim::get<sim::metadata::VpiCallSite>(call))
      sim::set<sim::metadata::VpiCallSite>(replacement, site);
    rewriter.replaceOp(call, replacement.getResults());
    ++directCalls;
  }
}

class TalosSimDevirtualizeClassCallsPass final
    : public impl::TalosSimDevirtualizeClassCallsPassBase<
          TalosSimDevirtualizeClassCallsPass> {
public:
  using Base = impl::TalosSimDevirtualizeClassCallsPassBase<
      TalosSimDevirtualizeClassCallsPass>;
  using Base::Base;
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    compactPreparedVirtualSlots(design);

    // The first symbol-DCE pass has now removed unreachable virtual families.
    // Preserve the surviving closed-world vtable entries across later DCE, then
    // discard the preparation-only call-graph edges before function lowering.
    SmallVector<sim::SimClassDispatchTargetsOp> markers;
    sim::forEachDesignOp(design, [&](sim::SimClassMethodDeclOp method) {
      if (preserveAllMethods || method.getSlot())
        SymbolTable::setSymbolVisibility(method,
                                         SymbolTable::Visibility::Public);
    });
    design.walk([&](sim::SimClassDispatchTargetsOp marker) {
      markers.push_back(marker);
    });
    for (sim::SimClassDispatchTargetsOp marker : markers)
      marker.erase();

    getAnalysis<ClassCallTargets>();
    OpPassManager pipeline(sim::SimDesignOp::getOperationName());
    pipeline.nest<sim::SimFuncOp>().addPass(
        std::make_unique<DevirtualizeFunctionCallsPass>());
    if (failed(runPipeline(pipeline, design)))
      signalPassFailure();
  }
};

} // namespace
} // namespace talos
