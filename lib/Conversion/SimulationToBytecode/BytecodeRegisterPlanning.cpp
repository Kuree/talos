//===- BytecodeRegisterPlanning.cpp - Bytecode register planning ----------===//

#include "BytecodeRegisterPlanning.h"

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/StateDomainAnalysis.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

using namespace mlir;

namespace talos::bytecode {

/// Use the whole-design X/Z proof for local bytecode scratch values. Exact ABI
/// boundaries deliberately remain four-state: process frames, CFG maps, calls,
/// and returns all use representation-preserving copies. Within a block,
/// bytecode operations that require identical layouts form constraint
/// components; one unproven member keeps the entire component four-state.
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

        if (analysis::mayRunForeignDesignCode(&operation) ||
            isa<BranchOpInterface, sim::SimCallOp, sim::SimTaskCallOp,
                sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
                sim::SimClassVirtualTaskCallOp, sim::SimSpawnOp,
                sim::SimReturnOp>(operation)) {
          for (Value operand : operation.getOperands())
            force(operand);
          for (Value result : operation.getResults())
            force(result);
        }

        // The continuous update ABI uses both planes of a logic destination
        // to initialize its retained contribution to X, even if the first
        // value is known. Do not narrow it to the source's bit layout.
        if (auto update = dyn_cast<sim::SimContinuousUpdateOp>(operation)) {
          for (Value value : update.getValues())
            force(value);
          for (Value value : update.getIgnored())
            force(value);
        }

        // Automatic logic storage remains four-state for its full lifetime,
        // even when its initializer is known. Later stores through escaped
        // references must retain X/Z rather than inheriting the initializer's
        // compact one-plane register layout.
        if (auto alloc = dyn_cast<sim::SimRefAllocOp>(operation))
          force(alloc.getInitialValue());

        // The managed container descriptor fixes the element representation.
        // A known logic value written to a four-state container therefore
        // remains a two-plane ABI operand even though its unknown plane is
        // all zero. This is an ABI boundary, not an arithmetic scratch value.
        if (auto write = dyn_cast<sim::SimContainerWriteOp>(operation))
          force(write.getValue());
        // push_back lowers to a size query and the same container write.
        if (auto push = dyn_cast<sim::SimQueuePushBackOp>(operation))
          force(push.getValue());
        if (auto insert = dyn_cast<sim::SimQueueInsertOp>(operation))
          force(insert.getValue());
        if (auto write = dyn_cast<sim::SimAssocWriteOp>(operation))
          force(write.getValue());
        if (auto fallback = dyn_cast<sim::SimAssocSetDefaultOp>(operation))
          force(fallback.getValue());
        if (auto put = dyn_cast<sim::SimMailboxTryPutOp>(operation))
          force(put.getValue());
        // A class field has both planes too. A known value has to overwrite the
        // unknown plane there, or a prior X or Z in the field survives the
        // store.
        if (auto store = dyn_cast<sim::SimManagedStoreOp>(operation))
          force(store.getValue());
        // So does the variable a reference argument names, and the store
        // through it takes the value in the variable's two-plane layout.
        if (auto store = dyn_cast<sim::SimArgumentRefStoreOp>(operation))
          force(store.getValue());
        if (auto enqueue = dyn_cast<sim::SimManagedNBAEnqueueOp>(operation))
          force(enqueue.getValue());
        if (auto enqueue =
                dyn_cast<sim::SimManagedNBAEnqueueMaskedOp>(operation))
          force(enqueue.getValue());
        if (auto enqueue =
                dyn_cast<sim::SimReferencePathNBAEnqueueOp>(operation))
          force(enqueue.getValue());

        // Constructor formals are snapshotted and later read with their
        // declared type. Preserve that ABI even for a known logic constant;
        // its empty unknown plane cannot change the stored value kind.
        if (auto create = dyn_cast<sim::SimCovergroupCreateOp>(operation))
          for (Value formal :
               create.getPayloads().take_front(create.getArgumentCount()))
            force(formal);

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
        } else if (auto op = dyn_cast<sim::SimAggregateSplatOp>(operation)) {
          // Aggregate layouts are not locally specialized to one plane, so a
          // known scalar logic input must retain its four-state register kind
          // to match the aggregate result consumed by Replicate.
          force(op.getInput());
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
        } else if (auto op =
                       dyn_cast<sim::SimAggregateCreateEventsOp>(operation)) {
          constrain(op.getResult(), op.getInput());
        } else if (auto op =
                       dyn_cast<sim::SimAggregateCreateStringsOp>(operation)) {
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
