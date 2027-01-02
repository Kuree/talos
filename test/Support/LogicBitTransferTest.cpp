//===- LogicBitTransferTest.cpp - Unit tests for LogicBitTransfer ---------===//

#include "talos/Analysis/LogicBitTransfer.h"
#include "talos/Analysis/StateDomainAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/MLIRContext.h"
#include "mlir/Parser/Parser.h"

#include <gtest/gtest.h>

using namespace mlir;
using namespace talos;
using namespace talos::analysis::bits;

namespace {

TEST(LogicBitTransferTest, ForwardExtractInsertConcatReplicate) {
  APInt value(8, 0b10110100);
  auto extracted = transferExtractBits(value, 2, 4);
  ASSERT_TRUE(extracted.has_value());
  EXPECT_EQ(*extracted, APInt(4, 0b1101));
  EXPECT_FALSE(transferExtractBits(value, 6, 4).has_value());

  auto inserted = transferInsertBits(value, APInt(3, 0b010), 1);
  ASSERT_TRUE(inserted.has_value());
  EXPECT_EQ(*inserted, APInt(8, 0b10110100));
  auto inserted2 = transferInsertBits(value, APInt(3, 0b111), 1);
  ASSERT_TRUE(inserted2.has_value());
  EXPECT_EQ(*inserted2, APInt(8, 0b10111110));
  EXPECT_FALSE(transferInsertBits(value, APInt(3, 0b111), 6).has_value());

  SmallVector<APInt> parts = {APInt(3, 0b101), APInt(5, 0b00110)};
  auto concat = transferConcatBits(parts, 8);
  ASSERT_TRUE(concat.has_value());
  EXPECT_EQ(*concat, APInt(8, 0b10100110));
  EXPECT_FALSE(transferConcatBits(parts, 7).has_value());
  EXPECT_FALSE(transferConcatBits(parts, 9).has_value());

  auto rep = transferReplicateBits(APInt(2, 0b10), 6);
  ASSERT_TRUE(rep.has_value());
  EXPECT_EQ(*rep, APInt(6, 0b101010));
  EXPECT_FALSE(transferReplicateBits(APInt(2, 0b10), 5).has_value());
}

TEST(LogicBitTransferTest, ForwardResizeAndShift) {
  APInt neg(4, 0b1001);
  APInt pos(4, 0b0101);
  EXPECT_EQ(transferResizeMask(neg, 2, /*isSigned=*/true, false),
            APInt(2, 0b01));
  EXPECT_EQ(transferResizeMask(neg, 6, /*isSigned=*/true, false),
            APInt(6, 0b111001));
  EXPECT_EQ(transferResizeMask(pos, 6, /*isSigned=*/true, true),
            APInt(6, 0b000101));
  EXPECT_EQ(transferResizeMask(neg, 6, /*isSigned=*/false, false),
            APInt(6, 0b001001));
  EXPECT_EQ(transferResizeMask(neg, 6, /*isSigned=*/false, true),
            APInt(6, 0b111001));

  // Left/right shifts with vacatedFill=false (mayUnknown) vs true (mayKnown).
  EXPECT_EQ(transferShiftMask(neg, 2, sim::ShiftKind::Left, false),
            APInt(4, 0b0100));
  EXPECT_EQ(transferShiftMask(neg, 2, sim::ShiftKind::Left, true),
            APInt(4, 0b0111));
  EXPECT_EQ(transferShiftMask(neg, 2, sim::ShiftKind::Right, false),
            APInt(4, 0b0010));
  EXPECT_EQ(transferShiftMask(neg, 2, sim::ShiftKind::Right, true),
            APInt(4, 0b1110));
  EXPECT_EQ(transferShiftMask(neg, 2, sim::ShiftKind::RightArith, false),
            APInt(4, 0b1110));
  EXPECT_EQ(transferShiftMask(neg, 8, sim::ShiftKind::RightArith, false),
            APInt(4, 0b1111));
  EXPECT_EQ(transferShiftMask(pos, 8, sim::ShiftKind::RightArith, true),
            APInt(4, 0b0000));
}

TEST(LogicBitTransferTest, BackwardDemandRouting) {
  auto ext = demandExtractBits(APInt(3, 0b101), 8, 2);
  ASSERT_TRUE(ext.has_value());
  EXPECT_EQ(*ext, APInt(8, 0b00010100));
  EXPECT_FALSE(demandExtractBits(APInt(3, 0b101), 8, 6).has_value());

  EXPECT_EQ(demandResizeBits(APInt(8, 0b01000010), 4, /*isSigned=*/false),
            APInt(4, 0b0010));
  EXPECT_EQ(demandResizeBits(APInt(8, 0b01000010), 4, /*isSigned=*/true),
            APInt(4, 0b1010));

  EXPECT_EQ(demandRightShiftBits(APInt(6, 0b001001), 2, /*isArith=*/false),
            APInt(6, 0b100100));
  EXPECT_EQ(demandRightShiftBits(APInt(6, 0b010001), 2, /*isArith=*/true),
            APInt(6, 0b100100));
  EXPECT_EQ(demandRightShiftBits(APInt(6, 0b000001), 99, /*isArith=*/true),
            APInt(6, 0b100000));
  EXPECT_EQ(demandRightShiftBits(APInt(6, 0b000001), 99, /*isArith=*/false),
            APInt(6, 0b000000));

  SmallVector<unsigned> widths = {3, 5};
  auto concat = demandConcatBits(APInt(8, 0b10100110), widths);
  ASSERT_TRUE(concat.has_value());
  ASSERT_EQ(concat->size(), 2u);
  EXPECT_EQ((*concat)[0], APInt(3, 0b101));
  EXPECT_EQ((*concat)[1], APInt(5, 0b00110));
  SmallVector<unsigned> zeroWidths = {0, 8};
  EXPECT_FALSE(demandConcatBits(APInt(8, 0b10100110), zeroWidths).has_value());

  auto ins = demandInsertBits(APInt(8, 0b11110011), 3, 2);
  ASSERT_TRUE(ins.has_value());
  EXPECT_EQ(ins->first, APInt(8, 0b11100011));
  EXPECT_EQ(ins->second, APInt(3, 0b100));
  EXPECT_FALSE(demandInsertBits(APInt(8, 0b11110011), 0, 2).has_value());
}

TEST(LogicBitTransferTest, PowerOpStateDomainTransfer) {
  MLIRContext context;
  context.loadDialect<sim::TalosSimulationDialect, arith::ArithDialect>();
  auto module = parseSourceString<ModuleOp>(R"mlir(
    simulation.design @pow {
      simulation.scope.decl 0
      simulation.code_unit.decl 1 in 0 function hierarchy "f"
      simulation.func @f(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
          <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
        %a = simulation.logic.constant 2 : i8, 0 : i8 : !simulation.logic<8>
        %b = simulation.logic.constant 3 : i4, 0 : i4 : !simulation.logic<4>
        %p = simulation.logic.power %a, %b : (!simulation.logic<8>, !simulation.logic<4>) -> !simulation.logic<8>
        %x = simulation.logic.constant 0 : i4, 1 : i4 : !simulation.logic<4>
        %px = simulation.logic.power %a, %x : (!simulation.logic<8>, !simulation.logic<4>) -> !simulation.logic<8>
        simulation.return
      }
    }
  )mlir",
                                            &context);
  ASSERT_TRUE(module);
  sim::SimDesignOp design = *module->getOps<sim::SimDesignOp>().begin();
  auto analysis = StateDomainAnalysis::compute(design, /*guarded=*/false);
  ASSERT_TRUE(succeeded(analysis));
  SmallVector<sim::SimLogicPowerOp> powers;
  design.walk([&](sim::SimLogicPowerOp op) { powers.push_back(op); });
  ASSERT_EQ(powers.size(), 2u);
  EXPECT_EQ(analysis->get(powers[0].getResult()).domain, StateDomain::TwoState);
  EXPECT_EQ(analysis->get(powers[1].getResult()).domain,
            StateDomain::MayFourState);
}

} // namespace
