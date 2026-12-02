//===- NativeClockedGuardWeights.cpp - Layout weights of clocked guards ---===//
//
// A clocked kernel's activation tests every register update's guard once per
// clock event, and most updates do not happen in a given cycle. Laying each
// guarded arm out of the fall-through path keeps the code that runs every
// activation contiguous.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/ClockedGuardArmAnalysis.h"
#include "talos/Conversion/Passes.h"
#include "talos/Dialect/Schedule/EvalRoles.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_WEIGHTNATIVECLOCKEDGUARDSPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

// Below LLVM's predictable-branch threshold (99%): the weight orders blocks,
// but SimplifyCFG still turns a small guarded update into a select. Weights
// past that threshold kept such updates as branches and slowed designs whose
// guards are often taken (1000:1 measured Vortex 4-state 5% slower, 2026-12).
constexpr int32_t kBypassWeight = 16;
constexpr int32_t kArmWeight = 1;

class WeightNativeClockedGuardsPass final
    : public impl::WeightNativeClockedGuardsPassBase<
          WeightNativeClockedGuardsPass> {
public:
  void runOnOperation() override {
    LLVM::LLVMFuncOp function = getOperation();
    if (!schedule::hasEvalRoles(function, schedule::EvalRole::ClockedKernel)) {
      markAllAnalysesPreserved();
      return;
    }
    const auto &analysis = getAnalysis<analysis::ClockedGuardArmAnalysis>();
    for (const analysis::ClockedGuard &guard : analysis.getGuards()) {
      LLVM::CondBrOp branch = guard.branch;
      std::optional<bool> bypassOnTrue =
          guard.oneSided ? std::optional<bool>(guard.trueBypasses)
                         : analysis.getEntryConditionBypassesOnTrue();
      if (!bypassOnTrue)
        continue;
      SmallVector<int32_t, 2> weights{kBypassWeight, kArmWeight};
      if (!*bypassOnTrue)
        std::swap(weights[0], weights[1]);
      branch.setBranchWeights(weights);
    }
    markAllAnalysesPreserved();
  }
};

} // namespace
} // namespace talos
