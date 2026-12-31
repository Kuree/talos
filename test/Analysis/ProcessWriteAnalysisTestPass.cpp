//===- ProcessWriteAnalysisTestPass.cpp - Print the writers of variables --===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ProcessWriteAnalysis.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class ProcessWriteAnalysisTestPass
    : public PassWrapper<ProcessWriteAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(ProcessWriteAnalysisTestPass)

  StringRef getArgument() const final { return "test-talos-process-writes"; }
  StringRef getDescription() const final {
    return "print the own and other updates of variables for each "
           "combinational "
           "process";
  }

  void runOnOperation() final {
    using namespace talos;
    sim::SimDesignOp design = getOperation();
    analysis::HandleDataflowAnalysis handles(design);
    analysis::ProcessWriteAnalysis writes(design, handles);
    auto print = [](StringRef name, ArrayRef<analysis::Range> ranges) {
      llvm::errs() << " " << name;
      if (ranges.empty())
        llvm::errs() << " none";
      for (const analysis::Range &range : ranges) {
        llvm::errs() << " [" << range.low;
        if (range.width != UINT64_MAX)
          llvm::errs() << "+" << range.width;
        llvm::errs() << "]";
      }
    };
    for (auto function : design.getOps<sim::SimFuncOp>()) {
      sim::SimFuncOp process = writes.getProcess(function);
      llvm::errs() << "@" << function.getSymName() << ": runs in "
                   << (process ? process.getSymName() : "unknown") << "\n";
      if (process != function ||
          (function.getEntryKind() != sim::EntryKind::AlwaysComb &&
           function.getEntryKind() != sim::EntryKind::AlwaysLatch))
        continue;
      if (writes.mayDriveNet(function))
        llvm::errs() << "  drives nets\n";
      for (auto variable : design.getOps<sim::SimStorageDeclOp>()) {
        auto updates =
            writes.getUpdates(variable.getId(), 0, UINT64_MAX, function);
        llvm::errs() << "  " << variable.getId() << ":";
        print("own", updates.own);
        print("others", updates.others);
        llvm::errs() << "\n";
      }
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerProcessWriteAnalysisTestPass() {
  PassRegistration<ProcessWriteAnalysisTestPass>();
}

} // namespace talos
