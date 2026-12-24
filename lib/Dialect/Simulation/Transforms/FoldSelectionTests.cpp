//===- FoldSelectionTests.cpp - Decide bounds tests of part-selects -------===//
//
// A write to or read of a part-select tests its index, because bits outside of
// the selected value must not be accessed (IEEE 1800-2023 11.5.1). In
// `for (int i = 0; i < 4; ++i) y[i * 8 +: 8] = ...` the loop bounds decide the
// test. The path it guards loads the bits next to the selection from the
// variable that is written. While that path exists, the process counts as one
// that reads its own output, which keeps port connections from sharing its
// inputs. So the test is folded before the ports are connected, not only when
// the loop is unrolled.
//
//===----------------------------------------------------------------------===//

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/Utils/InferIntRangeCommon.h"
#include "talos/Analysis/NativeWordAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMFOLDSELECTIONTESTSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
class TalosSimFoldSelectionTestsPass final
    : public impl::TalosSimFoldSelectionTestsPassBase<
          TalosSimFoldSelectionTestsPass> {
public:
  void runOnOperation() override {
    sim::SimFuncOp function = getOperation();
    if (function.isExternal())
      return;
    llvm::SmallSetVector<arith::CmpIOp, 8> tests;
    function.walk([&](Operation *op) {
      Value index;
      if (auto extract = dyn_cast<sim::SimRefDynExtractOp>(op))
        index = extract.getLowBit();
      else if (auto extract = dyn_cast<sim::SimDriverDynExtractOp>(op))
        index = extract.getLowBit();
      if (!index || matchPattern(index, m_Constant()))
        return;
      for (Operation *user : index.getUsers())
        if (auto test = dyn_cast<arith::CmpIOp>(user))
          if (matchPattern(test.getLhs(), m_Constant()) ||
              matchPattern(test.getRhs(), m_Constant()))
            tests.insert(test);
    });
    if (tests.empty())
      return;

    analysis::NativeWordRangeAnalysis ranges(function);
    // Decide every test before the IR changes.
    SmallVector<std::pair<arith::CmpIOp, bool>> decided;
    for (arith::CmpIOp test : tests) {
      std::optional<ConstantIntRanges> lhs =
          ranges.getRange(test, test.getLhs());
      std::optional<ConstantIntRanges> rhs =
          ranges.getRange(test, test.getRhs());
      if (!lhs || !rhs)
        continue;
      auto predicate = static_cast<intrange::CmpPredicate>(test.getPredicate());
      if (std::optional<bool> result =
              intrange::evaluatePred(predicate, *lhs, *rhs))
        decided.push_back({test, *result});
    }
    for (auto [test, result] : decided) {
      OpBuilder builder(test);
      Value constant = arith::ConstantOp::create(
          builder, test.getLoc(), builder.getBoolAttr(result));
      test.replaceAllUsesWith(constant);
      test.erase();
    }
  }
};
} // namespace
} // namespace talos
