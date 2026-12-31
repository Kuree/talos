//===- Canonicalize.cpp - Canonicalize reachable operations ---------------===//

#include "mlir/Rewrite/PatternApplicator.h"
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
  TalosCanonicalizePass() = default;
  TalosCanonicalizePass(const TalosCanonicalizePass &other)
      : TalosCanonicalizePassBase(other), patterns(other.patterns) {}

  LogicalResult initialize(MLIRContext *context) override {
    matcher.reset();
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
    // Each pass clone handles many functions. Sort the same patterns only
    // once per worker. Keep the worklist and reachability local to the
    // region and give PDL bytecode its own mutable state as before.
    if (patterns->getPDLByteCode()) {
      (void)applyReachablePatternsGreedily(getOperation(), *patterns, config);
      return;
    }
    if (!matcher) {
      matcher = std::make_unique<PatternApplicator>(*patterns);
      matcher->applyDefaultCostModel();
    }
    for (Region &region : getOperation()->getRegions())
      (void)applyReachablePatternsGreedily(region, *matcher, config);
  }

  std::shared_ptr<const FrozenRewritePatternSet> patterns;
  std::unique_ptr<PatternApplicator> matcher;
};
} // namespace
} // namespace talos
