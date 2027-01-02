//===- InterfacesTest.cpp - Unit tests for Talos op interfaces ------------===//

#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosDialect.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "talos/Interfaces/LogicTransferInterface.h"
#include "talos/Interfaces/SemanticASTInterface.h"
#include "talos/Interfaces/SuspensionInterfaces.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"

#include <gtest/gtest.h>

using namespace mlir;

namespace {

OwningOpRef<ModuleOp> parseModule(MLIRContext &context, StringRef source) {
  return parseSourceString<ModuleOp>(source, &context);
}

TEST(InterfacesTest, SuspensionAndWaitInterfaces) {
  MLIRContext context;
  context.loadDialect<talos::sim::TalosSimulationDialect,
                      talos::schedule::ScheduleDialect, arith::ArithDialect>();
  auto module = parseModule(context, R"mlir(
    simulation.design @d {
      simulation.scope.decl 0
      simulation.storage.decl 0 in 0 : i1 design
      simulation.code_unit.decl 1 in 0 initial hierarchy "p"
      simulation.func @p(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
                         %t: !simulation.time {simulation.capture_kind = 1 : i32})
          <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
        %r = simulation.context.storage %ctx[0] : !simulation.ref<i1>
        %c = simulation.control.enter 1
        %h = arith.constant 0 : i64
        simulation.suspend.delay %t to ^bb1
      ^bb1:
        simulation.suspend.edge_iff posedge %r iff %r to ^bb2
            : !simulation.ref<i1>, !simulation.ref<i1>
      ^bb2:
        simulation.suspend.clock_set %r conditions 0
            edges [1] indices [-1] site 1 to ^bb3 <{repeat_event}>
            : !simulation.ref<i1>
      ^bb3:
        simulation.control.boundary %c resume ^bb8 body ^bb4
      ^bb4:
        schedule.suspend.edge posedge %h to ^bb5 : i64
      ^bb5:
        schedule.suspend.edge_iff posedge %h iff %h to ^bb6 : i64, i64
      ^bb6:
        schedule.control.boundary %h resume ^bb8 body ^bb7
      ^bb7:
        simulation.return
      ^bb8:
        simulation.return
      }
    }
  )mlir");
  ASSERT_TRUE(module);

  int checked = 0;
  module->walk([&](Operation *op) {
    if (isa<talos::sim::SimSuspendDelayOp>(op)) {
      auto susp = dyn_cast<talos::SuspensionOpInterface>(op);
      auto wait = dyn_cast<talos::WaitOpInterface>(op);
      ASSERT_TRUE(susp);
      ASSERT_TRUE(wait);
      EXPECT_TRUE(susp.isTypedSuspension());
      EXPECT_TRUE(susp.isSuspensionTerminator());
      EXPECT_TRUE(susp.returnsToScheduler());
      EXPECT_EQ(wait.getWaitEntryCount(), 0u);
      ++checked;
    } else if (isa<talos::sim::SimSuspendEdgeIffOp>(op)) {
      auto susp = dyn_cast<talos::SuspensionOpInterface>(op);
      auto wait = dyn_cast<talos::WaitOpInterface>(op);
      ASSERT_TRUE(susp);
      ASSERT_TRUE(wait);
      EXPECT_TRUE(susp.isTypedSuspension());
      EXPECT_TRUE(susp.isSuspensionTerminator());
      EXPECT_TRUE(susp.returnsToScheduler());
      EXPECT_EQ(wait.getWaitEntryCount(), 2u);
      ++checked;
    } else if (isa<talos::sim::SimSuspendClockSetOp>(op)) {
      auto susp = dyn_cast<talos::SuspensionOpInterface>(op);
      auto wait = dyn_cast<talos::WaitOpInterface>(op);
      ASSERT_TRUE(susp);
      ASSERT_TRUE(wait);
      EXPECT_TRUE(susp.isTypedSuspension());
      EXPECT_FALSE(susp.isSuspensionTerminator());
      EXPECT_TRUE(susp.returnsToScheduler());
      EXPECT_EQ(wait.getWaitEntryCount(), 1u);
      ++checked;
    } else if (isa<talos::sim::SimControlBoundaryOp>(op)) {
      auto susp = dyn_cast<talos::SuspensionOpInterface>(op);
      ASSERT_TRUE(susp);
      EXPECT_FALSE(isa<talos::WaitOpInterface>(op));
      EXPECT_FALSE(susp.isTypedSuspension());
      EXPECT_FALSE(susp.isSuspensionTerminator());
      EXPECT_FALSE(susp.returnsToScheduler());
      ++checked;
    } else if (isa<talos::schedule::NativeSuspendEdgeOp>(op)) {
      auto susp = dyn_cast<talos::SuspensionOpInterface>(op);
      auto wait = dyn_cast<talos::WaitOpInterface>(op);
      ASSERT_TRUE(susp);
      ASSERT_TRUE(wait);
      EXPECT_TRUE(talos::sim::isSuspensionOp(op));
      EXPECT_FALSE(susp.isTypedSuspension());
      EXPECT_EQ(wait.getWaitEntryCount(), 1u);
      EXPECT_EQ(talos::schedule::getNativeWaitEntryCount(op), 1u);
      ++checked;
    } else if (isa<talos::schedule::NativeSuspendEdgeIffOp>(op)) {
      auto wait = dyn_cast<talos::WaitOpInterface>(op);
      ASSERT_TRUE(wait);
      EXPECT_EQ(wait.getWaitEntryCount(), 2u);
      ++checked;
    } else if (isa<talos::schedule::NativeControlBoundaryOp>(op)) {
      EXPECT_TRUE(isa<talos::SuspensionOpInterface>(op));
      EXPECT_TRUE(talos::sim::isSuspensionOp(op));
      EXPECT_FALSE(isa<talos::WaitOpInterface>(op));
      ++checked;
    }
  });
  EXPECT_EQ(checked, 7);
}

TEST(InterfacesTest, LogicTransferInterface) {
  MLIRContext context;
  context.loadDialect<talos::sim::TalosSimulationDialect>();
  auto module = parseModule(context, R"mlir(
    simulation.design @d {
      simulation.scope.decl 0
      simulation.code_unit.decl 1 in 0 function hierarchy "f"
      simulation.func @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
                         %a: !simulation.logic<4> {simulation.capture_kind = 1 : i32},
                         %b: !simulation.logic<4> {simulation.capture_kind = 1 : i32},
                         %bit: !simulation.logic<1> {simulation.capture_kind = 1 : i32},
                         %amt: !simulation.logic<4> {simulation.capture_kind = 1 : i32})
          <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
        %0 = simulation.logic.unary bit_not %a : (!simulation.logic<4>) -> !simulation.logic<4>
        %1 = simulation.logic.unary logical_not %bit : (!simulation.logic<1>) -> !simulation.logic<1>
        %2 = simulation.logic.unary negate %a : (!simulation.logic<4>) -> !simulation.logic<4>
        %3 = simulation.logic.binary and %a, %b : !simulation.logic<4>
        %4 = simulation.logic.binary udiv %a, %b : !simulation.logic<4>
        %5 = simulation.logic.reduction or %a : !simulation.logic<4> -> !simulation.logic<1>
        %6 = simulation.logic.shift left %a by %amt : (!simulation.logic<4>, !simulation.logic<4>) -> !simulation.logic<4>
        %7 = simulation.logic.compare eq %a, %b : (!simulation.logic<4>, !simulation.logic<4>) -> !simulation.logic<1>
        %8 = simulation.logic.logical and %a, %b : (!simulation.logic<4>, !simulation.logic<4>) -> !simulation.logic<1>
        %9 = simulation.logic.unary plus %a : (!simulation.logic<4>) -> !simulation.logic<4>
        simulation.return
      }
    }
  )mlir");
  ASSERT_TRUE(module);

  SmallVector<talos::LogicTransferOpInterface> ops;
  module->walk(
      [&](talos::LogicTransferOpInterface iface) { ops.push_back(iface); });
  ASSERT_EQ(ops.size(), 10u);

  // bit_not
  EXPECT_TRUE(ops[0].isBitwiseLogic());
  EXPECT_TRUE(ops[0].isKnownPreserving());
  // 1-bit logical_not acts bitwise
  EXPECT_TRUE(ops[1].isBitwiseLogic());
  EXPECT_TRUE(ops[1].isKnownPreserving());
  // negate
  EXPECT_FALSE(ops[2].isBitwiseLogic());
  EXPECT_TRUE(ops[2].isKnownPreserving());
  // bitwise and
  EXPECT_TRUE(ops[3].isBitwiseLogic());
  EXPECT_TRUE(ops[3].isKnownPreserving());
  // udiv: division by zero yields X
  EXPECT_FALSE(ops[4].isBitwiseLogic());
  EXPECT_FALSE(ops[4].isKnownPreserving());
  // reduction
  EXPECT_TRUE(ops[5].isReductionLogic());
  EXPECT_TRUE(ops[5].isKnownPreserving());
  // shift
  EXPECT_TRUE(ops[6].isShiftLogic());
  EXPECT_TRUE(ops[6].isKnownPreserving());
  // compare
  EXPECT_TRUE(ops[7].isComparisonLogic());
  EXPECT_TRUE(ops[7].isKnownPreserving());
  // logical
  EXPECT_FALSE(ops[8].isBitwiseLogic());
  EXPECT_TRUE(ops[8].isKnownPreserving());
  // unary plus acts bitwise
  EXPECT_TRUE(ops[9].isBitwiseLogic());
  EXPECT_TRUE(ops[9].isKnownPreserving());
}

TEST(InterfacesTest, SemanticASTInterface) {
  MLIRContext context;
  context.loadDialect<talos::ir::TalosDialect>();
  auto module = parseModule(context, R"mlir(
    module {
      talos.sv.expression.integer_literal <{
        constant_value = "32'd1",
        node_id = 42 : i64,
        semantic_type = !talos.real
      }> {
      }
      talos.sv.timing.delay <{
        node_id = 43 : i64
      }> {
      }
    }
  )mlir");
  ASSERT_TRUE(module);

  SmallVector<talos::SemanticASTOpInterface> ops;
  module->walk([&](talos::SemanticASTOpInterface ast) { ops.push_back(ast); });
  ASSERT_EQ(ops.size(), 2u);
  EXPECT_EQ(ops[0].getASTNodeId(), 42);
  EXPECT_TRUE(ops[0].isExpressionASTNode());
  EXPECT_FALSE(ops[0].isDeclarativeASTNode());
  EXPECT_FALSE(ops[0].isTimingASTNode());
  EXPECT_FALSE(ops[0].isInvalidSemanticNode());

  EXPECT_EQ(ops[1].getASTNodeId(), 43);
  EXPECT_FALSE(ops[1].isExpressionASTNode());
  EXPECT_TRUE(ops[1].isTimingASTNode());
}

TEST(InterfacesTest, ScheduleAttrInterfaces) {
  MLIRContext context;
  context.loadDialect<talos::sim::TalosSimulationDialect,
                      talos::schedule::ScheduleDialect>();
  auto cont = talos::schedule::ContinuationSiteAttr::get(&context, 7u);
  auto timing = talos::schedule::TimingSiteAttr::get(
      &context, 11u, talos::schedule::ComputeTimingKind::Calendar);
  auto nba = talos::schedule::NBASiteAttr::get(
      &context, 13u, 0u, talos::schedule::ComputeNBAStorageKind::FixedSlot,
      timing);
  auto event = talos::schedule::EventSiteAttr::get(&context, 17u, 0u, timing);
  EXPECT_TRUE(isa<talos::LateInlineMetadataAttrInterface>(cont));
  EXPECT_TRUE(isa<talos::LateInlineMetadataAttrInterface>(timing));
  EXPECT_TRUE(isa<talos::LateInlineMetadataAttrInterface>(nba));
  EXPECT_TRUE(isa<talos::LateInlineMetadataAttrInterface>(event));
  EXPECT_EQ(cast<talos::ContinuationSiteAttrInterface>(cont).getId(), 7u);
  EXPECT_EQ(cast<talos::TimingSiteAttrInterface>(timing).getId(), 11u);
  EXPECT_EQ(cast<talos::NBASiteAttrInterface>(nba).getId(), 13u);
  EXPECT_EQ(cast<talos::EventSiteAttrInterface>(event).getId(), 17u);
}

} // namespace
