//===- SpecializeWaits.cpp - Ordinary waits on selected signals -----------===//

#include "talos/Analysis/WaitStabilityAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"

using namespace mlir;

namespace talos {
#define GEN_PASS_DEF_TALOSSIMSPECIALIZEWAITSPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {

/// The true edge of a checked interface selection (IEEE 1800-2023 25.9).
struct Choice {
  sim::SimVirtualInterfaceScopeOp scope;
  uint64_t id;
  sim::SimContextStorageOp signal;
  std::optional<uint64_t> guard;
};

static std::optional<Choice> getChoice(cf::CondBranchOp branch,
                                       sim::SimRefLoadOp read) {
  if (!branch || branch.getTrueDest() != read->getBlock() ||
      branch.getFalseDest() == read->getBlock())
    return std::nullopt;
  auto cmp = branch.getCondition().getDefiningOp<arith::CmpIOp>();
  if (!cmp || cmp.getPredicate() != arith::CmpIPredicate::eq)
    return std::nullopt;
  Value signal = read.getReference();
  if (auto arg = dyn_cast<BlockArgument>(signal)) {
    if (arg.getOwner() != read->getBlock())
      return std::nullopt;
    signal = branch.getTrueDestOperands()[arg.getArgNumber()];
  }
  auto storage = signal.getDefiningOp<sim::SimContextStorageOp>();
  if (!storage || !read.getResult().getType().isInteger(1))
    return std::nullopt;
  for (unsigned i : {0u, 1u}) {
    auto scope =
        cmp->getOperand(i).getDefiningOp<sim::SimVirtualInterfaceScopeOp>();
    APInt id;
    if (scope && matchPattern(cmp->getOperand(1 - i), m_ConstantInt(&id)) &&
        !id.isZero())
      return Choice{scope, id.getZExtValue(), storage, std::nullopt};
  }
  return std::nullopt;
}

/// Match every load to the corresponding load at entry, substituting the
/// observer's captures. A list of dependencies alone does not identify which
/// scope selects which storage (25.9).
static bool sameReceiver(Value actual, Value observed,
                         sim::SimObserverBindOp bind, Block *entry,
                         DenseSet<Operation *> &reads) {
  while (true) {
    if (auto arg = dyn_cast<BlockArgument>(observed)) {
      unsigned index = arg.getArgNumber();
      return arg.getOwner() == entry && index &&
             index <= bind.getCaptures().size() &&
             actual == bind.getCaptures()[index - 1];
    }
    Operation *op = observed.getDefiningOp();
    Operation *other = actual.getDefiningOp();
    if (!other || op->getName() != other->getName())
      return false;
    if (auto field = dyn_cast<sim::SimClassFieldRefOp>(op)) {
      if (field.getField() != cast<sim::SimClassFieldRefOp>(other).getField())
        return false;
    } else if (isa<sim::SimManagedLoadOp, sim::SimRefLoadOp>(op)) {
      reads.insert(op);
    } else if (auto storage = dyn_cast<sim::SimContextStorageOp>(op)) {
      return storage.getId() == cast<sim::SimContextStorageOp>(other).getId();
    } else
      return false;
    actual = other->getOperand(0);
    observed = op->getOperand(0);
  }
}

static bool bookkeeping(Operation *op) {
  return isa<sim::SimManagedWatchOp, sim::SimClassFieldRefOp,
             sim::SimManagedIsNullOp, sim::SimObserverBindOp,
             sim::SimContextStorageOp, sim::SimVirtualInterfaceScopeOp,
             arith::CmpIOp>(op) ||
         op->hasTrait<OpTrait::ConstantLike>();
}

using Selection = SmallVector<Choice, 2>;

/// Follow the comparison chain in execution order. Every edge to the load
/// must be a success of that chain. The final miss still runs the original
/// diagnostic, even for a singleton (25.9).
static Selection getSelection(sim::SimRefLoadOp load) {
  Selection choices;
  Block *merge = load->getBlock();
  auto preds = merge->getPredecessors();
  if (preds.empty())
    return {};
  auto first = getChoice(
      dyn_cast<cf::CondBranchOp>((*preds.begin())->getTerminator()), load);
  if (!first)
    return {};
  Block *head = first->scope->getBlock();
  Block *test = head;
  auto count = std::distance(preds.begin(), preds.end());
  for (auto i = 0; i < count; ++i) {
    // Bound the linear dispatch and the number of new suspension sites.
    if (choices.size() == 8)
      return {};
    auto branch = dyn_cast<cf::CondBranchOp>(test->getTerminator());
    auto choice = getChoice(branch, load);
    if (!choice || choice->scope != first->scope ||
        !choice->signal->getBlock()->isEntryBlock() ||
        llvm::any_of(choices, [&](Choice c) { return c.id == choice->id; }))
      return {};
    if (test != head)
      for (Operation &op : test->without_terminator())
        if (!bookkeeping(&op))
          return {};
    choices.push_back(*choice);
    test = branch.getFalseDest();
    if (i + 1 != count && test->getSinglePredecessor() != branch->getBlock())
      return {};
  }
  return choices;
}

static bool matchesEvaluator(SymbolTable &symbols, Value value,
                             Selection &choices, bool guard) {
  auto bind = value.getDefiningOp<sim::SimObserverBindOp>();
  if (!bind)
    return false;
  auto fn = symbols.lookup<sim::SimFuncOp>(bind.getEvaluator());
  if (!fn || fn.isExternal() || fn.getEntryKind() != sim::EntryKind::Observer)
    return false;
  Block *entry = &fn.getBody().front();
  auto branch = dyn_cast<cf::CondBranchOp>(entry->getTerminator());
  if (!branch)
    return false;
  Block *success = branch.getTrueDest();
  auto ret = dyn_cast<sim::SimReturnOp>(success->getTerminator());
  if (!ret || ret->getNumOperands() != 1)
    return false;
  auto load = ret->getOperand(0).getDefiningOp<sim::SimRefLoadOp>();
  if (!load)
    return false;
  auto targets = getSelection(load);
  DenseSet<Operation *> reads;
  if (targets.size() != choices.size() ||
      targets.front().scope->getBlock() != entry ||
      !sameReceiver(choices.front().scope.getInput(),
                    targets.front().scope.getInput(), bind, entry, reads))
    return false;
  for (Choice &choice : choices) {
    auto it = llvm::find_if(
        targets, [&](Choice target) { return target.id == choice.id; });
    if (it == targets.end())
      return false;
    if (guard)
      choice.guard = it->signal.getId();
    else if (it->signal.getId() != choice.signal.getId())
      return false;
  }
  for (Block *block : {entry, success})
    for (Operation &op : block->without_terminator())
      if (&op != load && !reads.contains(&op) && !bookkeeping(&op) &&
          !isa<sim::SimObserverManagedReadOp, sim::SimBytesConstantOp>(op))
        return false;
  return true;
}

/// No intervening write, including one in the serial prefix, between
/// obtaining the receiver and arming. The encounter may rematerialize
/// watches for an entire chain of class properties.
static bool uninterrupted(sim::SimVirtualInterfaceScopeOp scope,
                          sim::SimRefLoadOp load,
                          sim::SimSuspendObserveOp wait) {
  Value value = scope.getInput();
  Operation *first = scope;
  while (Operation *op = value.getDefiningOp()) {
    if (!isa<sim::SimManagedLoadOp, sim::SimRefLoadOp, sim::SimClassFieldRefOp>(
            op))
      break;
    if (isa<sim::SimManagedLoadOp, sim::SimRefLoadOp>(op)) {
      if (op->getBlock() != scope->getBlock())
        return false;
      first = op;
    }
    value = op->getOperand(0);
  }
  for (Operation *op = first; !op->hasTrait<OpTrait::IsTerminator>();
       op = op->getNextNode())
    if (!bookkeeping(op) && !isa<sim::SimManagedLoadOp, sim::SimRefLoadOp>(op))
      return false;
  SmallVector<Block *> pending{wait->getBlock()};
  DenseSet<Block *> seen;
  while (!pending.empty()) {
    Block *block = pending.pop_back_val();
    if (!seen.insert(block).second)
      continue;
    for (Operation &op : *block)
      if (&op != load && &op != wait && !bookkeeping(&op) &&
          !isa<sim::SimManagedLoadOp, cf::CondBranchOp, cf::BranchOp>(op))
        return false;
    if (block != load->getBlock())
      llvm::append_range(pending, block->getPredecessors());
  }
  return seen.contains(load->getBlock());
}

struct EdgeWait {
  sim::SimSuspendObserveOp wait;
  sim::EdgeKind edge;
  Selection choices;

  void rewrite() {
    Location loc = wait.getLoc();
    Block *body = wait.getContinuation();
    OpBuilder builder(wait);
    auto operands = wait.getContinuationOperands();
    SmallVector<Location> locs(operands.size(), loc);
    SmallVector<APInt> cases;
    SmallVector<Block *> arms;
    for (Choice choice : choices) {
      Block *arm =
          choices.size() == 1 ? wait->getBlock() : builder.createBlock(body);
      // Separate resume IDs let the plan identify the one watch that owns
      // this arrival even when the controlled statement is shared (9.4.2).
      Block *resume = builder.createBlock(body, operands.getTypes(), locs);
      cf::BranchOp::create(builder, loc, body, resume->getArguments());
      if (choices.size() == 1)
        builder.setInsertionPoint(wait);
      else {
        builder.setInsertionPointToEnd(arm);
        arms.push_back(arm);
        cases.emplace_back(64, choice.id);
      }
      Operation *suspend;
      if (choice.guard) {
        // IEEE 1800-2023 9.4.2.3: the edge samples this address. The
        // guard neither wakes the process nor freezes at registration.
        auto ctx = wait->getParentRegion()->front().getArgument(0);
        Value guard = sim::SimContextStorageOp::create(
            builder, loc, choice.signal.getType(), ctx, *choice.guard);
        suspend = sim::SimSuspendEdgeIffOp::create(
            builder, loc, edge, choice.signal, guard, operands,
            schedule::ContinuationSiteAttr{}, wait.getResumeRegionAttr(),
            resume);
      } else
        suspend = sim::SimSuspendEdgeOp::create(
            builder, loc, edge, choice.signal, operands,
            schedule::ContinuationSiteAttr{}, wait.getResumeRegionAttr(),
            resume);
      schedule::set<schedule::Field::ProceduralEventWait>(
          suspend, builder.getUnitAttr());
    }
    if (!arms.empty()) {
      builder.setInsertionPoint(wait);
      // Only successful scope checks reach the merge. Reuse that scope,
      // without loading the receiver a second time.
      Block *last = arms.pop_back_val();
      cases.pop_back();
      SmallVector<ValueRange> args(arms.size());
      cf::SwitchOp::create(builder, loc, choices.front().scope, last,
                           ValueRange{}, cases, arms, args);
    }
    auto bind =
        wait.getPrimaries().front().getDefiningOp<sim::SimObserverBindOp>();
    auto guard = wait.getConditions().empty()
                     ? sim::SimObserverBindOp{}
                     : wait.getConditions()
                           .front()
                           .getDefiningOp<sim::SimObserverBindOp>();
    wait.erase();
    if (guard && guard != bind && guard->use_empty())
      guard.erase();
    if (bind->use_empty())
      bind.erase();
  }
};

class TalosSimSpecializeWaitsPass final
    : public impl::TalosSimSpecializeWaitsPassBase<
          TalosSimSpecializeWaitsPass> {
  void runOnOperation() override {
    auto design = getOperation();
    if (!design
             .walk([](sim::SimVirtualInterfaceScopeOp) {
               return WalkResult::interrupt();
             })
             .wasInterrupted())
      return;
    SymbolTable symbols(design);
    auto &stable = getAnalysis<analysis::WaitStabilityAnalysis>();
    SmallVector<EdgeWait> edges;
    // At most two extra blocks per choice, 1024 per design. No copies
    // of the controlled statement or the code following it.
    unsigned budget = 512;
    design.walk([&](sim::SimSuspendObserveOp wait) {
      if (!budget || wait.getSiteAttr() || wait.getEdges().size() != 1 ||
          wait.getConditionCount() > 1 ||
          (wait.getConditionCount() && wait.getConditionIndices()[0] != 0) ||
          wait->getParentOfType<sim::SimFuncOp>().getHomeRegion() !=
              sim::EventRegion::Active)
        return;
      auto edge = static_cast<sim::EdgeKind>(wait.getEdges()[0]);
      if (edge != sim::EdgeKind::Posedge && edge != sim::EdgeKind::Negedge)
        return;
      auto load =
          wait.getInitialValues().front().getDefiningOp<sim::SimRefLoadOp>();
      if (!load)
        return;
      auto choices = getSelection(load);
      if (choices.empty() || choices.size() > budget)
        return;
      auto scope = choices.front().scope;
      if (!stable.isStable(scope.getInput()) ||
          !uninterrupted(scope, load, wait) ||
          !matchesEvaluator(symbols, wait.getPrimaries().front(), choices,
                            false) ||
          (wait.getConditionCount() &&
           !matchesEvaluator(symbols, wait.getConditions().front(), choices,
                             true)))
        return;
      budget -= choices.size();
      edges.push_back({wait, edge, std::move(choices)});
    });
    for (auto &edge : edges)
      edge.rewrite();
  }
};
} // namespace
} // namespace talos
