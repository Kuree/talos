//===- NativeGCCollectionsTest.cpp - GC collection pass analysis effects --===//
//
// ThinNativeGCCollectionsPass and LowerNativeGCCollectionsPass rewrite CFG
// blocks when removing or lowering schedule.gc.collect operations, so they must
// invalidate cached analyses whenever they mutate the module and preserve them
// only when the module is unchanged.
//
//===----------------------------------------------------------------------===//

#include "talos/Dialect/Runtime/RuntimeDialect.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassManager.h"

#include "gtest/gtest.h"

using namespace mlir;

namespace {

struct SentinelAnalysis {
  explicit SentinelAnalysis(Operation *) {}
};

struct PopulateSentinelPass final
    : PassWrapper<PopulateSentinelPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(PopulateSentinelPass)
  void runOnOperation() override {
    (void)getAnalysis<SentinelAnalysis>();
    markAllAnalysesPreserved();
  }
};

struct CheckSentinelPass final
    : PassWrapper<CheckSentinelPass, OperationPass<ModuleOp>> {
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(CheckSentinelPass)
  explicit CheckSentinelPass(bool *preservedOut) : preserved(preservedOut) {}
  void runOnOperation() override {
    *preserved = getCachedAnalysis<SentinelAnalysis>().has_value();
    markAllAnalysesPreserved();
  }
  bool *preserved;
};

bool runAndCheckPreservation(StringRef ir, std::unique_ptr<Pass> passToTest) {
  MLIRContext context;
  context.loadDialect<arith::ArithDialect, cf::ControlFlowDialect,
                      LLVM::LLVMDialect, talos::runtime::TalosRuntimeDialect,
                      talos::schedule::ScheduleDialect>();
  OwningOpRef<ModuleOp> module = parseSourceString<ModuleOp>(ir, &context);
  EXPECT_TRUE(module);
  if (!module)
    return false;
  bool preserved = false;
  PassManager pm(&context);
  pm.addPass(std::make_unique<PopulateSentinelPass>());
  pm.addPass(std::move(passToTest));
  pm.addPass(std::make_unique<CheckSentinelPass>(&preserved));
  EXPECT_TRUE(succeeded(pm.run(*module)));
  return preserved;
}

TEST(NativeGCCollectionsTest, InvalidatesAnalysesWhenMutatingCFG) {
  static constexpr StringRef kMutatingIR = R"mlir(
module {
  llvm.func @loop(%ctx: !llvm.ptr, %rise0: i1, %rise1: i1) -> i32 {
    %ok = arith.constant 0 : i32
    %s0 = schedule.gc.collect %ctx if %rise0 <{periodic_clock = 0 : i32, period = 10 : i64, posedge}> : !llvm.ptr
    %c0 = arith.cmpi eq, %s0, %ok : i32
    cf.cond_br %c0, ^rise1, ^fail(%s0 : i32)
  ^rise1:
    %s1 = schedule.gc.collect %ctx if %rise1 <{periodic_clock = 1 : i32, period = 6 : i64, posedge}> : !llvm.ptr
    %c1 = arith.cmpi eq, %s1, %ok : i32
    cf.cond_br %c1, ^done, ^fail(%s1 : i32)
  ^done:
    llvm.return %ok : i32
  ^fail(%status: i32):
    llvm.return %status : i32
  }
}
)mlir";

  EXPECT_FALSE(runAndCheckPreservation(
      kMutatingIR, talos::createThinNativeGCCollectionsPass()));
  EXPECT_FALSE(runAndCheckPreservation(
      kMutatingIR, talos::createLowerNativeGCCollectionsPass()));
}

TEST(NativeGCCollectionsTest, PreservesAnalysesWhenUnchanged) {
  static constexpr StringRef kNoopIR = R"mlir(
module {
  llvm.func @plain(%ctx: !llvm.ptr) -> i32 {
    %ok = arith.constant 0 : i32
    llvm.return %ok : i32
  }
}
)mlir";

  EXPECT_TRUE(runAndCheckPreservation(
      kNoopIR, talos::createThinNativeGCCollectionsPass()));
  EXPECT_TRUE(runAndCheckPreservation(
      kNoopIR, talos::createLowerNativeGCCollectionsPass()));
}

} // namespace
