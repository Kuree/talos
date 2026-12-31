//===- Prepare.cpp - Freeze semantic IR into simulation units -------------===//
//
// The talos-sim-prepare pipeline runs talos-sim-prepare-inventory
// (PrepareInventory.cpp), then talos-sim-prepare-design, which flattens design
// objects into numeric descriptors and creates isolated `simulation.func`
// shells with explicit captures. Shared declaration, type, and callable
// metadata is prepared before per-unit lowering runs in parallel.
//
// This file holds talos-sim-prepare-design, the pipeline, the
// DesignPreparation constructor, the helpers the phase files share, and run(),
// which calls the phases in order. Each phase lives in its own Prepare*.cpp
// file; PrepareDesign.h lists them.
//
//===----------------------------------------------------------------------===//

#include "Detail.h"
#include "PrepareDeclarations.h"
#include "PrepareDesign.h"
#include "PrepareRandomTemplates.h"
#include "talos/Dialect/SAIF/SAIFOps.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationVPI.h"

#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Runtime/StableHash.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Pass/PassOptions.h"
#include "mlir/Pass/PassRegistry.h"

#include "llvm/ADT/STLExtras.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMPREPAREDESIGNPASS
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

class TalosSimPrepareDesignPass
    : public impl::TalosSimPrepareDesignPassBase<TalosSimPrepareDesignPass> {
public:
  using Base = impl::TalosSimPrepareDesignPassBase<TalosSimPrepareDesignPass>;
  using Base::Base;

  void runOnOperation() override;
};

/// The options of the talos-sim-prepare pipeline: those of its two passes.
struct TalosSimPreparePipelineOptions
    : PassPipelineOptions<TalosSimPreparePipelineOptions> {
  Option<bool> optimizePartialOutputs{
      *this, "optimize-partial-outputs",
      llvm::cl::desc(
          "Use local copies for outputs written in loops or across padding"),
      llvm::cl::init(true)};
  Option<bool> optimizeInputNets{
      *this, "optimize-input-nets",
      llvm::cl::desc("Use value storage for private single-driver input wires"),
      llvm::cl::init(false)};
  Option<bool> pruneUnusedCoverage{
      *this, "prune-unused-coverage",
      llvm::cl::desc("Delete unreferenced embedded covergroups and their "
                     "handles"),
      llvm::cl::init(true)};
  Option<bool> preserveVPIMethodBindings{
      *this, "preserve-vpi-method-bindings",
      llvm::cl::desc(
          "Retain executable class method bindings for VPI reflection"),
      llvm::cl::init(true)};
  Option<bool> preserveVPIBoxBindings{
      *this, "preserve-vpi-box-bindings",
      llvm::cl::desc("Retain exact untyped mailbox value type bindings for VPI "
                     "reflection"),
      llvm::cl::init(true)};
  Option<bool> enableVPITimingWrites{
      *this, "enable-vpi-timing-writes",
      llvm::cl::desc("Read eligible timing limits at event evaluation"),
      llvm::cl::init(false)};
  Option<bool> preserveVPIFrames{
      *this, "preserve-vpi-frames",
      llvm::cl::desc("Preserve exact procedural frame activations and "
                     "statement checkpoints"),
      llvm::cl::init(false)};
};

} // namespace

namespace simlowering {

DesignPreparation::DesignPreparation(
    ModuleOp module, const TalosSimPrepareDesignPassOptions &options)
    : module(module), optimizePartialOutputs(options.optimizePartialOutputs),
      optimizeInputNets(options.optimizeInputNets),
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

  // Each interface instance has its own class types and methods (25.9).
  // Bind the calls before recording procedural call sites so the alternatives
  // have distinct declarations.
  SmallVector<semantic::SVCallExpressionOp> semanticCalls;
  semanticRoot->walk([&](semantic::SVCallExpressionOp call) {
    semanticCalls.push_back(call);
  });
  if (failed(bindInterfaceObjectCalls(semanticCalls)))
    return abort();

  // A static property accessed through a virtual interface can designate
  // different storage in each instance. Build templates from the bound
  // expressions so they cannot capture the prototype's storage (25.9).
  if (failed(materializeRandomConstraintTemplates(
          design, classes, semanticSymbols, descriptors)))
    return abort();

  inventoryCodeUnits();
  if (hasFailed())
    return;

  freezeRandomization(semanticCalls);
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

void TalosSimPrepareDesignPass::runOnOperation() {
  TalosSimPrepareDesignPassOptions options;
  options.optimizePartialOutputs = optimizePartialOutputs;
  options.optimizeInputNets = optimizeInputNets;
  options.preserveVPIMethodBindings = preserveVPIMethodBindings;
  options.preserveVPIBoxBindings = preserveVPIBoxBindings;
  options.enableVPITimingWrites = enableVPITimingWrites;
  options.preserveVPIFrames = preserveVPIFrames;
  DesignPreparation preparation(getOperation(), options);
  preparation.run();
  if (preparation.hasFailed())
    signalPassFailure();
}

void registerTalosSimPreparePipeline() {
  PassPipelineRegistration<TalosSimPreparePipelineOptions>(
      "talos-sim-prepare",
      "Resolve and freeze semantic IR into isolated simulation units: "
      "talos-sim-prepare-inventory, then talos-sim-prepare-design",
      [](OpPassManager &manager,
         const TalosSimPreparePipelineOptions &options) {
        TalosSimPrepareInventoryPassOptions inventory;
        inventory.pruneUnusedCoverage = options.pruneUnusedCoverage;
        inventory.preserveVPIMethodBindings = options.preserveVPIMethodBindings;
        TalosSimPrepareDesignPassOptions design;
        design.optimizePartialOutputs = options.optimizePartialOutputs;
        design.optimizeInputNets = options.optimizeInputNets;
        design.preserveVPIMethodBindings = options.preserveVPIMethodBindings;
        design.preserveVPIBoxBindings = options.preserveVPIBoxBindings;
        design.enableVPITimingWrites = options.enableVPITimingWrites;
        design.preserveVPIFrames = options.preserveVPIFrames;
        manager.addPass(createTalosSimPrepareInventoryPass(inventory));
        manager.addPass(createTalosSimPrepareDesignPass(design));
      });
}

} // namespace talos
