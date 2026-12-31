//===- PrepareReleases.cpp - What the release of a variable evaluates -----===//
//
// The release of a variable reestablishes the assignment that drives it and
// evaluates that assignment again (IEEE 1800-2023 10.6.2). A second evaluation
// shows only if it may give another value than the last one. For each
// assignment of which that is so, this declares the storage through which a
// release makes its process run.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareTopology.h"

#include "talos/Dialect/ForeachLoopMetadata.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSwitch.h"

#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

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

/// Decides whether each evaluation of an expression gives the value of the last
/// one while nothing that its process waits for has changed. What it does not
/// know may give another value.
class RepeatedValue {
public:
  /// `waitsForCallees` says whether the process also waits for the variables
  /// that the called functions read.
  RepeatedValue(const llvm::StringMap<Operation *> &symbols,
                const llvm::StringMap<DescriptorInfo> &descriptors,
                bool waitsForCallees)
      : symbols(symbols), descriptors(descriptors),
        waitsForCallees(waitsForCallees) {}

  bool holds(Operation *root) {
    return finish(visit(root, /*function=*/{}));
  }

  /// Whether the called function gives the same value for the same arguments
  /// and has no other effect.
  bool holdsForArguments(semantic::SVCallExpressionOp call) {
    return finish(allowsCall(call));
  }

private:
  bool finish(bool result) {
    // A function that calls itself, also through others, was taken to give the
    // same value until the whole expression was seen.
    if (!result)
      for (Operation *function : visited)
        if (callees.lookup(function))
          callees.erase(function);
    visited.clear();
    return result;
  }

  bool visit(Operation *root, semantic::SVSubroutineSymbolOp function) {
    return !root->walk<WalkOrder::PreOrder>([&](Operation *op) {
                  if (op->hasAttr(foldedConstantAttrName))
                    return WalkResult::skip();
                  return allows(op, function) ? WalkResult::advance()
                                              : WalkResult::interrupt();
                })
                .wasInterrupted();
  }

  bool allows(Operation *op, semantic::SVSubroutineSymbolOp function) {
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

  Operation *getDeclaration(Operation *reference) const {
    return symbols.lookup(
        getReferencedVariable(reference).getLeafReference().getValue());
  }

  bool isLocal(Operation *reference,
               semantic::SVSubroutineSymbolOp function) const {
    Operation *declaration = getDeclaration(reference);
    return function &&
           isa_and_nonnull<semantic::SVFormalArgumentSymbolOp,
                           semantic::SVIteratorSymbolOp,
                           semantic::SVVariableSymbolOp>(declaration) &&
           function->isProperAncestor(declaration);
  }

  bool writesLocals(Operation *target,
                    semantic::SVSubroutineSymbolOp function) const {
    return !target
                ->walk([&](Operation *op) {
                  return getReferencedVariable(op) && !isLocal(op, function)
                             ? WalkResult::interrupt()
                             : WalkResult::advance();
                })
                .wasInterrupted();
  }

  bool allowsReference(Operation *reference,
                       semantic::SVSubroutineSymbolOp function) const {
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

  bool allowsCall(semantic::SVCallExpressionOp call) {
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

  /// Whether a call of `function` may read what an earlier call has left in a
  /// static variable (13.4.2). It does not if the first use of each such
  /// variable is an assignment that every call executes.
  bool keepsState(semantic::SVSubroutineSymbolOp function) const {
    llvm::SmallMapVector<Operation *, Operation *, 4> firstUses;
    Operation *result = nullptr;
    if (SymbolRefAttr variable = function.getReturnVariableSymbolAttr())
      result = symbols.lookup(variable.getLeafReference().getValue());
    function.walk<WalkOrder::PreOrder>([&](Operation *op) {
      if (getReferencedVariable(op) && isLocal(op, function))
        firstUses.insert({getDeclaration(op), op});
    });
    auto isStatic = [](Operation *declaration) {
      auto variable =
          dyn_cast_or_null<semantic::SVVariableSymbolOp>(declaration);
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

  static bool endsInReturn(semantic::SVSubroutineSymbolOp function) {
    SmallVector<Operation *> statements = getChildren(function);
    Operation *last = statements.empty() ? nullptr : statements.front();
    while (isa_and_nonnull<semantic::SVStatementListOp,
                           semantic::SVBlockStatementOp>(last)) {
      statements = getChildren(last);
      last = statements.empty() ? nullptr : statements.back();
    }
    return isa_and_nonnull<semantic::SVReturnStatementOp>(last);
  }

  /// Whether `use` is the target of a plain assignment to the whole variable
  /// that no branch or loop of the function encloses.
  bool isAlwaysAssigned(Operation *use, Operation *variable,
                        semantic::SVSubroutineSymbolOp function) const {
    auto assignment =
        dyn_cast<semantic::SVAssignmentExpressionOp>(use->getParentOp());
    if (!assignment || assignment.getOperatorKind() ||
        getChildren(assignment).front() != use ||
        !isa<semantic::SVExpressionStatementOp>(assignment->getParentOp()))
      return false;
    WalkResult read = assignment.walk([&](Operation *op) {
      return op != use && getReferencedVariable(op) &&
                     getDeclaration(op) == variable
                 ? WalkResult::interrupt()
                 : WalkResult::advance();
    });
    if (read.wasInterrupted())
      return false;
    Operation *parent = assignment->getParentOp()->getParentOp();
    while (
        isa<semantic::SVStatementListOp, semantic::SVBlockStatementOp>(parent))
      parent = parent->getParentOp();
    return parent == function;
  }

  const llvm::StringMap<Operation *> &symbols;
  const llvm::StringMap<DescriptorInfo> &descriptors;
  const bool waitsForCallees;
  llvm::DenseMap<Operation *, bool> callees;
  // The functions that the current expression has added to `callees`.
  SmallVector<Operation *> visited;
};

} // namespace

void DesignPreparation::prepareReleases() {
  Type i64 = builder.getI64Type();
  auto declareStorage = [&](std::string path, StringRef label,
                            Operation *source) -> uint64_t {
    while (descriptors.count(path))
      path += '$';
    DescriptorInfo storage{DescriptorInfo::Kind::Storage, nextStorageId++,
                           getScopeId(source), i64,
                           sim::NetResolutionKind::Wire};
    storage.rootType = i64;
    descriptors[path] = storage;
    auto declaration = sim::SimStorageDeclOp::create(
        builder, getSemanticLocation(source), storage.id, storage.scopeId, i64,
        sim::Lifetime::Design, builder.getStringAttr(path),
        builder.getStringAttr(label), schedule::ComputeObservabilityKindAttr{},
        sim::VPITypeSemanticsAttr{});
    sim::mark<sim::metadata::InternalState>(declaration);
    return storage.id;
  };
  auto addEpoch = [&](Operation *op, uint64_t epoch) {
    SmallVector<int64_t> epochs;
    if (auto earlier = sim::get<sim::metadata::ReleaseEpochStorage>(op))
      llvm::append_range(epochs, earlier.asArrayRef());
    if (!llvm::is_contained(epochs, static_cast<int64_t>(epoch)))
      epochs.push_back(epoch);
    sim::set<sim::metadata::ReleaseEpochStorage>(
        op, builder.getDenseI64ArrayAttr(epochs));
  };

  struct ReleasedVariable {
    // The operand of each release that names the variable.
    SmallVector<Operation *> releases;
    // The epochs that a release advances.
    SmallVector<uint64_t> epochs;
    // Holds the epoch of the procedural assign that is active, or 0.
    std::optional<uint64_t> owner;
    // The offset and width of each part that is evaluated without a delay.
    SmallVector<int64_t> reevaluatedBits;
  };
  llvm::StringMap<ReleasedVariable> released;
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp release) {
    if (release.getIsRelease())
      release.walk([&](Operation *value) {
        std::optional<StringRef> path = getVariablePath(value);
        if (!path)
          return;
        auto variable = descriptors.find(*path);
        if (variable != descriptors.end() &&
            variable->second.kind == DescriptorInfo::Kind::Storage)
          released[*path].releases.push_back(value);
      });
  });
  if (released.empty() && !enableVPITimingWrites)
    return;
  auto findReleased = [&](StringRef path) -> ReleasedVariable * {
    // vpi_put_value may release any variable (IEEE 1800-2023 38.34).
    if (enableVPITimingWrites)
      if (auto storage = descriptors.find(path);
          storage != descriptors.end() &&
          storage->second.kind == DescriptorInfo::Kind::Storage)
        released.try_emplace(path);
    auto found = released.find(path);
    return found == released.end() ? nullptr : &found->second;
  };

  // `bits` is empty for a part whose place is not known here.
  using BitWindow = std::optional<std::pair<uint64_t, uint64_t>>;
  auto addDriver = [&](StringRef path, Operation *driver, bool delayed,
                       BitWindow bits) {
    ReleasedVariable *variable = findReleased(path);
    if (!variable)
      return;
    if (variable->epochs.empty())
      variable->epochs.push_back(declareStorage(
          (path + ".$release_epoch").str(), "__talos_release_epoch", driver));
    addEpoch(driver, variable->epochs.front());
    if (!delayed && bits)
      variable->reevaluatedBits.append({static_cast<int64_t>(bits->first),
                                        static_cast<int64_t>(bits->second)});
  };
  auto getWholeVariable = [&](StringRef path) -> BitWindow {
    auto variable = descriptors.find(path);
    if (variable == descriptors.end())
      return std::nullopt;
    auto width = sim::getElementStorageSpan(variable->second.type);
    return width ? BitWindow({0, *width}) : std::nullopt;
  };
  // Visits each variable that the assignment target `target` names.
  auto addTargets = [&](Operation *target, Operation *driver, bool delayed) {
    target->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      if (!path)
        return;
      BitWindow bits = getWholeVariable(*path);
      for (Operation *selected = value; selected != target;) {
        Operation *select = selected->getParentOp();
        if (!isa<semantic::SVMemberAccessExpressionOp,
                 semantic::SVElementSelectExpressionOp,
                 semantic::SVRangeSelectExpressionOp>(select))
          break;
        // An index is read, not driven.
        if (getChildren(select).front() != selected)
          return;
        BitWindow window = getStaticSelectWindow(select);
        bits = bits && window
                   ? BitWindow({bits->first + window->first, window->second})
                   : std::nullopt;
        selected = select;
      }
      addDriver(*path, driver, delayed, bits);
    });
  };

  // A process that evaluates a continuous assignment or a port connection
  // waits only for the operands of its expression, that of a procedural assign
  // also for what the called functions read.
  RepeatedValue continuous(semanticSymbols, descriptors,
                           /*waitsForCallees=*/false);
  RepeatedValue procedural(semanticSymbols, descriptors,
                           /*waitsForCallees=*/true);
  auto mayDiffer = [](Operation *expression, RepeatedValue &repeated) {
    const bool calls = expression
                           ->walk([](semantic::SVCallExpressionOp) {
                             return WalkResult::interrupt();
                           })
                           .wasInterrupted();
    return calls && !repeated.holds(expression);
  };

  semanticRoot.walk([&](semantic::SVContinuousAssignSymbolOp driver) {
    auto delays = driver->getAttrOfType<DenseI64ArrayAttr>("delay_fs");
    const bool delayed =
        getRuntimePropagationDelay(driver) ||
        (delays && llvm::any_of(delays.asArrayRef(),
                                [](int64_t delay) { return delay != 0; }));
    driver.walk([&](semantic::SVAssignmentExpressionOp assignment) {
      SmallVector<Operation *> sides = getChildren(assignment);
      if (assignment->getParentOp() == driver && sides.size() == 2 &&
          mayDiffer(sides[1], continuous))
        addTargets(sides[0], assignment, delayed);
    });
  });
  for (semantic::SVPortConnectionOp connection : portAliases.connections) {
    const bool input =
        connection.getDirection() == semantic::SVArgumentDirection::In;
    if (!input &&
        connection.getDirection() != semantic::SVArgumentDirection::Out)
      continue;
    Region &source = input ? connection.getActual() : connection.getInternal();
    Region &target = input ? connection.getInternal() : connection.getActual();
    if (source.empty() ||
        llvm::none_of(source.front(), [&](Operation &expression) {
          return mayDiffer(&expression, continuous);
        }))
      continue;
    if (!target.empty() && !target.front().empty()) {
      for (Operation &expression : target.front())
        addTargets(&expression, connection, /*delayed=*/false);
    } else if (auto path = connection.getInternalPath(); path && input) {
      addDriver(*path, connection, /*delayed=*/false, getWholeVariable(*path));
    }
  }

  // Of the procedural assigns of a variable, only the active one may run again
  // (10.6.1). Each has its own epoch, and the variable's owner storage tells
  // which one a release advances.
  struct AssignedVariable {
    // Each place where a procedural assign or a deassign names the variable.
    SmallVector<Operation *> names;
    bool evaluatedAgain = false;
  };
  llvm::MapVector<StringRef, AssignedVariable> assigned;
  semanticRoot.walk([&](semantic::SVProceduralAssignStatementOp assign) {
    SmallVector<Operation *> children = getChildren(assign);
    if (assign.getIsForce() || children.size() != 1 ||
        !isa<semantic::SVAssignmentExpressionOp>(children.front()))
      return;
    SmallVector<Operation *> sides = getChildren(children.front());
    if (sides.size() != 2)
      return;
    const bool evaluatedAgain = mayDiffer(sides[1], procedural);
    std::optional<uint64_t> epoch;
    sides[0]->walk([&](Operation *value) {
      std::optional<StringRef> path = getVariablePath(value);
      ReleasedVariable *variable = path ? findReleased(*path) : nullptr;
      if (!variable)
        return;
      AssignedVariable &names = assigned[*path];
      names.names.push_back(value);
      if (!evaluatedAgain)
        return;
      names.evaluatedAgain = true;
      if (!epoch) {
        epoch = declareStorage((*path + ".$release_epoch").str(),
                               "__talos_release_epoch", assign);
        addEpoch(assign, *epoch);
      }
      variable->epochs.push_back(*epoch);
    });
  });
  semanticRoot.walk([&](semantic::SVProceduralDeassignStatementOp deassign) {
    if (!deassign.getIsRelease())
      deassign.walk([&](Operation *value) {
        if (std::optional<StringRef> path = getVariablePath(value))
          if (auto found = assigned.find(*path); found != assigned.end())
            found->second.names.push_back(value);
      });
  });
  for (auto &[path, variable] : assigned) {
    if (!variable.evaluatedAgain)
      continue;
    uint64_t owner =
        declareStorage((path + ".$release_owner").str(),
                       "__talos_release_owner", variable.names.front());
    released.find(path)->second.owner = owner;
    for (Operation *name : variable.names)
      sim::set<sim::metadata::ReleaseOwnerStorage>(
          name, builder.getI64IntegerAttr(owner));
  }

  llvm::DenseMap<uint64_t, const ReleasedVariable *> storages;
  auto describeRelease = [&](Operation *op, const ReleasedVariable &variable) {
    for (uint64_t epoch : variable.epochs)
      addEpoch(op, epoch);
    if (variable.owner)
      sim::set<sim::metadata::ReleaseOwnerStorage>(
          op, builder.getI64IntegerAttr(*variable.owner));
    if (!variable.reevaluatedBits.empty())
      sim::set<sim::metadata::ReleaseReevaluatedBits>(
          op, builder.getDenseI64ArrayAttr(variable.reevaluatedBits));
  };
  for (auto &[path, variable] : released) {
    if (variable.epochs.empty())
      continue;
    for (Operation *release : variable.releases)
      describeRelease(release, variable);
    if (enableVPITimingWrites)
      storages[descriptors.find(path)->second.id] = &variable;
  }
  if (!storages.empty())
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (const ReleasedVariable *variable = storages.lookup(storage.getId()))
        describeRelease(storage, *variable);
}

void DesignPreparation::markRepeatableCalls() {
  RepeatedValue repeated(semanticSymbols, descriptors,
                         /*waitsForCallees=*/false);
  semanticRoot.walk([&](semantic::SVCallExpressionOp history) {
    StringRef name = history.getCalleeName();
    SmallVector<Operation *> arguments = getChildren(history);
    if (!history.getIsSystemCall() || arguments.empty() ||
        (!isSampledValueFunction(name) && !isGlobalSampledFunction(name)))
      return;
    arguments.front()->walk([&](semantic::SVCallExpressionOp call) {
      if (!call.getIsSystemCall() && !call.getIsBuiltinMethod() &&
          repeated.holdsForArguments(call))
        sim::mark<sim::metadata::RepeatableCall>(call);
    });
  });
}

} // namespace talos::simlowering
