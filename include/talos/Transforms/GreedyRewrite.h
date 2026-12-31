//===- GreedyRewrite.h - Greedy rewriting of reachable code -----*- C++ -*-===//

#ifndef TALOS_TRANSFORMS_GREEDYREWRITE_H
#define TALOS_TRANSFORMS_GREEDYREWRITE_H

#include "mlir/Transforms/GreedyPatternRewriteDriver.h"

namespace mlir {
class PatternApplicator;
}

namespace talos {

/// `mlir::applyPatternsGreedily`, except that operations in unreachable blocks
/// are skipped. Use it for every rewrite that includes control-flow patterns.
///
/// Folding a branch can leave a loop without an entry. Further patterns then
/// replace the loop's block arguments by the values its backedge carries, and
/// its operations use each other's results in a cycle. A fold that looks
/// through its operands can answer with the operation's own result, which
/// MLIR 23 repeats forever or crashes on: it erases unreachable blocks only
/// once its worklist is empty. MLIR 24 skips them (llvm-project #225814);
/// remove these functions and `talos-canonicalize` when Talos moves to it.
llvm::LogicalResult applyReachablePatternsGreedily(
    mlir::Region &region, const mlir::FrozenRewritePatternSet &patterns,
    mlir::GreedyRewriteConfig config = mlir::GreedyRewriteConfig(),
    bool *changed = nullptr);

/// As above with the patterns already ordered by benefit. The caller
/// owns the matcher and uses it on only one thread at a time.
llvm::LogicalResult applyReachablePatternsGreedily(
    mlir::Region &region, mlir::PatternApplicator &matcher,
    mlir::GreedyRewriteConfig config, bool *changed = nullptr);

/// Rewrites every region of `op`, which must be isolated from above.
llvm::LogicalResult applyReachablePatternsGreedily(
    mlir::Operation *op, const mlir::FrozenRewritePatternSet &patterns,
    mlir::GreedyRewriteConfig config = mlir::GreedyRewriteConfig(),
    bool *changed = nullptr);

/// `mlir::applyOpPatternsGreedily`, except that operations in unreachable
/// blocks are skipped, even if `ops` lists them. The blocks stay in place.
/// Blocks outside the configured scope, by default the innermost region that
/// holds all of `ops`, are taken to be reachable.
llvm::LogicalResult applyReachableOpPatternsGreedily(
    llvm::ArrayRef<mlir::Operation *> ops,
    const mlir::FrozenRewritePatternSet &patterns,
    mlir::GreedyRewriteConfig config = mlir::GreedyRewriteConfig(),
    bool *changed = nullptr, bool *allErased = nullptr);

} // namespace talos

#endif // TALOS_TRANSFORMS_GREEDYREWRITE_H
