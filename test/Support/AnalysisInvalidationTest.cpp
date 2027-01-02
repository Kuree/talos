//===- AnalysisInvalidationTest.cpp - AnalysisManager invalidation tests --===//

#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/ClockedGuardArmAnalysis.h"
#include "talos/Analysis/DemandedBitAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/LogicBitAnalysis.h"
#include "talos/Analysis/ManagedCollectionAnalysis.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Analysis/ThreadObservationAnalysis.h"
#include "talos/Analysis/WaitStabilityAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Parser/Parser.h"
#include "mlir/Pass/AnalysisManager.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Pass/PassManager.h"

#include <gtest/gtest.h>

using namespace mlir;
using namespace talos;

namespace {

static constexpr const char *kDesignIR = R"mlir(
module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.class.decl @Base id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.code_unit.decl 1 in 0 function hierarchy "f"
    simulation.func @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      simulation.return
    }
  }
}
)mlir";

class AnalysisCounter final : public PassInstrumentation {
public:
  void runBeforeAnalysis(StringRef, TypeID id, Operation *) override {
    if (id == TypeID::get<analysis::ClassDispatchAnalysis>())
      ++dispatchRuns;
    else if (id == TypeID::get<analysis::WaitStabilityAnalysis>())
      ++waitRuns;
  }

  unsigned dispatchRuns = 0;
  unsigned waitRuns = 0;
};

class RecordDispatchPass final
    : public PassWrapper<RecordDispatchPass, OperationPass<sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(RecordDispatchPass)
  explicit RecordDispatchPass(bool preserve) : preserve(preserve) {}
  void runOnOperation() override {
    (void)getAnalysis<analysis::ClassDispatchAnalysis>();
    if (preserve)
      markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }

private:
  bool preserve;
};

class RecordWaitStabilityPass final
    : public PassWrapper<RecordWaitStabilityPass,
                         OperationPass<sim::SimDesignOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(RecordWaitStabilityPass)
  RecordWaitStabilityPass(bool preserveWait, bool preserveDispatch)
      : preserveWait(preserveWait), preserveDispatch(preserveDispatch) {}
  void runOnOperation() override {
    (void)getAnalysis<analysis::WaitStabilityAnalysis>();
    (void)getAnalysis<analysis::ClassDispatchAnalysis>();
    if (preserveWait)
      markAnalysesPreserved<analysis::WaitStabilityAnalysis>();
    if (preserveDispatch)
      markAnalysesPreserved<analysis::ClassDispatchAnalysis>();
  }

private:
  bool preserveWait;
  bool preserveDispatch;
};

TEST(AnalysisInvalidationTest, PreservedClassDispatchIsReusedAcrossPasses) {
  DialectRegistry registry;
  registry
      .insert<arith::ArithDialect, cf::ControlFlowDialect, LLVM::LLVMDialect,
              sim::TalosSimulationDialect, schedule::ScheduleDialect>();
  MLIRContext context(registry);
  OwningOpRef<ModuleOp> module =
      parseSourceString<ModuleOp>(kDesignIR, &context);
  ASSERT_TRUE(module);

  PassManager pm(&context);
  auto counter = std::make_unique<AnalysisCounter>();
  AnalysisCounter *counterPtr = counter.get();
  pm.addInstrumentation(std::move(counter));
  auto &designPM = pm.nest<sim::SimDesignOp>();
  designPM.addPass(std::make_unique<RecordDispatchPass>(/*preserve=*/true));
  designPM.addPass(std::make_unique<RecordDispatchPass>(/*preserve=*/false));
  designPM.addPass(std::make_unique<RecordDispatchPass>(/*preserve=*/false));
  ASSERT_TRUE(succeeded(pm.run(*module)));
  // Pass 1 computes and preserves; Pass 2 reuses and invalidates; Pass 3
  // recomputes.
  EXPECT_EQ(counterPtr->dispatchRuns, 2u);
}

TEST(AnalysisInvalidationTest, WaitStabilityReusesAndDependsOnClassDispatch) {
  DialectRegistry registry;
  registry
      .insert<arith::ArithDialect, cf::ControlFlowDialect, LLVM::LLVMDialect,
              sim::TalosSimulationDialect, schedule::ScheduleDialect>();
  MLIRContext context(registry);
  OwningOpRef<ModuleOp> module =
      parseSourceString<ModuleOp>(kDesignIR, &context);
  ASSERT_TRUE(module);

  PassManager pm(&context);
  auto counter = std::make_unique<AnalysisCounter>();
  AnalysisCounter *counterPtr = counter.get();
  pm.addInstrumentation(std::move(counter));
  auto &designPM = pm.nest<sim::SimDesignOp>();
  designPM.addPass(std::make_unique<RecordDispatchPass>(/*preserve=*/true));
  // Preserve WaitStabilityAnalysis alone while invalidating
  // ClassDispatchAnalysis: WaitStabilityAnalysis::isInvalidated must
  // invalidate it because it depends on ClassDispatchAnalysis.
  designPM.addPass(std::make_unique<RecordWaitStabilityPass>(
      /*preserveWait=*/true, /*preserveDispatch=*/false));
  designPM.addPass(std::make_unique<RecordWaitStabilityPass>(
      /*preserveWait=*/false, /*preserveDispatch=*/false));
  ASSERT_TRUE(succeeded(pm.run(*module)));
  EXPECT_EQ(counterPtr->dispatchRuns, 2u);
  EXPECT_EQ(counterPtr->waitRuns, 2u);
}

TEST(AnalysisInvalidationTest, CoreAnalysesImplementIsInvalidated) {
  DialectRegistry registry;
  registry
      .insert<arith::ArithDialect, cf::ControlFlowDialect, LLVM::LLVMDialect,
              sim::TalosSimulationDialect, schedule::ScheduleDialect>();
  MLIRContext context(registry);
  OwningOpRef<ModuleOp> module =
      parseSourceString<ModuleOp>(kDesignIR, &context);
  ASSERT_TRUE(module);
  auto design = *module->getOps<sim::SimDesignOp>().begin();
  auto fn = *design.getOps<sim::SimFuncOp>().begin();

  AnalysisManager::PreservedAnalyses none;
  auto preserved = [](auto tag) {
    AnalysisManager::PreservedAnalyses pa;
    pa.preserve<decltype(tag)>();
    return pa;
  };

  analysis::ClassDispatchAnalysis dispatch(design);
  EXPECT_TRUE(dispatch.isInvalidated(none));
  EXPECT_FALSE(dispatch.isInvalidated(preserved(dispatch)));

  analysis::SimulationEffectAnalysis effects(design);
  EXPECT_TRUE(effects.isInvalidated(none));
  EXPECT_FALSE(effects.isInvalidated(preserved(effects)));

  analysis::ManagedCollectionAnalysis gc(design);
  EXPECT_TRUE(gc.isInvalidated(none));
  EXPECT_FALSE(gc.isInvalidated(preserved(gc)));

  analysis::ThreadObservationAnalysis threadObs(design);
  EXPECT_TRUE(threadObs.isInvalidated(none));
  EXPECT_FALSE(threadObs.isInvalidated(preserved(threadObs)));

  analysis::NBAMergeSafety nba(design);
  EXPECT_TRUE(nba.isInvalidated(none));
  EXPECT_FALSE(nba.isInvalidated(preserved(nba)));

  analysis::NetConnectivityAnalysis netConn(design);
  EXPECT_TRUE(netConn.isInvalidated(none));
  EXPECT_FALSE(netConn.isInvalidated(preserved(netConn)));

  analysis::HandleDataflowAnalysis handles(design);
  EXPECT_TRUE(handles.isInvalidated(none));
  EXPECT_FALSE(handles.isInvalidated(preserved(handles)));

  analysis::DemandedBitAnalysis demanded(fn);
  EXPECT_TRUE(demanded.isInvalidated(none));
  EXPECT_FALSE(demanded.isInvalidated(preserved(demanded)));

  LogicBitAnalysis logicBits(fn);
  EXPECT_TRUE(logicBits.isInvalidated(none));
  EXPECT_FALSE(logicBits.isInvalidated(preserved(logicBits)));

  analysis::WaitStabilityAnalysis waitStability(design);
  AnalysisManager::PreservedAnalyses waitOnly;
  waitOnly.preserve<analysis::WaitStabilityAnalysis>();
  EXPECT_TRUE(waitStability.isInvalidated(waitOnly));
  waitOnly.preserve<analysis::ClassDispatchAnalysis>();
  EXPECT_FALSE(waitStability.isInvalidated(waitOnly));
}

} // namespace
