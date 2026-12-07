//===- NativeGCLaneReuse.cpp - One collector lane fetch per invocation ----===//
//
// Managed runtime calls take the collector lane of the scope the generated
// code runs in, which `talos_rt_v1_gc_current_lane` returns. Each runtime call
// leaves the scope depth as it found it, so the lane changes inside one
// invocation only where the function itself enters or leaves a lane (an eval
// body acquiring its lane) or stores the context global (the scheduler main
// and the execute wrappers). In any other function that never suspends, every
// fetch returns the same lane, and a fetch serves those it dominates. A
// coroutine keeps values across its suspensions, so its fetches stay.
//
//===----------------------------------------------------------------------===//

#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Native/NativeRuntimeEntries.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "llvm/ADT/MapVector.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_REUSENATIVEGCLANEPASS
#include "talos/Conversion/Passes.h.inc"

namespace {
constexpr StringLiteral kCurrentContext = "__talos_current_context";

bool isCurrentContext(Value address) {
  auto global = address.getDefiningOp<LLVM::AddressOfOp>();
  return global && global.getGlobalName() == kCurrentContext;
}

// The context generated code passes: a load of the context global.
LLVM::LoadOp loadOfCurrentContext(Value context) {
  auto load = context.getDefiningOp<LLVM::LoadOp>();
  return load && isCurrentContext(load.getAddr()) ? load : LLVM::LoadOp();
}

// Whether the block can reach itself through its successors.
bool onCycle(Block *block) {
  SmallVector<Block *> worklist(block->getSuccessors());
  llvm::SmallPtrSet<Block *, 16> visited;
  while (!worklist.empty()) {
    Block *next = worklist.pop_back_val();
    if (next == block)
      return true;
    if (visited.insert(next).second)
      llvm::append_range(worklist, next->getSuccessors());
  }
  return false;
}

class ReuseNativeGCLanePass final
    : public impl::ReuseNativeGCLanePassBase<ReuseNativeGCLanePass> {
public:
  void runOnOperation() override {
    LLVM::LLVMFuncOp function = getOperation();
    StringRef current = getNativeRuntimeSymbol(NativeRuntimeEntry::GcCurrentLane);
    StringRef acquire =
        getNativeRuntimeSymbol(NativeRuntimeEntry::GcEvalLaneAcquire);
    StringRef release =
        getNativeRuntimeSymbol(NativeRuntimeEntry::GcEvalLaneRelease);
    SmallVector<LLVM::CallOp> fetches;
    WalkResult walk = function.walk([&](Operation *operation) {
      if (isa<LLVM::CoroSuspendOp>(operation))
        return WalkResult::interrupt();
      if (auto store = dyn_cast<LLVM::StoreOp>(operation))
        return isCurrentContext(store.getAddr()) ? WalkResult::interrupt()
                                                 : WalkResult::advance();
      auto call = dyn_cast<LLVM::CallOp>(operation);
      std::optional<StringRef> callee = call ? call.getCallee() : std::nullopt;
      if (!callee)
        return WalkResult::advance();
      if (*callee == acquire || *callee == release)
        return WalkResult::interrupt();
      if (*callee != current)
        return WalkResult::advance();
      if (call.getArgOperands().size() != 1 ||
          !loadOfCurrentContext(call.getArgOperands().front()))
        return WalkResult::interrupt();
      fetches.push_back(call);
      return WalkResult::advance();
    });
    if (walk.wasInterrupted() || fetches.size() < 2)
      return;

    // Unreachable code has no dominator; its fetches stay as they are.
    DominanceInfo &dominance = getAnalysis<DominanceInfo>();
    llvm::erase_if(fetches, [&](LLVM::CallOp fetch) {
      return !dominance.isReachableFromEntry(fetch->getBlock());
    });
    // The walk visits each block's operations in order.
    llvm::MapVector<Block *, LLVM::CallOp> first;
    for (LLVM::CallOp fetch : fetches)
      first.try_emplace(fetch->getBlock(), fetch);

    // A fetch serves every fetch it dominates: each block's first fetch, or
    // the outermost one in a block that dominates it, serves the block.
    // MLIR builds no dominator tree for a single-block body.
    bool tree = !function.getBody().hasOneBlock();
    DenseMap<Block *, LLVM::CallOp> serving;
    SmallVector<LLVM::CallOp> roots;
    for (auto [block, fetch] : first) {
      LLVM::CallOp outermost = fetch;
      if (tree)
        for (DominanceInfoNode *node = dominance.getNode(block)->getIDom();
             node; node = node->getIDom())
          if (LLVM::CallOp found = first.lookup(node->getBlock()))
            outermost = found;
      serving[block] = outermost;
      if (outermost == fetch)
        roots.push_back(fetch);
    }

    // Fetches no other fetch dominates share one in their nearest common
    // dominator only when that block runs at most once per invocation (it
    // lies on no cycle) and one of them post-dominates it: every run of the
    // new fetch is then followed by a fetch the invocation already made.
    if (roots.size() > 1) {
      Block *common = roots.front()->getBlock();
      for (LLVM::CallOp root : roots)
        common = dominance.findNearestCommonDominator(common, root->getBlock());
      PostDominanceInfo &postDominance = getAnalysis<PostDominanceInfo>();
      if (!onCycle(common) && llvm::any_of(roots, [&](LLVM::CallOp root) {
            return postDominance.postDominates(root->getBlock(), common);
          })) {
        LLVM::CallOp model = roots.front();
        LLVM::LoadOp load = loadOfCurrentContext(model.getArgOperands().front());
        OpBuilder builder(common->getTerminator());
        IRMapping mapping;
        builder.clone(*load.getAddr().getDefiningOp(), mapping);
        Value context = builder.clone(*load, mapping)->getResult(0);
        auto shared = cast<LLVM::CallOp>(builder.clone(*model));
        shared.getArgOperandsMutable().assign(context);
        for (auto &[block, fetch] : serving)
          fetch = shared;
      }
    }

    for (LLVM::CallOp fetch : fetches) {
      LLVM::CallOp shared = serving.lookup(fetch->getBlock());
      if (fetch == shared)
        continue;
      fetch.getResult().replaceAllUsesWith(shared.getResult());
      fetch->erase();
    }
  }
};
} // namespace
} // namespace talos
