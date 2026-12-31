//===- RedundantWakeupAnalysisTestPass.cpp - Print needed inputs ----------===//

#include "AnalysisTestPasses.h"

#include "talos/Analysis/ActivationMemoryAnalysis.h"
#include "talos/Analysis/RedundantWakeupAnalysis.h"

#include "mlir/Pass/Pass.h"

#include "llvm/Support/raw_ostream.h"

using namespace mlir;

namespace {

class RedundantWakeupAnalysisTestPass
    : public PassWrapper<RedundantWakeupAnalysisTestPass,
                         OperationPass<talos::sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(RedundantWakeupAnalysisTestPass)
  RedundantWakeupAnalysisTestPass() = default;
  RedundantWakeupAnalysisTestPass(const RedundantWakeupAnalysisTestPass &other)
      : PassWrapper(other) {}

  Option<bool> observed{*this, "values-observed",
                        llvm::cl::desc("Something outside of the design sees "
                                       "each change of a variable"),
                        llvm::cl::init(false)};

  StringRef getArgument() const final { return "test-talos-redundant-wakeups"; }
  StringRef getDescription() const final {
    return "print the bits that each combinational process has to wait for";
  }

  void runOnOperation() final {
    using talos::analysis::ActivationMemoryAnalysis;
    auto design = getOperation();
    talos::analysis::HandleDataflowAnalysis handles(design);
    talos::analysis::StorageAccessInventory inventory(design, handles);
    talos::analysis::RedundantWakeupAnalysis wakeups(design, handles, inventory,
                                                     observed);
    SmallVector<talos::sim::SimFuncOp> functions;
    for (auto function : design.getOps<talos::sim::SimFuncOp>())
      if (function.getEntryKind() == talos::sim::EntryKind::AlwaysComb ||
          function.getEntryKind() == talos::sim::EntryKind::AlwaysLatch ||
          function.getEntryKind() == talos::sim::EntryKind::Always ||
          function.getEntryKind() == talos::sim::EntryKind::Continuous)
        functions.push_back(function);
    wakeups.analyze(functions);
    for (auto function : functions) {
      llvm::errs() << "@" << function.getSymName() << ":";
      if (const auto *inputs = wakeups.getInputs(function))
        for (const auto &range : *inputs)
          llvm::errs() << (range.root & ActivationMemoryAnalysis::netRootTag
                               ? " net "
                               : " ")
                       << (range.root & ~ActivationMemoryAnalysis::netRootTag)
                       << "[" << range.low << "+" << range.width << "]";
      else
        llvm::errs() << " keep, " << wakeups.getReason(function);
      llvm::errs() << "\n";
    }
    markAllAnalysesPreserved();
  }
};

} // namespace

namespace talos {

void registerRedundantWakeupAnalysisTestPass() {
  PassRegistration<RedundantWakeupAnalysisTestPass>();
}

} // namespace talos
