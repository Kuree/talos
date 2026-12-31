//===- BytecodeRegisterPlanning.cpp - Bytecode register planning ----------===//

#include "BytecodeRegisterPlanning.h"

#include "talos/Analysis/StateDomainAnalysis.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;

namespace talos::bytecode {

/// Whether the instructions of `operation` read a logic operand and write a
/// logic result in either layout, one plane or two. Values that need equal
/// layouts among each other get a constraint in planTwoStateRegisters.
///
/// Every other operation hands the register to the runtime, which takes the
/// two planes of the declared type: a container element, a class field, a
/// sampled history, a coverage sample, a call argument. An operation that is
/// missing here costs a register plane; one that is here in error ends the
/// simulation with invalid bytecode.
static bool acceptsOnePlaneLogic(Operation *operation) {
  return isa<
      // Values.
      arith::SelectOp, sim::SimBitsDynExtractOp, sim::SimBitsDynInsertOp,
      sim::SimLogicBinaryOp, sim::SimLogicBitwiseMuxOp,
      sim::SimLogicCaseDifferenceMaskOp, sim::SimLogicCompareOp,
      sim::SimArrayCompareOp, sim::SimLogicConcatOp, sim::SimLogicConstantOp,
      sim::SimLogicDynExtractOp, sim::SimLogicDynInsertOp,
      sim::SimLogicExtractOp, sim::SimLogicFromBitsOp, sim::SimLogicInsertOp,
      sim::SimLogicIsTrueOp, sim::SimLogicLogicalOp, sim::SimLogicMuxOp,
      sim::SimLogicPowerOp, sim::SimLogicReductionOp, sim::SimLogicReplicateOp,
      sim::SimLogicResizeOp, sim::SimLogicShiftOp, sim::SimLogicToBitsOp,
      sim::SimLogicUnaryOp, sim::SimAggregateBitsOp, sim::SimPackedFlattenOp,
      sim::SimPackedUnflattenOp,
      // Aggregates, where the scalar is an element or an index.
      sim::SimAggregateExtractOp, sim::SimAggregateInsertOp,
      sim::SimArrayDynExtractOp, sim::SimArrayDynInsertOp,
      // Views, where the scalar is an index.
      sim::SimDriverArrayElementOp, sim::SimDriverDynExtractOp,
      sim::SimRefArrayElementOp, sim::SimRefDynExtractOp,
      // Loads and stores of design state, which clear the unknown plane of the
      // target for a one-plane value, and output, which formats either.
      sim::SimDisplayOp, sim::SimDriverDriveChangedOp,
      sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveOp,
      sim::SimDriverReadOp, sim::SimNBAEnqueueOp, sim::SimNetReadOp,
      sim::SimNetWriteOp, sim::SimRefLoadOp, sim::SimRefStoreOp>(operation);
}

/// Use the whole-design X/Z proof for local bytecode scratch values. Exact ABI
/// boundaries deliberately remain four-state: process frames, CFG maps, calls,
/// returns and every operation that acceptsOnePlaneLogic does not list use
/// representation-preserving copies. Within a block, bytecode operations that
/// require identical layouts form constraint components; one unproven member
/// keeps the entire component four-state.
FailureOr<llvm::DenseSet<Value>>
planTwoStateRegisters(sim::SimDesignOp design) {
  if (!isTwoStateSpecializationEnabled(design))
    return llvm::DenseSet<Value>{};
  FailureOr<StateDomainAnalysis> analysis =
      StateDomainAnalysis::compute(design, /*proveInductiveRoots=*/false);
  if (failed(analysis))
    return failure();

  llvm::DenseSet<Value> candidates;
  llvm::DenseSet<Value> forcedFourState;
  llvm::DenseMap<Value, SmallVector<Value>> compatibleLayouts;
  auto isLogic = [](Value value) {
    return value && isa<sim::LogicType>(value.getType());
  };
  auto consider = [&](Value value) {
    if (!isLogic(value))
      return;
    if (analysis->isTwoState(value))
      candidates.insert(value);
    else
      forcedFourState.insert(value);
  };
  auto force = [&](Value value) {
    if (isLogic(value))
      forcedFourState.insert(value);
  };
  auto constrain = [&](Value lhs, Value rhs) {
    if (!isLogic(lhs) || !isLogic(rhs))
      return;
    compatibleLayouts[lhs].push_back(rhs);
    compatibleLayouts[rhs].push_back(lhs);
  };
  auto constrainResultTo = [&](Value result, ValueRange operands) {
    for (Value operand : operands)
      constrain(result, operand);
  };

  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.isExternal())
      continue;
    for (Block &block : function.getBody()) {
      // Block arguments participate in parallel CFG or canonical-frame
      // copies. Keep those stable and specialize computations after them.
      for (BlockArgument argument : block.getArguments()) {
        consider(argument);
        force(argument);
      }
      for (Operation &operation : block) {
        for (Value result : operation.getResults())
          consider(result);

        if (!acceptsOnePlaneLogic(&operation)) {
          for (Value operand : operation.getOperands())
            force(operand);
          for (Value result : operation.getResults())
            force(result);
          continue;
        }

        if (auto op = dyn_cast<sim::SimLogicUnaryOp>(operation)) {
          if (op.getKind() != sim::UnaryKind::LogicalNot)
            constrain(op.getResult(), op.getInput());
        } else if (auto op = dyn_cast<sim::SimLogicBinaryOp>(operation)) {
          constrainResultTo(op.getResult(), op.getOperands());
        } else if (auto op = dyn_cast<sim::SimLogicPowerOp>(operation)) {
          constrain(op.getResult(), op.getBase());
          force(op.getExponent());
        } else if (auto op = dyn_cast<sim::SimLogicMuxOp>(operation)) {
          constrain(op.getResult(), op.getTrueValue());
          constrain(op.getResult(), op.getFalseValue());
          force(op.getCondition());
        } else if (auto op = dyn_cast<sim::SimLogicBitwiseMuxOp>(operation)) {
          // One layout for all four, as for a bitwise operator: a per-bit
          // condition is data, not a branch predicate.
          constrain(op.getResult(), op.getTrueValue());
          constrain(op.getResult(), op.getFalseValue());
          constrain(op.getResult(), op.getCondition());
        } else if (auto op = dyn_cast<sim::SimLogicShiftOp>(operation)) {
          constrain(op.getResult(), op.getInput());
        } else if (auto op = dyn_cast<sim::SimLogicCompareOp>(operation)) {
          constrain(op.getLhs(), op.getRhs());
        } else if (auto op =
                       dyn_cast<sim::SimLogicCaseDifferenceMaskOp>(operation)) {
          constrain(op.getLhs(), op.getRhs());
        } else if (auto op = dyn_cast<sim::SimLogicConcatOp>(operation)) {
          constrainResultTo(op.getResult(), op.getInputs());
        } else if (auto op = dyn_cast<sim::SimLogicReplicateOp>(operation)) {
          constrain(op.getResult(), op.getInput());
        } else if (auto op = dyn_cast<sim::SimLogicInsertOp>(operation)) {
          constrain(op.getResult(), op.getInput());
        } else if (auto op = dyn_cast<sim::SimLogicDynInsertOp>(operation)) {
          constrain(op.getResult(), op.getInput());
          constrain(op.getResult(), op.getReplacement());
          force(op.getLowBit());
        } else if (auto op = dyn_cast<sim::SimBitsDynInsertOp>(operation)) {
          constrain(op.getResult(), op.getInput());
          constrain(op.getResult(), op.getReplacement());
          force(op.getLowBit());
        } else if (auto op = dyn_cast<arith::SelectOp>(operation)) {
          constrain(op.getResult(), op.getTrueValue());
          constrain(op.getResult(), op.getFalseValue());
        } else if (auto op = dyn_cast<sim::SimAggregateInsertOp>(operation)) {
          constrain(op.getResult(), op.getInput());
        } else if (auto op = dyn_cast<sim::SimArrayDynInsertOp>(operation)) {
          constrain(op.getResult(), op.getInput());
          force(op.getIndex());
        }
      }
    }
  }

  // A bytecode instruction that requires representation-compatible registers
  // makes its entire undirected component four-state when any member is
  // unproven or fixed by an ABI boundary. Propagate from those roots once
  // instead of repeatedly rescanning all constraints.
  SmallVector<Value> worklist(forcedFourState.begin(), forcedFourState.end());
  for (size_t index = 0; index != worklist.size(); ++index) {
    Value value = worklist[index];
    candidates.erase(value);
    auto found = compatibleLayouts.find(value);
    if (found == compatibleLayouts.end())
      continue;
    for (Value adjacent : found->second)
      if (forcedFourState.insert(adjacent).second)
        worklist.push_back(adjacent);
  }
  return candidates;
}

} // namespace talos::bytecode
