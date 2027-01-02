//===- SimulationNativeRegionOptimization.cpp - Native region SSA -------===//

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Pass/PassManager.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMOPTIMIZENATIVEREGIONSPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"

namespace {

class OptimizeNativeFunctionRegionPass final
    : public PassWrapper<OptimizeNativeFunctionRegionPass,
                         OperationPass<sim::SimFuncOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(OptimizeNativeFunctionRegionPass)
  OptimizeNativeFunctionRegionPass() = default;
  OptimizeNativeFunctionRegionPass(
      const OptimizeNativeFunctionRegionPass &other)
      : PassWrapper(other) {}
  StringRef getArgument() const final {
    return "talos-sim-optimize-native-function-region";
  }
  void runOnOperation() override;

private:
  Statistic optimizedRegions{this, "optimized-regions",
                             "generated native region bodies optimized"};
  Statistic coalescedRoots{
      this, "coalesced-nba-roots",
      "native region roots forwarded to one boundary NBA stage"};
  Statistic eliminatedStages{
      this, "eliminated-nba-stages",
      "static native root-accumulator stage sites eliminated"};
};

struct RegionRoot {
  uint32_t commit;
  Value destination;
  Value base;
  uint64_t low;
  uint64_t width;
  Type valueType;
  schedule::NBASiteAttr representativeSite;
  Location representativeLocation;
  SmallVector<sim::SimNBAEnqueueOp> enqueues;
  SmallVector<NamedAttribute> representativeAttributes;
};

bool isRegionLocalAccumulator(sim::SimNBAEnqueueOp enqueue) {
  schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
  return site && !enqueue.getClockingOutputAttr() && !enqueue.getDelay() &&
         !site.getTiming() &&
         site.getStorage() == schedule::ComputeNBAStorageKind::RootAccumulator;
}

/// Replace repeated immediate assignments to one fixed NBA root in an
/// acyclic activation with SSA next state and one stage at the wait boundary.
/// Each replaced assignment is its own update event (IEEE 1800-2023 4.6(b)),
/// so only roots whose intermediate NBA values are unobservable qualify.
/// The bytecode image has already been frozen when this helper runs, so the
/// original sites remain the fallback implementation.
bool forwardRegionNextState(sim::SimFuncOp function,
                            const analysis::NBAMergeSafety &mergeSafety,
                            uint64_t &rootCount, uint64_t &stageCount) {
  Operation *suspension = nullptr;
  bool multipleSuspensions = false;
  function.walk([&](Operation *operation) {
    if (!sim::isSuspensionOp(operation))
      return;
    multipleSuspensions |= suspension != nullptr;
    suspension = operation;
  });
  if (multipleSuspensions || !suspension || suspension->getNumSuccessors() != 1)
    return false;
  Block *wait = suspension->getBlock();
  Block *activationEntry = suspension->getSuccessor(0);
  if (activationEntry == wait || activationEntry == &function.getBody().front())
    return false;

  // Collect the complete activation without crossing its suspension block.
  SmallVector<Block *> activation;
  SmallVector<Block *> pending{activationEntry};
  DenseSet<Block *> activationSet;
  while (!pending.empty()) {
    Block *block = pending.pop_back_val();
    if (block == wait || !activationSet.insert(block).second)
      continue;
    if (block->getParent() != &function.getBody() ||
        llvm::any_of(*block, [](Operation &operation) {
          return sim::isSuspensionOp(&operation);
        }))
      return false;
    activation.push_back(block);
    for (Block *successor : block->getSuccessors())
      if (successor != wait)
        pending.push_back(successor);
  }
  // Bound region size to limit phi traffic from accumulator staging. This is
  // a profitability limit; the CFG checks below establish legality.
  if (activation.empty() || activation.size() > 64)
    return false;

  // Require an acyclic region with explicit exits. Split mixed conditional
  // exits so next-state values reach an edge-local epilogue. Convergence SCCs
  // require a separate fixpoint loop.
  DenseMap<Block *, unsigned> indegree;
  for (Block *block : activation)
    indegree[block] = 0;
  for (Block *block : activation) {
    if (!isa<cf::BranchOp, cf::CondBranchOp>(block->getTerminator()))
      return false;
    if (block->getNumSuccessors() == 0)
      return false;
    for (Block *successor : block->getSuccessors()) {
      if (successor == wait) {
        if (auto branch = dyn_cast<cf::BranchOp>(block->getTerminator())) {
          if (branch.getDest() != wait)
            return false;
        } else {
          auto conditional = cast<cf::CondBranchOp>(block->getTerminator());
          if (conditional.getTrueDest() == wait &&
              conditional.getFalseDest() == wait)
            return false;
        }
        continue;
      }
      if (!activationSet.contains(successor))
        return false;
      ++indegree[successor];
    }
  }
  for (Block *block : activation)
    if (block != activationEntry)
      for (Block *predecessor : block->getPredecessors())
        if (!activationSet.contains(predecessor))
          return false;

  SmallVector<Block *> ready;
  for (Block *block : activation)
    if (indegree[block] == 0)
      ready.push_back(block);
  SmallVector<Block *> order;
  while (!ready.empty()) {
    Block *block = ready.pop_back_val();
    order.push_back(block);
    for (Block *successor : block->getSuccessors())
      if (successor != wait && --indegree[successor] == 0)
        ready.push_back(successor);
  }
  if (order.size() != activation.size() || order.front() != activationEntry)
    return false;

  // Independent next states are safe for identical or disjoint fixed slices.
  // Do not synthesize a full-root assignment: bits this activation never wrote
  // may be assigned by another process before the NBA barrier (LRM 4.9.4).
  // Overlapping slices and captured dynamic targets retain their original
  // staging order. The influence proof still excludes observable transients.
  SmallVector<RegionRoot> roots;
  DenseMap<uint32_t, SmallVector<unsigned>> rootsByCommit;
  DenseSet<uint32_t> rejected;
  for (Block *block : order)
    for (Operation &operation : block->without_terminator()) {
      auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(&operation);
      if (!enqueue || !enqueue.getSiteAttr())
        continue;
      schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
      Value base = enqueue.getDestination();
      uint64_t low = 0;
      while (auto extract = base.getDefiningOp<sim::SimRefExtractOp>()) {
        low += extract.getLowBit();
        base = extract.getInput();
      }
      auto argument = dyn_cast<BlockArgument>(base);
      auto width =
          analysis::getSimulationStorageBitWidth(enqueue.getValue().getType());
      if (!isRegionLocalAccumulator(enqueue) || !width || !argument ||
          argument.getOwner() != &function.getBody().front()) {
        rejected.insert(site.getCommit());
        continue;
      }
      auto &slices = rootsByCommit[site.getCommit()];
      RegionRoot *same = nullptr;
      for (unsigned index : slices) {
        RegionRoot &root = roots[index];
        if (root.base == base && root.low == low && root.width == *width &&
            root.valueType == enqueue.getValue().getType()) {
          same = &root;
          continue;
        }
        if (root.base != base ||
            (root.low < low + *width && low < root.low + root.width))
          rejected.insert(site.getCommit());
      }
      if (!same) {
        unsigned index = roots.size();
        slices.push_back(index);
        roots.push_back({site.getCommit(),
                         enqueue.getDestination(),
                         base,
                         low,
                         *width,
                         enqueue.getValue().getType(),
                         site,
                         enqueue.getLoc(),
                         {enqueue},
                         llvm::to_vector(enqueue->getDiscardableAttrs())});
        continue;
      }
      RegionRoot &root = *same;
      root.enqueues.push_back(enqueue);
      root.representativeSite = site;
      root.representativeLocation = enqueue.getLoc();
      root.representativeAttributes =
          llvm::to_vector(enqueue->getDiscardableAttrs());
    }
  llvm::erase_if(roots, [&](const RegionRoot &root) {
    return rejected.contains(root.commit) || root.enqueues.size() < 2 ||
           !mergeSafety.commitMayMerge(root.commit);
  });
  if (roots.empty())
    return false;

  DenseMap<Operation *, unsigned> rootByEnqueue;
  for (auto [rootIndex, root] : llvm::enumerate(roots))
    for (sim::SimNBAEnqueueOp enqueue : root.enqueues)
      rootByEnqueue[enqueue.getOperation()] = rootIndex;

  // Compute pruned SSA liveness independently for every root. An exit uses
  // every selected root; a block containing an enqueue defines (and therefore
  // kills the incoming value of) that root. Since the activation is acyclic,
  // one reverse topological sweep is sufficient. This avoids threading all
  // roots through a large state-machine CFG merely because they share a clock.
  DenseMap<Block *, SmallVector<bool>> defined;
  DenseMap<Block *, SmallVector<bool>> liveIn;
  DenseMap<Block *, SmallVector<bool>> liveOut;
  for (Block *block : order) {
    defined[block] = SmallVector<bool>(roots.size(), false);
    liveIn[block] = SmallVector<bool>(roots.size(), false);
    liveOut[block] = SmallVector<bool>(roots.size(), false);
    for (Operation &operation : block->without_terminator())
      if (auto found = rootByEnqueue.find(&operation);
          found != rootByEnqueue.end())
        defined[block][found->second] = true;
  }
  for (Block *block : llvm::reverse(order))
    for (unsigned root = 0; root != roots.size(); ++root) {
      bool out = llvm::is_contained(block->getSuccessors(), wait);
      for (Block *successor : block->getSuccessors())
        if (successor != wait)
          out |= liveIn[successor][root];
      liveOut[block][root] = out;
      liveIn[block][root] = out && !defined[block][root];
    }

  // Every internal merge receives (valid, next-value) for each selected root.
  // The activation entry starts with no pending assignment and the current
  // value as a typed poison-free placeholder. Standard CSE/LLVM forwarding can
  // merge that load with an existing region live-in.
  using RootState = std::pair<Value, Value>;
  using OptionalRootState = std::optional<RootState>;
  DenseMap<Block *, SmallVector<OptionalRootState>> incoming;
  OpBuilder builder(function.getContext());
  builder.setInsertionPointToStart(activationEntry);
  for (RegionRoot &root : roots)
    if (root.destination != root.base)
      root.destination = sim::SimRefExtractOp::create(
          builder, root.representativeLocation,
          sim::RefType::get(function.getContext(), root.valueType), root.base,
          root.low);
  SmallVector<OptionalRootState> initial(roots.size());
  for (auto [rootIndex, root] : llvm::enumerate(roots)) {
    if (!liveIn[activationEntry][rootIndex])
      continue;
    Value valid = arith::ConstantOp::create(
        builder, root.representativeLocation, builder.getI1Type(),
        builder.getBoolAttr(false));
    Value value = sim::SimRefLoadOp::create(
        builder, root.representativeLocation, root.valueType, root.destination);
    initial[rootIndex] = RootState{valid, value};
  }
  incoming[activationEntry] = std::move(initial);
  for (Block *block : order) {
    if (block == activationEntry)
      continue;
    SmallVector<OptionalRootState> state(roots.size());
    for (auto [rootIndex, root] : llvm::enumerate(roots)) {
      if (!liveIn[block][rootIndex])
        continue;
      BlockArgument valid =
          block->addArgument(builder.getI1Type(), root.representativeLocation);
      BlockArgument value =
          block->addArgument(root.valueType, root.representativeLocation);
      state[rootIndex] = RootState{valid, value};
    }
    incoming[block] = std::move(state);
  }

  DenseMap<Block *, SmallVector<OptionalRootState>> outgoing;
  for (Block *block : order) {
    SmallVector<OptionalRootState> state = incoming.lookup(block);
    for (Operation &operation :
         llvm::make_early_inc_range(block->without_terminator())) {
      auto found = rootByEnqueue.find(&operation);
      if (found == rootByEnqueue.end())
        continue;
      auto enqueue = cast<sim::SimNBAEnqueueOp>(&operation);
      builder.setInsertionPoint(enqueue);
      Value valid = arith::ConstantOp::create(builder, enqueue.getLoc(),
                                              builder.getI1Type(),
                                              builder.getBoolAttr(true));
      state[found->second] = RootState{valid, enqueue.getValue()};
      enqueue.erase();
    }
    outgoing[block] = state;

    Operation *terminator = block->getTerminator();
    if (auto branch = dyn_cast<cf::BranchOp>(terminator)) {
      if (branch.getDest() == wait)
        continue;
      SmallVector<Value> operands(branch.getDestOperands());
      for (unsigned root = 0; root != roots.size(); ++root)
        if (liveIn[branch.getDest()][root]) {
          assert(state[root] && "live-out root has no reaching definition");
          operands.push_back(state[root]->first);
          operands.push_back(state[root]->second);
        }
      builder.setInsertionPoint(branch);
      cf::BranchOp::create(builder, branch.getLoc(), branch.getDest(),
                           operands);
      branch.erase();
      continue;
    }
    // Every terminator was proven to be one of the two branch forms before
    // this rewrite began. Bailing out here would leave the erased enqueues
    // without their replacement epilogue, so this is an invariant, not a
    // rejection point.
    auto branch = cast<cf::CondBranchOp>(terminator);
    SmallVector<Value> trueOperands(branch.getTrueDestOperands());
    SmallVector<Value> falseOperands(branch.getFalseDestOperands());
    auto appendState = [&](Block *destination, SmallVectorImpl<Value> &values) {
      if (destination == wait)
        return;
      for (unsigned root = 0; root != roots.size(); ++root)
        if (liveIn[destination][root]) {
          assert(state[root] && "live-out root has no reaching definition");
          values.push_back(state[root]->first);
          values.push_back(state[root]->second);
        }
    };
    appendState(branch.getTrueDest(), trueOperands);
    appendState(branch.getFalseDest(), falseOperands);
    builder.setInsertionPoint(branch);
    cf::CondBranchOp::create(builder, branch.getLoc(), branch.getCondition(),
                             branch.getTrueDest(), trueOperands,
                             branch.getFalseDest(), falseOperands);
    branch.erase();
  }

  // Each exit stages at most one final value per root. This is the generated
  // NBA boundary epilogue; publication/commit remains owned by the existing
  // graph-ordered barrier and therefore retains four-state and VPI behavior.
  struct Exit {
    Block *block;
    SmallVector<Value> waitOperands;
  };
  SmallVector<Exit> exits;
  for (Block *block : order) {
    if (!llvm::is_contained(block->getSuccessors(), wait))
      continue;
    if (auto branch = dyn_cast<cf::BranchOp>(block->getTerminator())) {
      exits.push_back({block, SmallVector<Value>(branch.getDestOperands())});
    } else {
      auto conditional = cast<cf::CondBranchOp>(block->getTerminator());
      ValueRange operands = conditional.getTrueDest() == wait
                                ? conditional.getTrueDestOperands()
                                : conditional.getFalseDestOperands();
      exits.push_back({block, SmallVector<Value>(operands)});
    }
  }
  for (Exit &regionExit : exits) {
    Block *exit = regionExit.block;
    Block *test = new Block;
    function.getBody().push_back(test);
    Operation *terminator = exit->getTerminator();
    builder.setInsertionPoint(terminator);
    if (auto branch = dyn_cast<cf::BranchOp>(terminator)) {
      cf::BranchOp::create(builder, branch.getLoc(), test);
    } else {
      // The epilogue chain takes no arguments. Wait-block operands are held
      // in `waitOperands` and re-supplied on the branch that finally reaches
      // the wait block; only the other edge keeps its own operands here.
      auto conditional = cast<cf::CondBranchOp>(terminator);
      bool trueExits = conditional.getTrueDest() == wait;
      Block *trueDest = trueExits ? test : conditional.getTrueDest();
      Block *falseDest = trueExits ? conditional.getFalseDest() : test;
      ValueRange trueOperands =
          trueExits ? ValueRange{} : conditional.getTrueDestOperands();
      ValueRange falseOperands =
          trueExits ? conditional.getFalseDestOperands() : ValueRange{};
      cf::CondBranchOp::create(builder, conditional.getLoc(),
                               conditional.getCondition(), trueDest,
                               trueOperands, falseDest, falseOperands);
    }
    terminator->erase();
    for (auto [rootIndex, root] : llvm::enumerate(roots)) {
      Block *emit = new Block;
      function.getBody().push_back(emit);
      Block *next = new Block;
      function.getBody().push_back(next);
      OptionalRootState state = outgoing.lookup(exit)[rootIndex];
      assert(state && "NBA epilogue root has no reaching definition");
      builder.setInsertionPointToEnd(test);
      cf::CondBranchOp::create(builder, root.representativeLocation,
                               state->first, emit, ValueRange{}, next,
                               ValueRange{});
      builder.setInsertionPointToStart(emit);
      auto staged = sim::SimNBAEnqueueOp::create(
          builder, root.representativeLocation, state->second, root.destination,
          Value{}, root.representativeSite, IntegerAttr{});
      // Keep the representative's provenance, such as its Eval origin site.
      for (NamedAttribute attribute : root.representativeAttributes)
        staged->setAttr(attribute.getName(), attribute.getValue());
      cf::BranchOp::create(builder, root.representativeLocation, next);
      test = next;
    }
    builder.setInsertionPointToEnd(test);
    cf::BranchOp::create(builder, function.getLoc(), wait,
                         regionExit.waitOperands);
  }

  rootCount += roots.size();
  for (const RegionRoot &root : roots)
    stageCount += root.enqueues.size() - 1;
  return true;
}

void OptimizeNativeFunctionRegionPass::runOnOperation() {
  sim::SimFuncOp function = getOperation();
  if (!::talos::schedule::has<schedule::metadata::nativeRegionBody>(function))
    return;
  auto cached = getCachedParentAnalysis<analysis::NBAMergeSafety>(
      function->getParentOfType<sim::SimDesignOp>());
  if (!cached) {
    function.emitError(
        "native region optimization requires a frozen NBA proof");
    return signalPassFailure();
  }
  const auto &mergeSafety = cached->get();
  auto module = function->getParentOfType<ModuleOp>();
  auto scheduler = module
                       ? schedule::get<schedule::Field::NativeScheduler>(module)
                       : schedule::NativeSchedulerModeAttr{};
  bool retainDirectBody =
      scheduler &&
      scheduler.getValue() != schedule::NativeSchedulerMode::Generic;
  // Each update remains observable according to its own design's proof
  // (IEEE 1800-2023 4.6(b)), including when several designs share a module.
  if (!retainDirectBody)
    ::talos::schedule::remove<schedule::metadata::nativeRegionBody>(function);
  uint64_t roots = 0;
  uint64_t stages = 0;
  if (forwardRegionNextState(function, mergeSafety, roots, stages)) {
    ++optimizedRegions;
    coalescedRoots += roots;
    eliminatedStages += stages;
  }
}

class TalosSimOptimizeNativeRegionsPass final
    : public impl::TalosSimOptimizeNativeRegionsPassBase<
          TalosSimOptimizeNativeRegionsPass> {
public:
  void runOnOperation() override {
    auto design = getOperation();
    getAnalysis<analysis::NBAMergeSafety>();
    OpPassManager pipeline(sim::SimDesignOp::getOperationName());
    pipeline.nest<sim::SimFuncOp>().addPass(
        std::make_unique<OptimizeNativeFunctionRegionPass>());
    if (failed(runPipeline(pipeline, design)))
      signalPassFailure();
  }
};

} // namespace
} // namespace talos
