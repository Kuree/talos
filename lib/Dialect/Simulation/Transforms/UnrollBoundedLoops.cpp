//===- UnrollBoundedLoops.cpp - Expose bounded combinational CFGs --------===//

#include "talos/Analysis/BoundedLoopAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Dialect/Simulation/Transforms/PromoteLocalViews.h"
#include "talos/Transforms/GreedyRewrite.h"

#include "mlir/Analysis/CFGLoopInfo.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Transforms/CSE.h"
#include "mlir/Transforms/FoldUtils.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"
#include "mlir/Transforms/Mem2Reg.h"
#include "mlir/Transforms/SROA.h"
#include "llvm/ADT/DenseSet.h"

#include <optional>
#include <vector>

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMUNROLLBOUNDEDLOOPSPASS
#define GEN_PASS_DEF_TALOSSIMMARKBOUNDEDLOOPSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

using analysis::BoundedLoop;
using analysis::recognizeBoundedLoop;

// The closed-form proof establishes termination; replication additionally
// needs an exact count of at most 64 fixed-width steps. For a dependent inner
// loop, the envelope gives a conservative count for budgeting the whole nest.
std::optional<unsigned> countTrips(const BoundedLoop &loop) {
  APInt value = loop.init;
  unsigned trips = 0;
  while (arith::applyCmpPredicate(loop.predicate, value, loop.limit)) {
    if (trips == 64)
      return std::nullopt;
    ++trips;
    value = loop.isAdd ? value + loop.stride : value - loop.stride;
  }
  return trips;
}

struct LoopNest {
  Block *header;
  uint64_t operations;
  uint64_t construction;
  uint64_t originalCost;
  std::vector<LoopNest> children;
};

Value createInductionConstant(OpBuilder &builder, Location location, Type type,
                              const APInt &value) {
  if (auto logic = dyn_cast<sim::LogicType>(type)) {
    auto integer = builder.getIntegerType(logic.getWidth());
    return sim::SimLogicConstantOp::create(
        builder, location, logic, builder.getIntegerAttr(integer, value),
        builder.getIntegerAttr(integer, APInt::getZero(logic.getWidth())));
  }
  return arith::ConstantOp::create(builder, location, type,
                                   builder.getIntegerAttr(type, value));
}

struct InitializerFunnel {
  struct Edge {
    Operation *terminator;
    unsigned successor;
  };
  Block *header;
  unsigned argument;
  APInt initial;
  SmallVector<Edge> edges;
};

// CFGLoopInfo merges a procedural recurrence with an enclosing process loop
// when initial entry and resume both branch straight to its induction header.
// Partition the incoming edges by a common known initializer, leaving exactly
// one possible recurrence edge. This is only a normalization candidate: the
// existing recognizer must still prove its test, step, finite CFG and SSA.
SmallVector<InitializerFunnel> planInitializerFunnels(CFGLoop *loop) {
  if (llvm::none_of(loop->getBlocks(), [](Block *block) {
        return sim::isSuspensionOp(block->getTerminator());
      }))
    return {};
  Block *header = loop->getHeader();
  auto condition = dyn_cast<cf::CondBranchOp>(header->getTerminator());
  if (!condition)
    return {};
  SmallVector<Value, 2> tested;
  Value test = condition.getCondition();
  if (auto compare = test.getDefiningOp<arith::CmpIOp>()) {
    // Integer comparisons can put the induction on either side.
    tested = {compare.getLhs(), compare.getRhs()};
  } else {
    if (auto truth = test.getDefiningOp<sim::SimLogicIsTrueOp>())
      test = truth.getInput();
    if (auto compare = test.getDefiningOp<sim::SimLogicCompareOp>())
      test = compare.getLhs();
    if (auto fromBits = test.getDefiningOp<sim::SimLogicFromBitsOp>())
      test = fromBits.getInput();
    tested.push_back(test);
  }
  SmallVector<BlockArgument, 2> inductions;
  for (Value value : tested)
    if (auto argument = dyn_cast<BlockArgument>(value);
        argument && argument.getOwner() == header &&
        isa<IntegerType, sim::LogicType>(argument.getType()) &&
        !llvm::is_contained(inductions, argument))
      inductions.push_back(argument);
  auto knownInitializer = [](Value value) -> std::optional<APInt> {
    APInt bits;
    if (matchPattern(value, m_ConstantInt(&bits)))
      return bits;
    if (auto constant = value.getDefiningOp<sim::SimLogicConstantOp>();
        constant && constant.getUnknown().isZero())
      return constant.getValue();
    return std::nullopt;
  };
  SmallVector<InitializerFunnel> plans;
  for (BlockArgument argument : inductions) {
    InitializerFunnel plan{header, argument.getArgNumber(), APInt(), {}};
    std::optional<APInt> initial;
    unsigned recurrenceEdges = 0;
    bool externalEntry = false, internalEntry = false, rejected = false;
    for (auto edge = header->pred_begin(); edge != header->pred_end(); ++edge) {
      Operation *terminator = (*edge)->getTerminator();
      unsigned successor = edge.getSuccessorIndex();
      Value incoming;
      if (auto branch = dyn_cast<cf::BranchOp>(terminator))
        incoming = branch.getDestOperands()[plan.argument];
      else if (auto branch = dyn_cast<cf::CondBranchOp>(terminator)) {
        auto operands = successor == 0 ? branch.getTrueDestOperands()
                                       : branch.getFalseDestOperands();
        incoming = operands[plan.argument];
      } else {
        rejected = true;
        break;
      }
      if (auto bits = knownInitializer(incoming)) {
        if (initial && *initial != *bits) {
          rejected = true;
          break;
        }
        initial = *bits;
        plan.edges.push_back({terminator, successor});
        (loop->contains(*edge) ? internalEntry : externalEntry) = true;
      } else if (isa<cf::BranchOp>(terminator) && loop->contains(*edge)) {
        ++recurrenceEdges;
      } else {
        rejected = true;
        break;
      }
    }
    if (!rejected && externalEntry && internalEntry && recurrenceEdges == 1) {
      plan.initial = *initial;
      plans.push_back(std::move(plan));
    }
  }
  return plans;
}

Block *materializeInitializerFunnel(const InitializerFunnel &plan,
                                    const IRMapping &mapping) {
  Block *header = mapping.lookup(plan.header);
  auto *funnel = new Block;
  header->getParent()->getBlocks().insert(header->getIterator(), funnel);
  for (BlockArgument argument : header->getArguments())
    funnel->addArgument(argument.getType(), argument.getLoc());
  OpBuilder builder(funnel, funnel->end());
  SmallVector<Value> operands(funnel->getArguments());
  BlockArgument induction = header->getArgument(plan.argument);
  // IEEE 1800-2023 4.6, 9.4.2 and 12.7.1: forward each edge's carried
  // values and preserve every effect, recurrence and suspension edge. Only
  // the identical typed initializer is rematerialized, never a design load.
  // Its constant must stay visible to the recurrence proof after the funnel.
  operands[plan.argument] = createInductionConstant(
      builder, induction.getLoc(), induction.getType(), plan.initial);
  cf::BranchOp::create(builder, header->getTerminator()->getLoc(), header,
                       operands);
  for (const auto &edge : plan.edges)
    mapping.lookup(edge.terminator)->setSuccessor(funnel, edge.successor);
  return header;
}

// Construction has a separate hard ceiling, not a profitability cutoff. It
// bounds a disposable expansion even if all of it could fold away. Verilator's
// --unroll-stmts default bounds a nest's unrolled output at 30000 AST nodes;
// one replicated operation is about one such node.
constexpr uint64_t maximumConstruction = 30000;

std::optional<LoopNest> planNest(CFGLoop *natural, ArrayRef<BoundedLoop> bounds,
                                 const DenseSet<Operation *> &latches,
                                 uint64_t maximumSize) {
  auto loop = recognizeBoundedLoop(natural->getHeader(), latches,
                                   /*forMarking=*/false, bounds);
  if (!loop)
    return std::nullopt;
  auto trips = countTrips(*loop);
  if (!trips)
    return std::nullopt;
  LoopNest nest{loop->header, loop->operations, 0, 0, {}};
  for (Block *block : loop->blocks)
    for (Operation &op : *block)
      nest.originalCost += analysis::getSimulationOperationCost(op);
  // Each replicated header also gets an explicit induction constant.
  uint64_t body = loop->operations + 1;
  for (CFGLoop *child : natural->getSubLoops()) {
    auto inner = planNest(child, bounds, latches, maximumSize);
    if (!inner || inner->operations > body)
      return std::nullopt;
    body -= inner->operations;
    // Outer-first replication initially copies the original child, before
    // expanding it. A zero-trip child can shrink dramatically; budgeting only
    // its final expansion would miss that intermediate construction. Bound
    // both forms, including descendants, before addition/multiplication.
    uint64_t childSize = std::max(inner->operations, inner->construction);
    if (childSize > maximumSize || body > maximumSize - childSize)
      return std::nullopt;
    body += childSize;
    nest.children.push_back(std::move(*inner));
  }
  // Source blocks coexist with their copies until remapping is complete. A
  // conditional entry needs a funnel, and replacing the test briefly retains
  // both terminators. Include those operations in the construction ceiling.
  uint64_t overhead = loop->operations + loop->header->getOperations().size() +
                      1 + static_cast<unsigned>(!loop->entry) + 1;
  if (overhead > maximumSize ||
      (*trips && body > (maximumSize - overhead) / *trips))
    return std::nullopt;
  nest.construction = *trips * body + overhead;
  return nest;
}

SmallVector<IRMapping> replicateLoop(BoundedLoop &loop, unsigned trips) {
  Block *header = loop.header;
  cf::BranchOp entry = loop.entry, latch = loop.latch;
  ArrayRef<Block *> blocks = loop.blocks;
  // Recognition already proved every external entry's induction value and
  // all exits/wrap semantics. Funnel only the selected edges; an untaken
  // conditional entry must never execute even the zero-trip header effects.
  if (!entry) {
    SmallVector<std::pair<Operation *, unsigned>> edges;
    for (Block *predecessor : header->getPredecessors()) {
      auto *terminator = predecessor->getTerminator();
      if (terminator == latch.getOperation())
        continue;
      for (unsigned index = 0; index != terminator->getNumSuccessors(); ++index)
        if (terminator->getSuccessor(index) == header)
          edges.emplace_back(terminator, index);
    }
    auto *funnel = new Block;
    header->getParent()->getBlocks().insert(header->getIterator(), funnel);
    for (BlockArgument argument : header->getArguments())
      funnel->addArgument(argument.getType(), argument.getLoc());
    OpBuilder builder(header->getParent()->getContext());
    builder.setInsertionPointToEnd(funnel);
    entry = cf::BranchOp::create(builder, loop.condition.getLoc(), header,
                                 funnel->getArguments());
    for (auto [terminator, index] : edges)
      terminator->setSuccessor(funnel, index);
  }
  SmallVector<IRMapping> mappings(trips + 1);
  APInt induction = loop.init;
  Region *region = header->getParent();
  for (unsigned iteration = 0; iteration <= trips; ++iteration) {
    IRMapping &mapping = mappings[iteration];
    for (Block *block : blocks) {
      if (iteration == trips && block != header)
        continue;
      auto *copy = new Block;
      region->getBlocks().insert(header->getIterator(), copy);
      mapping.map(block, copy);
      for (BlockArgument arg : block->getArguments())
        mapping.map(arg, copy->addArgument(arg.getType(), arg.getLoc()));
    }
    // Make each induction binding explicit before cloning uses. This exposes
    // dependent inner bounds and packed indices without relying on CFG cleanup.
    // IEEE 1800-2023 4.6, 11.6.1 and 12.7.1: recognition proves an exact,
    // fixed-width sequence with no X/Z induction bits. Keep that width and
    // empty unknown plane while cloning every iteration's effects in order.
    OpBuilder constants(header->getParent()->getContext());
    constants.setInsertionPointToStart(mapping.lookup(header));
    Value constant =
        createInductionConstant(constants, loop.induction.getLoc(),
                                loop.induction.getType(), induction);
    mapping.map(loop.induction, constant);
    induction = loop.isAdd ? induction + loop.stride : induction - loop.stride;
    for (Block *block : blocks) {
      if (iteration == trips && block != header)
        continue;
      Block *copy = mapping.lookup(block);
      for (Operation &op : *block) {
        Operation *cloned = op.clone();
        copy->push_back(cloned);
        mapping.map(op.getResults(), cloned->getResults());
      }
    }
    // Remap after every definition exists; source block layout need not be
    // dominance order (e.g. a latch can precede one arm of a conditional).
    for (Block *block : blocks) {
      if (iteration == trips && block != header)
        continue;
      for (Operation &op : *mapping.lookup(block)) {
        for (OpOperand &operand : op.getOpOperands())
          operand.set(mapping.lookupOrDefault(operand.get()));
        for (BlockOperand &successor : op.getBlockOperands())
          successor.set(mapping.lookupOrDefault(successor.get()));
      }
    }
    auto branch =
        cast<cf::CondBranchOp>(mapping.lookup(header)->getTerminator());
    OpBuilder builder(branch);
    cf::BranchOp::create(builder, branch.getLoc(),
                         iteration == trips ? branch.getFalseDest()
                                            : branch.getTrueDest(),
                         iteration == trips ? branch.getFalseDestOperands()
                                            : branch.getTrueDestOperands());
    branch.erase();
  }
  for (unsigned iteration = 0; iteration < trips; ++iteration)
    cast<cf::BranchOp>(
        mappings[iteration].lookup(latch->getBlock())->getTerminator())
        .setDest(mappings[iteration + 1].lookup(header));
  entry.setDest(mappings.front().lookup(header));
  for (Block *block : blocks)
    block->dropAllReferences();
  for (Block *block : blocks)
    block->dropAllDefinedValueUses();
  for (Block *block : blocks)
    block->erase();
  return mappings;
}

// Work on a disposable function so a nest is either completely replicated or
// left intact. This also covers dependent bounds that fail to become constants
// after outer replication; a termination envelope alone never removes a test.
bool unrollNest(sim::SimFuncOp function, const LoopNest &nest,
                const IRMapping &mapping) {
  // Fold only expressions whose operands are all constants. General
  // canonicalization can change the recurrence shape (e.g. i + 0) or merge a
  // pending child header. Keep those structures until the whole nest commits.
  auto isAllConstantOperands = [](Operation *op) {
    return op->getNumResults() && op->getNumOperands() &&
           llvm::all_of(op->getOperands(), [](Value operand) {
             auto *definition = operand.getDefiningOp();
             return definition && definition->hasTrait<OpTrait::ConstantLike>();
           });
  };
  OperationFolder folder(function.getContext());
  SmallVector<Operation *> worklist;
  DenseSet<Operation *> queued;
  for (Block &block : function.getBody())
    for (Operation &op : block)
      if (isAllConstantOperands(&op)) {
        worklist.push_back(&op);
        queued.insert(&op);
      }
  while (!worklist.empty()) {
    Operation *op = worklist.pop_back_val();
    queued.erase(op);
    if (!isAllConstantOperands(op))
      continue;
    SmallVector<Operation *, 4> users;
    for (Operation *user : op->getUsers())
      if (user != op)
        users.push_back(user);
    if (succeeded(folder.tryToFold(op))) {
      for (Operation *user : users)
        if (isAllConstantOperands(user) && queued.insert(user).second)
          worklist.push_back(user);
    }
  }
  auto bounds = analysis::analyzeBoundedLoops(function.getBody());
  DenseSet<Operation *> latches;
  for (const auto &bound : bounds)
    latches.insert(bound.latch);
  auto loop = recognizeBoundedLoop(mapping.lookup(nest.header), latches);
  if (!loop || loop->initValue || loop->limitValue)
    return false;
  auto trips = countTrips(*loop);
  if (!trips)
    return false;
  // Save all descendant header mappings before erasing this copy of the nest.
  std::vector<LoopNest> children = nest.children;
  auto remap = [&](LoopNest &node, const auto &self) -> void {
    node.header = mapping.lookup(node.header);
    for (auto &child : node.children)
      self(child, self);
  };
  for (auto &child : children)
    remap(child, remap);
  auto copies = replicateLoop(*loop, *trips);
  for (unsigned iteration = 0; iteration < *trips; ++iteration)
    for (const auto &child : children)
      if (!unrollNest(function, child, copies[iteration]))
        return false;
  return true;
}

// Evaluate the actual simplifications enabled by replication: sparse CFG
// constants, dead guards, declared-index views, scalar replacement, promotion,
// and CSE. Both the baseline and candidate use this same normalization, so
// unrelated pre-existing dead code cannot subsidize an expensive nest.
LogicalResult simplifyCandidate(sim::SimFuncOp function,
                                const FrozenRewritePatternSet &patterns,
                                const DataLayout &layout) {
  {
    DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
    solver.load<dataflow::DeadCodeAnalysis>();
    solver.load<dataflow::SparseConstantPropagation>();
    if (failed(solver.initializeAndRun(function)))
      return failure();
    SmallVector<std::pair<Value, dataflow::ConstantValue>> constants;
    auto record = [&](Value value) {
      auto *state =
          solver.lookupState<dataflow::Lattice<dataflow::ConstantValue>>(value);
      if (state && !state->getValue().isUninitialized() &&
          state->getValue().getConstantValue())
        constants.emplace_back(value, state->getValue());
    };
    function.walk([&](Block *block) {
      for (Value argument : block->getArguments())
        record(argument);
      for (Operation &op : *block)
        if (!op.hasTrait<OpTrait::ConstantLike>())
          for (Value result : op.getResults())
            record(result);
    });
    OperationFolder folder(function.getContext());
    for (auto &[value, fact] : constants) {
      Value constant = folder.getOrCreateConstant(
          value.getParentBlock(), fact.getConstantDialect(),
          fact.getConstantValue(), value.getType());
      if (constant)
        value.replaceAllUsesWith(constant);
    }
  }
  // Match the production canonicalizer. Aggressive block merging can replace
  // distinct static reference accesses with a reference phi, obscuring their
  // roots from scheduling and undoing the purpose of exposing static indices.
  GreedyRewriteConfig config;
  config.setRegionSimplificationLevel(GreedySimplifyRegionLevel::Normal);
  // Dead values threaded through a long replicated chain can need more rounds
  // than the driver allows. As for the canonicalizer, that only leaves a less
  // simplified and so more expensive body.
  (void)applyReachablePatternsGreedily(function, patterns, config);
  (void)promoteLocalViews(function);
  OpBuilder builder(function.getContext());
  SmallVector<DestructurableAllocationOpInterface> aggregates;
  function.walk([&](DestructurableAllocationOpInterface op) {
    aggregates.push_back(op);
  });
  (void)tryToDestructureMemorySlots(aggregates, builder, layout);
  (void)promoteLocalViews(function);
  SmallVector<PromotableAllocationOpInterface> slots;
  function.walk(
      [&](PromotableAllocationOpInterface op) { slots.push_back(op); });
  DominanceInfo dominance(function);
  (void)tryToPromoteMemorySlots(slots, builder, layout, dominance);
  (void)applyReachablePatternsGreedily(function, patterns, config);
  IRRewriter rewriter(function.getContext());
  dominance.invalidate();
  eliminateCommonSubExpressions(rewriter, dominance, function);
  return success();
}

// The independently replicable nests of `loops`. A process resume cycle
// contains separate activations: its nested procedural loops are independent
// decisions, while an ordinary unbounded outer loop remains a single refused
// nest.
SmallVector<CFGLoop *> collectNestRoots(CFGLoopInfo &loops) {
  SmallVector<CFGLoop *> roots;
  auto collect = [&](CFGLoop *loop, const auto &self) -> void {
    if (llvm::any_of(loop->getBlocks(), [](Block *block) {
          return sim::isSuspensionOp(block->getTerminator());
        })) {
      for (CFGLoop *child : loop->getSubLoops())
        self(child, self);
    } else
      roots.push_back(loop);
  };
  for (CFGLoop *loop : loops)
    collect(loop, collect);
  return roots;
}

class TalosSimUnrollBoundedLoopsPass
    : public impl::TalosSimUnrollBoundedLoopsPassBase<
          TalosSimUnrollBoundedLoopsPass> {
  using Base::Base;
  Statistic unrolledNests{this, "unrolled-nests", "Complete nests replicated"};
  Statistic simplifiedCost{this, "simplified-cost",
                           "Weighted operation cost removed after replication"};
  void runOnOperation() override {
    sim::SimFuncOp function = getOperation();
    if (!maximumLoopSize || function.isExternal() ||
        function.getBody().hasOneBlock() ||
        llvm::is_contained({sim::EntryKind::RootInitializer,
                            sim::EntryKind::Initial, sim::EntryKind::Final,
                            sim::EntryKind::PortInitialize},
                           function.getEntryKind()))
      return;
    RewritePatternSet canonical(function.getContext());
    for (RegisteredOperationName name :
         function.getContext()->getRegisteredOperations())
      if (name.getDialectNamespace() == "arith" ||
          name.getDialectNamespace() == "cf" ||
          name.getDialectNamespace() == "simulation")
        name.getCanonicalizationPatterns(canonical, function.getContext());
    FrozenRewritePatternSet patterns(std::move(canonical));
    DataLayout layout = DataLayout::closest(function);
    DenseSet<Block *> refused;
    while (!function.getBody().hasOneBlock()) {
      auto bounds = analysis::analyzeBoundedLoops(function.getBody());
      DenseSet<Operation *> latches;
      for (const auto &loop : bounds)
        latches.insert(loop.latch);
      DominanceInfo dominance(function);
      CFGLoopInfo loops(dominance.getDomTree(&function.getBody()));
      SmallVector<CFGLoop *> roots = collectNestRoots(loops);
      std::optional<uint64_t> baselineCost;
      auto commitCandidate = [&](sim::SimFuncOp copy,
                                 const LoopNest &nest) -> FailureOr<bool> {
        if (!baselineCost) {
          OwningOpRef<sim::SimFuncOp> baseline(
              cast<sim::SimFuncOp>(function->clone()));
          if (failed(simplifyCandidate(*baseline, patterns, layout)))
            return failure();
          baselineCost = analysis::getSimulationOperationCost(*baseline);
        }
        uint64_t expandedCost = analysis::getSimulationOperationCost(copy);
        if (failed(simplifyCandidate(copy, patterns, layout)))
          return failure();
        uint64_t reducedCost = analysis::getSimulationOperationCost(copy);
        uint64_t cost = nest.originalCost;
        if (reducedCost >= *baselineCost)
          cost += reducedCost - *baselineCost;
        else
          cost -= std::min(cost, *baselineCost - reducedCost);
        if (cost > maximumLoopSize)
          return false;
        ++unrolledNests;
        simplifiedCost += expandedCost - std::min(expandedCost, reducedCost);
        function.getBody().takeBody(copy.getBody());
        refused.clear();
        return true;
      };
      bool changed = false;
      for (CFGLoop *root : roots) {
        if (refused.contains(root->getHeader()))
          continue;
        auto nest = planNest(root, bounds, latches, maximumConstruction);
        if (!nest) {
          refused.insert(root->getHeader());
          continue;
        }
        IRMapping mapping;
        OwningOpRef<sim::SimFuncOp> copy(
            cast<sim::SimFuncOp>(function->clone(mapping)));
        if (!unrollNest(*copy, *nest, mapping)) {
          refused.insert(root->getHeader());
          continue;
        }
        auto committed = commitCandidate(*copy, *nest);
        if (failed(committed))
          return signalPassFailure();
        if (!*committed) {
          refused.insert(root->getHeader());
          continue;
        }
        // Cleanup may fold a sibling header or expose another dependent bound.
        // All decisions refer to this new revision of the body.
        changed = true;
        break;
      }
      if (!changed)
        for (CFGLoop *natural : loops.getLoopsInPreorder()) {
          for (const auto &plan : planInitializerFunnels(natural)) {
            auto committed = unrollFunnel(function, plan, commitCandidate);
            if (failed(committed))
              return signalPassFailure();
            if (*committed) {
              changed = true;
              break;
            }
          }
          if (changed)
            break;
        }
      if (!changed) {
        auto committed = unrollWithDedicatedLatches(commitCandidate);
        if (failed(committed))
          return signalPassFailure();
        changed = *committed;
      }
      if (!changed)
        break;
    }
  }

private:
  /// Replicate the nest that `plan`'s initializer funnel exposes in a
  /// disposable copy of `source`. Normalize only that copy: failed
  /// termination, SSA or profitability checks leave the CFG unchanged. With
  /// `within`, only a funnelled loop containing one of those `source` blocks
  /// is tried; the others plan as they did without them.
  template <typename Commit>
  FailureOr<bool> unrollFunnel(sim::SimFuncOp source,
                               const InitializerFunnel &plan, Commit &commit,
                               ArrayRef<Block *> within = {}) {
    IRMapping mapping;
    OwningOpRef<sim::SimFuncOp> copy(
        cast<sim::SimFuncOp>(source->clone(mapping)));
    Block *header = materializeInitializerFunnel(plan, mapping);
    auto bounds = analysis::analyzeBoundedLoops(copy->getBody());
    DenseSet<Operation *> latches;
    for (const auto &bound : bounds)
      latches.insert(bound.latch);
    DominanceInfo dominance(*copy);
    CFGLoopInfo loops(dominance.getDomTree(&copy->getBody()));
    CFGLoop *procedural = loops.getLoopFor(header);
    if (!procedural || procedural->getHeader() != header)
      return false;
    if (!within.empty() && llvm::none_of(within, [&](Block *block) {
          return procedural->contains(mapping.lookup(block));
        }))
      return false;
    auto nest = planNest(procedural, bounds, latches,
                         // The new constant and branch coexist with the
                         // disposable replicated nest.
                         maximumConstruction - 2);
    if (!nest)
      return false;
    IRMapping identity;
    for (Block &block : copy->getBody())
      identity.map(&block, &block);
    if (!unrollNest(*copy, *nest, identity))
      return false;
    return commit(*copy, *nest);
  }

  /// A nest whose outer latch canonicalization folded into an inner loop's
  /// exit edge, e.g. `for (i...; ++i) for (j = i + 1; ...)` after `++i` and
  /// `i + 1` were merged, is refused for lack of a plain latch. Restore the
  /// latches (createDedicatedLatches) on a disposable copy and try the nests
  /// they complete there, directly or through an initializer funnel where a
  /// process loop shares the outer header. Only a nest that then replicates
  /// profitably is committed; otherwise the CFG is left unchanged.
  template <typename Commit>
  FailureOr<bool> unrollWithDedicatedLatches(Commit &commit) {
    sim::SimFuncOp function = getOperation();
    if (!analysis::hasConditionalBackedges(function.getBody()))
      return false;
    OwningOpRef<sim::SimFuncOp> latched(
        cast<sim::SimFuncOp>(function->clone()));
    SmallVector<cf::BranchOp> restored =
        analysis::createDedicatedLatches(latched->getBody());
    auto bounds = analysis::analyzeBoundedLoops(latched->getBody());
    DenseSet<Operation *> latches;
    for (const auto &bound : bounds)
      latches.insert(bound.latch);
    DominanceInfo dominance(*latched);
    CFGLoopInfo loops(dominance.getDomTree(&latched->getBody()));
    // Only a loop holding a restored latch can plan differently than before.
    auto restores = [&](CFGLoop *loop) {
      return llvm::any_of(restored, [&](cf::BranchOp latch) {
        return loop->contains(latch->getBlock());
      });
    };
    for (CFGLoop *root : collectNestRoots(loops)) {
      if (!restores(root))
        continue;
      auto nest = planNest(root, bounds, latches, maximumConstruction);
      if (!nest)
        continue;
      IRMapping mapping;
      OwningOpRef<sim::SimFuncOp> copy(
          cast<sim::SimFuncOp>((*latched)->clone(mapping)));
      if (!unrollNest(*copy, *nest, mapping))
        continue;
      FailureOr<bool> committed = commit(*copy, *nest);
      if (failed(committed) || *committed)
        return committed;
    }
    SmallVector<Block *> latchBlocks;
    for (cf::BranchOp latch : restored)
      latchBlocks.push_back(latch->getBlock());
    for (CFGLoop *natural : loops.getLoopsInPreorder()) {
      if (!restores(natural))
        continue;
      // A process loop holds every restored latch; the funnelled procedural
      // loop must hold one itself to plan differently than before.
      for (const auto &plan : planInitializerFunnels(natural)) {
        FailureOr<bool> committed =
            unrollFunnel(*latched, plan, commit, latchBlocks);
        if (failed(committed) || *committed)
          return committed;
      }
    }
    return false;
  }
};

// Record the termination proof for every bounded induction loop, including the
// ones replication refused. It only stops the compute graph from having to
// assume that a remaining CFG backedge might never exit. The only IR change is
// a split edge: a latch block restored where that proves a loop
// (createProvenDedicatedLatches).
class TalosSimMarkBoundedLoopsPass
    : public impl::TalosSimMarkBoundedLoopsPassBase<
          TalosSimMarkBoundedLoopsPass> {
  void runOnOperation() override {
    sim::SimFuncOp function = getOperation();
    if (function.getBody().empty())
      return;
    // A repeated run must not retain proofs invalidated by intervening edits.
    function.walk([&](Operation *operation) {
      ::talos::schedule::remove<schedule::metadata::boundedLoopLatch>(
          operation);
      ::talos::schedule::remove<schedule::metadata::boundedLoopHeader>(
          operation);
    });
    UnitAttr marker = UnitAttr::get(&getContext());
    // A latch that canonicalization folded into an inner loop's exit edge is
    // restored only where that proves the loop; otherwise the IR is unchanged.
    auto loops = analysis::createProvenDedicatedLatches(function.getBody());
    for (const auto &loop : loops) {
      ::talos::schedule::set<schedule::metadata::boundedLoopLatch>(loop.latch,
                                                                   marker);
      ::talos::schedule::set<schedule::metadata::boundedLoopHeader>(
          loop.condition, marker);
    }
    if (!loops.empty() && native::has<native::DebugTiming>(
                              function->getParentOfType<ModuleOp>())) {
      // The diagnostic engine serializes output from concurrent function
      // passes.
      emitRemark(function.getLoc())
          << "talos bounded loops: proven=" << loops.size()
          << " actor=" << function.getSymName();
    }
  }
};
} // namespace
} // namespace talos
