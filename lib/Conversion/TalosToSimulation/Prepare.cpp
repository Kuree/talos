//===- Prepare.cpp - Freeze semantic IR into simulation units ===//
//
// Flattens design objects into numeric descriptors and creates isolated
// `simulation.func` shells with explicit captures. Shared declaration, type,
// and callable metadata is prepared before per-unit lowering runs in parallel.
//
//===----------------------------------------------------------------------===//

#include "Detail.h"
#include "PrepareCaptures.h"
#include "PrepareDeclarations.h"
#include "PrepareDesign.h"
#include "PrepareExpressions.h"
#include "PrepareLocals.h"
#include "PrepareNetTopology.h"
#include "PrepareRandomFunctions.h"
#include "PrepareRandomTemplates.h"
#include "PrepareTopology.h"
#include "PrepareUnits.h"
#include "PrepareValidation.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/SAIF/SAIFOps.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"
#include "talos/Dialect/UPF/UPFOps.h"

#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Reflection/VPITimingCheck.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/StringSwitch.h"

#include <functional>
#include <limits>
#include <memory>
#include <numeric>
#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPREPAREPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

using namespace talos::simlowering;

/// Whether the grammar makes this expression operand a constant_expression
/// that lowering reads as a constant: a simple part-select bound (IEEE
/// 1800-2023 11.5.1), a replication count (11.4.12.1), or the count of a
/// replicated assignment pattern or an array pattern key (A.6.7.1).
static bool isConstantOperand(Operation *operand) {
  Operation *parent = operand->getParentOp();
  if (auto select = dyn_cast<semantic::SVRangeSelectExpressionOp>(parent))
    return select.getSelectionKind() ==
               semantic::SVRangeSelectionKind::Simple &&
           getFirstChild(parent) != operand;
  if (auto pattern =
          dyn_cast<semantic::SVStructuredAssignmentPatternExpressionOp>(
              parent)) {
    // Index setters follow the member and type setters as key/value pairs.
    uint64_t keys =
        pattern.getMemberSetterCount() + pattern.getTypeSetterCount();
    auto position = static_cast<uint64_t>(
        std::distance(operand->getBlock()->begin(), operand->getIterator()));
    return position >= keys && (position - keys) % 2 == 0 &&
           (position - keys) / 2 < pattern.getIndexSetterCount();
  }
  return isa<semantic::SVReplicationExpressionOp,
             semantic::SVReplicatedAssignmentPatternExpressionOp>(parent) &&
         getFirstChild(parent) == operand;
}

static bool containsResolutionOperation(Operation *root, Operation *nested) {
  for (Operation *current = nested; current; current = current->getParentOp())
    if (current == root)
      return true;
  return false;
}

static bool isResolutionStorageBase(Operation *lvalue, Operation *reference) {
  if (lvalue == reference)
    return isa<semantic::SVNamedValueExpressionOp,
               semantic::SVHierarchicalValueExpressionOp>(lvalue);
  SmallVector<Operation *> children = getChildren(lvalue);
  if (isa<semantic::SVMemberAccessExpressionOp,
          semantic::SVElementSelectExpressionOp,
          semantic::SVRangeSelectExpressionOp>(lvalue))
    return !children.empty() &&
           containsResolutionOperation(children.front(), reference) &&
           isResolutionStorageBase(children.front(), reference);
  if (isa<semantic::SVConcatenationExpressionOp>(lvalue))
    return llvm::any_of(children, [&](Operation *child) {
      return containsResolutionOperation(child, reference) &&
             isResolutionStorageBase(child, reference);
    });
  return false;
}

class TalosSimPreparePass
    : public impl::TalosSimPreparePassBase<TalosSimPreparePass> {
public:
  using Base = impl::TalosSimPreparePassBase<TalosSimPreparePass>;
  using Base::Base;

  void runOnOperation() override;
};

// IEEE 1800-2023 8.19: an instance constant may be assigned only once, in its
// class constructor. Count the assignments that can run along one constructor
// path: a sequence adds, if/case branches take the maximum, and an assignment
// in a loop body counts as two. A constructor with an early exit leaves the
// path structure undecided here, so it is not checked.
using ConstAssignmentCounts = llvm::StringMap<unsigned>;

static void checkConstructorConstAssignments(
    Operation *constructor, const llvm::StringSet<> &instanceConstants,
    bool &invalid) {
  bool undecided = false;
  // The last assignment to each constant in source order is the one that can
  // be the second.
  llvm::StringMap<Operation *> lastAssignment;
  auto assignedConstant = [&](Operation *assignment) -> StringRef {
    SmallVector<Operation *> children = getChildren(assignment);
    if (children.empty())
      return {};
    Operation *lvalue = children.front();
    if (auto access = dyn_cast<semantic::SVMemberAccessExpressionOp>(lvalue)) {
      // Only this.v names the object under construction.
      SmallVector<Operation *> base = getChildren(access);
      auto object = base.size() == 1 ? base.front() : nullptr;
      auto reference =
          object ? object->getAttrOfType<StringAttr>("referenced_path")
                 : StringAttr{};
      if (!reference || !reference.getValue().ends_with(".this"))
        return {};
    } else if (!isa<semantic::SVNamedValueExpressionOp>(lvalue)) {
      return {};
    }
    auto path = lvalue->getAttrOfType<StringAttr>("referenced_path");
    return path && instanceConstants.contains(path.getValue())
               ? path.getValue()
               : StringRef{};
  };
  auto add = [](ConstAssignmentCounts &into, const ConstAssignmentCounts &from,
                unsigned factor) {
    for (const auto &entry : from)
      into[entry.getKey()] += entry.getValue() * factor;
  };
  std::function<ConstAssignmentCounts(Operation *)> count =
      [&](Operation *op) -> ConstAssignmentCounts {
    ConstAssignmentCounts result;
    if (isa<semantic::SVReturnStatementOp, semantic::SVBreakStatementOp,
            semantic::SVContinueStatementOp, semantic::SVDisableStatementOp,
            semantic::SVDisableForkStatementOp>(op)) {
      undecided = true;
      return result;
    }
    SmallVector<Operation *> children = getChildren(op);
    if (isa<semantic::SVAssignmentExpressionOp>(op))
      if (StringRef constant = assignedConstant(op); !constant.empty()) {
        ++result[constant];
        lastAssignment[constant] = op;
      }
    if (auto conditional = dyn_cast<semantic::SVConditionalStatementOp>(op)) {
      // Conditions run before either branch; the branches exclude each other.
      size_t conditions = conditional.getConditionCount();
      ConstAssignmentCounts branches;
      for (auto [index, child] : llvm::enumerate(children)) {
        ConstAssignmentCounts inner = count(child);
        if (index < conditions) {
          add(result, inner, 1);
          continue;
        }
        for (const auto &entry : inner)
          branches[entry.getKey()] =
              std::max(branches[entry.getKey()], entry.getValue());
      }
      add(result, branches, 1);
      return result;
    }
    if (auto caseStatement = dyn_cast<semantic::SVCaseStatementOp>(op)) {
      auto layout = caseStatement.getLayout();
      if (!layout) {
        undecided = true;
        return result;
      }
      // The selector and labels run before any item body; the bodies exclude
      // each other.
      size_t firstBody = children.size() - layout->statements().size();
      ConstAssignmentCounts branches;
      for (auto [index, child] : llvm::enumerate(children)) {
        ConstAssignmentCounts inner = count(child);
        if (index < firstBody) {
          add(result, inner, 1);
          continue;
        }
        for (const auto &entry : inner)
          branches[entry.getKey()] =
              std::max(branches[entry.getKey()], entry.getValue());
      }
      add(result, branches, 1);
      return result;
    }
    bool loop = isa<semantic::SVForLoopStatementOp,
                    semantic::SVWhileLoopStatementOp,
                    semantic::SVDoWhileLoopStatementOp,
                    semantic::SVForeachLoopStatementOp,
                    semantic::SVRepeatLoopStatementOp,
                    semantic::SVForeverLoopStatementOp>(op);
    // Anything else, including a pattern or random case, a fork or a
    // conditional expression, either adds or cannot be decided structurally.
    if (isa<semantic::SVPatternCaseStatementOp, semantic::SVRandCaseStatementOp,
            semantic::SVRandSequenceStatementOp,
            semantic::SVConditionalExpressionOp>(op))
      undecided = true;
    for (Operation *child : children)
      add(result, count(child), 1);
    if (loop)
      for (auto &entry : result)
        entry.getValue() = std::min(2u, entry.getValue() * 2);
    return result;
  };
  ConstAssignmentCounts total = count(constructor);
  if (undecided)
    return;
  for (const auto &entry : total) {
    if (entry.getValue() < 2)
      continue;
    mlir::emitError(lastAssignment.lookup(entry.getKey())->getLoc())
        << "instance constant '" << entry.getKey()
        << "' can be assigned more than once in the constructor";
    invalid = true;
  }
}

} // namespace

namespace simlowering {

DesignPreparation::DesignPreparation(ModuleOp module,
                                     const TalosSimPreparePassOptions &options)
    : module(module), optimizeInputNets(options.optimizeInputNets),
      pruneUnusedCoverage(options.pruneUnusedCoverage),
      preserveVPIMethodBindings(options.preserveVPIMethodBindings),
      preserveVPIBoxBindings(options.preserveVPIBoxBindings),
      enableVPITimingWrites(options.enableVPITimingWrites),
      preserveVPIFrames(options.preserveVPIFrames) {}

// Helpers shared by the phase files.

uint32_t getStableDPIID(StringRef cIdentifier) {
  uint64_t hash = talos_stable_hash(cIdentifier.data(), cIdentifier.size());
  uint32_t result = static_cast<uint32_t>(hash ^ (hash >> 32));
  return result == 0 ? 1 : result;
}

semantic::SVSubroutineSymbolOp
constructorSourceFor(semantic::SVClassTypeOp classType) {
  for (Operation *child : getChildren(classType)) {
    semantic::SVSubroutineSymbolOp method = getClassMethod(child);
    if (method && method.getIsConstructor().value_or(false))
      return method;
  }
  return semantic::SVSubroutineSymbolOp{};
}

std::optional<uint64_t> getUnsigned64(IntegerAttr attribute) {
  if (!attribute || attribute.getValue().isNegative() ||
      attribute.getValue().getActiveBits() > 64)
    return std::nullopt;
  return attribute.getValue().getZExtValue();
}

bool isWrittenResolutionReference(Operation *reference) {
  for (Operation *ancestor = reference->getParentOp(); ancestor;
       ancestor = ancestor->getParentOp()) {
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(ancestor)) {
      SmallVector<Operation *> children = getChildren(assignment);
      size_t destinationIndex = assignment.getHasTimingControl() ? 1u : 0u;
      return destinationIndex < children.size() &&
             containsResolutionOperation(children[destinationIndex],
                                         reference) &&
             isResolutionStorageBase(children[destinationIndex], reference);
    }
    if (auto unary = dyn_cast<semantic::SVUnaryExpressionOp>(ancestor)) {
      using Unary = semantic::SVUnaryOperator;
      Unary kind = unary.getOperatorKind();
      if (kind != Unary::Preincrement && kind != Unary::Predecrement &&
          kind != Unary::Postincrement && kind != Unary::Postdecrement)
        continue;
      SmallVector<Operation *> children = getChildren(unary);
      return children.size() == 1 &&
             containsResolutionOperation(children.front(), reference) &&
             isResolutionStorageBase(children.front(), reference);
    }
  }
  return false;
}

Operation *getFirstChild(Operation *operation) {
  if (!operation || operation->getNumRegions() == 0 ||
      operation->getRegion(0).empty() ||
      operation->getRegion(0).front().empty())
    return nullptr;
  return &operation->getRegion(0).front().front();
}

bool DesignPreparation::usesContextStorage(
    Operation *source, const std::pair<std::string, DescriptorInfo> &capture) {
  return preparedCaptures.contextStorageSources.contains(source) &&
         isContextResolvableStorage(capture.second);
}

ArrayAttr DesignPreparation::sortedPaths(const llvm::StringSet<> &set) {
  SmallVector<StringRef> paths;
  for (const auto &entry : set)
    paths.push_back(entry.getKey());
  llvm::sort(paths);
  SmallVector<Attribute> attributes;
  attributes.reserve(paths.size());
  for (StringRef path : paths)
    attributes.push_back(builder.getStringAttr(path));
  return builder.getArrayAttr(attributes);
}

ArrayAttr DesignPreparation::readCaptureAttributes(Operation *source) {
  ArrayAttr &cached = readCaptureCache[source];
  if (!cached)
    cached = sortedPaths(unitReadCaptures[source]);
  return cached;
}

ArrayAttr DesignPreparation::writtenCaptureAttributes(Operation *source) {
  ArrayAttr &cached = writtenCaptureCache[source];
  if (!cached)
    cached = sortedPaths(unitWrittenCaptures[source]);
  return cached;
}

// The callee captures a caller provides: those not resolved through the
// context.
ArrayAttr DesignPreparation::calleeCaptureAttributes(Operation *source) {
  ArrayAttr &cached = calleeCaptureCache[source];
  if (cached)
    return cached;
  SmallVector<Attribute> captures;
  for (const auto &capture : unitCaptures[source])
    if (!usesContextStorage(source, capture))
      captures.push_back(builder.getStringAttr(capture.first));
  cached = builder.getArrayAttr(captures);
  return cached;
}

LogicalResult DesignPreparation::freezeRandomizeHookCaptures(
    semantic::SVCallExpressionOp call) {
  // Records the captures and reads of `hook`'s source subroutine.
  auto freeze =
      [&](sim::RandomizeHookAttr hook) -> FailureOr<sim::RandomizeHookAttr> {
    if (!hook)
      return hook;
    auto found = semanticSymbols.find(hook.getSource().getLeafReference());
    if (found == semanticSymbols.end()) {
      emitError(getSemanticLocation(call))
          << "randomization hook source no longer resolves";
      return failure();
    }
    return sim::RandomizeHookAttr::get(context, hook.getCallee(),
                                       hook.getOwner(), hook.getSource(),
                                       calleeCaptureAttributes(found->second),
                                       readCaptureAttributes(found->second));
  };
  if (auto pre = sim::get<sim::metadata::RandomPreHook>(call)) {
    FailureOr<sim::RandomizeHookAttr> frozen = freeze(pre);
    if (failed(frozen))
      return failure();
    sim::set<sim::metadata::RandomPreHook>(call, *frozen);
  }
  if (auto post = sim::get<sim::metadata::RandomPostHook>(call)) {
    FailureOr<sim::RandomizeHookAttr> frozen = freeze(post);
    if (failed(frozen))
      return failure();
    sim::set<sim::metadata::RandomPostHook>(call, *frozen);
  }
  auto nestedHooks = sim::get<sim::metadata::RandomNestedHooks>(call);
  if (!nestedHooks)
    return success();
  SmallVector<Attribute> frozenHooks;
  for (auto hooks : nestedHooks.getAsRange<sim::RandomNestedHooksAttr>()) {
    FailureOr<sim::RandomizeHookAttr> pre = freeze(hooks.getPre());
    FailureOr<sim::RandomizeHookAttr> post = freeze(hooks.getPost());
    if (failed(pre) || failed(post))
      return failure();
    frozenHooks.push_back(sim::RandomNestedHooksAttr::get(
        context, hooks.getObject(), *pre, *post));
  }
  sim::set<sim::metadata::RandomNestedHooks>(call,
                                             builder.getArrayAttr(frozenHooks));
  return success();
}

void DesignPreparation::freezeCallContract(semantic::SVCallExpressionOp call) {
  // Virtual-interface calls are frozen while the original semantic tree is
  // still intact.  Clones inherit this contract and must not try to resolve
  // the (by then potentially erased) semantic callees again.
  if (sim::has<sim::metadata::VirtualInterfaceCallees>(call))
    return;
  if (freezeRandModeContract(call))
    return;
  if (freezeConstraintModeContract(call))
    return;
  if (freezeObjectRandomDispatch(call))
    return;
  if (freezeRandomizeContract(call)) {
    if (failed(freezeRandomizeHookCaptures(call)))
      invalid = true;
    return;
  }
  SmallVector<const PreparedVirtualInterfaceCallee *> virtualTargets =
      preparedUnits.resolveVirtualInterfaceCallees(call);
  llvm::sort(virtualTargets, [&](const auto *lhs, const auto *rhs) {
    return preparedUnits.declarations.lookup(lhs->dispatchSource).getScopeId() <
           preparedUnits.declarations.lookup(rhs->dispatchSource).getScopeId();
  });
  Operation *targetSource = resolveDirectCallee(call);
  if (!targetSource && !virtualTargets.empty())
    targetSource = virtualTargets.front()->source;
  if (!targetSource)
    return;
  auto target = directCalleeNames.find(targetSource);
  assert(target != directCalleeNames.end() &&
         "resolved direct callee has no frozen symbol");
  sim::set<sim::metadata::Callee>(
      call, FlatSymbolRefAttr::get(context, target->second));
  // Calls nested in a covergroup plan are not executable until constructor
  // and sample helpers are materialized by LowerUnit. Keep their code units
  // visible to the early SymbolDCE through a normal symbol-use attribute on
  // the always-live root. A design-level pass removes this transient
  // inventory after LowerUnit replaces the semantic calls with executable
  // simulation.call ops.
  bool coverageCall =
      bool(call->getParentOfType<semantic::SVCovergroupTypeOp>());
  if (coverageCall)
    retainedCoverageSymbols.insert(
        FlatSymbolRefAttr::get(context, target->second));
  if (auto targetSubroutine =
          dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
      targetSubroutine && getOwningClass(targetSubroutine) &&
      !targetSubroutine.getIsStatic().value_or(false)) {
    sim::mark<sim::metadata::ClassInstance>(call);
    // In `super.member.method()`, Slang carries the super qualifier onto
    // the outer call even though the selected member is the receiver. Only
    // a call without an explicit receiver is a direct super-method call.
    bool directSuperDispatch =
        call.getIsSuperClass() && !call.getHasThisClass();
    if (directSuperDispatch)
      sim::mark<sim::metadata::ClassSuper>(call);
    if (targetSubroutine.getIsVirtual().value_or(false) && !directSuperDispatch)
      sim::mark<sim::metadata::ClassVirtual>(call);
    if (FlatSymbolRefAttr method =
            classMethodSymbols.lookup(targetSubroutine)) {
      sim::set<sim::metadata::ClassMethod>(call, method);
      if (coverageCall)
        retainedCoverageSymbols.insert(method);
      if (targetSubroutine.getIsVirtual().value_or(false)) {
        sim::set<sim::metadata::ClassSlot>(
            call, builder.getI64IntegerAttr(
                      virtualMethodSlots.lookup(targetSubroutine)));
        sim::set<sim::metadata::ClassSignature>(
            call, builder.getI64IntegerAttr(
                      virtualMethodSignatures.lookup(targetSubroutine)));
      }
    }
  } else if (auto targetSubroutine =
                 dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
             targetSubroutine && getOwningClass(targetSubroutine) &&
             targetSubroutine.getIsStatic().value_or(false) &&
             call.getHasThisClass()) {
    sim::mark<sim::metadata::StaticClassReceiver>(call);
  }
  bool dpiTarget = false;
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
      subroutine && subroutine.getIsDpiImport().value_or(false)) {
    dpiTarget = true;
    StringAttr cIdentifier = subroutine.getDpiCIdentifierAttr();
    dpi::set<dpi::ImportId>(call, builder.getI32IntegerAttr(
                                      getStableDPIID(cIdentifier.getValue())));
    dpi::set<dpi::CIdentifier>(call, cIdentifier);
    dpi::set<dpi::ScopeId>(
        call, builder.getI64IntegerAttr(scopes.lookupDPIScope(targetSource)));
    if (subroutine.getIsPure().value_or(false))
      dpi::mark<dpi::Pure>(call);
    if (subroutine.getIsDpiContext().value_or(false))
      dpi::mark<dpi::Context>(call);
    if (subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task)
      dpi::mark<dpi::Task>(call);
  }
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(targetSource);
      subroutine && !subroutine.getIsDpiImport().value_or(false) &&
      subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task)
    sim::mark<sim::metadata::IsTask>(call);
  sim::set<sim::metadata::CalleeCaptures>(
      call, calleeCaptureAttributes(targetSource));
  sim::set<sim::metadata::CalleeReadCaptures>(
      call, readCaptureAttributes(targetSource));
  sim::set<sim::metadata::CalleeWrittenCaptures>(
      call, writtenCaptureAttributes(targetSource));
  if (!virtualTargets.empty()) {
    SmallVector<Attribute> candidates;
    for (const PreparedVirtualInterfaceCallee *record : virtualTargets) {
      Operation *candidate = record->source;
      candidates.push_back(sim::VirtualInterfaceCalleeAttr::get(
          context,
          preparedUnits.declarations.lookup(record->dispatchSource)
              .getScopeId(),
          FlatSymbolRefAttr::get(context, directCalleeNames.lookup(candidate)),
          calleeCaptureAttributes(candidate), readCaptureAttributes(candidate),
          writtenCaptureAttributes(candidate)));
    }
    sim::set<sim::metadata::VirtualInterfaceCallees>(
        call, builder.getArrayAttr(candidates));
  }
  SmallVector<Attribute> formals;
  for (Operation *targetChild : getChildren(targetSource)) {
    auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(targetChild);
    if (!formal)
      continue;
    FailureOr<Type> formalType = getNormalizedSemanticType(formal);
    if (failed(formalType)) {
      invalid = true;
      continue;
    }
    std::optional<Type> semanticType = formal.getSemanticType();
    Type dpiSemanticType;
    if (dpiTarget && semanticType) {
      // Validate the C ABI here; unit lowering derives it from the type.
      if (failed(getDPIABIKind(*semanticType, getSemanticLocation(formal)))) {
        invalid = true;
        continue;
      }
      dpiSemanticType = *semanticType;
    }
    formals.push_back(sim::CalleeFormalAttr::get(
        context, getFormalDirection(formal.getDirection()), *formalType,
        semanticType && isSignedSemanticType(*semanticType),
        formal.getDirection() == semantic::SVArgumentDirection::Ref &&
            indirectRefTasks.contains(targetSource),
        isStaticFormal(formal), dpiSemanticType));
  }
  sim::set<sim::metadata::CalleeFormals>(call, builder.getArrayAttr(formals));
}

FlatSymbolRefAttr
DesignPreparation::constructorSymbolFor(semantic::SVClassTypeOp classType) {
  if (FlatSymbolRefAttr implicit = implicitConstructorSymbols.lookup(classType))
    return implicit;
  semantic::SVSubroutineSymbolOp method = constructorSourceFor(classType);
  auto found =
      method ? directCalleeNames.find(method) : directCalleeNames.end();
  return found == directCalleeNames.end()
             ? FlatSymbolRefAttr{}
             : FlatSymbolRefAttr::get(context, found->second);
}

Operation *DesignPreparation::constructorCaptureSourceFor(
    semantic::SVClassTypeOp classType) {
  if (semantic::SVSubroutineSymbolOp method = constructorSourceFor(classType))
    return method;
  return implicitConstructorSymbols.count(classType) ? classType.getOperation()
                                                     : nullptr;
}

void DesignPreparation::run() {
  // Assertion declaration bodies supply reflection of the written syntax.
  // Keep them outside process, event monitor, and capture inventories.
  for (auto body :
       llvm::make_early_inc_range(module.getOps<semantic::SVAssertionBodyOp>()))
    body->moveBefore(&assertionMetadata, assertionMetadata.end());
  // IEEE 1800-2023 27.5 and 37.85. Slang conversion already drops inactive
  // arms. Normalize direct Talos input before indexing any source identities.
  module.walk<WalkOrder::PreOrder>([](semantic::SVGenerateBlockSymbolOp block) {
    if (auto inactive = block->getAttrOfType<BoolAttr>("is_uninstantiated");
        inactive && inactive.getValue()) {
      // An indexed generate-array member is malformed if marked inactive.
      // Preserve it for the topology verifier to diagnose the bad index map.
      auto array = dyn_cast_if_present<semantic::SVGenerateBlockArraySymbolOp>(
          block->getParentOp());
      if (!array || !array.getArrayIndicesAttr())
        block.erase();
      return WalkResult::skip();
    }
    return WalkResult::advance();
  });
  if (failed(normalizeDefaultedConstructors(module)) ||
      failed(rewriteBuiltinBaseClasses(module))) {
    signalPassFailure();
    return;
  }
  semanticTypes.emplace(module);
  semanticTypeScope.emplace(*semanticTypes);
  if (failed(expandModportExpressions(module))) {
    signalPassFailure();
    return;
  }

  bool usesFunctionalCoverageDatabase = false;
  module.walk([&](semantic::SVCallExpressionOp call) {
    if (!call.getIsSystemCall())
      return;
    usesFunctionalCoverageDatabase |=
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases(
                {"$get_coverage", "$set_coverage_db_name", "$load_coverage_db"},
                true)
            .Default(false);
  });
  if (usesFunctionalCoverageDatabase) {
    SmallVector<Attribute> metrics;
    if (auto current = cov::get<cov::Metrics>(module))
      llvm::append_range(metrics, current);
    bool hasFunctional = llvm::any_of(metrics, [](Attribute attribute) {
      auto metric = dyn_cast<StringAttr>(attribute);
      return metric && metric.getValue() == "functional";
    });
    if (!hasFunctional) {
      metrics.push_back(StringAttr::get(context, "functional"));
      cov::set<cov::Metrics>(module, ArrayAttr::get(context, metrics));
    }
  }

  bool pruneCoverage = pruneUnusedCoverage;
  if (auto metrics = cov::get<cov::Metrics>(module))
    pruneCoverage &= !llvm::any_of(metrics, [](Attribute attribute) {
      auto metric = dyn_cast<StringAttr>(attribute);
      return metric && metric.getValue() == "functional";
    });

  FailureOr<ValidatedSemanticDesign> validation =
      validateSemanticDesign(module, pruneCoverage);
  if (failed(validation)) {
    signalPassFailure();
    return;
  }
  validated = std::move(*validation);
  semanticRoot = validated.root;
  OpBuilder coveragePlanBuilder(context);
  if (failed(materializeInheritedCovergroupPlans(semanticRoot,
                                                 coveragePlanBuilder)) ||
      failed(materializeCovergroupTypeOptionInitializers(
          semanticRoot, coveragePlanBuilder,
          validated.unusedEmbeddedCovergroupTypes))) {
    signalPassFailure();
    return;
  }
  // One walk decides which rarely used features are present, so that a design
  // without them does not pay a walk for each.
  semanticRoot->walk([&](Operation *op) {
    if (op->hasAttr("vpi_primitive_authored_delay"))
      primitiveAuthoredDelays.emplace_back(op->getParentOp(), op);
    if (isa<semantic::SVCheckerInstanceBodySymbolOp>(op)) {
      rareFeatures.checkers = true;
    } else if (isa<semantic::SVProceduralCheckerStatementOp>(op)) {
      rareFeatures.proceduralCheckers = true;
    } else if (isa<semantic::SVClassPropertySymbolOp>(op)) {
      rareFeatures.classes = true;
    } else if (isa<semantic::SVSystemTimingCheckSymbolOp>(op)) {
      rareFeatures.timingChecks = true;
    } else if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op)) {
      StringRef name = call.getCalleeName();
      rareFeatures.triggered |= name == "triggered";
      rareFeatures.matched |= name == "matched";
      rareFeatures.getpattern |= name == "$getpattern";
      rareFeatures.stacktrace |= name == "$stacktrace";
    }
  });
  // This inventory is source-only. Keep it out of primitive terminal
  // discovery, capture analysis and actor bodies.
  std::unique_ptr<Block> delayExpressions;
  if (!primitiveAuthoredDelays.empty()) {
    delayExpressions = std::make_unique<Block>();
    llvm::SmallPtrSet<Operation *, 8> owners;
    for (auto [owner, delay] : primitiveAuthoredDelays) {
      if (!isa_and_nonnull<semantic::SVPrimitiveInstanceSymbolOp,
                           semantic::SVInstanceArraySymbolOp>(owner) ||
          !isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(
              delay) ||
          !owners.insert(owner).second) {
        delay->emitOpError("requires one exact primitive delay owner");
        signalPassFailure();
        return;
      }
      delay->remove();
      delayExpressions->push_back(delay);
    }
  }
  if (rareFeatures.proceduralCheckers)
    bindProceduralCheckerClocks(semanticRoot, coveragePlanBuilder);
  if (rareFeatures.triggered)
    rewriteTriggeredLocalOutputs(semanticRoot, coveragePlanBuilder);
  if (failed(
          resolveInferredAssertionQueries(semanticRoot, coveragePlanBuilder)) ||
      failed(rebindVirtualInterfaceCallDefaults(semanticRoot, semanticSymbols,
                                                coveragePlanBuilder))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.checkers &&
      failed(synthesizeCheckerOutputs(semanticRoot, semanticSymbols,
                                      coveragePlanBuilder))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.checkers && failed(synthesizeFreeCheckerVariables(
                                   semanticRoot, coveragePlanBuilder))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.proceduralCheckers)
    synthesizeProceduralCheckers(semanticRoot, semanticSymbols,
                                 coveragePlanBuilder);
  if (rareFeatures.matched &&
      failed(synthesizeMatchedTrackers(semanticRoot, coveragePlanBuilder,
                                       matchedTrackers))) {
    signalPassFailure();
    return;
  }
  if (rareFeatures.timingChecks &&
      !sim::has<sim::metadata::NoNegativeTimingChecks>(module) &&
      failed(synthesizeExplicitDelayedDrivers(semanticRoot, coveragePlanBuilder,
                                              explicitDelayedSources))) {
    signalPassFailure();
    return;
  }

  // IEEE 1800-2023 8.19: an instance constant takes its value once, in the
  // class constructor.
  if (rareFeatures.classes) {
    llvm::StringSet<> instanceConstants;
    semanticRoot->walk([&](semantic::SVClassPropertySymbolOp property) {
      if (property.getIsConst().value_or(false) &&
          property.getLifetime() != semantic::SVVariableLifetime::Static &&
          getChildren(property).empty())
        instanceConstants.insert(getHierarchyName(property));
    });
    if (!instanceConstants.empty())
      semanticRoot->walk([&](semantic::SVSubroutineSymbolOp subroutine) {
        if (subroutine.getIsConstructor().value_or(false))
          checkConstructorConstAssignments(subroutine, instanceConstants,
                                           invalid);
      });
  }

  // IEEE 1800-2023 D.3: $getpattern "may only be used in a continuous
  // assignment statement where the left-hand side is a concatenation of scalar
  // nets and the argument to the system function is a memory element
  // reference."
  if (rareFeatures.getpattern)
    semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
      if (!call.getIsSystemCall() || call.getCalleeName() != "$getpattern")
        return;
      Operation *use = call->getParentOp();
      while (isa_and_nonnull<semantic::SVConversionExpressionOp>(use))
        use = use->getParentOp();
      auto assignment =
          dyn_cast_or_null<semantic::SVAssignmentExpressionOp>(use);
      SmallVector<Operation *> operands =
          assignment ? getChildren(assignment) : SmallVector<Operation *>{};
      auto target = operands.empty()
                        ? semantic::SVConcatenationExpressionOp{}
                        : dyn_cast<semantic::SVConcatenationExpressionOp>(
                              operands.front());
      bool placed =
          target && isa_and_nonnull<semantic::SVContinuousAssignSymbolOp>(
                        assignment->getParentOp());
      auto isScalarNet = [&](Operation *operand) {
        auto reference =
            operand->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto type = operand->getAttrOfType<TypeAttr>("semantic_type");
        auto symbol = reference
                          ? semanticSymbols.find(reference.getLeafReference())
                          : semanticSymbols.end();
        return symbol != semanticSymbols.end() &&
               isa<semantic::SVNetSymbolOp>(symbol->second) && type &&
               getSemanticPackedWidth(type.getValue()) == 1;
      };
      placed = placed && llvm::all_of(getChildren(target), isScalarNet);
      SmallVector<Operation *> arguments = getChildren(call);
      auto element = arguments.size() == 1
                         ? dyn_cast<semantic::SVElementSelectExpressionOp>(
                               arguments.front())
                         : semantic::SVElementSelectExpressionOp{};
      SmallVector<Operation *> selected =
          element ? getChildren(element) : SmallVector<Operation *>{};
      auto arrayType =
          selected.empty()
              ? TypeAttr{}
              : selected.front()->getAttrOfType<TypeAttr>("semantic_type");
      // A select of a packed vector names a bit, not a memory element.
      if (!placed || !arrayType ||
          getSemanticPackedWidth(arrayType.getValue())) {
        emitError(getSemanticLocation(call))
            << "$getpattern may only be used in a continuous assignment to a "
               "concatenation of scalar nets with a memory element as its "
               "argument";
        invalid = true;
      }
    });

  // IEEE 1800-2023 20.17.2: $stacktrace reports the call stack from its
  // caller up to the top-level process. Generated code keeps no activation
  // records, so record the frames only where one chain of call sites is known
  // at compile time: each subroutine on it has exactly one static call site.
  // A subroutine with several callers, a class method (dispatch is dynamic)
  // or a recursive chain ends the list at the last unambiguous frame.
  if (rareFeatures.stacktrace) {
    SmallVector<Operation *> stacktraces;
    llvm::StringMap<SmallVector<Operation *>> callSites;
    semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
      auto name = call->getAttrOfType<StringAttr>("callee_name");
      auto system = call->getAttrOfType<BoolAttr>("is_system_call");
      if (system && system.getValue()) {
        if (name && name.getValue() == "$stacktrace")
          stacktraces.push_back(call);
        return;
      }
      if (auto path = call->getAttrOfType<StringAttr>("referenced_path"))
        callSites[path.getValue()].push_back(call);
    });
    auto enclosingSubroutine = [](Operation *op) {
      return op->getParentOfType<semantic::SVSubroutineSymbolOp>();
    };
    auto scopeName = [](Operation *op) -> StringRef {
      for (; op; op = op->getParentOp())
        if (op->hasAttrOfType<StringAttr>("hierarchical_name"))
          return getDisplayHierarchyName(op);
      return "$root";
    };
    auto describe = [&](Operation *op) {
      std::string text = scopeName(op).str();
      if (auto file = dyn_cast<FileLineColLoc>(getSemanticLocation(op)))
        text += (Twine(" at ") + file.getFilename().getValue() + ":" +
                 Twine(file.getLine()))
                    .str();
      return text;
    };
    for (Operation *stacktrace : stacktraces) {
      SmallVector<Attribute> frames;
      llvm::StringSet<> visited;
      semantic::SVSubroutineSymbolOp current = enclosingSubroutine(stacktrace);
      while (current && !current->getParentOfType<semantic::SVClassTypeOp>() &&
             visited.insert(getHierarchyName(current)).second) {
        auto sites = callSites.find(getHierarchyName(current));
        if (sites == callSites.end() || sites->second.size() != 1)
          break;
        Operation *site = sites->second.front();
        frames.push_back(StringAttr::get(context, describe(site)));
        current = enclosingSubroutine(site);
      }
      if (!frames.empty())
        stacktrace->setAttr("talos.stacktrace_frames",
                            ArrayAttr::get(context, frames));
    }
  }

  // Propagate stale frontend folds through expression parents in postorder.
  // Each expression enters this set at most once, avoiding a repeated upward
  // walk (and quadratic behavior) when one expression contains many affected
  // literals or compile-time queries.
  llvm::SmallPtrSet<Operation *, 16> staleFoldExpressions;
  // Expressions whose fold is withdrawn only because they contain a user
  // function call. Their frontend value is still the elaboration value.
  llvm::SmallPtrSet<Operation *, 16> callFoldExpressions;
  auto isSemanticExpression = [](Operation *operation) {
    return operation && operation->getName().getStringRef().starts_with(
                            "talos.sv.expression.");
  };

  // Freeze call-specific frontend facts while the whole elaborated inventory
  // is still available. This walk already visits every operation for
  // `$dumpports`, so repairing an affected expression chain below adds no
  // additional whole-design traversal.
  semanticRoot->walk<WalkOrder::PostOrder>([&](Operation *operation) {
    bool staleFold = staleFoldExpressions.erase(operation);
    bool callFold = callFoldExpressions.erase(operation);

    // IEEE 1800-2017 5.7.1: "Unsized unsigned literal constants where the
    // high-order bit is unknown (X or x) or three-state (Z or z) shall be
    // extended to the size of the expression containing the literal
    // constant." Slang widens such a literal with the zero padding of an
    // ordinary conversion, so its cached value -- and every fold computed
    // from it -- describes the wrong operand. Lowering fills the unknown bit
    // instead, so hand these expressions to it.
    if (std::optional<unsigned> filled =
            getUnsizedUnknownFillWidth(operation)) {
      Operation *widened = operation->getParentOp();
      auto widenedType = widened
                             ? widened->getAttrOfType<TypeAttr>("semantic_type")
                             : TypeAttr{};
      std::optional<uint64_t> widenedWidth =
          widenedType ? getSemanticPackedWidth(widenedType.getValue())
                      : std::nullopt;
      if (widenedWidth && *widenedWidth > *filled &&
          isSemanticExpression(widened))
        staleFoldExpressions.insert(widened);
    }

    // IEEE 1800-2023 32.4.3: an SDF-annotated specparam changes the value of
    // every expression that contains it, so its frontend fold and those of its
    // ancestors are stale.
    if (operation->hasAttr("sdf_annotated_specparam"))
      staleFold = true;

    auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);

    // IEEE 1800-2017 13.4.2 gives locals in an ordinary static function
    // persistent simulation state, while 13.4.3 initializes them afresh for
    // each elaboration-time constant-function invocation. Slang can therefore
    // cache a valid elaboration value on a call that has different run-time
    // behavior. Preserve the call's cached value for consumers that explicitly
    // require a constant operand (for example, a part-select width), but never
    // let it fold an executable expression containing the call. A direct call
    // condition has no expression parent, so invalidate the call itself there.
    if (call && !call.getIsSystemCall()) {
      Operation *parent = operation->getParentOp();
      if (isSemanticExpression(parent))
        callFoldExpressions.insert(parent);
      else
        staleFold = true;
    }

    // IEEE 1800-2017 20.7 expands intermediate typedefs before numbering
    // dimensions. Slang's cached value currently uses the flattened storage
    // order, and enclosing expressions can therefore carry stale folds too.
    // Keep all unaffected frontend folds, but recompute this short expression
    // chain from the corrected compile-time query constants.
    if (call && call->hasAttr(arrayQueryDimensionsAttrName))
      staleFold = true;

    if ((staleFold || callFold) && isSemanticExpression(operation)) {
      // IEEE 1800-2017 13.4.3 evaluates a constant function call in a
      // constant expression at elaboration, with fresh locals, so a constant
      // operand withdrawn only for a call keeps its value for that use.
      if (!staleFold && isConstantOperand(operation))
        if (auto folded =
                operation->getAttrOfType<StringAttr>(foldedConstantAttrName))
          operation->setAttr(elaboratedConstantAttrName, folded);
      operation->removeAttr(foldedConstantAttrName);
      Operation *parent = operation->getParentOp();
      if (isSemanticExpression(parent))
        (staleFold ? staleFoldExpressions : callFoldExpressions).insert(parent);
    }

    if (!call)
      return;

    // `$dumpports` selections are arbitrary-symbol expressions whose semantic
    // type is void, so their module-instance kind is otherwise lost when code
    // units are isolated from the semantic symbol table.
    if (!call.getIsSystemCall() || call.getCalleeName() != "$dumpports")
      return;
    for (Operation *child : getChildren(call)) {
      auto selection = dyn_cast<semantic::SVArbitrarySymbolExpressionOp>(child);
      if (!selection)
        continue;
      auto found = semanticSymbols.find(
          selection.getReferencedSymbol().getLeafReference());
      Operation *target =
          found == semanticSymbols.end() ? nullptr : found->second;
      semantic::SVDefinitionSymbolOp definition;
      if (auto instance =
              dyn_cast_or_null<semantic::SVInstanceSymbolOp>(target)) {
        if (auto reference = instance.getReferencedSymbolAttr()) {
          auto source = semanticSymbols.find(reference.getLeafReference());
          if (source != semanticSymbols.end())
            definition =
                dyn_cast<semantic::SVDefinitionSymbolOp>(source->second);
        }
      }
      if (definition &&
          definition.getDefinitionKind() == semantic::SVDefinitionKind::Module)
        sim::mark<sim::metadata::DumpportsScope>(selection);
    }
  });

  // A sequence used as a procedural event is a static assertion instance
  // (IEEE 1800-2023 9.4.2.4). Mark the referenced declaration so preparation
  // can materialize one time-zero endpoint monitor and one shared event
  // descriptor. An instance with actual arguments is its own assertion
  // instance: it gets a private declaration whose body is the instance's
  // substituted body. An `iff` qualifies only the waiter. The bounded monitor
  // has no local-variable execution ABI, so local variables are rejected
  // instead of starting an inexact process-local monitor.
  SmallVector<semantic::SVAssertionInstanceExpressionOp> sequenceEvents;
  auto collectSequenceEvent = [&](Operation *expression) {
    auto instance =
        dyn_cast_or_null<semantic::SVAssertionInstanceExpressionOp>(expression);
    auto type = instance ? instance->getAttrOfType<TypeAttr>("semantic_type")
                         : TypeAttr{};
    if (type && isa<semantic::SequenceType>(type.getValue()))
      sequenceEvents.push_back(instance);
  };
  semanticRoot->walk([&](Operation *operation) {
    SmallVector<Operation *> children = getChildren(operation);
    if (children.empty())
      return;
    // 16.13.6: `.triggered` observes the same endpoint as an event control.
    auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);
    if (isa<semantic::SVSignalEventControlOp>(operation) ||
        (call && call.getCalleeName() == "triggered"))
      collectSequenceEvent(children.front());
  });
  for (semantic::SVAssertionInstanceExpressionOp instance : sequenceEvents) {
    if (instance.getLocalVariableCount() != 0) {
      emitError(getSemanticLocation(instance))
          << "sequence event controls with local variables are not "
             "executable by the bounded endpoint monitor";
      invalid = true;
      continue;
    }
    auto symbol =
        semanticSymbols.find(instance.getReferencedSymbol().getLeafReference());
    auto sequence =
        symbol == semanticSymbols.end()
            ? semantic::SVSequenceSymbolOp{}
            : dyn_cast<semantic::SVSequenceSymbolOp>(symbol->second);
    if (!sequence) {
      emitError(getSemanticLocation(instance))
          << "sequence event control does not resolve to a named sequence";
      invalid = true;
      continue;
    }
    if (instance.getArgumentCount() != 0) {
      bool automaticArgument = false;
      instance->walk([&](Operation *nested) {
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        auto found = reference
                         ? semanticSymbols.find(reference.getLeafReference())
                         : semanticSymbols.end();
        automaticArgument |= found != semanticSymbols.end() &&
                             isAutomaticLocalSymbol(found->second);
      });
      if (automaticArgument) {
        emitError(getSemanticLocation(instance))
            << "arguments of a sequence event control shall be static";
        invalid = true;
        continue;
      }
      auto node = instance->getAttrOfType<IntegerAttr>("node_id");
      std::string suffix =
          "$event" + std::to_string(node ? node.getValue().getZExtValue() : 0);
      std::string path = (getHierarchyName(sequence) + "." + suffix).str();
      OpBuilder declarationBuilder(context);
      declarationBuilder.setInsertionPointAfter(sequence);
      auto declaration = cast<semantic::SVSequenceSymbolOp>(
          declarationBuilder.cloneWithoutRegions(*sequence));
      declaration->setAttr(SymbolTable::getSymbolAttrName(),
                           declarationBuilder.getStringAttr(
                               sequence.getSymName() + "." + suffix));
      declaration->setAttr("hierarchical_name",
                           declarationBuilder.getStringAttr(path));
      declaration.setPortCount(0);
      declaration.setPortSymbolsAttr(declarationBuilder.getArrayAttr({}));
      declaration.setPortPathsAttr(declarationBuilder.getArrayAttr({}));
      declaration.setHasDefaultInstance(true);
      Block *body = new Block;
      declaration->getRegion(0).push_back(body);
      declarationBuilder.setInsertionPointToEnd(body);
      Operation *own = declarationBuilder.clone(*instance);
      own->setAttr("referenced_path", declarationBuilder.getStringAttr(path));
      instance->setAttr("referenced_path",
                        declarationBuilder.getStringAttr(path));
      sequence = declaration;
    }
    bool firstEndpointUse =
        !sim::has<sim::metadata::SequenceEndpointEvent>(sequence);
    sim::mark<sim::metadata::SequenceEndpointEvent>(sequence);
    if (!firstEndpointUse)
      continue;

    // IEEE 1800-2017 16.13.6 applies sampled-function clock inference to a
    // sequence instantiated in an event expression. Materialize the available
    // default clock only for a sequence that actually needs an endpoint
    // monitor; ordinary sequence declarations retain their compact AST.
    SmallVector<Operation *> declarationChildren = getChildren(sequence);
    auto defaultInstance =
        declarationChildren.size() == 1
            ? dyn_cast<semantic::SVAssertionInstanceExpressionOp>(
                  declarationChildren.front())
            : semantic::SVAssertionInstanceExpressionOp{};
    SmallVector<Operation *> defaultInstanceChildren =
        defaultInstance ? getChildren(defaultInstance)
                        : SmallVector<Operation *>{};
    Operation *declarationBody =
        defaultInstance && defaultInstance.getHasExpandedBody() &&
                defaultInstanceChildren.size() ==
                    1 + defaultInstance.getArgumentCount()
            ? defaultInstanceChildren.front()
            : nullptr;
    if (!declarationBody ||
        isa<semantic::SVClockingAssertionExprOp>(declarationBody))
      continue;
    auto defaultClock =
        sequence->getAttrOfType<SymbolRefAttr>("default_clocking_symbol");
    auto clockingSymbol =
        defaultClock ? semanticSymbols.find(defaultClock.getLeafReference())
                     : semanticSymbols.end();
    auto clocking = clockingSymbol == semanticSymbols.end()
                        ? semantic::SVClockingBlockSymbolOp{}
                        : dyn_cast<semantic::SVClockingBlockSymbolOp>(
                              clockingSymbol->second);
    if (!clocking)
      continue;
    SmallVector<Operation *> clockingChildren = getChildren(clocking);
    auto clockEvent = llvm::find_if(clockingChildren, [](Operation *child) {
      return isa<semantic::SVSignalEventControlOp,
                 semantic::SVEventListControlOp>(child);
    });
    if (clockEvent == clockingChildren.end())
      continue;
    OpBuilder endpointBuilder(context);
    endpointBuilder.setInsertionPointToEnd(&sequence->getRegion(0).front());
    Operation *resolvedClock = endpointBuilder.clone(**clockEvent);
    sim::mark<sim::metadata::SequenceEndpointDefaultClock>(resolvedClock);
  }

  // Freeze the normalized storage type of every assertion local on its
  // expanded instance. Local declarations remain in the semantic symbol
  // inventory rather than the executable code unit, while the monitor needs
  // their exact types to materialize per-attempt state after isolation.
  semanticRoot->walk([&](semantic::SVAssertionInstanceExpressionOp instance) {
    SmallVector<Attribute> types;
    for (Attribute attribute : instance.getLocalVariableSymbols()) {
      auto reference = dyn_cast<SymbolRefAttr>(attribute);
      if (!reference) {
        emitError(getSemanticLocation(instance))
            << "assertion local variable has an invalid symbol reference";
        invalid = true;
        return;
      }
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      auto local =
          symbol == semanticSymbols.end()
              ? semantic::SVLocalAssertionVarSymbolOp{}
              : dyn_cast<semantic::SVLocalAssertionVarSymbolOp>(symbol->second);
      FailureOr<Type> type =
          local ? getNormalizedSemanticType(local) : FailureOr<Type>(failure());
      if (!local || failed(type)) {
        emitError(getSemanticLocation(instance))
            << "assertion local variable does not resolve to an executable "
               "type";
        invalid = true;
        return;
      }
      types.push_back(TypeAttr::get(*type));
    }
    sim::set<sim::metadata::AssertionLocalTypes>(
        instance, ArrayAttr::get(context, types));
    // IEEE 1800-2023 16.8.2: an assignment to an input local formal does not
    // reach its actual, and the bounded monitor gives a nested instance's
    // formal the cell of its actual.
    if (!instance->getParentOfType<semantic::SVAssertionInstanceExpressionOp>())
      return;
    for (auto [formal, path] :
         llvm::zip_equal(instance.getArgumentFormalSymbols(),
                         instance.getArgumentFormalPaths())) {
      auto symbol =
          semanticSymbols.find(cast<SymbolRefAttr>(formal).getLeafReference());
      auto port =
          symbol == semanticSymbols.end()
              ? semantic::SVAssertionPortSymbolOp{}
              : dyn_cast<semantic::SVAssertionPortSymbolOp>(symbol->second);
      if (!port || !port.getIsLocalVariable() ||
          port.getDirection().value_or(semantic::SVArgumentDirection::In) !=
              semantic::SVArgumentDirection::In)
        continue;
      instance->walk(
          [this, path = path](semantic::SVAssignmentExpressionOp assignment) {
            SmallVector<Operation *> operands = getChildren(assignment);
            auto target = operands.empty()
                              ? StringAttr{}
                              : operands.front()->getAttrOfType<StringAttr>(
                                    "referenced_path");
            if (target != path)
              return;
            emitError(getSemanticLocation(assignment))
                << "assigning to an input local formal of a nested assertion "
                   "instance is not executable by the bounded monitor";
            invalid = true;
          });
    }
  });

  // IEEE 1800-2017 23.2.2.4 allows a default value only on an input port, so an
  // initializer on an output port is not a port default: 23.2.2.3 makes an
  // explicitly typed output port a variable, and the initializer is that
  // variable's declaration assignment. IEEE 1800-2017 10.5 requires it to be
  // applied before any initial or always procedure starts.
  //
  // The frontend mirrors slang, which parents the expression under the port
  // symbol where nothing consumes it. Give it to the port's variable so the
  // ordinary static-initializer path below picks it up.
  semanticRoot->walk([&](semantic::SVPortSymbolOp port) {
    if (port.getDirection() != semantic::SVArgumentDirection::Out)
      return;
    SmallVector<Operation *> initializer = getChildren(port);
    if (initializer.size() != 1)
      return;
    Operation *body = port->getParentOp();
    if (!body)
      return;
    StringRef portPath = getHierarchyName(port);
    for (Operation *sibling : getChildren(body)) {
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(sibling);
      if (!variable || getHierarchyName(variable) != portPath ||
          !getChildren(variable).empty())
        continue;
      Region &target = variable.getBody();
      if (target.empty())
        target.emplaceBlock();
      initializer.front()->moveBefore(&target.front(), target.front().end());
      break;
    }
  });

  semanticRoot->walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (isCompileTimeOnlyInstanceMember(op))
      return;
    if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op);
        subroutine && subroutine.getIsBuiltin().value_or(false))
      return;
    auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(op);
    bool staticInitializer =
        property &&
        property.getLifetime() == semantic::SVVariableLifetime::Static &&
        !getChildren(property).empty();
    auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
    bool initializedStaticLocal =
        variable &&
        variable.getLifetime() == semantic::SVVariableLifetime::Static &&
        isNestedInCodeUnit(variable) && !getChildren(variable).empty();
    bool designInitializer = variable && !isNestedInCodeUnit(variable) &&
                             !isAutomaticLocalSymbol(variable) &&
                             !getChildren(variable).empty();
    auto net = dyn_cast<semantic::SVNetSymbolOp>(op);
    bool netInitializer = net && !getNetInitializerExpressions(net).empty();
    if (isCodeUnit(op) ||
        (isa<semantic::SVSystemTimingCheckSymbolOp>(op) &&
         sim::has<sim::metadata::BasicTimingCheck>(op)) ||
        staticInitializer || initializedStaticLocal || designInitializer ||
        netInitializer || sim::has<sim::metadata::SequenceEndpointEvent>(op) ||
        (isa<semantic::SVClockingBlockSymbolOp>(op) &&
         (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
          op->hasAttr(clockingEventListAttrName))))
      sourceUnits.push_back(op);
  });

  // Enum identity is intentionally erased when semantic values are normalized
  // to executable packed types. Freeze the frontend's exact enumerator
  // inventory on enum operations before code units are cloned so lowering can
  // preserve the LRM membership and name lookups without consulting semantic
  // symbols. The frontend inventory is required because anonymous and local
  // typedef enums do not necessarily have a standalone semantic declaration.
  struct EnumMethodInventory {
    ArrayAttr values;
    ArrayAttr names;
  };
  llvm::DenseMap<Type, EnumMethodInventory> enumMethodInventories;
  llvm::DenseSet<Type> ambiguousEnumMethodInventories;
  semanticRoot.walk([&](Operation *operation) {
    if (auto enumeration = dyn_cast<semantic::SVEnumTypeOp>(operation)) {
      enumDeclarations.try_emplace(enumeration.getSemanticType(), enumeration);
      return;
    }
    auto call = dyn_cast<semantic::SVCallExpressionOp>(operation);
    if (!call)
      return;
    ArrayAttr values = call.getEnumMethodValuesAttr();
    ArrayAttr names = call.getEnumMethodNamesAttr();
    SmallVector<Operation *> arguments = getChildren(call);
    if (!values || values.empty() || !names || names.size() != values.size() ||
        arguments.empty())
      return;
    auto receiverType =
        arguments.front()->getAttrOfType<TypeAttr>("semantic_type");
    if (!receiverType || !isa<semantic::EnumType>(receiverType.getValue()))
      return;
    Type type = receiverType.getValue();
    auto [iterator, inserted] = enumMethodInventories.try_emplace(
        type, EnumMethodInventory{values, names});
    if (!inserted && (iterator->second.values != values ||
                      iterator->second.names != names)) {
      enumMethodInventories.erase(iterator);
      ambiguousEnumMethodInventories.insert(type);
    }
  });
  auto freezeEnumTypeValues =
      [&](Operation *owner, Type semanticType, ArrayAttr spellings,
          StringRef description) -> FailureOr<ArrayAttr> {
    FailureOr<Type> normalized =
        normalizeSemanticType(semanticType, getSemanticLocation(owner), owner);
    if (failed(normalized))
      return failure();
    Type scalar = sim::getPackedScalarType(*normalized);
    std::optional<unsigned> width =
        scalar ? sim::getPackedWidth(scalar) : std::nullopt;
    if (!isa<semantic::EnumType>(semanticType) || !spellings ||
        spellings.empty()) {
      emitError(getSemanticLocation(owner))
          << description << " has no valid enumerator inventory";
      return failure();
    }
    if (!width) {
      emitError(getSemanticLocation(owner))
          << description << " has a non-integral enum type";
      return failure();
    }
    unsigned enumWidth = width.value();
    SmallVector<Attribute> values;
    values.reserve(spellings.size());
    Type planeType = IntegerType::get(context, enumWidth);
    for (Attribute attribute : spellings) {
      auto spelling = dyn_cast<StringAttr>(attribute);
      FailureOr<ParsedConstant> parsed =
          spelling ? parseSVInteger(spelling.getValue(), enumWidth,
                                    getSemanticLocation(owner))
                   : FailureOr<ParsedConstant>(failure());
      if (failed(parsed)) {
        emitError(getSemanticLocation(owner))
            << description << " has a malformed enumerator value";
        return failure();
      }
      ArrayAttr planes = ArrayAttr::get(
          context, {IntegerAttr::get(planeType, parsed->value),
                    IntegerAttr::get(planeType, parsed->unknown)});
      values.push_back(sim::FrozenConstantAttr::get(
          context, *normalized, planes, isSignedSemanticType(semanticType)));
    }
    return ArrayAttr::get(context, values);
  };
  auto freezeEnumValues = [&](Operation *owner, Operation *typedValue,
                              ArrayAttr spellings,
                              StringRef description) -> FailureOr<ArrayAttr> {
    auto semanticType = typedValue->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType) {
      emitError(getSemanticLocation(owner))
          << description << " has no valid enumerator inventory";
      return failure();
    }
    return freezeEnumTypeValues(owner, semanticType.getValue(), spellings,
                                description);
  };
  // The frontend's exact domain of every enum type, which also covers types
  // with no imported declaration. Equal display names from different scopes
  // are ambiguous and left unnamed.
  llvm::DenseMap<Type, EnumMethodInventory> frozenEnumInventories;
  llvm::DenseSet<Type> ambiguousFrozenEnumInventories;
  if (auto domains = module->getAttrOfType<ArrayAttr>("talos.enum_domains"))
    for (Attribute attribute : domains) {
      auto domain = dyn_cast<DictionaryAttr>(attribute);
      auto type = domain ? domain.getAs<TypeAttr>("type") : TypeAttr();
      auto values = domain ? domain.getAs<ArrayAttr>("values") : ArrayAttr();
      auto names = domain ? domain.getAs<ArrayAttr>("names") : ArrayAttr();
      if (!type || !values || !names || values.size() != names.size())
        continue;
      auto [entry, inserted] = frozenEnumInventories.try_emplace(
          type.getValue(), EnumMethodInventory{values, names});
      if (!inserted &&
          (entry->second.values != values || entry->second.names != names))
        ambiguousFrozenEnumInventories.insert(type.getValue());
    }
  // Enumerator values and names of `type` in declaration order.
  auto lookupEnumInventory =
      [&](Type type) -> FailureOr<std::optional<EnumMethodInventory>> {
    if (auto declaration = enumDeclarations.find(type);
        declaration != enumDeclarations.end()) {
      SmallVector<Attribute> values;
      SmallVector<Attribute> names;
      for (Operation *member : getChildren(declaration->second)) {
        auto enumerator = dyn_cast<semantic::SVEnumValueSymbolOp>(member);
        if (!enumerator)
          continue;
        auto value = enumerator->getAttrOfType<StringAttr>("constant_value");
        auto name = enumerator->getAttrOfType<StringAttr>("name");
        if (!value || !name) {
          emitError(getSemanticLocation(enumerator))
              << "formatted enum has malformed declaration inventory";
          return failure();
        }
        values.push_back(value);
        names.push_back(name);
      }
      return std::optional<EnumMethodInventory>(EnumMethodInventory{
          ArrayAttr::get(context, values), ArrayAttr::get(context, names)});
    }
    if (auto inventory = enumMethodInventories.find(type);
        inventory != enumMethodInventories.end() &&
        !ambiguousEnumMethodInventories.contains(type))
      return std::optional<EnumMethodInventory>(inventory->second);
    if (auto inventory = frozenEnumInventories.find(type);
        inventory != frozenEnumInventories.end() &&
        !ambiguousFrozenEnumInventories.contains(type))
      return std::optional<EnumMethodInventory>(inventory->second);
    return std::optional<EnumMethodInventory>();
  };
  // IEEE 1800-2023 21.2.1.6: an assignment pattern traverses unpacked types
  // and packed structures down to their singular elements, and prints each
  // enum element by name.
  std::function<void(Type, llvm::SetVector<Type> &)> collectPatternEnums =
      [&](Type type, llvm::SetVector<Type> &enums) {
        if (isa<semantic::EnumType>(type)) {
          enums.insert(type);
        } else if (auto aggregate =
                       dyn_cast<semantic::SourceAggregateType>(type)) {
          for (Attribute field : aggregate.getFields())
            if (auto dictionary = dyn_cast<DictionaryAttr>(field))
              if (auto fieldType = dictionary.getAs<TypeAttr>("type"))
                collectPatternEnums(fieldType.getValue(), enums);
        } else if (auto array =
                       dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
          collectPatternEnums(array.getElementType(), enums);
        } else if (auto array = dyn_cast<semantic::UnpackedArrayType>(type)) {
          collectPatternEnums(array.getElementType(), enums);
        } else if (auto queue = dyn_cast<semantic::QueueType>(type)) {
          collectPatternEnums(queue.getElementType(), enums);
        } else if (auto array = dyn_cast<semantic::DynArrayType>(type)) {
          collectPatternEnums(array.getElementType(), enums);
        } else if (auto assoc = dyn_cast<semantic::AssocArrayType>(type)) {
          collectPatternEnums(assoc.getKeyType(), enums);
          collectPatternEnums(assoc.getElementType(), enums);
        }
      };

  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    bool outputCall =
        call.getIsSystemCall() &&
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases({"$strobe",   "$strobeb",   "$strobeo",   "$strobeh",
                    "$fstrobe",  "$fstrobeb",  "$fstrobeo",  "$fstrobeh",
                    "$monitor",  "$monitorb",  "$monitoro",  "$monitorh",
                    "$fmonitor", "$fmonitorb", "$fmonitoro", "$fmonitorh",
                    "$display",  "$displayb",  "$displayo",  "$displayh",
                    "$write",    "$writeb",    "$writeo",    "$writeh",
                    "$fdisplay", "$fdisplayb", "$fdisplayo", "$fdisplayh",
                    "$fwrite",   "$fwriteb",   "$fwriteo",   "$fwriteh",
                    "$info",     "$warning",   "$error",     "$fatal",
                    "$swrite",   "$swriteb",   "$swriteo",   "$swriteh",
                    "$sformat",  "$sformatf",  "$psprintf"},
                   true)
            .Default(false);
    if (outputCall) {
      // IEEE 1800-2017 21.2.1.7: %p renders a valid enumeration value by
      // its declared mnemonic. Preserve both the packed value and a compact
      // name selection; ordinary numeric conversions continue to use the
      // packed half of the resulting runtime argument.
      for (Operation *argument : getChildren(call)) {
        auto type = argument->getAttrOfType<TypeAttr>("semantic_type");
        if (!type)
          continue;
        llvm::SetVector<Type> enums;
        collectPatternEnums(type.getValue(), enums);
        SmallVector<Attribute> formats;
        for (Type enumType : enums) {
          FailureOr<std::optional<EnumMethodInventory>> inventory =
              lookupEnumInventory(enumType);
          if (failed(inventory)) {
            invalid = true;
            continue;
          }
          // Numeric and default output formats need only the packed enum
          // value (IEEE 1800-2017 21.2.1.2). Leave an enum without an
          // inventory unnamed; lowering diagnoses it only if the format
          // actually selects 21.2.1.6 assignment-pattern rendering.
          if (!*inventory)
            continue;
          FailureOr<ArrayAttr> values = freezeEnumTypeValues(
              call, enumType, (*inventory)->values, "formatted enum");
          if (failed(values)) {
            invalid = true;
            continue;
          }
          if (enumType == type.getValue()) {
            sim::set<sim::metadata::EnumFormatValues>(argument, *values);
            sim::set<sim::metadata::EnumFormatNames>(argument,
                                                     (*inventory)->names);
          }
          formats.push_back(sim::EnumFormatAttr::get(context, enumType, *values,
                                                     (*inventory)->names));
        }
        if (!formats.empty())
          sim::set<sim::metadata::EnumFormats>(
              argument, ArrayAttr::get(context, formats));
      }
    }
    ArrayAttr spellings = call.getEnumMethodValuesAttr();
    bool enumMethod =
        call.getIsSystemCall() && spellings &&
        llvm::StringSwitch<bool>(call.getCalleeName())
            .Cases({"first", "last", "next", "prev", "num", "name"}, true)
            .Default(false);
    if (enumMethod) {
      SmallVector<Operation *> arguments = getChildren(call);
      bool arityValid =
          (call.getCalleeName() == "next" || call.getCalleeName() == "prev")
              ? arguments.size() == 1 || arguments.size() == 2
              : arguments.size() == 1;
      if (!arityValid || !spellings || spellings.empty()) {
        emitError(getSemanticLocation(call))
            << "enum " << call.getCalleeName()
            << "() has no valid enumerator inventory";
        invalid = true;
        return;
      }
      FailureOr<ArrayAttr> values =
          freezeEnumValues(call, arguments.front(), spellings,
                           ("enum " + call.getCalleeName() + "()").str());
      if (failed(values)) {
        invalid = true;
        return;
      }
      sim::set<sim::metadata::EnumMethodValues>(call, *values);
      if (call.getCalleeName() == "name") {
        ArrayAttr names = call.getEnumMethodNamesAttr();
        if (!names || names.empty() || names.size() != spellings.size()) {
          emitError(getSemanticLocation(call))
              << "enum name() has no valid enumerator names";
          invalid = true;
          return;
        }
        sim::set<sim::metadata::EnumMethodNames>(call, names);
      }
      return;
    }
    if (call.getCalleeName() != "$cast")
      return;
    SmallVector<Operation *> arguments = getChildren(call);
    if (arguments.size() != 2)
      return;
    std::optional<semantic::SVDynamicCastKind> kind = call.getDynamicCastKind();
    if (!kind) {
      emitError(getSemanticLocation(call))
          << "$cast has no valid elaborated cast classification";
      invalid = true;
      return;
    }
    // IEEE 1800-2017 6.24.2: the task form of $cast reports a failed cast as
    // a run-time error, while the function form reports it through its 0
    // result. A `void'($cast(...))` statement is still the function form --
    // 13.4.1 casts a call to void to use it as a statement -- so it must not
    // take the task form's error path.
    if (isa<semantic::SVExpressionStatementOp>(call->getParentOp()) &&
        !call.getIsVoidCasted())
      sim::mark<sim::metadata::DynamicCastTask>(call);
    if (*kind != semantic::SVDynamicCastKind::EnumMembership)
      return;
    Operation *destination = arguments.front();
    if (auto assignment =
            dyn_cast<semantic::SVAssignmentExpressionOp>(destination)) {
      SmallVector<Operation *> children = getChildren(assignment);
      if (children.size() == 2 &&
          isa<semantic::SVEmptyArgumentExpressionOp>(children[1]))
        destination = children.front();
    }
    auto semanticType = destination->getAttrOfType<TypeAttr>("semantic_type");
    if (!semanticType || !isa<semantic::EnumType>(semanticType.getValue())) {
      emitError(getSemanticLocation(call))
          << "enum $cast destination has no elaborated enum type";
      invalid = true;
      return;
    }
    FailureOr<ArrayAttr> values = freezeEnumValues(
        call, destination, call.getDynamicCastEnumValuesAttr(), "enum $cast");
    if (failed(values)) {
      invalid = true;
      return;
    }
    sim::set<sim::metadata::DynamicCastEnumValues>(call, *values);
  });

  // Assign compact, collision-free IDs from sorted elaborated paths. These
  // IDs cross both native and bytecode ABIs, so unchecked truncated hashes
  // are not acceptable.
  llvm::StringSet<> controlPaths;
  llvm::StringSet<> resumableControlPaths;
  llvm::StringSet<> externalControlPaths;
  llvm::StringSet<> staticPaths;
  // Whether `disable` lies in the block it targets, in the same process: no
  // fork branch separates the two.
  auto disablesOwnBlock = [](semantic::SVDisableStatementOp disable,
                             StringRef path) {
    for (Operation *parent = disable->getParentOp(); parent;
         parent = parent->getParentOp()) {
      auto block = dyn_cast<semantic::SVBlockStatementOp>(parent);
      if (!block)
        continue;
      if (auto blockPath = block.getBlockPathAttr();
          blockPath && blockPath.getValue() == path)
        return true;
      if (block.getBlockKind() != semantic::SVStatementBlockKind::Sequential)
        return false;
    }
    return false;
  };
  semanticRoot->walk([&](Operation *op) {
    if (auto block = dyn_cast<semantic::SVBlockStatementOp>(op)) {
      if (auto path = block.getBlockPathAttr())
        controlPaths.insert(path.getValue());
    } else if (auto disable = dyn_cast<semantic::SVDisableStatementOp>(op)) {
      if (auto path = disable.getTargetPathAttr()) {
        controlPaths.insert(path.getValue());
        resumableControlPaths.insert(path.getValue());
        if (!disablesOwnBlock(disable, path.getValue()))
          externalControlPaths.insert(path.getValue());
      }
    } else if (auto declaration =
                   dyn_cast<semantic::SVVariableDeclStatementOp>(op)) {
      staticPaths.insert(declaration.getReferencedPath());
    }
  });
  // IEEE 1800-2023 16.4.4: disabling the outermost scope of a procedure
  // flushes its deferred assertion report queue; disabling a task or an inner
  // scope does not. The runtime cannot tell them apart from the position of
  // the disabled activation: a task's activation can be the first control of
  // a procedure whose own block is unnamed.
  llvm::StringSet<> outermostScopePaths;
  semanticRoot->walk([&](semantic::SVBlockStatementOp block) {
    if (auto path = block.getBlockPathAttr();
        path && resumableControlPaths.contains(path.getValue()))
      sim::mark<sim::metadata::ResumableControlTarget>(block);
    if (auto path = block.getBlockPathAttr();
        path && externalControlPaths.contains(path.getValue()))
      sim::mark<sim::metadata::ExternalControlTarget>(block);
    Operation *parent = block->getParentOp();
    // Timing controls, stacked or not, open no scope (9.4).
    while (isa_and_nonnull<semantic::SVTimedStatementOp>(parent))
      parent = parent->getParentOp();
    if (auto path = block.getBlockPathAttr();
        path && isa_and_nonnull<semantic::SVProceduralBlockSymbolOp>(parent))
      outermostScopePaths.insert(path.getValue());
  });
  semanticRoot->walk([&](semantic::SVDisableStatementOp disable) {
    if (auto path = disable.getTargetPathAttr();
        path && outermostScopePaths.contains(path.getValue()))
      sim::mark<sim::metadata::OutermostScopeDisable>(disable);
  });
  auto assignPathIDs = [&](llvm::StringSet<> &paths, StringRef attrName) {
    SmallVector<StringRef> ordered;
    ordered.reserve(paths.size());
    for (const auto &path : paths)
      ordered.push_back(path.getKey());
    llvm::sort(ordered);
    llvm::StringMap<uint64_t> ids;
    for (auto [index, path] : llvm::enumerate(ordered))
      ids[path] = index + 1;
    semanticRoot->walk([&](Operation *op) {
      StringAttr path;
      if (attrName == sim::metadata::ControlTargetId::getNameStr()) {
        if (auto block = dyn_cast<semantic::SVBlockStatementOp>(op))
          path = block.getBlockPathAttr();
        else if (auto disable = dyn_cast<semantic::SVDisableStatementOp>(op))
          path = disable.getTargetPathAttr();
        else if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op);
                 subroutine && subroutine.getSubroutineKind() ==
                                   semantic::SVSubroutineKind::Task)
          path = subroutine.getHierarchicalNameAttr();
      } else if (auto declaration =
                     dyn_cast<semantic::SVVariableDeclStatementOp>(op)) {
        path = StringAttr::get(context, declaration.getReferencedPath());
      }
      if (path && ids.contains(path.getValue()))
        op->setAttr(attrName, IntegerAttr::get(IntegerType::get(context, 64),
                                               ids.lookup(path.getValue())));
    });
  };
  assignPathIDs(controlPaths, sim::metadata::ControlTargetId::getNameStr());
  assignPathIDs(staticPaths, sim::metadata::StaticSiteId::getNameStr());

  // IEEE 1800-2017 19.3 (and IEEE 1800-2023 19.3) permits @@ sampling at
  // the begin or end of a named block, task, function, or class method.  The
  // event registration and the instrumented definition are lowered in
  // separate units, so freeze their common identity while the complete
  // semantic symbol namespace is still available.
  //
  // Keep this namespace distinct from the compact control-target indices
  // above.  Bit 62 is reserved for block-event targets; the remaining bits
  // are a stable hash of the canonical semantic target identity.  A compiler
  // diagnostic, rather than accidental aliasing, handles the vanishingly
  // unlikely hash collision.
  struct CoverageBlockEventTarget {
    Operation *definition = nullptr;
    uint64_t id = 0;
  };
  llvm::DenseMap<Operation *, CoverageBlockEventTarget>
      coverageBlockEventTargets;
  llvm::DenseMap<uint64_t, Operation *> coverageBlockEventIDs;
  llvm::StringMap<uint64_t> coverageBlockEventBlockIDs;
  llvm::StringMap<Operation *> coverageBlockEventBlockSymbols;
  constexpr uint64_t coverageBlockEventIDDomain = uint64_t{1} << 62;
  auto makeCoverageBlockEventTarget =
      [&](Operation *referenceExpression,
          Operation *referencedDefinition) -> CoverageBlockEventTarget * {
    Operation *definition = referencedDefinition;
    // A class member reference can name the prototype wrapper retained by
    // the frontend.  Instrument the executable method nested in that wrapper
    // while also preserving the ID on the referenced definition below.
    if (auto method = getClassMethod(definition))
      definition = method;
    if (!isa_and_nonnull<semantic::SVSubroutineSymbolOp,
                         semantic::SVStatementBlockSymbolOp>(definition)) {
      emitError(getSemanticLocation(referenceExpression))
          << "covergroup block-event target must resolve to a named block, "
             "task, function, or class method";
      invalid = true;
      return nullptr;
    }
    StringRef hierarchy = getHierarchyName(definition);
    if (hierarchy.empty()) {
      emitError(getSemanticLocation(referenceExpression))
          << "covergroup block-event target has no canonical semantic "
             "identity";
      invalid = true;
      return nullptr;
    }
    auto [entry, inserted] = coverageBlockEventTargets.try_emplace(definition);
    if (!inserted)
      return &entry->second;

    std::string identity =
        (Twine("coverage-block-event-target|") +
         definition->getName().getStringRef() + "|" + hierarchy)
            .str();
    uint64_t id =
        coverageBlockEventIDDomain |
        (stableCodeUnitID(identity) & (coverageBlockEventIDDomain - 1));
    auto [collision, unique] =
        coverageBlockEventIDs.try_emplace(id, definition);
    if (!unique && collision->second != definition) {
      emitError(getSemanticLocation(referenceExpression))
          << "stable covergroup block-event target ID collision for '"
          << hierarchy << "'";
      emitError(getSemanticLocation(collision->second))
          << "conflicting covergroup block-event target is here";
      invalid = true;
      coverageBlockEventTargets.erase(entry);
      return nullptr;
    }
    entry->second = {definition, id};
    return &entry->second;
  };

  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    if (covergroup.getCoverageEventKind() !=
        semantic::SVCoverageEventKind::Block)
      return;
    semantic::SVBlockEventListControlOp control;
    for (Operation *child : getChildren(covergroup)) {
      auto candidate = dyn_cast<semantic::SVBlockEventListControlOp>(child);
      if (!candidate)
        continue;
      if (control) {
        emitError(getSemanticLocation(candidate))
            << "covergroup has more than one block-event control";
        invalid = true;
        return;
      }
      control = candidate;
    }
    if (!control) {
      emitError(getSemanticLocation(covergroup))
          << "block-event covergroup has no typed event control";
      invalid = true;
      return;
    }
    SmallVector<Operation *> expressions = getChildren(control);
    if (expressions.empty() ||
        expressions.size() != control.getEventKinds().size()) {
      emitError(getSemanticLocation(control))
          << "block-event target and kind counts differ";
      invalid = true;
      return;
    }
    for (Operation *expression : expressions) {
      auto reference =
          expression->getAttrOfType<SymbolRefAttr>("referenced_symbol");
      auto path = expression->getAttrOfType<StringAttr>("referenced_path");
      auto found = reference
                       ? semanticSymbols.find(reference.getLeafReference())
                       : semanticSymbols.end();
      if (!reference || !path || found == semanticSymbols.end()) {
        emitError(getSemanticLocation(expression))
            << "block-event target has no resolved semantic symbol and path";
        invalid = true;
        continue;
      }
      Operation *referencedDefinition = found->second;
      CoverageBlockEventTarget *target =
          makeCoverageBlockEventTarget(expression, referencedDefinition);
      if (!target)
        continue;
      StringRef hierarchy = getHierarchyName(target->definition);
      IntegerAttr id =
          IntegerAttr::get(IntegerType::get(context, 64), target->id);
      cov::set<cov::BlockEventTargetId>(expression, id);
      cov::set<cov::BlockEventTargetId>(referencedDefinition, id);
      cov::set<cov::BlockEventTargetId>(target->definition, id);
      if (auto subroutine =
              dyn_cast<semantic::SVSubroutineSymbolOp>(target->definition);
          subroutine && getOwningClass(subroutine) &&
          !subroutine.getIsStatic().value_or(false))
        cov::mark<cov::BlockEventInstanceMethod>(expression);
      if (isa<semantic::SVStatementBlockSymbolOp>(target->definition)) {
        auto [it, inserted] =
            coverageBlockEventBlockIDs.try_emplace(hierarchy, target->id);
        coverageBlockEventBlockSymbols.try_emplace(hierarchy,
                                                   target->definition);
        if (!inserted && it->second != target->id) {
          emitError(getSemanticLocation(expression))
              << "named block has conflicting block-event target IDs";
          invalid = true;
        }
      }
    }
  });

  llvm::StringSet<> materializedCoverageBlockEvents;
  semanticRoot->walk([&](semantic::SVBlockStatementOp block) {
    auto path = block.getBlockPathAttr();
    if (!path)
      return;
    auto target = coverageBlockEventBlockIDs.find(path.getValue());
    if (target == coverageBlockEventBlockIDs.end())
      return;
    cov::set<cov::BlockEventTargetId>(
        block, IntegerAttr::get(IntegerType::get(context, 64), target->second));
    if (!materializedCoverageBlockEvents.insert(path.getValue()).second) {
      emitError(getSemanticLocation(block))
          << "named block event target has more than one executable "
             "definition";
      invalid = true;
    }
  });
  for (const auto &target : coverageBlockEventBlockIDs)
    if (!materializedCoverageBlockEvents.contains(target.getKey())) {
      Operation *symbol =
          coverageBlockEventBlockSymbols.lookup(target.getKey());
      emitError(symbol ? getSemanticLocation(symbol)
                       : getSemanticLocation(semanticRoot))
          << "named block event target has no executable block definition";
      invalid = true;
    }

  struct AssertionInventoryEntry {
    Operation *operation = nullptr;
    std::string path;
    std::string scope;
    uint64_t id = 0;
    uint32_t scopeDepth = 0;
    uint32_t assertionType = 0;
    uint32_t directiveType = 0;
    bool supported = false;
  };
  SmallVector<AssertionInventoryEntry> assertionInventory;
  llvm::StringMap<uint32_t> instanceScopeDepths;
  semanticRoot->walk([&](semantic::SVInstanceBodySymbolOp body) {
    if (isCompileTimeOnlyInstanceMember(body))
      return;
    auto path = body->getAttrOfType<StringAttr>("hierarchical_name");
    if (!path)
      return;
    uint32_t depth = 0;
    for (Operation *parent = body; parent; parent = parent->getParentOp())
      depth += isa<semantic::SVInstanceBodySymbolOp>(parent);
    instanceScopeDepths[path.getValue()] = depth;
  });

  auto enclosingInstance =
      [&](Operation *operation) -> semantic::SVInstanceBodySymbolOp {
    return operation
               ? operation->getParentOfType<semantic::SVInstanceBodySymbolOp>()
               : semantic::SVInstanceBodySymbolOp{};
  };
  auto assertionPath = [&](Operation *operation, StringRef scope) {
    if (auto block = dyn_cast_or_null<semantic::SVBlockStatementOp>(
            operation ? operation->getParentOp() : nullptr)) {
      SmallVector<Operation *> contents = getChildren(block);
      if (contents.size() == 1 && contents.front() == operation)
        if (auto path = block.getBlockPathAttr())
          return path.getValue().str();
    }
    auto node = operation ? operation->getAttrOfType<IntegerAttr>("node_id")
                          : IntegerAttr{};
    return (Twine(scope) + ".$assert$" +
            Twine(node ? node.getValue().getZExtValue() : 0))
        .str();
  };
  auto directiveMask = [](semantic::SVAssertionKind kind) -> uint32_t {
    switch (kind) {
    case semantic::SVAssertionKind::Assert:
      return 1;
    case semantic::SVAssertionKind::CoverProperty:
    case semantic::SVAssertionKind::CoverSequence:
      return 2;
    case semantic::SVAssertionKind::Assume:
    case semantic::SVAssertionKind::Restrict:
      return 4;
    case semantic::SVAssertionKind::Expect:
      return 1;
    }
    llvm_unreachable("unhandled assertion directive kind");
  };

  auto addQualifierReport = [&](Operation *statement,
                                semantic::SVUniquePriorityCheck qualifier) {
    if (qualifier == semantic::SVUniquePriorityCheck::None)
      return;
    semantic::SVInstanceBodySymbolOp body = enclosingInstance(statement);
    auto scopeAttr = body ? body->getAttrOfType<StringAttr>("hierarchical_name")
                          : StringAttr{};
    std::string scope = scopeAttr ? scopeAttr.getValue().str() : std::string{};
    uint32_t type = 0;
    switch (qualifier) {
    case semantic::SVUniquePriorityCheck::Unique:
      type = 32;
      break;
    case semantic::SVUniquePriorityCheck::Unique0:
      type = 64;
      break;
    case semantic::SVUniquePriorityCheck::Priority:
      type = 128;
      break;
    case semantic::SVUniquePriorityCheck::None:
      llvm_unreachable("handled above");
    }
    // IEEE 1800-2017 20.12 says directive_type is checked only for
    // assertions. Zero marks a violation-report target for which that mask is
    // intentionally ignored.
    assertionInventory.push_back({statement, assertionPath(statement, scope),
                                  scope, 0, instanceScopeDepths.lookup(scope),
                                  type, 0, true});
  };
  // Keep assertion inventory construction to one linear AST walk. This is on
  // the UVM path even when no assertion control call ultimately selects a
  // qualifier report.
  semanticRoot->walk([&](Operation *operation) {
    if (auto assertion =
            dyn_cast<semantic::SVImmediateAssertionStatementOp>(operation)) {
      semantic::SVInstanceBodySymbolOp body = enclosingInstance(assertion);
      auto scopeAttr =
          body ? body->getAttrOfType<StringAttr>("hierarchical_name")
               : StringAttr{};
      std::string scope =
          scopeAttr ? scopeAttr.getValue().str() : std::string{};
      uint32_t type =
          assertion.getIsDeferred() ? (assertion.getIsFinal() ? 8u : 4u) : 2u;
      assertionInventory.push_back(
          {assertion, assertionPath(assertion, scope), scope, 0,
           instanceScopeDepths.lookup(scope), type,
           directiveMask(assertion.getAssertionKind()), true});
      return;
    }
    if (auto assertion =
            dyn_cast<semantic::SVConcurrentAssertionStatementOp>(operation)) {
      semantic::SVInstanceBodySymbolOp body = enclosingInstance(assertion);
      auto scopeAttr =
          body ? body->getAttrOfType<StringAttr>("hierarchical_name")
               : StringAttr{};
      std::string scope =
          scopeAttr ? scopeAttr.getValue().str() : std::string{};
      uint32_t type =
          assertion.getAssertionKind() == semantic::SVAssertionKind::Expect
              ? 16u
              : 1u;
      assertionInventory.push_back(
          {assertion, assertionPath(assertion, scope), scope, 0,
           instanceScopeDepths.lookup(scope), type,
           directiveMask(assertion.getAssertionKind()), type == 1});
      return;
    }
    if (auto statement =
            dyn_cast<semantic::SVConditionalStatementOp>(operation))
      addQualifierReport(statement, statement.getCheckKind());
    else if (auto statement = dyn_cast<semantic::SVCaseStatementOp>(operation))
      addQualifierReport(statement, statement.getCheckKind());
    else if (auto statement =
                 dyn_cast<semantic::SVPatternCaseStatementOp>(operation))
      addQualifierReport(statement, statement.getCheckKind());
  });

  llvm::sort(assertionInventory, [](const AssertionInventoryEntry &left,
                                    const AssertionInventoryEntry &right) {
    return left.path < right.path;
  });
  uint64_t nextAssertionID = controlPaths.size() + 1;
  for (AssertionInventoryEntry &entry : assertionInventory) {
    if (!entry.supported)
      continue;
    if (auto block = dyn_cast_or_null<semantic::SVBlockStatementOp>(
            entry.operation->getParentOp()))
      if (auto target = sim::get<sim::metadata::ControlTargetId>(block))
        entry.id = target.getValue().getZExtValue();
    if (entry.id == 0)
      entry.id = nextAssertionID++;
  }

  if (!module.getOps<upf::UPFAssertionControlOp>().empty()) {
    SymbolTableCollection symbols;
    auto domains = module.getOps<upf::UPFDomainOp>();
    auto owningDomain = [&](StringRef scope) {
      upf::UPFDomainOp owner;
      size_t mostSpecific = 0;
      for (auto domain : domains) {
        if (!domain.containsPath(scope))
          continue;
        auto extent = domain.getExtentAttr();
        ArrayAttr roots = extent ? extent.getIncluded() : domain.getElements();
        for (StringAttr root : roots.getAsRange<StringAttr>()) {
          StringRef path = root.getValue();
          if (path.size() > mostSpecific && upf::isWithinPath(scope, path)) {
            mostSpecific = path.size();
            owner = domain;
          }
        }
      }
      return owner;
    };
    // The assertion inventory uses IEEE 1800's mask for concurrent and
    // immediate assertions, including observed and final deferred assertions.
    constexpr uint32_t executableAssertionTypes = 15u;
    for (auto control : module.getOps<upf::UPFAssertionControlOp>()) {
      auto lookupDomain = [&](FlatSymbolRefAttr ref) {
        return ref ? symbols.lookupNearestSymbolFrom<upf::UPFDomainOp>(control,
                                                                       ref)
                   : upf::UPFDomainOp{};
      };
      auto domain = lookupDomain(control.getDomainAttr());
      auto controlling = lookupDomain(control.getControllingDomainAttr());
      if ((control.getDomainAttr() && !domain) ||
          (control.getControllingDomainAttr() && !controlling)) {
        control.emitOpError("references an unknown power domain");
        invalid = true;
        continue;
      }
      auto validate = [&](ArrayAttr selectors) {
        if (!selectors)
          return;
        for (StringAttr selector : selectors.getAsRange<StringAttr>()) {
          StringRef path = selector.getValue();
          if (instanceScopeDepths.contains(path) ||
              llvm::any_of(assertionInventory, [&](const auto &entry) {
                return entry.id && entry.path == path;
              }))
            continue;
          control.emitOpError("selector is not an instance or assertion: ")
              << path;
          invalid = true;
        }
      };
      validate(control.getElementsAttr());
      validate(control.getExcludedAttr());
      // IEEE 1801-2018 6.55 (upf.txt:12184–12196,12211–12239)
      // selects assertion identities, then assigns an activation condition.
      SmallVector<Attribute> targets;
      for (const auto &entry : assertionInventory) {
        if (!entry.id || !(entry.assertionType & executableAssertionTypes))
          continue;
        auto matches = [&](StringRef path) {
          return path == entry.path || path == entry.scope ||
                 (control.getTransitive() &&
                  upf::isWithinPath(entry.scope, path));
        };
        auto selected = [&](ArrayAttr paths) {
          return llvm::any_of(paths.getAsRange<StringAttr>(),
                              [&](StringAttr path) { return matches(path); });
        };
        auto elements = control.getElementsAttr();
        if ((elements && !selected(elements)) ||
            (!elements && !domain && !matches(control.getScope())) ||
            selected(control.getExcludedAttr()) ||
            (domain && !domain.containsPath(entry.scope)))
          continue;

        FlatSymbolRefAttr controllingDomain =
            control.getControllingDomainAttr();
        if (!control.getConditionAttr() && !controllingDomain) {
          // IEEE 1801-2018 6.55 (upf.txt:12213–12215) uses the primary
          // supply of the assertion's own domain. Assertions outside every
          // domain have no primary supply to activate the default control.
          auto owner = owningDomain(entry.scope);
          if (!owner)
            continue;
          controllingDomain =
              FlatSymbolRefAttr::get(context, owner.getSymName());
        }
        targets.push_back(upf::AssertionTargetAttr::get(context, entry.id,
                                                        controllingDomain));
        sim::set<sim::metadata::AssertionControlTargetId>(
            entry.operation,
            IntegerAttr::get(IntegerType::get(context, 64), entry.id));
        sim::mark<sim::metadata::AssertionControlled>(entry.operation);
        if (control.getKind() != "suspend")
          sim::mark<sim::metadata::AssertionKillControlled>(entry.operation);
      }
      control.setTargetsAttr(ArrayAttr::get(context, targets));
    }
  }

  auto literalControlValue = [&](Operation *argument,
                                 StringRef role) -> std::optional<uint64_t> {
    auto spelling = argument
                        ? argument->getAttrOfType<StringAttr>("constant_value")
                        : StringAttr{};
    FailureOr<ParsedConstant> parsed =
        spelling ? parseSVInteger(spelling.getValue(), 64,
                                  getSemanticLocation(argument))
                 : FailureOr<ParsedConstant>(failure());
    if (failed(parsed) || !parsed->unknown.isZero()) {
      emitError(getSemanticLocation(argument))
          << "assertion-control " << role << " must be a fixed integer literal";
      invalid = true;
      return std::nullopt;
    }
    return parsed->value.getZExtValue();
  };

  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    StringRef name = call.getCalleeName();
    bool attemptShorthand =
        name == "$asserton" || name == "$assertoff" || name == "$assertkill";
    uint32_t shorthandAction = llvm::StringSwitch<uint32_t>(name)
                                   .Case("$asserton", 3)
                                   .Case("$assertoff", 4)
                                   .Case("$assertkill", 5)
                                   .Case("$assertpasson", 6)
                                   .Case("$assertpassoff", 7)
                                   .Case("$assertfailon", 8)
                                   .Case("$assertfailoff", 9)
                                   .Case("$assertnonvacuouson", 10)
                                   .Case("$assertvacuousoff", 11)
                                   .Default(0);
    bool shorthand = shorthandAction != 0;
    if (!shorthand && name != "$assertcontrol")
      return;
    SmallVector<Operation *> arguments = getChildren(call);
    uint32_t action = shorthandAction;
    bool dynamicAction = false;
    size_t actionArgument = 0;
    uint64_t assertionTypes = attemptShorthand ? 15 : 255;
    uint64_t directiveTypes = 7;
    bool dynamicAssertionTypes = false;
    bool dynamicDirectiveTypes = false;
    size_t assertionTypesArgument = 0;
    size_t directiveTypesArgument = 0;
    uint64_t levels = 0;
    bool dynamicLevels = false;
    size_t levelsArgument = 0;
    size_t firstSelector = 0;
    bool selectCurrentScope = false;
    if (shorthand) {
      if (!arguments.empty()) {
        if (arguments.front()->hasAttr("constant_value")) {
          std::optional<uint64_t> value =
              literalControlValue(arguments.front(), "levels");
          if (!value)
            return;
          levels = *value;
        } else {
          dynamicLevels = true;
          levelsArgument = 0;
        }
        firstSelector = 1;
        selectCurrentScope = arguments.size() == 1;
      }
    } else {
      if (arguments.empty()) {
        emitError(getSemanticLocation(call))
            << "$assertcontrol requires a control type";
        invalid = true;
        return;
      }
      std::optional<uint64_t> value;
      if (arguments[0]->hasAttr("constant_value")) {
        value = literalControlValue(arguments[0], "control type");
        if (!value)
          return;
        if (*value < 1 || *value > 11) {
          emitError(getSemanticLocation(arguments[0]))
              << "$assertcontrol control type must be in the range 1 through "
                 "11";
          invalid = true;
          return;
        }
        action = static_cast<uint32_t>(*value);
      } else {
        dynamicAction = true;
        actionArgument = 0;
      }
      if (arguments.size() >= 2 &&
          !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[1])) {
        if (arguments[1]->hasAttr("constant_value")) {
          value = literalControlValue(arguments[1], "assertion-type mask");
          if (!value)
            return;
          assertionTypes = *value;
        } else {
          dynamicAssertionTypes = true;
          assertionTypesArgument = 1;
          assertionTypes = 255;
        }
      } else {
        assertionTypes = 255;
      }
      if (arguments.size() >= 3 &&
          !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[2])) {
        if (arguments[2]->hasAttr("constant_value")) {
          value = literalControlValue(arguments[2], "directive-type mask");
          if (!value)
            return;
          directiveTypes = *value;
        } else {
          dynamicDirectiveTypes = true;
          directiveTypesArgument = 2;
          directiveTypes = 7;
        }
      }
      if (arguments.size() >= 4) {
        bool explicitLevels =
            !isa<semantic::SVEmptyArgumentExpressionOp>(arguments[3]);
        if (explicitLevels) {
          if (arguments[3]->hasAttr("constant_value")) {
            value = literalControlValue(arguments[3], "levels");
            if (!value)
              return;
            levels = *value;
          } else {
            dynamicLevels = true;
            levelsArgument = 3;
          }
        }
        firstSelector = 4;
        selectCurrentScope = explicitLevels && arguments.size() == 4;
      } else {
        firstSelector = arguments.size();
      }
    }
    if ((!dynamicAssertionTypes && (assertionTypes & ~UINT64_C(255)) != 0) ||
        (!dynamicDirectiveTypes && (directiveTypes & ~UINT64_C(7)) != 0)) {
      emitError(getSemanticLocation(call))
          << "assertion-control mask contains a value outside the assertion "
             "or directive types defined by IEEE 1800-2017 20.12";
      invalid = true;
      return;
    }
    // On, Off, and Kill do not affect expect statements. The remaining
    // controls do, so selecting an expect statement is rejected below until
    // executable expect support lands. Conversely, PassOn through VacuousOff
    // do not affect violation report types. Prune both statically known no-op
    // selections before building control targets or runtime queries.
    if (!dynamicAction && action >= 3 && action <= 5)
      assertionTypes &= ~UINT64_C(16);
    if (!dynamicAction && action >= 6 && action <= 11)
      assertionTypes &= ~UINT64_C(224);

    SmallVector<StringRef> selectors;
    for (Operation *argument : ArrayRef(arguments).drop_front(firstSelector)) {
      auto path = argument->getAttrOfType<StringAttr>("referenced_path");
      if (!path) {
        emitError(getSemanticLocation(argument))
            << "assertion-control selectors must be resolved hierarchy or "
               "assertion identifiers";
        invalid = true;
        return;
      }
      selectors.push_back(path.getValue());
    }
    if (selectCurrentScope) {
      auto scope = call->getAttrOfType<StringAttr>("system_scope_path");
      if (!scope || !instanceScopeDepths.contains(scope.getValue())) {
        emitError(getSemanticLocation(call))
            << "assertion-control levels-only form has no supported current "
               "module-instance scope";
        invalid = true;
        return;
      }
      selectors.push_back(scope.getValue());
    }
    for (StringRef selector : selectors) {
      bool assertion = llvm::any_of(assertionInventory,
                                    [&](const AssertionInventoryEntry &entry) {
                                      return entry.path == selector;
                                    });
      if (!assertion && !instanceScopeDepths.contains(selector)) {
        emitError(getSemanticLocation(call))
            << "assertion-control selector '" << selector
            << "' is not an assertion or supported module-instance scope";
        invalid = true;
        return;
      }
    }

    SmallVector<std::pair<int64_t, int64_t>> selectedTargets;
    SmallVector<std::pair<int64_t, int64_t>> selectedTypeMasks;
    SmallVector<std::pair<Operation *, uint64_t>> selectedAssertions;
    for (const AssertionInventoryEntry &entry : assertionInventory) {
      if ((entry.assertionType & assertionTypes) == 0 ||
          (entry.directiveType != 0 &&
           (entry.directiveType & directiveTypes) == 0))
        continue;
      bool selected = selectors.empty();
      // -1 denotes a target selected independently of the levels value. For
      // a hierarchy selector, retain the shallowest relative instance depth;
      // a run-time zero selects every descendant and a positive value selects
      // depths strictly below it, matching the fixed-level path below.
      int64_t selectedDepth = selectors.empty() ? -1 : INT64_MAX;
      for (StringRef selector : selectors) {
        if (entry.path == selector) {
          selected = true;
          selectedDepth = -1;
          break;
        }
        auto scope = instanceScopeDepths.find(selector);
        if (scope == instanceScopeDepths.end() ||
            entry.scopeDepth < scope->second ||
            !(entry.scope == selector ||
              (StringRef(entry.scope).starts_with(selector) &&
               StringRef(entry.scope)
                   .drop_front(selector.size())
                   .starts_with("."))))
          continue;
        uint64_t relativeDepth = entry.scopeDepth - scope->second;
        if (dynamicLevels) {
          selected = true;
          selectedDepth = std::min<int64_t>(
              selectedDepth, static_cast<int64_t>(relativeDepth));
        } else if (levels == 0 || relativeDepth < levels) {
          selected = true;
          selectedDepth = -1;
          break;
        }
      }
      if (!selected)
        continue;
      if (!entry.supported) {
        emitError(getSemanticLocation(call))
            << "assertion control selected expect statement '" << entry.path
            << "', which is not executable by assertion control yet";
        invalid = true;
        return;
      }
      selectedTargets.push_back(
          {static_cast<int64_t>(entry.id), selectedDepth});
      if (dynamicAssertionTypes || dynamicDirectiveTypes)
        selectedTypeMasks.push_back(
            {static_cast<int64_t>(entry.assertionType),
             static_cast<int64_t>(entry.directiveType)});
      selectedAssertions.push_back({entry.operation, entry.id});
    }
    SmallVector<int64_t> selectedIDs;
    SmallVector<int64_t> selectedDepths;
    SmallVector<int64_t> selectedAssertionTypes;
    SmallVector<int64_t> selectedDirectiveTypes;
    auto appendTarget = [&](int64_t id, int64_t depth, int64_t assertionType,
                            int64_t directiveType) {
      if (!selectedIDs.empty() && selectedIDs.back() == id) {
        selectedDepths.back() = std::min(selectedDepths.back(), depth);
        if (dynamicAssertionTypes || dynamicDirectiveTypes) {
          selectedAssertionTypes.back() |= assertionType;
          selectedDirectiveTypes.back() |= directiveType;
        }
        return;
      }
      selectedIDs.push_back(id);
      selectedDepths.push_back(depth);
      if (dynamicAssertionTypes || dynamicDirectiveTypes) {
        selectedAssertionTypes.push_back(assertionType);
        selectedDirectiveTypes.push_back(directiveType);
      }
    };
    if (dynamicAssertionTypes || dynamicDirectiveTypes) {
      SmallVector<size_t> selectedOrder(selectedTargets.size());
      std::iota(selectedOrder.begin(), selectedOrder.end(), 0);
      llvm::sort(selectedOrder, [&](size_t left, size_t right) {
        return selectedTargets[left] < selectedTargets[right];
      });
      for (size_t index : selectedOrder) {
        auto [id, depth] = selectedTargets[index];
        auto [assertionType, directiveType] = selectedTypeMasks[index];
        appendTarget(id, depth, assertionType, directiveType);
      }
    } else {
      llvm::sort(selectedTargets);
      for (auto [id, depth] : selectedTargets)
        appendTarget(id, depth, 0, 0);
    }
    if (dynamicAction)
      sim::set<sim::metadata::AssertionControlActionArgument>(
          call,
          IntegerAttr::get(IntegerType::get(context, 64), actionArgument));
    else
      sim::set<sim::metadata::AssertionControlAction>(
          call, IntegerAttr::get(IntegerType::get(context, 32), action));
    sim::set<sim::metadata::AssertionControlIds>(
        call, DenseI64ArrayAttr::get(context, selectedIDs));
    if (dynamicLevels) {
      sim::set<sim::metadata::AssertionControlLevelsArgument>(
          call,
          IntegerAttr::get(IntegerType::get(context, 64), levelsArgument));
      sim::set<sim::metadata::AssertionControlDepths>(
          call, DenseI64ArrayAttr::get(context, selectedDepths));
    }
    if (dynamicAssertionTypes) {
      sim::set<sim::metadata::AssertionControlAssertionTypesArgument>(
          call, IntegerAttr::get(IntegerType::get(context, 64),
                                 assertionTypesArgument));
      sim::set<sim::metadata::AssertionControlAssertionTypes>(
          call, DenseI64ArrayAttr::get(context, selectedAssertionTypes));
    }
    if (dynamicDirectiveTypes) {
      sim::set<sim::metadata::AssertionControlDirectiveTypesArgument>(
          call, IntegerAttr::get(IntegerType::get(context, 64),
                                 directiveTypesArgument));
      sim::set<sim::metadata::AssertionControlDirectiveTypes>(
          call, DenseI64ArrayAttr::get(context, selectedDirectiveTypes));
    }
    for (auto [target, id] : selectedAssertions) {
      sim::set<sim::metadata::AssertionControlTargetId>(
          target, IntegerAttr::get(IntegerType::get(context, 64), id));
      if (dynamicAction || (action >= 3 && action <= 5))
        sim::mark<sim::metadata::AssertionControlled>(target);
      if (dynamicAction || action == 5)
        sim::mark<sim::metadata::AssertionKillControlled>(target);
      if (dynamicAction || (action >= 6 && action <= 11))
        sim::mark<sim::metadata::AssertionActionControlled>(target);
    }
  });

  auto accumulateTimeScale = [&](Operation *source, StringRef kind) {
    auto timeUnit = source->getAttrOfType<IntegerAttr>("time_unit_fs");
    auto timePrecision =
        source->getAttrOfType<IntegerAttr>("time_precision_fs");
    if (static_cast<bool>(timeUnit) != static_cast<bool>(timePrecision)) {
      emitError(getSemanticLocation(source))
          << kind << " has an incomplete elaborated time scale";
      invalid = true;
      return;
    }
    if (!timeUnit)
      return;
    std::optional<uint64_t> unitFsValue = getUnsigned64(timeUnit);
    std::optional<uint64_t> precisionFsValue = getUnsigned64(timePrecision);
    if (!unitFsValue || !precisionFsValue) {
      emitError(getSemanticLocation(source))
          << "elaborated time scale does not fit an unsigned 64-bit value";
      invalid = true;
      return;
    }
    uint64_t unitFs = *unitFsValue;
    uint64_t precisionFs = *precisionFsValue;
    if (unitFs == 0 || precisionFs == 0 || unitFs < precisionFs ||
        unitFs % precisionFs != 0) {
      emitError(getSemanticLocation(source))
          << "invalid elaborated time scale " << unitFs << "fs/" << precisionFs
          << "fs";
      invalid = true;
      return;
    }
    designPrecisionFs = std::min(designPrecisionFs, precisionFs);
  };
  for (Operation *unit : sourceUnits) {
    if (auto assignment =
            dyn_cast<semantic::SVContinuousAssignSymbolOp>(unit)) {
      if (assignment.getUnsupportedDelay()) {
        emitError(getSemanticLocation(unit))
            << "continuous-assignment delays are not supported: "
            << *assignment.getUnsupportedDelay();
        invalid = true;
      }
    }
    if (auto primitive =
            dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit)) {
      if (primitive.getUnsupportedDelay()) {
        emitError(getSemanticLocation(unit))
            << "primitive delays are not supported: "
            << *primitive.getUnsupportedDelay();
        invalid = true;
      }
      if (auto udp = primitive->getAttrOfType<DictionaryAttr>(
              udpSemanticMetadataAttrName)) {
        auto sequential = udp.getAs<BoolAttr>("is_sequential");
        auto edgeSensitive = udp.getAs<BoolAttr>("is_edge_sensitive");
        if (!sequential || !edgeSensitive) {
          emitError(getSemanticLocation(unit))
              << "user-defined primitive is missing validated declaration "
                 "metadata";
          invalid = true;
        }
        if (auto delays = primitive.getDelayFs();
            delays && delays->size() > 2) {
          emitError(getSemanticLocation(unit))
              << "user-defined primitive delay must contain one or two values";
          invalid = true;
        }
        if (Operation *delay = getRuntimePropagationDelay(primitive))
          if (getChildren(delay).size() > 2) {
            emitError(getSemanticLocation(delay))
                << "user-defined primitive delay must contain one or two "
                   "values";
            invalid = true;
          }
      }
    }
    // Synthetic code units do not carry an elaborated time scale. They must
    // not introduce a 1ns precision into a design whose actual declarations
    // use a different precision.
    accumulateTimeScale(unit, "code unit");
  }
  semanticRoot->walk<WalkOrder::PreOrder>(
      [&](semantic::SVInstanceBodySymbolOp body) {
        if (isCompileTimeOnlyInstanceMember(body))
          return;
        accumulateTimeScale(body, "simulation scope");
      });
  // IEEE 1800-2023 3.14.3: a precision declared where no elaborated scope
  // uses it, such as in the compilation unit or a package, still refines the
  // global precision that 1step and $root report.
  if (auto declared = semanticRoot->getAttrOfType<IntegerAttr>(
          declaredTimePrecisionAttrName)) {
    std::optional<uint64_t> precisionFs = getUnsigned64(declared);
    if (!precisionFs || *precisionFs == 0) {
      semanticRoot.emitError("invalid declared time precision");
      invalid = true;
    } else {
      designPrecisionFs = std::min(designPrecisionFs, *precisionFs);
    }
  }
  if (designPrecisionFs == std::numeric_limits<uint64_t>::max())
    designPrecisionFs = 1'000'000;
  if (designPrecisionFs >
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max())) {
    module.emitError("design time precision exceeds the simulation time ABI");
    signalPassFailure();
    return;
  }
  if (invalid) {
    signalPassFailure();
    return;
  }

  OpBuilder moduleBuilder(module.getBodyRegion());
  moduleBuilder.setInsertionPointToEnd(module.getBody());
  design = sim::SimDesignOp::create(
      moduleBuilder, module.getLoc(), "design",
      moduleBuilder.getI64IntegerAttr(designPrecisionFs),
      schedule::ComputeGraphAttr{});
  design.getBody().push_back(new Block());
  builder.setInsertionPointToStart(&design.getBody().front());

  // Design images name reflected objects by their authored spelling. The
  // frontend records it on each declaration whose compiler path has private
  // components (ClassPath.h).
  {
    DenseMap<StringAttr, StringAttr> recorded;
    SmallVector<NamedAttribute> displayPaths;
    semanticRoot->walk([&](SymbolOpInterface symbol) {
      auto display =
          symbol->getAttrOfType<StringAttr>("display_hierarchical_name");
      if (!display)
        return;
      auto path = symbol->getAttrOfType<StringAttr>("hierarchical_name");
      if (!path) {
        symbol->emitError("authored hierarchical name without a compiler path");
        invalid = true;
        return;
      }
      auto [entry, inserted] = recorded.try_emplace(path, display);
      if (inserted)
        displayPaths.emplace_back(path, display);
      else if (entry->second != display) {
        symbol->emitError("compiler path '")
            << path.getValue() << "' has two authored spellings";
        invalid = true;
      }
    });
    if (invalid) {
      design.erase();
      signalPassFailure();
      return;
    }
    sim::addDisplayPaths(design, displayPaths);
  }

  if (failed(materializeCovergroupDeclarations(
          semanticRoot, builder, validated.unusedEmbeddedCovergroupTypes))) {
    abort();
    return;
  }

  FailureOr<PreparedClassDeclarations> materializedClasses =
      materializeClassDeclarations(module, design, semanticRoot, builder,
                                   semanticSymbols,
                                   validated.unusedEmbeddedCovergroupTypes);
  if (failed(materializedClasses)) {
    abort();
    return;
  }
  classes = std::move(*materializedClasses);

  // Coverpoint expressions are evaluated from their semantic declarations at
  // each manual sample site rather than cloned into a prepared code unit.
  // Freeze instance-property descriptors on those declarations now, while
  // the semantic symbol table and flattened class layout are both available.
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    covergroup->walk([&](Operation *nested) {
      SymbolRefAttr reference;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(nested))
        reference = named.getReferencedSymbol();
      else if (auto member =
                   dyn_cast<semantic::SVMemberAccessExpressionOp>(nested))
        reference = member.getReferencedSymbol();
      if (!reference)
        return;
      auto symbol = semanticSymbols.find(reference.getLeafReference());
      if (symbol == semanticSymbols.end())
        return;
      auto property =
          dyn_cast<semantic::SVClassPropertySymbolOp>(symbol->second);
      if (!property ||
          property.getLifetime() == semantic::SVVariableLifetime::Static)
        return;
      if (FlatSymbolRefAttr field = classFieldSymbols.lookup(property)) {
        sim::set<sim::metadata::ClassField>(nested, field);
        if (Type storageType =
                classes.covergroupFieldStorageTypes.lookup(property))
          cov::set<cov::FieldStorageType>(nested, TypeAttr::get(storageType));
      }
    });
  });

  FailureOr<PreparedScopeDeclarations> materializedScopes =
      materializeScopeDeclarations(semanticRoot, sourceUnits, designPrecisionFs,
                                   builder, semanticSymbols);
  if (failed(materializedScopes)) {
    abort();
    return;
  }
  scopes = std::move(*materializedScopes);

  FailureOr<PreparedPortAliases> analyzedPortAliases =
      analyzePortAliases(semanticRoot, semanticSymbols,
                         optimizeInputNets && !cov::get<cov::Metrics>(module) &&
                             !saif::has<saif::Output>(module));
  if (failed(analyzedPortAliases)) {
    abort();
    return;
  }
  portAliases = std::move(*analyzedPortAliases);
  auto &portConnections = portAliases.connections;

  // IEEE 1800-2017 6.6.8: an untyped interconnect acquires its executable
  // data/net type exclusively from the net ports it connects, and distinct
  // elements of an unpacked interconnect array may acquire distinct types.
  // Solve those structural type constraints before descriptor allocation.
  // Scalar interconnects become ordinary typed nets; fixed heterogeneous
  // aggregates become one typed descriptor per leaf and never exist as a
  // typeless runtime object.
  {
    struct InterconnectLeaf {
      semantic::SVNetSymbolOp owner;
      SmallVector<int64_t> indices;
      std::string path;
      Type candidate;
      sim::VPITypeSemanticsAttr candidateVPIType;
      SymbolRefAttr candidateNettype;
      IntegerAttr candidateTypeIdentity;
      std::optional<Location> candidateLocation;
    };
    SmallVector<InterconnectLeaf> leaves;
    llvm::StringMap<SmallVector<unsigned>> leavesByRoot;
    llvm::StringMap<semantic::SVNetSymbolOp> interconnects;
    llvm::StringMap<semantic::SVNetSymbolOp> netsByPath;

    auto containsUntyped = [&](Type type) {
      while (true) {
        if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type))
          type = array.getElementType();
        else if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type))
          type = array.getElementType();
        else
          break;
      }
      return isa<semantic::UntypedType>(type);
    };
    auto leafPath = [](StringRef root, ArrayRef<int64_t> indices) {
      std::string result = root.str();
      for (int64_t index : indices)
        result += (Twine("[") + Twine(index) + "]").str();
      return result;
    };
    std::function<LogicalResult(semantic::SVNetSymbolOp, Type,
                                SmallVector<int64_t> &)>
        enumerateLeaves;
    enumerateLeaves = [&](semantic::SVNetSymbolOp net, Type type,
                          SmallVector<int64_t> &indices) -> LogicalResult {
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
        int64_t index = array.getLeft();
        while (true) {
          indices.push_back(index);
          if (failed(enumerateLeaves(net, array.getElementType(), indices)))
            return failure();
          indices.pop_back();
          if (index == array.getRight())
            break;
          if (array.getLeft() < array.getRight()) {
            if (index == std::numeric_limits<int64_t>::max())
              return failure();
            ++index;
          } else {
            if (index == std::numeric_limits<int64_t>::min())
              return failure();
            --index;
          }
        }
        return success();
      }
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
        int64_t index = array.getLeft();
        while (true) {
          indices.push_back(index);
          if (failed(enumerateLeaves(net, array.getElementType(), indices)))
            return failure();
          indices.pop_back();
          if (index == array.getRight())
            break;
          if (array.getLeft() < array.getRight()) {
            if (index == std::numeric_limits<int64_t>::max())
              return failure();
            ++index;
          } else {
            if (index == std::numeric_limits<int64_t>::min())
              return failure();
            --index;
          }
        }
        return success();
      }
      if (!isa<semantic::UntypedType>(type))
        return failure();
      StringRef root = getHierarchyName(net);
      unsigned id = leaves.size();
      InterconnectLeaf leaf;
      leaf.owner = net;
      leaf.indices = indices;
      leaf.path = leafPath(root, indices);
      leaves.push_back(std::move(leaf));
      leavesByRoot[root].push_back(id);
      return success();
    };

    semanticRoot->walk([&](semantic::SVNetSymbolOp net) {
      netsByPath[getHierarchyName(net)] = net;
      std::optional<Type> semanticType = net.getSemanticType();
      if (net.getNetKind() == semantic::SVNetKind::Interconnect &&
          semanticType && containsUntyped(*semanticType)) {
        StringRef path = getHierarchyName(net);
        interconnects[path] = net;
        SmallVector<int64_t> indices;
        if (failed(enumerateLeaves(net, *semanticType, indices))) {
          emitError(getSemanticLocation(net))
              << "interconnect has a non-fixed or malformed typeless shape";
          invalid = true;
        }
      }
    });

    SmallVector<unsigned> parents;
    parents.reserve(leaves.size());
    for (unsigned id = 0; id != leaves.size(); ++id)
      parents.push_back(id);
    std::function<unsigned(unsigned)> find = [&](unsigned id) -> unsigned {
      if (parents[id] == id)
        return id;
      return parents[id] = find(parents[id]);
    };
    auto join = [&](unsigned lhs, unsigned rhs) {
      lhs = find(lhs);
      rhs = find(rhs);
      if (lhs != rhs)
        parents[std::max(lhs, rhs)] = std::min(lhs, rhs);
    };
    auto parseKnownIndex =
        [&](Operation *expression) -> std::optional<int64_t> {
      std::optional<StringRef> spelling =
          getElaboratedConstantSpelling(expression);
      if (!spelling)
        return std::nullopt;
      FailureOr<ParsedConstant> parsed =
          parseSVInteger(*spelling, 64, getSemanticLocation(expression));
      if (failed(parsed) || !parsed->unknown.isZero() ||
          !parsed->value.isSignedIntN(64))
        return std::nullopt;
      return parsed->value.getSExtValue();
    };
    struct InterconnectReference {
      std::string root;
      SmallVector<int64_t> indices;
    };
    std::function<std::optional<InterconnectReference>(Operation *)>
        getInterconnectReference;
    getInterconnectReference =
        [&](Operation *expression) -> std::optional<InterconnectReference> {
      if (!expression)
        return std::nullopt;
      StringRef path;
      if (auto named = dyn_cast<semantic::SVNamedValueExpressionOp>(expression))
        path = named.getReferencedPath();
      else if (auto hierarchical =
                   dyn_cast<semantic::SVHierarchicalValueExpressionOp>(
                       expression))
        path = hierarchical.getReferencedPath();
      if (!path.empty() && leavesByRoot.contains(path))
        return InterconnectReference{path.str(), {}};
      SmallVector<Operation *> children = getChildren(expression);
      if (isa<semantic::SVConversionExpressionOp>(expression) &&
          children.size() == 1)
        return getInterconnectReference(children.front());
      if (!isa<semantic::SVElementSelectExpressionOp>(expression) ||
          children.size() != 2)
        return std::nullopt;
      std::optional<InterconnectReference> base =
          getInterconnectReference(children.front());
      std::optional<int64_t> index = parseKnownIndex(children[1]);
      if (!base || !index)
        return std::nullopt;
      base->indices.push_back(*index);
      return base;
    };
    auto referencedLeaves = [&](Operation *expression) {
      SmallVector<unsigned> result;
      std::optional<InterconnectReference> reference =
          getInterconnectReference(expression);
      if (!reference)
        return result;
      auto found = leavesByRoot.find(reference->root);
      if (found == leavesByRoot.end())
        return result;
      for (unsigned id : found->second)
        if (leaves[id].indices.size() >= reference->indices.size() &&
            llvm::equal(reference->indices,
                        ArrayRef(leaves[id].indices)
                            .take_front(reference->indices.size())))
          result.push_back(id);
      return result;
    };
    std::function<void(Type, size_t, SmallVectorImpl<Type> &)>
        flattenFormalType;
    flattenFormalType = [&](Type type, size_t dimensions,
                            SmallVectorImpl<Type> &result) {
      if (dimensions == 0) {
        result.push_back(type);
        return;
      }
      if (auto array = dyn_cast<semantic::RangedUnpackedArrayType>(type)) {
        uint64_t count =
            array.getLeft() >= array.getRight()
                ? uint64_t(array.getLeft()) - uint64_t(array.getRight()) + 1
                : uint64_t(array.getRight()) - uint64_t(array.getLeft()) + 1;
        for (uint64_t index = 0; index != count; ++index)
          flattenFormalType(array.getElementType(), dimensions - 1, result);
        return;
      }
      if (auto array = dyn_cast<semantic::RangedPackedArrayType>(type)) {
        uint64_t count =
            array.getLeft() >= array.getRight()
                ? uint64_t(array.getLeft()) - uint64_t(array.getRight()) + 1
                : uint64_t(array.getRight()) - uint64_t(array.getLeft()) + 1;
        for (uint64_t index = 0; index != count; ++index)
          flattenFormalType(array.getElementType(), dimensions - 1, result);
        return;
      }
    };
    auto assignCandidate = [&](unsigned id, Type candidate,
                               sim::VPITypeSemanticsAttr candidateVPIType,
                               SymbolRefAttr candidateNettype,
                               IntegerAttr candidateTypeIdentity,
                               Location location) {
      if (containsUntyped(candidate))
        return;
      if (!leaves[id].candidate) {
        leaves[id].candidate = candidate;
        leaves[id].candidateVPIType = candidateVPIType;
        leaves[id].candidateNettype = candidateNettype;
        leaves[id].candidateTypeIdentity = candidateTypeIdentity;
        leaves[id].candidateLocation = location;
        return;
      }
      FailureOr<Type> previous = normalizeSemanticType(
          leaves[id].candidate, *leaves[id].candidateLocation, module);
      FailureOr<Type> next = normalizeSemanticType(candidate, location, module);
      if (failed(previous) || failed(next) || *previous != *next) {
        emitError(location) << "interconnect leaf '" << leaves[id].path
                            << "' has incompatible connected net-port types";
        invalid = true;
        return;
      }
      auto conflict = [&](Attribute previous, Attribute next,
                          StringRef description) {
        if (previous && next && previous != next) {
          emitError(location) << "interconnect leaf '" << leaves[id].path
                              << "' has incompatible connected " << description;
          invalid = true;
          return true;
        }
        return false;
      };
      if (conflict(leaves[id].candidateVPIType, candidateVPIType,
                   "VPI types") ||
          conflict(leaves[id].candidateNettype, candidateNettype,
                   "nettype declarations") ||
          conflict(leaves[id].candidateTypeIdentity, candidateTypeIdentity,
                   "source type identities"))
        return;
      if (!leaves[id].candidateVPIType)
        leaves[id].candidateVPIType = candidateVPIType;
      if (!leaves[id].candidateNettype)
        leaves[id].candidateNettype = candidateNettype;
      if (!leaves[id].candidateTypeIdentity)
        leaves[id].candidateTypeIdentity = candidateTypeIdentity;
    };

    for (semantic::SVPortConnectionOp connection : portConnections) {
      Operation *actual = getPortActualLValue(connection);
      SmallVector<unsigned> actualLeaves = referencedLeaves(actual);
      StringRef internalPath =
          connection.getInternalPath().value_or(StringRef{});
      SmallVector<unsigned> internalLeaves;
      if (Operation *internal = getSingleRegionRoot(connection.getInternal()))
        internalLeaves = referencedLeaves(internal);
      else if (auto found = leavesByRoot.find(internalPath);
               found != leavesByRoot.end())
        internalLeaves = found->second;

      if (!actualLeaves.empty() && !internalLeaves.empty()) {
        if (actualLeaves.size() != internalLeaves.size()) {
          emitError(getSemanticLocation(connection))
              << "interconnect port association has incompatible fixed "
                 "leaf counts";
          invalid = true;
        } else {
          for (auto [actualLeaf, internalLeaf] :
               llvm::zip(actualLeaves, internalLeaves))
            join(actualLeaf, internalLeaf);
        }
      }

      if (!actualLeaves.empty()) {
        std::optional<InterconnectReference> actualReference =
            getInterconnectReference(actual);
        size_t dimensionsToPeel = 0;
        if (actualReference && !actualLeaves.empty() &&
            actualReference->indices.size() <=
                leaves[actualLeaves.front()].indices.size())
          dimensionsToPeel = leaves[actualLeaves.front()].indices.size() -
                             actualReference->indices.size();
        SmallVector<Type> formalLeaves;
        flattenFormalType(connection.getFormalType(), dimensionsToPeel,
                          formalLeaves);
        if (!llvm::any_of(formalLeaves, containsUntyped)) {
          FailureOr<sim::VPITypeSemanticsAttr> formalVPIType =
              makeVPITypeSemantics(connection.getFormalType(),
                                   getSemanticLocation(connection),
                                   connection->getAttrOfType<ArrayAttr>(
                                       vpiTypedefLayersAttrName),
                                   connection);
          if (failed(formalVPIType)) {
            invalid = true;
            continue;
          }
          sim::VPITypeSemanticsAttr leafVPIType = *formalVPIType;
          Type leafType = connection.getFormalType();
          bool malformedFormal = false;
          for (size_t dimension = 0; dimension != dimensionsToPeel;
               ++dimension) {
            if (!isa<semantic::RangedUnpackedArrayType,
                     semantic::RangedPackedArrayType>(leafType)) {
              malformedFormal = true;
              break;
            }
            if (leafVPIType.getChildren().size() != 1) {
              emitError(getSemanticLocation(connection))
                  << "interconnect formal has malformed VPI array semantics";
              invalid = true;
              malformedFormal = true;
              break;
            }
            leafVPIType =
                cast<sim::VPITypeSemanticsAttr>(leafVPIType.getChildren()[0]);
            if (auto array =
                    dyn_cast<semantic::RangedUnpackedArrayType>(leafType))
              leafType = array.getElementType();
            else
              leafType = cast<semantic::RangedPackedArrayType>(leafType)
                             .getElementType();
          }
          if (malformedFormal)
            continue;
          SymbolRefAttr formalNettype;
          IntegerAttr formalTypeIdentity;
          if (auto internalPath = connection.getInternalPath()) {
            auto found = netsByPath.find(*internalPath);
            if (found != netsByPath.end()) {
              formalNettype = found->second.getNettypeSymbolAttr();
              formalTypeIdentity = found->second->getAttrOfType<IntegerAttr>(
                  vpiSourceTypeIdentityAttrName);
            }
          }
          if (formalLeaves.size() != actualLeaves.size()) {
            emitError(getSemanticLocation(connection))
                << "interconnect port association has incompatible typed "
                   "leaf counts";
            invalid = true;
          } else {
            for (auto [actualLeaf, type] :
                 llvm::zip(actualLeaves, formalLeaves))
              assignCandidate(actualLeaf, type, leafVPIType, formalNettype,
                              formalTypeIdentity,
                              getSemanticLocation(connection));
          }
        }
      }
    }

    // Move every candidate to its connected-component root and reject
    // conflicting types before publishing the result back to individual
    // leaves.
    for (unsigned id = 0; id != leaves.size(); ++id) {
      unsigned root = find(id);
      if (id == root || !leaves[id].candidate)
        continue;
      assignCandidate(root, leaves[id].candidate, leaves[id].candidateVPIType,
                      leaves[id].candidateNettype,
                      leaves[id].candidateTypeIdentity,
                      *leaves[id].candidateLocation);
    }
    for (unsigned id = 0; id != leaves.size(); ++id) {
      unsigned root = find(id);
      if (!leaves[root].candidate) {
        emitError(getSemanticLocation(leaves[id].owner))
            << "interconnect leaf '" << leaves[id].path
            << "' has no typed net-port connection";
        invalid = true;
        continue;
      }
      leaves[id].candidate = leaves[root].candidate;
      leaves[id].candidateVPIType = leaves[root].candidateVPIType;
      leaves[id].candidateNettype = leaves[root].candidateNettype;
      leaves[id].candidateTypeIdentity = leaves[root].candidateTypeIdentity;
      leaves[id].candidateLocation = leaves[root].candidateLocation;
    }
    // Publishing below assumes every leaf acquired a type.
    if (invalid)
      return abort();

    // Scalar interconnects use the ordinary descriptor path. Aggregate
    // interconnects retain their typeless declaration shape and carry a
    // compact, declaration-ordered leaf inventory for topology lowering.
    for (auto &entry : interconnects) {
      semantic::SVNetSymbolOp net = entry.second;
      auto foundLeaves = leavesByRoot.find(entry.getKey());
      if (foundLeaves == leavesByRoot.end())
        continue;
      ArrayRef<unsigned> ids = foundLeaves->second;
      if (ids.size() == 1 && leaves[ids.front()].indices.empty()) {
        net->setAttr("semantic_type",
                     TypeAttr::get(leaves[ids.front()].candidate));
        sim::set<sim::metadata::InterconnectVpiType>(
            net, leaves[ids.front()].candidateVPIType);
        if (leaves[ids.front()].candidateNettype)
          sim::set<sim::metadata::InterconnectNettype>(
              net, leaves[ids.front()].candidateNettype);
        if (leaves[ids.front()].candidateTypeIdentity)
          net->setAttr(vpiSourceTypeIdentityAttrName,
                       leaves[ids.front()].candidateTypeIdentity);
        continue;
      }
      SmallVector<Attribute> definitions;
      definitions.reserve(ids.size());
      for (unsigned id : ids)
        definitions.push_back(sim::InterconnectLeafAttr::get(
            context, builder.getStringAttr(leaves[id].path),
            builder.getDenseI64ArrayAttr(leaves[id].indices),
            leaves[id].candidate, leaves[id].candidateVPIType,
            leaves[id].candidateNettype, leaves[id].candidateTypeIdentity));
      sim::set<sim::metadata::InterconnectLeaves>(
          net, builder.getArrayAttr(definitions));
    }

    // Freeze a direct descriptor identity and executable type on every fully
    // selected leaf expression. Unit capture and lowering can then bypass the
    // deliberately typeless aggregate root.
    semanticRoot->walk([&](semantic::SVElementSelectExpressionOp select) {
      SmallVector<unsigned> ids = referencedLeaves(select);
      if (ids.size() != 1 ||
          leaves[ids.front()].indices.size() !=
              getInterconnectReference(select)->indices.size())
        return;
      InterconnectLeaf &leaf = leaves[ids.front()];
      sim::set<sim::metadata::InterconnectLeafPath>(
          select, builder.getStringAttr(leaf.path));
      select->setAttr("semantic_type", TypeAttr::get(leaf.candidate));
    });
    for (semantic::SVPortConnectionOp connection : portConnections) {
      Operation *actual = getPortActualLValue(connection);
      SmallVector<unsigned> ids = referencedLeaves(actual);
      if (ids.size() != 1)
        continue;
      Type type = leaves[ids.front()].candidate;
      connection.getActual().walk([&](semantic::SVAssignmentExpressionOp op) {
        auto semanticType = op->getAttrOfType<TypeAttr>("semantic_type");
        if (semanticType && isa<semantic::UntypedType>(semanticType.getValue()))
          op->setAttr("semantic_type", TypeAttr::get(type));
      });
    }
  }
  if (invalid)
    return abort();

  FailureOr<llvm::StringMap<DescriptorInfo>> preparedDescriptors =
      materializeDesignDescriptors(
          module, design, semanticRoot, portAliases, scopes, classes,
          designPrecisionFs, preserveVPIMethodBindings, preserveVPIBoxBindings,
          scopedDeclarations, assertions, primitiveTerminals, builder);
  if (failed(preparedDescriptors))
    return abort();
  descriptors = std::move(*preparedDescriptors);

  if (failed(materializeRandomConstraintTemplates(
          design, classes, semanticSymbols, descriptors)))
    return abort();

  // A static randc property shares one cycle across every object. Its source
  // value already has class-wide storage; materialize compiler-owned cycle
  // words and the managed domain beside it instead of per-instance fields.
  // These descriptors participate in the ordinary capture ABI, so native and
  // bytecode execution retain exactly the same persistent cycle state.
  for (const auto &entry : descriptors)
    if (entry.second.kind == DescriptorInfo::Kind::Storage) {
      if (entry.second.id == UINT64_MAX) {
        emitError(module.getLoc())
            << "static randc state exceeds the storage descriptor space";
        return abort();
      }
      nextStorageId = std::max(nextStorageId, entry.second.id + 1);
    }
  // Nonconstant declaration initializers must execute exactly once. Retain
  // their result only for variables reached by sampled-value expressions;
  // unrelated static state acquires no extra storage or initialization work.
  semanticRoot.walk([&](semantic::SVCallExpressionOp call) {
    if (call.getSdfRuntimeAttr())
      runtimeSDFCalls.push_back(call);
    StringRef name = call.getCalleeName();
    if (name != "$past" && name != "$rose" && name != "$fell" &&
        name != "$stable" && name != "$changed" &&
        !isGlobalPastSampledFunction(name))
      return;
    call.walk([&](semantic::SVNamedValueExpressionOp named) {
      auto symbol =
          semanticSymbols.find(named.getReferencedSymbol().getLeafReference());
      if (symbol == semanticSymbols.end() ||
          sampleDefaultSnapshots.count(symbol->second))
        return;
      Operation *source = symbol->second;
      auto variable = dyn_cast<semantic::SVVariableSymbolOp>(source);
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(source);
      if ((!variable ||
           variable.getLifetime() != semantic::SVVariableLifetime::Static) &&
          (!property ||
           property.getLifetime() != semantic::SVVariableLifetime::Static))
        return;
      auto initializer = getChildren(source);
      auto found = descriptors.find(getHierarchyName(source));
      if (found == descriptors.end() ||
          found->second.kind != DescriptorInfo::Kind::Storage)
        return;
      if (initializer.empty() ||
          (sim::getPackedWidth(found->second.type) && initializer.size() == 1 &&
           getConstantSpelling(initializer.front())))
        return;
      DescriptorInfo snapshot = found->second;
      if (nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(source))
            << "sample default storage exceeds descriptor space";
        invalid = true;
        return;
      }
      std::string path = (getHierarchyName(source) + ".$sample_default").str();
      if (descriptors.count(path)) {
        emitError(getSemanticLocation(source))
            << "sample default storage conflicts with design object";
        invalid = true;
        return;
      }
      snapshot.id = nextStorageId++;
      snapshot.vpiType = {};
      descriptors[path] = snapshot;
      sampleDefaultSnapshots[source] = snapshot.id;
      sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(source), snapshot.id, snapshot.scopeId,
          snapshot.type, sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_sample_default"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    });
  });
  if (invalid)
    return abort();
  // IEEE 1800-2023 16.4.1-16.4.2: pending deferred assertion reports belong
  // to the executing process, and its flush points discard them. A generated
  // schedule resumes a process without the runtime seeing it, so a procedure
  // with a deferred assertion advances a private epoch at each flush point;
  // a report matures only while the epoch it captured is current.
  // Unique, unique0 and priority violation reports follow the same queue and
  // flush points (12.4.2.1).
  llvm::DenseMap<Operation *, uint64_t> deferredEpochs;
  semanticRoot.walk([&](Operation *statement) {
    if (invalid)
      return;
    auto immediate =
        dyn_cast<semantic::SVImmediateAssertionStatementOp>(statement);
    semantic::SVUniquePriorityCheck check =
        semantic::SVUniquePriorityCheck::None;
    if (auto conditional =
            dyn_cast<semantic::SVConditionalStatementOp>(statement))
      check = conditional.getCheckKind();
    else if (auto caseStatement =
                 dyn_cast<semantic::SVCaseStatementOp>(statement))
      check = caseStatement.getCheckKind();
    else if (auto pattern =
                 dyn_cast<semantic::SVPatternCaseStatementOp>(statement))
      check = pattern.getCheckKind();
    if (!(immediate && immediate.getIsDeferred()) &&
        check == semantic::SVUniquePriorityCheck::None)
      return;
    auto procedure =
        statement->getParentOfType<semantic::SVProceduralBlockSymbolOp>();
    auto node = procedure ? procedure->getAttrOfType<IntegerAttr>("node_id")
                          : IntegerAttr{};
    if (!node)
      return;
    auto [entry, inserted] = deferredEpochs.try_emplace(procedure, 0);
    if (inserted) {
      std::string path = (getHierarchyName(procedure) + ".$deferred_epoch_" +
                          Twine(node.getValue().getZExtValue()))
                             .str();
      if (descriptors.count(path) || nextStorageId == UINT64_MAX) {
        emitError(getSemanticLocation(procedure))
            << "deferred assertion epoch has no unique storage";
        invalid = true;
        return;
      }
      Type type = builder.getI32Type();
      DescriptorInfo epoch{DescriptorInfo::Kind::Storage, nextStorageId++,
                           getScopeId(procedure), type,
                           sim::NetResolutionKind::Wire};
      epoch.rootType = type;
      descriptors[path] = epoch;
      entry->second = epoch.id;
      sim::SimStorageDeclOp::create(
          builder, getSemanticLocation(procedure), epoch.id, epoch.scopeId,
          type, sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_deferred_epoch"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
    }
    sim::set<sim::metadata::DeferredEpochStorage>(
        statement, builder.getI64IntegerAttr(entry->second));
  });
  if (invalid)
    return abort();
  Type i64 = builder.getI64Type();
  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *member : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(member);
      if (!property ||
          property.getLifetime() != semantic::SVVariableLifetime::Static ||
          property.getRandMode() != semantic::SVRandMode::RandC)
        continue;
      StringRef propertyPath = getHierarchyName(property);
      auto source = descriptors.find(propertyPath);
      if (source == descriptors.end() ||
          source->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(property))
            << "static randc property has no class-wide storage descriptor";
        return abort();
      }
      if (nextStorageId > UINT64_MAX - 3) {
        emitError(getSemanticLocation(property))
            << "static randc state exceeds the storage descriptor space";
        return abort();
      }
      std::string keyPath = (propertyPath + ".$randc_key").str();
      std::string positionPath = (propertyPath + ".$randc_position").str();
      std::string domainPath = (propertyPath + ".$randc_domain").str();
      if (descriptors.count(keyPath) || descriptors.count(positionPath) ||
          descriptors.count(domainPath)) {
        emitError(getSemanticLocation(property))
            << "static randc state conflicts with an existing design object";
        return abort();
      }
      uint64_t scopeId = source->second.scopeId;
      Type valueType = source->second.type;
      auto addState = [&](StringRef path, StringRef debugName, Type type) {
        uint64_t id = nextStorageId++;
        DescriptorInfo descriptor{DescriptorInfo::Kind::Storage, id, scopeId,
                                  type, sim::NetResolutionKind::Wire};
        descriptor.rootType = type;
        descriptors[path] = descriptor;
        sim::SimStorageDeclOp::create(builder, getSemanticLocation(property),
                                      id, scopeId, type, sim::Lifetime::Design,
                                      builder.getStringAttr(path),
                                      builder.getStringAttr(debugName),
                                      schedule::ComputeObservabilityKindAttr{},
                                      sim::VPITypeSemanticsAttr{});
      };
      Type wordState = getRandomCyclicStateType(valueType, i64);
      addState(keyPath, "__talos_static_randc_key", wordState);
      addState(positionPath, "__talos_static_randc_position", wordState);
      addState(
          domainPath, "__talos_static_randc_domain",
          getRandomCyclicStateType(valueType, sim::StringType::get(context)));
      staticRandCStatePaths[property] = {
          std::move(keyPath), std::move(positionPath), std::move(domainPath)};
    }

  for (semantic::SVClassTypeOp classType : classSources)
    for (Operation *child : getChildren(classType)) {
      auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(child);
      if (!property ||
          property.getLifetime() != semantic::SVVariableLifetime::Static)
        continue;
      auto members = sim::get<sim::metadata::RandomStructMembers>(property);
      if (!members)
        continue;
      auto source = descriptors.find(getHierarchyName(property));
      if (source == descriptors.end() ||
          source->second.kind != DescriptorInfo::Kind::Storage) {
        emitError(getSemanticLocation(property))
            << "static random structure has no class-wide storage descriptor";
        return abort();
      }
      uint64_t scopeId = source->second.scopeId;
      SmallVector<Attribute> updated;
      for (auto [index, member] :
           llvm::enumerate(members.getAsRange<sim::RandomStructMemberAttr>())) {
        sim::RandomCycleStateAttr cycle = member.getCycle();
        if (member.getIsRandC()) {
          Type valueType = member.getType();
          if (nextStorageId > UINT64_MAX - 3) {
            emitError(getSemanticLocation(property))
                << "static structure member cyclic state exceeds the storage "
                   "descriptor space";
            return abort();
          }
          auto addState = [&, &index = index](StringRef suffix,
                                              Type type) -> StringAttr {
            std::string path = (llvm::Twine(getHierarchyName(property)) +
                                ".$rand_member_" + llvm::Twine(index) + suffix)
                                   .str();
            uint64_t id = nextStorageId++;
            descriptors[path] = {DescriptorInfo::Kind::Storage, id, scopeId,
                                 type, sim::NetResolutionKind::Wire};
            descriptors[path].rootType = type;
            sim::SimStorageDeclOp::create(
                builder, getSemanticLocation(property), id, scopeId, type,
                sim::Lifetime::Design, builder.getStringAttr(path),
                builder.getStringAttr("__talos_static_member_randc_state"),
                schedule::ComputeObservabilityKindAttr{},
                sim::VPITypeSemanticsAttr{});
            return builder.getStringAttr(path);
          };
          Type wordState = getRandomCyclicStateType(valueType, i64);
          StringAttr key = addState("_key", wordState);
          StringAttr position = addState("_position", wordState);
          StringAttr domain = addState(
              "_domain", getRandomCyclicStateType(
                             valueType, sim::StringType::get(context)));
          cycle =
              sim::RandomCycleStateAttr::get(context, key, position, domain);
        }
        updated.push_back(sim::RandomStructMemberAttr::get(
            context, member.getPath(), member.getSemanticType(),
            member.getType(), member.getIsRandC(), member.getModeIndex(), cycle,
            member.getElementModeField(), member.getElementModeStorage()));
      }
      sim::set<sim::metadata::RandomStructMembers>(
          property, builder.getArrayAttr(updated));
    }

  prepareNetTopologyAndTiming();
  if (hasFailed())
    return;

  prepareDriverDelays();
  if (hasFailed())
    return;

  inventoryCodeUnits();
  if (hasFailed())
    return;

  freezeRandomization();
  if (hasFailed())
    return;

  // A randsequence's production declarations are symbols owned by the
  // statement's automatic grammar scope. Symbols must remain in the semantic
  // symbol table, but their executable production graph must participate in
  // capture analysis and must later be cloned into an isolated simulation
  // function. Freeze that graph into non-symbol semantic nodes beneath the
  // statement. References retain the source symbols' globally unique leaf
  // names, which is the same stable identity used by the preparation symbol
  // index and by production-item references.
  SmallVector<semantic::SVRandSequenceStatementOp> randSequences;
  semanticRoot->walk([&](semantic::SVRandSequenceStatementOp statement) {
    randSequences.push_back(statement);
  });
  auto getSemanticSymbolReference = [&](Operation *symbol) {
    SmallVector<StringAttr> path;
    for (Operation *current = symbol; current; current = current->getParentOp())
      if (isa<SymbolOpInterface>(current))
        path.push_back(SymbolTable::getSymbolName(current));
    std::reverse(path.begin(), path.end());
    SmallVector<FlatSymbolRefAttr> nested;
    for (StringAttr name : ArrayRef(path).drop_front())
      nested.push_back(FlatSymbolRefAttr::get(name));
    return SymbolRefAttr::get(path.front(), nested);
  };
  for (semantic::SVRandSequenceStatementOp statement : randSequences) {
    auto firstReference =
        statement->getAttrOfType<SymbolRefAttr>("first_production");
    auto first = firstReference
                     ? semanticSymbols.find(firstReference.getLeafReference())
                     : semanticSymbols.end();
    auto firstProduction =
        first != semanticSymbols.end()
            ? dyn_cast<semantic::SVRandSeqProductionSymbolOp>(first->second)
            : semantic::SVRandSeqProductionSymbolOp{};
    if (!firstProduction) {
      emitError(getSemanticLocation(statement))
          << "randsequence cannot resolve its first production";
      invalid = true;
      continue;
    }

    SmallVector<semantic::SVRandSeqProductionSymbolOp> productions;
    for (Operation *child : getChildren(firstProduction->getParentOp()))
      if (auto production =
              dyn_cast<semantic::SVRandSeqProductionSymbolOp>(child))
        productions.push_back(production);
    auto expectedCount = getUnsigned64(
        statement->getAttrOfType<IntegerAttr>("production_count"));
    if (!expectedCount || *expectedCount != productions.size()) {
      emitError(getSemanticLocation(statement))
          << "randsequence production inventory does not match its frozen "
             "production_count";
      invalid = true;
      continue;
    }

    Region &statementRegion = statement.getBody();
    if (statementRegion.empty())
      statementRegion.emplaceBlock();
    OpBuilder productionBuilder(&statementRegion.front(),
                                statementRegion.front().end());
    for (semantic::SVRandSeqProductionSymbolOp production : productions) {
      SmallVector<Attribute> formalArguments;
      SmallVector<Operation *> formalDefaultOperands;
      for (Operation *child : getChildren(production)) {
        auto formal = dyn_cast<semantic::SVFormalArgumentSymbolOp>(child);
        if (!formal)
          continue;
        NamedAttrList attributes(formal->getAttrs());
        attributes.set("referenced_symbol", getSemanticSymbolReference(formal));
        attributes.set("referenced_path",
                       builder.getStringAttr(getHierarchyName(formal)));
        SmallVector<Operation *> defaults = getChildren(formal);
        attributes.set("default_operand_count",
                       builder.getI64IntegerAttr(defaults.size()));
        formalArguments.push_back(
            DictionaryAttr::get(context, attributes.getAttrs()));
        llvm::append_range(formalDefaultOperands, defaults);
      }

      SmallVector<Attribute> ruleVariables;
      auto ruleBlocks = production->getAttrOfType<ArrayAttr>("rule_blocks");
      if (!ruleBlocks) {
        emitError(getSemanticLocation(production))
            << "randsequence production has no frozen rule-block inventory";
        invalid = true;
        break;
      }
      for (Attribute attribute : ruleBlocks) {
        auto reference = dyn_cast<SymbolRefAttr>(attribute);
        auto found = reference
                         ? semanticSymbols.find(reference.getLeafReference())
                         : semanticSymbols.end();
        Operation *ruleBlock =
            found != semanticSymbols.end() ? found->second : nullptr;
        if (!ruleBlock) {
          emitError(getSemanticLocation(production))
              << "randsequence production cannot resolve a rule block";
          invalid = true;
          break;
        }
        SmallVector<Attribute> variables;
        for (Operation *child : getChildren(ruleBlock)) {
          auto variable = dyn_cast<semantic::SVVariableSymbolOp>(child);
          if (!variable)
            continue;
          NamedAttrList attributes(variable->getAttrs());
          attributes.set("referenced_symbol",
                         getSemanticSymbolReference(variable));
          attributes.set("referenced_path",
                         builder.getStringAttr(getHierarchyName(variable)));
          variables.push_back(
              DictionaryAttr::get(context, attributes.getAttrs()));
        }
        ruleVariables.push_back(builder.getArrayAttr(variables));
      }
      if (invalid)
        break;

      NamedAttrList attributes(production->getAttrs());
      attributes.erase(SymbolTable::getSymbolAttrName());
      attributes.erase("name");
      attributes.erase("hierarchical_name");
      attributes.set("referenced_symbol",
                     getSemanticSymbolReference(production));
      attributes.set("referenced_path",
                     builder.getStringAttr(getHierarchyName(production)));
      attributes.set("production_name", production.getNameAttr());
      attributes.set("formal_arguments", builder.getArrayAttr(formalArguments));
      attributes.set("rule_variables", builder.getArrayAttr(ruleVariables));

      OperationState state(
          getSemanticLocation(production),
          semantic::SVFrozenRandSeqProductionOp::getOperationName());
      state.addAttributes(attributes);
      state.addRegion();
      Operation *frozen = productionBuilder.create(state);
      Block *body = new Block;
      frozen->getRegion(0).push_back(body);
      OpBuilder bodyBuilder(body, body->end());
      for (Operation *operand : formalDefaultOperands)
        bodyBuilder.clone(*operand);
      for (Operation *child : getChildren(production)) {
        if (!isa<SymbolOpInterface>(child))
          bodyBuilder.clone(*child);
      }
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2023 14.13 and 14.15: an event expression, wait condition, or
  // implicit sensitivity that reads a clocking input observes its sampled
  // value, which changes only when the clocking block publishes a new sample
  // in Observed. The raw clock and source change at other times, so give each
  // clocking input read where changes are observed one private storage that
  // its sampler writes after each update; readers that observe changes depend
  // on that storage. Function bodies count because always_comb and
  // always_latch are sensitive to what a called function reads (9.2.2.2.1).
  {
    auto publishClockingInputs = [&](Operation *root) {
      root->walk([&](Operation *nested) {
        auto direction =
            nested->getAttrOfType<semantic::SVArgumentDirectionAttr>(
                clockingAccessDirectionAttrName);
        auto reference =
            nested->getAttrOfType<SymbolRefAttr>("referenced_symbol");
        if (!nested->hasAttr(clockingVariableAttrName) || !direction ||
            direction.getValue() == semantic::SVArgumentDirection::Out ||
            !reference)
          return;
        auto symbol = semanticSymbols.find(reference.getLeafReference());
        if (symbol == semanticSymbols.end() ||
            !isa<semantic::SVClockVarSymbolOp>(symbol->second))
          return;
        StringRef clockVariable = getHierarchyName(symbol->second);
        std::string path = getClockingSamplePath(clockVariable);
        if (clockVariable.empty() || descriptors.contains(path))
          return;
        FailureOr<Type> type = getNormalizedSemanticType(symbol->second);
        if (failed(type) || nextStorageId == UINT64_MAX) {
          emitError(getSemanticLocation(nested))
              << "clocking input has no private sample storage";
          invalid = true;
          return;
        }
        uint64_t id = nextStorageId++;
        uint64_t scopeID = scopes.lookup(symbol->second);
        DescriptorInfo sample{DescriptorInfo::Kind::Storage, id, scopeID, *type,
                              sim::NetResolutionKind::Wire};
        sample.rootType = *type;
        descriptors[path] = sample;
        sim::SimStorageDeclOp::create(
            builder, getSemanticLocation(symbol->second), id, scopeID, *type,
            sim::Lifetime::Design, builder.getStringAttr(path),
            builder.getStringAttr("__talos_clocking_sample"),
            schedule::ComputeObservabilityKindAttr{},
            sim::VPITypeSemanticsAttr{});
      });
    };
    for (const PreparedUnit &unit : preparedUnits.units) {
      switch (unit.entryKind) {
      case sim::EntryKind::Observer:
      case sim::EntryKind::AlwaysComb:
      case sim::EntryKind::AlwaysLatch:
      case sim::EntryKind::Continuous:
      case sim::EntryKind::PortInput:
      case sim::EntryKind::PortOutput:
      case sim::EntryKind::Function:
        publishClockingInputs(unit.source);
        break;
      default:
        unit.source->walk([&](semantic::SVImplicitEventControlOp control) {
          publishClockingInputs(control->getParentOp());
        });
        break;
      }
    }
  }
  if (invalid)
    return abort();

  // IEEE 1800-2023 38.32: under --vpi=full, each object whose delays VPI
  // may rewrite keeps its active delays in cells: 2-state i64 storage words
  // that start at its compiled delays in the initial state image and that
  // vpi_put_delays stores. The object's actor or coordinator captures the
  // cells and loads them where it would use constant delays.
  llvm::DenseMap<Operation *,
                 SmallVector<std::pair<std::string, DescriptorInfo>, 3>>
      delayCellCaptures;
  auto allocateDelayCells =
      [&](sim::SimVPIObjectAnchorOp anchor,
          Operation *reader) -> FailureOr<DenseI64ArrayAttr> {
    auto owner = sim::getVPIDelayCellOwner(anchor);
    if (!owner) {
      anchor.emitOpError("delay cells require a VPI-writable delay");
      return failure();
    }
    auto existing = sim::get<sim::metadata::VpiDelayCells>(anchor);
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPoint(anchor);
    Type i64 = builder.getI64Type();
    SmallVector<int64_t, 3> ids;
    for (auto [slot, delay] : llvm::enumerate(owner->delays)) {
      std::string path =
          (anchor.getSymName() + ".$vpi_delay_cell_" + Twine(slot)).str();
      if (existing) {
        delayCellCaptures[reader].push_back({path, descriptors.at(path)});
        continue;
      }
      if (descriptors.count(path) || nextStorageId == UINT64_MAX) {
        anchor.emitOpError("VPI delay cell has no unique storage");
        return failure();
      }
      uint64_t id = nextStorageId++;
      DescriptorInfo cell{DescriptorInfo::Kind::Storage, id,
                          anchor.getEnclosingScopeId(), i64,
                          sim::NetResolutionKind::Wire};
      cell.rootType = i64;
      descriptors[path] = cell;
      auto storage = sim::SimStorageDeclOp::create(
          builder, anchor.getLoc(), id, anchor.getEnclosingScopeId(), i64,
          sim::Lifetime::Design, builder.getStringAttr(path),
          builder.getStringAttr("__talos_vpi_delay_cell"),
          schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::set<sim::metadata::InitialValue>(storage,
                                            builder.getI64IntegerAttr(delay));
      ids.push_back(static_cast<int64_t>(id));
      delayCellCaptures[reader].push_back({path, cell});
    }
    if (existing)
      return existing;
    auto cells = builder.getDenseI64ArrayAttr(ids);
    sim::set<sim::metadata::VpiDelayCells>(anchor, cells);
    return cells;
  };
  // The writable gates below need the transitive foreign-code summary. The
  // delay cells they allocate are not yet descriptors here; no unit names one,
  // and none starts with the automatic-local prefix the analysis reserves.
  FailureOr<PreparedCaptures> analyzedCaptures = analyzeCodeUnitCaptures(
      preparedUnits, descriptors, semanticSymbols, classSources);
  if (failed(analyzedCaptures))
    return abort();
  preparedCaptures = std::move(*analyzedCaptures);
  if (preserveVPIMethodBindings) {
    SymbolTableCollection primitiveSymbols;
    llvm::DenseMap<uint64_t, sim::SimCodeUnitDeclOp> primitiveCodeUnits;
    if (enableVPITimingWrites)
      for (auto unit : design.getOps<sim::SimCodeUnitDeclOp>())
        primitiveCodeUnits[unit.getId()] = unit;
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto source =
          dyn_cast<semantic::SVPrimitiveInstanceSymbolOp>(unit.source);
      auto delays = source ? source->getAttrOfType<DenseI64ArrayAttr>(
                                 "vpi_primitive_delay_fs")
                           : DenseI64ArrayAttr{};
      if (!delays)
        continue;
      auto name = sim::get<sim::metadata::VpiAnchor>(source);
      auto anchor =
          name ? primitiveSymbols.lookupSymbolIn<sim::SimVPIObjectAnchorOp>(
                     design, name)
               : sim::SimVPIObjectAnchorOp{};
      if (!anchor ||
          anchor.getVpiKind() != uint32_t(reflection::VPIObjectKind::Gate))
        continue;
      auto toTicks = [&](ArrayRef<int64_t> values,
                         SmallVectorImpl<int64_t> &out) {
        for (int64_t value : values) {
          if (value < 0 || uint64_t(value) % designPrecisionFs)
            return false;
          out.push_back(uint64_t(value) / designPrecisionFs);
        }
        return true;
      };
      SmallVector<int64_t, 3> ticks;
      if (delays.empty() || delays.size() > 3 ||
          !toTicks(delays.asArrayRef(), ticks)) {
        source.emitOpError("invalid effective primitive propagation delay");
        return abort();
      }
      sim::set<sim::metadata::VpiPrimitiveDelays>(
          anchor, builder.getDenseI64ArrayAttr(ticks));
      auto phase =
          source->getAttrOfType<IntegerAttr>("vpi_primitive_delay_phase");
      if (!phase || !phase.getType().isSignlessInteger(32) ||
          phase.getUInt() >= 3)
        continue;
      auto banks = source->getAttrOfType<DenseI64ArrayAttr>(
          "vpi_primitive_delay_banks_fs");
      SmallVector<int64_t, 10> corners{phase.getInt()};
      bool exactBanks =
          banks && banks.size() == 1 + 3 * delays.size() &&
          banks[0] == phase.getInt() &&
          toTicks(banks.asArrayRef().drop_front(), corners) &&
          ArrayRef(corners).slice(1 + phase.getUInt() * ticks.size(),
                                  ticks.size()) == ArrayRef(ticks);
      if (exactBanks)
        sim::set<sim::metadata::VpiPrimitiveDelayCorners>(
            anchor, builder.getDenseI64ArrayAttr(corners));

      auto subtype = source->getAttrOfType<StringAttr>("primitive_name");
      const auto *gate = subtype ? reflection::findVPIBuiltinPrimitive(
                                       std::string_view(subtype.getValue()))
                                 : nullptr;
      if (!enableVPITimingWrites || !gate || gate->value >= 25 ||
          !source->hasAttr("vpi_primitive_enable_delay_writes") ||
          mergedPathDrivers.contains(source) ||
          frozenTimingRules.count(source))
        continue;
      // The delay cells start from the reflected delays, so the actor must
      // schedule with exactly those. The frontend gives a primitive whose
      // delays VPI may write the same delays to schedule with and to reflect
      // (no delay schedules with zero), and only path merging, excluded
      // above, composes them with other delays.
      auto ownDelays = source.getDelayFsAttr();
      if (ownDelays ? ownDelays != delays
                    : delays.asArrayRef() != ArrayRef<int64_t>{0}) {
        source.emitOpError(
            "VPI-writable primitive must schedule with its reflected delays");
        return abort();
      }
      auto actorDrivers = continuousDrivers.find(source);
      if (actorDrivers == continuousDrivers.end())
        continue;
      llvm::DenseMap<Operation *, uint64_t> covered;
      for (const DriverInfo &driver : actorDrivers->second)
        if (!driver.strengthBank || *driver.strengthBank == 0)
          covered[driver.primitiveTerminalSource] += driver.drivenWidth;
      bool complete = true;
      for (Operation *terminal : getChildren(source)) {
        if (!isa<semantic::SVAssignmentExpressionOp>(terminal))
          break;
        auto operands = getChildren(terminal);
        if (operands.empty()) {
          complete = false;
          break;
        }
        auto type = getNormalizedSemanticType(operands.front());
        auto width =
            succeeded(type) ? sim::getPackedWidth(*type) : std::nullopt;
        if (!width || covered.lookup(terminal) != *width) {
          complete = false;
          break;
        }
      }
      if (!complete)
        continue;
      uint32_t policy = (phase.getUInt() + 1)
                        << reflection::timingCheckWritePhaseShift;
      if (exactBanks)
        policy |= reflection::timingCheckWriteAllCorners;
      sim::set<sim::metadata::VpiPrimitiveDelayWritePolicy>(
          anchor, builder.getI32IntegerAttr(policy));
      sim::set<sim::metadata::VpiPrimitiveDelayCodeUnit>(
          anchor, builder.getI64IntegerAttr(unit.id));
      auto actor = primitiveCodeUnits.lookup(unit.id);
      if (!actor) {
        source.emitOpError("primitive delay writer requires an exact actor");
        return abort();
      }
      sim::set<sim::metadata::VpiPrimitiveDelaySource>(
          actor, FlatSymbolRefAttr::get(anchor));
      // A gate without a delay specification has zero delays (IEEE
      // 1800-2023 28.16) and drives plainly, exactly as it would were VPI
      // unable to write them, so it has no cells and the state layout is the
      // one VPI cannot write. Once VPI sets its delays (38.32), the runtime
      // keeps them and moves the code holding the gate to its bytecode, which
      // schedules each output change with them (VPIDelaySiteAttr).
      // A call in a terminal that can run foreign code runs it inside the
      // gate's own evaluation, before its drive: a context import (35.5.3,
      // lrm-2023.txt:64300) or a user-defined system task's calltf (36.8.3,
      // lrm-2023.txt:65055), directly or through the subroutines it calls.
      // Only a call can (11.3.6, lrm-2023.txt:17634 forbids assignments in a
      // gate's expressions). VPI may give the gate delays there, after the
      // runtime has chosen the code that runs the evaluation, so that gate
      // reads its delays from cells at each drive, as a delayed gate does.
      // Any other call can reach VPI only through a value change callback
      // (38.36.1, lrm-2023.txt:74040) on design state it writes: the runtime
      // moves the gate's code to bytecode when such a callback is registered
      // (VPIGateExposureAnalysis).
      if (source.getDelayFs() ||
          preparedCaptures.mayRunForeignCode.contains(source)) {
        auto cells = allocateDelayCells(anchor, unit.source);
        if (failed(cells))
          return abort();
        primitiveDelayCells[unit.id] = *cells;
        // The same inertial site handles initial zero delays and any later
        // change, reading the delays from the cells.
        if (!source.getDelayFs())
          source->setAttr("delay_fs", builder.getDenseI64ArrayAttr({0}));
        continue;
      }
      undelayedWritableGates[unit.id] = FlatSymbolRefAttr::get(anchor);
      // Each output driver of such a gate is a site its bytecode stores
      // name (sim::buildVPIGateSiteTable), and the polarity banks of a
      // conditional gate's output share one inertial component (28.6, 28.16
      // pick the delay from the output's logical transition).
      SmallVector<int64_t> siteDrivers;
      int64_t component = -1;
      for (const DriverInfo &driver : actorDrivers->second) {
        if (driver.descriptor.kind != DescriptorInfo::Kind::Driver) {
          source.emitOpError("VPI-writable gate output is not a net driver");
          return abort();
        }
        if (!driver.strengthBank || *driver.strengthBank == 0)
          ++component;
        siteDrivers.push_back(static_cast<int64_t>(driver.descriptor.id));
        siteDrivers.push_back(component);
      }
      sim::set<sim::metadata::VpiDelaySiteDrivers>(
          anchor, builder.getDenseI64ArrayAttr(siteDrivers));
    }
  }

  if (preserveVPIMethodBindings &&
      failed(materializeProceduralLocals(
          design, preparedUnits, preparedCaptures, descriptors, builder)))
    return abort();
  if (failed(materializeProceduralExpressionRelations(
          design, preparedUnits, descriptors, assertions, assertionMetadata,
          builder, scopedDeclarations.enumConstants,
          preserveVPIMethodBindings)))
    return abort();
  if (preserveVPIMethodBindings &&
      (failed(materializeVPISpecify(
           design, semanticRoot, descriptors, builder, primitiveAuthoredDelays,
           designPrecisionFs, negativeChecksEnabled, enableVPITimingWrites,
           solvedNegativeCorners)) ||
       failed(materializeVPIAttributes(design, semanticRoot, preparedUnits,
                                       descriptors, builder))))
    return abort();
  // IEEE 1800-2023 38.32: a timing check whose limits VPI may rewrite reads
  // its active limits from cells as well; its coordinator finds them by the
  // check's anchor. The cells start at the anchor's limits, which, like
  // the coordinator's frozen ticks, are the check's limit arguments in
  // design-precision ticks (a writable check is never negative-adjusted).
  if (enableVPITimingWrites) {
    SymbolTableCollection checkSymbols;
    for (const PreparedUnit &unit : preparedUnits.units) {
      auto name = isa<semantic::SVSystemTimingCheckSymbolOp>(unit.source)
                      ? sim::get<sim::metadata::VpiAnchor>(unit.source)
                      : FlatSymbolRefAttr{};
      auto anchor =
          name ? checkSymbols.lookupSymbolIn<sim::SimVPIObjectAnchorOp>(design,
                                                                        name)
               : sim::SimVPIObjectAnchorOp{};
      auto owner = anchor ? sim::getVPIDelayCellOwner(anchor) : std::nullopt;
      if (!owner || owner->kind != TALOS_RT_VPI_DELAY_CELL_TIMING_CHECK)
        continue;
      auto cells = allocateDelayCells(anchor, unit.source);
      if (failed(cells))
        return abort();
      timingCheckDelayCells[anchor.getSymNameAttr()] = *cells;
    }
  }
  for (auto call : runtimeSDFCalls) {
    NamedAttrList table(call.getSdfRuntimeAttr());
    table.set("precision", builder.getI64IntegerAttr(designPrecisionFs));
    table.set("paths", builder.getArrayAttr(sdfCallTargets.lookup(call)));
    call.setSdfRuntimeAttr(table.getDictionary(context));
  }
  for (auto &[reader, cells] : sdfDelayCaptures)
    llvm::append_range(unitCaptures[reader], cells);
  // Only the image initializes a cell and only VPI writes it, so a cell read
  // orders no unit after another.
  for (auto &[reader, cells] : delayCellCaptures)
    llvm::append_range(unitCaptures[reader], cells);
  auto &mayPublishSchedulerState = preparedCaptures.mayPublishSchedulerState;

  // A clocking-event primary and iff are evaluated synchronously at the
  // publication that affects their dependency set (IEEE 1800-2023 9.4.2.3).
  // The v1 runtime commits all affected primary histories before it invokes a
  // sampler, but it intentionally does not snapshot arbitrary state across a
  // reentrant publication from within one of these event evaluators. Admit
  // direct calls when the capture analysis proves their entire call tree
  // read-only; diagnose calls that can publish scheduler-visible state. This
  // restriction can be lifted in place once event evaluation itself becomes
  // a resumable transaction.
  llvm::DenseMap<Operation *, bool> eventCallMayPublishCache;
  llvm::DenseSet<Operation *> activeEventCalls;
  std::function<bool(Operation *)> eventCallMayPublish =
      [&](Operation *source) -> bool {
    if (!source)
      return true;
    if (auto found = eventCallMayPublishCache.find(source);
        found != eventCallMayPublishCache.end())
      return found->second;
    if (!activeEventCalls.insert(source).second)
      return true;
    bool mayPublish = mayPublishSchedulerState.contains(source);
    source->walk([&](semantic::SVCallExpressionOp call) {
      if (mayPublish)
        return;
      if (call.getIsSystemCall()) {
        // Real conversion functions only reinterpret or convert their input.
        // Nested calls are still visited, so an effectful actual is rejected.
        mayPublish =
            !llvm::StringSwitch<bool>(call.getCalleeName())
                 .Cases({"$itor", "$rtoi", "$bitstoreal", "$realtobits",
                         "$bitstoshortreal", "$shortrealtobits"},
                        true)
                 .Default(false);
        return;
      }
      Operation *target = resolveDirectCallee(call);
      auto subroutine =
          dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(target);
      if (!subroutine || getOwningClass(subroutine) ||
          subroutine.getSubroutineKind() == semantic::SVSubroutineKind::Task ||
          (subroutine.getIsDpiImport().value_or(false) &&
           !subroutine.getIsPure().value_or(false)) ||
          eventCallMayPublish(target))
        mayPublish = true;
    });
    activeEventCalls.erase(source);
    eventCallMayPublishCache[source] = mayPublish;
    return mayPublish;
  };
  semanticRoot->walk([&](semantic::SVCovergroupTypeOp covergroup) {
    if (covergroup.getCoverageEventKind() !=
        semantic::SVCoverageEventKind::Clocking)
      return;
    for (Operation *child : getChildren(covergroup)) {
      SmallVector<Operation *> controls;
      if (isa<semantic::SVSignalEventControlOp>(child))
        controls.push_back(child);
      else if (isa<semantic::SVEventListControlOp>(child))
        llvm::append_range(controls, getChildren(child));
      else
        continue;
      for (Operation *control : controls)
        for (Operation *expression : getChildren(control))
          if (eventCallMayPublish(expression)) {
            emitError(getSemanticLocation(expression))
                << "covergroup clocking-event primary and iff calls must be "
                   "transitively read-only with statically materializable "
                   "dependencies; this expression may write, publish "
                   "scheduler-visible state, or read through a method "
                   "receiver";
            invalid = true;
          }
      break;
    }
  });
  if (invalid)
    return abort();

  semanticRoot->walk([&](Operation *nested) {
    auto nodeID = nested->getAttrOfType<IntegerAttr>("node_id");
    if (nodeID && sim::has<sim::metadata::Observer>(nested))
      timingConditions.try_emplace(nodeID.getValue().getZExtValue(), nested);
  });

  for (PreparedUnit &unit : units) {
    auto rules =
        unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules");
    if (!rules)
      continue;
    llvm::StringSet<> existingCaptures;
    for (const auto &capture : unitCaptures[unit.source])
      existingCaptures.insert(capture.first);
    for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
      sim::TimingPathEdgeAttr edge = rule.getEdge();
      if (edge)
        for (auto input : rule.getInputs().getAsRange<StringAttr>()) {
          auto found = descriptors.find(input.getValue());
          if (found == descriptors.end()) {
            emitError(getSemanticLocation(unit.source))
                << "edge-sensitive timing path source no longer resolves";
            invalid = true;
            continue;
          }
          if (existingCaptures.insert(input.getValue()).second)
            unitCaptures[unit.source].push_back(
                {input.getValue().str(), found->second});
          unitReadCaptures[unit.source].insert(input.getValue());
        }
      if (edge)
        for (StringAttr state : {edge.getPending(), edge.getEpoch()}) {
          auto found = descriptors.find(state.getValue());
          if (found == descriptors.end()) {
            emitError(getSemanticLocation(unit.source))
                << "edge-sensitive timing path qualification state no longer "
                   "resolves";
            invalid = true;
            continue;
          }
          if (existingCaptures.insert(state.getValue()).second)
            unitCaptures[unit.source].push_back(
                {state.getValue().str(), found->second});
          unitWrittenCaptures[unit.source].insert(state.getValue());
        }
      for (auto snapshot : rule.getSnapshots().getAsRange<StringAttr>()) {
        auto found = descriptors.find(snapshot.getValue());
        if (found == descriptors.end()) {
          emitError(getSemanticLocation(unit.source))
              << "timing path snapshot no longer resolves";
          invalid = true;
          continue;
        }
        if (existingCaptures.insert(snapshot.getValue()).second)
          unitCaptures[unit.source].push_back(
              {snapshot.getValue().str(), found->second});
      }
      sim::TimingPathConditionAttr pathCondition = rule.getCondition();
      std::optional<uint64_t> conditionNode =
          pathCondition ? pathCondition.getNode() : std::nullopt;
      if (!conditionNode)
        continue;
      auto condition = timingConditions.find(*conditionNode);
      if (condition == timingConditions.end()) {
        emitError(getSemanticLocation(unit.source))
            << "timing path condition evaluator no longer resolves";
        invalid = true;
        continue;
      }
      condition->second->setAttr("talos.timing_path_condition_truth",
                                 builder.getUnitAttr());
      if (!observerLocalCaptures[condition->second].empty() ||
          !observerValueCaptures[condition->second].empty()) {
        emitError(getSemanticLocation(condition->second))
            << "specify path condition cannot capture an automatic local";
        invalid = true;
        continue;
      }
      for (const auto &capture : unitCaptures[condition->second])
        if (existingCaptures.insert(capture.first).second)
          unitCaptures[unit.source].push_back(capture);
    }
  }

  // Computed procedural controls monitor the declared Clause 30 source in
  // their already-outlined event-primary observer. Add monitor state as
  // captures only; snapshot/pending/condition captures are deliberately not
  // observer dependencies, so their writes cannot recursively activate the
  // observer or make condition-only changes look like source events.
  for (PreparedUnit &unit : units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    auto rules = unit.source->getAttrOfType<ArrayAttr>(
        "talos.timing_path_monitor_rules");
    if (!rules)
      continue;
    llvm::StringSet<> existingCaptures;
    for (const auto &capture : unitCaptures[unit.source])
      existingCaptures.insert(capture.first);
    auto addCapture = [&](StringAttr path, bool dependency) {
      auto found = path ? descriptors.find(path.getValue()) : descriptors.end();
      if (!path || found == descriptors.end()) {
        invalid = true;
        return;
      }
      if (existingCaptures.insert(path.getValue()).second)
        unitCaptures[unit.source].push_back(
            {path.getValue().str(), found->second});
      if (dependency)
        unitReadCaptures[unit.source].insert(path.getValue());
      else
        unitWrittenCaptures[unit.source].insert(path.getValue());
    };
    for (auto rule : rules.getAsRange<sim::TimingPathMonitorAttr>()) {
      for (auto [input, snapshot] :
           llvm::zip(rule.getInputs().getAsRange<StringAttr>(),
                     rule.getSnapshots().getAsRange<StringAttr>())) {
        addCapture(input, true);
        addCapture(snapshot, false);
      }
      addCapture(rule.getEdge().getPending(), false);
      addCapture(rule.getEdge().getEpoch(), false);
      sim::TimingPathConditionAttr pathCondition = rule.getCondition();
      std::optional<uint64_t> conditionNode =
          pathCondition ? pathCondition.getNode() : std::nullopt;
      if (!conditionNode)
        continue;
      auto condition = timingConditions.find(*conditionNode);
      if (condition == timingConditions.end()) {
        emitError(getSemanticLocation(unit.source))
            << "derived procedural path condition no longer resolves";
        invalid = true;
        continue;
      }
      condition->second->setAttr("talos.timing_path_condition_truth",
                                 builder.getUnitAttr());
      if (!observerLocalCaptures[condition->second].empty() ||
          !observerValueCaptures[condition->second].empty()) {
        emitError(getSemanticLocation(condition->second))
            << "specify path condition cannot capture an automatic local";
        invalid = true;
        continue;
      }
      for (const auto &capture : unitCaptures[condition->second])
        if (existingCaptures.insert(capture.first).second)
          unitCaptures[unit.source].push_back(capture);
    }
  }
  if (invalid)
    return abort();

  // The capture sets are final from here on.

  for (PreparedUnit &unit : units) {
    if (unit.entryKind != sim::EntryKind::Observer)
      continue;
    SmallVector<Attribute> captures;
    SmallVector<Attribute> dependencies;
    for (auto &capture : unitCaptures[unit.source]) {
      captures.push_back(builder.getStringAttr(capture.first));
      if (unitReadCaptures[unit.source].contains(capture.first))
        dependencies.push_back(builder.getStringAttr(capture.first));
    }
    for (const PreparedLocal &local : observerLocalCaptures[unit.source]) {
      captures.push_back(builder.getStringAttr(local.path));
      if (observerReadLocals[unit.source].contains(local.path))
        dependencies.push_back(builder.getStringAttr(local.path));
    }
    for (const PreparedLocal &value : observerValueCaptures[unit.source])
      captures.push_back(builder.getStringAttr(value.path));
    sim::set<sim::metadata::ObserverCaptures>(unit.source,
                                              builder.getArrayAttr(captures));
    sim::set<sim::metadata::ObserverDependencies>(
        unit.source, builder.getArrayAttr(dependencies));
  }

  // Resolve the condition-node identities only after capture analysis has
  // frozen each outlined evaluator ABI. Copy that immutable ABI into the
  // driver rule so per-unit lowering needs no semantic-tree lookup.
  // Records the outlined evaluator of an `if` path condition.
  auto freezeTimingCondition = [&](PreparedUnit &unit,
                                   sim::TimingPathConditionAttr condition)
      -> FailureOr<sim::TimingPathConditionAttr> {
    if (!condition || !condition.getNode())
      return condition;
    auto found = timingConditions.find(*condition.getNode());
    auto evaluator = found == timingConditions.end()
                         ? FlatSymbolRefAttr{}
                         : sim::get<sim::metadata::Observer>(found->second);
    auto captures =
        found == timingConditions.end()
            ? ArrayAttr{}
            : sim::get<sim::metadata::ObserverCaptures>(found->second);
    if (!evaluator || !captures) {
      emitError(getSemanticLocation(unit.source))
          << "timing path condition has no frozen evaluator ABI";
      return failure();
    }
    return sim::TimingPathConditionAttr::get(
        context, condition.getKind(), condition.getGroup(), condition.getNode(),
        evaluator, captures);
  };
  for (PreparedUnit &unit : units) {
    SmallVector<Attribute> frozen;
    if (auto rules =
            unit.source->getAttrOfType<ArrayAttr>("talos.timing_path_rules")) {
      for (auto rule : rules.getAsRange<sim::TimingPathRuleAttr>()) {
        FailureOr<sim::TimingPathConditionAttr> condition =
            freezeTimingCondition(unit, rule.getCondition());
        if (failed(condition)) {
          invalid = true;
          break;
        }
        frozen.push_back(rule.withCondition(*condition));
      }
      if (!invalid)
        unit.source->setAttr("talos.timing_path_rules",
                             builder.getArrayAttr(frozen));
    }
    frozen.clear();
    if (auto rules = unit.source->getAttrOfType<ArrayAttr>(
            "talos.timing_path_monitor_rules")) {
      for (auto rule : rules.getAsRange<sim::TimingPathMonitorAttr>()) {
        FailureOr<sim::TimingPathConditionAttr> condition =
            freezeTimingCondition(unit, rule.getCondition());
        if (failed(condition)) {
          invalid = true;
          break;
        }
        frozen.push_back(rule.withCondition(*condition));
      }
      if (!invalid)
        unit.source->setAttr("talos.timing_path_monitor_rules",
                             builder.getArrayAttr(frozen));
    }
  }
  if (invalid)
    return abort();

  materializeCodeUnits();
  if (hasFailed())
    return;

  synthesizeCodeUnits();
  if (hasFailed())
    return;

  materializeNetsAndTimers();
  if (hasFailed())
    return;

  fillRootInitializer();
}

} // namespace simlowering

void TalosSimPreparePass::runOnOperation() {
  TalosSimPreparePassOptions options;
  options.optimizeInputNets = optimizeInputNets;
  options.pruneUnusedCoverage = pruneUnusedCoverage;
  options.preserveVPIMethodBindings = preserveVPIMethodBindings;
  options.preserveVPIBoxBindings = preserveVPIBoxBindings;
  options.enableVPITimingWrites = enableVPITimingWrites;
  options.preserveVPIFrames = preserveVPIFrames;
  DesignPreparation preparation(getOperation(), options);
  preparation.run();
  if (preparation.hasFailed())
    signalPassFailure();
}

} // namespace talos
