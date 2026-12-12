//===- Canonicalize.cpp - Canonicalize reachable operations ---------------===//

#include "talos/Transforms/GreedyRewrite.h"
#include "talos/Transforms/Passes.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSCANONICALIZEPASS
#include "talos/Transforms/Passes.h.inc"

namespace {
struct TalosCanonicalizePass final
    : impl::TalosCanonicalizePassBase<TalosCanonicalizePass> {
  using TalosCanonicalizePassBase::TalosCanonicalizePassBase;

  LogicalResult initialize(MLIRContext *context) override {
    RewritePatternSet owning(context);
    for (Dialect *dialect : context->getLoadedDialects())
      dialect->getCanonicalizationPatterns(owning);
    for (RegisteredOperationName operation : context->getRegisteredOperations())
      operation.getCanonicalizationPatterns(owning, context);
    patterns = std::make_shared<FrozenRewritePatternSet>(std::move(owning));
    return success();
  }

  void runOnOperation() override {
    GreedyRewriteConfig config;
    config.setUseTopDownTraversal(topDown).setRegionSimplificationLevel(
        GreedySimplifyRegionLevel::Normal);
    // Canonicalization is best-effort, so an unconverged rewrite is no
    // failure.
    (void)applyReachablePatternsGreedily(getOperation(), *patterns, config);
  }

  std::shared_ptr<const FrozenRewritePatternSet> patterns;
};
} // namespace
} // namespace talos
