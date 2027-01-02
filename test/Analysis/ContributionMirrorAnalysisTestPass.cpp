//===- ContributionMirrorAnalysisTestPass.cpp - Print mirror drivers ------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ContributionMirrorAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class ContributionMirrorAnalysisTestPass final
    : public PassWrapper<ContributionMirrorAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      ContributionMirrorAnalysisTestPass)

  StringRef getArgument() const final {
    return "test-talos-contribution-mirrors";
  }
  StringRef getDescription() const final {
    return "print driver descriptors eligible for contribution mirroring";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    llvm::DenseSet<uint64_t> mirrors =
        talos::analysis::computeContributionMirrorDrivers(design);
    SmallVector<uint64_t> sorted(mirrors.begin(), mirrors.end());
    llvm::sort(sorted);
    llvm::errs() << "design @" << design.getSymName() << " mirrors=[";
    for (auto [index, id] : llvm::enumerate(sorted)) {
      if (index)
        llvm::errs() << ",";
      llvm::errs() << id;
    }
    llvm::errs() << "]\n";
    design.walk([&](talos::sim::SimDriverDriveOp drive) {
      auto target =
          talos::analysis::getStaticDriveTarget(drive, drive.getDriver());
      llvm::errs() << "  drive";
      if (auto tag = drive->getAttrOfType<StringAttr>("test.tag"))
        llvm::errs() << " tag=" << tag.getValue();
      llvm::errs() << " id="
                   << (target.id ? std::to_string(*target.id) : "none")
                   << " low="
                   << (target.low ? std::to_string(*target.low) : "none")
                   << " exact=" << (target.exact ? "true" : "false") << "\n";
    });
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerContributionMirrorAnalysisTestPass() {
  PassRegistration<ContributionMirrorAnalysisTestPass>();
}

} // namespace talos
