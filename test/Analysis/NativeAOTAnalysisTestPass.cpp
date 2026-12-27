//===- NativeAOTAnalysisTestPass.cpp - Print native AOT facts -----------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class NativeAOTAnalysisTestPass
    : public PassWrapper<NativeAOTAnalysisTestPass, OperationPass<ModuleOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(NativeAOTAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-native-aot-analysis";
  }
  StringRef getDescription() const final {
    return "print native AOT scheduler eligibility facts";
  }

  void runOnOperation() final {
    talos::analysis::NativeAOTAnalysis analysis =
        talos::analysis::NativeAOTAnalysis::compute(getOperation());
    llvm::errs() << "native-aot eligible="
                 << (analysis.isEligible() ? "true" : "false")
                 << " fully=" << (analysis.isFullyEligible() ? "true" : "false")
                 << " selected="
                 << (analysis.isAOTCostEffective() ? "true" : "false")
                 << " periodic="
                 << (analysis.hasPeriodicClockCandidate() ? "true" : "false")
                 << " cost=" << analysis.getNativeGraphCost() << "/"
                 << analysis.getTotalGraphCost() << " forced_hybrid="
                 << (analysis.isForcedHybridEligible() ? "true" : "false")
                 << "\n";

    SmallVector<std::pair<StringRef, uint32_t>> actors;
    for (auto [operation, slot] : analysis.getActorSlots())
      if (auto function = dyn_cast<talos::sim::SimFuncOp>(operation))
        actors.emplace_back(function.getSymName(), slot);
    llvm::sort(actors, [](const auto &left, const auto &right) {
      if (left.second != right.second)
        return left.second < right.second;
      return left.first < right.first;
    });
    for (auto [name, slot] : actors)
      llvm::errs() << "  actor " << slot << " @" << name << "\n";

    struct BytecodeFragment {
      StringRef function;
      unsigned block;
    };
    SmallVector<BytecodeFragment> bytecodeFragments;
    for (const auto &[operation, blocks] : analysis.getBytecodeFragments()) {
      auto function = dyn_cast<talos::sim::SimFuncOp>(operation);
      if (!function)
        continue;
      SmallVector<Block *> orderedBlocks;
      function.walk<WalkOrder::PreOrder>(
          [&](Block *block) { orderedBlocks.push_back(block); });
      for (Block *block : blocks) {
        auto found = llvm::find(orderedBlocks, block);
        if (found != orderedBlocks.end())
          bytecodeFragments.push_back({
              function.getSymName(),
              static_cast<unsigned>(found - orderedBlocks.begin()),
          });
      }
    }
    llvm::sort(bytecodeFragments, [](const auto &left, const auto &right) {
      if (left.function != right.function)
        return left.function < right.function;
      return left.block < right.block;
    });
    for (const BytecodeFragment &fragment : bytecodeFragments)
      llvm::errs() << "  bytecode @" << fragment.function << " bb"
                   << fragment.block << "\n";

    if (talos::native::isFallbackReportEnabled(getOperation()))
      for (const auto &blocker : analysis.getDesignBlockers()) {
        llvm::errs() << "  blocker " << blocker.reason;
        if (blocker.operation)
          llvm::errs() << " at " << blocker.operation->getLoc();
        llvm::errs() << "\n";
      }
    for (StringRef reason : analysis.getReasons())
      llvm::errs() << "  reason " << reason << "\n";

    SmallVector<std::pair<StringRef, StringRef>> checkpoints;
    const auto &causes = analysis.getRuntimeCheckpointCauses();
    for (Operation *operation : analysis.getRuntimeCheckpointActors())
      if (auto function = dyn_cast<talos::sim::SimFuncOp>(operation)) {
        auto cause = causes.find(operation);
        checkpoints.emplace_back(function.getSymName(),
                                 cause == causes.end()
                                     ? StringRef()
                                     : StringRef(cause->second.reason));
      }
    llvm::sort(checkpoints);
    for (auto [name, cause] : checkpoints)
      llvm::errs() << "  checkpoint @" << name << " cause=" << cause << "\n";
    SmallVector<StringRef> observedEnds;
    for (Operation *operation : analysis.getObservedEndActors())
      if (auto function = dyn_cast<talos::sim::SimFuncOp>(operation))
        observedEnds.push_back(function.getSymName());
    llvm::sort(observedEnds);
    for (StringRef name : observedEnds)
      llvm::errs() << "  observed end @" << name << "\n";
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerNativeAOTAnalysisTestPass() {
  PassRegistration<NativeAOTAnalysisTestPass>();
}

} // namespace talos
