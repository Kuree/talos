#include "talos/Analysis/DemandedBitAnalysis.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/SparseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/LogicBitTransfer.h"
#include "talos/Analysis/UnknownBitGeometry.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Interfaces/LogicTransferInterface.h"
using namespace mlir;
namespace talos::analysis {
namespace {
unsigned bitWidth(Value value) {
  auto width = sim::getPackedWidth(value.getType());
  return width && *width <= 4096 ? *width : 1;
}
struct Demand {
  std::optional<APInt> bits;
  bool operator==(const Demand &rhs) const { return bits == rhs.bits; }
  static Demand join(const Demand &lhs, const Demand &rhs) {
    if (!lhs.bits)
      return rhs;
    if (!rhs.bits)
      return lhs;
    return {{*lhs.bits | *rhs.bits}};
  }
  static Demand meet(const Demand &lhs, const Demand &rhs) {
    return join(lhs, rhs);
  }
  void print(raw_ostream &os) const {
    if (bits)
      os << *bits;
    else
      os << "bottom";
  }
};
using DemandLattice = dataflow::Lattice<Demand>;
class SparseDemand final
    : public dataflow::SparseBackwardDataFlowAnalysis<DemandLattice> {
public:
  using SparseBackwardDataFlowAnalysis::SparseBackwardDataFlowAnalysis;
  LogicalResult initialize(Operation *top) override {
    // With a callable as the analysis root, its callers are outside the
    // solver's scope. Treat every returned bit as observable, including for
    // private functions. DeadCodeAnalysis discovers callable predecessors
    // through symbol tables, which are outside this function-local analysis.
    if (auto callable = dyn_cast<CallableOpInterface>(top))
      if (Region *region = callable.getCallableRegion())
        for (Block &block : *region) {
          Operation *terminator = block.getTerminator();
          if (terminator->hasTrait<OpTrait::ReturnLike>())
            for (Value operand : terminator->getOperands())
              setToExitState(getLatticeElement(operand));
        }
    return SparseBackwardDataFlowAnalysis::initialize(top);
  }
  LogicalResult
  visitOperation(Operation *op, ArrayRef<DemandLattice *> operands,
                 ArrayRef<const DemandLattice *> results) override {
    auto full = [&] {
      for (auto *state : operands)
        setToExitState(state);
      return success();
    };
    if (!isMemoryEffectFree(op) || op->getNumRegions())
      return full();
    // Only explicit bitwise operations have a partial demand transfer. All
    // other users conservatively retain their full four-state semantics.
    bool supported = isa<
        sim::SimLogicExtractOp, sim::SimLogicConcatOp, sim::SimLogicInsertOp,
        sim::SimLogicResizeOp, sim::SimLogicFromBitsOp, sim::SimLogicToBitsOp,
        sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp,
        sim::SimLogicShiftOp, arith::TruncIOp, arith::ExtUIOp, arith::ExtSIOp,
        arith::ShRUIOp, arith::ShRSIOp, SelectLikeOpInterface>(op);
    if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(op))
      supported = isa<sim::PackedArrayType, sim::PackedStructType>(
          extract.getInput().getType());
    if (auto transfer = dyn_cast<LogicTransferOpInterface>(op);
        transfer && transfer.isBitwiseLogic())
      supported = true;
    if (!supported || results.size() != 1)
      return full();
    if (!results.front()->getValue().bits)
      return success();
    const APInt &mask = *results.front()->getValue().bits;
    auto put = [&](unsigned index, const APInt &bits) {
      if (sim::getPackedWidth(op->getOperand(index).getType()) !=
          bits.getBitWidth())
        return setToExitState(operands[index]);
      propagateIfChanged(operands[index],
                         operands[index]->meet(Demand{{bits}}));
    };
    // Wider values have no mask in this analysis. Never interpret the
    // placeholder width as a truncation.
    if (sim::getPackedWidth(op->getResult(0).getType()) != mask.getBitWidth())
      return full();
    if (isa<arith::ShRUIOp, arith::ShRSIOp, sim::SimLogicShiftOp>(op)) {
      auto shift = dyn_cast<sim::SimLogicShiftOp>(op);
      if (shift && shift.getKind() == sim::ShiftKind::Left)
        return full();
      std::optional<unsigned> n =
          bits::getConstantShiftAmount(op->getOperand(1), mask.getBitWidth());
      if (!n || *n >= mask.getBitWidth())
        return full();
      // Arithmetic right shift replicates the sign bit (11.4.10).
      bool isArith = isa<arith::ShRSIOp>(op) ||
                     (shift && shift.getKind() == sim::ShiftKind::RightArith);
      put(0, bits::demandRightShiftBits(mask, *n, isArith));
      setToExitState(operands[1]);
    } else if (isa<arith::TruncIOp, arith::ExtSIOp, arith::ExtUIOp>(op)) {
      unsigned width = bitWidth(op->getOperand(0));
      if (sim::getPackedWidth(op->getOperand(0).getType()) != width)
        return full();
      put(0, bits::demandResizeBits(mask, width, isa<arith::ExtSIOp>(op)));
    } else if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(op)) {
      // Packed element ordinals follow the declared shape, not host byte
      // offsets (IEEE 1800-2023 7.2.1, 7.4.1). Undemanded bits, including
      // undriven Z padding, are not observed by an element extraction.
      unsigned width = bitWidth(extract.getInput());
      if (sim::getPackedWidth(extract.getInput().getType()) != width)
        return full();
      std::optional<APInt> input = bits::demandAggregateExtractBits(
          extract.getInput().getType(), mask, width, extract.getIndex());
      if (!input)
        return full();
      put(0, *input);
    } else if (auto extract = dyn_cast<sim::SimLogicExtractOp>(op)) {
      unsigned width = bitWidth(extract.getInput());
      if (sim::getPackedWidth(extract.getInput().getType()) != width)
        return full();
      std::optional<APInt> input =
          bits::demandExtractBits(mask, width, extract.getLowBit());
      if (!input)
        return full();
      put(0, *input);
    } else if (isa<sim::SimLogicConcatOp>(op)) {
      SmallVector<unsigned, 4> partWidths;
      partWidths.reserve(op->getNumOperands());
      for (Value value : op->getOperands())
        partWidths.push_back(bitWidth(value));
      std::optional<SmallVector<APInt>> parts =
          bits::demandConcatBits(mask, partWidths);
      if (!parts)
        return full();
      for (auto [index, part] : llvm::enumerate(*parts))
        put(index, part);
    } else if (auto insert = dyn_cast<sim::SimLogicInsertOp>(op)) {
      std::optional<std::pair<APInt, APInt>> split = bits::demandInsertBits(
          mask, bitWidth(insert.getReplacement()), insert.getLowBit());
      if (!split)
        return full();
      put(0, split->first);
      put(1, split->second);
    } else if (auto select = dyn_cast<SelectLikeOpInterface>(op)) {
      // Every demanded result bit demands the same bit in both alternatives.
      // The predicate stays fully observed, including when it selects Z.
      // Interfaces identify values, not operand positions. An implementation
      // can order its operands differently or reuse a value in several roles.
      SmallVector<unsigned, 2> alternatives =
          bits::getSelectAlternativeIndices(select);
      Value condition = select.getCondition();
      for (unsigned index = 0; index != op->getNumOperands(); ++index) {
        if (op->getOperand(index) == condition ||
            !llvm::is_contained(alternatives, index))
          setToExitState(operands[index]);
        else
          put(index, mask);
      }
    } else if (auto resize = dyn_cast<sim::SimLogicResizeOp>(op)) {
      unsigned width = bitWidth(resize.getInput());
      if (sim::getPackedWidth(resize.getInput().getType()) != width)
        return full();
      put(0, bits::demandResizeBits(mask, width, resize.getIsSigned()));
    } else {
      for (unsigned index = 0; index < operands.size(); ++index)
        put(index, mask);
    }
    return success();
  }

private:
  void setToExitState(DemandLattice *state) override {
    propagateIfChanged(
        state,
        state->meet(Demand{{APInt::getAllOnes(bitWidth(state->getAnchor()))}}));
  }
  void visitBranchOperand(OpOperand &operand) override {
    setToExitState(getLatticeElement(operand.get()));
  }
  void visitCallOperand(OpOperand &operand) override {
    setToExitState(getLatticeElement(operand.get()));
  }
  void
  visitNonControlFlowArguments(RegionSuccessor &,
                               ArrayRef<BlockArgument> arguments) override {
    for (Value value : arguments)
      setToExitState(getLatticeElement(value));
  }
};

// Sparse backward dataflow resolves a call and asks for the callee region
// even with interprocedural propagation disabled. Restrict lookup to the
// analysis root. Calls out of this function demand all operands, just like
// the external-call transfer above.
class LocalSymbols final : public SymbolTableCollection {
public:
  explicit LocalSymbols(Operation *root) : root(root) {}

  Operation *lookupNearestSymbolFrom(Operation *from,
                                     SymbolRefAttr ref) override {
    auto *table = SymbolTable::getNearestSymbolTable(from);
    return table && root->isAncestor(table) ? lookupSymbolIn(table, ref)
                                            : nullptr;
  }
  Operation *lookupNearestSymbolFrom(Operation *from,
                                     StringAttr name) override {
    return lookupNearestSymbolFrom(from, FlatSymbolRefAttr::get(name));
  }

private:
  Operation *root;
};
} // namespace

DemandedBitAnalysis::DemandedBitAnalysis(Operation *function) {
  LocalSymbols symbols(function);
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<SparseDemand>(symbols);
  if (failed(solver.initializeAndRun(function)))
    return;
  function->walk([&](Operation *op) {
    for (Value result : op->getResults())
      if (auto *state = solver.lookupState<DemandLattice>(result))
        if (state->getValue().bits)
          demands.try_emplace(result, *state->getValue().bits);
  });
}
} // namespace talos::analysis
