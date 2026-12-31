//===- RepeatedValue.cpp - Expressions that repeat their value ------------===//

#include "RepeatedValue.h"

#include "talos/Dialect/ForeachLoopMetadata.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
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
  auto [entry, inserted] = callees.try_emplace(callee, true);
  if (!inserted)
    return entry->second;
  visited.push_back(callee);
  if (!keepsState(callee) && visit(callee, callee))
    return true;
  callees[callee] = false;
  return false;
}

bool RepeatedValue::keepsState(semantic::SVSubroutineSymbolOp function) const {
  llvm::SmallMapVector<Operation *, Operation *, 4> firstUses;
  Operation *result = nullptr;
  if (SymbolRefAttr variable = function.getReturnVariableSymbolAttr())
    result = symbols.lookup(variable.getLeafReference().getValue());
  function.walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (getReferencedVariable(op) && isLocal(op, function))
      firstUses.insert({getDeclaration(op), op});
  });
  auto isStatic = [](Operation *declaration) {
    auto variable = dyn_cast_or_null<semantic::SVVariableSymbolOp>(declaration);
    return variable &&
           variable.getLifetime() == semantic::SVVariableLifetime::Static;
  };
  // The value of the function is that of its implicit variable, unless each
  // call ends in a return with a value.
  if (isStatic(result) && !firstUses.count(result) && !endsInReturn(function))
    return true;
  return llvm::any_of(firstUses, [&](auto &use) {
    return isStatic(use.first) &&
           !isAlwaysAssigned(use.second, use.first, function);
  });
}

bool RepeatedValue::readsEarlierState(semantic::SVCallExpressionOp call) const {
  llvm::SetVector<Operation *> functions;
  auto addCallee = [&](semantic::SVCallExpressionOp nested) {
    SymbolRefAttr reference = nested.getReferencedSymbolAttr();
    if (!nested.getIsSystemCall() && reference)
      if (Operation *callee =
              symbols.lookup(reference.getLeafReference().getValue()))
        functions.insert(callee);
  };
  addCallee(call);
  for (size_t i = 0; i != functions.size(); ++i) {
    auto function = dyn_cast<semantic::SVSubroutineSymbolOp>(functions[i]);
    if (!function || keepsState(function))
      return true;
    function.walk(addCallee);
  }
  return false;
}

bool RepeatedValue::endsInReturn(semantic::SVSubroutineSymbolOp function) {
  SmallVector<Operation *> statements = getChildren(function);
  Operation *last = statements.empty() ? nullptr : statements.front();
  while (isa_and_nonnull<semantic::SVStatementListOp,
                         semantic::SVBlockStatementOp>(last)) {
    statements = getChildren(last);
    last = statements.empty() ? nullptr : statements.back();
  }
  return isa_and_nonnull<semantic::SVReturnStatementOp>(last);
}

bool RepeatedValue::isAlwaysAssigned(
    Operation *use, Operation *variable,
    semantic::SVSubroutineSymbolOp function) const {
  auto assignment =
      dyn_cast<semantic::SVAssignmentExpressionOp>(use->getParentOp());
  if (!assignment || assignment.getOperatorKind() ||
      getChildren(assignment).front() != use)
    return false;
  // The initial assignment of a loop executes even if its body does not.
  if (auto loop =
          dyn_cast<semantic::SVForLoopStatementOp>(assignment->getParentOp())) {
    if (!llvm::is_contained(
            ArrayRef(getChildren(loop)).take_front(loop.getInitializerCount()),
            assignment.getOperation()))
      return false;
  } else if (!isa<semantic::SVExpressionStatementOp>(
                 assignment->getParentOp())) {
    return false;
  }
  WalkResult read = assignment.walk([&](Operation *op) {
    return op != use && getReferencedVariable(op) &&
                   getDeclaration(op) == variable
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  if (read.wasInterrupted())
    return false;
  Operation *parent = assignment->getParentOp()->getParentOp();
  while (isa<semantic::SVStatementListOp, semantic::SVBlockStatementOp>(parent))
    parent = parent->getParentOp();
  return parent == function;
}

} // namespace talos::simlowering
