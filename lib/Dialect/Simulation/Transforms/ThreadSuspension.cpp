//===- ThreadSuspension.cpp - Make live state explicit at suspensions ---===//
//
// After promotion, values that stay live across a suspension are ordinary SSA
// values defined before the suspending terminator. A continuation resumes on a
// different scheduler activation, so every such value must arrive as an
// explicit continuation operand rather than by dominance.
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/ActivationControlFlow.h"
#include "talos/Analysis/WaitCoverage.h"
#include "talos/Conversion/SimulationToSchedule/Utils.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Analysis/Liveness.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/Support/GenericIteratedDominanceFrontier.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMTHREADSUSPENSIONPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

using namespace talos::simlowering;

/// The blocks that a process runs between two waits.
struct Visit {
  Operation *wait;
  llvm::SetVector<Block *> blocks;

  /// Whether the block can run more than once before the process waits again.
  bool repeats(Block *block) const {
    llvm::SetVector<Block *> after;
    auto addSuccessors = [&](Block *from) {
      if (from != wait->getBlock())
        after.insert(from->succ_begin(), from->succ_end());
    };
    addSuccessors(block);
    for (size_t next = 0; next != after.size(); ++next)
      addSuccessors(after[next]);
    return after.contains(block);
  }
};

/// Whether each visit can schedule an update for a later time.
bool hasDelayedDrive(sim::SimFuncOp function) {
  return function
      .walk([](Operation *op) {
        return isa<sim::SimDriverDriveInertialOp,
                   sim::SimDriverDriveInertialStrengthPairOp,
                   sim::SimDriverDriveDelayedNetOp,
                   sim::SimPassSwitchControlDelayedOp>(op)
                   ? WalkResult::interrupt()
                   : WalkResult::advance();
      })
      .wasInterrupted();
}

/// Whether the wait can watch just what `handle` refers to. IEEE 1800-2023
/// 11.5.1-3: an index can select another element on each visit. The element
/// that the last visit has selected is enough if each visit selects exactly
/// one, because a change of the index is a reason for a visit too. A loop can
/// read several elements, and a handle made in a branch may not exist at the
/// wait. Without `followIndex` a selection by an index is never enough.
bool isWatchableRead(Value handle, const analysis::HandleFacts &facts,
                     const Visit &visit, DominanceInfo &dominance,
                     bool followIndex) {
  if (!dominance.dominates(handle, visit.wait))
    return false;
  // Above the last selection by an index, the handle is always the same.
  while (facts.find(handle)->second.dynamic) {
    Operation *view = handle.getDefiningOp();
    if (!view)
      return false;
    bool fixed =
        llvm::all_of(view->getOperands().drop_front(), [](Value index) {
          return matchPattern(index, m_Constant());
        });
    if (!fixed && (!followIndex || !visit.blocks.contains(view->getBlock()) ||
                   visit.repeats(view->getBlock())))
      return false;
    handle = view->getOperand(0);
    if (!facts.contains(handle))
      return false;
  }
  return true;
}

/// IEEE 1800-2023 4.9.1, 4.9.6. Lets the wait of a primitive watch only what
/// its inputs read. The wait stays as it is unless it covers each read and a
/// visit without a change of an input does nothing. Reads of private timing
/// history are not covered, so they never become a reason for a visit.
void narrowPrimitiveWait(sim::SimFuncOp function,
                         ArrayRef<BlockArgument> delayCells,
                         bool evalSchedule) {
  // An event control can depend on a different bit or edge (9.4.2).
  std::optional<analysis::ChangeWait> wait = analysis::getChangeWait(function);
  if (!wait)
    return;
  // The state of a sequential UDP follows the changes of its inputs (29.5).
  // Any other process with a state can count its visits.
  bool holdsState = sim::has<sim::metadata::StateFollowsInputs>(function);
  if (analysis::carriesState(*wait) && !holdsState)
    return;

  llvm::SetVector<Value> handles;
  auto collect = [&](Operation *op) {
    // Driving an output consumes the values already computed for it.
    if (op == wait->op ||
        isa<sim::SimDriverDriveOp, sim::SimDriverDriveInertialOp,
            sim::SimDriverDriveInertialStrengthPairOp,
            sim::SimDriverDriveDelayedNetOp, sim::SimDriverDriveChangedOp,
            sim::SimPassSwitchControlOp, sim::SimPassSwitchControlDelayedOp>(
            op) ||
        (holdsState && isa<sim::SimDriverReadOp>(op)))
      return WalkResult::advance();
    Value handle;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(op))
      handle = load.getReference();
    else if (auto read = dyn_cast<sim::SimNetReadOp>(op))
      handle = read.getNet();
    else {
      // The walk visits nested operations separately. Check the operation's
      // own effects here, including calls and block terminators.
      if (isa<CallOpInterface>(op))
        return WalkResult::interrupt();
      auto effects = dyn_cast<MemoryEffectOpInterface>(op);
      bool noOwnEffects =
          effects ? effects.hasNoEffect()
                  : op->hasTrait<OpTrait::HasRecursiveMemoryEffects>();
      return noOwnEffects ? WalkResult::advance() : WalkResult::interrupt();
    }
    if (!llvm::is_contained(delayCells, handle))
      handles.insert(handle);
    return WalkResult::advance();
  };

  Visit visit{wait->op, {}};
  visit.blocks.insert(wait->op->getSuccessor(0));
  for (size_t next = 0; next != visit.blocks.size(); ++next) {
    Block *block = visit.blocks[next];
    if (block->getNumSuccessors() == 0 || block->walk(collect).wasInterrupted())
      return;
    visit.blocks.insert(block->succ_begin(), block->succ_end());
  }
  if (!visit.blocks.contains(wait->op->getBlock()) || handles.empty())
    return;

  // The drivers of the design say nothing about inputs. To index them for each
  // primitive would take quadratic time, and read functions that other workers
  // change.
  analysis::HandleFacts facts =
      analysis::HandleDataflowAnalysis(sim::SimDesignOp()).derive(function);
  analysis::Ranges reads;
  for (Value handle : handles) {
    auto range = analysis::getHandleRange(facts, handle);
    if (!range)
      return;
    reads.push_back(*range);
  }
  if (!analysis::coversReads(facts, wait->watched, reads))
    return;

  // Watch each read itself where that is possible, or else all of the old
  // watches that have a part of it.
  DominanceInfo dominance(function);
  // The eval schedule runs gates without delays itself, many in one step, and
  // leaves a wait that follows an index to the runtime, which costs more than
  // the visits.
  const bool followIndex = !evalSchedule || hasDelayedDrive(function);
  llvm::SetVector<Value> inputs;
  auto shares = [&](Value watched, const analysis::Range &read) {
    auto range = analysis::getHandleRange(facts, watched);
    return range && !analysis::intersect({*range}, {read}).empty();
  };
  for (auto [handle, read] : llvm::zip_equal(handles, reads)) {
    if (isWatchableRead(handle, facts, visit, dominance, followIndex)) {
      inputs.insert(handle);
      continue;
    }
    for (Value watched : wait->watched)
      if (shares(watched, read))
        inputs.insert(watched);
  }
  // Nothing shows which part of the other watched values matters.
  for (Value watched : wait->watched)
    if (!llvm::is_contained(delayCells, watched) &&
        llvm::none_of(reads, [&](const analysis::Range &read) {
          return shares(watched, read);
        }))
      inputs.insert(watched);

  if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait->op)) {
    SmallVector<int32_t> edges(inputs.size(),
                               static_cast<int32_t>(sim::EdgeKind::Change));
    auto values = inputs.takeVector();
    llvm::append_range(values, any.getContinuationOperands());
    any.getValuesMutable().assign(values);
    any.setEdgesAttr(DenseI32ArrayAttr::get(function.getContext(), edges));
  } else if (inputs.size() == 1) {
    cast<sim::SimSuspendChangeOp>(wait->op).getWatchedMutable().set(
        inputs.front());
  }
}

class TalosSimThreadSuspensionPass
    : public impl::TalosSimThreadSuspensionPassBase<
          TalosSimThreadSuspensionPass> {
public:
  using TalosSimThreadSuspensionPassBase::TalosSimThreadSuspensionPassBase;
  void runOnOperation() override {
    sim::SimFuncOp function = getOperation();
    if (function.getBody().empty())
      return;
    if (activePreemptionsOnly &&
        !function
             .walk([](sim::SimSuspendDelayOp delay) {
               auto constant =
                   delay.getDelay().getDefiningOp<sim::SimTimeConstantOp>();
               return constant && !constant.getValue() &&
                              delay.getResumeRegion() ==
                                  sim::EventRegion::Active
                          ? WalkResult::interrupt()
                          : WalkResult::advance();
             })
             .wasInterrupted())
      return;

    // The final CFG preparation precedes graph/effect summaries. Shared case
    // tails otherwise turn distinct static references into an unknown handle
    // phi before fusion eligibility can inspect them. Keep the exact path and
    // operation order, then thread any newly exposed continuation operands.
    if (specializeHandleTails)
      analysis::specializeStaticHandleTails(function.getBody());

    // Canonicalization can sink a packed load through a constant selection,
    // leaving a primitive body with an exact scalar reference even though
    // LowerUnit had to build its implicit wait from the original declaration
    // capture. Narrow that wait here, after value optimization but before the
    // compute graph is frozen. This keeps generated gate arrays from waking
    // every instance for a change to one unrelated vector bit.
    if (::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
            function)) {
      // IEEE 1800-2023 28.16: a gate's delays time the propagation from its
      // inputs to its output, so the delay cells a VPI-writable gate loads
      // them from (38.32) are not inputs: a change to them does not evaluate
      // the gate.
      auto delayCells = sim::getVPIDelayCellArguments(function);
      if (failed(delayCells)) {
        function.emitError("VPI delay cells are not captured storage");
        return signalPassFailure();
      }

      narrowPrimitiveWait(function, *delayCells, evalSchedule);
    }

    // Constants need not occupy canonical-frame slots. In particular, byte
    // strings cannot be persisted because their representation contains a
    // native pointer. Rematerializing every cross-block constant use also
    // avoids carrying scalar constants through loop continuations: a resumed
    // bytecode activation initializes only its explicit continuation inputs.
    //
    // Mark these clones so compute-graph cost remains invariant when a graph
    // was built before this pass and verified afterward.
    // Packed representation casts of literal bits are constants too. Carrying
    // them in the frame turns an otherwise stateless clock/reset actor into a
    // loop-carried process and prevents whole-clock-group evaluation. Only
    // duplicate these pure representation casts, never loads or computations
    // that sample state before the event. Bound the chain to keep cloning
    // cheap.
    // A static projection of a captured reference, net, or driver is equally
    // stable: every resume supplies the same root, and the offsets or indices
    // are constant attributes.
    auto collectChain = [&](Operation *op,
                            SmallVectorImpl<Operation *> &chain) {
      while (op && chain.size() < 16) {
        if (op->getNumResults() != 1)
          return false;
        chain.push_back(op);
        if (op->hasTrait<OpTrait::ConstantLike>() && op->getNumOperands() == 0)
          return true;
        if (isa<sim::SimDriverExtractOp, sim::SimDriverSubelementOp>(op)) {
          if (auto root = dyn_cast<BlockArgument>(op->getOperand(0)))
            return root.getOwner() == &function.getBody().front();
        } else if (!isa<sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp>(op))
          return false;
        op = op->getOperand(0).getDefiningOp();
      }
      return false;
    };
    SmallVector<OpResult> stableValues;
    function.walk([&](Operation *op) {
      SmallVector<Operation *, 4> chain;
      if (collectChain(op, chain))
        stableValues.push_back(cast<OpResult>(op->getResult(0)));
    });
    for (OpResult value : stableValues) {
      Operation *definition = value.getOwner();
      SmallVector<Operation *, 4> chain;
      collectChain(definition, chain);
      for (OpOperand &use : llvm::make_early_inc_range(value.getUses())) {
        Operation *consumer = use.getOwner();
        if (consumer->getBlock() == definition->getBlock())
          continue;
        OpBuilder builder(consumer);
        IRMapping mapping;
        for (Operation *part : llvm::reverse(chain)) {
          Operation *clone = builder.clone(*part, mapping);
          sim::mark<sim::metadata::Rematerialized>(clone);
        }
        use.set(mapping.lookup(value));
      }
    }

    // IEEE 1801-2018 9.7.3: the NBA guard is a static evaluator descriptor,
    // not live process state. Only its reference dependencies cross a wait.
    auto rematerializePowerGuard = [&](auto update) {
      auto binding =
          update.getGuard().template getDefiningOp<sim::SimObserverBindOp>();
      if (!binding || binding->getBlock() == update->getBlock())
        return;
      IRRewriter rewriter(function.getContext());
      rewriter.setInsertionPoint(update);
      auto clone = cast<sim::SimObserverBindOp>(rewriter.clone(*binding));
      update.getGuardMutable().assign(clone.getResult());
      if (binding.getResult().use_empty())
        rewriter.eraseOp(binding);
    };
    function.walk(
        [&](sim::SimPowerNBAOp update) { rematerializePowerGuard(update); });
    function.walk([&](sim::SimPowerNBAViewOp update) {
      rematerializePowerGuard(update);
    });

    SmallVector<Operation *> suspensions;
    function.walk([&](Operation *op) {
      // Callable kill/resume executes synchronously or unwinds the bytecode
      // call stack; neither re-enters this function through a canonical frame.
      // Control boundaries execute their body synchronously, but the resume
      // edge is a real scheduler entry after a hierarchical disable. Values
      // used there require the same explicit continuation lanes.
      // A clock-set wait is no compute-graph suspension, but a repeat event
      // count (IEEE 1800-2023 9.4.5) resumes its own process with values
      // live across it.
      auto clocks = dyn_cast<sim::SimSuspendClockSetOp>(op);
      if ((isSuspensionTerminator(op) || isa<sim::SimControlBoundaryOp>(op) ||
           (clocks && clocks.getRepeatEvent())) &&
          !(function.getEntryKind() == sim::EntryKind::Function &&
            isa<sim::SimProcessControlOp>(op)))
        suspensions.push_back(op);
    });
    if (suspensions.empty())
      return;

    // A static view of a captured reference or net (entry argument) never
    // changes across a suspension. Rematerialize cross-block uses when doing
    // so eliminates all non-entry values live across suspensions (leaving no
    // continuation lanes for table-process admission) without disturbing
    // intra-activation SSA sharing or stateful multi-wait procedures.
    {
      auto collectHandleChain = [&](Operation *op,
                                    SmallVectorImpl<Operation *> &chain) {
        while (op && chain.size() < 16) {
          if (op->getNumResults() != 1 ||
              !isa<sim::SimRefExtractOp, sim::SimRefSubelementOp,
                   sim::SimNetExtractOp>(op))
            return false;
          chain.push_back(op);
          if (auto root = dyn_cast<BlockArgument>(op->getOperand(0)))
            return root.getOwner() == &function.getBody().front();
          op = op->getOperand(0).getDefiningOp();
        }
        return false;
      };
      Liveness preLiveness(function);
      DenseSet<Value> liveAcrossSuspension;
      for (Operation *suspension : suspensions)
        for (Value live : preLiveness.getLiveOut(suspension->getBlock())) {
          if (auto arg = dyn_cast<BlockArgument>(live);
              arg && arg.getOwner() == &function.getBody().front())
            continue;
          liveAcrossSuspension.insert(live);
        }
      bool allStaticViews =
          !liveAcrossSuspension.empty() &&
          llvm::all_of(liveAcrossSuspension, [&](Value live) {
            SmallVector<Operation *, 4> chain;
            return collectHandleChain(live.getDefiningOp(), chain);
          });
      if (allStaticViews) {
        // The set has no order. The copies follow the order of the program.
        SmallVector<Operation *> handleViews;
        function.walk([&](Operation *op) {
          if (op->getNumResults() == 1 &&
              liveAcrossSuspension.contains(op->getResult(0)))
            handleViews.push_back(op);
        });
        for (Operation *definition : handleViews) {
          Value value = definition->getResult(0);
          SmallVector<Operation *, 4> chain;
          collectHandleChain(definition, chain);
          for (OpOperand &use : llvm::make_early_inc_range(value.getUses())) {
            Operation *consumer = use.getOwner();
            if (consumer->getBlock() == definition->getBlock())
              continue;
            OpBuilder builder(consumer);
            IRMapping mapping;
            for (Operation *part : llvm::reverse(chain)) {
              Operation *clone = builder.clone(*part, mapping);
              sim::mark<sim::metadata::Rematerialized>(clone);
            }
            use.set(mapping.lookup(value));
          }
        }
      }
    }

    // A dynamic part-select is clipped to the value it selects from (IEEE
    // 1800-2023 11.5.1), which only its defining operation names: the handle
    // that a continuation saves has the bounds of the whole variable. Select
    // again in each block that uses one, so that the value and the index cross
    // the wait. An argument passed by reference (13.5.2) is made again as well
    // when it names a variable that outlives the process: the saved handle
    // would be managed state, which only the runtime can carry across a wait.
    auto outlivesProcess = [&](Value reference) {
      while (Operation *select = reference.getDefiningOp()) {
        if (isa<sim::SimContextStorageOp>(select))
          return true;
        if (!isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
                 sim::SimRefSubelementOp, sim::SimRefArrayElementOp>(select))
          return false;
        reference = select->getOperand(0);
      }
      return cast<BlockArgument>(reference).getOwner() ==
             &function.getBody().front();
    };
    auto isRemade = [&](Operation *op) {
      if (auto retype = dyn_cast_if_present<sim::SimArgumentRefRetypeOp>(op))
        op = retype.getInput().getDefiningOp();
      if (auto argument = dyn_cast_if_present<sim::SimArgumentRefFromRefOp>(op))
        return outlivesProcess(argument.getInput());
      return isa_and_present<sim::SimRefDynExtractOp,
                             sim::SimDriverDynExtractOp>(op);
    };
    llvm::SetVector<Operation *> remade;
    function.walk([&](Operation *op) {
      if (isRemade(op))
        remade.insert(op);
    });
    SmallVector<Operation *> pending(remade.begin(), remade.end());
    while (!pending.empty()) {
      Operation *select = pending.pop_back_val();
      DenseMap<Block *, Operation *> sunk;
      for (OpOperand &use : llvm::make_early_inc_range(select->getUses())) {
        Operation *user = use.getOwner();
        if (user->getBlock() == select->getBlock())
          continue;
        Operation *&clone = sunk[user->getBlock()];
        if (!clone)
          clone = OpBuilder(user).clone(*select);
        else if (user->isBeforeInBlock(clone))
          clone->moveBefore(user);
        use.set(clone->getResult(0));
      }
      // The clone of a selection from a selection uses the inner one in its
      // own block.
      Operation *inner = select->getOperand(0).getDefiningOp();
      if (!sunk.empty() && isRemade(inner))
        pending.push_back(inner);
    }
    for (Operation *select : llvm::reverse(remade))
      if (select->use_empty())
        select->erase();

    bool timingCheckCoordinator =
        sim::has<sim::metadata::TimingCheckCoordinator>(function);
    if (timingCheckCoordinator) {
      // IEEE 1800-2023 31.7 samples a computed condition only after its
      // controlled event matches. Keep the compiled descriptor next to the
      // existing clock suspension on every loop iteration; it is
      // planning-only state and must not become a continuation value or a
      // proxy observer wait. Ordinary clocked processes can carry observer
      // values as live process state and must retain the general threading
      // path below.
      for (Operation *suspension : suspensions) {
        auto clocks = dyn_cast<sim::SimSuspendClockSetOp>(suspension);
        if (!clocks)
          continue;
        IRRewriter rewriter(function.getContext());
        rewriter.setInsertionPoint(suspension);
        DenseMap<Operation *, sim::SimObserverBindOp> clones;
        for (OpOperand &operand : suspension->getOpOperands()) {
          auto binding = operand.get().getDefiningOp<sim::SimObserverBindOp>();
          if (!binding || binding->getBlock() == suspension->getBlock())
            continue;
          auto [entry, inserted] = clones.try_emplace(binding.getOperation());
          if (inserted)
            entry->second =
                cast<sim::SimObserverBindOp>(rewriter.clone(*binding));
          operand.set(entry->second.getResult());
          if (binding.getResult().use_empty())
            rewriter.eraseOp(binding);
        }
      }
    }

    // Observer callbacks retain captured automatic references while the
    // process is suspended even when the controlled statement never reads
    // them after resumption. Route only the suspension edge through a private
    // bridge which owns those handles until resume. Appending them directly to
    // a shared continuation would require fabricating non-dominating values
    // on unrelated predecessors.
    for (Operation *suspension : suspensions) {
      auto observe = dyn_cast<sim::SimSuspendObserveOp>(suspension);
      if (!observe)
        continue;
      Liveness liveness(function);
      const auto &liveOut = liveness.getLiveOut(suspension->getBlock());
      llvm::SetVector<Value> retained;
      SmallVector<Value> observerValues(observe.getPrimaries());
      llvm::append_range(observerValues, observe.getConditions());
      for (Value observer : observerValues) {
        auto binding = observer.getDefiningOp<sim::SimObserverBindOp>();
        if (!binding)
          continue;
        for (Value capture : binding.getCaptures())
          // A live capture is threaded through the ordinary continuation
          // operands below, which both preserves its value and pins its
          // automatic activation. The private bridge is only needed for
          // captures whose sole remaining owner is the observer callback.
          if (isa<sim::RefType>(capture.getType()) &&
              !liveOut.contains(capture))
            retained.insert(capture);
      }
      auto branch = cast<BranchOpInterface>(suspension);
      SuccessorOperands successorOperands = branch.getSuccessorOperands(0);
      SmallVector<Value> forwarded(
          successorOperands.getForwardedOperands().begin(),
          successorOperands.getForwardedOperands().end());
      for (Value value : forwarded)
        retained.remove(value);
      if (retained.empty())
        continue;

      Block *continuation = suspension->getSuccessor(0);
      // The compute graph gives a bridge the continuation ID of the block it
      // leads to, which must name one block to resume in: not a bridge, where
      // another suspension resumes in that block itself.
      bool sharesContinuation =
          llvm::any_of(continuation->getPredecessors(), [&](Block *block) {
            Operation *terminator = block->getTerminator();
            return terminator != suspension &&
                   isSuspensionTerminator(terminator);
          });
      auto *resume = new Block;
      function.getBody().getBlocks().insert(Region::iterator(continuation),
                                            resume);
      for (Value value : forwarded)
        resume->addArgument(value.getType(), suspension->getLoc());
      for (Value value : retained)
        resume->addArgument(value.getType(), suspension->getLoc());
      successorOperands.getMutableForwardedOperands().append(
          retained.getArrayRef());
      suspension->setSuccessor(resume, 0);
      OpBuilder builder(resume, resume->begin());
      auto bridge = cf::BranchOp::create(
          builder, suspension->getLoc(), continuation,
          resume->getArguments().take_front(forwarded.size()));
      if (!sharesContinuation)
        ::talos::schedule::set<::talos::schedule::Field::ObserverCaptureBridge>(
            bridge, builder.getUnitAttr());
    }

    // Apart from graph-transparent observer-capture bridges, threading only
    // adds block arguments and successor operands. Liveness is not invariant:
    // threading a value across one suspension replaces its later uses with the
    // new continuation argument, and that argument is what the next suspension
    // in the chain has to forward.
    DominanceInfo dominance(function);
    Block &entry = function.getBody().front();
    DenseMap<Block *, DenseMap<Value, BlockArgument>> threadedValues;
    DenseMap<Value, Value> threadedRoots;
    DenseMap<Block *, DenseSet<Value>> suspensionReentryRoots;
    // Whether every edge into `continuation` fills `argument` with `value` or
    // a restored copy of it. Only then is the argument that value itself. A
    // control boundary's resume block also joins the exits of its body, which
    // pass the values the body computed (IEEE 1800-2023 9.6.2); a join reached
    // by another edge likewise holds a different value on that edge.
    auto rootOf = [&](Value value) {
      Value root = threadedRoots.lookup(value);
      return root ? root : value;
    };
    auto restoresValue = [&](Block *continuation, BlockArgument argument,
                             Value value) {
      for (Block *predecessor : continuation->getPredecessors()) {
        Operation *terminator = predecessor->getTerminator();
        auto branch = dyn_cast<BranchOpInterface>(terminator);
        if (!branch)
          return false;
        for (unsigned index = 0, end = terminator->getNumSuccessors();
             index != end; ++index)
          if (terminator->getSuccessor(index) == continuation) {
            Value incoming =
                branch.getSuccessorOperands(index)[argument.getArgNumber()];
            if (!incoming || rootOf(incoming) != rootOf(value))
              return false;
          }
      }
      return true;
    };
    auto markSuspensionReentry = [&](Operation *suspension, Block *continuation,
                                     Value root) {
      for (Block *predecessor : suspension->getBlock()->getPredecessors())
        if (dominance.dominates(continuation, predecessor)) {
          suspensionReentryRoots[suspension->getBlock()].insert(root);
          break;
        }
    };

    // Lowering may have already made some values explicit on a suspension
    // edge. Record those lanes before discovering additional live values.
    // Otherwise later CFG splits can keep using the pre-suspension SSA value
    // even though a resumed bytecode activation only initializes the
    // continuation argument.
    for (Operation *suspension : suspensions) {
      auto branch = cast<BranchOpInterface>(suspension);
      Block *continuation = suspension->getSuccessor(0);
      SuccessorOperands successorOperands = branch.getSuccessorOperands(0);
      ValueRange forwarded = successorOperands.getForwardedOperands();
      unsigned produced = successorOperands.getProducedOperandCount();
      if (produced > continuation->getNumArguments() ||
          forwarded.size() != continuation->getNumArguments() - produced) {
        suspension->emitError(
            "continuation operands do not match continuation arguments");
        signalPassFailure();
        return;
      }
      for (auto [value, argument] : llvm::zip_equal(
               forwarded, continuation->getArguments().drop_front(produced))) {
        bool loopBackedge =
            dominance.dominates(continuation, suspension->getBlock());
        auto previousArgument = dyn_cast<BlockArgument>(value);
        bool freshLoopState =
            loopBackedge &&
            !(previousArgument &&
              previousArgument.getOwner() == continuation) &&
            dominance.dominates(continuation, value.getParentBlock());
        // A join of different values is its own state, like a fresh loop
        // state: the forwarded value and the argument stay distinct roots.
        bool joinedState =
            !freshLoopState && !restoresValue(continuation, argument, value);
        // On a loop backedge the incoming value is this iteration's freshly
        // computed state while the block argument is the previous iteration's
        // state.  They are deliberately distinct roots until the suspension
        // occurs; equating them here would leak the previous state into side
        // blocks that execute before the suspension.
        Value root = freshLoopState || joinedState
                         ? Value(argument)
                         : threadedRoots.lookup(value);
        if (!root)
          root = value;
        markSuspensionReentry(suspension, continuation, root);
        threadedValues[continuation].try_emplace(root, argument);
        threadedRoots.try_emplace(argument, root);
        // A self-loop can deliberately forward a value computed in its body
        // as the next iteration's state.  Its header dominates both the uses
        // of the freshly computed value in this iteration (including side
        // blocks) and the resume edge.  Explicit SSA already distinguishes
        // those uses from the previous-state block argument, so there is
        // nothing to rewrite for this shape.
        if (!freshLoopState && !joinedState)
          value.replaceUsesWithIf(argument, [&](OpOperand &use) {
            return dominance.dominates(continuation,
                                       use.getOwner()->getBlock());
          });
      }
    }

    // Threading is what invalidates liveness and the candidate list: it adds
    // continuation arguments and rewrites later uses onto them. Suspensions
    // that thread nothing leave both intact, so recompute on mutation instead
    // of per suspension — a process with many suspension points would
    // otherwise pay a whole-function walk for each one.
    std::optional<Liveness> liveness;
    SmallVector<Value> orderedValues;
    for (Operation *suspension : suspensions) {
      if (!liveness) {
        liveness.emplace(function);
        orderedValues.clear();
        for (Block &block : function.getBody()) {
          llvm::append_range(orderedValues, block.getArguments());
          for (Operation &op : block)
            llvm::append_range(orderedValues, op.getResults());
        }
      }
      const auto &liveOut = liveness->getLiveOut(suspension->getBlock());

      auto branch = cast<BranchOpInterface>(suspension);
      Block *continuation = suspension->getSuccessor(0);

      // A value forwarded into a joined argument is not saved by that lane.
      DenseSet<Value> alreadyForwarded;
      SuccessorOperands successorOperands = branch.getSuccessorOperands(0);
      for (auto [value, argument] :
           llvm::zip_equal(successorOperands.getForwardedOperands(),
                           continuation->getArguments().drop_front(
                               successorOperands.getProducedOperandCount())))
        if (restoresValue(continuation, argument, value))
          alreadyForwarded.insert(value);

      SmallVector<Value> toThread;
      for (Value value : orderedValues) {
        if (!liveOut.contains(value) || alreadyForwarded.contains(value) ||
            !dominance.dominates(value, suspension))
          continue;
        // The body's ordinary edge does not suspend. Only values live at
        // the registered exit need a saved continuation lane.
        if (isa<sim::SimControlBoundaryOp>(suspension) &&
            !liveness->getLiveIn(continuation).contains(value))
          continue;
        // IEEE 1800-2023 31.7 condition evaluators are sampled only as part
        // of the matching clock occurrence. Their observer token is a static
        // planning descriptor, never resumed process state; its captures are
        // serialized by the clock suspension itself.
        if (timingCheckCoordinator && isa<sim::ObserverType>(value.getType()))
          continue;
        // Entry arguments are the process captures, which the scheduler
        // re-supplies on every activation.
        if (auto argument = dyn_cast<BlockArgument>(value);
            argument && argument.getOwner() == &entry)
          continue;

        toThread.push_back(value);
      }

      for (Value value : toThread) {
        struct IncomingEdge {
          BranchOpInterface branch;
          unsigned successorIndex;
          Value value;
        };
        SmallVector<IncomingEdge> incomingEdges;
        bool unavailable = false;
        llvm::SmallPtrSet<Block *, 8> visitedPredecessors;
        for (Block *predecessor : continuation->getPredecessors()) {
          if (!visitedPredecessors.insert(predecessor).second)
            continue;
          Operation *terminator = predecessor->getTerminator();
          auto incoming = dyn_cast<BranchOpInterface>(terminator);
          if (!incoming || !dominance.dominates(value, terminator)) {
            unavailable = true;
            break;
          }
          for (unsigned index = 0, end = terminator->getNumSuccessors();
               index != end; ++index)
            if (terminator->getSuccessor(index) == continuation)
              incomingEdges.push_back({incoming, index, value});
        }
        if (unavailable || incomingEdges.empty()) {
          suspension->emitError()
              << "cannot make live value " << value
              << " explicit on every continuation predecessor";
          signalPassFailure();
          return;
        }

        BlockArgument threaded =
            continuation->addArgument(value.getType(), suspension->getLoc());
        Value root = threadedRoots.lookup(value);
        if (!root)
          root = value;
        markSuspensionReentry(suspension, continuation, root);
        threadedValues[continuation].try_emplace(root, threaded);
        threadedRoots.try_emplace(threaded, root);
        for (IncomingEdge &incoming : incomingEdges)
          incoming.branch.getSuccessorOperands(incoming.successorIndex)
              .append(incoming.value);

        value.replaceUsesWithIf(threaded, [&](OpOperand &use) {
          return dominance.dominates(continuation, use.getOwner()->getBlock());
        });
      }
      if (!toThread.empty())
        liveness.reset();
    }

    // A continuation argument can flow into a later merge block which is not
    // dominated by that continuation. Make those downstream phi lanes
    // explicit as well. This is required by both executable tiers: each
    // bytecode dispatch starts with cleared scratch registers, while native
    // coroutine lowering must not leave an SSA definition on only one side of
    // a resume edge.
    DenseMap<Value, llvm::SetVector<Block *>> rootConsumers;
    // A join can forward a live value without using it locally. Compute the
    // pruned iterated dominance frontier of original and restored definitions
    // so those live-through joins receive lanes without adding arguments to
    // every intervening block.
    Liveness mergeLiveness(function);
    llvm::MapVector<Value, llvm::SmallPtrSet<Block *, 8>> definitions;
    for (Block &block : function.getBody())
      for (BlockArgument argument : block.getArguments())
        if (Value root = threadedRoots.lookup(argument)) {
          definitions[root].insert(root.getParentBlock());
          definitions[root].insert(&block);
        }
    DenseMap<Value, llvm::SmallPtrSet<Block *, 16>> liveInBlocks;
    for (Block &block : function.getBody())
      for (Value value : mergeLiveness.getLiveIn(&block)) {
        Value root = threadedRoots.lookup(value);
        liveInBlocks[root ? root : value].insert(&block);
      }
    DenseMap<Block *, SmallVector<Value>> phiRoots;
    for (const auto &[root, blocks] : definitions) {
      llvm::IDFCalculatorBase<Block, false> frontier(
          dominance.getDomTree(&function.getBody()));
      frontier.setDefiningBlocks(blocks);
      frontier.setLiveInBlocks(liveInBlocks[root]);
      SmallVector<Block *> joins;
      frontier.calculate(joins);
      for (Block *join : joins)
        phiRoots[join].push_back(root);
    }
    SmallVector<Block *> pendingBlocks;
    DenseSet<Block *> queuedBlocks;
    auto enqueueBlock = [&](Block *block) {
      if (block != &entry && queuedBlocks.insert(block).second)
        pendingBlocks.push_back(block);
    };
    for (Block &block : function.getBody()) {
      enqueueBlock(&block);
      for (Operation &operation : block)
        for (Value value : operation.getOperands()) {
          Value root = threadedRoots.lookup(value);
          rootConsumers[root ? root : value].insert(&block);
        }
    }
    size_t nextBlock = 0;
    while (nextBlock != pendingBlocks.size()) {
      Block *current = pendingBlocks[nextBlock++];
      queuedBlocks.erase(current);
      Block &block = *current;
      llvm::SetVector<Value> externalRoots;
      externalRoots.insert(phiRoots[&block].begin(), phiRoots[&block].end());
      for (Operation &operation : block)
        for (Value value : operation.getOperands()) {
          if (value.getParentBlock() == &block)
            continue;
          if (auto argument = dyn_cast<BlockArgument>(value);
              argument && argument.getOwner() == &entry)
            continue;
          Value root = threadedRoots.lookup(value);
          if (!root)
            root = value;
          bool suspensionLive = suspensionReentryRoots[&block].contains(root);
          for (Block *predecessor : block.getPredecessors())
            suspensionLive |= threadedValues[predecessor].count(root) != 0;
          if (suspensionLive)
            externalRoots.insert(root);
        }
      for (Value root : externalRoots) {
        auto &threaded = threadedValues[&block];
        auto replaceExternalUses = [&](Value replacement) {
          for (Operation &operation : block)
            for (OpOperand &operand : operation.getOpOperands()) {
              Value value = operand.get();
              if (value.getParentBlock() == &block)
                continue;
              Value operandRoot = threadedRoots.lookup(value);
              if (!operandRoot)
                operandRoot = value;
              if (operandRoot == root)
                operand.set(replacement);
            }
        };
        // A control boundary's body edge is synchronous and intentionally
        // has no successor operands. If the boundary itself is reached
        // through a restored continuation, use the closest value available
        // at the boundary in its body instead of trying to manufacture a
        // block argument on the operand-less body edge.
        auto predecessors = block.getPredecessors();
        if (predecessors.begin() != predecessors.end() &&
            std::next(predecessors.begin()) == predecessors.end()) {
          Block *predecessor = *predecessors.begin();
          auto boundary =
              dyn_cast<sim::SimControlBoundaryOp>(predecessor->getTerminator());
          if (boundary && boundary.getBody() == &block) {
            Value incoming;
            Block *incomingBlock = nullptr;
            for (auto &[candidateBlock, candidates] : threadedValues) {
              auto found = candidates.find(root);
              if (found == candidates.end() ||
                  !dominance.dominates(candidateBlock, predecessor))
                continue;
              if (!incomingBlock ||
                  dominance.dominates(incomingBlock, candidateBlock)) {
                incoming = found->second;
                incomingBlock = candidateBlock;
              }
            }
            if (!incoming && dominance.dominates(root, boundary.getOperation()))
              incoming = root;
            if (incoming) {
              replaceExternalUses(incoming);
              continue;
            }
          }
        }
        auto existing = threaded.find(root);
        if (existing != threaded.end()) {
          replaceExternalUses(existing->second);
          continue;
        }

        struct IncomingEdge {
          BranchOpInterface branch;
          unsigned successorIndex;
          Value value;
        };
        SmallVector<IncomingEdge> incomingEdges;
        bool unavailable = false;
        llvm::SmallPtrSet<Block *, 8> visitedPredecessors;
        for (Block *predecessor : block.getPredecessors()) {
          if (!visitedPredecessors.insert(predecessor).second)
            continue;
          Operation *terminator = predecessor->getTerminator();
          auto branch = dyn_cast<BranchOpInterface>(terminator);
          if (!branch) {
            terminator->emitError(
                "cannot thread suspension-live state through a non-branch "
                "terminator");
            signalPassFailure();
            return;
          }
          Value incoming;
          Block *incomingBlock = nullptr;
          for (auto &[candidateBlock, candidates] : threadedValues) {
            auto found = candidates.find(root);
            if (found == candidates.end() ||
                !dominance.dominates(candidateBlock, predecessor))
              continue;
            if (!incomingBlock ||
                dominance.dominates(incomingBlock, candidateBlock)) {
              incoming = found->second;
              incomingBlock = candidateBlock;
            }
          }
          if (!incoming && dominance.dominates(root, terminator))
            incoming = root;
          if (!incoming) {
            unavailable = true;
            break;
          }
          bool foundSuccessor = false;
          for (auto [successorIndex, successor] :
               llvm::enumerate(predecessor->getSuccessors())) {
            if (successor != &block)
              continue;
            incomingEdges.push_back(
                {branch, static_cast<unsigned>(successorIndex), incoming});
            foundSuccessor = true;
          }
          if (!foundSuccessor) {
            terminator->emitError("predecessor is missing its CFG successor");
            signalPassFailure();
            return;
          }
        }
        if (unavailable || incomingEdges.empty())
          continue;

        BlockArgument argument =
            block.addArgument(root.getType(), root.getLoc());
        threaded.insert({root, argument});
        threadedRoots.try_emplace(argument, root);
        replaceExternalUses(argument);
        for (IncomingEdge &incoming : incomingEdges)
          incoming.branch.getSuccessorOperands(incoming.successorIndex)
              .append(incoming.value);
        // Rename uses reached by this join, including live-through paths
        // whose immediate predecessor has no threaded lane. A definition
        // inside the join's own subtree is freshly computed state and must
        // not be replaced with the incoming value.
        if (dominance.properlyDominates(root.getParentBlock(), &block))
          root.replaceUsesWithIf(argument, [&](OpOperand &use) {
            return dominance.dominates(&block, use.getOwner()->getBlock());
          });
        for (IncomingEdge &incoming : incomingEdges)
          rootConsumers[root].insert(incoming.branch->getBlock());
        for (Block *consumer : rootConsumers[root])
          enqueueBlock(consumer);
        for (Block *successor : block.getSuccessors())
          enqueueBlock(successor);
      }
    }
  }
};

} // namespace
} // namespace talos
