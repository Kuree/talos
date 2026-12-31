//===- WaiterLoadTestPass.cpp - Print how often processes run ------------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/WaiterLoadAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class WaiterLoadTestPass
    : public PassWrapper<WaiterLoadTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(WaiterLoadTestPass)
  WaiterLoadTestPass() = default;
  WaiterLoadTestPass(const WaiterLoadTestPass &other) : PassWrapper(other) {}

  Option<bool> follows{
      *this, "follows",
      llvm::cl::desc("print whether each process can follow a clock instead"),
      llvm::cl::init(false)};

  StringRef getArgument() const final { return "test-talos-waiter-load"; }
  StringRef getDescription() const final {
    return "print how often each always procedure resumes in a clock cycle";
  }

  void runOnOperation() final {
    talos::analysis::WaiterLoadAnalysis loads(getOperation());
    for (auto function : getOperation().getOps<talos::sim::SimFuncOp>()) {
      if (follows) {
        llvm::errs() << "@" << function.getSymName()
                     << (loads.mayFollowClock(function) ? ": may follow a clock"
                                                        : ": follows no clock")
                     << "\n";
        continue;
      }
      if (function.getEntryKind() != talos::sim::EntryKind::Always)
        continue;
      llvm::errs() << "@" << function.getSymName() << ": ";
      if (auto load = loads.compute(function))
        llvm::errs() << load->wakeups << " wakeups, " << load->assignments
                     << " assignments, net publications="
                     << load->netPublications
                     << ", variable publications=" << load->variablePublications
                     << "\n";
      else
        llvm::errs() << "no bound\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerWaiterLoadTestPass() { PassRegistration<WaiterLoadTestPass>(); }

} // namespace talos
