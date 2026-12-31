//===- LoopWindows.cpp - Selects in loops with constant bounds ------------===//

#include "LoopWindows.h"
#include "talos/Dialect/ForeachLoopMetadata.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/Support/CheckedArithmetic.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <cstdlib>
#include <limits>

using namespace mlir;

namespace talos::simlowering {

static StringAttr getReferencedVariable(Operation *op) {
  auto symbol = op->getAttrOfType<SymbolRefAttr>("referenced_symbol");
  return symbol ? symbol.getLeafReference() : StringAttr{};
}

/// Whether the integral type of `expression` can represent `value`.
static bool fits(Operation *expression, int64_t value) {
  auto type = expression->getAttrOfType<TypeAttr>("semantic_type");
  auto width = type ? getSemanticPackedWidth(type.getValue()) : std::nullopt;
  if (!width || !*width)
    return false;
  if (isSignedExpression(expression))
    return *width >= 64 || llvm::isIntN(*width, value);
  return value >= 0 && (*width >= 64 || llvm::isUIntN(*width, value));
}

static std::optional<int64_t> constant(Operation *op) {
  auto value = getConstantIndex(op);
  if (!value || op->walk([](semantic::SVCallExpressionOp) {
                    return WalkResult::interrupt();
                  }).wasInterrupted())
    return std::nullopt;
  return value->trySExtValue();
}

/// Accept only uses that consume a value. In particular an actual argument
/// can be an alias unless the callee's formal is input-only (13.5.1, 13.5.2).
bool LoopWindows::isPlainRead(Operation *use) const {
  if (!isa<semantic::SVNamedValueExpressionOp>(use))
    return false;
  Operation *parent = use->getParentOp();
  if (isa<semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(parent))
    return getChildren(parent).front() != use;
  if (isa<semantic::SVAssignmentExpressionOp>(parent)) {
    auto sides = getChildren(parent);
    return sides.size() >= 2 && sides.back() == use;
  }
  if (isa<semantic::SVCallExpressionOp>(parent))
    return isInputCallArgument(use);
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(parent)) {
    using Unary = semantic::SVUnaryOperator;
    auto kind = unary.getOperatorKind();
    return kind != Unary::Preincrement && kind != Unary::Predecrement &&
           kind != Unary::Postincrement && kind != Unary::Postdecrement;
  }
  return isa<semantic::SVBinaryExpressionOp,
             semantic::SVConditionalExpressionOp,
             semantic::SVConversionExpressionOp, semantic::SVVariableSymbolOp,
             semantic::SVReturnStatementOp>(parent);
}

using Binary = semantic::SVBinaryOperator;

/// A single increment or decrement, including i += k and i = i - k.
static std::optional<int64_t> getStep(Operation *step, StringAttr variable) {
  SmallVector<Operation *> operands = getChildren(step);
  if (operands.empty() ||
      !isa<semantic::SVNamedValueExpressionOp>(operands[0]) ||
      getReferencedVariable(operands[0]) != variable)
    return std::nullopt;
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(step)) {
    using Unary = semantic::SVUnaryOperator;
    auto kind = unary.getOperatorKind();
    if (kind == Unary::Preincrement || kind == Unary::Postincrement)
      return 1;
    if (kind == Unary::Predecrement || kind == Unary::Postdecrement)
      return -1;
    return std::nullopt;
  }
  auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(step);
  if (!assignment || operands.size() != 2 || assignment.getHasTimingControl() ||
      assignment.getAssignmentKind() != semantic::SVAssignmentKind::Blocking)
    return std::nullopt;
  auto rhs = dyn_cast<semantic::SVBinaryExpressionOp>(operands[1]);
  if (!rhs ||
      rhs->getAttr("semantic_type") != operands[0]->getAttr("semantic_type"))
    return std::nullopt;
  auto args = getChildren(rhs);
  if (args.size() != 2 ||
      !(isa<semantic::SVLValueReferenceExpressionOp>(args[0]) ||
        getReferencedVariable(args[0]) == variable))
    return std::nullopt;
  auto amount = constant(args[1]);
  if (amount && rhs.getOperatorKind() == Binary::Subtract)
    return llvm::checkedSub<int64_t>(0, *amount);
  return rhs.getOperatorKind() == Binary::Add ? amount : std::nullopt;
}

static StringAttr getForHeaderVariable(semantic::SVForLoopStatementOp loop) {
  Operation *decl = loop->getPrevNode();
  if (!isa_and_nonnull<semantic::SVVariableDeclStatementOp>(decl))
    return {};
  return getReferencedVariable(decl);
}

std::optional<LoopWindows::Loop>
LoopWindows::analyze(semantic::SVForLoopStatementOp loop) {
  // The implicit scope contains exactly the declarations of the header
  // followed by the for statement (12.7.1).
  Operation *decl = loop->getPrevNode();
  Operation *scope = loop->getParentOp();
  if (isa<semantic::SVStatementListOp>(scope))
    scope = scope->getParentOp();
  auto block = dyn_cast<semantic::SVBlockStatementOp>(scope);
  if (!block || !block.getIsImplicitLoopScope() ||
      !loop.getHasLocalVariables() ||
      !isa_and_nonnull<semantic::SVVariableDeclStatementOp>(decl) ||
      decl->getPrevNode() || loop.getInitializerCount() ||
      !loop.getHasCondition() || loop.getStepCount() != 1)
    return std::nullopt;
  auto children = getChildren(loop);
  StringAttr variable = getReferencedVariable(decl);
  if (children.size() != 3 || !variable)
    return std::nullopt;
  auto comparison = dyn_cast<semantic::SVBinaryExpressionOp>(children[0]);
  auto args = getChildren(children[0]);
  if (!comparison || args.size() != 2 ||
      !isa<semantic::SVNamedValueExpressionOp>(args[0]) ||
      getReferencedVariable(args[0]) != variable ||
      isSignedExpression(args[0]) != isSignedExpression(args[1]))
    return std::nullopt;

  // Initializers can be on symbols outside the statement tree. Check all
  // uses in the function, including the actuals of calls in those symbols.
  if (declarationsAndWrites.empty())
    function->walk([&](Operation *op) {
      if (auto symbol = dyn_cast<semantic::SVVariableSymbolOp>(op))
        declarationsAndWrites[symbol.getSymNameAttr()].push_back(op);
      else if (StringAttr name = getReferencedVariable(op);
               name && !isPlainRead(op))
        declarationsAndWrites[name].push_back(op);
    });
  semantic::SVVariableSymbolOp counter;
  for (Operation *op : declarationsAndWrites[variable]) {
    if (op == decl || children[1]->isAncestor(op))
      continue;
    if (counter || !isa<semantic::SVVariableSymbolOp>(op))
      return std::nullopt;
    counter = cast<semantic::SVVariableSymbolOp>(op);
  }
  if (!counter ||
      counter.getLifetime() != semantic::SVVariableLifetime::Automatic)
    return std::nullopt;
  auto init = getChildren(decl);
  if (init.empty())
    init = getChildren(counter);
  if (init.size() != 1)
    return std::nullopt;
  auto start = constant(init.front());
  auto bound = constant(args[1]);
  auto step = getStep(children[1], variable);
  if (!start || !bound || !step || !*step || !fits(args[0], *start))
    return std::nullopt;

  // Count the steps to the last value satisfying the comparison. The next
  // value must also fit, or the counter could wrap and continue (12.7.1).
  auto kind = comparison.getOperatorKind();
  bool up = *step > 0;
  if (kind != (up ? Binary::LessThanEqual : Binary::GreaterThanEqual) &&
      kind != (up ? Binary::LessThan : Binary::GreaterThan))
    return std::nullopt;
  auto span =
      up ? llvm::checkedSub(*bound, *start) : llvm::checkedSub(*start, *bound);
  bool strict = kind == Binary::LessThan || kind == Binary::GreaterThan;
  if (!span || *span < int64_t(strict) || *step == INT64_MIN)
    return std::nullopt;
  int64_t steps = (*span - strict) / std::abs(*step);
  int64_t last = *start + steps * *step;
  auto exit = llvm::checkedAdd(last, *step);
  if (!exit || !fits(args[0], *exit))
    return std::nullopt;
  return Loop{variable, *start, last, *step, uint64_t(steps)};
}

bool LoopWindows::enters(Operation *op) {
  // A fixed array has at least one element in each dimension (12.7.3).
  if (auto loop = dyn_cast<semantic::SVForeachLoopStatementOp>(op))
    return !foreach_metadata::hasRuntimeDimension(loop.getLoopDimensions());
  if (isa<semantic::SVRepeatLoopStatementOp>(op)) {
    auto children = getChildren(op);
    if (children.size() != 2)
      return false;
    auto count = constant(children.front());
    return count && *count > 0;
  }
  if (auto loop = dyn_cast<semantic::SVForLoopStatementOp>(op)) {
    auto [entry, inserted] = loops.try_emplace(loop);
    if (inserted)
      entry->second = analyze(loop);
    return entry->second.has_value();
  }
  return false;
}

namespace {
struct AffineExpr {
  int64_t constant = 0;
  SmallVector<int64_t, 4> coeffs;
};
} // namespace

/// Exact minimum and maximum of an affine expression over the loop-step box
/// `0 <= t_k <= steps_k`.
static std::optional<std::pair<int64_t, int64_t>>
getBounds(const AffineExpr &expr, ArrayRef<uint64_t> steps) {
  int64_t minVal = expr.constant;
  int64_t maxVal = expr.constant;
  for (size_t k = 0; k != steps.size(); ++k) {
    if (steps[k] == 0 || expr.coeffs[k] == 0)
      continue;
    if (steps[k] > uint64_t(std::numeric_limits<int64_t>::max()))
      return std::nullopt;
    auto span = llvm::checkedMul<int64_t>(expr.coeffs[k], int64_t(steps[k]));
    if (!span)
      return std::nullopt;
    auto next = *span < 0 ? llvm::checkedAdd<int64_t>(minVal, *span)
                          : llvm::checkedAdd<int64_t>(maxVal, *span);
    if (!next)
      return std::nullopt;
    if (*span < 0)
      minVal = *next;
    else
      maxVal = *next;
  }
  return std::pair{minVal, maxVal};
}

static bool fitsBounds(Operation *op, const AffineExpr &expr,
                       ArrayRef<uint64_t> steps) {
  auto bounds = getBounds(expr, steps);
  return bounds && fits(op, bounds->first) && fits(op, bounds->second);
}

/// Represent an index expression as an affine form `c + sum(a_k * t_k)` over
/// the active loop steps `0 <= t_k <= steps_k`. Every intermediate must fit
/// at both its minimum and maximum over the box, which rules out overflow on
/// every iteration tuple.
static std::optional<AffineExpr>
evaluateAffine(Operation *op, ArrayRef<StringAttr> variables,
               ArrayRef<int64_t> firsts, ArrayRef<int64_t> loopSteps,
               ArrayRef<uint64_t> counts) {
  if (isa<semantic::SVNamedValueExpressionOp>(op)) {
    StringAttr name = getReferencedVariable(op);
    for (size_t k = 0; k != variables.size(); ++k) {
      if (variables[k] != name)
        continue;
      AffineExpr result;
      result.constant = firsts[k];
      result.coeffs.assign(variables.size(), 0);
      result.coeffs[k] = loopSteps[k];
      return fitsBounds(op, result, counts) ? std::optional(result)
                                            : std::nullopt;
    }
  }
  if (getConstantSpelling(op)) {
    auto value = constant(op);
    if (!value)
      return std::nullopt;
    AffineExpr result;
    result.constant = *value;
    result.coeffs.assign(variables.size(), 0);
    return result;
  }
  if (isa<semantic::SVConversionExpressionOp>(op)) {
    auto args = getChildren(op);
    if (args.size() != 1)
      return std::nullopt;
    auto inner =
        evaluateAffine(args[0], variables, firsts, loopSteps, counts);
    if (!inner || !fitsBounds(op, *inner, counts))
      return std::nullopt;
    return inner;
  }
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op)) {
    auto args = getChildren(op);
    if (args.size() != 1)
      return std::nullopt;
    auto inner =
        evaluateAffine(args[0], variables, firsts, loopSteps, counts);
    if (!inner)
      return std::nullopt;
    using Unary = semantic::SVUnaryOperator;
    if (unary.getOperatorKind() == Unary::Plus)
      return fitsBounds(op, *inner, counts) ? inner : std::nullopt;
    if (unary.getOperatorKind() == Unary::Minus) {
      auto neg = llvm::checkedSub<int64_t>(0, inner->constant);
      if (!neg)
        return std::nullopt;
      inner->constant = *neg;
      for (int64_t &coeff : inner->coeffs) {
        auto c = llvm::checkedSub<int64_t>(0, coeff);
        if (!c)
          return std::nullopt;
        coeff = *c;
      }
      return fitsBounds(op, *inner, counts) ? inner : std::nullopt;
    }
    return std::nullopt;
  }
  auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(op);
  if (!binary)
    return std::nullopt;
  auto args = getChildren(op);
  if (args.size() != 2)
    return std::nullopt;
  auto left = evaluateAffine(args[0], variables, firsts, loopSteps, counts);
  auto right = evaluateAffine(args[1], variables, firsts, loopSteps, counts);
  if (!left || !right)
    return std::nullopt;
  AffineExpr result;
  result.coeffs.resize(variables.size(), 0);
  switch (binary.getOperatorKind()) {
  case Binary::Add: {
    auto c = llvm::checkedAdd<int64_t>(left->constant, right->constant);
    if (!c)
      return std::nullopt;
    result.constant = *c;
    for (size_t k = 0; k != variables.size(); ++k) {
      auto ck = llvm::checkedAdd<int64_t>(left->coeffs[k], right->coeffs[k]);
      if (!ck)
        return std::nullopt;
      result.coeffs[k] = *ck;
    }
    break;
  }
  case Binary::Subtract: {
    auto c = llvm::checkedSub<int64_t>(left->constant, right->constant);
    if (!c)
      return std::nullopt;
    result.constant = *c;
    for (size_t k = 0; k != variables.size(); ++k) {
      auto ck = llvm::checkedSub<int64_t>(left->coeffs[k], right->coeffs[k]);
      if (!ck)
        return std::nullopt;
      result.coeffs[k] = *ck;
    }
    break;
  }
  case Binary::Multiply: {
    auto isZeroCoeffs = [](const AffineExpr &e) {
      return llvm::all_of(e.coeffs, [](int64_t c) { return c == 0; });
    };
    const AffineExpr *linear = nullptr;
    int64_t factor = 0;
    if (getConstantSpelling(args[0]) && isZeroCoeffs(*left)) {
      factor = left->constant;
      linear = &*right;
    } else if (getConstantSpelling(args[1]) && isZeroCoeffs(*right)) {
      factor = right->constant;
      linear = &*left;
    } else {
      return std::nullopt;
    }
    auto c = llvm::checkedMul<int64_t>(linear->constant, factor);
    if (!c)
      return std::nullopt;
    result.constant = *c;
    for (size_t k = 0; k != variables.size(); ++k) {
      auto ck = llvm::checkedMul<int64_t>(linear->coeffs[k], factor);
      if (!ck)
        return std::nullopt;
      result.coeffs[k] = *ck;
    }
    break;
  }
  default:
    return std::nullopt;
  }
  return fitsBounds(op, result, counts) ? std::optional(result) : std::nullopt;
}

static std::optional<int64_t> evalAffineAt(const AffineExpr &expr,
                                           ArrayRef<uint64_t> point) {
  int64_t value = expr.constant;
  for (size_t k = 0; k != point.size(); ++k) {
    if (point[k] == 0 || expr.coeffs[k] == 0)
      continue;
    if (point[k] > uint64_t(std::numeric_limits<int64_t>::max()))
      return std::nullopt;
    auto term = llvm::checkedMul<int64_t>(expr.coeffs[k], int64_t(point[k]));
    auto sum = term ? llvm::checkedAdd<int64_t>(value, *term) : std::nullopt;
    if (!sum)
      return std::nullopt;
    value = *sum;
  }
  return value;
}

std::optional<LoopWindows::Coverage> LoopWindows::get(
    Operation *select,
    llvm::function_ref<std::optional<BitWindow>(IndexEvaluator)> getWindow) {
  // Collect variable names referenced in the index operands of the select chain.
  llvm::SmallDenseSet<StringAttr, 4> usedVars;
  SmallVector<Operation *, 4> indexRoots;
  for (Operation *cur = select;
       isa_and_nonnull<semantic::SVMemberAccessExpressionOp,
                       semantic::SVElementSelectExpressionOp,
                       semantic::SVRangeSelectExpressionOp>(cur);) {
    SmallVector<Operation *> children = getChildren(cur);
    if (children.empty())
      break;
    for (Operation *index : ArrayRef<Operation *>(children).drop_front()) {
      indexRoots.push_back(index);
      index->walk([&](semantic::SVNamedValueExpressionOp use) {
        if (StringAttr name = getReferencedVariable(use))
          usedVars.insert(name);
      });
    }
    cur = children.front();
  }
  if (usedVars.empty())
    return std::nullopt;

  // Collect the enclosing counted for-loops whose counters appear in the
  // select indices, innermost first.
  SmallVector<Operation *, 2> activeOps;
  SmallVector<StringAttr, 4> variables;
  SmallVector<int64_t, 4> firsts;
  SmallVector<int64_t, 4> loopSteps;
  SmallVector<uint64_t, 4> counts;
  for (auto loop = select->getParentOfType<semantic::SVForLoopStatementOp>();
       loop; loop = loop->getParentOfType<semantic::SVForLoopStatementOp>()) {
    StringAttr headerVar = getForHeaderVariable(loop);
    if (!headerVar || !usedVars.contains(headerVar))
      continue;
    auto [entry, inserted] = loops.try_emplace(loop);
    if (inserted)
      entry->second = analyze(loop);
    if (!entry->second)
      return std::nullopt;
    activeOps.push_back(loop);
    variables.push_back(entry->second->variable);
    firsts.push_back(entry->second->first);
    loopSteps.push_back(entry->second->step);
    counts.push_back(entry->second->steps);
  }
  if (activeOps.empty())
    return std::nullopt;

  // Pre-evaluate every index root to its affine form and exact box bounds.
  llvm::DenseMap<Operation *, AffineExpr> affines;
  llvm::DenseMap<Operation *, std::pair<int64_t, int64_t>> bounds;
  for (Operation *index : indexRoots) {
    auto expr = evaluateAffine(index, variables, firsts, loopSteps, counts);
    if (!expr)
      return std::nullopt;
    auto range = getBounds(*expr, counts);
    if (!range)
      return std::nullopt;
    affines[index] = std::move(*expr);
    bounds[index] = *range;
  }

  auto evalWindow = [&](llvm::function_ref<std::optional<int64_t>(Operation *)>
                            pick) {
    return getWindow([&](Operation *index) -> std::optional<APInt> {
      auto value = pick(index);
      if (!value)
        return std::nullopt;
      return APInt(66, *value, /*isSigned=*/true);
    });
  };
  // Verify every select level stays in bounds across the entire iteration box
  // by checking each index at its minimum and maximum values.
  auto winMin = evalWindow([&](Operation *index) -> std::optional<int64_t> {
    auto found = bounds.find(index);
    return found == bounds.end() ? std::nullopt
                                 : std::optional(found->second.first);
  });
  auto winMax = evalWindow([&](Operation *index) -> std::optional<int64_t> {
    auto found = bounds.find(index);
    return found == bounds.end() ? std::nullopt
                                 : std::optional(found->second.second);
  });
  if (!winMin || !winMax || winMin->second != winMax->second)
    return std::nullopt;

  auto evalPoint = [&](ArrayRef<uint64_t> point) {
    return evalWindow([&](Operation *index) -> std::optional<int64_t> {
      auto found = affines.find(index);
      if (found == affines.end())
        return std::nullopt;
      return evalAffineAt(found->second, point);
    });
  };

  size_t depth = activeOps.size();
  SmallVector<uint64_t, 4> point(depth, 0);
  auto baseWin = evalPoint(point);
  if (!baseWin || baseWin->second != winMin->second ||
      baseWin->first > uint64_t(std::numeric_limits<int64_t>::max()))
    return std::nullopt;
  uint64_t base = baseWin->first;
  uint64_t width = baseWin->second;

  SmallVector<int64_t, 2> deltas;
  deltas.reserve(depth);
  int64_t low = int64_t(base);
  int64_t high = int64_t(base);
  int64_t lastExpected = int64_t(base);
  SmallVector<std::pair<uint64_t, uint64_t>, 4> strides;
  for (size_t k = 0; k != depth; ++k) {
    if (counts[k] == 0) {
      deltas.push_back(0);
      continue;
    }
    point[k] = 1;
    auto unitWin = evalPoint(point);
    point[k] = 0;
    if (!unitWin || unitWin->second != width ||
        unitWin->first > uint64_t(std::numeric_limits<int64_t>::max()))
      return std::nullopt;
    int64_t delta = int64_t(unitWin->first) - int64_t(base);
    if (delta == std::numeric_limits<int64_t>::min())
      return std::nullopt;
    deltas.push_back(delta);

    auto axisSpan = llvm::checkedMul<int64_t>(delta, int64_t(counts[k]));
    if (!axisSpan)
      return std::nullopt;
    if (counts[k] > 1) {
      auto endExpected = llvm::checkedAdd<int64_t>(int64_t(base), *axisSpan);
      point[k] = counts[k];
      auto endWin = evalPoint(point);
      point[k] = 0;
      if (!endExpected || *endExpected < 0 || !endWin ||
          endWin->second != width || endWin->first != uint64_t(*endExpected))
        return std::nullopt;
    }
    auto nextLast = llvm::checkedAdd<int64_t>(lastExpected, *axisSpan);
    if (!nextLast)
      return std::nullopt;
    lastExpected = *nextLast;
    if (*axisSpan < 0) {
      auto nextLow = llvm::checkedAdd<int64_t>(low, *axisSpan);
      if (!nextLow)
        return std::nullopt;
      low = *nextLow;
    } else {
      auto nextHigh = llvm::checkedAdd<int64_t>(high, *axisSpan);
      if (!nextHigh)
        return std::nullopt;
      high = *nextHigh;
    }
    strides.push_back({uint64_t(std::abs(delta)), counts[k]});
  }
  if (low < 0 || high < 0 || lastExpected < 0)
    return std::nullopt;
  auto lastWin = evalPoint(counts);
  if (!lastWin || lastWin->second != width ||
      lastWin->first != uint64_t(lastExpected))
    return std::nullopt;

  // Multi-dimensional affine selects cover a single contiguous interval iff
  // sorting active strides ascending yields no gap at any level.
  llvm::sort(strides, [](const auto &a, const auto &b) {
    return a.first < b.first;
  });
  uint64_t span = width;
  for (auto [absDelta, stepCount] : strides) {
    if (absDelta > span)
      return std::nullopt;
    auto grow = llvm::checkedMulUnsigned<uint64_t>(absDelta, stepCount);
    auto next =
        grow ? llvm::checkedAddUnsigned<uint64_t>(span, *grow) : std::nullopt;
    if (!next)
      return std::nullopt;
    span = *next;
  }
  auto totalEnd = llvm::checkedAddUnsigned<uint64_t>(uint64_t(high), width);
  auto spanEnd = llvm::checkedAddUnsigned<uint64_t>(uint64_t(low), span);
  if (!totalEnd || !spanEnd || *totalEnd != *spanEnd)
    return std::nullopt;

  return Coverage{std::move(activeOps), base,          std::move(deltas),
                  uint64_t(low),        uint64_t(high), width};
}

} // namespace talos::simlowering
