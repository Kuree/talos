//===- FallbackReportTest.cpp - Explain remarks are scoped per context ----===//
//
// --explain-scheduler deduplicates repeated findings within a single
// compilation context, without suppressing remarks in later independent
// MLIRContext instances in the same process.
//
//===----------------------------------------------------------------------===//

#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/IR/OwningOpRef.h"

#include "gtest/gtest.h"

using namespace mlir;

namespace {

TEST(FallbackReportTest, ExplainStateIsScopedToMLIRContext) {
  auto emitTwiceInFreshContext = []() -> std::string {
    MLIRContext context;
    context.loadDialect<talos::native::NativeDialect>();
    OwningOpRef<ModuleOp> module = ModuleOp::create(UnknownLoc::get(&context));
    talos::native::mark<talos::native::ExplainScheduler>(*module);
    talos::native::FallbackRecord record{
        "aot-disabled", "no-clock-process", {}, std::nullopt, std::nullopt, {}};
    testing::internal::CaptureStderr();
    talos::native::reportFallback(*module, record);
    talos::native::reportFallback(*module, record);
    return testing::internal::GetCapturedStderr();
  };

  std::string first = emitTwiceInFreshContext();
  std::string second = emitTwiceInFreshContext();
  EXPECT_NE(first.find("no process of the design is a clock"),
            std::string::npos);
  // Second context must emit the remark independently, and each context must
  // emit it only once.
  EXPECT_EQ(first, second);
  EXPECT_EQ(first.find("remark:", first.find("remark:") + 1),
            std::string::npos);
}

} // namespace
