//===- SourcePurityAnalysis.cpp - Pure source expressions -----------------===//
//
// Decides whether a `talos.sv` expression or function has no side effects,
// keeps no static local state between calls, and reads only allowed external
// declarations (IEEE 1800-2023 10.6.2, 13.4.2, 16.5.1, 16.9.3).
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/SourcePurityAnalysis.h"

#include "talos/Dialect/ForeachLoopMetadata.h"

#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSwitch.h"

using namespace mlir;

namespace talos::analysis {
namespace {

SmallVector<Operation *> getChildren(Operation *op) {
  SmallVector<Operation *> children;
  if (op && op->getNumRegions() && !op->getRegion(0).empty())
    for (Operation &child : op->getRegion(0).front())
      children.push_back(&child);
  return children;
}

SymbolRefAttr getReferencedSymbol(Operation *op) {
  if (auto named = dyn_cast<ir::SVNamedValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  if (auto named = dyn_cast<ir::SVHierarchicalValueExpressionOp>(op))
    return named.getReferencedSymbolAttr();
  return {};
}

bool isStepOperator(ir::SVUnaryOperator kind) {
  using Unary = ir::SVUnaryOperator;
  return kind == Unary::Preincrement || kind == Unary::Predecrement ||
         kind == Unary::Postincrement || kind == Unary::Postdecrement;
}

bool isHandleSemanticType(Type type) {
  return isa_and_nonnull<ir::ClassHandleType, ir::ObjectType,
                         ir::VirtualInterfaceType, ir::CovergroupHandleType,
                         ir::MailboxType, ir::SemaphoreType, ir::ProcessType,
                         ir::EventType>(type);
}

bool isArrayOrContainerType(Type type) {
  return isa_and_nonnull<ir::RangedUnpackedArrayType, ir::UnpackedArrayType,
                         ir::DynArrayType, ir::QueueType, ir::AssocArrayType>(
      type);
}

bool isConstantDeclaration(Operation *declaration) {
  return isa_and_nonnull<ir::SVParameterSymbolOp, ir::SVEnumValueSymbolOp,
                         ir::SVSpecparamSymbolOp>(declaration);
}

bool endsInReturn(ir::SVSubroutineSymbolOp function) {
  SmallVector<Operation *> statements = getChildren(function);
  Operation *last = statements.empty() ? nullptr : statements.front();
  while (
      isa_and_nonnull<ir::SVStatementListOp, ir::SVBlockStatementOp>(last)) {
    statements = getChildren(last);
    last = statements.empty() ? nullptr : statements.back();
  }
  return isa_and_nonnull<ir::SVReturnStatementOp>(last);
}

} // namespace

bool SourcePurityAnalysis::isPureSystemFunction(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$signed", "$unsigned", "$bits", "$clog2"}, true)
      .Cases({"$dimensions", "$unpacked_dimensions", "$left", "$right", "$low",
              "$high", "$increment", "$size"},
             true)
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

bool SourcePurityAnalysis::isPureBuiltinMethod(ir::SVCallExpressionOp call) {
  if (!call || !call.getIsBuiltinMethod() || call.getHasOutputArguments())
    return false;
  SmallVector<Operation *> children = getChildren(call);
  if (children.empty())
    return false;
  Operation *receiver =
      call.getHasIteratorExpression() ? children.back() : children.front();
  auto typeAttr = receiver->getAttrOfType<TypeAttr>("semantic_type");
  Type receiverType = typeAttr ? typeAttr.getValue() : Type{};
  StringRef name = call.getCalleeName();
  // Array reduction and size/existence queries (IEEE 1800-2023 7.12.3).
  if (isArrayOrContainerType(receiverType))
    return llvm::StringSwitch<bool>(name)
        .Cases({"sum", "product", "and", "or", "xor", "size", "num", "exists"},
               true)
        .Default(false);
  // Enum methods (IEEE 1800-2023 6.19.5).
  if (isa_and_nonnull<ir::EnumType>(receiverType))
    return llvm::StringSwitch<bool>(name)
        .Cases({"first", "last", "next", "prev", "num", "name"}, true)
        .Default(false);
  // Read-only string methods (IEEE 1800-2023 6.16).
  if (isa_and_nonnull<ir::StringType>(receiverType))
    return llvm::StringSwitch<bool>(name)
        .Cases({"len", "getc", "toupper", "tolower", "substr", "compare",
                "icompare", "atoi", "atohex", "atooct", "atobin", "atoreal"},
               true)
        .Default(false);
  return false;
}

Operation *SourcePurityAnalysis::resolveSymbol(SymbolRefAttr symbol) const {
  return symbol ? lookup(symbol) : nullptr;
}

bool SourcePurityAnalysis::isLocal(Operation *reference,
                                   ir::SVSubroutineSymbolOp function) const {
  Operation *declaration = resolveSymbol(getReferencedSymbol(reference));
  return function &&
         isa_and_nonnull<ir::SVFormalArgumentSymbolOp, ir::SVIteratorSymbolOp,
                         ir::SVVariableSymbolOp>(declaration) &&
         function->isProperAncestor(declaration);
}

bool SourcePurityAnalysis::writesOnlyLocals(
    Operation *target, ir::SVSubroutineSymbolOp function) const {
  if (!target || !function)
    return false;
  if (getReferencedSymbol(target))
    return isLocal(target, function);
  if (auto member = dyn_cast<ir::SVMemberAccessExpressionOp>(target)) {
    SmallVector<Operation *> children = getChildren(member);
    if (children.size() != 1)
      return false;
    if (auto typeAttr =
            children.front()->getAttrOfType<TypeAttr>("semantic_type");
        typeAttr && isHandleSemanticType(typeAttr.getValue()))
      return false;
    return writesOnlyLocals(children.front(), function);
  }
  if (isa<ir::SVElementSelectExpressionOp, ir::SVRangeSelectExpressionOp>(
          target)) {
    SmallVector<Operation *> children = getChildren(target);
    return !children.empty() && writesOnlyLocals(children.front(), function);
  }
  if (isa<ir::SVConcatenationExpressionOp,
          ir::SVStreamingConcatenationExpressionOp>(target)) {
    SmallVector<Operation *> children = getChildren(target);
    return !children.empty() &&
           llvm::all_of(children, [&](Operation *part) {
             return writesOnlyLocals(part, function);
           });
  }
  return false;
}

bool SourcePurityAnalysis::isAlwaysAssigned(
    Operation *use, Operation *variable,
    ir::SVSubroutineSymbolOp function) const {
  auto assignment = dyn_cast<ir::SVAssignmentExpressionOp>(use->getParentOp());
  if (!assignment || assignment.getOperatorKind() ||
      getChildren(assignment).front() != use ||
      !isa<ir::SVExpressionStatementOp>(assignment->getParentOp()))
    return false;
  WalkResult read = assignment.walk([&](Operation *op) {
    return op != use && getReferencedSymbol(op) &&
                   resolveSymbol(getReferencedSymbol(op)) == variable
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  if (read.wasInterrupted())
    return false;
  Operation *parent = assignment->getParentOp()->getParentOp();
  while (
      isa_and_nonnull<ir::SVStatementListOp, ir::SVBlockStatementOp>(parent))
    parent = parent->getParentOp();
  return parent == function;
}

bool SourcePurityAnalysis::keepsState(ir::SVSubroutineSymbolOp function) const {
  llvm::SmallMapVector<Operation *, Operation *, 4> firstUses;
  Operation *result = nullptr;
  if (SymbolRefAttr variable = function.getReturnVariableSymbolAttr())
    result = resolveSymbol(variable);
  function.walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (getReferencedSymbol(op) && isLocal(op, function))
      firstUses.insert({resolveSymbol(getReferencedSymbol(op)), op});
  });
  auto isStatic = [](Operation *declaration) {
    auto variable = dyn_cast_or_null<ir::SVVariableSymbolOp>(declaration);
    return variable &&
           variable.getLifetime() == ir::SVVariableLifetime::Static;
  };
  // The value of the function is that of its implicit variable, unless each
  // call ends in a return with a value (IEEE 1800-2023 13.4.2).
  if (isStatic(result) && !firstUses.count(result) && !endsInReturn(function))
    return true;
  return llvm::any_of(firstUses, [&](auto &use) {
    return isStatic(use.first) &&
           !isAlwaysAssigned(use.second, use.first, function);
  });
}

bool SourcePurityAnalysis::allowsOp(
    Operation *op, ir::SVSubroutineSymbolOp function,
    SmallVectorImpl<std::pair<Operation *, Operation *>> *reads,
    SmallVectorImpl<ir::SVSubroutineSymbolOp> *callees) const {
  if (SymbolRefAttr ref = getReferencedSymbol(op)) {
    if (isLocal(op, function))
      return true;
    Operation *declaration = resolveSymbol(ref);
    if (!declaration)
      return false;
    if (isConstantDeclaration(declaration))
      return true;
    if (auto property = dyn_cast<ir::SVClassPropertySymbolOp>(declaration);
        property && property.getLifetime() != ir::SVVariableLifetime::Static)
      return false;
    if (reads)
      reads->push_back({op, declaration});
    return true;
  }
  if (auto member = dyn_cast<ir::SVMemberAccessExpressionOp>(op)) {
    if (SymbolRefAttr ref = member.getReferencedSymbolAttr()) {
      Operation *declaration = resolveSymbol(ref);
      if (isConstantDeclaration(declaration))
        return true;
      if (auto property =
              dyn_cast_or_null<ir::SVClassPropertySymbolOp>(declaration)) {
        if (property.getLifetime() != ir::SVVariableLifetime::Static)
          return false;
        if (reads)
          reads->push_back({op, declaration});
        return true;
      }
    }
    SmallVector<Operation *> children = getChildren(member);
    if (children.size() != 1)
      return false;
    if (auto typeAttr =
            children.front()->getAttrOfType<TypeAttr>("semantic_type");
        typeAttr && isHandleSemanticType(typeAttr.getValue()))
      return false;
    return true;
  }
  if (auto call = dyn_cast<ir::SVCallExpressionOp>(op)) {
    if (call.getIsBuiltinMethod())
      return isPureBuiltinMethod(call);
    if (call.getIsSystemCall())
      return isPureSystemFunction(call.getCalleeName());
    SymbolRefAttr reference = call.getReferencedSymbolAttr();
    if (!reference || call.getHasThisClass() || call.getHasOutputArguments())
      return false;
    auto callee =
        dyn_cast_or_null<ir::SVSubroutineSymbolOp>(resolveSymbol(reference));
    if (!callee || callee.getSubroutineKind() != ir::SVSubroutineKind::Function)
      return false;
    // The earlier result of a pure DPI function can be taken (35.5.2).
    if (callee.getIsDpiImport().value_or(false))
      return callee.getIsPure().value_or(false);
    SmallVector<Operation *> body = getChildren(callee);
    if (body.empty() || isa<SymbolOpInterface>(body.front()) ||
        (callee->getParentOfType<ir::SVClassTypeOp>() &&
         !callee.getIsStatic().value_or(false)))
      return false;
    if (callees)
      callees->push_back(callee);
    return true;
  }
  if (auto unary = dyn_cast<ir::SVUnaryExpressionOp>(op)) {
    if (!isStepOperator(unary.getOperatorKind()))
      return true;
    SmallVector<Operation *> children = getChildren(unary);
    return !children.empty() && writesOnlyLocals(children.front(), function);
  }
  if (auto assignment = dyn_cast<ir::SVAssignmentExpressionOp>(op)) {
    SmallVector<Operation *> children = getChildren(assignment);
    return assignment.getAssignmentKind() == ir::SVAssignmentKind::Blocking &&
           !assignment.getHasTimingControl() && !children.empty() &&
           writesOnlyLocals(children.front(), function);
  }
  if (isa<ir::SVIntegerLiteralOp, ir::SVRealLiteralOp, ir::SVStringLiteralOp,
          ir::SVTimeLiteralOp, ir::SVUnbasedUnsizedIntegerLiteralOp,
          ir::SVBinaryExpressionOp, ir::SVConditionalExpressionOp,
          ir::SVConversionExpressionOp, ir::SVConcatenationExpressionOp,
          ir::SVReplicationExpressionOp,
          ir::SVStreamingConcatenationExpressionOp, ir::SVInsideExpressionOp,
          ir::SVValueRangeExpressionOp, ir::SVElementSelectExpressionOp,
          ir::SVRangeSelectExpressionOp, ir::SVMinTypMaxExpressionOp,
          ir::SVDataTypeExpressionOp, ir::SVLValueReferenceExpressionOp,
          ir::SVEmptyArgumentExpressionOp,
          ir::SVSimpleAssignmentPatternExpressionOp,
          ir::SVStructuredAssignmentPatternExpressionOp,
          ir::SVReplicatedAssignmentPatternExpressionOp>(op))
    return true;
  if (!function)
    return false;
  if (auto block = dyn_cast<ir::SVBlockStatementOp>(op))
    return block.getBlockKind() == ir::SVStatementBlockKind::Sequential;
  // A violation of unique, unique0 or priority is reported (12.4.2, 12.5.3).
  if (auto branch = dyn_cast<ir::SVConditionalStatementOp>(op))
    return branch.getCheckKind() == ir::SVUniquePriorityCheck::None;
  if (auto branch = dyn_cast<ir::SVCaseStatementOp>(op))
    return branch.getCheckKind() == ir::SVUniquePriorityCheck::None;
  if (auto formal = dyn_cast<ir::SVFormalArgumentSymbolOp>(op))
    return formal.getDirection() == ir::SVArgumentDirection::In;
  // The bounds of a fixed-size array are constants (12.7.3).
  if (auto loop = dyn_cast<ir::SVForeachLoopStatementOp>(op))
    return llvm::all_of(loop.getLoopDimensions(), [](Attribute dimension) {
      auto fixed = cast<DictionaryAttr>(dimension).getAs<BoolAttr>(
          foreach_metadata::hasStaticRange);
      return fixed && fixed.getValue();
    });
  return isa<ir::SVStatementListOp, ir::SVEmptyStatementOp,
             ir::SVExpressionStatementOp, ir::SVVariableDeclStatementOp,
             ir::SVForLoopStatementOp, ir::SVRepeatLoopStatementOp,
             ir::SVWhileLoopStatementOp, ir::SVDoWhileLoopStatementOp,
             ir::SVBreakStatementOp, ir::SVContinueStatementOp,
             ir::SVReturnStatementOp, ir::SVVariableSymbolOp,
             ir::SVIteratorSymbolOp, ir::SVStatementBlockSymbolOp,
             ir::SVParameterSymbolOp, ir::SVSubroutineSymbolOp>(op);
}

const SourcePurityAnalysis::DirectSummary &
SourcePurityAnalysis::analyzeDirect(ir::SVSubroutineSymbolOp function) {
  if (auto found = directSummaries.find(function);
      found != directSummaries.end())
    return found->second;
  DirectSummary summary;
  if (function.getSubroutineKind() == ir::SVSubroutineKind::Function) {
    if (function.getIsDpiImport().value_or(false)) {
      summary.locallyReadOnly = function.getIsPure().value_or(false);
    } else {
      SmallVector<Operation *> body = getChildren(function);
      bool validBody = !body.empty() && !isa<SymbolOpInterface>(body.front()) &&
                       !(function->getParentOfType<ir::SVClassTypeOp>() &&
                         !function.getIsStatic().value_or(false));
      if (validBody && !keepsState(function)) {
        bool ok =
            !function
                 ->walk<WalkOrder::PreOrder>([&](Operation *op) {
                   if (op->hasAttr("folded_constant"))
                     return WalkResult::skip();
                   return allowsOp(op, function, &summary.externalReads,
                                   &summary.callees)
                              ? WalkResult::advance()
                              : WalkResult::interrupt();
                 })
                 .wasInterrupted();
        summary.locallyReadOnly = ok;
      }
    }
  }
  return directSummaries.try_emplace(function, std::move(summary))
      .first->second;
}

const SourcePurityAnalysis::FunctionSummary &
SourcePurityAnalysis::analyzeFunction(ir::SVSubroutineSymbolOp function) {
  if (auto found = summaries.find(function); found != summaries.end())
    return found->second;
  llvm::SmallSetVector<ir::SVSubroutineSymbolOp, 8> reachable;
  llvm::SmallSetVector<Operation *, 8> externalReads;
  reachable.insert(function);
  bool ok = true;
  for (size_t index = 0; index < reachable.size(); ++index) {
    ir::SVSubroutineSymbolOp current = reachable[index];
    if (auto cached = summaries.find(current); cached != summaries.end()) {
      if (!cached->second.readOnly) {
        ok = false;
        break;
      }
      for (Operation *read : cached->second.externalReads)
        externalReads.insert(read);
      continue;
    }
    const DirectSummary &direct = analyzeDirect(current);
    if (!direct.locallyReadOnly) {
      ok = false;
      break;
    }
    for (auto [ref, decl] : direct.externalReads)
      externalReads.insert(decl);
    for (ir::SVSubroutineSymbolOp callee : direct.callees)
      reachable.insert(callee);
  }
  FunctionSummary result;
  result.readOnly = ok;
  if (ok)
    result.externalReads.assign(externalReads.begin(), externalReads.end());
  return summaries.try_emplace(function, std::move(result)).first->second;
}

bool SourcePurityAnalysis::isPureCall(ir::SVCallExpressionOp call,
                                      ExternalReadPredicate allowExternalRead) {
  if (!call)
    return false;
  if (call.getIsBuiltinMethod())
    return isPureBuiltinMethod(call);
  if (call.getIsSystemCall())
    return isPureSystemFunction(call.getCalleeName());
  SymbolRefAttr reference = call.getReferencedSymbolAttr();
  if (!reference || call.getHasThisClass() || call.getHasOutputArguments())
    return false;
  auto callee =
      dyn_cast_or_null<ir::SVSubroutineSymbolOp>(resolveSymbol(reference));
  if (!callee)
    return false;
  const FunctionSummary &summary = analyzeFunction(callee);
  if (!summary.readOnly)
    return false;
  if (!allowExternalRead)
    return summary.externalReads.empty();
  // Check every external read reference across the reachable call graph.
  llvm::SmallSetVector<ir::SVSubroutineSymbolOp, 8> visited;
  visited.insert(callee);
  for (size_t index = 0; index < visited.size(); ++index) {
    const DirectSummary &direct = analyzeDirect(visited[index]);
    for (auto [ref, decl] : direct.externalReads)
      if (!allowExternalRead(ref, decl, /*inCallee=*/true))
        return false;
    for (ir::SVSubroutineSymbolOp next : direct.callees)
      visited.insert(next);
  }
  return true;
}

bool SourcePurityAnalysis::getCallExternalReads(
    ir::SVCallExpressionOp call, SmallVectorImpl<Operation *> &externalReads) {
  if (!call || call.getIsBuiltinMethod() || call.getIsSystemCall())
    return false;
  SymbolRefAttr reference = call.getReferencedSymbolAttr();
  if (!reference || call.getHasThisClass() || call.getHasOutputArguments())
    return false;
  auto callee =
      dyn_cast_or_null<ir::SVSubroutineSymbolOp>(resolveSymbol(reference));
  if (!callee)
    return false;
  const FunctionSummary &summary = analyzeFunction(callee);
  if (!summary.readOnly)
    return false;
  llvm::append_range(externalReads, summary.externalReads);
  return true;
}

bool SourcePurityAnalysis::isPureExpression(
    Operation *root, ExternalReadPredicate allowExternalRead) {
  if (!root)
    return false;
  SmallVector<std::pair<Operation *, Operation *>, 4> directReads;
  SmallVector<ir::SVSubroutineSymbolOp, 4> directCallees;
  bool ok = !root->walk<WalkOrder::PreOrder>([&](Operation *op) {
                   if (op->hasAttr("folded_constant"))
                     return WalkResult::skip();
                   return allowsOp(op, /*function=*/{}, &directReads,
                                   &directCallees)
                              ? WalkResult::advance()
                              : WalkResult::interrupt();
                 })
                 .wasInterrupted();
  if (!ok)
    return false;
  for (auto [ref, decl] : directReads)
    if (!allowExternalRead || !allowExternalRead(ref, decl, /*inCallee=*/false))
      return false;
  llvm::SmallSetVector<ir::SVSubroutineSymbolOp, 8> visited;
  for (ir::SVSubroutineSymbolOp callee : directCallees)
    visited.insert(callee);
  for (size_t index = 0; index < visited.size(); ++index) {
    const FunctionSummary &summary = analyzeFunction(visited[index]);
    if (!summary.readOnly)
      return false;
    if (summary.externalReads.empty())
      continue;
    if (!allowExternalRead)
      return false;
    const DirectSummary &direct = analyzeDirect(visited[index]);
    for (auto [ref, decl] : direct.externalReads)
      if (!allowExternalRead(ref, decl, /*inCallee=*/true))
        return false;
    for (ir::SVSubroutineSymbolOp next : direct.callees)
      visited.insert(next);
  }
  return true;
}

} // namespace talos::analysis
