//===- CaptureObserverValues.cpp - Bind waits to automatic values ---------===//
//
// A wait observer reads the automatics its condition names through
// references, so each such variable lives in a runtime box. Automatic items
// cannot be accessed by hierarchical references (IEEE 1800-2023 13.3.1,
// 13.4.2), and in simulation IR a `ref.alloc` cell is reachable only through
// its SSA uses. When every use of a cell is a whole load, a store into it, or
// an observer binding whose evaluator only loads it, only its own process
// writes it. That process is suspended from a binding made right before the
// wait that evaluates the observer until the wait ends, so the binding may
// pass the value instead: the condition sees the same bits (9.4.3), and the
// cell no longer escapes, so mem2reg promotes it.
//
// A wait statement that tests its condition in place watches what it reads.
// Such a cell cannot change while its process waits, so it is not watched.
//
// The evaluator's formal changes type, so every binding of an evaluator must
// qualify at that position. Two-state values of at most 64 bits fit one
// capture word (TALOS_RT_OBSERVER_CAPTURE_VALUE).
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/ParallelWalk.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMCAPTUREOBSERVERVALUESPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// The element type a capture of `type` passes by value, or null.
Type valueCaptureElement(Type type) {
  auto reference = dyn_cast<sim::RefType>(type);
  auto integer =
      reference ? dyn_cast<IntegerType>(reference.getElementType()) : nullptr;
  return integer && integer.getWidth() <= 64 ? integer : nullptr;
}

/// Whether the evaluator only loads through `formal`.
bool loadsOnly(BlockArgument formal) {
  return llvm::all_of(formal.getUsers(), [](Operation *user) {
    return isa<sim::SimRefLoadOp>(user);
  });
}

using Observers = DenseMap<StringAttr, sim::SimFuncOp>;

/// Whether the binding at `use` only reads the cell: as a dependency, which
/// it watches, or as a capture its private evaluator only loads.
bool bindingReads(OpOperand &use, const Observers &observers) {
  auto binding = cast<sim::SimObserverBindOp>(use.getOwner());
  unsigned position = use.getOperandNumber();
  if (position >= binding.getCaptureCount())
    return true;
  sim::SimFuncOp evaluator =
      observers.lookup(binding.getEvaluatorAttr().getAttr());
  return evaluator && position + 1 < evaluator.getNumArguments() &&
         loadsOnly(evaluator.getArgument(position + 1));
}

/// Whether a wait statement watches the cell at `use`. As a continuation
/// operand the cell would live on under another name.
bool watchedByCondition(OpOperand &use) {
  Operation *wait = use.getOwner();
  auto any = dyn_cast<sim::SimSuspendAnyOp>(wait);
  return use.getOperandNumber() < (any ? any.getEdges().size() : 1) &&
         schedule::has<schedule::Field::ConditionWait>(wait);
}

/// Whether only the process owning `cell` can write it: an automatic cell
/// whose every use is a whole load, a store into it, or a binding that only
/// reads it.
bool isPrivateCell(Value cell, const Observers &observers) {
  if (!cell.getDefiningOp<sim::SimRefAllocOp>())
    return false;
  return llvm::all_of(cell.getUses(), [&](OpOperand &use) {
    Operation *user = use.getOwner();
    if (auto store = dyn_cast<sim::SimRefStoreOp>(user))
      return use.get() == store.getReference() && store.getValue() != cell;
    if (isa<sim::SimObserverBindOp>(user))
      return bindingReads(use, observers);
    if (isa<sim::SimSuspendAnyOp, sim::SimSuspendChangeOp>(user))
      return watchedByCondition(use);
    return isa<sim::SimRefLoadOp>(user);
  });
}

/// Ends the watches of a wait statement on cells that only its own process,
/// suspended there, can write (IEEE 1800-2023 9.4.3). A wait on nothing else
/// never ends and keeps them.
void dropOwnCells(sim::SimSuspendAnyOp wait, const Observers &observers) {
  if (!schedule::has<schedule::Field::ConditionWait>(wait))
    return;
  SmallVector<Value> operands;
  SmallVector<int32_t> edges;
  for (auto [watched, edge] : llvm::zip(wait.getWatched(), wait.getEdges()))
    if (!isPrivateCell(watched, observers)) {
      operands.push_back(watched);
      edges.push_back(edge);
    }
  if (edges.empty() || edges.size() == wait.getEdges().size())
    return;
  llvm::append_range(operands, wait.getContinuationOperands());
  wait->setOperands(operands);
  wait.setEdges(edges);
}

/// Whether `use` is a primary or `iff` condition of a wait, which evaluates
/// the observer while the process is suspended there; a continuation operand
/// would carry the observer past the wait.
bool evaluatedByWait(OpOperand &use) {
  auto wait = dyn_cast<sim::SimSuspendObserveOp>(use.getOwner());
  if (!wait)
    return false;
  unsigned number = use.getOperandNumber();
  auto contains = [&](Operation::operand_range range) {
    return !range.empty() && number >= range.getBeginOperandIndex() &&
           number < range.getBeginOperandIndex() + range.size();
  };
  return contains(wait.getPrimaries()) || contains(wait.getConditions());
}

/// Whether the process is suspended from `binding` until its observer is
/// dropped: each use is a wait later in the same block that evaluates it, and
/// no store into `cell` lies between the binding and that wait.
bool bindsBeforeSuspension(sim::SimObserverBindOp binding, Value cell) {
  Block *block = binding->getBlock();
  if (binding.getResult().use_empty())
    return false;
  for (OpOperand &use : binding.getResult().getUses()) {
    Operation *wait = use.getOwner();
    if (!evaluatedByWait(use) || wait->getBlock() != block ||
        !binding->isBeforeInBlock(wait))
      return false;
    for (Operation *user : cell.getUsers())
      if (isa<sim::SimRefStoreOp>(user) && user->getBlock() == block &&
          binding->isBeforeInBlock(user) && user->isBeforeInBlock(wait))
        return false;
  }
  return true;
}

class TalosSimCaptureObserverValuesPass final
    : public impl::TalosSimCaptureObserverValuesPassBase<
          TalosSimCaptureObserverValuesPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    // Every symbol use of a private observer must be a binding naming it as
    // its evaluator; any other use keeps the observer's formals as they are.
    llvm::MapVector<sim::SimFuncOp, SmallVector<sim::SimObserverBindOp>>
        bindings;
    Observers observers;
    for (auto function : design.getOps<sim::SimFuncOp>())
      if (function.getEntryKind() == sim::EntryKind::Observer &&
          function.isPrivate())
        observers.try_emplace(function.getSymNameAttr(), function);
    // All waits first: dropping a watch does not make a cell less private.
    design.walk(
        [&](sim::SimSuspendAnyOp wait) { dropOwnCells(wait, observers); });
    if (observers.empty())
      return;
    DenseSet<sim::SimFuncOp> pinned;
    std::optional<SymbolTable::UseRange> uses =
        analysis::getSymbolUsesConcurrently(&design.getBody());
    if (!uses)
      return;
    for (const SymbolTable::SymbolUse &use : *uses) {
      auto observer = observers.find(use.getSymbolRef().getRootReference());
      if (observer == observers.end())
        continue;
      auto binding = dyn_cast<sim::SimObserverBindOp>(use.getUser());
      if (binding && binding.getEvaluatorAttr() == use.getSymbolRef())
        bindings[observer->second].push_back(binding);
      else
        pinned.insert(observer->second);
    }

    for (auto &[evaluator, sites] : bindings) {
      if (pinned.contains(evaluator))
        continue;
      FunctionType type = evaluator.getFunctionType();
      SmallVector<unsigned> positions;
      for (unsigned position = 0; position + 1 < type.getNumInputs();
           ++position) {
        BlockArgument formal = evaluator.getArgument(position + 1);
        if (!valueCaptureElement(formal.getType()) || !loadsOnly(formal))
          continue;
        if (llvm::all_of(sites, [&](sim::SimObserverBindOp binding) {
              if (position >= binding.getCaptures().size())
                return false;
              Value cell = binding.getCaptures()[position];
              return isPrivateCell(cell, observers) &&
                     bindsBeforeSuspension(binding, cell);
            }))
          positions.push_back(position);
      }
      if (positions.empty())
        continue;

      for (sim::SimObserverBindOp binding : sites) {
        OpBuilder builder(binding);
        SmallVector<Value> captures(binding.getCaptures());
        SmallVector<Value> cells;
        for (unsigned position : positions) {
          Value cell = captures[position];
          cells.push_back(cell);
          captures[position] = sim::SimRefLoadOp::create(
              builder, binding.getLoc(), valueCaptureElement(cell.getType()),
              cell);
        }
        // Nothing writes the cell while the observer is bound, so its
        // publication can never trigger an evaluation.
        SmallVector<Value> operands(captures);
        for (Value dependency : binding.getDependencies())
          if (!llvm::is_contained(cells, dependency))
            operands.push_back(dependency);
        binding->setOperands(operands);
        capturesByValue += positions.size();
      }
      SmallVector<Type> inputs(type.getInputs());
      for (unsigned position : positions) {
        BlockArgument formal = evaluator.getArgument(position + 1);
        Type element = valueCaptureElement(formal.getType());
        formal.setType(element);
        for (Operation *load : llvm::make_early_inc_range(formal.getUsers())) {
          load->getResult(0).replaceAllUsesWith(formal);
          load->erase();
        }
        inputs[position + 1] = element;
      }
      evaluator.setFunctionType(
          FunctionType::get(&getContext(), inputs, type.getResults()));
    }
  }
};

} // namespace
} // namespace talos
