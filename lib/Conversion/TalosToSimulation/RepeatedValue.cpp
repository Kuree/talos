//===- RepeatedValue.cpp - Expressions that repeat their value ------------===//

#include "RepeatedValue.h"

#include "talos/Analysis/SourceAssignmentAnalysis.h"
#include "talos/Dialect/ForeachLoopMetadata.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringSwitch.h"

using namespace mlir;

namespace talos::simlowering {

/// Whether the result of a system function depends only on its arguments and it
/// has no other effect.
static bool isPureSystemFunction(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$signed", "$unsigned", "$bits", "$clog2"}, true)
      .Cases({"$countones", "$countbits", "$onehot", "$onehot0", "$isunknown"},
             true)
      .Cases({"$itor", "$rtoi", "$realtobits", "$bitstoreal",
              "$shortrealtobits", "$bitstoshortreal"},
             true)
      .Cases({"$ln", "$log10", "$exp", "$sqrt", "$pow", "$floor", "$ceil"},
             true)
      .Cases({"$sin", "$cos", "$tan", "$asin", "$acos", "$atan", "$atan2"},
             true)
      .Cases(
          {"$hypot", "$sinh", "$cosh", "$tanh", "$asinh", "$acosh", "$atanh"},
          true)
      .Default(false);
}

static SymbolRefAttr getReferencedVariable(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  return {};
}

static std::optional<StringRef> getVariablePath(Operation *op) {
  if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(op))
    return named.getReferencedPath();
  if (auto named = dyn_cast<semantic::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedPath();
  return std::nullopt;
}

static bool isStepOperator(semantic::SVUnaryOperator kind) {
  using Unary = semantic::SVUnaryOperator;
  return kind == Unary::Preincrement || kind == Unary::Predecrement ||
         kind == Unary::Postincrement || kind == Unary::Postdecrement;
}

bool RepeatedValue::finish(bool result) {
  // A function that calls itself, also through others, was taken to give the
  // same value until the whole expression was seen.
  if (!result)
    for (Operation *function : visited)
      if (callees.lookup(function))
        callees.erase(function);
  visited.clear();
  return result;
}

/// Whether `expression` is or contains a call of a user-defined function.
static bool callsFunction(Operation *expression) {
  return expression
      ->walk([](semantic::SVCallExpressionOp call) {
        return call.getIsSystemCall() ? WalkResult::advance()
                                      : WalkResult::interrupt();
      })
      .wasInterrupted();
}

bool RepeatedValue::visit(Operation *root,
                          semantic::SVSubroutineSymbolOp function) {
  return !root->walk<WalkOrder::PreOrder>([&](Operation *op) {
                if (op->hasAttr(foldedConstantAttrName) && !callsFunction(op))
                  return WalkResult::skip();
                return allows(op, function) ? WalkResult::advance()
                                            : WalkResult::interrupt();
              })
              .wasInterrupted();
}

bool RepeatedValue::allows(Operation *op,
                           semantic::SVSubroutineSymbolOp function) {
  if (getReferencedVariable(op))
    return allowsReference(op, function);
  if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op))
    return allowsCall(call);
  if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(op))
    return !isStepOperator(unary.getOperatorKind()) ||
           writesLocals(getChildren(op).front(), function);
  if (auto assignment = dyn_cast<semantic::SVAssignmentExpressionOp>(op))
    return assignment.getAssignmentKind() ==
               semantic::SVAssignmentKind::Blocking &&
           !assignment.getHasTimingControl() &&
           writesLocals(getChildren(op).front(), function);
  if (isa<semantic::SVIntegerLiteralOp, semantic::SVRealLiteralOp,
          semantic::SVStringLiteralOp, semantic::SVTimeLiteralOp,
          semantic::SVUnbasedUnsizedIntegerLiteralOp,
          semantic::SVBinaryExpressionOp, semantic::SVConditionalExpressionOp,
          semantic::SVConversionExpressionOp,
          semantic::SVConcatenationExpressionOp,
          semantic::SVReplicationExpressionOp, semantic::SVInsideExpressionOp,
          semantic::SVValueRangeExpressionOp,
          semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp,
          semantic::SVMemberAccessExpressionOp,
          semantic::SVMinTypMaxExpressionOp, semantic::SVDataTypeExpressionOp,
          semantic::SVLValueReferenceExpressionOp,
          semantic::SVSimpleAssignmentPatternExpressionOp,
          semantic::SVStructuredAssignmentPatternExpressionOp,
          semantic::SVReplicatedAssignmentPatternExpressionOp>(op))
    return true;
  if (!function)
    return false;
  if (auto block = dyn_cast<semantic::SVBlockStatementOp>(op))
    return block.getBlockKind() == semantic::SVStatementBlockKind::Sequential;
  // A violation of unique, unique0 or priority is reported (12.4.2, 12.5.3).
  if (auto branch = dyn_cast<semantic::SVConditionalStatementOp>(op))
    return branch.getCheckKind() == semantic::SVUniquePriorityCheck::None;
  if (auto branch = dyn_cast<semantic::SVCaseStatementOp>(op))
    return branch.getCheckKind() == semantic::SVUniquePriorityCheck::None;
  if (auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(op))
    return formal.getDirection() == semantic::SVArgumentDirection::In;
  // The bounds of a fixed-size array are constants (12.7.3).
  if (auto loop = dyn_cast<semantic::SVForeachLoopStatementOp>(op))
    return llvm::all_of(loop.getLoopDimensions(), [](Attribute dimension) {
      auto fixed = cast<DictionaryAttr>(dimension).getAs<BoolAttr>(
          foreach_metadata::hasStaticRange);
      return fixed && fixed.getValue();
    });
  return isa<
      semantic::SVStatementListOp, semantic::SVEmptyStatementOp,
      semantic::SVExpressionStatementOp, semantic::SVVariableDeclStatementOp,
      semantic::SVForLoopStatementOp, semantic::SVRepeatLoopStatementOp,
      semantic::SVWhileLoopStatementOp, semantic::SVDoWhileLoopStatementOp,
      semantic::SVBreakStatementOp, semantic::SVContinueStatementOp,
      semantic::SVReturnStatementOp, semantic::SVVariableSymbolOp,
      semantic::SVIteratorSymbolOp, semantic::SVStatementBlockSymbolOp,
      semantic::SVParameterSymbolOp, semantic::SVSubroutineSymbolOp>(op);
}

Operation *RepeatedValue::getDeclaration(Operation *reference) const {
  return symbols.lookup(
      getReferencedVariable(reference).getLeafReference().getValue());
}

bool RepeatedValue::isLocal(Operation *reference,
                            semantic::SVSubroutineSymbolOp function) const {
  Operation *declaration = getDeclaration(reference);
  return function &&
         isa_and_nonnull<semantic::SVFormalArgumentSymbolOp,
                         semantic::SVIteratorSymbolOp,
                         semantic::SVVariableSymbolOp>(declaration) &&
         function->isProperAncestor(declaration);
}

bool RepeatedValue::writesLocals(
    Operation *target, semantic::SVSubroutineSymbolOp function) const {
  return !target
              ->walk([&](Operation *op) {
                return getReferencedVariable(op) && !isLocal(op, function)
                           ? WalkResult::interrupt()
                           : WalkResult::advance();
              })
              .wasInterrupted();
}

bool RepeatedValue::allowsReference(
    Operation *reference, semantic::SVSubroutineSymbolOp function) const {
  // allowsCall() has checked the variables of the function.
  if (isLocal(reference, function))
    return true;
  Operation *declaration = getDeclaration(reference);
  if (!declaration)
    return false;
  if (isa<semantic::SVParameterSymbolOp, semantic::SVEnumValueSymbolOp>(
          declaration))
    return true;
  // A call may write the variables of another subroutine. The place of an
  // object that a handle selects, and the contents of a container, are not
  // known here.
  if ((function && !waitsForCallees) ||
      declaration->getParentOfType<semantic::SVSubroutineSymbolOp>())
    return false;
  auto found = descriptors.find(*getVariablePath(reference));
  return found != descriptors.end() &&
         (found->second.kind == DescriptorInfo::Kind::Storage ||
          found->second.kind == DescriptorInfo::Kind::Net) &&
         sim::getSampledValueWidth(found->second.type).has_value();
}

bool RepeatedValue::allowsCall(semantic::SVCallExpressionOp call) {
  if (call.getIsSystemCall())
    return isPureSystemFunction(call.getCalleeName());
  SymbolRefAttr reference = call.getReferencedSymbolAttr();
  if (!reference || call.getHasThisClass() || call.getHasOutputArguments())
    return false;
  auto callee = dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
      symbols.lookup(reference.getLeafReference().getValue()));
  if (!callee ||
      callee.getSubroutineKind() != semantic::SVSubroutineKind::Function)
    return false;
  // The earlier result of a pure function can be taken (35.5.2).
  if (callee.getIsDpiImport().value_or(false))
    return callee.getIsPure().value_or(false);
  SmallVector<Operation *> body = getChildren(callee);
  if (body.empty() || isa<SymbolOpInterface>(body.front()) ||
      (callee->getParentOfType<semantic::SVClassTypeOp>() &&
       !callee.getIsStatic().value_or(false)))
    return false;
  // A hierarchical reference can observe even the copy into a static input
  // (13.4.2, 13.5.1). Find these functions once, before following calls.
  if (callees.empty()) {
    auto module = callee->getParentOfType<ModuleOp>();
    if (!module)
      return false;
    module.walk([&](semantic::SVHierarchicalValueExpressionOp use) {
      Operation *target = getDeclaration(use);
      if (!isa_and_nonnull<semantic::SVFormalArgumentSymbolOp,
                           semantic::SVVariableSymbolOp>(target))
        return;
      if (auto owner =
              target->getParentOfType<semantic::SVSubroutineSymbolOp>())
        callees.try_emplace(owner, false);
    });
  }
  auto [entry, inserted] = callees.try_emplace(callee, true);
  if (!inserted)
    return entry->second;
  visited.push_back(callee);
  if (visit(callee, callee) && !keepsState(callee))
    return true;
  callees[callee] = false;
  return false;
}

bool RepeatedValue::keepsState(semantic::SVSubroutineSymbolOp function) const {
  using Analysis = analysis::SourceAssignmentAnalysis;
  SmallVector<Analysis::Variable> variables;
  llvm::DenseMap<Operation *, unsigned> numbers;
  Operation *result = nullptr;
  if (auto symbol = function.getReturnVariableSymbolAttr())
    result = symbols.lookup(symbol.getLeafReference().getValue());
  function.walk([&](semantic::SVVariableSymbolOp variable) {
    if (variable.getLifetime() != semantic::SVVariableLifetime::Static)
      return;
    numbers.try_emplace(variable, variables.size());
    variables.emplace_back().neededAtReturn = variable == result;
  });
  if (variables.empty())
    return false;

  SmallVector<Analysis::Access> accesses;
  function.walk([&](Operation *op) {
    // A return with a value supplies the result on this path, after reading
    // the expression. Falling off the end takes the implicit variable (13.4).
    if (isa<semantic::SVReturnStatementOp>(op)) {
      auto found = numbers.find(result);
      auto children = getChildren(op);
      if (found != numbers.end() && !children.empty())
        accesses.push_back({children.front(), found->second, true});
      return;
    }
    if (!getReferencedVariable(op))
      return;
    auto found = numbers.find(getDeclaration(op));
    if (found == numbers.end())
      return;
    auto assignment =
        dyn_cast<semantic::SVAssignmentExpressionOp>(op->getParentOp());
    if (assignment && !assignment.getOperatorKind() &&
        getChildren(assignment).front() == op)
      accesses.push_back({assignment, found->second, true});
    else
      accesses.push_back({op, found->second});
  });
  Analysis assigned(
      function, variables, accesses, {}, {},
      [](Operation *) -> std::optional<bool> { return std::nullopt; });
  return llvm::any_of(llvm::seq<unsigned>(0, variables.size()),
                      [&](unsigned i) { return assigned.usesEarlierValue(i); });
}

} // namespace talos::simlowering
