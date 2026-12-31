//===- LoopWindows.cpp - Selects in loops with constant bounds ------------===//

#include "LoopWindows.h"

#include "talos/Dialect/ForeachLoopMetadata.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/Support/CheckedArithmetic.h"
#include "llvm/Support/MathExtras.h"

using namespace mlir;

namespace talos::simlowering {

static StringAttr getReferencedVariable(Operation *op) {
  if (!isa_and_nonnull<semantic::SVNamedValueExpressionOp,
                       semantic::SVVariableDeclStatementOp>(op))
    return {};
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

/// The value of `expression`, or none if it is not known, or if an operator in
/// it overflows its type.
std::optional<int64_t> LoopWindows::evaluate(Operation *expression) {
  if (getConstantSpelling(expression)) {
    auto [entry, inserted] = constants.try_emplace(expression);
    if (inserted)
      if (std::optional<APInt> value = getConstantIndex(expression))
        entry->second = value->trySExtValue();
    return entry->second;
  }
  if (StringAttr variable = getReferencedVariable(expression)) {
    auto value = values.find(variable);
    return value == values.end() ? std::nullopt : std::optional(value->second);
  }
  if (isa<semantic::SVLValueReferenceExpressionOp>(expression))
    return assigned;

  SmallVector<Operation *> children = getChildren(expression);
  SmallVector<int64_t, 2> operands;
  for (Operation *child : children) {
    std::optional<int64_t> operand = evaluate(child);
    if (!operand)
      return std::nullopt;
    operands.push_back(*operand);
  }
  std::optional<int64_t> result;
  if (isa<semantic::SVConversionExpressionOp>(expression)) {
    if (operands.size() == 1)
      result = operands[0];
  } else if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(expression)) {
    if (operands.size() == 1 &&
        unary.getOperatorKind() == semantic::SVUnaryOperator::Plus)
      result = operands[0];
    else if (operands.size() == 1 &&
             unary.getOperatorKind() == semantic::SVUnaryOperator::Minus)
      result = llvm::checkedSub<int64_t>(0, operands[0]);
  } else if (auto binary = dyn_cast<semantic::SVBinaryExpressionOp>(expression);
             binary && operands.size() == 2) {
    int64_t left = operands[0], right = operands[1];
    using Binary = semantic::SVBinaryOperator;
    switch (binary.getOperatorKind()) {
    case Binary::Add:
      result = llvm::checkedAdd(left, right);
      break;
    case Binary::Subtract:
      result = llvm::checkedSub(left, right);
      break;
    case Binary::Multiply:
      result = llvm::checkedMul(left, right);
      break;
    case Binary::Equality:
      result = left == right;
      break;
    case Binary::Inequality:
      result = left != right;
      break;
    case Binary::GreaterThanEqual:
      result = left >= right;
      break;
    case Binary::GreaterThan:
      result = left > right;
      break;
    case Binary::LessThanEqual:
      result = left <= right;
      break;
    case Binary::LessThan:
      result = left < right;
      break;
    default:
      break;
    }
  }
  return result && fits(expression, *result) ? result : std::nullopt;
}

/// The statement that declares `variable` for `loop`, or null. Only other
/// declarations may come between them.
static Operation *getLoopDeclaration(Operation *loop, StringAttr variable) {
  for (Operation *op = loop->getPrevNode(); op; op = op->getPrevNode()) {
    if (getReferencedVariable(op) == variable)
      return op;
    if (!isa<semantic::SVVariableDeclStatementOp>(op))
      break;
  }
  return nullptr;
}

std::optional<LoopWindows::Loop>
LoopWindows::analyze(semantic::SVForLoopStatementOp loop) {
  SmallVector<Operation *> children = getChildren(loop);
  size_t initializers = loop.getInitializerCount();
  if (!loop.getHasCondition() || loop.getStepCount() != 1 || initializers > 1 ||
      children.size() != initializers + 3)
    return std::nullopt;
  Loop result;
  result.condition = children[initializers];
  result.step = children[initializers + 1];
  auto getAssigned = [](Operation *op) -> StringAttr {
    auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(op);
    if (!assignment || assignment.getHasTimingControl() ||
        assignment.getAssignmentKind() != semantic::SVAssignmentKind::Blocking)
      return {};
    SmallVector<Operation *> sides = getChildren(assignment);
    return sides.size() == 2 ? getReferencedVariable(sides[0]) : StringAttr{};
  };
  StringAttr variable = getAssigned(result.step);
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(result.step))
    variable = getReferencedVariable(getChildren(unary).front());
  if (!variable)
    return std::nullopt;
  // Other code can name, change and force a static variable.
  auto symbol =
      dyn_cast_or_null<semantic::SVVariableSymbolOp>(getSymbol(variable));
  if (!symbol ||
      symbol.getLifetime() != semantic::SVVariableLifetime::Automatic)
    return std::nullopt;
  if (initializers) {
    if (getAssigned(children[0]) != variable)
      return std::nullopt;
    result.initial = getChildren(children[0])[1];
  } else {
    Operation *declaration = getLoopDeclaration(loop, variable);
    if (!declaration)
      return std::nullopt;
    SmallVector<Operation *> initial = getChildren(declaration);
    if (initial.empty())
      initial = getChildren(symbol);
    if (initial.size() != 1)
      return std::nullopt;
    result.initial = initial[0];
  }
  bool changed = false;
  children.back()->walk([&](Operation *op) {
    changed |= getReferencedVariable(op) == variable && mayWrite(op);
  });
  if (changed)
    return std::nullopt;
  result.variables.push_back({variable, 0, 0});
  return result;
}

std::optional<LoopWindows::Loop>
LoopWindows::analyze(semantic::SVForeachLoopStatementOp loop) {
  Loop result;
  for (Attribute attribute : loop.getLoopDimensions()) {
    auto dimension = cast<DictionaryAttr>(attribute);
    if (!dimension.getAs<BoolAttr>(foreach_metadata::hasIterator).getValue())
      continue;
    auto left = dimension.getAs<IntegerAttr>(foreach_metadata::left);
    auto right = dimension.getAs<IntegerAttr>(foreach_metadata::right);
    auto symbol =
        dimension.getAs<SymbolRefAttr>(foreach_metadata::iteratorSymbol);
    if (!left || !right || !symbol)
      return std::nullopt;
    result.variables.push_back(
        {symbol.getLeafReference(), left.getInt(), right.getInt()});
  }
  if (result.variables.empty())
    return std::nullopt;
  return result;
}

const LoopWindows::Loop *LoopWindows::getLoop(Operation *op) {
  auto [entry, inserted] = loops.try_emplace(op);
  if (inserted) {
    std::optional<Loop> found;
    if (auto loop = dyn_cast<semantic::SVForLoopStatementOp>(op))
      found = analyze(loop);
    else if (auto loop = dyn_cast<semantic::SVForeachLoopStatementOp>(op))
      found = analyze(loop);
    if (found)
      entry->second = std::make_unique<Loop>(std::move(*found));
  }
  return entry->second.get();
}

Operation *LoopWindows::getSymbol(StringAttr name) {
  if (symbols.empty())
    function->walk([&](semantic::SVVariableSymbolOp symbol) {
      symbols[symbol.getSymNameAttr()] = symbol;
    });
  return symbols.lookup(name);
}

/// Runs `body` for each iteration of the loops, of which the last is the
/// outermost. Fails if they are not known or are too many.
bool LoopWindows::iterate(ArrayRef<const Loop *> nest,
                          llvm::function_ref<bool()> body) {
  if (nest.empty())
    return body();
  const Loop &loop = *nest.back();
  nest = nest.drop_back();
  if (!loop.condition) {
    auto visit = [&](auto &self, ArrayRef<Iterator> iterators) -> bool {
      if (iterators.empty())
        return iterate(nest, body);
      auto [variable, left, right] = iterators.front();
      for (int64_t value = left;; value += left < right ? 1 : -1) {
        if (!remaining || !remaining--)
          return false;
        values[variable] = value;
        if (!self(self, iterators.drop_front()))
          return false;
        if (value == right)
          return true;
      }
    };
    return visit(visit, loop.variables);
  }
  StringAttr variable = loop.variables.front().variable;
  // The initial value may name an outer variable, but not this one.
  values.erase(variable);
  std::optional<int64_t> value = evaluate(loop.initial);
  while (value && remaining && remaining--) {
    if (!fits(getChildren(loop.step).front(), *value))
      return false;
    values[variable] = *value;
    std::optional<int64_t> condition = evaluate(loop.condition);
    if (!condition)
      return false;
    if (!*condition)
      return true;
    if (!iterate(nest, body))
      return false;
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(loop.step)) {
      using Unary = semantic::SVUnaryOperator;
      Unary kind = unary.getOperatorKind();
      if (kind == Unary::Preincrement || kind == Unary::Postincrement)
        value = llvm::checkedAdd<int64_t>(*value, 1);
      else if (kind == Unary::Predecrement || kind == Unary::Postdecrement)
        value = llvm::checkedSub<int64_t>(*value, 1);
      else
        return false;
    } else {
      assigned = *value;
      value = evaluate(getChildren(loop.step)[1]);
      assigned.reset();
    }
  }
  return false;
}

std::optional<LoopWindows::Nest> LoopWindows::get(
    ArrayRef<Operation *> selects,
    llvm::function_ref<std::optional<BitWindow>(IndexEvaluator)> getWindow) {
  // The variables that the selects, and then the bounds of the loops, name.
  llvm::DenseSet<StringAttr> needed;
  auto need = [&](Operation *expression) {
    expression->walk([&](Operation *op) {
      if (StringAttr variable = getReferencedVariable(op))
        needed.insert(variable);
    });
  };
  for (Operation *select : selects)
    for (Operation *index : llvm::drop_begin(getChildren(select)))
      need(index);
  Nest result;
  SmallVector<const Loop *> nest;
  for (Operation *op = selects.back()->getParentOp();
       op != function && !needed.empty(); op = op->getParentOp()) {
    if (!isa<semantic::SVForLoopStatementOp,
             semantic::SVForeachLoopStatementOp>(op))
      continue;
    // The analysis takes any other loop for one that may not run.
    const Loop *loop = getLoop(op);
    if (!loop)
      continue;
    if (loop->condition) {
      need(loop->initial);
      need(loop->condition);
      need(getChildren(loop->step).back());
    }
    for (const Iterator &iterator : loop->variables)
      needed.erase(iterator.variable);
    nest.push_back(loop);
    result.loops.push_back(op);
  }
  if (nest.empty() || !needed.empty())
    return std::nullopt;

  values.clear();
  auto evaluateIndex = [&](Operation *index) -> std::optional<APInt> {
    std::optional<int64_t> value = evaluate(index);
    return value ? std::optional(APInt(66, *value, /*isSigned=*/true))
                 : std::nullopt;
  };
  bool known = iterate(nest, [&] {
    std::optional<BitWindow> window = getWindow(evaluateIndex);
    if (window)
      result.windows.push_back(*window);
    return window.has_value();
  });
  if (!known || result.windows.empty())
    return std::nullopt;
  return result;
}

} // namespace talos::simlowering
