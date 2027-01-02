#include "talos/Analysis/DemandedBitAnalysis.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/SparseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/UnknownBitGeometry.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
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
    if (auto binary = dyn_cast<sim::SimLogicBinaryOp>(op))
      supported = binary.getKind() == sim::BinaryKind::And ||
                  binary.getKind() == sim::BinaryKind::Or ||
                  binary.getKind() == sim::BinaryKind::Xor ||
                  binary.getKind() == sim::BinaryKind::Xnor;
    if (auto unary = dyn_cast<sim::SimLogicUnaryOp>(op))
      supported =
          unary.getKind() == sim::UnaryKind::Plus || unary.isBitwiseNegation();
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
      APInt amount;
      Value rhs = op->getOperand(1);
      if (auto constant = rhs.getDefiningOp<sim::SimLogicConstantOp>()) {
        if (!constant.getUnknown().isZero())
          return full();
        amount = constant.getValue();
      } else if (!matchPattern(rhs, m_ConstantInt(&amount)))
        return full();
      auto shift = dyn_cast<sim::SimLogicShiftOp>(op);
      if ((shift && shift.getKind() == sim::ShiftKind::Left) ||
          amount.uge(mask.getBitWidth()))
        return full();
      // Arithmetic right shift replicates the sign bit (11.4.10).
      unsigned n = amount.getZExtValue();
      APInt input = mask.shl(n);
      if ((isa<arith::ShRSIOp>(op) ||
           (shift && shift.getKind() == sim::ShiftKind::RightArith)) &&
          n && !mask.lshr(mask.getBitWidth() - n).isZero())
        input.setSignBit();
      put(0, input);
      setToExitState(operands[1]);
    } else if (isa<arith::TruncIOp, arith::ExtSIOp, arith::ExtUIOp>(op)) {
      unsigned width = bitWidth(op->getOperand(0));
      if (sim::getPackedWidth(op->getOperand(0).getType()) != width)
        return full();
      APInt input = mask.zextOrTrunc(width);
      if (isa<arith::ExtSIOp>(op) && !mask.lshr(width).isZero())
        input.setSignBit();
      put(0, input);
    } else if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(op)) {
      // Packed element ordinals follow the declared shape, not host byte
      // offsets (IEEE 1800-2023 7.2.1, 7.4.1). Undemanded bits, including
      // undriven Z padding, are not observed by an element extraction.
      unsigned width = bitWidth(extract.getInput());
      if (sim::getPackedWidth(extract.getInput().getType()) != width)
        return full();
      auto placement = bits::subelementPlacement(extract.getInput().getType(),
                                                 extract.getIndex(), width);
      if (!placement || placement->second != mask.getBitWidth())
        return full();
      APInt input(width, 0);
      input.insertBits(mask, placement->first);
      put(0, input);
    } else if (auto extract = dyn_cast<sim::SimLogicExtractOp>(op)) {
      unsigned width = bitWidth(extract.getInput());
      if (sim::getPackedWidth(extract.getInput().getType()) != width)
        return full();
      APInt input(width, 0);
      if (mask.getBitWidth() > input.getBitWidth() ||
          extract.getLowBit() > input.getBitWidth() - mask.getBitWidth())
        return full();
      input.insertBits(mask, extract.getLowBit());
      put(0, input);
    } else if (isa<sim::SimLogicConcatOp>(op)) {
      unsigned high = mask.getBitWidth();
      for (auto [index, value] : llvm::enumerate(op->getOperands())) {
        unsigned width = bitWidth(value);
        if (width > high)
          return full();
        high -= width;
        put(index, mask.extractBits(width, high));
      }
    } else if (auto insert = dyn_cast<sim::SimLogicInsertOp>(op)) {
      unsigned width = bitWidth(insert.getReplacement()),
               low = insert.getLowBit();
      if (width > mask.getBitWidth() || low > mask.getBitWidth() - width)
        return full();
      APInt input = mask;
      input.clearBits(low, low + width);
      put(0, input);
      put(1, mask.extractBits(width, low));
    } else if (auto select = dyn_cast<SelectLikeOpInterface>(op)) {
      // Every demanded result bit demands the same bit in both alternatives.
      // The predicate stays fully observed, including when it selects Z.
      // Interfaces identify values, not operand positions. An implementation
      // can order its operands differently or reuse a value in several roles.
      for (auto [index, value] : llvm::enumerate(op->getOperands())) {
        if (value != select.getCondition() &&
            (value == select.getTrueValue() || value == select.getFalseValue()))
          put(index, mask);
        else
          setToExitState(operands[index]);
      }
    } else if (auto resize = dyn_cast<sim::SimLogicResizeOp>(op)) {
      unsigned width = bitWidth(resize.getInput());
      if (sim::getPackedWidth(resize.getInput().getType()) != width)
        return full();
      APInt input = mask.zextOrTrunc(width);
      if (resize.getIsSigned() && width < mask.getBitWidth() &&
          !mask.lshr(width).isZero())
        input.setBit(width - 1);
      put(0, input);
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
