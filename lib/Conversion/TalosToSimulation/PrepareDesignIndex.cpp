//===- PrepareDesignIndex.cpp - Index the semantic design -----------------===//
//
// Indexes the semantic design for talos-sim-prepare-design's later phases, in
// one walk, and computes the design precision. Also holds the set-aside helpers
// it shares with talos-sim-prepare-inventory.
//
//===----------------------------------------------------------------------===//

#include "PrepareDesign.h"

#include "Detail.h"
#include "PrepareTopology.h"
#include "talos/Dialect/Coverage/CoverageDialect.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Visitors.h"

#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallVector.h"

#include <algorithm>
#include <limits>
#include <optional>

using namespace mlir;

namespace talos::simlowering {

namespace {

/// Whether `op`, which is not a compile-time-only instance member, is a source
/// unit: a code unit, or a declaration whose initializer or event becomes one.
/// `nestedInCodeUnit` tells whether an operation above `op` is a code unit.
bool isSourceUnit(Operation *op, bool nestedInCodeUnit) {
  if (auto subroutine = dyn_cast<semantic::SVSubroutineSymbolOp>(op);
      subroutine && subroutine.getIsBuiltin().value_or(false))
    return false;
  auto property = dyn_cast<semantic::SVClassPropertySymbolOp>(op);
  bool staticInitializer =
      property &&
      property.getLifetime() == semantic::SVVariableLifetime::Static &&
      !getChildren(property).empty();
  auto variable = dyn_cast<semantic::SVVariableSymbolOp>(op);
  bool mergedFormal = variable && getMergedFormalVariable(variable);
  bool initializedStaticLocal =
      variable && !mergedFormal &&
      variable.getLifetime() == semantic::SVVariableLifetime::Static &&
      nestedInCodeUnit && !getChildren(variable).empty();
  bool designInitializer = variable && !nestedInCodeUnit &&
                           !isAutomaticLocalSymbol(variable) &&
                           !getChildren(variable).empty();
  auto net = dyn_cast<semantic::SVNetSymbolOp>(op);
  bool netInitializer = net && !getNetInitializerExpressions(net).empty();
  return isCodeUnit(op) ||
         (isa<semantic::SVSystemTimingCheckSymbolOp>(op) &&
          sim::has<sim::metadata::BasicTimingCheck>(op)) ||
         staticInitializer || initializedStaticLocal || designInitializer ||
         netInitializer || sim::has<sim::metadata::SequenceEndpointEvent>(op) ||
         (isa<semantic::SVClockingBlockSymbolOp>(op) &&
          (op->hasAttr(clockingEventMonitorRequiredAttrName) ||
           op->hasAttr(clockingEventListAttrName)));
}

/// Whether `call` calls a pre_randomize() or post_randomize().
bool namesRandomizeHook(semantic::SVCallExpressionOp call) {
  return !call.getIsSystemCall() && (call.getCalleeName() == "pre_randomize" ||
                                     call.getCalleeName() == "post_randomize");
}

} // namespace

/// IEEE 1800-2023 18.6.2: the pre_randomize() of a derived class that declares
/// none calls super.pre_randomize(), and so does post_randomize(). A call of
/// such a built-in method thus calls the nearest declared one of a base class.
/// Without one it does nothing.
void DesignPreparation::resolveBuiltinRandomizeHook(
    semantic::SVCallExpressionOp call) {
  auto resolve = [&](SymbolRefAttr reference) -> Operation * {
    return reference ? semanticSymbols.lookup(reference.getLeafReference())
                     : nullptr;
  };
  auto builtin = dyn_cast_or_null<semantic::SVSubroutineSymbolOp>(
      resolve(call.getReferencedSymbolAttr()));
  semantic::SVClassTypeOp owner =
      builtin && builtin.getIsBuiltin().value_or(false)
          ? getOwningClass(builtin)
          : semantic::SVClassTypeOp{};
  // The built-in methods of an interface class are virtual (8.26.9).
  if (!owner || owner.getIsInterface())
    return;
  llvm::SmallPtrSet<Operation *, 8> visited;
  while (owner && visited.insert(owner).second) {
    for (Operation *member : getChildren(owner)) {
      semantic::SVSubroutineSymbolOp method = getClassMethod(member);
      if (!method || method.getIsBuiltin().value_or(false) ||
          method.getName() != builtin.getName())
        continue;
      call.setReferencedSymbolAttr(
          FlatSymbolRefAttr::get(context, method.getSymName()));
      call.setReferencedPath(getHierarchyName(method));
      return;
    }
    std::optional<Type> base = owner.getBaseClass();
    auto handle = base ? dyn_cast<semantic::ClassHandleType>(*base)
                       : semantic::ClassHandleType{};
    owner = handle ? dyn_cast_or_null<semantic::SVClassTypeOp>(
                         resolve(handle.getClassName()))
                   : semantic::SVClassTypeOp{};
  }
  sim::mark<sim::metadata::EmptyRandomizeHook>(call);
}

void setAsideAssertionBodies(ModuleOp module, Block &into) {
  for (auto body :
       llvm::make_early_inc_range(module.getOps<semantic::SVAssertionBodyOp>()))
    body->moveBefore(&into, into.end());
}

LogicalResult
setAsidePrimitiveDelays(ArrayRef<std::pair<Operation *, Operation *>> delays,
                        Block &into) {
  llvm::SmallPtrSet<Operation *, 8> owners;
  for (auto [owner, delay] : delays) {
    if (!isa_and_nonnull<semantic::SVPrimitiveInstanceSymbolOp,
                         semantic::SVInstanceArraySymbolOp>(owner) ||
        !isa<semantic::SVDelayControlOp, semantic::SVDelay3ControlOp>(delay) ||
        !owners.insert(owner).second)
      return delay->emitOpError("requires one exact primitive delay owner");
    delay->remove();
    into.push_back(delay);
  }
  return success();
}

void DesignPreparation::indexSemanticDesign() {
  setAsideAssertionBodies(module, assertionMetadata);

  // One walk builds every index. Work done before an operation's regions sees
  // the operations in pre-order, work done after them in post-order, so each
  // index keeps the order a walk of its own would give it.
  struct Enclosing {
    // isCompileTimeOnlyInstanceMember of the operation, whether it or an
    // operation above it is a code unit, and whether it or an operation above
    // it is a covergroup component copied from a base. Kept here so that no
    // operation climbs its parents.
    bool compileTimeOnly = false;
    bool inCodeUnit = false;
    bool inInheritedCopy = false;
  };
  SmallVector<Enclosing, 32> enclosing{Enclosing{}};
  SmallVector<semantic::SVRootSymbolOp, 1> roots;
  // The root while the walk is inside it.
  Operation *insideRoot = nullptr;
  SmallVector<semantic::SVClassTypeOp> classTypes;
  // The instances and covergroups, whose time scales count as well.
  SmallVector<Operation *> timedScopes;
  SmallVector<semantic::SVCallExpressionOp> randomizeHookCalls;
  module->walk([&](Operation *op, const WalkStage &stage) {
    if (stage.isBeforeAllRegions()) {
      Enclosing parent = enclosing.back();
      bool compileTimeOnly =
          getCompileTimeOnlyDecision(op).value_or(parent.compileTimeOnly);
      if (auto root = dyn_cast<semantic::SVRootSymbolOp>(op)) {
        roots.push_back(root);
        insideRoot = root;
      }
      if (insideRoot) {
        if (auto call = dyn_cast<semantic::SVCallExpressionOp>(op);
            call && namesRandomizeHook(call))
          randomizeHookCalls.push_back(call);
        hasTimingChecks |= isa<semantic::SVSystemTimingCheckSymbolOp>(op);
        hasTimingPaths |= isa<semantic::SVTimingPathSymbolOp>(op) ||
                          (isa<semantic::SVPortConnectionOp>(op) &&
                           op->hasAttr("sdf_interconnect"));
        // talos-sim-prepare-inventory marks the processes it adds for each use
        // of the sequence method matched, and the drivers it adds for explicit
        // delayed signals.
        if (isa<semantic::SVProceduralBlockSymbolOp>(op)) {
          if (auto tracker = sim::get<sim::metadata::MatchedTracker>(op))
            matchedTrackers = std::max(
                matchedTrackers, static_cast<unsigned>(tracker.getInt() + 1));
        } else if (isa<semantic::SVContinuousAssignSymbolOp>(op)) {
          if (auto source = sim::get<sim::metadata::DelayedSignalSource>(op))
            explicitDelayedSources.insert(source.getValue());
        }
        if (!compileTimeOnly) {
          if (isa<semantic::SVInstanceBodySymbolOp,
                  semantic::SVCovergroupTypeOp>(op))
            timedScopes.push_back(op);
          if (isSourceUnit(op, parent.inCodeUnit))
            sourceUnits.push_back(op);
        }
      }
      // talos-sim-prepare-inventory puts each copy directly in the derived
      // covergroup or its body.
      bool copied = parent.inInheritedCopy ||
                    (isa_and_present<semantic::SVCovergroupTypeOp,
                                     semantic::SVCovergroupBodySymbolOp>(
                         op->getParentOp()) &&
                     cov::has<cov::InheritedCopy>(op));
      enclosing.push_back(
          {compileTimeOnly, parent.inCodeUnit || isCodeUnit(op), copied});
    }
    if (stage.isAfterAllRegions()) {
      bool copied = enclosing.pop_back_val().inInheritedCopy;
      if (insideRoot)
        if (auto enumeration = dyn_cast<semantic::SVEnumTypeOp>(op))
          enumDeclarations.try_emplace(enumeration.getSemanticType(),
                                       enumeration);
      if (auto classType = dyn_cast<semantic::SVClassTypeOp>(op))
        classTypes.push_back(classType);
      // The symbols of a copied component keep its base's names, which name
      // the base's components (IEEE 1800-2023 19.4.1).
      if (!copied)
        if (auto name =
                op->getAttrOfType<StringAttr>(SymbolTable::getSymbolAttrName()))
          semanticSymbols.try_emplace(name.getValue(), op);
      if (insideRoot && op->hasAttr("vpi_primitive_authored_delay"))
        primitiveAuthoredDelays.emplace_back(op->getParentOp(), op);
      if (op == insideRoot)
        insideRoot = nullptr;
    }
  });
  if (roots.size() != 1) {
    module.emitError("requires exactly one elaborated semantic root");
    signalPassFailure();
    return;
  }
  semanticRoot = roots.front();
  for (semantic::SVCallExpressionOp call : randomizeHookCalls)
    resolveBuiltinRandomizeHook(call);
  if (!primitiveAuthoredDelays.empty()) {
    delayExpressions = std::make_unique<Block>();
    if (failed(setAsidePrimitiveDelays(primitiveAuthoredDelays,
                                       *delayExpressions))) {
      signalPassFailure();
      return;
    }
  }
  semanticTypeScope.reset();
  semanticTypes.reset();
  semanticTypes.emplace(module, classTypes);
  semanticTypeScope.emplace(*semanticTypes);
  if (semanticTypes->hasFailed()) {
    signalPassFailure();
    return;
  }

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
  for (Operation *scope : timedScopes)
    accumulateTimeScale(scope, "simulation scope");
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
}

} // namespace talos::simlowering
