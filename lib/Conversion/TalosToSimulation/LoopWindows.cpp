//===- LoopWindows.cpp - Selects in loops with constant bounds ------------===//

#include "LoopWindows.h"

#include "llvm/Support/CheckedArithmetic.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <cstdlib>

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
/// can be an alias even in the absence of an assignment (13.5.2).
static bool isPlainRead(Operation *use) {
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
  return isa<semantic::SVBinaryExpressionOp, semantic::SVConversionExpressionOp,
             semantic::SVVariableSymbolOp, semantic::SVReturnStatementOp>(
      parent);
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
  return Loop{variable, *start, last, uint64_t(steps)};
}

/// Evaluate an affine index at one endpoint. Every intermediate must fit at
/// both ends, which also rules out overflow anywhere between them.
static std::optional<int64_t> evaluate(Operation *op, StringAttr variable,
                                       int64_t value) {
  if (isa<semantic::SVNamedValueExpressionOp>(op) &&
      getReferencedVariable(op) == variable)
    return value;
  if (getConstantSpelling(op))
    return constant(op);
  auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(op);
  if (!binary)
    return std::nullopt;
  auto args = getChildren(op);
  if (args.size() != 2)
    return std::nullopt;
  auto left = evaluate(args[0], variable, value);
  auto right = evaluate(args[1], variable, value);
  if (!left || !right)
    return std::nullopt;
  std::optional<int64_t> result;
  switch (binary.getOperatorKind()) {
  case Binary::Add:
    result = llvm::checkedAdd(*left, *right);
    break;
  case Binary::Subtract:
    result = llvm::checkedSub(*left, *right);
    break;
  case Binary::Multiply:
    if (getConstantSpelling(args[0]) || getConstantSpelling(args[1]))
      result = llvm::checkedMul(*left, *right);
    break;
  default:
    break;
  }
  return result && fits(op, *result) ? result : std::nullopt;
}

std::optional<LoopWindows::Coverage> LoopWindows::get(
    Operation *select,
    llvm::function_ref<std::optional<BitWindow>(IndexEvaluator)> getWindow) {
  auto loop = select->getParentOfType<semantic::SVForLoopStatementOp>();
  if (!loop)
    return std::nullopt;
  auto [entry, inserted] = loops.try_emplace(loop);
  if (inserted)
    entry->second = analyze(loop);
  if (!entry->second)
    return std::nullopt;
  const Loop &bounds = *entry->second;
  auto window = [&](int64_t counter) {
    return getWindow([&](Operation *index) -> std::optional<APInt> {
      auto value = evaluate(index, bounds.variable, counter);
      if (!value)
        return std::nullopt;
      return APInt(66, *value, /*isSigned=*/true);
    });
  };
  auto first = window(bounds.first);
  auto last = window(bounds.last);
  if (!first || !last || first->second != last->second)
    return std::nullopt;
  // Fixed-width selects of affine indices advance by a fixed distance. They
  // cover the entire interval exactly when there is no gap between neighbors.
  auto [low, high] = std::minmax(first->first, last->first);
  if (bounds.steps &&
      llvm::divideCeil(high - low, bounds.steps) > first->second)
    return std::nullopt;
  return Coverage{loop, first->first, last->first, first->second};
}

} // namespace talos::simlowering
