//===- Canonicalize.cpp - Canonicalize reachable operations ---------------===//

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Rewrite/PatternApplicator.h"
#include "talos/Support/ContextCache.h"
#include "talos/Transforms/GreedyRewrite.h"
#include "talos/Transforms/Passes.h"
#include "talos/Transforms/SimplifyArith.h"

#include <mutex>

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSCANONICALIZEPASS
#include "talos/Transforms/Passes.h.inc"

namespace {
/// The cleanups before and after promoting local copies use the same rules.
/// A context can load more dialects between pipelines. Rebuild the immutable
/// pattern set if either source of patterns has grown. Each worker still has
/// its own matcher.
struct CanonicalPatterns {
  std::mutex mutex;
  size_t dialects = 0;
  size_t operations = 0;
  std::shared_ptr<const FrozenRewritePatternSet> patterns;
};

struct TalosCanonicalizePass final
    : impl::TalosCanonicalizePassBase<TalosCanonicalizePass> {
  using TalosCanonicalizePassBase::TalosCanonicalizePassBase;
  TalosCanonicalizePass() = default;
  TalosCanonicalizePass(const TalosCanonicalizePass &other)
      : TalosCanonicalizePassBase(other), patterns(other.patterns) {}

  LogicalResult initialize(MLIRContext *context) override {
    matcher.reset();
    attachContextCache(context);
    auto cache = getContextCache<CanonicalPatterns>(context);
    auto dialects = context->getLoadedDialects();
    auto operations = context->getRegisteredOperations();
    std::lock_guard<std::mutex> lock(cache->mutex);
    if (!cache->patterns || cache->dialects != dialects.size() ||
        cache->operations != operations.size()) {
      RewritePatternSet owning(context);
      for (Dialect *dialect : dialects)
        dialect->getCanonicalizationPatterns(owning);
      for (RegisteredOperationName operation : operations)
        operation.getCanonicalizationPatterns(owning, context);
      if (context->getLoadedDialect<arith::ArithDialect>())
        populatePoisonFreeArithPatterns(owning);
      cache->patterns =
          std::make_shared<FrozenRewritePatternSet>(std::move(owning));
      cache->dialects = dialects.size();
      cache->operations = operations.size();
    }
    patterns = cache->patterns;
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
