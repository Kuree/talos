//===- Prepare.cpp - Freeze semantic IR into simulation units -------------===//
//
// The talos-sim-prepare pass flattens design objects into numeric descriptors
// and creates isolated `simulation.func` shells with explicit captures. Shared
// declaration, type, and callable metadata is prepared before per-unit lowering
// runs in parallel.
//
// This file holds the pass, the DesignPreparation constructor, the helpers the
// phase files share, and run(), which calls the phases in order. Each phase
// lives in its own Prepare*.cpp file; PrepareDesign.h lists them.
//
//===----------------------------------------------------------------------===//

#include "Detail.h"
#include "PrepareDeclarations.h"
#include "PrepareDesign.h"
#include "talos/Dialect/SAIF/SAIFOps.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"

#include "llvm/ADT/STLExtras.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPREPAREPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

using namespace talos::simlowering;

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

void DesignPreparation::run() {
  inventorySemanticDesign();
  if (hasFailed())
    return;

  indexSemanticDesign();
  if (hasFailed())
    return;

  buildDesignShell();
  if (hasFailed())
    return;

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

  computeCaptureSets();
  if (hasFailed())
    return;

  freezeFinalCaptures();
  if (hasFailed())
    return;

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
