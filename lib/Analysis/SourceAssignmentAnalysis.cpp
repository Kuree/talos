//===- SourceAssignmentAnalysis.cpp - Assigned source variables -----------===//
#include "talos/Analysis/SourceAssignmentAnalysis.h"
#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/IR/SymbolTable.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include <algorithm>

using namespace mlir;

namespace talos::analysis {
namespace {

SmallVector<Operation *> getChildren(Operation *op) {
  SmallVector<Operation *> children;
  if (op->getNumRegions() && !op->getRegion(0).empty())
    for (Operation &child : op->getRegion(0).front())
      children.push_back(&child);
  return children;
}

bool isStatement(Operation *op) {
  return op->getName().getStringRef().starts_with("talos.sv.statement.");
}

bool isLoop(Operation *op) {
  return isa<ir::SVForLoopStatementOp, ir::SVRepeatLoopStatementOp,
             ir::SVForeachLoopStatementOp, ir::SVWhileLoopStatementOp,
             ir::SVDoWhileLoopStatementOp, ir::SVForeverLoopStatementOp>(op);
}

/// The places around a statement or expression that have facts of their own.
enum class Place : unsigned { Before, Head, Continue, After };

class PlaceAnchor final
    : public GenericLatticeAnchorBase<PlaceAnchor,
                                      std::pair<Operation *, unsigned>> {
public:
  using Base::Base;
  Location getLoc() const override { return getValue().first->getLoc(); }
  void print(raw_ostream &os) const override {
    os << "place " << getValue().second << " of "
       << getValue().first->getName();
  }
};

/// The segments of variables that every path to a place has assigned.
class AssignedState final : public AnalysisState {
public:
  using AnalysisState::AnalysisState;
  ChangeResult meet(const BitVector &other) {
    if (!reached) {
      reached = true;
      assigned = other;
      return ChangeResult::Change;
    }
    if (!assigned.test(other))
      return ChangeResult::NoChange;
    assigned &= other;
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override {
    os << (reached ? "assigned " : "unreached ") << assigned.count();
  }
  bool reached = false;
  BitVector assigned;
};

/// What the evaluation of one expression of a statement does.
struct Effects {
  /// Assigned by each complete evaluation.
  BitVector assigned;
  /// The same, but after everything else in the expression.
  BitVector assignedLast;
  bool reenters = false;
};

/// What a loop does for one set of assignments in it. An assignment sets the
/// fact `iteration`. The fact `loop` holds as long as each iteration that ended
/// has set it.
struct LoopFacts {
  unsigned iteration;
  unsigned loop;
  /// What the end of the loop assigns if `loop` still holds.
  BitVector assigned;
};

/// The expression of a statement, or of the function, that contains `op`.
Operation *getRootExpression(Operation *op, Operation *function) {
  while (Operation *parent = op->getParentOp()) {
    if (parent == function || isStatement(parent))
      return op;
    op = parent;
  }
  return op;
}

/// Whether each complete evaluation of `root` evaluates `op`. The operands of
/// `&&`, `||`, `->` and `?:` need not be (IEEE 1800-2023 11.3.5).
bool isAlwaysEvaluated(Operation *op, Operation *root) {
  for (; op != root; op = op->getParentOp()) {
    Operation *parent = op->getParentOp();
    if (auto binary = dyn_cast<ir::SVBinaryExpressionOp>(parent)) {
      using Binary = ir::SVBinaryOperator;
      if (llvm::is_contained({Binary::LogicalAnd, Binary::LogicalOr,
                              Binary::LogicalImplication},
                             binary.getOperatorKind()))
        return false;
    } else if (auto call = dyn_cast<ir::SVCallExpressionOp>(parent)) {
      // A system call, such as $bits, may not evaluate an argument (20.6.2).
      if (call.getIsSystemCall() || call.getIsBuiltinMethod())
        return false;
    } else if (!isa<ir::SVAssignmentExpressionOp, ir::SVConversionExpressionOp,
                    ir::SVUnaryExpressionOp>(parent)) {
      return false;
    }
  }
  return true;
}

class AssignmentDataflow final : public DataFlowAnalysis {
public:
  AssignmentDataflow(
      DataFlowSolver &solver, Operation *function, const BitVector &entry,
      const BitVector &padding, const DenseMap<Operation *, Effects> &effects,
      const DenseMap<Operation *, SmallVector<LoopFacts, 1>> &loops,
      const DenseSet<Operation *> &reentering,
      llvm::function_ref<std::optional<bool>(Operation *)> constant,
      llvm::function_ref<bool(Operation *)> enters)
      : DataFlowAnalysis(solver), function(function), entry(entry),
        padding(padding), effects(effects), loops(loops),
        reentering(reentering), constant(constant), enters(enters) {
    registerAnchorKind<PlaceAnchor>();
  }

  LogicalResult initialize(Operation *) override {
    flow(function, Place::Before, entry);
    // Each visit subscribes to the facts that it uses.
    visitOperation(function);
    function->walk<WalkOrder::PreOrder>([&](Operation *op) {
      if (op != function && isStatement(op))
        visitOperation(op);
    });
    return success();
  }

  LogicalResult visit(ProgramPoint *point) override {
    visitOperation(point->getNextOp());
    return success();
  }

private:
  AssignedState *state(Operation *op, Place place) {
    return getOrCreate<AssignedState>(getLatticeAnchor<PlaceAnchor>(
        std::pair<Operation *, unsigned>(op, unsigned(place))));
  }
  void flow(Operation *op, Place place, const BitVector &facts) {
    AssignedState *target = state(op, place);
    propagateIfChanged(target, target->meet(facts));
  }

  /// The facts at a place, for the visit of `user`, or none if no path that is
  /// known so far reaches it.
  std::optional<BitVector> read(Operation *user, Operation *op, Place place) {
    const AssignedState *source = getOrCreateFor<AssignedState>(
        getProgramPointBefore(user),
        getLatticeAnchor<PlaceAnchor>(
            std::pair<Operation *, unsigned>(op, unsigned(place))));
    if (!source->reached)
      return std::nullopt;
    return source->assigned;
  }

  /// Evaluates an expression, which may be only a part of it unless `complete`.
  void evaluate(Operation *root, BitVector &facts, bool complete = true) {
    flow(root, Place::Before, facts);
    auto found = effects.find(root);
    if (found == effects.end())
      return;
    if (found->second.reenters)
      facts = padding;
    else if (complete)
      facts |= found->second.assigned;
    if (complete)
      facts |= found->second.assignedLast;
  }

  /// Leaves `op` normally with `facts`: its successor in the sequence, or the
  /// statement around it that it ends, gets them. Each statement so depends on
  /// its own facts only, and a change costs the same in long sequences.
  void finish(Operation *op, const BitVector &facts) {
    while (true) {
      flow(op, Place::After, facts);
      if (op == function)
        return;
      Operation *parent = op->getParentOp();
      if (isSequence(parent)) {
        if (Operation *next = getStatement(op->getNextNode())) {
          flow(next, Place::Before, facts);
          return;
        }
      } else if (isLoop(parent)) {
        flow(parent, Place::Continue, facts);
        return;
      } else if (!isa<ir::SVConditionalStatementOp, ir::SVCaseStatementOp,
                      ir::SVPatternCaseStatementOp>(parent)) {
        return;
      }
      op = parent;
    }
  }

  bool isSequence(Operation *op) const {
    if (op == function || isa<ir::SVStatementListOp>(op))
      return true;
    auto block = dyn_cast<ir::SVBlockStatementOp>(op);
    return block &&
           block.getBlockKind() == ir::SVStatementBlockKind::Sequential;
  }

  /// `op` or the first statement after it. Declarations of symbols are none.
  static Operation *getStatement(Operation *op) {
    while (op && !isStatement(op))
      op = op->getNextNode();
    return op;
  }

  void visitOperation(Operation *op) {
    std::optional<BitVector> before = read(op, op, Place::Before);
    if (!before)
      return;
    BitVector facts = std::move(*before);
    SmallVector<Operation *> children = getChildren(op);
    if (isSequence(op)) {
      Operation *first = children.empty() ? nullptr : children.front();
      if (Operation *statement = getStatement(first))
        flow(statement, Place::Before, facts);
      else
        finish(op, facts);
      return;
    }
    if (isa<ir::SVExpressionStatementOp>(op)) {
      for (Operation *child : children)
        evaluate(child, facts);
      finish(op, facts);
      return;
    }
    if (isa<ir::SVReturnStatementOp>(op)) {
      for (Operation *child : children)
        evaluate(child, facts);
      finish(function, facts);
      return;
    }
    if (isa<ir::SVBreakStatementOp, ir::SVContinueStatementOp>(op)) {
      Operation *loop = op->getParentOp();
      while (loop != function && !isLoop(loop) &&
             !isa<ir::SVRandSequenceStatementOp>(loop))
        loop = loop->getParentOp();
      // A break in a production ends the randsequence statement (18.17.6).
      if (isa<ir::SVContinueStatementOp>(op) && isLoop(loop))
        flow(loop, Place::Continue, facts);
      else
        finish(loop, facts);
      return;
    }
    if (auto disable = dyn_cast<ir::SVDisableStatementOp>(op)) {
      for (Operation *parent = op->getParentOp(); parent != function;
           parent = parent->getParentOp())
        if (auto block = dyn_cast<ir::SVBlockStatementOp>(parent);
            block && block.getBlockPathAttr() &&
            block.getBlockPathAttr() == disable.getTargetPathAttr()) {
          finish(block, facts);
          return;
        }
      // It ends the function, or is a disable of something else.
      finish(function, facts);
      finish(op, facts);
      return;
    }
    if (auto conditional = dyn_cast<ir::SVConditionalStatementOp>(op)) {
      visitConditional(conditional, children, facts);
      return;
    }
    if (auto statement = dyn_cast<ir::SVCaseStatementOp>(op)) {
      if (auto layout = statement.getLayout()) {
        evaluate(layout->selector(), facts);
        for (size_t item = 0; item < size_t(statement.getItemCount()); ++item)
          for (Operation *label : layout->labels(item))
            evaluate(label, facts, /*complete=*/false);
        for (Operation *body : layout->statements())
          flow(body, Place::Before, facts);
        if (!statement.getHasDefault())
          finish(op, facts);
        return;
      }
    }
    if (auto statement = dyn_cast<ir::SVPatternCaseStatementOp>(op)) {
      if (auto layout = statement.getLayout()) {
        evaluate(layout->selector(), facts);
        for (size_t item = 0; item < size_t(statement.getItemCount()); ++item) {
          evaluate(layout->pattern(item), facts, /*complete=*/false);
          if (Operation *filter = layout->filter(item))
            evaluate(filter, facts, /*complete=*/false);
        }
        for (Operation *body : layout->statements())
          flow(body, Place::Before, facts);
        if (!statement.getHasDefault())
          finish(op, facts);
        return;
      }
    }
    if (isLoop(op) && visitLoop(op, children, facts))
      return;
    // Any other statement may execute any part of itself any number of times.
    if (reentering.contains(op))
      facts = padding;
    for (Operation *child : children) {
      // What a part assigns is not certain, so nothing uses its facts.
      if (!isa<SymbolOpInterface>(child))
        flow(child, Place::Before, facts);
    }
    finish(op, facts);
  }

  void visitConditional(ir::SVConditionalStatementOp op,
                        ArrayRef<Operation *> children, BitVector &facts) {
    ArrayRef<Operation *> statements =
        children.take_back(1 + size_t(op.getHasElse()));
    ArrayRef<Operation *> conditions = children.drop_back(statements.size());
    std::optional<bool> value;
    if (conditions.size() == 1)
      value = constant(conditions.front());
    // A later `&&&` condition is evaluated only if those before it are true.
    for (auto [index, condition] : llvm::enumerate(conditions))
      evaluate(condition, facts, /*complete=*/index == 0);
    if (value.value_or(true))
      flow(statements.front(), Place::Before, facts);
    if (value.value_or(false))
      return;
    if (op.getHasElse())
      flow(statements.back(), Place::Before, facts);
    else
      finish(op, facts);
  }

  bool visitLoop(Operation *op, ArrayRef<Operation *> children,
                 BitVector &facts) {
    ArrayRef<LoopFacts> parts;
    if (auto found = loops.find(op); found != loops.end())
      parts = found->second;
    auto enter = [&](BitVector current) {
      for (const LoopFacts &part : parts)
        current.set(part.loop);
      flow(op, Place::Head, current);
    };
    auto iterate = [&](BitVector current) {
      for (const LoopFacts &part : parts)
        current.reset(part.iteration);
      flow(children.back(), Place::Before, current);
    };
    // The facts after the iterations that ended so far.
    auto readNext = [&] {
      std::optional<BitVector> next = read(op, op, Place::Continue);
      if (next)
        for (const LoopFacts &part : parts)
          if (!next->test(part.iteration))
            next->reset(part.loop);
      return next;
    };
    auto leave = [&](BitVector current) {
      for (const LoopFacts &part : parts)
        if (current.test(part.loop))
          current |= part.assigned;
      finish(op, current);
    };
    Operation *condition = nullptr;
    ArrayRef<Operation *> steps;
    bool testsFirst = true;
    bool runs = enters && enters(op);
    if (auto loop = dyn_cast<ir::SVForLoopStatementOp>(op)) {
      size_t initializers = loop.getInitializerCount();
      size_t stepCount = loop.getStepCount();
      size_t conditions = loop.getHasCondition() ? 1 : 0;
      if (children.size() != initializers + conditions + stepCount + 1)
        return false;
      for (Operation *initializer : children.take_front(initializers))
        evaluate(initializer, facts);
      if (conditions)
        condition = children[initializers];
      steps = children.slice(initializers + conditions, stepCount);
    } else if (isa<ir::SVForeverLoopStatementOp>(op)) {
      if (children.size() != 1)
        return false;
    } else {
      if (children.size() != 2)
        return false;
      if (isa<ir::SVWhileLoopStatementOp>(op)) {
        condition = children.front();
      } else if (isa<ir::SVDoWhileLoopStatementOp>(op)) {
        condition = children.front();
        testsFirst = false;
      } else {
        // The count of a repeat and the array of a foreach. The body may not
        // run at all, and runs again without a new evaluation.
        evaluate(children.front(), facts);
        enter(facts);
        std::optional<BitVector> head = read(op, op, Place::Head);
        if (!head)
          return true;
        // The zero-trip edge is distinct from a normal exit after the
        // body. A break reaches the exit directly (12.7.2, 12.7.3).
        if (!runs)
          leave(*head);
        iterate(*head);
        if (auto next = readNext()) {
          if (runs)
            leave(*next);
          flow(op, Place::Head, *next);
        }
        return true;
      }
    }
    enter(facts);
    auto test = [&](BitVector &current) {
      std::optional<bool> value = true;
      if (condition) {
        value = constant(condition);
        evaluate(condition, current);
      }
      if (!value.value_or(false))
        leave(current);
      return value.value_or(true);
    };
    std::optional<BitVector> head = read(op, op, Place::Head);
    if (head && runs && condition) {
      // The first test must succeed. Later tests can exit with the facts
      // from the completed iteration, before the join with the entry.
      evaluate(condition, *head);
      iterate(*head);
    } else if (head && (!testsFirst || test(*head))) {
      iterate(*head);
    }
    if (auto next = readNext()) {
      for (Operation *step : steps)
        evaluate(step, *next);
      if ((testsFirst && !runs) || test(*next))
        flow(op, Place::Head, *next);
    }
    return true;
  }

  Operation *function;
  const BitVector &entry;
  const BitVector &padding;
  const DenseMap<Operation *, Effects> &effects;
  const DenseMap<Operation *, SmallVector<LoopFacts, 1>> &loops;
  const DenseSet<Operation *> &reentering;
  llvm::function_ref<std::optional<bool>(Operation *)> constant;
  llvm::function_ref<bool(Operation *)> enters;
};

} // namespace

SourceAssignmentAnalysis::SourceAssignmentAnalysis(
    Operation *function, ArrayRef<Variable> variables,
    ArrayRef<Access> accesses, ArrayRef<LoopWrite> loopWrites,
    const DenseSet<Operation *> &reentries,
    llvm::function_ref<std::optional<bool>(Operation *)> constant,
    llvm::function_ref<bool(Operation *)> enters)
    : earlier(variables.size()) {
  // The bounds of the accesses divide each variable into segments, which are
  // assigned and read only as a whole.
  auto getEnd = [&](const Access &access) {
    uint64_t width = variables[access.variable].width;
    assert(access.low < width && "access outside of the variable");
    return access.low + std::min(access.width, width - access.low);
  };
  SmallVector<SmallVector<uint64_t>> bounds;
  for (const Variable &variable : variables) {
    bounds.push_back({0, variable.width});
    for (auto [low, end] : variable.padding)
      bounds.back().append({low, end});
  }
  for (const LoopWrite &write : loopWrites)
    for (auto [low, end] : write.ranges)
      bounds[write.variable].append({low, end});
  for (const Access &access : accesses)
    bounds[access.variable].append({access.low, getEnd(access)});
  SmallVector<unsigned> first;
  unsigned segments = 0;
  for (SmallVector<uint64_t> &list : bounds) {
    llvm::sort(list);
    list.erase(llvm::unique(list), list.end());
    first.push_back(segments);
    segments += list.size() - 1;
  }
  auto getSegments = [&](unsigned variable, uint64_t low, uint64_t end) {
    ArrayRef<uint64_t> list = bounds[variable];
    unsigned from = llvm::lower_bound(list, low) - list.begin();
    unsigned to = llvm::lower_bound(list, end) - list.begin();
    return std::pair(first[variable] + from, first[variable] + to);
  };

  // The facts of the loops follow those of the segments.
  unsigned facts = segments;
  DenseMap<Operation *, SmallVector<LoopFacts, 1>> loops;
  SmallVector<unsigned> firstLoopFact;
  for (const LoopWrite &write : loopWrites) {
    firstLoopFact.push_back(facts);
    facts += 2 * write.loops.size();
  }
  for (auto [write, fact] : llvm::zip_equal(loopWrites, firstLoopFact))
    for (auto [depth, loop] : llvm::enumerate(write.loops)) {
      LoopFacts &part = loops[loop].emplace_back();
      part.iteration = fact + 2 * depth;
      part.loop = part.iteration + 1;
      part.assigned.resize(facts);
      if (depth + 1 != write.loops.size()) {
        // The end of the loop is a part of an iteration of the next one.
        part.assigned.set(part.iteration + 2);
        continue;
      }
      for (auto [low, end] : write.ranges) {
        auto [from, to] = getSegments(write.variable, low, end);
        part.assigned.set(from, to);
      }
    }

  BitVector padding(facts);
  for (auto [index, variable] : llvm::enumerate(variables))
    for (auto [low, end] : variable.padding) {
      auto [from, to] = getSegments(index, low, end);
      padding.set(from, to);
    }
  BitVector entry = padding;
  for (auto [index, variable] : llvm::enumerate(variables))
    if (variable.assignedAtEntry) {
      auto [from, to] = getSegments(index, 0, variable.width);
      entry.set(from, to);
    }

  DenseMap<Operation *, Effects> effects;
  auto getEffects = [&](Operation *root) -> Effects & {
    Effects &entry = effects[root];
    entry.assigned.resize(facts);
    entry.assignedLast.resize(facts);
    return entry;
  };
  // The statements that contain such a call.
  DenseSet<Operation *> reentering;
  for (Operation *call : reentries) {
    getEffects(getRootExpression(call, function)).reenters = true;
    for (Operation *op = call; op && op != function; op = op->getParentOp())
      reentering.insert(op);
  }
  auto addWrite = [&](Operation *op, unsigned from, unsigned to) {
    Operation *root = getRootExpression(op, function);
    if (!isAlwaysEvaluated(op, root))
      return;
    Effects &effect = getEffects(root);
    // An assignment stores after its right-hand side is evaluated.
    (op == root ? effect.assignedLast : effect.assigned).set(from, to);
  };
  for (const Access &access : accesses) {
    if (!access.isWrite)
      continue;
    auto [from, to] = getSegments(access.variable, access.low, getEnd(access));
    addWrite(access.op, from, to);
  }
  for (auto [write, fact] : llvm::zip_equal(loopWrites, firstLoopFact))
    for (Operation *op : write.ops)
      addWrite(op, fact, fact + 1);

  DataFlowSolver solver;
  solver.load<AssignmentDataflow>(function, entry, padding, effects, loops,
                                  reentering, constant, enters);
  if (failed(solver.initializeAndRun(function))) {
    earlier.set();
    return;
  }

  auto isAssigned = [&](Operation *op, Place place, unsigned from,
                        unsigned to) -> std::optional<bool> {
    const auto *state =
        solver.lookupState<AssignedState>(solver.getLatticeAnchor<PlaceAnchor>(
            std::pair<Operation *, unsigned>(op, unsigned(place))));
    if (!state || !state->reached)
      return std::nullopt;
    return state->assigned.find_first_unset_in(from, to) == -1;
  };
  for (auto [index, variable] : llvm::enumerate(variables))
    if (variable.neededAtReturn) {
      auto [from, to] = getSegments(index, 0, variable.width);
      if (!isAssigned(function, Place::After, from, to).value_or(true))
        earlier.set(index);
    }
  for (const Access &access : accesses) {
    if (access.isWrite || earlier[access.variable])
      continue;
    auto [from, to] = getSegments(access.variable, access.low, getEnd(access));
    Operation *op = getRootExpression(access.op, function);
    // Another part of the expression may call the function first.
    if (auto found = effects.find(op);
        found != effects.end() && found->second.reenters) {
      earlier.set(access.variable);
      continue;
    }
    // An expression without its own facts takes those of its statement.
    // If the statement itself is unreachable, there is no read on this path.
    std::optional<bool> assigned;
    while (op) {
      assigned = isAssigned(op, Place::Before, from, to);
      if (assigned || isStatement(op) || op == function)
        break;
      op = op->getParentOp();
    }
    if (!assigned.value_or(op && isStatement(op)))
      earlier.set(access.variable);
  }
}

} // namespace talos::analysis
