//===- SimulationAnalysisTest.cpp - Unit tests for reference helpers ------===//

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Parser/Parser.h"

#include <gtest/gtest.h>

using namespace mlir;
using namespace talos;

namespace {

static constexpr const char *kRefHelpersIR = R"mlir(
module {
  simulation.design @refs {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 function hierarchy "f"
    simulation.func @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
                       %cond: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %c0 = arith.constant 0 : i32
      %alloc = simulation.ref.alloc %c0 : i32 -> !simulation.ref<i32>
      %slice = simulation.ref.extract %alloc from 0 : !simulation.ref<i32> -> !simulation.ref<i8>
      %argView = simulation.argument_ref.from_ref %slice : !simulation.ref<i8> -> !simulation.argument_ref<i8>
      %design = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %sel = arith.select %cond, %alloc, %design : !simulation.ref<i32>
      cf.cond_br %cond, ^left(%alloc : !simulation.ref<i32>), ^right(%design : !simulation.ref<i32>)
    ^left(%l: !simulation.ref<i32>):
      cf.br ^join(%l : !simulation.ref<i32>)
    ^right(%r: !simulation.ref<i32>):
      cf.br ^join(%r : !simulation.ref<i32>)
    ^join(%merged: !simulation.ref<i32>):
      simulation.return
    }
  }
}
)mlir";

TEST(SimulationAnalysisTest, LocalAllocationAndReferenceSources) {
  DialectRegistry registry;
  registry.insert<arith::ArithDialect, cf::ControlFlowDialect,
                  sim::TalosSimulationDialect, schedule::ScheduleDialect>();
  MLIRContext context(registry);
  OwningOpRef<ModuleOp> module =
      parseSourceString<ModuleOp>(kRefHelpersIR, &context);
  ASSERT_TRUE(module);

  auto design = *module->getOps<sim::SimDesignOp>().begin();
  auto fn = *design.getOps<sim::SimFuncOp>().begin();
  Block &entry = fn.getBody().front();
  auto alloc = *entry.getOps<sim::SimRefAllocOp>().begin();
  auto slice = *entry.getOps<sim::SimRefExtractOp>().begin();
  auto argView = *entry.getOps<sim::SimArgumentRefFromRefOp>().begin();
  auto designStorage = *entry.getOps<sim::SimContextStorageOp>().begin();
  auto sel = *entry.getOps<arith::SelectOp>().begin();

  EXPECT_EQ(analysis::stripReferenceViews(slice.getResult()),
            alloc.getResult());
  EXPECT_EQ(analysis::getLocalAllocation(slice.getResult()),
            alloc.getOperation());
  EXPECT_TRUE(analysis::isLocalAllocationReference(slice.getResult()));
  EXPECT_FALSE(
      analysis::isLocalAllocationReference(argView.getResult(),
                                           /*includeArgumentViews=*/false));
  EXPECT_TRUE(
      analysis::isLocalAllocationReference(argView.getResult(),
                                           /*includeArgumentViews=*/true));
  EXPECT_FALSE(analysis::isLocalAllocationReference(designStorage.getResult()));
  EXPECT_FALSE(analysis::isLocalAllocationReference(sel.getResult()));

  Block &joinBlock = fn.getBody().back();
  Value merged = joinBlock.getArgument(0);
  llvm::SetVector<Value> sources =
      analysis::collectReferenceSources(merged, /*stripRefProjections=*/true);
  EXPECT_EQ(sources.size(), 2u);
  EXPECT_TRUE(sources.contains(alloc.getResult()));
  EXPECT_TRUE(sources.contains(designStorage.getResult()));
}

} // namespace
