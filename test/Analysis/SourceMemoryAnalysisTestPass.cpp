//===- SourceMemoryAnalysisTestPass.cpp - Print source memory facts -------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Analysis/SourceMemoryAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/AsmState.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class SourceMemoryAnalysisTestPass final
    : public PassWrapper<SourceMemoryAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(SourceMemoryAnalysisTestPass)
  SourceMemoryAnalysisTestPass() = default;
  SourceMemoryAnalysisTestPass(const SourceMemoryAnalysisTestPass &other)
      : PassWrapper(other) {}

  Option<bool> canonicalWrites{
      *this, "canonical-writes",
      llvm::cl::desc("assume canonical write visibility across stores"),
      llvm::cl::init(true)};

  StringRef getArgument() const final { return "test-talos-source-memory"; }
  StringRef getDescription() const final {
    return "print read-only source-ordered memory value forwarding facts";
  }

  void runOnOperation() final {
    talos::sim::SimDesignOp design = getOperation();
    talos::analysis::HandleDataflowAnalysis handles(design);
    talos::analysis::ObserverWriteAnalysis observers(design, handles);
    for (talos::sim::SimFuncOp function :
         design.getOps<talos::sim::SimFuncOp>()) {
      talos::analysis::SourceMemoryAnalysis memory(function, canonicalWrites,
                                                   &handles, &observers);
      AsmState names(function);
      llvm::errs() << "@" << function.getSymName() << "\n";
      function.walk([&](talos::sim::SimRefLoadOp load) {
        llvm::errs() << "  load ";
        load.getResult().printAsOperand(llvm::errs(), names);
        if (auto tag = load->getAttrOfType<StringAttr>("test.tag"))
          llvm::errs() << " tag=" << tag.getValue();
        if (Value forwarded = memory.getForwarded(load)) {
          llvm::errs() << " forwarded=";
          forwarded.printAsOperand(llvm::errs(), names);
        } else if (auto field = memory.getSubelementSnapshot(load)) {
          llvm::errs() << " subelement=";
          field->aggregate.printAsOperand(llvm::errs(), names);
          llvm::errs() << "[";
          for (auto [idx, pos] : llvm::enumerate(field->indices)) {
            if (idx)
              llvm::errs() << ",";
            llvm::errs() << pos;
          }
          llvm::errs() << "]";
        } else if (auto elem = memory.getElementSnapshot(load)) {
          llvm::errs() << " element=";
          elem->aggregate.printAsOperand(llvm::errs(), names);
          llvm::errs() << "[";
          elem->index.printAsOperand(llvm::errs(), names);
          llvm::errs() << "]";
        } else if (auto slice = memory.getSliceSnapshot(load)) {
          llvm::errs() << " slice=";
          slice->aggregate.printAsOperand(llvm::errs(), names);
        } else {
          llvm::errs() << " none";
        }
        llvm::errs() << "\n";
      });
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerSourceMemoryAnalysisTestPass() {
  PassRegistration<SourceMemoryAnalysisTestPass>();
}

} // namespace talos
