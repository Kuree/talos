//===- GuardedCoverTestPass.cpp - Print guarded copy state coverage -------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/AccessFootprintAnalysis.h"
#include "talos/Analysis/GuardedCover.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class GuardedCoverTestPass final
    : public PassWrapper<GuardedCoverTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(GuardedCoverTestPass)

  StringRef getArgument() const final { return "test-talos-guarded-cover"; }
  StringRef getDescription() const final {
    return "print guarded two-state copy coverage for storage accesses";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    talos::analysis::HandleDataflowAnalysis handleAnalysis(design);
    for (talos::sim::SimFuncOp function :
         design.getOps<talos::sim::SimFuncOp>()) {
      if (function.isExternal())
        continue;
      auto state = talos::analysis::GuardedCover::getState(function);
      auto path = talos::analysis::GuardedCover::getPathState(function);
      auto handles = handleAnalysis.analyze(function);
      talos::analysis::AccessFootprintAnalysis footprints(function, handles);
      llvm::errs() << "@" << function.getSymName()
                   << " state_empty=" << (state.empty() ? "true" : "false")
                   << " path_empty=" << (path.empty() ? "true" : "false")
                   << "\n";
      function.walk([&](Operation *op) {
        Value ref;
        if (auto load = dyn_cast<talos::sim::SimRefLoadOp>(op))
          ref = load.getReference();
        else if (auto store = dyn_cast<talos::sim::SimRefStoreOp>(op))
          ref = store.getReference();
        else
          return;
        llvm::errs() << "  " << op->getName();
        if (auto tag = op->getAttrOfType<StringAttr>("test.tag"))
          llvm::errs() << " tag=" << tag.getValue();
        llvm::errs() << " state="
                     << (state.contains(op, ref, handles, &footprints)
                             ? "true"
                             : "false")
                     << " path="
                     << (path.contains(op, ref, handles, &footprints) ? "true"
                                                                      : "false")
                     << "\n";
      });
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerGuardedCoverTestPass() {
  PassRegistration<GuardedCoverTestPass>();
}

} // namespace talos
