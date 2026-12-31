//===- SourcePurityAnalysis.cpp - Pure source expressions -----------------===//
//
// Decides whether a `talos.sv` expression or function has no side effects,
// keeps no static local state between calls, and reads only allowed external
// declarations (IEEE 1800-2023 10.6.2, 13.4.2, 16.5.1, 16.9.3).
//
//===----------------------------------------------------------------------===//

#include "talos/Analysis/SourcePurityAnalysis.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "talos/Analysis/SourceAssignmentAnalysis.h"
#include "talos/Dialect/Simulation/SimulationDialect.h"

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
                         ir::SVSpecparamSymbolOp>(declaration) ||
         (isa_and_nonnull<ir::SVVariableSymbolOp>(declaration) &&
          sim::has<sim::metadata::StoredParameter>(declaration));
}

bool isTypeQuerySystemFunction(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$bits", "$dimensions", "$unpacked_dimensions", "$left", "$right",
              "$low", "$high", "$increment", "$size"},
             true)
      .Default(false);
}

bool isOutputSystemTask(StringRef name) {
  return llvm::StringSwitch<bool>(name)
      .Cases({"$display", "$displayb", "$displayo", "$displayh", "$write",
              "$writeb", "$writeo", "$writeh", "$strobe", "$strobeb",
              "$strobeo", "$strobeh", "$fdisplay", "$fdisplayb", "$fdisplayo",
              "$fdisplayh", "$fwrite", "$fwriteb", "$fwriteo", "$fwriteh",
              "$fstrobe", "$fstrobeb", "$fstrobeo", "$fstrobeh", "$info",
              "$warning", "$error", "$fatal"},
             true)
      .Default(false);
}

bool hasDynamicSizeType(Type type) {
  if (!type)
    return true;
  if (isa<ir::DynArrayType, ir::QueueType, ir::AssocArrayType,
          ir::OpenArrayType, ir::StringType, ir::ClassHandleType,
          ir::VirtualInterfaceType, ir::ObjectType, ir::CovergroupHandleType,
          ir::MailboxType, ir::SemaphoreType, ir::ProcessType, ir::EventType,
          ir::BoxType, ir::UntypedType, ir::ErrorType>(type))
    return true;
  if (auto array = dyn_cast<ir::RangedUnpackedArrayType>(type))
    return hasDynamicSizeType(array.getElementType());
  if (auto array = dyn_cast<ir::UnpackedArrayType>(type))
    return hasDynamicSizeType(array.getElementType());
  if (auto array = dyn_cast<ir::RangedPackedArrayType>(type))
    return hasDynamicSizeType(array.getElementType());
  if (auto array = dyn_cast<ir::PackedArrayType>(type))
    return hasDynamicSizeType(array.getElementType());
  if (auto aggregate = dyn_cast<ir::SourceAggregateType>(type)) {
    for (Attribute attr : aggregate.getFields()) {
      auto field = dyn_cast<DictionaryAttr>(attr);
      auto fieldType = field ? field.getAs<TypeAttr>("type") : TypeAttr{};
      if (!fieldType || hasDynamicSizeType(fieldType.getValue()))
        return true;
    }
    return false;
  }
  if (auto record = dyn_cast<ir::UnpackedStructType>(type))
    return llvm::any_of(record.getFields(), [](NamedAttribute attr) {
      auto fieldType = dyn_cast<TypeAttr>(attr.getValue());
      return !fieldType || hasDynamicSizeType(fieldType.getValue());
    });
  if (auto record = dyn_cast<ir::UnpackedUnionType>(type))
    return llvm::any_of(record.getFields(), [](NamedAttribute attr) {
      auto fieldType = dyn_cast<TypeAttr>(attr.getValue());
      return !fieldType || hasDynamicSizeType(fieldType.getValue());
    });
  return false;
}

Type typeOf(Operation *op) {
  auto type = op->getAttrOfType<TypeAttr>("semantic_type");
  return type ? type.getValue() : Type{};
}

bool isInstanceProperty(Operation *decl) {
  auto property = dyn_cast_or_null<ir::SVClassPropertySymbolOp>(decl);
  return property && property.getLifetime() != ir::SVVariableLifetime::Static;
}

bool isInput(ir::SVFormalArgumentSymbolOp formal) {
  return formal.getDirection() == ir::SVArgumentDirection::In ||
         (formal.getDirection() == ir::SVArgumentDirection::Ref &&
          formal.getIsConst().value_or(false));
}

/// A method on a fresh receiver may change that receiver. It must not
/// consult the random stream or write through an argument (7.10.2, 7.12).
bool inspectMethod(ir::SVCallExpressionOp call,
                   llvm::function_ref<bool(Operation *)> privateTarget) {
  auto children = getChildren(call);
  if (children.empty() || call.getHasOutputArguments())
    return false;
  Operation *receiver =
      call.getHasIteratorExpression() ? children.back() : children.front();
  Type type = typeOf(receiver);
  StringRef name = call.getCalleeName();
  if (isArrayOrContainerType(type)) {
    if (name == "shuffle" || name == "randomize")
      return false;
    if (SourcePurityAnalysis::mutatesReceiver(name))
      return privateTarget(receiver);
    // Locators return a new queue. The walk also visits the with expression.
    return true;
  }
  if (isa_and_nonnull<ir::StringType>(type)) {
    if (SourcePurityAnalysis::mutatesReceiver(name))
      return privateTarget(receiver);
    return true;
  }
  return isa_and_nonnull<ir::EnumType>(type);
}

} // namespace

bool SourcePurityAnalysis::mutatesReceiver(StringRef name) {
  return name == "putc" || name.ends_with("toa") ||
         llvm::is_contained({"delete", "insert", "pop_back", "pop_front",
                             "push_back", "push_front", "reverse", "rsort",
                             "shuffle", "sort"},
                            name);
}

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

bool SourcePurityAnalysis::canReenter(ir::SVSubroutineSymbolOp function,
                                      ir::SVCallExpressionOp call) {
  if (call.getIsSystemCall() || call.getIsBuiltinMethod())
    return false;
  if (call.getHasThisClass())
    return true;
  auto root = dyn_cast_or_null<ir::SVSubroutineSymbolOp>(
      resolve(call.getReferencedSymbolAttr()));
  if (!root || root.getIsDpiImport().value_or(false) ||
      root.getIsDeclaredVirtual().value_or(false))
    return true;
  llvm::SmallSetVector<ir::SVSubroutineSymbolOp, 8> reachable;
  reachable.insert(root);
  for (size_t i = 0; i < reachable.size(); ++i) {
    auto current = reachable[i];
    if (current == function)
      return true;
    bool unknown = false;
    current.walk([&](ir::SVCallExpressionOp nested) {
      if (unknown || nested.getIsSystemCall() || nested.getIsBuiltinMethod())
        return;
      if (nested.getHasThisClass()) {
        unknown = true;
        return;
      }
      auto target = dyn_cast_or_null<ir::SVSubroutineSymbolOp>(
          resolve(nested.getReferencedSymbolAttr()));
      if (!target || target.getIsDpiImport().value_or(false) ||
          target.getIsDeclaredVirtual().value_or(false)) {
        unknown = true;
        return;
      }
      reachable.insert(target);
    });
    if (unknown)
      return true;
  }
  return false;
}

// A static scratch variable or static argument is private only when no one
// observes the stores (when `checkExternalObservation` is set) and no path can
// read the value left by a previous or nested recursive call (13.4.2).
bool SourcePurityAnalysis::keepsState(ir::SVSubroutineSymbolOp function,
                                      bool checkExternalObservation) {
  using Analysis = SourceAssignmentAnalysis;
  SmallVector<Analysis::Variable> variables;
  llvm::DenseMap<Operation *, unsigned> numbers;
  Operation *result = resolve(function.getReturnVariableSymbolAttr());
  bool isStatic =
      function.getDefaultLifetime() == ir::SVVariableLifetime::Static;
  function.walk([&](Operation *op) {
    if (auto variable = dyn_cast<ir::SVVariableSymbolOp>(op)) {
      if (variable.getLifetime() != ir::SVVariableLifetime::Static &&
          !(isStatic && variable == result))
        return;
      numbers.try_emplace(variable, variables.size());
      variables.emplace_back().neededAtReturn = variable == result;
      return;
    }
    if (auto formal = dyn_cast<ir::SVFormalArgumentSymbolOp>(op)) {
      if (formal->getParentOp() != function ||
          formal.getDirection() == ir::SVArgumentDirection::Ref)
        return;
      if (!isStatic && formal.getLifetime() != ir::SVVariableLifetime::Static)
        return;
      numbers.try_emplace(formal, variables.size());
      auto &var = variables.emplace_back();
      var.assignedAtEntry =
          formal.getDirection() == ir::SVArgumentDirection::In ||
          formal.getDirection() == ir::SVArgumentDirection::InOut;
      var.neededAtReturn =
          formal.getDirection() == ir::SVArgumentDirection::Out ||
          formal.getDirection() == ir::SVArgumentDirection::InOut;
    }
  });
  if (!isStatic && variables.empty())
    return false;
  if (checkExternalObservation) {
    if (!indexedStaticUses) {
      auto module = function->getParentOfType<ModuleOp>();
      if (!module)
        return true;
      module.walk([&](ir::SVHierarchicalValueExpressionOp use) {
        Operation *target = resolve(getReferencedSymbol(use));
        if (target)
          if (auto owner = target->getParentOfType<ir::SVSubroutineSymbolOp>())
            observed.insert(owner);
      });
      indexedStaticUses = true;
    }
    if (observed.contains(function))
      return true;
  }
  if (variables.empty())
    return false;

  llvm::DenseMap<Operation *, Operation *> declStmts;
  function.walk([&](ir::SVVariableDeclStatementOp decl) {
    if (Operation *var = resolve(decl.getReferencedSymbolAttr()))
      declStmts.try_emplace(var, decl);
  });

  SmallVector<Analysis::Access> accesses;
  llvm::DenseSet<Operation *> reentries;
  function.walk([&](Operation *op) {
    if (auto call = dyn_cast<ir::SVCallExpressionOp>(op)) {
      if (!call.getIsSystemCall() && canReenter(function, call))
        reentries.insert(op);
      return;
    }
    if (isa<ir::SVReturnStatementOp>(op)) {
      auto found = numbers.find(result);
      auto children = getChildren(op);
      if (found != numbers.end() && !children.empty())
        accesses.push_back({children.front(), found->second, true});
      return;
    }
    auto ref = getReferencedSymbol(op);
    if (!ref)
      return;
    auto found = numbers.find(resolve(ref));
    if (found == numbers.end())
      return;
    if (auto initOwner = op->getParentOfType<ir::SVVariableSymbolOp>()) {
      // Static variable initializers run once at time zero, not during the
      // call. An automatic variable initializer runs at its declaration
      // statement and may read a static formal or local clobbered by recursion.
      if (initOwner.getLifetime() == ir::SVVariableLifetime::Static)
        return;
      Operation *site = declStmts.lookup(initOwner);
      accesses.push_back({site ? site : function.getOperation(), found->second});
      return;
    }
    auto assignment = dyn_cast<ir::SVAssignmentExpressionOp>(op->getParentOp());
    if (assignment && !assignment.getOperatorKind() &&
        getChildren(assignment).front() == op)
      accesses.push_back({assignment, found->second, true});
    else
      accesses.push_back({op, found->second});
  });
  Analysis assigned(function, variables, accesses, {}, reentries,
                    [](Operation *) -> std::optional<bool> { return {}; });
  return llvm::any_of(llvm::seq<unsigned>(0, variables.size()),
                      [&](unsigned i) { return assigned.usesEarlierValue(i); });
}

SourcePurityAnalysis::DirectSummary
SourcePurityAnalysis::inspect(Operation *root, ir::SVSubroutineSymbolOp fn,
                              bool valueOnly) {
  DirectSummary summary;
  if (fn) {
    if (fn.getSubroutineKind() != ir::SVSubroutineKind::Function)
      return summary;
    if (fn.getIsDpiImport().value_or(false)) {
      summary.readOnly = !valueOnly && fn.getIsPure().value_or(false);
      return summary;
    }
    auto body = getChildren(fn);
    if (body.empty() || isa<SymbolOpInterface>(body.front()) ||
        keepsState(fn, /*checkExternalObservation=*/!valueOnly))
      return summary;
  }

  auto local = [&](Operation *decl) {
    if (!fn || !decl)
      return false;
    if (isInstanceProperty(decl))
      return fn.getThisVariableSymbolAttr() &&
             fn->getParentOfType<ir::SVClassTypeOp>() ==
                 decl->getParentOfType<ir::SVClassTypeOp>();
    return fn->isProperAncestor(decl) &&
           isa<ir::SVVariableSymbolOp, ir::SVIteratorSymbolOp,
               ir::SVFormalArgumentSymbolOp>(decl);
  };
  // Every binding of a local object below must be a fresh allocation.
  // An input handle can alias the caller's object, even when passed by value.
  auto privateObject = [&](Operation *receiver) {
    Operation *decl = resolve(getReferencedSymbol(receiver));
    return local(decl) && isa<ir::SVVariableSymbolOp>(decl) &&
           cast<ir::SVVariableSymbolOp>(decl).getLifetime() ==
               ir::SVVariableLifetime::Automatic;
  };
  auto privateTarget = [&](auto &&self, Operation *target) -> bool {
    if (auto ref = getReferencedSymbol(target)) {
      Operation *decl = resolve(ref);
      if (auto formal = dyn_cast_or_null<ir::SVFormalArgumentSymbolOp>(decl))
        if (formal.getDirection() == ir::SVArgumentDirection::Ref)
          return false;
      return local(decl);
    }
    auto children = getChildren(target);
    if (children.empty())
      return false;
    if (auto member = dyn_cast<ir::SVMemberAccessExpressionOp>(target)) {
      Operation *decl = resolve(member.getReferencedSymbolAttr());
      if (isa_and_nonnull<ir::SVClassPropertySymbolOp>(decl))
        return isInstanceProperty(decl) && privateObject(children.front());
      if (isHandleSemanticType(typeOf(children.front())))
        return false;
    }
    if (isa<ir::SVMemberAccessExpressionOp, ir::SVElementSelectExpressionOp,
            ir::SVRangeSelectExpressionOp>(target))
      return self(self, children.front());
    if (isa<ir::SVConcatenationExpressionOp,
            ir::SVStreamingConcatenationExpressionOp>(target))
      return llvm::all_of(children,
                          [&](Operation *child) { return self(self, child); });
    return false;
  };
  auto writesPrivate = [&](Operation *target) {
    return privateTarget(privateTarget, target);
  };
  auto read = [&](Operation *op, Operation *decl) {
    if (!decl)
      return false;
    if (local(decl) || isConstantDeclaration(decl))
      return true;
    if (isInstanceProperty(decl) || isHandleSemanticType(typeOf(decl)))
      return false;
    summary.externalReads.push_back({op, decl});
    return true;
  };
  auto inspectOp = [&](Operation *op) -> WalkResult {
    auto ok = [](bool passed) {
      return passed ? WalkResult::advance() : WalkResult::interrupt();
    };
    if (auto ref = getReferencedSymbol(op))
      return ok(read(op, resolve(ref)));
    if (auto member = dyn_cast<ir::SVMemberAccessExpressionOp>(op)) {
      Operation *decl = resolve(member.getReferencedSymbolAttr());
      auto children = getChildren(member);
      if (children.empty())
        return WalkResult::interrupt();
      if (isInstanceProperty(decl))
        return ok(privateObject(children.front()));
      if (isa_and_nonnull<ir::SVClassPropertySymbolOp>(decl))
        return ok(read(member, decl));
      return ok(!isHandleSemanticType(typeOf(children.front())));
    }
    if (auto formal = dyn_cast<ir::SVFormalArgumentSymbolOp>(op))
      return ok(isInput(formal));
    if (auto var = dyn_cast<ir::SVVariableSymbolOp>(op)) {
      if (!isa_and_nonnull<ir::ClassHandleType>(typeOf(var)))
        return WalkResult::advance();
      if (!fn || var == resolve(fn.getReturnVariableSymbolAttr()))
        return WalkResult::interrupt();
      auto init = getChildren(op);
      return ok(init.empty() || isa<ir::SVNewClassExpressionOp>(init.front()));
    }
    if (isa<ir::SVNewClassExpressionOp>(op)) {
      auto type = dyn_cast_or_null<ir::ClassHandleType>(typeOf(op));
      auto cls = type ? dyn_cast_or_null<ir::SVClassTypeOp>(
                            resolve(type.getClassName()))
                      : ir::SVClassTypeOp{};
      if (!fn || !cls || cls.getBaseClass())
        return WalkResult::interrupt();
      // A property initializer runs as part of new, even without an
      // explicit constructor.
      for (Operation *member : getChildren(cls)) {
        if (!isInstanceProperty(member))
          continue;
        for (Operation *init : getChildren(member)) {
          auto effects = inspect(init, {}, valueOnly);
          if (!effects.readOnly)
            return WalkResult::interrupt();
          llvm::append_range(summary.externalReads, effects.externalReads);
          llvm::append_range(summary.callees, effects.callees);
        }
      }
      return WalkResult::advance();
    }
    if (auto call = dyn_cast<ir::SVCallExpressionOp>(op)) {
      if (call.getIsBuiltinMethod())
        return ok(inspectMethod(call, writesPrivate));
      if (call.getIsSystemCall()) {
        if (call.getIsUserSystemTask() || call.getHasOutputArguments())
          return WalkResult::interrupt();
        StringRef name = call.getCalleeName();
        if (isTypeQuerySystemFunction(name)) {
          SmallVector<Operation *> args = getChildren(call);
          if (!args.empty()) {
            if (!hasDynamicSizeType(typeOf(args.front()))) {
              // Fixed-size type queries inspect only the type of their first
              // operand, not its run-time value (IEEE 1800-2023 11.2.1, 20.6).
              for (Operation *extra : ArrayRef<Operation *>(args).drop_front()) {
                auto effects = inspect(extra, fn, valueOnly);
                if (!effects.readOnly)
                  return WalkResult::interrupt();
                llvm::append_range(summary.externalReads, effects.externalReads);
                llvm::append_range(summary.callees, effects.callees);
              }
              return WalkResult::skip();
            }
            if (valueOnly)
              return WalkResult::interrupt();
          }
          return WalkResult::advance();
        }
        if (isPureSystemFunction(name) ||
            (valueOnly && isOutputSystemTask(name)))
          return WalkResult::advance();
        return WalkResult::interrupt();
      }
      auto callee = dyn_cast_or_null<ir::SVSubroutineSymbolOp>(
          resolve(call.getReferencedSymbolAttr()));
      if (!callee || call.getHasOutputArguments())
        return WalkResult::interrupt();
      if (callee.getThisVariableSymbolAttr()) {
        if (callee.getIsConstructor().value_or(false)) {
          if (!isa<ir::SVNewClassExpressionOp>(call->getParentOp()))
            return WalkResult::interrupt();
        } else if (call.getHasThisClass()) {
          auto children = getChildren(op);
          if (children.empty() || !privateObject(children.front()) ||
              callee.getIsDeclaredVirtual().value_or(false))
            return WalkResult::interrupt();
        } else if (!fn || !fn.getThisVariableSymbolAttr())
          return WalkResult::interrupt();
      } else if (call.getHasThisClass())
        return WalkResult::interrupt();
      summary.callees.push_back(callee);
      return WalkResult::advance();
    }
    if (auto assignment = dyn_cast<ir::SVAssignmentExpressionOp>(op)) {
      auto sides = getChildren(op);
      return ok(assignment.getAssignmentKind() ==
                    ir::SVAssignmentKind::Blocking &&
                !assignment.getHasTimingControl() && sides.size() == 2 &&
                (!isa_and_nonnull<ir::ClassHandleType>(typeOf(sides.front())) ||
                 isa<ir::SVNewClassExpressionOp>(sides.back())) &&
                writesPrivate(sides.front()));
    }
    if (auto unary = dyn_cast<ir::SVUnaryExpressionOp>(op))
      if (isStepOperator(unary.getOperatorKind()))
        return ok(writesPrivate(getChildren(unary).front()));

    // Reports, synchronization, random choices and process creation are
    // observable even when they do not store a value outside the call.
    using Check = ir::SVUniquePriorityCheck;
    if (auto block = dyn_cast<ir::SVBlockStatementOp>(op))
      return ok(block.getBlockKind() == ir::SVStatementBlockKind::Sequential);
    if (auto branch = dyn_cast<ir::SVCaseStatementOp>(op)) {
      if (valueOnly)
        return WalkResult::advance();
      Check check = branch.getCheckKind();
      bool covered = check == Check::Unique0 || branch.getHasDefault();
      bool noOverlap = check == Check::Priority || branch.getItemCount() <= 1;
      return ok(check == Check::None || (covered && noOverlap) ||
                (safeCase && safeCase(branch)));
    }
    if (auto branch = dyn_cast<ir::SVConditionalStatementOp>(op))
      return ok(valueOnly || branch.getCheckKind() == Check::None);
    if (auto branch = dyn_cast<ir::SVPatternCaseStatementOp>(op))
      return ok(valueOnly || branch.getCheckKind() == Check::None);
    if (!op->getName().getStringRef().starts_with("talos.sv."))
      return WalkResult::interrupt();
    return ok(!isa<
              ir::SVTimedStatementOp, ir::SVWaitStatementOp,
              ir::SVWaitForkStatementOp, ir::SVWaitOrderStatementOp,
              ir::SVDisableStatementOp, ir::SVDisableForkStatementOp,
              ir::SVEventTriggerStatementOp,
              ir::SVImmediateAssertionStatementOp,
              ir::SVConcurrentAssertionStatementOp,
              ir::SVProceduralCheckerStatementOp,
              ir::SVProceduralAssignStatementOp,
              ir::SVProceduralDeassignStatementOp, ir::SVRandCaseStatementOp,
              ir::SVRandSequenceStatementOp, ir::SVDistExpressionOp,
              ir::SVNewCovergroupExpressionOp, ir::SVCopyClassExpressionOp,
              ir::SVAssertionInstanceExpressionOp,
              ir::SVClockingEventExpressionOp>(op));
  };
  summary.readOnly = !root->walk<WalkOrder::PreOrder>(inspectOp).wasInterrupted();
  return summary;
}

const SourcePurityAnalysis::FunctionSummary &
SourcePurityAnalysis::analyzeFunction(ir::SVSubroutineSymbolOp fn) {
  if (auto found = summaries.find(fn); found != summaries.end())
    return found->second;
  llvm::SmallSetVector<ir::SVSubroutineSymbolOp, 8> reachable;
  reachable.insert(fn);
  FunctionSummary result;
  for (size_t i = 0; i < reachable.size(); ++i) {
    auto current = reachable[i];
    auto [it, fresh] = directSummaries.try_emplace(current);
    if (fresh)
      it->second = inspect(current, current, /*valueOnly=*/false);
    const DirectSummary &effects = it->second;
    if (!effects.readOnly)
      return summaries.try_emplace(fn).first->second;
    llvm::append_range(result.externalReads, effects.externalReads);
    for (auto callee : effects.callees)
      reachable.insert(callee);
  }
  result.readOnly = true;
  return summaries.try_emplace(fn, std::move(result)).first->second;
}

const SourcePurityAnalysis::FunctionSummary &
SourcePurityAnalysis::analyzeValueFunction(ir::SVSubroutineSymbolOp fn) {
  if (auto found = valueSummaries.find(fn); found != valueSummaries.end())
    return found->second;
  llvm::SmallSetVector<ir::SVSubroutineSymbolOp, 8> reachable;
  reachable.insert(fn);
  FunctionSummary result;
  for (size_t i = 0; i < reachable.size(); ++i) {
    auto current = reachable[i];
    auto [it, fresh] = valueDirectSummaries.try_emplace(current);
    if (fresh)
      it->second = inspect(current, current, /*valueOnly=*/true);
    const DirectSummary &effects = it->second;
    if (!effects.readOnly)
      return valueSummaries.try_emplace(fn).first->second;
    llvm::append_range(result.externalReads, effects.externalReads);
    for (auto callee : effects.callees)
      reachable.insert(callee);
  }
  result.readOnly = true;
  return valueSummaries.try_emplace(fn, std::move(result)).first->second;
}

const SourcePurityAnalysis::FunctionSummary *
SourcePurityAnalysis::getCallee(ir::SVCallExpressionOp call) {
  if (call.getIsSystemCall() || call.getIsBuiltinMethod() ||
      call.getHasThisClass() || call.getHasOutputArguments())
    return nullptr;
  auto fn = dyn_cast_or_null<ir::SVSubroutineSymbolOp>(
      resolve(call.getReferencedSymbolAttr()));
  if (!fn || fn.getThisVariableSymbolAttr())
    return nullptr;
  const auto &summary = analyzeFunction(fn);
  return summary.readOnly ? &summary : nullptr;
}

bool SourcePurityAnalysis::isPureExpression(Operation *root,
                                            ExternalReadPredicate allow) {
  auto check = [&](const FunctionSummary &effects, bool inCallee) {
    return effects.readOnly && llvm::all_of(effects.externalReads, [&](Read r) {
             return allow && allow(r.reference, r.declaration, inCallee);
           });
  };
  auto effects = inspect(root, {}, /*valueOnly=*/false);
  return check(effects, false) &&
         llvm::all_of(effects.callees, [&](ir::SVSubroutineSymbolOp callee) {
           return check(analyzeFunction(callee), true);
         });
}

bool SourcePurityAnalysis::isConstantIndexExpression(Operation *root) {
  auto effects = inspect(root, {}, /*valueOnly=*/true);
  if (!effects.readOnly || !effects.externalReads.empty())
    return false;
  return llvm::all_of(effects.callees, [&](ir::SVSubroutineSymbolOp callee) {
    const auto &summary = analyzeValueFunction(callee);
    return summary.readOnly && summary.externalReads.empty();
  });
}

} // namespace talos::analysis
