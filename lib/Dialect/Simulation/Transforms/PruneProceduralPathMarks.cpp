//===- PruneProceduralPathMarks.cpp - Keep only writer activation marks ---===//

#include "talos/Analysis/ProceduralPathWriterAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMPRUNEPROCEDURALPATHMARKSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

class TalosSimPruneProceduralPathMarksPass final
    : public impl::TalosSimPruneProceduralPathMarksPassBase<
          TalosSimPruneProceduralPathMarksPass> {
public:
  using Base = impl::TalosSimPruneProceduralPathMarksPassBase<
      TalosSimPruneProceduralPathMarksPass>;
  using Base::Base;

  void runOnOperation() override {
    SmallVector<sim::SimProceduralPathMarkActivationOp> marks;
    getOperation().walk([&](sim::SimProceduralPathMarkActivationOp mark) {
      marks.push_back(mark);
    });
    if (marks.empty()) {
      markAllAnalysesPreserved();
      return;
    }
    auto &writers = getAnalysis<analysis::ProceduralPathWriterAnalysis>();
    for (auto mark : marks)
      if (!writers.mayWrite(mark->getParentOfType<sim::SimFuncOp>()))
        mark.erase();
  }
};

} // namespace
} // namespace talos
