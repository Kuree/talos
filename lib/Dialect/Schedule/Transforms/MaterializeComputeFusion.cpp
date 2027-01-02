//===- MaterializeComputeFusion.cpp - Fuse static process bodies ----------===//

#include "ComputeFusion.h"
#include "mlir/Dialect/UB/IR/UBOps.h"
#include "mlir/Pass/PassManager.h"
#include "mlir/Transforms/CSE.h"
#include "mlir/Transforms/DialectConversion.h"
#include "mlir/Transforms/GreedyPatternRewriteDriver.h"
#include "mlir/Transforms/Passes.h"
#include "talos/Analysis/ActivationControlFlow.h"
#include "talos/Analysis/ActivationPhaseAnalysis.h"
#include "talos/Analysis/BoundedLoopAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/LocalStorageAnalysis.h"
#include "talos/Analysis/NBAInfluenceAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Analysis/OverlapIndex.h"
#include "talos/Analysis/SSAValueAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Analysis/ThreadObservationAnalysis.h"
#include "talos/Conversion/SimulationToSchedule/ComputeGraph.h"
#include "talos/Conversion/SimulationToSchedule/Utils.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Dialect/Simulation/Transforms/SourceMemoryForwarding.h"

#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/SimulationVPIAnalysis.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/ElementWatchTable.h"
#include "talos/Dialect/Simulation/SimulationArrayCompare.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Transforms/GreedyRewrite.h"
#include "talos/Transforms/Passes.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/DataLayoutInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Transforms/RegionUtils.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/DepthFirstIterator.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallPtrSet.h"
#include "llvm/ADT/SmallString.h"
#include "llvm/Support/raw_ostream.h"

#include <atomic>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMMATERIALIZECOMPUTEFUSIONPASS
#define GEN_PASS_DEF_LOCALIZEPRIVATEEVALSTORAGEPASS
#define GEN_PASS_DEF_PROMOTEEVALSTORAGEPASS
#define GEN_PASS_DEF_DESTRUCTUREEVALFIELDSPASS
#define GEN_PASS_DEF_PROMOTEEVALFUNCTIONPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"

namespace {

// The comparison belongs to the watched range, including when a fused
// activation or a deferred rearm takes its own snapshot (7.3.1, 9.4.2).
static int32_t changeComparison(Operation *wait, unsigned index) {
  if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait))
    return any.getEdges()[index];
  return static_cast<int32_t>(sim::EdgeKind::Change);
}

static Value compareAsRead(OpBuilder &builder, Location loc, Value value,
                           int32_t comparison) {
  if (value && comparison == sim::changeToBits &&
      isa<sim::LogicType>(value.getType())) {
    Type bits = builder.getIntegerType(*sim::getPackedWidth(value.getType()));
    return sim::SimLogicToBitsOp::create(builder, loc, bits, value);
  }
  return value;
}

/// Splice one activation unit after `tail`, inserting new blocks before
/// `before`, and return the block where the next unit continues. A region unit
/// clones its entry branch, its inner blocks and a fresh join block carrying
/// the region's results. Inner blocks need not be in dominance order: operands
/// are remapped once every block of the unit has been cloned.
Block *emitActivationNode(OpBuilder &builder, Block *before, Block *tail,
                          const analysis::ActivationRegionAnalysis::Node &node,
                          IRMapping &mapping,
                          llvm::function_ref<void(Operation *)> cloned) {
  builder.setInsertionPointToEnd(tail);
  if (!node.isRegion()) {
    cloned(builder.clone(*node.operation, mapping));
    return tail;
  }
  Region &region = *tail->getParent();
  auto addBlock = [&](Block *source) {
    auto *copy = new Block;
    region.getBlocks().insert(before->getIterator(), copy);
    mapping.map(source, copy);
    for (BlockArgument argument : source->getArguments())
      mapping.map(argument,
                  copy->addArgument(argument.getType(), argument.getLoc()));
    return copy;
  };
  for (Block *block : node.blocks)
    addBlock(block);
  Block *join = addBlock(node.join);
  SmallVector<Operation *> copies{builder.clone(*node.operation, mapping)};
  for (Block *block : node.blocks) {
    builder.setInsertionPointToEnd(mapping.lookup(block));
    for (Operation &op : *block)
      copies.push_back(builder.clone(op, mapping));
  }
  for (Operation *copy : copies) {
    copy->walk([&](Operation *nested) {
      for (OpOperand &operand : nested->getOpOperands())
        operand.set(mapping.lookupOrDefault(operand.get()));
    });
    cloned(copy);
  }
  return join;
}

/// Splice one data-dependence slice after `tail`: a clone of the complete
/// activation CFG that keeps only the slice's design stores, entered from
/// `tail` and leaving through a fresh block that is returned. Loops stay loops.
/// The computation feeding dropped stores is dead and left to kernel
/// simplification; every slice recomputes its own values from current state.
Block *emitActivationSlice(OpBuilder &builder, Block *before, Block *tail,
                           const analysis::ActivationSlice &slice,
                           IRMapping mapping,
                           llvm::function_ref<void(Operation *)> cloned) {
  auto reduced = analysis::cloneActivationSlice(slice);
  // The planner and materializer use the same reduction on immutable views.
  if (!reduced)
    return nullptr;
  sim::SimFuncOp source = slice.activation->getActivationFunction();
  sim::SimFuncOp view = reduced.get();
  for (auto [original, argument] :
       llvm::zip_equal(source.getArguments(), view.getArguments()))
    mapping.map(argument, mapping.lookup(original));
  Region &region = *tail->getParent();
  Block *entry = &view.getBody().front();
  for (Block &block : view.getBody()) {
    if (&block == entry)
      continue;
    auto *copy = new Block;
    region.getBlocks().insert(before->getIterator(), copy);
    mapping.map(&block, copy);
    for (BlockArgument argument : block.getArguments())
      mapping.map(argument,
                  copy->addArgument(argument.getType(), argument.getLoc()));
  }
  auto *join = new Block;
  region.getBlocks().insert(before->getIterator(), join);
  SmallVector<Operation *> copies;
  for (Block &block : view.getBody()) {
    builder.setInsertionPointToEnd(&block == entry ? tail
                                                   : mapping.lookup(&block));
    for (Operation &op : block) {
      if (isa<sim::SimReturnOp>(op))
        copies.push_back(cf::BranchOp::create(builder, op.getLoc(), join));
      else
        copies.push_back(builder.clone(op, mapping));
    }
  }
  for (Operation *copy : copies) {
    copy->walk([&](Operation *nested) {
      for (OpOperand &operand : nested->getOpOperands())
        operand.set(mapping.lookupOrDefault(operand.get()));
    });
    cloned(copy);
  }
  return join;
}

// Watch snapshots and driver values may be either value domain. A two-state
// packed value has no unknown plane and must use integer comparison after
// flattening; the four-state comparison retains X/Z equality semantics.
static Value createPackedCaseComparison(OpBuilder &builder, Location location,
                                        sim::CompareKind kind, Value lhs,
                                        Value rhs) {
  Type scalarType = sim::getPackedScalarType(lhs.getType());
  if (isa<IntegerType>(scalarType)) {
    if (lhs.getType() != scalarType) {
      lhs = sim::SimPackedFlattenOp::create(builder, location, scalarType, lhs);
      rhs = sim::SimPackedFlattenOp::create(builder, location, scalarType, rhs);
    }
    return arith::CmpIOp::create(builder, location,
                                 kind == sim::CompareKind::CaseEq
                                     ? arith::CmpIPredicate::eq
                                     : arith::CmpIPredicate::ne,
                                 lhs, rhs);
  }
  return sim::SimLogicCompareOp::create(builder, location, builder.getI1Type(),
                                        kind, lhs, rhs);
}

// Find the connections that must run before the first always_comb or
// always_latch activation (4.7, 4.9.1, 9.2.2.2, 9.2.2.3). A procedure may
// save a value now and use it in a later time slot. Count every read.
static std::optional<DenseSet<StringAttr>>
getStartupCopies(sim::SimDesignOp design,
                 const analysis::HandleDataflowAnalysis &handles) {
  using Effect = schedule::ComputeEffectKind;
  if (!analysis::SimulationVPIAnalysis::compute(design)
           .preservesStaticDependencies())
    return std::nullopt;
  for (Operation &op : design.getBody().front())
    if (sim::hasTransitionObservers(&op))
      return std::nullopt;

  analysis::ActivationPhaseAnalysis phases(design, handles);
  if (!phases.isValid())
    return std::nullopt;
  analysis::Ranges reads;
  DenseMap<StringAttr, analysis::Ranges> inputs;
  DenseMap<uint64_t, analysis::OverlapIndex<StringAttr>> connections;
  for (auto &[block, info] : phases.getBlockInfos()) {
    if (!phases.getPhases(block).zero)
      continue;
    auto function = cast<sim::SimFuncOp>(block->getParentOp());
    auto kind = analysis::getStartupKind(function);
    // Functions and observers contribute their effects at the call site.
    if (kind == sim::EntryKind::Function || kind == sim::EntryKind::Observer ||
        kind == sim::EntryKind::AlwaysComb ||
        kind == sim::EntryKind::AlwaysLatch ||
        schedule::has<schedule::Field::ClockedAfterTimeZero>(function))
      continue;
    if (!info.hasEffects) {
      if (analysis::isObserverCaptureBridge(*block))
        continue;
      return std::nullopt;
    }
    StringAttr name = function.getSymNameAttr();
    bool connection = analysis::isConnection(kind);
    auto effects = phases.getFragmentEffects(block);
    for (auto effect : effects.getAsRange<schedule::ComputeEffectAttr>()) {
      // A signal watch sees the change made by the kernel. Indices,
      // expressions and iff conditions have their own reads (9.4.2).
      auto access = effect.getEffect();
      if (access == Effect::Watch || access == Effect::Trigger ||
          (!connection && access != Effect::Read))
        continue;
      auto roots = phases.getEffectRoots(name, effect);
      if (!roots)
        return std::nullopt;
      // A formal can refer to a slice, and a fixed bit can follow a
      // moving part-select (13.5.2, 11.5.1).
      uint64_t low = effect.getLow(), width = effect.getWidth();
      if (!width || effect.getDynamic() ||
          effect.getTarget() == schedule::ComputeTargetKind::Formal) {
        low = 0;
        width = UINT64_MAX;
      }
      for (uint64_t root : *roots)
        if (access == Effect::Read)
          (connection ? inputs[name] : reads).push_back({root, low, width});
        else
          connections[root].add(low, width, name);
    }
  }

  // Follow reads back through connections, also across kernel boundaries.
  // Visit each connection once, even in a loop.
  for (auto &[root, index] : connections)
    index.finish();
  DenseSet<StringAttr> copies;
  while (!reads.empty()) {
    auto read = reads.pop_back_val();
    auto found = connections.find(read.root);
    if (found != connections.end())
      found->second.take(read.low, read.width,
                         [&](uint64_t, uint64_t, StringAttr name) {
                           if (copies.insert(name).second)
                             llvm::append_range(reads, inputs[name]);
                         });
  }
  return copies;
}

// Frozen graph membership and source identities are shared by all cohorts.
// Coverage links are mutable: move their index entries when an actor is fused.
struct FusionInputIndex {
  bool hasHandles;
  std::optional<DenseSet<StringAttr>> startupCopies;

  FusionInputIndex(sim::SimDesignOp design, schedule::ComputeGraphAttr graph,
                   const analysis::HandleDataflowAnalysis &handles,
                   bool foreignControl)
      : hasHandles(analysis::hasHandleStorage(design)) {
    for (auto [index, attribute] : llvm::enumerate(graph.getNodes())) {
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
      if (!fragment)
        continue;
      fragments[fragment.getFunction().getAttr()].push_back(index);
      // A branch can choose between two named events even when neither
      // event needs a variable to hold its identity (15.5.2).
      if (!hasHandles)
        for (auto effect :
             fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>())
          if (effect.getResource() == schedule::ComputeResourceKind::Event ||
              effect.getResource() == schedule::ComputeResourceKind::Object) {
            hasHandles = true;
            break;
          }
    }
    if (hasHandles && !foreignControl)
      startupCopies = getStartupCopies(design, handles);
    for (Attribute attribute : graph.getEdges()) {
      auto edge = cast<schedule::ComputeEdgeAttr>(attribute);
      outgoingEdges[edge.getSource()].push_back(edge);
    }
    for (Operation &operation : design.getBody().front()) {
      if (auto keepalive = dyn_cast<sim::SimCoverageKeepaliveOp>(operation))
        keepalives[keepalive.getFunctionAttr().getAttr()].push_back(keepalive);
      if (auto function = dyn_cast<sim::SimFuncOp>(operation)) {
        if (auto body =
                ::talos::schedule::get<::talos::schedule::Field::EvalBody>(
                    function))
          sourceCodeUnits.try_emplace(body.getAttr(),
                                      function.getCodeUnitIdAttr());
        if (::talos::schedule::has<
                ::talos::schedule::Field::OutlinedPrimitiveMember>(function))
          if (auto fingerprint = ::talos::schedule::get<
                  ::talos::schedule::Field::OutlinedPrimitiveFingerprint>(
                  function))
            primitiveHelpers.try_emplace(
                std::make_pair(fingerprint, function.getFunctionType()),
                function);
      }
    }
  }

  ArrayRef<schedule::ComputeEdgeAttr> edgesFrom(uint32_t fragment) const {
    auto found = outgoingEdges.find(fragment);
    return found == outgoingEdges.end() ? ArrayRef<schedule::ComputeEdgeAttr>{}
                                       : found->second;
  }

  void retargetCoverageKeepalives(sim::SimFuncOp source,
                                  sim::SimFuncOp replacement) {
    auto found = keepalives.find(source.getSymNameAttr());
    if (found == keepalives.end())
      return;
    auto links = std::move(found->second);
    keepalives.erase(found);
    for (auto keepalive : links)
      keepalive.setFunctionAttr(
          FlatSymbolRefAttr::get(replacement.getSymNameAttr()));
    llvm::append_range(keepalives[replacement.getSymNameAttr()], links);
  }

  DenseMap<StringAttr, SmallVector<uint32_t>> fragments;
  DenseMap<uint32_t, SmallVector<schedule::ComputeEdgeAttr>> outgoingEdges;
  DenseMap<StringAttr, IntegerAttr> sourceCodeUnits;
  DenseMap<std::pair<StringAttr, FunctionType>, sim::SimFuncOp>
      primitiveHelpers;
  DenseMap<StringAttr, SmallVector<sim::SimCoverageKeepaliveOp>> keepalives;
};

constexpr auto evalOriginNBASiteAttr =
    ::talos::schedule::Field::EvalOriginNbaSite;
static void preserveEvalNBASiteOrigins(sim::SimFuncOp body) {
  body.walk([&](sim::SimNBAEnqueueOp enqueue) {
    if (::talos::schedule::has<evalOriginNBASiteAttr>(enqueue))
      return;
    schedule::NBASiteAttr site = schedule::getNBASite(enqueue);
    if (site)
      ::talos::schedule::set<evalOriginNBASiteAttr>(
          enqueue, IntegerAttr::get(IntegerType::get(body.getContext(), 64),
                                    site.getId()));
  });
}

bool useEvalBodyFusion(sim::SimDesignOp design) {
  ModuleOp module = design->getParentOfType<ModuleOp>();
  auto scheduler =
      ::talos::schedule::get<::talos::schedule::Field::NativeScheduler>(module);
  if (!scheduler)
    return false;
  bool autoRequested = ::talos::schedule::has<
      ::talos::schedule::Field::NativeSchedulerAutoRequested>(module);
  if (scheduler.getValue() == schedule::NativeSchedulerMode::Eval &&
      !autoRequested)
    return true;
  if (scheduler.getValue() != schedule::NativeSchedulerMode::Auto &&
      !(scheduler.getValue() == schedule::NativeSchedulerMode::Eval &&
        autoRequested))
    return false;

  // The driver temporarily represents Auto as Eval + auto_requested so this
  // early pipeline can prepare direct bodies before backend selection. Both
  // representations must restrict that work to designs already certified as
  // fully closed and cost-effective, so dynamic/UVM-heavy models do not pay
  // the code-size and cloning cost of an unusable evaluator.
  return analysis::NativeAOTAnalysis::choosesCostEffectivePlan(module);
}

bool isPrimitiveContinuousFusion(SymbolTable &symbols,
                                 schedule::ComputeFusionAttr fusion,
                                 schedule::ComputeGraphAttr graph) {
  if (!fusion || !graph || fusion.getFragments().empty())
    return false;
  for (int64_t member : fusion.getFragments().asArrayRef()) {
    if (member < 0 || static_cast<uint64_t>(member) >= graph.getNodes().size())
      return false;
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
        graph.getNodes()[static_cast<size_t>(member)]);
    sim::SimFuncOp function =
        fragment
            ? symbols.lookup<sim::SimFuncOp>(fragment.getFunction().getValue())
            : sim::SimFuncOp{};
    if (!function || function.getEntryKind() != sim::EntryKind::Continuous ||
        !::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
            function))
      return false;
  }
  return true;
}

class TalosSimMaterializeComputeFusionPass final
    : public impl::TalosSimMaterializeComputeFusionPassBase<
          TalosSimMaterializeComputeFusionPass> {
public:
  using Base = impl::TalosSimMaterializeComputeFusionPassBase<
      TalosSimMaterializeComputeFusionPass>;
  using Base::Base;
  TalosSimMaterializeComputeFusionPass(
      const TalosSimMaterializeComputeFusionPass &other)
      : Base(other), kernelSimplification(other.kernelSimplification) {}

  void runOnOperation() override;
  static OpPassManager buildKernelSimplification() {
    OpPassManager pipeline(sim::SimFuncOp::getOperationName());
    // Keep storage identities until native scheduling has consumed them.
    // Identical-block merging, which this pass leaves out, can join different
    // reference/net handles and turn their stores into unknown writes,
    // revoking model-wide proofs. LLVM can merge the concrete native blocks
    // after scheduling is frozen.
    pipeline.addPass(createTalosCanonicalizePass(
        TalosCanonicalizePassOptions{/*topDown=*/false}));
    pipeline.addPass(createCSEPass());
    // Disposable activation slices may already contain joined handles.
    // Restore each executed access's concrete root without moving the access
    // across other effects (IEEE 1800-2023 4.6(a)). Do this last so cleanup
    // cannot turn the exposed stores back into a mixed reference again.
    pipeline.addPass(createSpecializeReferenceJoinsPass());
    pipeline.addPass(createLowerConditionalReferenceAccessesPass());
    return pipeline;
  }
  LogicalResult initialize(MLIRContext *) override {
    kernelSimplification = buildKernelSimplification();
    return success();
  }
  void getDependentDialects(DialectRegistry &registry) const override {
    Base::getDependentDialects(registry);
    buildKernelSimplification().getDependentDialects(registry);
  }

private:
  OpPassManager kernelSimplification;
  Statistic materializedFusions{this, "materialized-fusions",
                                "verified process-body fusions materialized"};
  Statistic rejectedFusions{
      this, "rejected-fusions",
      "planned fusions rejected by executable-structure validation"};
  Statistic eliminatedTerminationPolls{
      this, "eliminated-termination-polls",
      "redundant post-inline termination polls removed from fused bodies"};
  Statistic ifConvertedNBAs{
      this, "if-converted-nbas",
      "conditional last-write NBA diamonds converted to selects"};
  Statistic sharedStableConditions{
      this, "shared-stable-conditions",
      "equivalent stable branch conditions shared across fused actors"};
  Statistic promotedPrivateStores{
      this, "promoted-private-stores",
      "private static temporary loads forwarded from fused-activation SSA"};
};

struct BodyFusionCandidate {
  sim::SimFuncOp function;
  uint64_t instanceScope = 0;
  sim::SimSpawnOp spawn;
  Block *wait = nullptr;
  Block *body = nullptr;
  uint32_t resumeTarget = UINT32_MAX;
  uint32_t resumeOrder = UINT32_MAX;
  uint32_t entryOrder = UINT32_MAX;
  SmallVector<Operation *> entryPreamble;
  SmallVector<Block *> bodyBlocks;
  SmallVector<unsigned> fusedArguments;
  SmallVector<Value> threadedEntryValues;
};

class CodeUnitIndex {
public:
  explicit CodeUnitIndex(sim::SimDesignOp design) {
    for (auto declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
      scopes.try_emplace(declaration.getId(), declaration.getScopeId());
  }

  std::optional<uint64_t> getScope(sim::SimFuncOp function) const {
    std::optional<uint64_t> id = function.getCodeUnitId();
    auto found = id ? scopes.find(*id) : scopes.end();
    if (found == scopes.end())
      return std::nullopt;
    return found->second;
  }

  uint64_t allocate(uint64_t scope) {
    while (scopes.contains(nextID))
      ++nextID;
    uint64_t id = nextID++;
    scopes.try_emplace(id, scope);
    return id;
  }

  void erase(uint64_t id) {
    scopes.erase(id);
    nextID = std::min(nextID, id);
  }

private:
  DenseMap<uint64_t, uint64_t> scopes;
  uint64_t nextID = 1;
};

bool isSupportedEntryKind(sim::EntryKind kind) {
  return kind == sim::EntryKind::Always || kind == sim::EntryKind::AlwaysFF;
}

bool isTypedDirectWait(Operation *operation) {
  return isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp>(operation) &&
         analysis::resumesInEvalRegion(operation);
}

bool isEvalDirectWait(Operation *operation) {
  return isTypedDirectWait(operation) ||
         (isa<sim::SimSuspendAnyOp, sim::SimSuspendObserveOp>(operation) &&
          analysis::resumesInEvalRegion(operation));
}

/// How an eval activation clone ends at one typed suspension of its source.
/// The builder is at the end of the clone of the suspension's block; `remap`
/// gives the body's value for a source value the suspension uses.
using EvalActivationEnd = llvm::function_ref<void(
    Operation *suspension, OpBuilder &builder,
    llvm::function_ref<Value(Value)> remap)>;

/// Clone the activation of `function` that starts at `activation` into
/// `evalBody`, whose entry block holds the function's arguments. The clone
/// follows the CFG up to every typed suspension, where `endActivation` builds
/// the exit. `entryOperands` are the activation block's operands: values of
/// `function`, rematerialized from immutable captures, or values already built
/// in the body's entry block. Fails when the activation enables a task or a
/// live-in cannot be rematerialized; the caller then discards `evalBody`.
/// `recreated` receives the activation-local slots the clone recreates.
static LogicalResult
cloneEvalActivation(sim::SimFuncOp function, sim::SimFuncOp evalBody,
                    Block *activation, ValueRange entryOperands,
                    EvalActivationEnd endActivation,
                    SmallVectorImpl<sim::SimRefAllocOp> &recreated) {
  Block &sourceEntry = function.getBody().front();
  OpBuilder builder(evalBody.getContext());
  IRMapping mapping;
  Block &evalEntry = evalBody.getBody().front();
  for (auto [source, destination] :
       llvm::zip_equal(sourceEntry.getArguments(), evalEntry.getArguments()))
    mapping.map(source, destination);
  // This body implements a resumed activation. Ordinary actors execute their
  // initial path in the runtime bootstrap (initialActivation=false), so no
  // equivalence between the initial and resume CFG shapes is required.
  SmallVector<Block *> activationBlocks;
  SmallVector<Block *> pending{activation};
  llvm::SmallPtrSet<Block *, 32> seen;
  while (!pending.empty()) {
    Block *source = pending.pop_back_val();
    if (source == &sourceEntry || !seen.insert(source).second)
      continue;
    activationBlocks.push_back(source);
    if (!source->mightHaveTerminator() ||
        !sim::isTypedSuspensionOp(source->getTerminator()))
      llvm::append_range(pending, source->getSuccessors());
  }
  if (activationBlocks.empty())
    return failure();
  for (Block *source : activationBlocks) {
    Block *destination = new Block;
    evalBody.getBody().push_back(destination);
    mapping.map(source, destination);
    for (BlockArgument argument : source->getArguments())
      mapping.map(argument, destination->addArgument(argument.getType(),
                                                     argument.getLoc()));
  }

  analysis::SemanticValueRootAnalysis valueRoots(function);
  analysis::LocalStorageAnalysis sourceLocals(
      function, analysis::LocalStorageAnalysis::Lifetime::Coroutine);
  // Clone the complete activation CFG before resolving operands. Block order
  // must not affect SSA forwarding, and a definition that dominates a use in
  // the coroutine may stop dominating it once the suspension edge is cut.
  bool supported = true;
  SmallVector<Operation *> suspensions;
  for (Block *source : activationBlocks) {
    builder.setInsertionPointToEnd(mapping.lookup(source));
    for (Operation &operation : *source) {
      if (sim::isTypedSuspensionOp(&operation)) {
        suspensions.push_back(&operation);
        continue;
      }
      // LRM 13.2: a function activation cannot enable a time-controlling task.
      if (isa<sim::SimTaskCallOp, sim::SimClassVirtualTaskCallOp>(operation)) {
        supported = false;
        break;
      }
      Operation *cloned = builder.clone(operation, mapping);
      if (isa<sim::SimReturnOp>(cloned))
        schedule::remove<schedule::Field::EvalRearmContinuation>(cloned);
    }
    if (!supported)
      break;
  }
  if (!supported)
    return failure();
  builder.setInsertionPointToEnd(&evalEntry);
  auto entryBranch = cf::BranchOp::create(
      builder, function.getLoc(), mapping.lookup(activation), entryOperands);
  DominanceInfo dominance(evalBody);
  SmallVector<std::pair<OpOperand *, Value>> liveIns;
  for (OpOperand &operand : entryBranch->getOpOperands())
    if (operand.get().getParentRegion() != &evalBody.getBody())
      liveIns.emplace_back(&operand, operand.get());
  for (Block *source : activationBlocks)
    for (Operation &operation : *source) {
      if (sim::isTypedSuspensionOp(&operation))
        continue;
      operation.walk([&](Operation *nested) {
        Operation *cloned = mapping.lookup(nested);
        for (auto [original, operand] :
             llvm::zip_equal(nested->getOperands(), cloned->getOpOperands())) {
          Value mapped = mapping.lookupOrDefault(original);
          operand.set(mapped);
          if (!mapping.contains(original) ||
              !dominance.properlyDominates(mapped, cloned))
            liveIns.emplace_back(&operand, original);
        }
      });
    }

  DenseMap<Value, Value> rematerialized;
  DenseSet<Value> visiting;
  builder.setInsertionPointToStart(&evalEntry);
  auto materialize = [&](Value value, auto &materialize) -> Value {
    value = valueRoots.lookup(value);
    if (auto argument = dyn_cast<BlockArgument>(value))
      return argument.getOwner() == &sourceEntry ? mapping.lookup(argument)
                                                 : Value{};
    if (Value existing = rematerialized.lookup(value))
      return existing;
    if (!visiting.insert(value).second)
      return {};
    Operation *definition = value.getDefiningOp();
    if (!definition)
      return {};
    if (auto allocation = dyn_cast<sim::SimRefAllocOp>(definition)) {
      if (!sourceLocals.lookup(value))
        return {};
      if (sim::has<sim::metadata::ActivationDefaultSlot>(allocation)) {
        Value initial = materialize(allocation.getInitialValue(), materialize);
        if (!initial)
          return {};
        Value local = sim::SimRefAllocOp::create(builder, allocation.getLoc(),
                                                 allocation.getType(), initial);
        rematerialized[value] = local;
        visiting.erase(value);
        return local;
      }
      Type type = allocation.getInitialValue().getType();
      // The initializer is deliberately unrelated to pre-suspension state.
      // Dense must-definition analysis below proves it unobservable, so use
      // known zero bits where the type has them: an X/Z default would only
      // weaken the state-domain facts of every later read.
      Value initial;
      if (isa<FloatType>(type))
        initial = arith::ConstantOp::create(builder, allocation.getLoc(), type,
                                            builder.getZeroAttr(type));
      else if (FailureOr<Value> zero = sim::materializeKnownZero(
                   builder, allocation.getLoc(), type);
               succeeded(zero))
        initial = *zero;
      else if (sim::isAggregateType(type))
        initial = sim::SimAggregateDefaultOp::create(builder,
                                                     allocation.getLoc(), type);
      else
        return {};
      auto local = sim::SimRefAllocOp::create(builder, allocation.getLoc(),
                                              allocation.getType(), initial);
      recreated.push_back(local);
      rematerialized[value] = local.getResult();
      visiting.erase(value);
      return local.getResult();
    }
    // Only immutable capture-derived values may cross the cut. In particular,
    // reloading a pre-suspension snapshot would sample at the wrong time.
    if (definition->getNumRegions() || !isMemoryEffectFree(definition) ||
        !isSpeculatable(definition))
      return {};
    IRMapping operands;
    for (Value operand : definition->getOperands()) {
      Value mapped = materialize(operand, materialize);
      if (!mapped)
        return {};
      operands.map(operand, mapped);
    }
    Operation *cloned = builder.clone(*definition, operands);
    for (auto [from, to] :
         llvm::zip_equal(definition->getResults(), cloned->getResults())) {
      rematerialized[from] = to;
    }
    visiting.erase(value);
    return rematerialized.lookup(value);
  };
  for (auto [operand, original] : liveIns) {
    Value mapped = materialize(original, materialize);
    if (!mapped)
      return failure();
    operand->set(mapped);
  }
  // The exits are built once every block and live-in is in place, so they may
  // use any value of the activation.
  bool remapped = true;
  auto remap = [&](Value value) -> Value {
    if (Value mapped = mapping.lookupOrNull(value);
        mapped && mapped.getParentRegion() == &evalBody.getBody())
      return mapped;
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPoint(entryBranch);
    Value materialized = materialize(value, materialize);
    remapped &= static_cast<bool>(materialized);
    return materialized;
  };
  for (Operation *suspension : suspensions) {
    builder.setInsertionPointToEnd(mapping.lookup(suspension->getBlock()));
    endActivation(suspension, builder, remap);
  }
  return success(remapped);
}

/// An eval body and its code-unit declaration while it is being built. Every
/// path that gives up on the clone erases both halves: a code-unit declaration
/// naming a body that was never materialized would outlive the rejection and
/// describe a symbol the design does not contain.
struct EvalBodyShell {
  sim::SimFuncOp body;
  sim::SimCodeUnitDeclOp declaration;

  void discard(SymbolTable &symbols, CodeUnitIndex &codeUnits) {
    symbols.erase(body);
    codeUnits.erase(declaration.getId());
    declaration.erase();
  }
};

/// Create an empty private eval body for an activation of `function`, with
/// its argument list, a code unit of its own and the inherited eval metadata.
static EvalBodyShell createEvalBodyShell(sim::SimDesignOp design,
                                         SymbolTable &symbols,
                                         CodeUnitIndex &codeUnits,
                                         sim::SimFuncOp function) {
  Block &sourceEntry = function.getBody().front();
  SmallString<48> evalBase;
  (function.getSymName() + ".__talos_eval_body").toVector(evalBase);
  unsigned evalCounter = 0;
  SmallString<48> evalName = SymbolTable::generateSymbolName<48>(
      evalBase,
      [&](StringRef candidate) { return symbols.lookup(candidate) != nullptr; },
      evalCounter);
  OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
  uint64_t evalScope = codeUnits.getScope(function).value_or(0);
  uint64_t evalCodeUnit = codeUnits.allocate(evalScope);
  sim::SimCodeUnitDeclOp evalDeclaration = sim::SimCodeUnitDeclOp::create(
      builder, function.getLoc(), evalCodeUnit, evalScope,
      sim::EntryKind::Function, builder.getStringAttr(evalName),
      builder.getStringAttr("generated native eval body"),
      builder.getUnitAttr());
  SmallVector<NamedAttribute> evalAttributes{builder.getNamedAttr(
      "code_unit_id", builder.getI64IntegerAttr(evalCodeUnit))};
  SmallVector<DictionaryAttr> argumentAttrs;
  for (BlockArgument argument : sourceEntry.getArguments())
    argumentAttrs.push_back(function.getArgAttrDict(argument.getArgNumber()));
  sim::SimFuncOp evalBody = sim::SimFuncOp::create(
      builder, function.getLoc(), evalName,
      FunctionType::get(design.getContext(),
                        function.getFunctionType().getInputs(), TypeRange{}),
      sim::EntryKind::Function, evalAttributes, argumentAttrs);
  symbols.insert(evalBody);
  schedule::inheritEvalRoles(function, evalBody);
  schedule::addEvalRoles(evalBody, schedule::EvalRole::EvalBody);
  ::talos::schedule::set<::talos::schedule::Field::EvalBorrowedCaptures>(
      evalBody, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::EvalRawCaptures>(
      evalBody, builder.getUnitAttr());
  if (auto owners =
          ::talos::schedule::get<::talos::schedule::Field::EvalSourceOwners>(
              function))
    ::talos::schedule::set<::talos::schedule::Field::EvalSourceOwners>(evalBody,
                                                                       owners);
  if (auto group =
          ::talos::schedule::get<::talos::schedule::Field::EvalFusionGroup>(
              function))
    ::talos::schedule::set<::talos::schedule::Field::EvalFusionGroup>(evalBody,
                                                                      group);
  return {evalBody, evalDeclaration};
}

/// Name the source continuation an eval body resumes.
static void setEvalBodyContinuation(sim::SimFuncOp function,
                                    sim::SimFuncOp evalBody,
                                    uint32_t continuation) {
  Builder builder(evalBody.getContext());
  ::talos::schedule::set<::talos::schedule::Field::EvalContinuation>(
      evalBody, builder.getI32IntegerAttr(continuation));
  // Carry a typed source identity from the first eval-body clone onward.
  // Later body/module-instance fusion can then combine continuations without
  // preserving graph-generation-specific fragment ordinals.
  if (IntegerAttr codeUnit = function.getCodeUnitIdAttr();
      codeUnit && !schedule::has<schedule::Field::EvalSourceOwners>(evalBody))
    ::talos::schedule::set<::talos::schedule::Field::EvalSourceOwners>(
        evalBody, builder.getArrayAttr({schedule::SourceOwnerAttr::get(
                      builder.getContext(), codeUnit,
                      builder.getI32IntegerAttr(continuation))}));
  SymbolTable::setSymbolVisibility(evalBody, SymbolTable::Visibility::Private);
}

/// Finish a cloned eval body: elide its private named-block controls, record
/// value roots and check that recreated activation-local slots are reset before
/// every read. Returns false when the body must be discarded.
static bool finishEvalBody(sim::SimDesignOp design, sim::SimFuncOp function,
                           sim::SimFuncOp evalBody,
                           const DenseSet<uint64_t> &controlTargets,
                           bool foreignControl, bool guardedReadControls,
                           ArrayRef<sim::SimRefAllocOp> recreated,
                           bool reconstructsContinuation) {
  Builder builder(evalBody.getContext());
  // The source frame keeps its named-block activations at any observable
  // cut. On the guarded read path, a call-free arithmetic always_comb has
  // no point of foreign reentry: a subscribed store executes in the original
  // actor with its controls intact (4.7, 4.10, 9.6.2, 38.36.1).
  SmallVector<sim::SimControlEnterOp> privateControls;
  bool retainedControl = false;
  evalBody.walk([&](sim::SimControlEnterOp enter) {
    if (!controlTargets.contains(enter.getTargetId()) &&
        llvm::all_of(enter.getControl().getUsers(), [](Operation *user) {
          return isa<sim::SimControlLeaveOp>(user);
        }))
      privateControls.push_back(enter);
    else
      retainedControl = true;
  });
  if (!privateControls.empty()) {
    bool canElide = !foreignControl;
    if (!canElide && guardedReadControls &&
        function.getEntryKind() == sim::EntryKind::AlwaysComb) {
      auto reentry = evalBody.walk([&](Operation *op) {
        if (op == evalBody.getOperation() ||
            isa<sim::SimControlEnterOp, sim::SimControlLeaveOp>(op))
          return WalkResult::advance();
        if (analysis::observesExecutingThread(op) ||
            analysis::mayRunForeignDesignCode(op) || isa<sim::SimCallOp>(op))
          return WalkResult::interrupt();
        return (isMemoryEffectFree(op) ||
                isa<sim::SimRefLoadOp, sim::SimRefStoreOp, sim::SimNetReadOp,
                    sim::SimTerminationRequestedOp, sim::SimReturnOp>(op))
                   ? WalkResult::advance()
                   : WalkResult::interrupt();
      });
      canElide = !reentry.wasInterrupted();
      if (canElide &&
          native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))
        llvm::errs() << "talos read eval private controls: body="
                     << evalBody.getSymName()
                     << " count=" << privateControls.size() << '\n';
    }
    if (canElide)
      for (auto enter : privateControls) {
        for (Operation *leave :
             llvm::make_early_inc_range(enter.getControl().getUsers()))
          leave->erase();
        enter.erase();
      }
    else
      retainedControl = true;
  }
  if (retainedControl)
    schedule::set<schedule::Field::EvalCheckpointOnly>(evalBody,
                                                       builder.getUnitAttr());
  analysis::propagateActivationValueRoots(evalBody);
  analysis::LocalStorageAnalysis locals(evalBody);
  if (!locals.areResetBeforeReads(recreated))
    return false;
  if (reconstructsContinuation)
    schedule::set<schedule::Field::EvalReconstructsContinuation>(
        evalBody, builder.getUnitAttr());
  preserveEvalNBASiteOrigins(evalBody);
  return true;
}

/// A compiler-selected Active handoff (materializeRearmInterleavings): a zero
/// delay that suspends the activation and returns the rest of it to the Active
/// region, after the handoff's peers (IEEE 1800-2023 4.7).
static bool isActiveHandoff(Operation *operation) {
  auto delay = dyn_cast<sim::SimSuspendDelayOp>(operation);
  return delay &&
         (schedule::has<schedule::Field::ActivePreemptionAfter>(delay) ||
          schedule::has<schedule::Field::ActivePreemptionRuns>(delay)) &&
         delay.getResumeRegion() == sim::EventRegion::Active;
}

/// The continuation site of an eval activation's typed wait.
static schedule::ContinuationSiteAttr getWaitSite(Operation *wait) {
  if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(wait))
    return schedule::getContinuationSite(suspend);
  if (auto suspend = dyn_cast<sim::SimSuspendEdgeOp>(wait))
    return schedule::getContinuationSite(suspend);
  if (auto suspend = dyn_cast<sim::SimSuspendAnyOp>(wait))
    return schedule::getContinuationSite(suspend);
  if (auto suspend = dyn_cast<sim::SimSuspendObserveOp>(wait))
    return schedule::getContinuationSite(suspend);
  return {};
}

/// Eval bodies for an actor whose activation contains compiler-selected Active
/// handoffs. A handoff suspends the activation (IEEE 1800-2023 4.7); the rest
/// runs later in the same Active region, after the handoff's peers (4.4.2.2),
/// as the activation of another eval owner of the same actor. The actor does
/// not wait on its event control meanwhile, so the wakes its activation entry
/// receives until the activation ends are discarded (4.5, 9.4.2). Resuming at
/// a handoff is not a deferred-report flush point (16.4.2), and the bodies
/// execute in source order (4.6(a)). The suspended activation's state is
/// private invisible design storage: whether the actor is suspended, and each
/// handoff operand that cannot be rebuilt from immutable captures.
struct HandoffEvalBodies {
  sim::SimFuncOp function;
  SmallVector<sim::SimSuspendDelayOp> handoffs;
  SmallVector<EvalBodyShell> shells;
  SmallVector<sim::SimStorageDeclOp> storage;
  size_t frameSlots = 0;

  /// Remove the bodies again: the actor keeps its runtime realization.
  void discard(SymbolTable &symbols, CodeUnitIndex &codeUnits) {
    for (EvalBodyShell &shell : shells)
      shell.discard(symbols, codeUnits);
    for (sim::SimStorageDeclOp declaration : storage)
      declaration.erase();
    for (sim::SimSuspendDelayOp handoff : handoffs)
      schedule::remove<schedule::Field::EvalHandoffBody>(handoff);
    schedule::remove<schedule::Field::EvalBody>(function);
    schedule::remove<schedule::Field::EvalHandoffBodies>(function);
  }
};

static void traceHandoffRejection(sim::SimFuncOp function, StringRef reason) {
  if (native::has<native::DebugTiming>(
          function->getParentOfType<ModuleOp>()))
    llvm::errs() << "talos eval handoff bodies: actor=" << function.getSymName()
                 << " kept=" << reason << '\n';
}

static std::optional<HandoffEvalBodies> materializeHandoffEvalBodies(
    sim::SimDesignOp design, SymbolTable &symbols, CodeUnitIndex &codeUnits,
    sim::SimFuncOp function, Block *wait,
    ArrayRef<sim::SimSuspendDelayOp> handoffs,
    const DenseSet<uint64_t> &controlTargets, bool foreignControl,
    bool guardedReadControls) {
  MLIRContext *context = design.getContext();
  // The actor keeps its runtime realization.
  auto reject = [&](StringRef reason) -> std::optional<HandoffEvalBodies> {
    traceHandoffRejection(function, reason);
    return std::nullopt;
  };
  Block &sourceEntry = function.getBody().front();
  schedule::ContinuationSiteAttr waitSite = getWaitSite(wait->getTerminator());
  if (!waitSite || waitSite.getId() == 0 ||
      sourceEntry.getNumArguments() == 0 ||
      !isa<sim::ContextType>(sourceEntry.getArgument(0).getType()))
    return reject("wait-site");
  // The generated evaluator stages an NBA through the owner of its body; a
  // continuation owner has no such staging plan. Keep the runtime's ordered
  // queue for these (IEEE 1800-2023 4.6(b), 10.4.2).
  if (function
          .walk([](Operation *operation) {
            return isa<sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
                       sim::SimManagedNBAEnqueueMaskedOp,
                       sim::SimReferencePathNBAEnqueueOp>(operation)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted())
    return reject("nba");
  // An operation that only the runtime runs, such as an imported function or
  // $strobe, runs in the original process. That process has its own frame and
  // does not know that the activation is suspended at a handoff.
  SmallVector<sim::SimFuncOp> pending{function};
  DenseSet<Operation *> reached;
  while (!pending.empty()) {
    sim::SimFuncOp current = pending.pop_back_val();
    if (!reached.insert(current).second)
      continue;
    WalkResult walk = current.walk([&](Operation *operation) {
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        if (auto callee = symbols.lookup<sim::SimFuncOp>(call.getCallee()))
          pending.push_back(callee);
      return sim::isColdRuntimeCheckpoint(operation) &&
                     !analysis::isDirectOutput(operation)
                 ? WalkResult::interrupt()
                 : WalkResult::advance();
    });
    if (walk.wasInterrupted())
      return reject("runtime-operation");
  }
  // One eval owner per resumed block.
  SmallVector<std::pair<Block *, uint32_t>> entries;
  for (sim::SimSuspendDelayOp handoff : handoffs) {
    auto site = handoff.getSiteAttr();
    if (!site || site.getId() == 0 || site.getId() == waitSite.getId())
      return reject("handoff-site");
    Block *resumed = handoff.getContinuation();
    auto known = llvm::find_if(
        entries, [&](const auto &entry) { return entry.first == resumed; });
    if (known == entries.end())
      entries.emplace_back(resumed, site.getId());
    else if (known->second != site.getId())
      return reject("handoff-site");
  }
  // A resumed argument whose value is a fixed function of immutable captures
  // is rebuilt in the continuation's body; every other one has a slot.
  analysis::SemanticValueRootAnalysis valueRoots(function);
  DenseMap<Value, bool> rebuildable;
  std::function<bool(Value)> canRebuild = [&](Value value) -> bool {
    value = valueRoots.lookup(value);
    if (auto argument = dyn_cast<BlockArgument>(value))
      return argument.getOwner() == &sourceEntry;
    if (auto found = rebuildable.find(value); found != rebuildable.end())
      return found->second;
    rebuildable[value] = false;
    Operation *definition = value.getDefiningOp();
    bool result = definition && !isa<sim::SimRefAllocOp>(definition) &&
                  definition->getNumRegions() == 0 &&
                  isMemoryEffectFree(definition) &&
                  isSpeculatable(definition) &&
                  llvm::all_of(definition->getOperands(), canRebuild);
    rebuildable[value] = result;
    return result;
  };
  SmallVector<BlockArgument> slotArguments;
  for (auto [resumed, site] : entries)
    for (BlockArgument argument : resumed->getArguments()) {
      if (canRebuild(argument))
        continue;
      Type type = argument.getType();
      if (!isa<IntegerType, sim::LogicType>(type) &&
          !sim::getPackedScalarType(type))
        return reject("frame-type");
      slotArguments.push_back(argument);
    }

  int64_t nextStorage = 0;
  for (auto storage : design.getBody().front().getOps<sim::SimStorageDeclOp>())
    nextStorage = std::max<int64_t>(nextStorage, storage.getId() + 1);
  OpBuilder declarations(function);
  uint64_t scope = codeUnits.getScope(function).value_or(0);
  SmallVector<sim::SimStorageDeclOp> declared;
  auto declare = [&](Type type) {
    int64_t id = nextStorage++;
    auto declaration = sim::SimStorageDeclOp::create(
        declarations, function.getLoc(), id, scope, type, sim::Lifetime::Design,
        StringAttr{}, StringAttr{},
        schedule::ComputeObservabilityKindAttr::get(
            context, schedule::ComputeObservabilityKind::Invisible),
        sim::VPITypeSemanticsAttr{});
    sim::set<sim::metadata::InternalState>(declaration, UnitAttr::get(context));
    declared.push_back(declaration);
    return id;
  };
  Type bit = IntegerType::get(context, 1);
  int64_t suspendedSlot = declare(bit);
  DenseMap<Value, int64_t> slots;
  for (BlockArgument argument : slotArguments)
    slots[argument] = declare(argument.getType());
  auto slotRef = [&](OpBuilder &builder, Location location,
                     sim::SimFuncOp body, int64_t id, Type type) -> Value {
    return sim::SimContextStorageOp::create(
        builder, location, sim::RefType::get(context, type),
        body.getArgument(0), builder.getI64IntegerAttr(id));
  };
  auto setSuspended = [&](OpBuilder &builder, Location location,
                          sim::SimFuncOp body, bool value) {
    Value flag = arith::ConstantIntOp::create(builder, location, value, 1);
    sim::SimRefStoreOp::create(
        builder, location, flag,
        slotRef(builder, location, body, suspendedSlot, bit));
  };

  SmallVector<EvalBodyShell> built;
  // Handoff exits and the resumed block whose body they wake.
  SmallVector<std::pair<sim::SimReturnOp, Block *>> handoffExits;
  // Exits of resumed activations at the original wait.
  SmallVector<sim::SimReturnOp> handoffEnds;
  auto build = [&](Block *activation, uint32_t site, bool resumed,
                   ValueRange waitOperands) -> sim::SimFuncOp {
    EvalBodyShell shell =
        createEvalBodyShell(design, symbols, codeUnits, function);
    built.push_back(shell);
    sim::SimFuncOp body = shell.body;
    SmallVector<Value> operands(waitOperands);
    if (resumed) {
      OpBuilder entry = OpBuilder::atBlockEnd(&body.getBody().front());
      for (BlockArgument argument : activation->getArguments()) {
        auto slot = slots.find(argument);
        if (slot == slots.end()) {
          // Rebuilt from its immutable root in the body (see canRebuild).
          operands.push_back(argument);
          continue;
        }
        operands.push_back(sim::SimRefLoadOp::create(
            entry, argument.getLoc(), argument.getType(),
            slotRef(entry, argument.getLoc(), body, slot->second,
                    argument.getType())));
      }
    }
    SmallVector<sim::SimRefAllocOp> recreated;
    auto end = [&](Operation *suspension, OpBuilder &builder,
                   llvm::function_ref<Value(Value)> remap) {
      Location location = suspension->getLoc();
      if (isActiveHandoff(suspension)) {
        auto handoff = cast<sim::SimSuspendDelayOp>(suspension);
        Block *next = handoff.getContinuation();
        for (auto [argument, operand] : llvm::zip_equal(
                 next->getArguments(), handoff.getContinuationOperands()))
          if (auto slot = slots.find(argument); slot != slots.end())
            if (Value value = remap(operand))
              sim::SimRefStoreOp::create(
                  builder, location, value,
                  slotRef(builder, location, body, slot->second,
                          argument.getType()));
        setSuspended(builder, location, body, true);
        auto ret = sim::SimReturnOp::create(builder, location, ValueRange{});
        handoffExits.emplace_back(ret, next);
        return;
      }
      if (resumed)
        setSuspended(builder, location, body, false);
      auto ret = sim::SimReturnOp::create(builder, location, ValueRange{});
      if (resumed)
        handoffEnds.push_back(ret);
      else if (isa<sim::SimSuspendEdgeOp>(suspension) &&
               schedule::has<schedule::Field::RepeatingAlwaysWait>(suspension))
        schedule::set<schedule::Field::EvalRearmContinuation>(
            ret, builder.getI32IntegerAttr(site));
    };
    if (failed(cloneEvalActivation(function, body, activation, operands, end,
                                   recreated)))
      return {};
    if (resumed) {
      // The resumed block is entered only here. Use the rebuilt views and
      // saved values directly, so storage provenance reaches every access
      // through them as in the canonical process.
      auto branch = cast<cf::BranchOp>(body.getBody().front().getTerminator());
      Block *resumedBlock = branch.getDest();
      if (resumedBlock->getSinglePredecessor() == branch->getBlock()) {
        for (auto [argument, operand] : llvm::zip_equal(
                 resumedBlock->getArguments(), branch.getDestOperands()))
          argument.replaceAllUsesWith(operand);
        branch.getDestOperandsMutable().clear();
        resumedBlock->eraseArguments(0, resumedBlock->getNumArguments());
      }
    }
    if (!resumed) {
      // While the actor is suspended at a handoff, a wake of its event
      // control is not an activation: discard it without any effect.
      Block &entry = body.getBody().front();
      auto branch = cast<cf::BranchOp>(entry.getTerminator());
      OpBuilder builder(branch);
      Location location = branch.getLoc();
      Value suspended = sim::SimRefLoadOp::create(
          builder, location, bit,
          slotRef(builder, location, body, suspendedSlot, bit));
      auto *idle = new Block;
      body.getBody().push_back(idle);
      cf::CondBranchOp::create(builder, location, suspended, idle,
                               ValueRange{}, branch.getDest(),
                               branch.getDestOperands());
      branch.erase();
      OpBuilder idleBuilder = OpBuilder::atBlockEnd(idle);
      sim::SimReturnOp::create(idleBuilder, location, ValueRange{});
    }
    if (!finishEvalBody(design, function, body, controlTargets, foreignControl,
                        guardedReadControls, recreated, !operands.empty()) ||
        schedule::has<schedule::Field::EvalCheckpointOnly>(body))
      return {};
    setEvalBodyContinuation(function, body, site);
    return body;
  };
  auto discardAll = [&](StringRef reason) {
    for (EvalBodyShell &shell : built)
      shell.discard(symbols, codeUnits);
    for (sim::SimStorageDeclOp declaration : declared)
      declaration.erase();
    return reject(reason);
  };
  auto waitOperands = cast<BranchOpInterface>(wait->getTerminator())
                          .getSuccessorOperands(0)
                          .getForwardedOperands();
  sim::SimFuncOp prefix =
      build(wait->getSuccessor(0), waitSite.getId(), false, waitOperands);
  if (!prefix)
    return discardAll("entry-body");
  SmallVector<Attribute> continuations;
  DenseMap<Block *, FlatSymbolRefAttr> bodies;
  for (auto [resumed, site] : entries) {
    sim::SimFuncOp body = build(resumed, site, true, ValueRange{});
    if (!body)
      return discardAll("continuation-body");
    bodies[resumed] = FlatSymbolRefAttr::get(body.getSymNameAttr());
    continuations.push_back(bodies[resumed]);
  }
  for (auto [exit, resumed] : handoffExits)
    schedule::set<schedule::Field::EvalHandoffContinuation>(exit,
                                                            bodies[resumed]);
  for (sim::SimReturnOp end : handoffEnds)
    schedule::set<schedule::Field::EvalHandoffEnd>(
        end, FlatSymbolRefAttr::get(prefix.getSymNameAttr()));
  // A continuation inherits the constants its handoff passed, such as the
  // flag of a source-ordered cut that skips the virtual re-arm. Fold the
  // branches they decide: storage analyses see no fact in an unreachable
  // block, and would take its accesses for runtime state. Identical blocks
  // stay apart, as in buildKernelSimplification: merging them can select
  // between two variables, and such a store is runtime state as well.
  GreedyRewriteConfig config;
  config.setRegionSimplificationLevel(GreedySimplifyRegionLevel::Normal);
  for (EvalBodyShell &shell : built) {
    RewritePatternSet patterns(context);
    cf::BranchOp::getCanonicalizationPatterns(patterns, context);
    cf::CondBranchOp::getCanonicalizationPatterns(patterns, context);
    (void)applyReachablePatternsGreedily(shell.body.getOperation(),
                                         std::move(patterns), config);
  }
  for (sim::SimSuspendDelayOp handoff : handoffs)
    schedule::set<schedule::Field::EvalHandoffBody>(
        handoff, bodies[handoff.getContinuation()]);
  schedule::set<schedule::Field::EvalBody>(
      function, FlatSymbolRefAttr::get(prefix.getSymNameAttr()));
  schedule::set<schedule::Field::EvalHandoffBodies>(
      function, ArrayAttr::get(context, continuations));
  return HandoffEvalBodies{function, llvm::to_vector(handoffs),
                           std::move(built), std::move(declared),
                           slotArguments.size()};
}

/// An actor with Active handoffs, to be given eval bodies once every actor's
/// own body exists (materializeHandoffRequests).
struct HandoffRequest {
  sim::SimFuncOp function;
  Block *wait;
  SmallVector<sim::SimSuspendDelayOp> handoffs;
};

/// Build the eval bodies of the actors with Active handoffs. The runtime ran
/// such an actor and the peers its handoffs name in one ranked Active
/// selection (NativeAOTAnalysis); the generated evaluator can keep that order
/// only among its own owners, so every peer must have one too: an eval body,
/// a fusion group, a generated region, or kept handoff bodies of its own. An
/// actor left out keeps its runtime realization, with its peers.
static void materializeHandoffRequests(
    sim::SimDesignOp design, SymbolTable &symbols, CodeUnitIndex &codeUnits,
    ArrayRef<HandoffRequest> requests, const DenseSet<uint64_t> &controlTargets,
    bool foreignControl, bool guardedReadControls) {
  SmallVector<HandoffEvalBodies> built;
  for (const HandoffRequest &request : requests)
    if (auto bodies = materializeHandoffEvalBodies(
            design, symbols, codeUnits, request.function, request.wait,
            request.handoffs, controlTargets, foreignControl,
            guardedReadControls))
      built.push_back(std::move(*bodies));
  DenseSet<Operation *> kept, handoffActors;
  for (const HandoffEvalBodies &bodies : built) {
    kept.insert(bodies.function);
    handoffActors.insert(bodies.function);
  }
  auto hasOwner = [&](sim::SimFuncOp peer) {
    if (handoffActors.contains(peer))
      return kept.contains(peer);
    return schedule::has<schedule::Field::EvalBody>(peer) ||
           schedule::has<schedule::Field::EvalFusionGroup>(peer) ||
           schedule::has<schedule::metadata::nativeRegionBody>(peer);
  };
  // The peers that the handoffs name.
  auto peersOf = [&](ArrayRef<sim::SimSuspendDelayOp> handoffs) {
    SmallVector<sim::SimFuncOp> peers;
    for (sim::SimSuspendDelayOp handoff : handoffs) {
      ArrayAttr order =
          schedule::get<schedule::Field::ActivePreemptionAfter>(handoff);
      if (!order)
        order = schedule::get<schedule::Field::ActivePreemptionRuns>(handoff);
      if (!order)
        continue;
      for (Attribute raw : order)
        if (auto name = dyn_cast<FlatSymbolRefAttr>(raw))
          if (auto peer = symbols.lookup<sim::SimFuncOp>(name.getValue()))
            if (!llvm::is_contained(peers, peer))
              peers.push_back(peer);
    }
    return peers;
  };
  // Every actor with Active handoffs, and its handoffs.
  SmallVector<std::pair<sim::SimFuncOp, SmallVector<sim::SimSuspendDelayOp>>>
      preempting;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    SmallVector<sim::SimSuspendDelayOp> handoffs;
    function.walk([&](sim::SimSuspendDelayOp delay) {
      if (isActiveHandoff(delay))
        handoffs.push_back(delay);
    });
    if (!handoffs.empty())
      preempting.emplace_back(function, std::move(handoffs));
  }
  // An actor whose handoffs stay on the runtime takes its peers into the
  // runtime's ranked selection (NativeAOTAnalysis); none of them may keep
  // eval handoff bodies of its own. Likewise, a kept handoff actor requires
  // every peer named in its handoff ordering to keep an eval owner.
  DenseMap<Operation *, SmallVector<Operation *>> preemptingPeers;
  DenseMap<Operation *, SmallVector<Operation *>> handoffDependents;
  SmallVector<Operation *> rejectedWorklist;
  DenseSet<Operation *> rejectedSeen;
  auto rejectActor = [&](Operation *actor) {
    kept.erase(actor);
    if (rejectedSeen.insert(actor).second)
      rejectedWorklist.push_back(actor);
  };
  for (auto &[function, handoffs] : preempting) {
    auto &peers = preemptingPeers[function];
    for (sim::SimFuncOp peer : peersOf(handoffs))
      peers.push_back(peer);
    if (!kept.contains(function))
      rejectActor(function);
  }
  for (const HandoffEvalBodies &bodies : built) {
    if (!kept.contains(bodies.function))
      continue;
    bool owned = true;
    for (auto handoff : bodies.handoffs) {
      ArrayAttr order =
          schedule::get<schedule::Field::ActivePreemptionAfter>(handoff);
      if (!order)
        order = schedule::get<schedule::Field::ActivePreemptionRuns>(handoff);
      if (!order) {
        owned = false;
        break;
      }
      for (Attribute raw : order) {
        auto name = dyn_cast<FlatSymbolRefAttr>(raw);
        auto peer = name ? symbols.lookup<sim::SimFuncOp>(name.getValue())
                         : sim::SimFuncOp{};
        if (!peer) {
          owned = false;
          break;
        }
        if (peer == bodies.function)
          continue;
        if (handoffActors.contains(peer)) {
          if (!kept.contains(peer)) {
            owned = false;
            break;
          }
          handoffDependents[peer].push_back(bodies.function);
        } else if (!hasOwner(peer)) {
          owned = false;
          break;
        }
      }
      if (!owned)
        break;
    }
    if (!owned)
      rejectActor(bodies.function);
  }
  while (!rejectedWorklist.empty()) {
    Operation *actor = rejectedWorklist.pop_back_val();
    if (auto found = preemptingPeers.find(actor);
        found != preemptingPeers.end())
      for (Operation *peer : found->second)
        if (kept.contains(peer))
          rejectActor(peer);
    if (auto found = handoffDependents.find(actor);
        found != handoffDependents.end())
      for (Operation *dependent : found->second)
        if (kept.contains(dependent))
          rejectActor(dependent);
  }
  for (HandoffEvalBodies &bodies : built) {
    if (!kept.contains(bodies.function)) {
      bodies.discard(symbols, codeUnits);
      traceHandoffRejection(bodies.function, "peer-without-eval-owner");
      continue;
    }
    if (native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))
      llvm::errs() << "talos eval handoff bodies: actor="
                   << bodies.function.getSymName()
                   << " continuations=" << bodies.shells.size() - 1
                   << " frame-slots=" << bodies.frameSlots << '\n';
  }
}

/// Extract a nonsuspending resumed activation at a typed wait. The original
/// actor retains bootstrap and coroutine semantics; immutable capture values
/// and private scratch are reconstructed only with explicit dataflow proofs.
/// An actor with Active handoffs is recorded in `handoffRequests`, or keeps
/// its runtime realization when that is null.
LogicalResult
materializeStandaloneEvalBody(sim::SimDesignOp design, SymbolTable &symbols,
                              CodeUnitIndex &codeUnits, sim::SimFuncOp function,
                              const DenseSet<uint64_t> &controlTargets,
                              bool foreignControl, bool guardedReadControls,
                              SmallVectorImpl<HandoffRequest> *handoffRequests) {
  if (function.isExternal() ||
      ::talos::schedule::has<::talos::schedule::Field::EvalBody>(function) ||
      ::talos::schedule::has<::talos::schedule::Field::EvalBorrowedCaptures>(
          function))
    return success();
  bool portMethod = function.getEntryKind() == sim::EntryKind::PortInput ||
                    function.getEntryKind() == sim::EntryKind::PortOutput;
  bool eventDrivenInitial = function.getEntryKind() == sim::EntryKind::Initial;
  bool combinationalProcedure =
      function.getEntryKind() == sim::EntryKind::AlwaysComb ||
      function.getEntryKind() == sim::EntryKind::AlwaysLatch;
  bool generatedRegionBody =
      ::talos::schedule::has<schedule::metadata::nativeRegionBody>(function);
  if (!isSupportedEntryKind(function.getEntryKind()) &&
      function.getEntryKind() != sim::EntryKind::Continuous && !portMethod &&
      !eventDrivenInitial && !generatedRegionBody && !combinationalProcedure)
    return success();
  Block *wait = nullptr;
  unsigned suspensionCount = 0;
  SmallVector<sim::SimSuspendDelayOp> handoffs;
  function.walk([&](Operation *operation) {
    if (!sim::isTypedSuspensionOp(operation))
      return;
    if (isActiveHandoff(operation)) {
      handoffs.push_back(cast<sim::SimSuspendDelayOp>(operation));
      return;
    }
    ++suspensionCount;
    if (isEvalDirectWait(operation))
      wait = operation->getBlock();
  });
  if (suspensionCount != 1 || !wait || wait->getTerminator() == nullptr ||
      !isEvalDirectWait(wait->getTerminator()) || wait->getNumSuccessors() != 1)
    return success();
  // A disable ends a named block by resuming the actor at the continuation of
  // the block's control boundary (IEEE 1800-2023 9.6.2), which only the
  // actor's coroutine has: a synchronous eval body cannot hold the boundary.
  if (function
          .walk(
              [](sim::SimControlBoundaryOp) { return WalkResult::interrupt(); })
          .wasInterrupted())
    return success();
  // IEEE 1800-2023 9.2.1: an eval activation runs on every change of what its
  // wait watches. An initial procedure that can finish must keep the
  // activations after that inert: with its live bit, with a clocked control's
  // retired phase, or as an arming copy, which changes nothing when it runs
  // again. NativeAOTAnalysis withholds the others from native scheduling.
  if (eventDrivenInitial && analysis::isUnguardedFinishingWaiter(function))
    return success();

  Block *activation = wait->getSuccessor(0);
  for (sim::SimSpawnOp spawn : activation->getOps<sim::SimSpawnOp>()) {
    sim::SimFuncOp target = symbols.lookup<sim::SimFuncOp>(spawn.getCallee());
    // IEEE 1800-2023 31.9.1 transport monitors must hand this activation to
    // the generic scheduler so the one-shot commit registers its calendar
    // delay before AOT may advance time. Cloning the activation as an eval
    // body would both bypass that boundary and duplicate the certified spawn.
    if (analysis::isNegativeTimingDelayMonitorSpawn(spawn, target))
      return success();
  }
  if (!handoffs.empty()) {
    if (handoffRequests)
      handoffRequests->push_back({function, wait, std::move(handoffs)});
    else
      traceHandoffRejection(function, "runtime-handoffs");
    return success();
  }
  EvalBodyShell shell =
      createEvalBodyShell(design, symbols, codeUnits, function);
  sim::SimFuncOp evalBody = shell.body;
  auto abandon = [&] { shell.discard(symbols, codeUnits); };
  ContinuationSiteAttrInterface activationSite;
  if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(wait->getTerminator()))
    activationSite = suspend.getSiteAttr();
  else if (auto suspend =
               dyn_cast<sim::SimSuspendEdgeOp>(wait->getTerminator()))
    activationSite = suspend.getSiteAttr();
  else if (auto suspend = dyn_cast<sim::SimSuspendAnyOp>(wait->getTerminator()))
    activationSite = suspend.getSiteAttr();
  else if (auto suspend =
               dyn_cast<sim::SimSuspendObserveOp>(wait->getTerminator()))
    activationSite = suspend.getSiteAttr();
  if (!activationSite || activationSite.getId() == 0) {
    abandon();
    return success();
  }
  setEvalBodyContinuation(function, evalBody, activationSite.getId());

  SmallVector<sim::SimRefAllocOp> recreated;
  auto forwarded = cast<BranchOpInterface>(wait->getTerminator())
                       .getSuccessorOperands(0)
                       .getForwardedOperands();
  if (failed(cloneEvalActivation(
          function, evalBody, activation, forwarded,
          [&](Operation *suspension, OpBuilder &builder,
              llvm::function_ref<Value(Value)>) {
            auto ret = sim::SimReturnOp::create(builder, suspension->getLoc(),
                                                ValueRange{});
            if (suspension->getBlock() == wait &&
                isa<sim::SimSuspendEdgeOp>(suspension) &&
                schedule::has<schedule::Field::RepeatingAlwaysWait>(suspension))
              schedule::set<schedule::Field::EvalRearmContinuation>(
                  ret, builder.getI32IntegerAttr(activationSite.getId()));
          },
          recreated))) {
    abandon();
    return success();
  }
  if (!finishEvalBody(design, function, evalBody, controlTargets,
                      foreignControl, guardedReadControls, recreated,
                      !forwarded.empty())) {
    abandon();
    return success();
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalBody>(
      function, FlatSymbolRefAttr::get(evalBody.getSymNameAttr()));
  return success();
}

bool hasOnlyPureEntryPreamble(sim::SimFuncOp function, Block *wait) {
  Block &entry = function.getBody().front();
  auto branch = dyn_cast<cf::BranchOp>(entry.getTerminator());
  if (!branch || branch.getDest() != wait ||
      branch.getDestOperands().size() != wait->getNumArguments())
    return false;
  return llvm::all_of(entry.without_terminator(), [](Operation &operation) {
    return isMemoryEffectFree(&operation) ||
           isa<sim::SimCoveragePointHitOp>(operation);
  });
}

// Threading a process CFG turns invariant captures into block arguments. They
// can be reconstructed in a group regardless of which scheduler owns the
// surrounding design, but loop-carried state cannot be replaced by its entry
// value. Follow every incoming CFG edge (including both arms from the same
// predecessor) and require the same SSA root. Cycles of forwarding arguments
// are harmless; arithmetic updates, reloads and unresolved operands are not.
bool hasInvariantWaitArguments(BodyFusionCandidate &candidate) {
  if (candidate.body->getNumArguments() != 0 &&
      llvm::any_of(candidate.body->getPredecessors(), [&](Block *predecessor) {
        return predecessor != candidate.wait;
      }))
    return false;
  analysis::SemanticValueRootAnalysis roots(candidate.function);
  for (auto [argument, initial] : llvm::zip_equal(
           candidate.wait->getArguments(), candidate.threadedEntryValues))
    if (roots.lookup(argument) != roots.lookup(initial))
      return false;
  return true;
}

bool collectBodyBlocks(BodyFusionCandidate &candidate) {
  SmallVector<Block *> pending{candidate.body};
  llvm::SmallPtrSet<Block *, 16> visited;
  while (!pending.empty()) {
    Block *block = pending.pop_back_val();
    if (block == candidate.wait || !visited.insert(block).second)
      continue;
    if (block == &candidate.function.getBody().front())
      return false;
    candidate.bodyBlocks.push_back(block);
    Operation *terminator = block->getTerminator();
    if (!isa<BranchOpInterface, sim::SimReturnOp>(terminator))
      return false;
    for (Block *successor : terminator->getSuccessors()) {
      if (successor == &candidate.function.getBody().front())
        return false;
      if (successor != candidate.wait)
        pending.push_back(successor);
    }
  }
  if (candidate.bodyBlocks.size() + 2 !=
      candidate.function.getBody().getBlocks().size())
    return false;
  llvm::sort(candidate.bodyBlocks, [&](Block *lhs, Block *rhs) {
    return std::distance(candidate.function.getBody().begin(),
                         Region::iterator(lhs)) <
           std::distance(candidate.function.getBody().begin(),
                         Region::iterator(rhs));
  });
  return true;
}

void collectLiveEntryPreamble(BodyFusionCandidate &candidate) {
  Block &entry = candidate.function.getBody().front();
  llvm::SmallPtrSet<Operation *, 16> needed;
  SmallVector<Value> pending;
  for (Operation &operation : entry.without_terminator())
    if (isa<sim::SimCoveragePointHitOp>(operation)) {
      needed.insert(&operation);
      llvm::append_range(pending, operation.getOperands());
    }
  pending.append(candidate.threadedEntryValues.begin(),
                 candidate.threadedEntryValues.end());
  pending.append(candidate.wait->getTerminator()->operand_begin(),
                 candidate.wait->getTerminator()->operand_end());
  for (Block *block : candidate.bodyBlocks)
    for (Operation &operation : *block)
      pending.append(operation.operand_begin(), operation.operand_end());
  while (!pending.empty()) {
    Operation *definition = pending.pop_back_val().getDefiningOp();
    if (!definition || definition->getBlock() != &entry ||
        definition == entry.getTerminator() ||
        !needed.insert(definition).second)
      continue;
    pending.append(definition->operand_begin(), definition->operand_end());
  }
  for (Operation &operation : entry.without_terminator())
    if (needed.contains(&operation))
      candidate.entryPreamble.push_back(&operation);
}

bool hasOnlyTerminationReturns(const BodyFusionCandidate &candidate) {
  for (Block *block : candidate.bodyBlocks) {
    if (!isa<sim::SimReturnOp>(block->getTerminator()))
      continue;
    bool hasPredecessor = false;
    for (Block *predecessor : block->getPredecessors()) {
      hasPredecessor = true;
      auto branch = dyn_cast<cf::CondBranchOp>(predecessor->getTerminator());
      if (!branch || branch.getTrueDest() != block ||
          !branch.getCondition()
               .getDefiningOp<sim::SimTerminationRequestedOp>())
        return false;
    }
    if (!hasPredecessor)
      return false;
  }
  return true;
}

schedule::ComputeEffectAttr
getDirectSensitivity(schedule::ComputeFragmentAttr fragment) {
  schedule::ComputeEffectAttr sensitivity;
  for (Attribute attribute : fragment.getEffects()) {
    auto effect = cast<schedule::ComputeEffectAttr>(attribute);
    if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
      continue;
    if (sensitivity)
      return {};
    sensitivity = effect;
  }
  return sensitivity;
}

/// Fold
///
///  enqueue %first to %destination
///  cond_br %condition, ^overwrite, ^continue
/// ^overwrite:
///  %second = <speculatable computation>
///  enqueue %second to %destination
///  br ^continue
///
/// to one unconditional enqueue of `select %condition, %second, %first`.
///
/// Both writes are separate update events (IEEE 1800-2023 4.6(b), 10.4.2):
/// when the condition holds, an event control can see the first value before
/// the second replaces it. Fold only a root whose intermediate NBA values are
/// unobservable (analysis::NBAMergeSafety). Restrict this to adjacent
/// accumulator sites for the same commit root and to a speculatable,
/// side-effect-free overwrite arm. Besides removing a hot branch, the resulting
/// straight-line arithmetic is suitable for downstream SLP/vector formation.
uint64_t
ifConvertConditionalNBAWrites(sim::SimFuncOp function, Block *protectedWait,
                              const analysis::NBAMergeSafety &mergeSafety) {
  uint64_t converted = 0;
  SmallVector<Block *> worklist;
  DenseSet<Block *> queued, erased;
  for (Block &block : function.getBody()) {
    worklist.push_back(&block);
    queued.insert(&block);
  }
  while (!worklist.empty()) {
    Block *sourcePtr = worklist.pop_back_val();
    queued.erase(sourcePtr);
    if (erased.contains(sourcePtr))
      continue;
    Block &source = *sourcePtr;
    auto conditional = dyn_cast<cf::CondBranchOp>(source.getTerminator());
    if (!conditional || !conditional.getTrueDestOperands().empty() ||
        !conditional.getFalseDestOperands().empty())
      continue;
    Block *overwrite = conditional.getTrueDest();
    Block *continuation = conditional.getFalseDest();
    if (overwrite == continuation || overwrite == protectedWait ||
        !llvm::hasSingleElement(overwrite->getPredecessors()) ||
        overwrite->getNumArguments() != 0)
      continue;
    auto join = dyn_cast<cf::BranchOp>(overwrite->getTerminator());
    if (!join || join.getDest() != continuation ||
        !join.getDestOperands().empty())
      continue;

    sim::SimNBAEnqueueOp first;
    for (Operation &operation : llvm::reverse(source.without_terminator())) {
      if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
        first = enqueue;
        break;
      }
    }
    if (!first || first.getClockingOutputAttr() || first.getDelay())
      continue;
    bool safeTail = true;
    for (Operation *operation = first->getNextNode();
         operation && operation != source.getTerminator();
         operation = operation->getNextNode())
      safeTail &= isa<sim::SimRefLoadOp>(operation) ||
                  (isMemoryEffectFree(operation) && isSpeculatable(operation));
    if (!safeTail)
      continue;

    sim::SimNBAEnqueueOp second;
    bool safeOverwrite = true;
    for (Operation &operation : overwrite->without_terminator()) {
      if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
        if (second)
          safeOverwrite = false;
        second = enqueue;
        continue;
      }
      safeOverwrite &=
          isMemoryEffectFree(&operation) && isSpeculatable(&operation);
    }
    if (!safeOverwrite || !second || second.getClockingOutputAttr() ||
        second.getDelay() ||
        first.getDestination() != second.getDestination() ||
        first.getValue().getType() != second.getValue().getType())
      continue;
    schedule::NBASiteAttr firstSite = schedule::getNBASite(first);
    schedule::NBASiteAttr secondSite = schedule::getNBASite(second);
    if (!firstSite || !secondSite || firstSite.getTiming() ||
        secondSite.getTiming() ||
        firstSite.getStorage() !=
            schedule::ComputeNBAStorageKind::RootAccumulator ||
        secondSite.getStorage() !=
            schedule::ComputeNBAStorageKind::RootAccumulator ||
        firstSite.getCommit() != secondSite.getCommit() ||
        !mergeSafety.commitMayMerge(firstSite.getCommit()))
      continue;

    // Move only the proven-speculatable value computation. The replacement
    // enqueue retains the later site's identity, which is the observable
    // last-write position in the static NBA plan.
    for (Operation &operation :
         llvm::make_early_inc_range(overwrite->without_terminator()))
      if (&operation != second.getOperation())
        operation.moveBefore(conditional);
    OpBuilder builder(conditional);
    Value selected = arith::SelectOp::create(
        builder, conditional.getLoc(), conditional.getCondition(),
        second.getValue(), first.getValue());
    sim::SimNBAEnqueueOp::create(builder, second.getLoc(), selected,
                                 second.getDestination(), Value{}, secondSite,
                                 IntegerAttr{});
    first.erase();
    second.erase();
    cf::BranchOp::create(builder, conditional.getLoc(), continuation);
    conditional.erase();
    erased.insert(overwrite);
    overwrite->erase();

    // Join the now-single-predecessor continuation locally. Running the
    // generic canonicalizer here would CSE rematerialized constants across
    // the coroutine suspension and incorrectly force non-frameable values
    // into the process frame.
    if (continuation != protectedWait &&
        llvm::hasSingleElement(continuation->getPredecessors()) &&
        continuation->getNumArguments() == 0) {
      cast<cf::BranchOp>(source.getTerminator()).erase();
      source.getOperations().splice(source.end(),
                                    continuation->getOperations());
      erased.insert(continuation);
      continuation->erase();
      if (queued.insert(sourcePtr).second)
        worklist.push_back(sourcePtr);
    }
    for (Block *pred : source.getPredecessors())
      if (!erased.contains(pred) && queued.insert(pred).second)
        worklist.push_back(pred);
    ++converted;
  }
  return converted;
}

std::optional<uint64_t> resolveStorageRoot(Value value) {
  llvm::SmallDenseSet<Value, 8> visited;
  while (value && visited.insert(value).second) {
    if (auto argument = dyn_cast<BlockArgument>(value)) {
      auto function =
          dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
      if (!function || argument.getOwner() != &function.getBody().front())
        return std::nullopt;
      auto descriptor = function.getArgAttrOfType<IntegerAttr>(
          argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
      if (!descriptor || descriptor.getValue().isNegative() ||
          descriptor.getValue().getBitWidth() > 64)
        return std::nullopt;
      return descriptor.getValue().getZExtValue();
    }
    Operation *definition = value.getDefiningOp();
    if (auto context = dyn_cast_or_null<sim::SimContextStorageOp>(definition))
      return context.getId();
    if (auto view = dyn_cast_or_null<sim::SimRefExtractOp>(definition))
      value = view.getInput();
    else if (auto view = dyn_cast_or_null<sim::SimRefDynExtractOp>(definition))
      value = view.getInput();
    else if (auto view = dyn_cast_or_null<sim::SimRefSubelementOp>(definition))
      value = view.getInput();
    else if (auto view =
                 dyn_cast_or_null<sim::SimRefArrayElementOp>(definition))
      value = view.getInput();
    else
      return std::nullopt;
  }
  return std::nullopt;
}

struct ExactDriverSlice {
  uint64_t id;
  uint64_t lowBit;
};

/// Resolve a driver slice before CFG capture threading obscures its static
/// provenance. The native backend validates the frozen ID/range against its
/// independently-computed layout before using it as a resolution bound.
std::optional<ExactDriverSlice> resolveExactDriverSlice(Value value) {
  uint64_t lowBit = 0;
  llvm::SmallDenseSet<Value, 8> visited;
  while (value && visited.insert(value).second) {
    if (auto argument = dyn_cast<BlockArgument>(value)) {
      auto function =
          dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
      if (!function || argument.getOwner() != &function.getBody().front())
        return std::nullopt;
      auto descriptor = function.getArgAttrOfType<IntegerAttr>(
          argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
      if (!descriptor || descriptor.getValue().isNegative() ||
          descriptor.getValue().getBitWidth() > 64)
        return std::nullopt;
      return ExactDriverSlice{descriptor.getValue().getZExtValue(), lowBit};
    }
    Operation *definition = value.getDefiningOp();
    if (auto context = dyn_cast_or_null<sim::SimContextDriverOp>(definition))
      return ExactDriverSlice{context.getId(), lowBit};
    if (auto extract = dyn_cast_or_null<sim::SimDriverExtractOp>(definition)) {
      if (extract.getLowBit() > std::numeric_limits<uint64_t>::max() - lowBit)
        return std::nullopt;
      lowBit += extract.getLowBit();
      value = extract.getInput();
      continue;
    }
    if (auto subelement =
            dyn_cast_or_null<sim::SimDriverSubelementOp>(definition)) {
      Type current = subelement.getInput().getType().getElementType();
      for (int64_t rawIndex : subelement.getIndices()) {
        if (rawIndex < 0 || static_cast<uint64_t>(rawIndex) >=
                                sim::getAggregateNumElements(current))
          return std::nullopt;
        auto child = sim::getAggregateProvenanceSubelement(
            current, static_cast<unsigned>(rawIndex));
        if (!child ||
            child->first > std::numeric_limits<uint64_t>::max() - lowBit)
          return std::nullopt;
        lowBit += child->first;
        current = sim::getAggregateElementType(current,
                                               static_cast<unsigned>(rawIndex));
      }
      value = subelement.getInput();
      continue;
    }
    return std::nullopt;
  }
  return std::nullopt;
}

/// Design-wide identity/escape facts for private static storage. Keep each
/// function's contribution so replacing a cohort does not rescan the design.
/// Remove contributions before erasing functions, and refresh rewritten
/// callers and new bodies before asking for an exclusivity proof.
struct PrivateStaticAccessIndex {
  struct FunctionFacts {
    llvm::SmallDenseSet<uint64_t, 8> accesses;
    llvm::SmallDenseSet<uint64_t, 8> unsupported;
    SmallVector<std::pair<uint64_t, StringAttr>> spawns;
    DenseMap<uint64_t, SmallVector<Value>> watches;
  };
  DenseMap<uint64_t, sim::SimStorageDeclOp> declarations;
  DenseMap<uint64_t, llvm::SmallPtrSet<Operation *, 2>> accessors;
  DenseMap<uint64_t, DenseMap<StringAttr, unsigned>> spawnTargets;
  DenseMap<uint64_t, unsigned> unsupportedUses;
  DenseMap<uint64_t, DenseMap<Operation *, SmallVector<Value>>> watches;
  DenseMap<Operation *, FunctionFacts> contributions;
  bool hasWaveformObservers = false;

  explicit PrivateStaticAccessIndex(sim::SimDesignOp design) {
    // Dump operations select canonical state through scope/depth operands,
    // without consuming a reference. Until those selections are resolved,
    // every root may be observed, even with VPI disabled (LRM 21.7).
    hasWaveformObservers =
        design
            .walk([](Operation *op) {
              return isa<sim::SimDumpVarsOp, sim::SimDumpAllOp,
                         sim::SimDumpControlOp, sim::SimDumpFlushOp,
                         sim::SimDumpPortsOp, sim::SimDumpPortsControlOp>(op)
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted();
    for (sim::SimStorageDeclOp declaration :
         design.getBody().front().getOps<sim::SimStorageDeclOp>())
      declarations.try_emplace(declaration.getId(), declaration);
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      refresh(function);
  }

  void erase(sim::SimFuncOp function) {
    auto found = contributions.find(function.getOperation());
    if (found == contributions.end())
      return;
    for (uint64_t root : found->second.accesses) {
      auto owners = accessors.find(root);
      owners->second.erase(function.getOperation());
      if (owners->second.empty())
        accessors.erase(owners);
    }
    for (uint64_t root : found->second.unsupported) {
      auto uses = unsupportedUses.find(root);
      if (--uses->second == 0)
        unsupportedUses.erase(uses);
    }
    for (const auto &[root, references] : found->second.watches) {
      auto owners = watches.find(root);
      owners->second.erase(function.getOperation());
      if (owners->second.empty())
        watches.erase(owners);
    }
    for (auto [root, target] : found->second.spawns) {
      auto targets = spawnTargets.find(root);
      auto count = targets->second.find(target);
      if (--count->second == 0)
        targets->second.erase(count);
      if (targets->second.empty())
        spawnTargets.erase(targets);
    }
    contributions.erase(found);
  }

  void refresh(sim::SimFuncOp function) {
    erase(function);
    FunctionFacts facts;
    function.walk([&](Operation *operation) {
      Value reference;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
        reference = load.getReference();
      else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
        reference = store.getReference();
      else {
        // Views are checked through their eventual users. A spawn can pass
        // a root to its exclusive accessor; any other reference consumer may
        // observe identity or state and prevents promotion.
        if (isa<sim::SimRefExtractOp, sim::SimRefDynExtractOp,
                sim::SimRefSubelementOp, sim::SimRefArrayElementOp>(operation))
          return;
        auto spawn = dyn_cast<sim::SimSpawnOp>(operation);
        for (OpOperand &use : operation->getOpOperands()) {
          Value operand = use.get();
          if (!isa<sim::RefType>(operand.getType()))
            continue;
          auto root = resolveStorageRoot(operand);
          if (!root)
            continue;
          // Watches of untouched bits need not prevent localizing disjoint
          // writes. Record their references for a range proof at the use site;
          // continuation operands and other identity consumers still escape.
          bool watch =
              isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp>(operation) &&
              use.getOperandNumber() == 0;
          if (auto any = dyn_cast<sim::SimSuspendAnyOp>(operation))
            watch = use.getOperandNumber() < any.getWatched().size();
          if (watch) {
            facts.watches[*root].push_back(operand);
            continue;
          }
          if (!spawn) {
            facts.unsupported.insert(*root);
            continue;
          }
          StringAttr target = spawn.getCalleeAttr().getAttr();
          facts.spawns.emplace_back(*root, target);
        }
        return;
      }
      auto root = resolveStorageRoot(reference);
      if (!root)
        return;
      facts.accesses.insert(*root);
    });
    for (uint64_t root : facts.accesses)
      accessors[root].insert(function.getOperation());
    for (uint64_t root : facts.unsupported)
      ++unsupportedUses[root];
    for (const auto &[root, references] : facts.watches)
      watches[root][function.getOperation()] = references;
    for (auto [root, target] : facts.spawns)
      ++spawnTargets[root][target];
    contributions.try_emplace(function.getOperation(), std::move(facts));
  }

  bool isPrivateTo(uint64_t root, sim::SimFuncOp function,
                   sim::SimFuncOp canonical = {},
                   bool allowWatches = false) const {
    auto owners = accessors.find(root);
    if (unsupportedUses.contains(root) ||
        (!allowWatches && watches.contains(root)) ||
        owners == accessors.end() ||
        !owners->second.contains(function.getOperation()) ||
        llvm::any_of(owners->second, [&](Operation *owner) {
          return owner != function.getOperation() &&
                 (!canonical || owner != canonical.getOperation());
        }))
      return false;
    auto spawn = spawnTargets.find(root);
    return spawn == spawnTargets.end() ||
           (spawn->second.size() == 1 &&
            spawn->second.contains(canonical ? canonical.getSymNameAttr()
                                             : function.getSymNameAttr()));
  }
};

/// Give activation storage typed local slots. The source may
/// initialize elements in bounded loops, so a single dominating store is not
/// sufficient to recognize these temporaries. Keep array/field views typed so
/// local-storage lowering and LLVM SROA can use native element containers.
uint64_t localizeActivationStorage(
    sim::SimFuncOp function, sim::SimFuncOp canonical,
    const PrivateStaticAccessIndex &accessIndex,
    const analysis::HandleDataflowAnalysis &designHandles,
    const analysis::ObserverWriteAnalysis &observers,
    DenseMap<Operation *, analysis::HandleFacts> &watchFacts) {
  // Ordinary function calls cannot suspend. A callee that reaches a candidate
  // through its own capture or a reference operand makes that root shared in
  // the access index, and one that writes canonical state invalidates the
  // activation summaries below. Tasks, methods, DPI and spawns stay opaque.
  if (function.isExternal() || canonical.isExternal() ||
      function
          .walk([](Operation *op) {
            return sim::isSuspensionOp(op) ||
                           analysis::mayRunForeignDesignCode(op) ||
                           isa<sim::SimTaskCallOp, sim::SimClassDirectCallOp,
                               sim::SimClassVirtualCallOp,
                               sim::SimClassVirtualTaskCallOp, sim::SimSpawnOp>(
                               op)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted())
    return 0;
  SmallVector<uint64_t> candidates;
  DenseSet<uint64_t> shared;
  DenseMap<uint64_t, SmallVector<Value>> references;
  // A root has many references, and its eligibility depends only on its
  // declaration and accessors. Decide it once.
  DenseMap<uint64_t, bool> eligibleRoots;
  auto isEligibleRoot = [&](uint64_t root, sim::SimStorageDeclOp declaration) {
    if ((declaration.getLifetime() != sim::Lifetime::Static &&
         declaration.getLifetime() != sim::Lifetime::Design) ||
        declaration.getObservability() !=
            schedule::ComputeObservabilityKind::Invisible ||
        sim::hasTransitionObservers(declaration))
      return false;
    if (!accessIndex.isPrivateTo(root, function, canonical, true)) {
      // The native evaluator executes synchronously. Coalescing publications
      // is allowed only when no event, identity or external observer can see
      // an intermediate value (LRM 4.6/4.7, 9.4.2, 10.6 and 21.7).
      if (accessIndex.unsupportedUses.contains(root) ||
          accessIndex.watches.contains(root))
        return false;
      shared.insert(root);
    }
    auto width = sim::getProvenanceSpan(declaration.getType());
    SmallVector<sim::ManagedHandleSlot> managed;
    // Scalars take a known initializer below. Other non-aggregate value
    // kinds (strings, reals, handles) keep canonical storage.
    return (sim::isAggregateType(declaration.getType()) ||
            isa<sim::LogicType, IntegerType>(declaration.getType())) &&
           width && *width && *width <= 32768 &&
           sim::getManagedHandleSlots(declaration.getType(), managed) &&
           managed.empty();
  };
  auto collect = [&](Value reference) {
    auto root = resolveStorageRoot(reference);
    if (!root || !isa<sim::RefType>(reference.getType()))
      return;
    auto declaration = accessIndex.declarations.lookup(*root);
    if (!declaration ||
        cast<sim::RefType>(reference.getType()).getElementType() !=
            declaration.getType())
      return;
    auto [eligible, inserted] = eligibleRoots.try_emplace(*root, false);
    if (inserted)
      eligible->second = isEligibleRoot(*root, declaration);
    if (!eligible->second)
      return;
    if (!references.contains(*root))
      candidates.push_back(*root);
    references[*root].push_back(reference);
  };
  for (BlockArgument argument : function.getBody().front().getArguments())
    collect(argument);
  function.walk(
      [&](sim::SimContextStorageOp storage) { collect(storage.getResult()); });
  if (candidates.empty())
    return 0;

  analysis::ActivationMemoryAnalysis activation(function, designHandles);
  if (!activation.isValid())
    return 0;
  // A later process instantiation can execute the canonical initial path
  // again. Its reads must not depend on values whose stores the evaluator
  // omits. The resumed evaluator accounts for the sole suspension edge.
  unsigned suspensions = 0;
  canonical.walk(
      [&](Operation *op) { suspensions += sim::isSuspensionOp(op); });
  if (suspensions != 1)
    return 0;
  analysis::ActivationMemoryAnalysis initial(canonical, designHandles);
  if (!initial.isValid())
    return 0;
  DenseSet<uint64_t> liveIns;
  for (const auto &range : activation.getLiveIns())
    liveIns.insert(range.root);
  for (const auto &range : initial.getLiveIns())
    liveIns.insert(range.root);
  DenseSet<uint64_t> written;
  for (const auto &range : activation.getMayWrites())
    written.insert(range.root);
  DenseSet<uint64_t> calleeReads, readRoots, repeated;
  DenseMap<uint64_t, unsigned> storeCounts;
  for (const auto &[op, ranges] : activation.getReads())
    for (const auto &range : ranges) {
      readRoots.insert(range.root);
      if (isa<sim::SimCallOp>(op))
        calleeReads.insert(range.root);
    }
  for (const auto &[op, ranges] : activation.getWrites())
    for (const auto &range : ranges)
      ++storeCounts[range.root];
  for (const auto &range : activation.getRepeatedWrites())
    repeated.insert(range.root);
  auto facts = designHandles.derive(function);
  uint64_t localized = 0;
  DenseSet<uint64_t> forwardOnly;
  for (uint64_t root : candidates) {
    bool writeBack = shared.contains(root);
    if (!written.contains(root) || (!writeBack && liveIns.contains(root)) ||
        (writeBack &&
         (calleeReads.contains(root) ||
          (!readRoots.contains(root) && storeCounts.lookup(root) <= 1 &&
           !repeated.contains(root)))))
      continue;
    // Keep every existing watch. No canonical bit it can observe may be
    // written by the localized activation. In particular, a fused matrix
    // may watch its untouched diagonal while using only off-diagonal cells.
    bool disjoint = true;
    if (auto watched = accessIndex.watches.find(root);
        watched != accessIndex.watches.end())
      for (const auto &[owner, references] : watched->second) {
        auto [it, inserted] = watchFacts.try_emplace(owner);
        if (inserted)
          it->second = designHandles.derive(cast<sim::SimFuncOp>(owner));
        for (Value reference : references) {
          auto fact = it->second.find(reference);
          if (fact == it->second.end() || !fact->second.descriptor ||
              *fact->second.descriptor != root || fact->second.dynamic ||
              fact->second.resource != schedule::ComputeResourceKind::Storage ||
              !fact->second.width ||
              fact->second.low > fact->second.rootWidth ||
              fact->second.width > fact->second.rootWidth - fact->second.low) {
            disjoint = false;
            break;
          }
          for (const auto &write : activation.getMayWrites())
            if (write.root == root &&
                write.low < fact->second.low + fact->second.width &&
                fact->second.low < write.low + write.width)
              disjoint = false;
        }
      }
    if (!disjoint)
      continue;
    if (!llvm::all_of(references[root], [&](Value reference) {
          auto fact = facts.find(reference);
          return fact != facts.end() && !fact->second.dynamic &&
                 fact->second.low == 0 &&
                 fact->second.width == fact->second.rootWidth;
        }))
      continue;
    auto declaration = accessIndex.declarations.lookup(root);
    Type type = declaration.getType();
    uint64_t width = *sim::getProvenanceSpan(type);
    bool fullyWritten =
        llvm::any_of(activation.getMustWrites(), [&](const auto &range) {
          return range.root == root && range.low == 0 && range.width == width;
        });
    if (writeBack && width > 512 && !fullyWritten) {
      // A sparse update must not acquire a whole-memory load and write-back.
      // The dense must-value analysis can still remove redundant loads while
      // retaining every canonical store in source order.
      forwardOnly.insert(root);
      continue;
    }
    SmallVector<std::pair<OpOperand *, Value>> uses;
    Value canonicalReference, context;
    for (Value argument : function.getBody().front().getArguments())
      if (isa<sim::ContextType>(argument.getType()))
        context = argument;
    for (Value reference : references[root]) {
      if (auto argument = dyn_cast<BlockArgument>(reference);
          argument && argument.getOwner() == &function.getBody().front())
        canonicalReference = reference;
      for (OpOperand &use : reference.getUses())
        uses.emplace_back(&use, reference);
    }
    if (writeBack && !canonicalReference && !context)
      continue;
    OpBuilder builder(function.getContext());
    builder.setInsertionPointToStart(&function.getBody().front());
    Operation *createdReference = nullptr;
    if (writeBack && !canonicalReference) {
      auto reference = sim::SimContextStorageOp::create(
          builder, declaration.getLoc(),
          sim::RefType::get(function.getContext(), type), context, root);
      canonicalReference = reference;
      createdReference = reference;
    }
    // A shared root needs its incoming value unless every bit is overwritten
    // on every exit and no earlier read observes it. Private initializers are
    // unobservable under the write-before-read proof above; known zero bits
    // keep them from weakening the state-domain facts of later reads.
    Value initial;
    if (writeBack && (liveIns.contains(root) || !fullyWritten))
      initial = sim::SimRefLoadOp::create(builder, declaration.getLoc(), type,
                                          canonicalReference);
    else if (FailureOr<Value> zero =
                 sim::materializeKnownZero(builder, declaration.getLoc(), type);
             succeeded(zero))
      initial = *zero;
    else
      initial = sim::SimAggregateDefaultOp::create(builder,
                                                   declaration.getLoc(), type);
    auto local = sim::SimRefAllocOp::create(
        builder, declaration.getLoc(),
        sim::RefType::get(function.getContext(), declaration.getType()),
        initial);
    for (auto [use, original] : uses)
      use->set(local.getResult());
    // Use the lowering's reference-family proof as well as the memory proof.
    // A tagged-union view or clipped dynamic slice may require runtime-owned
    // storage even when the value is activation-private. The function has no
    // suspension (checked above) and gains none here, so no family can live
    // across one: the coroutine classification equals the invocation one
    // without searching the function for suspensions again.
    if (!analysis::LocalStorageAnalysis::isLocal(
            local, analysis::LocalStorageAnalysis::Lifetime::Coroutine)) {
      for (auto [use, original] : uses)
        use->set(original);
      local.erase();
      // The initializer may be a tree of zero elements; erase all of it.
      SmallVector<Operation *> dead{initial.getDefiningOp()};
      llvm::SmallPtrSet<Operation *, 8> erased;
      while (!dead.empty()) {
        Operation *operation = dead.pop_back_val();
        if (!operation || operation == createdReference ||
            erased.contains(operation) || !isOpTriviallyDead(operation))
          continue;
        for (Value operand : operation->getOperands())
          dead.push_back(operand.getDefiningOp());
        erased.insert(operation);
        operation->erase();
      }
      if (createdReference)
        createdReference->erase();
      continue;
    }
    if (writeBack)
      function.walk([&](sim::SimReturnOp exit) {
        builder.setInsertionPoint(exit);
        Value final =
            sim::SimRefLoadOp::create(builder, exit.getLoc(), type, local);
        sim::SimRefStoreOp::create(builder, exit.getLoc(), final,
                                   canonicalReference);
      });
    ++localized;
  }
  if (!forwardOnly.empty()) {
    localized += sim::forwardSourceMemoryLoads(
        function, /*canonicalWrites=*/true,
        [&](Operation *operation) {
          auto root = resolveStorageRoot(
              cast<sim::SimRefLoadOp>(operation).getReference());
          return root && forwardOnly.contains(*root);
        },
        &designHandles, &observers);
  }
  return localized;
}

uint64_t localizePrivateEvalStorage(sim::SimDesignOp design) {
  PrivateStaticAccessIndex accessIndex(design);
  if (accessIndex.hasWaveformObservers)
    return 0;
  SymbolTable symbols(design);
  DenseMap<Operation *, analysis::HandleFacts> watchFacts;
  // Localization rewrites function bodies only, so one driver index serves
  // every eval body.
  analysis::HandleDataflowAnalysis designHandles(design);
  designHandles.prepare(design);
  analysis::ObserverWriteAnalysis observers(design, designHandles);
  uint64_t localized = 0;
  for (sim::SimFuncOp canonical :
       design.getBody().front().getOps<sim::SimFuncOp>())
    if (auto body = schedule::get<schedule::Field::EvalBody>(canonical))
      if (auto function = symbols.lookup<sim::SimFuncOp>(body.getValue());
          function &&
          schedule::has<schedule::Field::EvalBorrowedCaptures>(function))
        localized += localizeActivationStorage(function, canonical, accessIndex,
                                               designHandles, observers,
                                               watchFacts);
  return localized;
}

class LocalizePrivateEvalStoragePass final
    : public impl::LocalizePrivateEvalStoragePassBase<
          LocalizePrivateEvalStoragePass> {
  Statistic localizedRoots{this, "localized-roots",
                           "Activation storage and load rewrites"};

  void runOnOperation() final {
    uint64_t changed = localizePrivateEvalStorage(getOperation());
    localizedRoots += changed;
    if (!changed) {
      markAllAnalysesPreserved();
      return;
    }
    // The canonical actor and its continuation identity are unchanged. Only
    // the evaluator's storage effects need to be recomputed.
    sim::forEachDesignOp(getOperation(), [](sim::SimFuncOp function) {
      if (schedule::has<schedule::Field::EvalBorrowedCaptures>(function)) {
        function.removeEffectSummaryAttr();
        function.removeFragmentAbiAttr();
      }
    });
    getOperation().removeComputeGraphAttr();
  }
};

/// Destructure closed slots accessed exclusively through static fields. Whole
/// aggregate accesses should first use whole-value mem2reg; mixed accesses keep
/// their native storage instead of reconstructing an aggregate from field phis.
class DestructureEvalFieldsPass final
    : public impl::DestructureEvalFieldsPassBase<DestructureEvalFieldsPass> {
public:
  using Base::Base;

  void runOnOperation() final {
    auto function = getOperation();
    DataLayout layout = DataLayout::closest(function);
    OpBuilder builder(&getContext());
    bool changed = false, progress;
    do {
      progress = false;
      analysis::LocalStorageAnalysis locals(function);
      SmallVector<sim::SimRefAllocOp> allocations;
      function.walk([&](sim::SimRefAllocOp op) { allocations.push_back(op); });
      for (auto allocation : allocations) {
        if (!locals.lookup(allocation.getResult()))
          continue;
        SmallVector<sim::SimRefSubelementOp> views;
        bool fieldOnly = true;
        for (Operation *user : allocation.getResult().getUsers()) {
          auto view = dyn_cast<sim::SimRefSubelementOp>(user);
          if (!view) {
            fieldOnly = false;
            break;
          }
          views.push_back(view);
        }
        if (!fieldOnly || views.empty())
          continue;
        // Splitting a field forwarded through a reference phi can turn one
        // local root into several possible roots. Keep such families intact,
        // as well as dynamically selected fields and other address users.
        SmallVector<Value> references{allocation.getResult()};
        bool staticAccesses = true;
        while (!references.empty() && staticAccesses) {
          Value reference = references.pop_back_val();
          for (Operation *user : reference.getUsers()) {
            if (isa<sim::SimRefSubelementOp, sim::SimRefExtractOp>(user)) {
              references.push_back(user->getResult(0));
              continue;
            }
            if (auto load = dyn_cast<sim::SimRefLoadOp>(user);
                load && load.getReference() == reference)
              continue;
            if (auto store = dyn_cast<sim::SimRefStoreOp>(user);
                store && store.getReference() == reference)
              continue;
            staticAccesses = false;
            break;
          }
        }
        if (!staticAccesses)
          continue;
        auto slots = allocation.getDestructurableSlots();
        if (slots.size() != 1)
          continue;
        auto &slot = slots.front();
        llvm::SmallPtrSet<Attribute, 8> usedIndices;
        SmallVector<MemorySlot> safeUses;
        if (llvm::any_of(views, [&](auto view) {
              return !view.canRewire(slot, usedIndices, safeUses, layout);
            }))
          continue;
        // canRewire reports descendant slots whose accessor contracts must
        // also be checked. Privacy and the static-field policy do not replace
        // those type/layout checks. Copy the slot before interfaces append to
        // safeUses, which can reallocate its storage.
        bool safeAccesses = true;
        for (size_t index = 0; index < safeUses.size() && safeAccesses;
             ++index) {
          MemorySlot use = safeUses[index];
          for (Operation *user : use.ptr.getUsers()) {
            auto accessor = dyn_cast<SafeMemorySlotAccessOpInterface>(user);
            if (!accessor || failed(accessor.ensureOnlySafeAccesses(
                                 use, safeUses, layout))) {
              safeAccesses = false;
              break;
            }
          }
        }
        if (!safeAccesses)
          continue;
        // Reuse the slot interfaces for initialization, layout and rewiring.
        builder.setInsertionPoint(allocation);
        SmallVector<DestructurableAllocationOpInterface> children;
        auto subslots =
            allocation.destructure(slot, usedIndices, builder, children);
        for (auto view : views) {
          builder.setInsertionPoint(view);
          view.rewire(slot, subslots, builder, layout);
          view.erase();
        }
        allocation.handleDestructuringComplete(slot, builder);
        progress = changed = true;
      }
      // Recheck the policy on newly created children rather than recursively
      // decomposing children that now have whole-value users.
    } while (progress);
    if (!changed)
      markAllAnalysesPreserved();
  }
};

/// Promotes one borrowed evaluator body. PromoteEvalStoragePass runs it as a
/// nested pipeline so MLIR promotes independent bodies concurrently; other
/// functions are left untouched.
class PromoteEvalFunctionPass final
    : public impl::PromoteEvalFunctionPassBase<PromoteEvalFunctionPass> {
public:
  using Base::Base;
  struct Counters {
    std::atomic<uint64_t> before{0}, after{0};
  };
  PromoteEvalFunctionPass() = default;
  PromoteEvalFunctionPass(const OpPassManager &promotion, Counters &counters)
      : promotion(promotion), counters(&counters) {}
  PromoteEvalFunctionPass(const PromoteEvalFunctionPass &other)
      : Base(other), promotion(other.promotion), counters(other.counters) {}

  void runOnOperation() final {
    sim::SimFuncOp function = getOperation();
    if (!counters) {
      function.emitError(
          "evaluator function promotion requires parent pass state");
      return signalPassFailure();
    }
    uint64_t slots = 0;
    if (schedule::has<schedule::Field::EvalBorrowedCaptures>(function))
      function.walk([&](sim::SimRefAllocOp) { ++slots; });
    if (!slots) {
      markAllAnalysesPreserved();
      return;
    }
    if (failed(runPipeline(promotion, function)))
      return signalPassFailure();
    uint64_t after = 0;
    function.walk([&](sim::SimRefAllocOp) { ++after; });
    function.removeEffectSummaryAttr();
    function.removeFragmentAbiAttr();
    counters->before += slots;
    counters->after += after;
  }

private:
  OpPassManager promotion{sim::SimFuncOp::getOperationName()};
  Counters *counters = nullptr;
};

class PromoteEvalStoragePass final
    : public impl::PromoteEvalStoragePassBase<PromoteEvalStoragePass> {
public:
  using Base = impl::PromoteEvalStoragePassBase<PromoteEvalStoragePass>;
  using Base::Base;
  PromoteEvalStoragePass(const PromoteEvalStoragePass &other)
      : Base(other), promotion(other.promotion) {}

  static OpPassManager buildPromotionPipeline() {
    OpPassManager pipeline(sim::SimFuncOp::getOperationName());
    // Expose concrete roots while joined aggregate loads are still compact.
    // SROA can expand one whole load into many field loads, making a reference
    // join too expensive for the bounded native specialization pass.
    SpecializeReferenceJoinsPassOptions joins;
    joins.nativeBodiesOnly = true;
    pipeline.addPass(createSpecializeReferenceJoinsPass(joins));
    // Preserve separate static reference identities. Merging identical blocks,
    // which this pass leaves out, can introduce reference phis that later NBA
    // lowering cannot resolve.
    TalosCanonicalizePassOptions bottomUp{/*topDown=*/false};
    pipeline.addPass(createTalosCanonicalizePass(bottomUp));
    pipeline.addPass(createTalosSimPromoteLocalViewsPass());
    // Promote whole values before splitting slots. Packed words and aggregate
    // copies can already be SSA; decomposing them first creates field phis and
    // reconstructs values that were available as one reaching definition.
    pipeline.addPass(createMem2Reg());
    pipeline.addPass(createDestructureEvalFieldsPass());
    pipeline.addPass(createTalosSimPromoteLocalViewsPass());
    pipeline.addPass(createMem2Reg());
    pipeline.addPass(createTalosCanonicalizePass(bottomUp));
    pipeline.addPass(createCSEPass());
    return pipeline;
  }

  LogicalResult initialize(MLIRContext *) override {
    promotion = buildPromotionPipeline();
    return success();
  }

  void getDependentDialects(DialectRegistry &registry) const override {
    Base::getDependentDialects(registry);
    buildPromotionPipeline().getDependentDialects(registry);
  }

  void runOnOperation() final {
    PromoteEvalFunctionPass::Counters counters;
    OpPassManager functions(sim::SimDesignOp::getOperationName());
    functions.nest<sim::SimFuncOp>().addPass(
        std::make_unique<PromoteEvalFunctionPass>(promotion, counters));
    if (failed(runPipeline(functions, getOperation())))
      return signalPassFailure();
    uint64_t before = counters.before, after = counters.after;
    inputSlots += before;
    remainingSlots += after;
    if (native::has<native::DebugTiming>(
            getOperation()->getParentOfType<ModuleOp>()))
      llvm::errs() << "talos eval storage promotion: slots-before=" << before
                   << " slots-after=" << after << '\n';
    if (before)
      getOperation().removeComputeGraphAttr();
    else
      markAllAnalysesPreserved();
  }

private:
  OpPassManager promotion;
  Statistic inputSlots{this, "slots-before",
                       "Local evaluator slots before SSA promotion"};
  Statistic remainingSlots{this, "slots-after",
                           "Local evaluator slots after SSA promotion"};
};

/// Remove invisible write-only storage, then promote a static procedure
/// temporary when this fused function is its sole
/// executable accessor and one store dominates every read. Such a declaration
/// is state only because its source-level lifetime spans activations; if every
/// activation overwrites it before use, retaining the canonical store would
/// add a signal-transition publication with no observer or semantic consumer.
uint64_t
promotePrivateStaticTemporaries(sim::SimFuncOp function,
                                const PrivateStaticAccessIndex &accessIndex,
                                bool markDormantTier1 = false) {
  if (accessIndex.hasWaveformObservers)
    return 0;
  // Reentry prevents forwarding a stored value across calls. It cannot make
  // an exclusively accessed, invisible, write-only root observable: there is
  // no read even in another invocation, and escaped references are excluded
  // by the design-wide index. Keep these two proofs separate.
  bool mayReenter =
      function
          .walk([](Operation *operation) {
            return analysis::mayRunForeignDesignCode(operation) ||
                           isa<sim::SimCallOp, sim::SimTaskCallOp,
                               sim::SimClassDirectCallOp,
                               sim::SimClassVirtualCallOp,
                               sim::SimClassVirtualTaskCallOp, sim::SimSpawnOp>(
                               operation)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted();

  DenseMap<uint64_t, SmallVector<sim::SimRefLoadOp>> loads;
  DenseMap<uint64_t, SmallVector<sim::SimRefStoreOp>> stores;
  function.walk([&](Operation *operation) {
    Value reference;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
      reference = load.getReference();
    else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
      reference = store.getReference();
    else
      return;
    auto root = resolveStorageRoot(reference);
    if (!root)
      return;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
      loads[*root].push_back(load);
    else
      stores[*root].push_back(cast<sim::SimRefStoreOp>(operation));
  });

  DominanceInfo dominance(function);
  SmallVector<Operation *> definitions;
  for (auto &[descriptor, rootStores] : stores)
    if (rootStores.size() == 1)
      definitions.push_back(rootStores.front().getOperation());
  analysis::MustDefinitionAnalysis activationDefinitions(
      function, definitions,
      [](Operation *op) { return sim::isTypedSuspensionOp(op); });

  uint64_t promoted = 0;
  for (auto &[descriptor, rootStores] : stores) {
    auto declaration = accessIndex.declarations.lookup(descriptor);
    auto rootLoads = loads.find(descriptor);
    if (!declaration || !accessIndex.isPrivateTo(descriptor, function) ||
        sim::hasTransitionObservers(declaration))
      continue;
    std::optional<schedule::ComputeObservabilityKind> observability =
        declaration.getObservability();
    if (!observability ||
        *observability ==
            schedule::ComputeObservabilityKind::ExternallyWritable)
      continue;
    // Source-memory forwarding can remove the final read of an intermediate
    // port or temporary. Its stores then have no consumer, including a change
    // waiter: the access index rejects every non-load/store reference use.
    // Keep readable VPI state and all roots whose identity can escape. This
    // removes whole logical writes before packed value/mask and publication
    // lowering, without changing any remaining event (LRM 4.5--4.7).
    if (rootLoads == loads.end() || rootLoads->second.empty()) {
      if (*observability == schedule::ComputeObservabilityKind::Invisible &&
          llvm::all_of(rootStores, [](sim::SimRefStoreOp store) {
            return sim::getPackedWidth(store.getValue().getType()).has_value();
          })) {
        promoted += rootStores.size();
        for (sim::SimRefStoreOp store : rootStores)
          store.erase();
      }
      continue;
    }
    // A dominating store and exclusive accessor identity alone do not prove
    // that its value survives recursive or foreign reentry. Retry forwarding
    // after inlining rather than assuming a call cannot overwrite the cell.
    if (mayReenter || rootStores.size() != 1 ||
        declaration.getLifetime() != sim::Lifetime::Static)
      continue;
    sim::SimRefStoreOp store = rootStores.front();
    Value rootReference = store.getReference();
    std::optional<unsigned> totalWidth =
        sim::getPackedWidth(store.getValue().getType());
    if (!totalWidth || *totalWidth == 0)
      continue;

    // Accept only a tree of static subelement views, loads, and the one
    // dominating store. This excludes escapes, NBA destinations, dynamic
    // indexing, and any use whose identity could be observed elsewhere.
    llvm::SetVector<Value> family;
    family.insert(rootReference);
    bool closed = true;
    for (size_t index = 0; index < family.size() && closed; ++index) {
      for (OpOperand &use : family[index].getUses()) {
        Operation *user = use.getOwner();
        if (auto view = dyn_cast<sim::SimRefSubelementOp>(user)) {
          family.insert(view.getResult());
          continue;
        }
        if (isa<sim::SimRefLoadOp>(user) || user == store.getOperation())
          continue;
        closed = false;
        break;
      }
    }
    if (!closed ||
        !llvm::all_of(rootLoads->second, [&](sim::SimRefLoadOp load) {
          return dominance.dominates(store.getOperation(),
                                     load.getOperation()) &&
                 family.contains(load.getReference()) &&
                 activationDefinitions.containsBefore(store, load);
        }))
      continue;

    auto getPackedPath =
        [&](Value reference) -> std::optional<SmallVector<int64_t>> {
      SmallVector<sim::SimRefSubelementOp> path;
      Value current = reference;
      while (current != rootReference) {
        auto view = current.getDefiningOp<sim::SimRefSubelementOp>();
        if (!view)
          return std::nullopt;
        path.push_back(view);
        current = view.getInput();
      }
      SmallVector<int64_t> indices;
      Type type = store.getValue().getType();
      for (sim::SimRefSubelementOp view : llvm::reverse(path)) {
        for (int64_t index : view.getIndices()) {
          // Union reference views and active-member value extraction have
          // different rules. Keep them in storage until that equivalence is
          // proved, rather than treating a union like a struct.
          if (index < 0 || isa<sim::PackedUnionType>(type))
            return std::nullopt;
          type =
              sim::getAggregateElementType(type, static_cast<unsigned>(index));
          if (!type || !sim::getPackedWidth(type))
            return std::nullopt;
          indices.push_back(index);
        }
      }
      if (type != cast<sim::RefType>(reference.getType()).getElementType())
        return std::nullopt;
      return indices;
    };

    SmallVector<std::pair<sim::SimRefLoadOp, SmallVector<int64_t>>>
        replacements;
    bool representable = true;
    for (sim::SimRefLoadOp load : rootLoads->second) {
      auto selected = getPackedPath(load.getReference());
      if (!selected) {
        representable = false;
        break;
      }
      replacements.push_back({load, *selected});
    }
    if (!representable)
      continue;

    for (auto &[load, indices] : replacements) {
      OpBuilder builder(load);
      // Follow the same typed subelement path in SSA. Packed lowering retains
      // both value and unknown planes, including wide and mixed-domain
      // aggregates; integer shifts here would silently lose X/Z information.
      Value replacement = store.getValue();
      for (int64_t index : indices)
        replacement = sim::SimAggregateExtractOp::create(
            builder, load.getLoc(),
            sim::getAggregateElementType(replacement.getType(),
                                         static_cast<unsigned>(index)),
            replacement, index);
      load.getResult().replaceAllUsesWith(replacement);
      load.erase();
    }
    // Read-only VPI must observe the last procedural value at a safe point, so
    // retain its one canonical store while forwarding all intra-activation
    // loads from the dominating SSA value. Invisible state can discard both
    // the store and the now-dead reference-view family.
    if (*observability == schedule::ComputeObservabilityKind::Invisible) {
      store.erase();
      for (Value reference : llvm::reverse(family))
        if (Operation *definition = reference.getDefiningOp();
            definition && definition->use_empty())
          definition->erase();
    } else if (markDormantTier1)
      ::talos::schedule::set<schedule::metadata::evalDiscardableStore>(
          store, UnitAttr::get(function.getContext()));
    ++promoted;
  }
  return promoted;
}

/// Remove stores that are needed only by the canonical read-observable body
/// from dormant eval clones, then erase the transient marker everywhere.  The
/// marker is assigned only after the promotion proof has established that the
/// reference family is private and every activation forwards reads from the
/// dominating SSA value.
void finalizeDormantTier1Stores(sim::SimDesignOp design) {
  SmallVector<sim::SimFuncOp> evalBodies;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    if (::talos::schedule::has<::talos::schedule::Field::EvalBorrowedCaptures>(
            function))
      evalBodies.push_back(function);

  for (sim::SimFuncOp evalBody : evalBodies) {
    SmallVector<sim::SimRefStoreOp> stores;
    evalBody.walk([&](sim::SimRefStoreOp store) {
      if (::talos::schedule::has<schedule::metadata::evalDiscardableStore>(
              store))
        stores.push_back(store);
    });
    for (sim::SimRefStoreOp store : stores)
      store.erase();

    // Match the ordinary Invisible-state cleanup structurally. Loads were
    // already forwarded by the promotion proof, so erasing dead subelement
    // views backwards through a worklist removes every dead view chain.
    auto isDeadRefView = [](Operation *operation) {
      return isa<sim::SimContextStorageOp, sim::SimRefExtractOp,
                 sim::SimRefDynExtractOp, sim::SimRefSubelementOp,
                 sim::SimRefArrayElementOp>(operation) &&
             operation->getNumResults() == 1 && operation->use_empty();
    };
    SmallVector<Operation *> deadViews;
    DenseSet<Operation *> queuedViews;
    evalBody.walk([&](Operation *operation) {
      if (isDeadRefView(operation) && queuedViews.insert(operation).second)
        deadViews.push_back(operation);
    });
    while (!deadViews.empty()) {
      Operation *operation = deadViews.pop_back_val();
      SmallVector<Operation *, 4> defs;
      for (Value operand : operation->getOperands())
        if (Operation *def = operand.getDefiningOp())
          defs.push_back(def);
      operation->erase();
      for (Operation *def : defs)
        if (isDeadRefView(def) && queuedViews.insert(def).second)
          deadViews.push_back(def);
    }
  }

  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    // Canonical function helpers are cloned into a private eval call closure
    // later. Keep their proof marker until that specialization consumes it;
    // every actor/coroutine canonical body is complete here and must not leak
    // the transient marker into emitted Simulation IR.
    if (!::talos::schedule::has<::talos::schedule::Field::EvalBorrowedCaptures>(
            function) &&
        function.getEntryKind() == sim::EntryKind::Function)
      continue;
    function.walk([&](sim::SimRefStoreOp store) {
      ::talos::schedule::remove<schedule::metadata::evalDiscardableStore>(
          store);
    });
  }
}

/// Share branch conditions whose complete expression trees are structurally
/// identical and read only storage roots that this fused activation cannot
/// update immediately. NBA enqueues do not modify canonical state until the
/// barrier, so they do not invalidate such a condition. The shared value is
/// computed at the start of `bodyEntry`: a value that only exists later, such
/// as the counter of a loop in the body, makes a condition unstable.
uint64_t shareStableBranchConditions(sim::SimFuncOp function,
                                     Block *bodyEntry) {
  // A remaining call can mutate a captured root even when the fused body has
  // no direct store. Avoid hoisting loads across calls until interprocedural
  // mod/ref information is available here.
  bool hasCalls = false;
  function.walk([&](sim::SimCallOp) { hasCalls = true; });
  if (hasCalls)
    return 0;

  llvm::SmallDenseSet<uint64_t, 8> writtenRoots;
  function.walk([&](sim::SimRefStoreOp store) {
    if (std::optional<uint64_t> root = resolveStorageRoot(store.getReference()))
      writtenRoots.insert(*root);
  });

  llvm::DenseMap<Value, bool> stableCache;
  std::function<bool(Value)> isStable = [&](Value value) {
    if (auto argument = dyn_cast<BlockArgument>(value))
      return argument.getOwner() == bodyEntry ||
             argument.getOwner() == &function.getBody().front();
    if (auto cached = stableCache.find(value); cached != stableCache.end())
      return cached->second;
    Operation *definition = value.getDefiningOp();
    bool stable = false;
    if (auto load = dyn_cast_or_null<sim::SimRefLoadOp>(definition)) {
      std::optional<uint64_t> root = resolveStorageRoot(load.getReference());
      // The reference may select an element by an index of its own.
      stable = root && !writtenRoots.contains(*root) &&
               isStable(load.getReference());
    } else if (definition && definition->getNumRegions() == 0 &&
               definition->getNumResults() == 1 &&
               isMemoryEffectFree(definition) && isSpeculatable(definition)) {
      stable = llvm::all_of(definition->getOperands(), isStable);
    }
    stableCache[value] = stable;
    return stable;
  };

  using ValuePair = std::pair<Value, Value>;
  llvm::DenseMap<ValuePair, bool> equivalentCache;
  std::function<bool(Value, Value)> equivalent = [&](Value lhs, Value rhs) {
    if (lhs == rhs)
      return true;
    ValuePair pair{lhs, rhs};
    if (auto cached = equivalentCache.find(pair);
        cached != equivalentCache.end())
      return cached->second;
    Operation *left = lhs.getDefiningOp();
    Operation *right = rhs.getDefiningOp();
    bool same = left && right && left->getName() == right->getName() &&
                left->getAttrs() == right->getAttrs() &&
                left->getResultTypes() == right->getResultTypes() &&
                left->getNumOperands() == right->getNumOperands();
    if (same) {
      if (auto leftLoad = dyn_cast<sim::SimRefLoadOp>(left)) {
        auto rightLoad = cast<sim::SimRefLoadOp>(right);
        same = leftLoad.getReference() == rightLoad.getReference();
      } else {
        for (auto [leftOperand, rightOperand] :
             llvm::zip_equal(left->getOperands(), right->getOperands()))
          same &= equivalent(leftOperand, rightOperand);
      }
    }
    equivalentCache[pair] = same;
    return same;
  };

  SmallVector<cf::CondBranchOp> branches;
  function.walk([&](cf::CondBranchOp branch) {
    if (isStable(branch.getCondition()))
      branches.push_back(branch);
  });
  SmallVector<SmallVector<cf::CondBranchOp>> groups;
  for (cf::CondBranchOp branch : branches) {
    auto group = llvm::find_if(groups, [&](auto &candidate) {
      return equivalent(candidate.front().getCondition(),
                        branch.getCondition());
    });
    if (group == groups.end())
      groups.push_back({branch});
    else
      group->push_back(branch);
  }

  uint64_t shared = 0;
  OpBuilder builder = OpBuilder::atBlockBegin(bodyEntry);
  for (auto &group : groups) {
    if (group.size() < 2)
      continue;
    IRMapping mapping;
    std::function<Value(Value)> cloneTree = [&](Value value) -> Value {
      if (isa<BlockArgument>(value))
        return value;
      if (Value mapped = mapping.lookupOrNull(value))
        return mapped;
      Operation *definition = value.getDefiningOp();
      for (Value operand : definition->getOperands())
        (void)cloneTree(operand);
      Operation *cloned = builder.clone(*definition, mapping);
      return cloned->getResult(0);
    };
    Value common = cloneTree(group.front().getCondition());
    for (cf::CondBranchOp branch : group)
      branch.getConditionMutable().assign(common);
    shared += group.size() - 1;
  }
  return shared;
}

/// Whether [low, high) of a value of `type` holds only storage padding: bits
/// between or after the children of a laid-out unpacked aggregate that belong
/// to no element. Such bits never change, so a watch over them adds no event
/// (IEEE 1800-2023 9.4.2).
bool spansOnlyPadding(Type type, uint64_t low, uint64_t high) {
  if (low >= high)
    return true;
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return false;
  // Only bits inside the value can be padding.
  auto span = sim::getProvenanceSpan(type);
  if (!span || high > *span)
    return false;
  Attribute layout = isa<sim::UnpackedArrayType>(type)
                         ? cast<sim::UnpackedArrayType>(type).getLayout()
                         : cast<sim::UnpackedStructType>(type).getLayout();
  if (!isa_and_nonnull<sim::StorageLayoutAttr>(layout))
    return false;
  unsigned first = 0, count = sim::getAggregateNumElements(type);
  // Array elements sit at ordinal * stride, so skip those that end before
  // `low`, as appendWatchRange does.
  if (isa<sim::UnpackedArrayType>(type) && count > 1) {
    auto second = sim::getAggregateProvenanceSubelement(type, 1);
    if (!second || !second->first)
      return false;
    first = std::min<uint64_t>(count, low / second->first);
  }
  for (unsigned index = first; index < count; ++index) {
    auto child = sim::getAggregateProvenanceSubelement(type, index);
    if (!child)
      return false;
    if (child->first >= high)
      break;
    uint64_t begin = std::max(low, child->first);
    uint64_t end = std::min(high, child->first + child->second);
    if (begin < end &&
        !spansOnlyPadding(sim::getAggregateElementType(type, index),
                          begin - child->first, end - child->first))
      return false;
  }
  return true;
}

/// Sort `ranges`, which are offsets into a handle of `type` shifted by
/// `base`, and merge ranges that overlap, touch, or are separated only by
/// padding. A watch of the merged ranges observes exactly the same logical
/// bits, with far fewer views when padding splits every element.
void mergeWatchRanges(Type type, uint64_t base,
                      SmallVectorImpl<std::pair<uint64_t, uint64_t>> &ranges) {
  llvm::sort(ranges);
  Type element = type;
  if (auto reference = dyn_cast<sim::RefType>(type))
    element = reference.getElementType();
  SmallVector<std::pair<uint64_t, uint64_t>> merged;
  for (auto range : ranges) {
    if (!merged.empty() &&
        (range.first <= merged.back().second ||
         spansOnlyPadding(element, merged.back().second - base,
                          range.first - base))) {
      merged.back().second = std::max(merged.back().second, range.second);
      continue;
    }
    merged.push_back(range);
  }
  // Leading and trailing padding of the handle joins its neighbor too, so a
  // range covering every logical bit becomes a whole-handle watch.
  if (auto span = sim::getProvenanceSpan(element); span && !merged.empty()) {
    if (merged.front().first > base &&
        spansOnlyPadding(element, 0, merged.front().first - base))
      merged.front().first = base;
    if (merged.back().second < base + *span &&
        spansOnlyPadding(element, merged.back().second - base, *span))
      merged.back().second = base + *span;
  }
  ranges.assign(merged.begin(), merged.end());
}

/// Represent an exact external sensitivity interval with existing typed views.
/// Unpacked aggregate offsets use the same structural layout as provenance;
/// packed leaves use bit extracts. Explicit ABI padding has no logical value
/// to watch. Unsupported layouts reject the transaction instead of widening a
/// watch back across internal publications.
LogicalResult appendWatchRange(OpBuilder &builder, Location loc, Value handle,
                               uint64_t low, uint64_t width,
                               SmallVectorImpl<Value> &watched,
                               uint64_t &budget) {
  if (isa<sim::NetType>(handle.getType())) {
    auto span = sim::getProvenanceSpan(handle.getType());
    if (!span || low > *span || !width || width > *span - low || !budget)
      return failure();
    --budget;
    if (low || width != *span) {
      Type scalar = sim::getPackedScalarType(
          cast<sim::NetType>(handle.getType()).getElementType());
      if (!scalar || width > UINT_MAX)
        return failure();
      Type slice = isa<IntegerType>(scalar)
                       ? Type(builder.getIntegerType(width))
                       : Type(sim::LogicType::get(builder.getContext(), width));
      handle = sim::SimNetExtractOp::create(
          builder, loc, sim::NetType::get(builder.getContext(), slice), handle,
          low);
    }
    watched.push_back(handle);
    return success();
  }
  Type type = cast<sim::RefType>(handle.getType()).getElementType();
  auto span = sim::getProvenanceSpan(type);
  if (!span || low > *span || !width || width > *span - low || !budget)
    return failure();
  if (!low && width == *span) {
    --budget;
    watched.push_back(handle);
    return success();
  }
  if (Type scalar = sim::getPackedScalarType(type)) {
    if (width > UINT_MAX)
      return failure();
    Type slice = isa<IntegerType>(scalar)
                     ? Type(builder.getIntegerType(width))
                     : Type(sim::LogicType::get(builder.getContext(), width));
    watched.push_back(sim::SimRefExtractOp::create(
        builder, loc, sim::RefType::get(builder.getContext(), slice), handle,
        low));
    --budget;
    return success();
  }
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return failure();
  unsigned first = 0, count = sim::getAggregateNumElements(type);
  if (isa<sim::UnpackedArrayType>(type) && count > 1) {
    auto second = sim::getAggregateProvenanceSubelement(type, 1);
    if (!second || !second->first)
      return failure();
    first = std::min<uint64_t>(count, low / second->first);
  }
  uint64_t covered = 0;
  for (unsigned index = first; index < count; ++index) {
    auto child = sim::getAggregateProvenanceSubelement(type, index);
    if (!child)
      return failure();
    if (child->first >= low + width)
      break;
    uint64_t begin = std::max(low, child->first);
    uint64_t end = std::min(low + width, child->first + child->second);
    if (begin >= end)
      continue;
    if (!budget)
      return failure();
    --budget;
    Value view = sim::SimRefSubelementOp::create(
        builder, loc,
        sim::RefType::get(builder.getContext(),
                          sim::getAggregateElementType(type, index)),
        handle, builder.getDenseI64ArrayAttr({static_cast<int64_t>(index)}));
    if (failed(appendWatchRange(builder, loc, view, begin - child->first,
                                end - begin, watched, budget)))
      return failure();
    covered += end - begin;
  }
  Attribute layout = isa<sim::UnpackedArrayType>(type)
                         ? cast<sim::UnpackedArrayType>(type).getLayout()
                         : cast<sim::UnpackedStructType>(type).getLayout();
  // The verified encoding accounts for the holes between child spans and the
  // trailing padding. Watching the children covers every logical bit without
  // reintroducing an internally published field into the sensitivity list.
  return success(covered == width ||
                 isa_and_nonnull<sim::StorageLayoutAttr>(layout));
}

FailureOr<sim::SimFuncOp> materializeStraightLineKernel(
    sim::SimDesignOp design, SymbolTable &symbols, CodeUnitIndex &codeUnits,
    FusionInputIndex &inputIndex, schedule::ComputeFusionAttr fusion,
    schedule::ComputeGraphAttr graph,
    const analysis::HandleDataflowAnalysis &provenance,
    const analysis::ObserverWriteAnalysis &observers,
    const CombinationalFusionAnalysis &combinational,
    const ConvexActivationGraph &contractions,
    const DenseMap<int64_t, int64_t> &resumeTargets,
    const DenseMap<StringAttr, SmallVector<sim::SimSpawnOp>> &spawnsByCallee,
    llvm::function_ref<LogicalResult(sim::SimFuncOp)> simplifyKernel,
    llvm::StringMap<uint64_t> &rejections, bool needsCleanEvalBody) {
  auto reject = [&](StringRef reason) -> FailureOr<sim::SimFuncOp> {
    ++rejections[reason];
    return failure();
  };
  struct Candidate {
    sim::SimFuncOp function;
    sim::SimSpawnOp spawn;
    Block *body;
    Operation *suspend;
    SmallVector<unsigned> fusedArguments;
    SmallVector<Value> initialState;
    SmallVector<Value> nextState;
    int64_t fragment;
    int64_t resumeTarget;
    std::optional<CombinationalFusionBody> combinationalBody;
    bool keepStartup = false;
  };
  SmallVector<Candidate, 4> candidates;
  for (int64_t member : fusion.getFragments().asArrayRef()) {
    if (member < 0 || static_cast<uint64_t>(member) >= graph.getNodes().size())
      return reject("region: invalid fragment index");
    auto fragment =
        dyn_cast<schedule::ComputeFragmentAttr>(graph.getNodes()[member]);
    if (!fragment)
      return reject("region: missing fragment");
    sim::SimFuncOp function =
        symbols.lookup<sim::SimFuncOp>(fragment.getFunction().getValue());
    auto spawns = spawnsByCallee.find(fragment.getFunction().getAttr());
    bool primitive =
        function &&
        ::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
            function);
    auto combinationalBody =
        combinational.analyze(function, provenance, fusion.getInterleaved());
    bool atomic = fusion.getAtomic() &&
                  llvm::is_contained(fusion.getAtomic().asArrayRef(), member);
    if (!combinationalBody && fusion.getDataflow() && !atomic)
      combinationalBody =
          combinational.analyzeForReordering(function, provenance);
    if (!function || (fusion.getInterleaved() && !combinationalBody) ||
        (!combinationalBody &&
         function.getEntryKind() != sim::EntryKind::Continuous) ||
        !(primitive ? isPrimitiveComputeBodyFusionEligible(function,
                                                           provenance, &symbols)
                    : isComputeBodyFusionEligible(
                          function, provenance,
                          /*bindsSourceRandom=*/false, &symbols)) ||
        (!combinationalBody && function.getBody().getBlocks().size() != 2) ||
        spawns == spawnsByCallee.end() || spawns->second.size() != 1 ||
        !spawns->second.front()->getResult(0).use_empty())
      return reject("region: ineligible activation or spawn");
    if (combinationalBody &&
        spawns->second.front()
                ->getParentOfType<sim::SimFuncOp>()
                .getEntryKind() != sim::EntryKind::RootInitializer)
      return reject("region: spawn outside root initializer");
    Block &entry = function.getBody().front();
    Block &body = combinationalBody ? *combinationalBody->activation
                                    : function.getBody().back();
    if (!primitive && !fusion.getInterleaved() && body.getNumArguments() != 0)
      return reject("region: unsupported continuation arguments");
    auto branch = dyn_cast<cf::BranchOp>(entry.getTerminator());
    Operation *suspend =
        combinationalBody ? combinationalBody->suspend : body.getTerminator();
    auto resume = resumeTargets.find(member);
    bool changeWait = isa<sim::SimSuspendChangeOp>(suspend);
    if (auto any = dyn_cast<sim::SimSuspendAnyOp>(suspend))
      changeWait = llvm::all_of(any.getEdges(), sim::isChangeWait);
    if (!isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp>(suspend))
      return reject("region: unsupported wait");
    auto successorOperands = cast<BranchOpInterface>(suspend)
                                 .getSuccessorOperands(0)
                                 .getForwardedOperands();
    if (!changeWait || resume == resumeTargets.end())
      return reject("region: missing change-wait resume");
    if (!fusion.getInterleaved() &&
        (!branch || branch.getDest() != &body ||
         branch.getDestOperands().size() != body.getNumArguments() ||
         successorOperands.size() != body.getNumArguments() ||
         !llvm::all_of(llvm::zip_equal(body.getArguments(),
                                       branch.getDestOperands(),
                                       successorOperands),
                       [](auto values) {
                         Type type = std::get<0>(values).getType();
                         return std::get<1>(values).getType() == type &&
                                std::get<2>(values).getType() == type;
                       }) ||
         suspend->getSuccessor(0) != &body || !changeWait ||
         resume == resumeTargets.end()))
      return reject("region: inconsistent continuation state");
    // A kernel that carries loop state selects members through a local dirty
    // mask, which must observe every immediate publication made by the body,
    // and a member may join such a kernel. Plain and changed driver drives
    // have an exact transition result, but ref stores and transitive calls
    // currently do not. Keep those operations at an explicit kernel boundary
    // until region lowering can return their changed ranges as SSA values.
    // Otherwise an internal store or a drive in a callee can fail to select a
    // fused downstream consumer.
    bool hasUntrackedPublication = false;
    function.walk([&](Operation *operation) {
      hasUntrackedPublication |=
          isa<sim::SimRefStoreOp, sim::SimCallOp>(operation);
    });
    if (hasUntrackedPublication && !combinationalBody)
      return reject("region: untracked publication");
    Candidate candidate{function,
                        spawns->second.front(),
                        &body,
                        suspend,
                        {},
                        {},
                        {},
                        member,
                        resume->second,
                        std::move(combinationalBody)};
    candidate.initialState.append(branch.getDestOperands().begin(),
                                  branch.getDestOperands().end());
    candidate.nextState.append(successorOperands.begin(),
                               successorOperands.end());
    candidates.push_back(std::move(candidate));
  }
  if (candidates.size() < 2 ||
      (!fusion.getInterleaved() && candidates.size() > 64))
    return reject("region: unsupported cohort size");
  bool rankedCombinational = candidates.front().combinationalBody.has_value();
  SmallVector<StringAttr> memberNames;
  for (auto &candidate : candidates)
    memberNames.push_back(candidate.function.getSymNameAttr());
  // A connection between two members must run between them at startup
  // too. Otherwise a wait can select a stale event (4.9.1, 15.5.5.1).
  if ((rankedCombinational || inputIndex.hasHandles) &&
      !contractions.isConvex(memberNames))
    return reject("region: nonconvex activation boundary");
  if (llvm::any_of(candidates, [&](const Candidate &candidate) {
        return candidate.combinationalBody.has_value() != rankedCombinational;
      }))
    return reject("region: mixed activation kinds");
  for (Candidate &candidate : candidates) {
    if (!candidate.combinationalBody)
      continue;
    auto first = candidates.front().function;
    if (candidate.function.getDomain() != first.getDomain() ||
        candidate.function.getHomeRegion() != first.getHomeRegion())
      return reject("region: inconsistent activation domain");
    if (!fusion.getInterleaved() &&
        (candidate.function.getEntryKind() != first.getEntryKind() ||
         codeUnits.getScope(candidate.function) != codeUnits.getScope(first)))
      return reject("region: inconsistent activation scope");
  }

  SmallVector<Value> operands;
  SmallVector<Type> inputTypes;
  SmallVector<DictionaryAttr> argumentAttrs;
  DenseMap<Value, unsigned> operandIndices;
  sim::SimSpawnOp insertionSpawn = candidates.front().spawn;
  for (Candidate &candidate : candidates) {
    if (candidate.spawn->getBlock() != insertionSpawn->getBlock())
      return reject("region: spawns in different blocks");
    if (insertionSpawn->isBeforeInBlock(candidate.spawn))
      insertionSpawn = candidate.spawn;
    Block &entry = candidate.function.getBody().front();
    for (auto [argument, operand] :
         llvm::zip_equal(entry.getArguments(), candidate.spawn.getOperands())) {
      auto [found, inserted] =
          operandIndices.try_emplace(operand, operands.size());
      unsigned index = found->second;
      DictionaryAttr attrs =
          candidate.function.getArgAttrDict(argument.getArgNumber());
      if (inserted) {
        operands.push_back(operand);
        inputTypes.push_back(argument.getType());
        argumentAttrs.push_back(attrs);
      } else if (inputTypes[index] != argument.getType() ||
                 argumentAttrs[index] != attrs) {
        return reject("region: inconsistent shared argument attributes");
      }
      candidate.fusedArguments.push_back(index);
    }
  }

  // Keep the first assignment in place for a procedure that may read it
  // at time zero (4.9.1). The kernel takes over all later changes.
  bool deferred = inputIndex.hasHandles && fusion.getInterleaved() &&
                  llvm::any_of(candidates, [](Candidate &c) {
                    auto kind = analysis::getStartupKind(c.function);
                    return kind == sim::EntryKind::AlwaysComb ||
                           kind == sim::EntryKind::AlwaysLatch;
                  });
  if (deferred) {
    for (Candidate &c : candidates) {
      if (!analysis::isConnection(analysis::getStartupKind(c.function)))
        continue;
      if (inputIndex.startupCopies &&
          !inputIndex.startupCopies->contains(c.function.getSymNameAttr()))
        continue;
      const auto &memory = c.combinationalBody->structured->getMemory();
      // Interleaving admits only read-only calls and ordinary writes.
      // An inlined function can still have left an extra store. Keep such
      // a connection on its own so its effects run only once (4.9.1).
      if (memory.getWrites().size() != 1 || !memory.getRepeatedWrites().empty())
        return reject("region: additional connection writes at startup");
      c.keepStartup = true;
    }
  }

  OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
  SmallString<40> name;
  ("__talos_region_kernel_" + Twine(fusion.getId())).toVector(name);
  unsigned symbolCounter = 0;
  name = SymbolTable::generateSymbolName<40>(
      name,
      [&](StringRef candidate) { return symbols.lookup(candidate) != nullptr; },
      symbolCounter);
  sim::SimFuncOp first = candidates.front().function;
  sim::SimFuncOp semanticOwner = first;
  bool retainedStartup = false;
  for (Candidate &candidate : candidates) {
    if (!candidate.combinationalBody ||
        !candidate.combinationalBody->structured)
      continue;
    const auto &memory = candidate.combinationalBody->structured->getMemory();
    bool retains = !memory.hasCompleteWrites();
    if (!retains && memory.hasValueDependencies())
      for (const auto &input : memory.getFinalInputs())
        retains |= llvm::any_of(memory.getMayWrites(), [&](const auto &write) {
          return input.root == write.root &&
                 input.low < write.low + write.width &&
                 write.low < input.low + input.width;
        });
    if (!retains)
      continue;
    // Unlike always_comb, an `always @(list)` procedure waits until a change
    // occurs on its list before it runs (IEEE 1800-2023 9.2.2.2.2, 9.4.2).
    // Its armed form skips the body until its arming copy has seen that
    // first event, so a startup run of the kernel leaves its retained state
    // untouched.
    if (schedule::has<schedule::Field::ArmedCombinational>(candidate.function))
      continue;
    if (candidate.function.getEntryKind() != sim::EntryKind::AlwaysComb)
      return reject("region: retained state startup kind");
    // IEEE 1800-2023 9.2.2.2: retained state must not execute before the
    // always_comb startup phase. Complete pure transports can be postponed
    // within Active (4.4.2.2/4.9.1). Keep candidate/capture order unchanged.
    if (!retainedStartup)
      semanticOwner = candidate.function;
    retainedStartup = true;
  }
  // The kernel runs once at startup, as always_comb does at time zero after
  // all initial and always procedures have started (9.2.2.2), whatever its
  // owner. Do not let an armed `always` member name it; prefer an always_comb
  // member so the kernel keeps always_comb handling.
  if (!retainedStartup &&
      schedule::has<schedule::Field::ArmedCombinational>(semanticOwner)) {
    sim::SimFuncOp unarmed, comb;
    for (Candidate &c : candidates) {
      if (schedule::has<schedule::Field::ArmedCombinational>(c.function))
        continue;
      if (!unarmed)
        unarmed = c.function;
      if (c.function.getEntryKind() == sim::EntryKind::AlwaysComb) {
        comb = c.function;
        break;
      }
    }
    if (sim::SimFuncOp owner = comb ? comb : unarmed)
      semanticOwner = owner;
  }
  SmallVector<NamedAttribute> attributes;
  if (IntegerAttr codeUnit = semanticOwner.getCodeUnitIdAttr())
    attributes.emplace_back(semanticOwner.getCodeUnitIdAttrName(), codeUnit);
  attributes.emplace_back(semanticOwner.getDomainAttrName(),
                          semanticOwner.getDomainAttr());
  attributes.emplace_back(semanticOwner.getHomeRegionAttrName(),
                          semanticOwner.getHomeRegionAttr());
  sim::SimFuncOp kernel = sim::SimFuncOp::create(
      builder, semanticOwner.getLoc(), name,
      FunctionType::get(design.getContext(), inputTypes, TypeRange{}),
      semanticOwner.getEntryKind(), attributes, argumentAttrs);
  symbols.insert(kernel);
  SymbolTable::setSymbolVisibility(kernel, SymbolTable::Visibility::Private);
  ::talos::schedule::set<schedule::metadata::nativeRegionBody>(
      kernel, builder.getUnitAttr());
  ::talos::schedule::set<schedule::metadata::evalReconstructsContinuationArgs>(
      kernel, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::EvalFusionGroup>(
      kernel, builder.getI32IntegerAttr(fusion.getId()));
  // A publication guard needs a separate clean evaluator before guarded
  // state accesses are lowered in the canonical actor. Its clone names the
  // inherited code unit's wait; the next graph renumbers the continuation.
  ContinuationSiteAttrInterface ownerSite;
  SmallVector<Attribute> sourceOwners;
  sourceOwners.reserve(candidates.size());
  llvm::SetVector<Attribute> originalOwners;
  for (Candidate &candidate : candidates) {
    ContinuationSiteAttrInterface site;
    if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(candidate.suspend))
      site = suspend.getSiteAttr();
    else if (auto suspend = dyn_cast<sim::SimSuspendAnyOp>(candidate.suspend))
      site = suspend.getSiteAttr();
    auto source =
        inputIndex.sourceCodeUnits.find(candidate.function.getSymNameAttr());
    IntegerAttr codeUnit = source == inputIndex.sourceCodeUnits.end()
                               ? candidate.function.getCodeUnitIdAttr()
                               : source->second;
    if (!site || !codeUnit) {
      symbols.erase(kernel);
      return reject("region: missing source owner");
    }
    if (needsCleanEvalBody && candidate.function == semanticOwner)
      ownerSite = site;
    sourceOwners.push_back(schedule::SourceOwnerAttr::get(
        builder.getContext(), codeUnit,
        builder.getI32IntegerAttr(site.getId())));
    if (auto inherited = schedule::get<schedule::Field::EvalSourceOwners>(
            candidate.function))
      originalOwners.insert(inherited.begin(), inherited.end());
    else
      originalOwners.insert(sourceOwners.back());
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalSourceOwners>(
      kernel, builder.getArrayAttr(originalOwners.getArrayRef()));
  auto preserveSourceOwner = [&](Operation *cloned, unsigned candidate) {
    cloned->walk([&](Operation *operation) {
      // Memory accesses carry process ordering. Pure definitions use SSA
      // edges and must remain shareable by CSE across original owners.
      if (isa<sim::SimRefLoadOp, sim::SimRefStoreOp, sim::SimNetReadOp,
              sim::SimDriverDriveOp, sim::SimCallOp>(operation) &&
          !schedule::has<schedule::metadata::evalSourceOwner>(operation))
        schedule::set<schedule::metadata::evalSourceOwner>(
            operation,
            cast<schedule::SourceOwnerAttr>(sourceOwners[candidate]));
    });
  };
  sim::SimFuncOp memberHelper;
  sim::SimCodeUnitDeclOp memberHelperDeclaration;
  // The kernel is built incrementally, so any later rejection must remove the
  // partially populated symbol again. Leaving it behind would publish a
  // terminator-less function to a caller that only checks for success.
  auto bail =
      [&](StringRef reason =
              "region: kernel construction") -> FailureOr<sim::SimFuncOp> {
    if (memberHelper)
      symbols.erase(memberHelper);
    if (memberHelperDeclaration) {
      codeUnits.erase(memberHelperDeclaration.getId());
      memberHelperDeclaration.erase();
    }
    symbols.erase(kernel);
    return reject(reason);
  };
  Block &entry = kernel.getBody().front();
  Block *body = new Block;
  Block *wait = new Block;
  kernel.getBody().push_back(body);
  kernel.getBody().push_back(wait);

  SmallVector<std::unique_ptr<IRMapping>> mappings;
  llvm::SmallDenseSet<Operation *> hoistedWatchOps;
  builder.setInsertionPointToStart(&entry);
  for (Candidate &candidate : candidates) {
    auto mapping = std::make_unique<IRMapping>();
    for (auto [argument, index] :
         llvm::zip_equal(candidate.function.getBody().front().getArguments(),
                         candidate.fusedArguments))
      mapping->map(argument, entry.getArgument(index));
    if (fusion.getInterleaved()) {
      auto view =
          candidate.combinationalBody->structured->getActivationFunction();
      for (auto [argument, index] : llvm::zip_equal(
               view.getBody().front().getArguments(), candidate.fusedArguments))
        mapping->map(argument, entry.getArgument(index));
    } else {
      for (Operation &operation :
           candidate.function.getBody().front().without_terminator())
        builder.clone(operation, *mapping);
    }
    mappings.push_back(std::move(mapping));
  }
  // A frontend primitive commonly watches a statically selected bit of a
  // packed capture.  The selected handle is defined in the activation block,
  // not the entry preamble, but the union wait and its snapshots need that
  // handle outside the conditional member body. Hoist only pure speculatable
  // expression trees; descriptor views meet this contract and remain stable
  // for the lifetime of the spawned kernel.
  DenseMap<Operation *, std::unique_ptr<analysis::SemanticValueRootAnalysis>>
      valueRoots;
  DenseMap<Operation *, analysis::HandleDataflowResult> watchFacts;
  auto mapWatchHandle = [&](Value value, IRMapping &mapping,
                            auto &mapWatchHandle) -> Value {
    if (Value mapped = mapping.lookupOrNull(value))
      return mapped;
    auto argument = dyn_cast<BlockArgument>(value);
    if (argument) {
      auto function =
          dyn_cast<sim::SimFuncOp>(argument.getOwner()->getParentOp());
      if (!function)
        return {};
      auto &roots = valueRoots[function];
      if (!roots)
        roots = std::make_unique<analysis::SemanticValueRootAnalysis>(function);
      Value root = roots->lookup(value);
      if (root == value) {
        // Threading a CFG can forward separately materialized descriptor
        // views through a phi. Their SSA definitions differ, but an exact
        // constant-address certificate can prove the handle identical to an
        // entry view. Never hoist a dynamic selection or rely on descriptor
        // metadata without the physical-address certificate.
        auto [found, inserted] = watchFacts.try_emplace(function);
        if (inserted)
          found->second = provenance.analyze(function);
        const auto &facts = found->second;
        auto target = facts.facts.find(value);
        auto address = facts.certificates.find(value);
        if (target == facts.facts.end() || target->second.dynamic ||
            !target->second.descriptor || address == facts.certificates.end() ||
            !address->second.constantAddress)
          return {};
        auto tryEntry = [&](Value candidate) -> Value {
          if (candidate == value || candidate.getType() != value.getType())
            return {};
          auto fact = facts.facts.find(candidate);
          auto certificate = facts.certificates.find(candidate);
          if (fact == facts.facts.end() || !(fact->second == target->second) ||
              certificate == facts.certificates.end() ||
              !certificate->second.constantAddress)
            return {};
          return mapWatchHandle(candidate, mapping, mapWatchHandle);
        };
        for (BlockArgument candidate :
             function.getBody().front().getArguments())
          if (Value mapped = tryEntry(candidate)) {
            mapping.map(value, mapped);
            return mapped;
          }
        for (Operation &operation :
             function.getBody().front().without_terminator())
          for (Value candidate : operation.getResults())
            if (Value mapped = tryEntry(candidate)) {
              mapping.map(value, mapped);
              return mapped;
            }
        return {};
      }
      Value mapped = mapWatchHandle(root, mapping, mapWatchHandle);
      if (mapped)
        mapping.map(value, mapped);
      return mapped;
    }
    Operation *definition = value.getDefiningOp();
    if (!definition || !isMemoryEffectFree(definition) ||
        !isSpeculatable(definition))
      return {};
    for (Value operand : definition->getOperands())
      if (!mapWatchHandle(operand, mapping, mapWatchHandle))
        return {};
    Operation *cloned = builder.clone(*definition, mapping);
    hoistedWatchOps.insert(definition);
    unsigned result = cast<OpResult>(value).getResultNumber();
    return cloned->getResult(result);
  };
  if (rankedCombinational) {
    analysis::ActivationInterleavingPreparation preparation(provenance);
    analysis::ActivationInterleavingAnalysis interleavingAnalysis(preparation);
    std::optional<SmallVector<analysis::ActivationRegionStep>> interleaving;
    if (!fusion.getInterleaved()) {
      // An unsliced kernel executes each owner once in candidate order.
      // Check all fragments of its members, including their initial paths.
      DenseMap<uint32_t, unsigned> owners;
      for (auto [index, candidate] : llvm::enumerate(candidates))
        for (uint32_t fragment :
             inputIndex.fragments.at(candidate.function.getSymNameAttr()))
          owners[fragment] = index;
      for (auto [fragment, from] : owners) {
        for (auto edge : inputIndex.edgesFrom(fragment)) {
          if (edge.getKind() != schedule::ComputeEdgeKind::Sensitivity)
            continue;
          auto to = owners.find(edge.getTarget());
          if (to != owners.end() && to->second <= from &&
              combinational.isLiveSensitivityEdge(edge))
            return bail("region: backward unsliced dependence");
        }
      }
    }
    std::optional<SmallVector<analysis::ActivationSlice>> slices;
    if (fusion.getInterleaved()) {
      SmallVector<sim::SimFuncOp> members;
      SmallVector<sim::SimFuncOp> reordered;
      DenseSet<const analysis::ActivationRegionAnalysis *> atomic;
      SmallVector<const analysis::ActivationRegionAnalysis *> activations;
      for (Candidate &candidate : candidates) {
        members.push_back(candidate.function);
        activations.push_back(candidate.combinationalBody->structured);
        if (fusion.getAtomic() &&
            llvm::is_contained(fusion.getAtomic().asArrayRef(),
                               candidate.fragment))
          atomic.insert(candidate.combinationalBody->structured);
        else
          reordered.push_back(candidate.function);
      }
      if (!combinational.canInterleave(members))
        return bail("region: interleaving certificate");
      if (fusion.getDataflow()) {
        // IEEE 1800-2023 4.3: only a cohort whose transitions no outside
        // observer can see may drop each process's statement order.
        if (!combinational.canReorder(reordered))
          return bail("region: reordering certificate");
        slices =
            analysis::getActivationSliceOrder(activations, nullptr, {&atomic});
        if (!slices)
          return bail("region: slice ordering");
        // Re-derive atomicity from this revision's executable slices. Metadata
        // cannot authorize splitting a process whose statement order matters.
        for (const auto *activation : atomic) {
          const analysis::ActivationSlice *whole = nullptr;
          for (const auto &slice : *slices)
            if (slice.activation == activation) {
              if (whole || !slice.windows.empty())
                return bail("region: split atomic member");
              whole = &slice;
            }
          if (!whole || llvm::any_of(activation->getMemory().getWrites(),
                                     [&](const auto &entry) {
                                       return !llvm::is_contained(whole->stores,
                                                                  entry.first);
                                     }))
            return bail("region: incomplete atomic member");
        }
      } else {
        preparation.prepare(activations);
        interleaving = interleavingAnalysis.getOrder(activations);
        if (!interleaving)
          return bail("region: region ordering");
      }
    }
    bool ordered = interleaving || slices;
    DenseMap<uint64_t, SmallVector<std::pair<uint64_t, uint64_t>>> groupWrites;
    if (ordered) {
      for (Candidate &producer : candidates) {
        const auto &memory =
            producer.combinationalBody->structured->getMemory();
        for (const auto &range : memory.getMustWrites())
          groupWrites[range.root].emplace_back(range.low,
                                               range.low + range.width);
        // A statement slice order runs every in-kernel read of a range after
        // its writes. A range only this member writes, even conditionally,
        // therefore changes only while the kernel runs and before its
        // readers, and a running process is not waiting on its event control
        // (9.4.2). Like an always_comb, whose implicit sensitivity excludes
        // what the block itself writes (IEEE 1800-2023 9.2.2.2.1(b)), the
        // kernel need not wake on it; keeping it would wake the kernel on its
        // own conditional outputs, such as a latch's held value. Admission
        // already rejects non-exclusive writers and keeps incomplete writers
        // atomic in slice plans (CombinationalFusionAnalysis::analyze); the
        // exclusivity query re-checks that here, where it is relied on.
        if (slices)
          for (const auto &range : memory.getMayWrites())
            if (combinational.isExclusiveWriter(
                    producer.function.getSymNameAttr(), range))
              groupWrites[range.root].emplace_back(range.low,
                                                   range.low + range.width);
      }
      for (auto &[root, writes] : groupWrites)
        llvm::sort(writes);
    }
    SmallVector<Value> watched;
    SmallVector<int32_t> edges;
    uint64_t watchBudget =
        schedule::getMaxInlineOperations(design->getParentOfType<ModuleOp>());
    // An ordered kernel watches each member's live lanes outside the group's
    // own writes. They are collected first so that ranges split only by
    // padding merge and ranges inside another watched range of the same root
    // drop out before any view is built.
    struct OrderedWatch {
      Candidate *candidate;
      IRMapping *mapping;
      Value watch;
      uint64_t root;
      uint64_t base;
      int32_t comparison;
      SmallVector<std::pair<uint64_t, uint64_t>> lanes;
    };
    SmallVector<OrderedWatch> orderedWatches;
    for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
      auto facts = ordered ? provenance.derive(candidate.function)
                           : analysis::HandleFacts{};
      SmallVector<Value> memberWatches;
      if (auto change = dyn_cast<sim::SimSuspendChangeOp>(candidate.suspend))
        memberWatches.push_back(change.getWatched());
      else
        llvm::append_range(
            memberWatches,
            cast<sim::SimSuspendAnyOp>(candidate.suspend).getWatched());
      for (auto [index, watch] : llvm::enumerate(memberWatches)) {
        int32_t comparison = changeComparison(candidate.suspend, index);
        if (ordered) {
          // Subtract only definite, exclusively owned writes. Retaining the
          // original whole-aggregate watch for partial coverage would cause
          // self-reactivation even though its data dependence graph is a DAG.
          auto found = facts.find(watch);
          if (found == facts.end() || !found->second.descriptor ||
              found->second.dynamic)
            return bail("region: inexact watch provenance");
          const auto &range = found->second;
          auto root = analysis::ActivationMemoryAnalysis::getRoot(
              range.resource, *range.descriptor);
          if (!root)
            return bail("region: unknown watch root");
          auto effect = schedule::ComputeEffectAttr::get(
              design.getContext(), schedule::ComputeEffectKind::Watch,
              range.resource, schedule::ComputeTargetKind::Descriptor,
              *range.descriptor, 0, range.low, range.width, false, false,
              comparison == sim::changeToBits
                  ? schedule::ComputeTriggerKind::ChangeToBits
                  : schedule::ComputeTriggerKind::Change);
          auto live = combinational.getSchedulingWatchRanges(
              candidate.function.getSymNameAttr(), effect);
          if (!live)
            return bail("region: unresolved scheduling watch");
          // The parts of [low, high) outside the group's own writes.
          auto subtractGroupWrites =
              [&](uint64_t low, uint64_t high,
                  SmallVectorImpl<std::pair<uint64_t, uint64_t>> &external) {
                uint64_t cursor = low;
                for (auto [written, writtenEnd] : groupWrites[*root]) {
                  if (writtenEnd <= cursor || written >= high)
                    continue;
                  if (cursor < written)
                    external.emplace_back(cursor, written);
                  cursor = std::min(high, std::max(cursor, writtenEnd));
                }
                if (cursor < high)
                  external.emplace_back(cursor, high);
              };
          OrderedWatch pendingWatch{&candidate, mapping.get(), watch, *root,
                                    range.low,  comparison,    {}};
          // Use exactly the same event lanes as planning. Keeping a dead
          // member watch after fusion could wake another, non-repeatable
          // member: the original member's certificate would no longer justify
          // that composite activation (IEEE 1800-2023 4.3, 9.4.2).
          for (const auto &lane : *live)
            subtractGroupWrites(lane.low, lane.low + lane.width,
                                pendingWatch.lanes);
          if (pendingWatch.lanes.empty())
            continue;
          mergeWatchRanges(watch.getType(), range.low, pendingWatch.lanes);
          orderedWatches.push_back(std::move(pendingWatch));
          continue;
        }
        Value handle = mapWatchHandle(watch, *mapping, mapWatchHandle);
        if (!handle)
          return bail("region: unhoistable watch handle");
        watched.push_back(handle);
        edges.push_back(comparison);
      }
    }
    if (!orderedWatches.empty()) {
      // A range inside another watched range of the same root adds no event
      // (9.4.2): drop it, keeping the first of identical ranges.
      using WatchKey = std::pair<uint64_t, int32_t>;
      DenseMap<WatchKey, SmallVector<std::pair<uint64_t, uint64_t>>> covering;
      for (const OrderedWatch &pendingWatch : orderedWatches)
        llvm::append_range(
            covering[{pendingWatch.root, pendingWatch.comparison}],
            pendingWatch.lanes);
      DenseSet<std::tuple<WatchKey, uint64_t, uint64_t>> emitted;
      auto subsumed = [&](WatchKey root, std::pair<uint64_t, uint64_t> range) {
        if (!emitted.insert({root, range.first, range.second}).second)
          return true;
        return llvm::any_of(covering[root], [&](auto other) {
          return other != range && other.first <= range.first &&
                 range.second <= other.second;
        });
      };
      for (const OrderedWatch &pendingWatch : orderedWatches) {
        SmallVector<std::pair<uint64_t, uint64_t>> ranges;
        for (auto range : pendingWatch.lanes)
          if (!subsumed({pendingWatch.root, pendingWatch.comparison}, range))
            ranges.push_back(range);
        if (ranges.empty())
          continue;
        Value handle = mapWatchHandle(pendingWatch.watch,
                                      *pendingWatch.mapping, mapWatchHandle);
        if (!handle)
          return bail("region: unhoistable watch handle");
        for (auto [low, high] : ranges)
          if (failed(appendWatchRange(
                  builder, pendingWatch.candidate->suspend->getLoc(), handle,
                  low - pendingWatch.base, high - low, watched, watchBudget)))
            return bail("region: watch range budget or layout");
        edges.resize(watched.size(), pendingWatch.comparison);
      }
    }
    if (watched.empty())
      return bail("region: empty external watch set");
    // Complete deterministic assignments make final values idempotent. The
    // interleaved certificate additionally excludes outside observers of
    // repeated publications; those stores can transition even on unchanged
    // inputs. Preserve every store and source order. No task, coverage, latch
    // or other effect is authorized by this certificate (4.3, 4.6).
    cf::BranchOp::create(builder, kernel.getLoc(), body);
    Block *tail = body;
    if (ordered) {
      builder.setInsertionPointToStart(body);
      DenseMap<const analysis::ActivationRegionAnalysis *, IRMapping *>
          mappingForActivation;
      DenseMap<const analysis::ActivationRegionAnalysis *, unsigned>
          ownerForActivation;
      for (auto [index, pair] :
           llvm::enumerate(llvm::zip_equal(candidates, mappings))) {
        auto &[candidate, mapping] = pair;
        mappingForActivation[candidate.combinationalBody->structured] =
            mapping.get();
        ownerForActivation[candidate.combinationalBody->structured] = index;
      }
      if (slices)
        for (const auto &slice : *slices) {
          unsigned owner = ownerForActivation.at(slice.activation);
          tail = emitActivationSlice(
              builder, wait, tail, slice,
              *mappingForActivation.at(slice.activation),
              [&](Operation *cloned) { preserveSourceOwner(cloned, owner); });
          if (!tail)
            return bail("region: slice emission");
        }
      else
        for (const auto &step : *interleaving) {
          const auto *source = step.activation->getSourceActivation();
          unsigned owner = ownerForActivation.at(source);
          IRMapping &mapping = *mappingForActivation.at(source);
          if (source != step.activation)
            for (auto [original, refined] :
                 llvm::zip_equal(source->getActivationFunction()
                                     .getBody()
                                     .front()
                                     .getArguments(),
                                 step.activation->getActivationFunction()
                                     .getBody()
                                     .front()
                                     .getArguments()))
              mapping.map(refined, mapping.lookup(original));
          tail = emitActivationNode(
              builder, wait, tail, *step.activation->getNode(step.operation),
              mapping,
              [&](Operation *cloned) { preserveSourceOwner(cloned, owner); });
        }
    } else
      for (auto [index, pair] :
           llvm::enumerate(llvm::zip_equal(candidates, mappings))) {
        auto &[candidate, mapping] = pair;
        for (Block *source : candidate.combinationalBody->blocks) {
          Block *cloned = new Block;
          kernel.getBody().push_back(cloned);
          mapping->map(source, cloned);
          for (BlockArgument argument : source->getArguments())
            mapping->map(argument, cloned->addArgument(argument.getType(),
                                                       argument.getLoc()));
        }
        builder.setInsertionPointToEnd(tail);
        cf::BranchOp::create(
            builder, kernel.getLoc(),
            mapping->lookup(candidate.combinationalBody->activation));
        for (Block *source : candidate.combinationalBody->blocks) {
          builder.setInsertionPointToStart(mapping->lookup(source));
          for (Operation &op : *source)
            if (&op != candidate.suspend && !hoistedWatchOps.contains(&op)) {
              auto *cloned = builder.clone(op, *mapping);
              preserveSourceOwner(cloned, index);
            }
        }
        tail = mapping->lookup(candidate.suspend->getBlock());
      }
    builder.setInsertionPointToEnd(tail);
    cf::BranchOp::create(builder, kernel.getLoc(), wait);
    builder.setInsertionPointToStart(wait);
    auto unionWait = sim::SimSuspendAnyOp::create(
        builder, kernel.getLoc(), watched, builder.getDenseI32ArrayAttr(edges),
        ownerSite, sim::EventRegionAttr{}, body);
    if (ordered) {
      if (failed(simplifyKernel(kernel)))
        return bail("region: kernel simplification");
      if (graph.getVpi() == schedule::ComputeVPIMode::Off) {
        sim::forwardSourceMemoryLoads(kernel, /*canonicalWrites=*/true,
                                      /*canForward=*/{}, &provenance,
                                      &observers);
        if (failed(simplifyKernel(kernel)))
          return bail("region: kernel forwarding simplification");
      }
      // The activation ABI keeps the union wait in its own block. Standard
      // CFG simplification may merge it into its unique predecessor.
      if (&unionWait->getBlock()->front() != unionWait.getOperation()) {
        Block *tailBlock = unionWait->getBlock();
        Block *waitBlock = tailBlock->splitBlock(unionWait);
        builder.setInsertionPointToEnd(tailBlock);
        cf::BranchOp::create(builder, unionWait.getLoc(), waitBlock);
      }
      // Initial entry and every union wake execute the identical body. Retain
      // the independently derived termination certificates after splicing the
      // units; the implicit wait edge is not another procedural-loop iteration.
      // Simplification folds latches the members' activations restored, so
      // restore them again where they prove a loop.
      for (const auto &loop : analysis::createProvenDedicatedLatches(
               kernel.getBody(), /*activation=*/true)) {
        schedule::set<schedule::metadata::boundedLoopHeader>(
            loop.condition, builder.getUnitAttr());
        schedule::set<schedule::metadata::boundedLoopLatch>(
            loop.latch, builder.getUnitAttr());
      }
    }
    builder.setInsertionPoint(insertionSpawn);
    sim::SimSpawnOp::create(builder, kernel.getLoc(), kernel.getSymNameAttr(),
                            operands, ArrayAttr{}, ArrayAttr{});
    if (deferred && analysis::isConnection(kernel.getEntryKind()))
      schedule::set<sim::startupWithoutSuspensionAttrName>(
          kernel, builder.getUnitAttr());
    for (auto [candidate, owner] : llvm::zip_equal(candidates, sourceOwners)) {
      auto function = candidate.function;
      inputIndex.retargetCoverageKeepalives(function, kernel);
      if (candidate.keepStartup) {
        schedule::set<schedule::Field::EvalSourceOwner>(
            function, cast<schedule::SourceOwnerAttr>(owner));
        // The kernel inherits its owner's code unit. Give that owner's
        // startup copy a separate identity.
        if (function == semanticOwner) {
          builder.setInsertionPoint(function);
          auto scope = *codeUnits.getScope(function);
          auto id = codeUnits.allocate(scope);
          sim::SimCodeUnitDeclOp::create(
              builder, function.getLoc(), id, scope, function.getEntryKind(),
              function.getSymNameAttr(), StringAttr{}, builder.getUnitAttr());
          function.setCodeUnitId(id);
        }
        builder.setInsertionPoint(candidate.suspend);
        sim::SimReturnOp::create(builder, candidate.suspend->getLoc(),
                                 ValueRange{});
        candidate.suspend->erase();
        continue;
      }
      candidate.spawn.erase();
      symbols.erase(function);
    }
    return kernel;
  }
  // The kernel's own immediate publications precede its wait and do not wake
  // it, so every internal sensitivity edge must reach a later member of the
  // same activation. Stateless kernels use effective lanes; the stateful
  // primitive path retains every graph sensitivity and reaches the member
  // through its mask.
  auto getDownstreamMasks =
      [&](bool liveOnly) -> std::optional<SmallVector<uint64_t>> {
    DenseMap<uint32_t, unsigned> members;
    for (auto [index, candidate] : llvm::enumerate(candidates))
      members.try_emplace(candidate.fragment, index);
    SmallVector<uint64_t> masks(candidates.size(), 0);
    for (auto [index, candidate] : llvm::enumerate(candidates)) {
      for (auto edge : inputIndex.edgesFrom(candidate.resumeTarget)) {
        if (edge.getKind() != schedule::ComputeEdgeKind::Sensitivity)
          continue;
        auto member = members.find(edge.getTarget());
        if (member == members.end() ||
            (liveOnly && !combinational.isLiveSensitivityEdge(edge)))
          continue;
        if (member->second <= index)
          return std::nullopt;
        masks[index] |= uint64_t{1} << member->second;
      }
    }
    return masks;
  };

  // Stateless primitive/general kernels keep their members inline. The
  // outlined evaluator exists solely to bound compile space for loop-carried
  // stateful primitives; adding a noinline call to the acyclic hot path would
  // trade away its straight-line native performance.
  bool carriesState = llvm::any_of(candidates, [](const Candidate &candidate) {
    return !candidate.initialState.empty();
  });
  if (!carriesState) {
    // Re-evaluating a member on another member's wake is legal only when the
    // member's result depends solely on its own watched inputs and has no time
    // or repeatable side effects (IEEE 1800-2023 4.3, 4.9.1, 10.3.2, 20.3.1).
    for (const Candidate &candidate : candidates) {
      bool primitive =
          ::talos::schedule::has<::talos::schedule::Field::PrimitiveName>(
              candidate.function);
      if (!isRepeatableStraightLineContinuous(candidate.function, provenance,
                                              primitive))
        return bail("region: non-repeatable continuous member");
    }
    // Initial entry and every union wake execute the identical body: each
    // member in order, against the current state, with no loop state carried
    // across the wait. The eval plan's direct activation copies this entry
    // path and never writes the frame, while the node loop, a runtime handoff,
    // a revoked owner's source route and bytecode resume the actor itself;
    // all of them run the same activation. Evaluating a member whose inputs
    // did not change is no event: only a changed value is (4.9.1; 4.9.6). A delayed member whose
    // value equals its scheduled one keeps that propagation and schedules
    // nothing new (10.3.3, whose steps gate delays follow
    // too; 28.16).
    SmallVector<Value> watched;
    SmallVector<int32_t> edges;
    for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
      SmallVector<std::pair<Value, int32_t>> watches;
      if (auto change = dyn_cast<sim::SimSuspendChangeOp>(candidate.suspend)) {
        watches.push_back(
            {change.getWatched(), static_cast<int32_t>(sim::EdgeKind::Change)});
      } else {
        auto any = cast<sim::SimSuspendAnyOp>(candidate.suspend);
        for (auto [value, edge] :
             llvm::zip_equal(any.getWatched(), any.getEdges()))
          watches.push_back({value, edge});
      }
      for (auto [value, edge] : watches) {
        Value handle = mapWatchHandle(value, *mapping, mapWatchHandle);
        if (!handle)
          return bail();
        watched.push_back(handle);
        edges.push_back(edge);
      }
    }
    if (!getDownstreamMasks(/*liveOnly=*/true))
      return bail();
    cf::BranchOp::create(builder, kernel.getLoc(), body);

    builder.setInsertionPointToStart(body);
    for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
      for (Operation &operation : candidate.body->without_terminator()) {
        if (hoistedWatchOps.contains(&operation))
          continue;
        auto drive = dyn_cast<sim::SimDriverDriveOp>(operation);
        if (!drive) {
          builder.clone(operation, *mapping);
          continue;
        }
        auto replacement = sim::SimDriverDriveChangedOp::create(
            builder, drive.getLoc(), mapping->lookup(drive.getDriver()),
            mapping->lookup(drive.getValue()));
        if (auto defer = ::talos::schedule::get<
                ::talos::schedule::Field::DeferNetResolution>(drive))
          ::talos::schedule::set<::talos::schedule::Field::DeferNetResolution>(
              replacement, defer);
        if (auto site = sim::get<sim::metadata::VpiDelaySite>(drive))
          sim::set<sim::metadata::VpiDelaySite>(replacement, site);
      }
    }
    cf::BranchOp::create(builder, kernel.getLoc(), wait);

    builder.setInsertionPointToStart(wait);
    sim::SimSuspendAnyOp::create(builder, kernel.getLoc(), watched,
                                 builder.getDenseI32ArrayAttr(edges), ownerSite,
                                 sim::EventRegionAttr{}, body);

    builder.setInsertionPoint(insertionSpawn);
    sim::SimSpawnOp::create(builder, kernel.getLoc(), kernel.getSymNameAttr(),
                            operands, ArrayAttr{}, ArrayAttr{});
    for (Candidate &candidate : candidates)
      candidate.spawn.erase();
    for (Candidate &candidate : candidates) {
      inputIndex.retargetCoverageKeepalives(candidate.function, kernel);
      symbols.erase(candidate.function);
    }
    return kernel;
  }

  BlockArgument initialize =
      body->addArgument(builder.getI1Type(), kernel.getLoc());
  struct Watch {
    Value handle;
    BlockArgument previous;
    unsigned candidate;
    int32_t comparison;
  };
  auto loadWatched = [&](OpBuilder &builder, Location location, Value handle,
                         int32_t comparison) -> Value {
    Value value;
    if (auto reference = dyn_cast<sim::RefType>(handle.getType()))
      value = sim::SimRefLoadOp::create(builder, location,
                                        reference.getElementType(), handle);
    else if (auto net = dyn_cast<sim::NetType>(handle.getType()))
      value = sim::SimNetReadOp::create(builder, location, net.getElementType(),
                                        handle);
    else
      return {};
    Type scalarType = sim::getPackedScalarType(value.getType());
    if (!scalarType)
      return {};
    if (value.getType() != scalarType)
      value =
          sim::SimPackedFlattenOp::create(builder, location, scalarType, value);
    return compareAsRead(builder, location, value, comparison);
  };

  SmallVector<Watch> watchSnapshots;
  SmallVector<Value> entryOperands;
  Value initial = arith::ConstantOp::create(
      builder, kernel.getLoc(), builder.getI1Type(), builder.getBoolAttr(true));
  entryOperands.push_back(initial);
  for (auto [candidateIndex, pair] :
       llvm::enumerate(llvm::zip_equal(candidates, mappings))) {
    auto &[candidate, mapping] = pair;
    SmallVector<Value> handles;
    if (auto change = dyn_cast<sim::SimSuspendChangeOp>(candidate.suspend)) {
      Value handle =
          mapWatchHandle(change.getWatched(), *mapping, mapWatchHandle);
      if (!handle)
        return bail();
      handles.push_back(handle);
    } else {
      for (Value watched :
           cast<sim::SimSuspendAnyOp>(candidate.suspend).getWatched()) {
        Value handle = mapWatchHandle(watched, *mapping, mapWatchHandle);
        if (!handle)
          return bail();
        handles.push_back(handle);
      }
    }
    for (auto [i, handle] : llvm::enumerate(handles)) {
      int32_t comparison = changeComparison(candidate.suspend, i);
      Value snapshot =
          loadWatched(builder, kernel.getLoc(), handle, comparison);
      if (!snapshot)
        return bail();
      BlockArgument previous =
          body->addArgument(snapshot.getType(), kernel.getLoc());
      watchSnapshots.push_back({handle, previous,
                                static_cast<unsigned>(candidateIndex),
                                comparison});
      entryOperands.push_back(snapshot);
    }
  }

  // Outline one shared zero-time member evaluator. Array instances have the
  // same primitive body, but their statically selected ref/driver views carry
  // different indices. Hoist those handles into the kernel and pass them (and
  // all other body-external values) to one helper, so LLVM compiles the UDP
  // table once per bounded cohort instead of cloning it into every coroutine
  // arm and every coro resume/destroy split.
  for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings))
    for (Operation &operation : candidate.body->without_terminator())
      for (Value operand : operation.getOperands())
        if (isa<sim::RefType, sim::NetType, sim::DriverType>(
                operand.getType()) &&
            operand.getDefiningOp() &&
            operand.getDefiningOp()->getBlock() == candidate.body &&
            !mapWatchHandle(operand, *mapping, mapWatchHandle))
          return bail();

  // An unused view, such as a narrowed sensitivity window superseded by an
  // equivalent element view, carries an instance offset but no behavior. It
  // must neither distinguish members nor be cloned into the shared helper.
  SmallVector<SmallVector<Operation *>> memberOperations(candidates.size());
  for (auto [index, candidate] : llvm::enumerate(candidates))
    for (Operation &operation : candidate.body->without_terminator())
      if (!hoistedWatchOps.contains(&operation) &&
          !(isa<ViewLikeOpInterface>(operation) &&
            isOpTriviallyDead(&operation)))
        memberOperations[index].push_back(&operation);
  ArrayRef<Operation *> templateOperations = memberOperations.front();
  auto areEquivalentMemberOperations = [](Operation *lhs, Operation *rhs) {
    auto lhsInertial = dyn_cast<sim::SimDriverDriveInertialOp>(lhs);
    auto rhsInertial = dyn_cast<sim::SimDriverDriveInertialOp>(rhs);
    if (!lhsInertial && !rhsInertial)
      return OperationEquivalence::isEquivalentTo(
          lhs, rhs, OperationEquivalence::ignoreValueEquivalence, nullptr,
          OperationEquivalence::IgnoreLocations);
    if (!lhsInertial || !rhsInertial ||
        lhs->getOperandTypes() != rhs->getOperandTypes() ||
        lhs->getResultTypes() != rhs->getResultTypes() ||
        lhs->getAttrs().size() != rhs->getAttrs().size())
      return false;
    for (NamedAttribute attribute : lhs->getAttrs()) {
      if (attribute.getName() == "code_unit_id")
        continue;
      if (rhs->getAttr(attribute.getName()) != attribute.getValue())
        return false;
    }
    return true;
  };
  for (ArrayRef<Operation *> operations :
       ArrayRef(memberOperations).drop_front()) {
    if (operations.size() != templateOperations.size())
      return bail();
    for (auto [templateOperation, operation] :
         llvm::zip_equal(templateOperations, operations))
      if (!areEquivalentMemberOperations(templateOperation, operation))
        return bail();
  }

  SmallVector<unsigned> resolveDriveOperations;
  SetVector<Value> resolveDrivers;
  SmallVector<unsigned> deferredDriveOperations;
  for (auto [operationIndex, operation] : llvm::enumerate(templateOperations))
    if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation)) {
      if (::talos::schedule::has<::talos::schedule::Field::DeferNetResolution>(
              drive))
        return bail();
      if (resolveDrivers.insert(drive.getDriver()))
        resolveDriveOperations.push_back(operationIndex);
    } else if (isa<sim::SimDriverDriveInertialOp>(operation))
      deferredDriveOperations.push_back(operationIndex);
    else if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(operation);
             drive && !drive.getChanged().use_empty())
      return bail();
  // Sequential UDP lowering emits at most one unconditional inertial
  // publication per activation. Keep that exact, auditable shape: additional
  // sites need a richer returned-publication ABI and remain separate actors.
  if (deferredDriveOperations.size() > 1)
    return bail();
  for (ArrayRef<Operation *> operations : memberOperations)
    for (unsigned operationIndex : deferredDriveOperations) {
      auto drive =
          cast<sim::SimDriverDriveInertialOp>(operations[operationIndex]);
      if (!drive.getRiseDelay().getDefiningOp<sim::SimTimeConstantOp>() ||
          !drive.getFallDelay().getDefiningOp<sim::SimTimeConstantOp>() ||
          !drive.getTurnoffDelay().getDefiningOp<sim::SimTimeConstantOp>())
        return bail();
    }

  struct ResultIdentity {
    unsigned operation;
    unsigned result;
  };
  DenseMap<Value, ResultIdentity> internalResults;
  for (auto [operationIndex, operation] : llvm::enumerate(templateOperations))
    for (auto [resultIndex, result] : llvm::enumerate(operation->getResults()))
      internalResults.try_emplace(
          result, ResultIdentity{static_cast<unsigned>(operationIndex),
                                 static_cast<unsigned>(resultIndex)});
  std::string memberFingerprint;
  llvm::raw_string_ostream fingerprint(memberFingerprint);
  DenseMap<Value, unsigned> fingerprintExternals;
  auto appendValueIdentity = [&](Value value) {
    assert(value && "fingerprinted member value must exist");
    if (auto result = internalResults.find(value);
        result != internalResults.end())
      fingerprint << 'r' << result->second.operation << '.'
                  << result->second.result;
    else if (auto argument = dyn_cast<BlockArgument>(value);
             argument && argument.getOwner() == candidates.front().body)
      fingerprint << 'b' << argument.getArgNumber();
    else {
      auto [external, inserted] =
          fingerprintExternals.try_emplace(value, fingerprintExternals.size());
      (void)inserted;
      fingerprint << 'e' << external->second;
    }
    fingerprint << ':';
    value.getType().print(fingerprint);
  };
  bool reusableMember = true;
  for (auto [operationIndex, operation] : llvm::enumerate(templateOperations)) {
    reusableMember &= operation->getNumRegions() == 0;
    fingerprint << operation->getName().getStringRef() << '(';
    for (Value operand : operation->getOperands()) {
      appendValueIdentity(operand);
      fingerprint << ',';
    }
    fingerprint << ")->(";
    for (Type type : operation->getResultTypes()) {
      type.print(fingerprint);
      fingerprint << ',';
    }
    fingerprint << "){";
    for (NamedAttribute attribute : operation->getAttrs()) {
      if (isa<sim::SimDriverDriveInertialOp>(operation) &&
          attribute.getName() == "code_unit_id")
        continue;
      fingerprint << attribute.getName().strref() << '=';
      attribute.getValue().print(fingerprint);
      fingerprint << ',';
    }
    fingerprint << "};";
  }
  fingerprint << "returns(";
  for (Value state : candidates.front().nextState) {
    appendValueIdentity(state);
    fingerprint << ',';
  }
  for (unsigned operationIndex : deferredDriveOperations) {
    auto drive =
        cast<sim::SimDriverDriveInertialOp>(templateOperations[operationIndex]);
    SmallVector<Value, 4> returned{drive.getValue(), drive.getRiseDelay(),
                                   drive.getFallDelay(),
                                   drive.getTurnoffDelay()};
    for (Value value : returned) {
      appendValueIdentity(value);
      fingerprint << ',';
    }
  }
  fingerprint << ");";
  if (!reusableMember)
    fingerprint << "unique=" << kernel.getSymName();
  fingerprint.flush();
  DenseMap<Value, unsigned> externalIndices;
  SmallVector<SmallVector<Value>> memberExternals(candidates.size());
  auto registerValues = [&](Value templateValue,
                            ArrayRef<Value> values) -> LogicalResult {
    if (isa<sim::ContextType>(templateValue.getType())) {
      for (auto [member, value] : llvm::enumerate(values))
        if (value !=
            candidates[member].function.getBody().front().getArgument(0))
          return failure();
      return success();
    }
    auto internal = internalResults.find(templateValue);
    if (internal != internalResults.end()) {
      for (auto [member, value] : llvm::enumerate(values))
        if (value !=
            memberOperations[member][internal->second.operation]->getResult(
                internal->second.result))
          return failure();
      return success();
    }
    auto [external, inserted] =
        externalIndices.try_emplace(templateValue, externalIndices.size());
    unsigned index = external->second;
    for (auto [member, value] : llvm::enumerate(values)) {
      if (inserted)
        memberExternals[member].push_back(value);
      else if (memberExternals[member][index] != value)
        return failure();
    }
    return success();
  };
  for (auto [operationIndex, operation] : llvm::enumerate(templateOperations))
    for (auto [operandIndex, operand] :
         llvm::enumerate(operation->getOperands())) {
      SmallVector<Value> values;
      for (ArrayRef<Operation *> operations : memberOperations)
        values.push_back(operations[operationIndex]->getOperand(operandIndex));
      if (failed(registerValues(operand, values)))
        return bail();
    }
  for (auto [stateIndex, state] :
       llvm::enumerate(candidates.front().nextState)) {
    SmallVector<Value> values;
    for (Candidate &candidate : candidates) {
      if (candidate.nextState.size() != candidates.front().nextState.size())
        return bail();
      values.push_back(candidate.nextState[stateIndex]);
    }
    if (failed(registerValues(state, values)))
      return bail();
  }

  SmallVector<Type> helperInputs;
  helperInputs.reserve(externalIndices.size() + 1);
  helperInputs.push_back(
      candidates.front().function.getBody().front().getArgument(0).getType());
  SmallVector<Value> templateExternals(externalIndices.size());
  for (auto [value, index] : externalIndices) {
    helperInputs.push_back({});
    templateExternals[index] = value;
  }
  for (auto [index, value] : llvm::enumerate(templateExternals))
    helperInputs[index + 1] = value.getType();
  SmallVector<Type> helperResults;
  for (Value state : candidates.front().nextState)
    helperResults.push_back(state.getType());
  for (unsigned operationIndex : deferredDriveOperations) {
    auto drive =
        cast<sim::SimDriverDriveInertialOp>(templateOperations[operationIndex]);
    helperResults.push_back(drive.getValue().getType());
  }
  helperResults.push_back(builder.getI1Type());

  OpBuilder helperBuilder = OpBuilder::atBlockEnd(&design.getBody().front());
  FunctionType helperType =
      FunctionType::get(design.getContext(), helperInputs, helperResults);
  StringAttr fingerprintAttr = helperBuilder.getStringAttr(memberFingerprint);
  auto helperKey = std::make_pair(fingerprintAttr, helperType);
  sim::SimFuncOp helper = inputIndex.primitiveHelpers.lookup(helperKey);
  if (!helper) {
    SmallString<48> helperName;
    (kernel.getSymName() + ".__member").toVector(helperName);
    if (symbols.lookup(helperName)) {
      unsigned helperCounter = 0;
      helperName = SymbolTable::generateSymbolName<48>(
          helperName,
          [&](StringRef candidate) {
            return symbols.lookup(candidate) != nullptr;
          },
          helperCounter);
    }
    uint64_t helperScope =
        codeUnits.getScope(candidates.front().function).value_or(0);
    uint64_t helperCodeUnit = codeUnits.allocate(helperScope);
    memberHelperDeclaration = sim::SimCodeUnitDeclOp::create(
        helperBuilder, kernel.getLoc(), helperCodeUnit, helperScope,
        sim::EntryKind::Function, helperBuilder.getStringAttr(helperName),
        helperBuilder.getStringAttr("generated primitive cohort member"),
        helperBuilder.getUnitAttr());
    SmallVector<DictionaryAttr> helperArgumentAttrs(
        helperInputs.size(), helperBuilder.getDictionaryAttr({}));
    helperArgumentAttrs.front() = candidates.front().function.getArgAttrDict(0);
    for (DictionaryAttr &attrs :
         MutableArrayRef(helperArgumentAttrs).drop_front())
      attrs = helperBuilder.getDictionaryAttr(
          sim::named<sim::metadata::CaptureKind>(sim::CaptureKindAttr::get(
              helperBuilder.getContext(), sim::CaptureKind::Formal)));
    SmallVector<NamedAttribute> helperAttributes{helperBuilder.getNamedAttr(
        "code_unit_id", helperBuilder.getI64IntegerAttr(helperCodeUnit))};
    helper = sim::SimFuncOp::create(helperBuilder, kernel.getLoc(), helperName,
                                    helperType, sim::EntryKind::Function,
                                    helperAttributes, helperArgumentAttrs);
    memberHelper = helper;
    symbols.insert(helper);
    SymbolTable::setSymbolVisibility(helper, SymbolTable::Visibility::Private);
    ::talos::schedule::set<::talos::schedule::Field::OutlinedPrimitiveMember>(
        helper, helperBuilder.getUnitAttr());
    ::talos::schedule::set<
        ::talos::schedule::Field::OutlinedPrimitiveFingerprint>(
        helper, fingerprintAttr);
    helper->setAttr(
        "passthrough",
        helperBuilder.getArrayAttr({helperBuilder.getStringAttr("noinline")}));
    IRMapping helperMapping;
    helperMapping.map(
        candidates.front().function.getBody().front().getArgument(0),
        helper.getBody().front().getArgument(0));
    for (auto [value, argument] :
         llvm::zip_equal(templateExternals,
                         helper.getBody().front().getArguments().drop_front()))
      helperMapping.map(value, argument);
    helperBuilder.setInsertionPointToStart(&helper.getBody().front());
    Value helperChanged = arith::ConstantOp::create(
        helperBuilder, kernel.getLoc(), helperBuilder.getI1Type(),
        helperBuilder.getBoolAttr(false));
    auto recordRawChange = [&](Location location, Value driver, Value value) {
      Value previous = sim::SimDriverReadOp::create(helperBuilder, location,
                                                    value.getType(), driver);
      Value rawChanged = createPackedCaseComparison(
          helperBuilder, location, sim::CompareKind::CaseNe, previous, value);
      helperChanged = arith::OrIOp::create(helperBuilder, location,
                                           helperChanged, rawChanged);
    };
    for (Operation *operation : templateOperations) {
      if (isa<sim::SimDriverDriveInertialOp>(operation))
        continue;
      if (auto drive = dyn_cast<sim::SimDriverDriveOp>(operation)) {
        Value driver = helperMapping.lookup(drive.getDriver());
        Value value = helperMapping.lookup(drive.getValue());
        recordRawChange(drive.getLoc(), driver, value);
        auto replacement = sim::SimDriverDriveChangedOp::create(
            helperBuilder, drive.getLoc(), driver, value);
        replacement->setAttrs(drive->getAttrs());
        ::talos::schedule::set<::talos::schedule::Field::DeferNetResolution>(
            replacement, helperBuilder.getUnitAttr());
        continue;
      }
      if (auto drive = dyn_cast<sim::SimDriverDriveChangedOp>(operation)) {
        // A delayed-only sequential UDP's unused initial-state
        // canonicalization must not pre-write the raw driver plane: the
        // selected inertial site compares against that plane to schedule its
        // first publication. No immediate resolver exists in this shape.
        if (resolveDriveOperations.empty() &&
            !deferredDriveOperations.empty() && drive.getChanged().use_empty())
          continue;
        Value driver = helperMapping.lookup(drive.getDriver());
        Value value = helperMapping.lookup(drive.getValue());
        recordRawChange(drive.getLoc(), driver, value);
        Operation *cloned = helperBuilder.clone(*operation, helperMapping);
        ::talos::schedule::set<::talos::schedule::Field::DeferNetResolution>(
            cloned, helperBuilder.getUnitAttr());
        continue;
      }
      helperBuilder.clone(*operation, helperMapping);
      // Sequential UDP initialization canonicalizes its private Z sentinel
      // through an unused drive_changed before the table evaluation. Keep the
      // raw write in program order, but let the concrete final publication in
      // the selected kernel arm resolve and notify the component once.
    }
    SmallVector<Value> helperReturn;
    for (Value state : candidates.front().nextState) {
      Value mapped = helperMapping.lookupOrNull(state);
      if (!mapped)
        return bail();
      helperReturn.push_back(mapped);
    }
    for (unsigned operationIndex : deferredDriveOperations) {
      auto drive = cast<sim::SimDriverDriveInertialOp>(
          templateOperations[operationIndex]);
      SmallVector<Value, 4> returned{drive.getValue(), drive.getRiseDelay(),
                                     drive.getFallDelay(),
                                     drive.getTurnoffDelay()};
      Value mapped = helperMapping.lookupOrNull(returned.front());
      if (!mapped)
        return bail();
      helperReturn.push_back(mapped);
    }
    helperReturn.push_back(helperChanged);
    sim::SimReturnOp::create(helperBuilder, kernel.getLoc(), helperReturn);
  }

  // Keep continuation state in independent typed lanes. A UDP's carried
  // previous input is normalized (in particular Z becomes X), whereas the
  // union-watch snapshot above is the raw watched value. Conflating the two
  // would corrupt edge matching and would also let an idle member inherit a
  // different member's state.
  SmallVector<Value> currentStates;
  SmallVector<unsigned> stateOffsets;
  for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
    stateOffsets.push_back(currentStates.size());
    for (auto [argument, initial] : llvm::zip_equal(
             candidate.body->getArguments(), candidate.initialState)) {
      BlockArgument state =
          body->addArgument(argument.getType(), kernel.getLoc());
      currentStates.push_back(state);
      Value mappedInitial = mapping->lookupOrNull(initial);
      if (!mappedInitial)
        return bail();
      entryOperands.push_back(mappedInitial);
    }
  }
  cf::BranchOp::create(builder, kernel.getLoc(), body, entryOperands);

  builder.setInsertionPointToStart(body);
  Type maskType = builder.getI64Type();
  Value dirty = arith::ConstantOp::create(builder, kernel.getLoc(), maskType,
                                          builder.getI64IntegerAttr(0));
  for (const Watch &watch : watchSnapshots) {
    Value current =
        loadWatched(builder, kernel.getLoc(), watch.handle, watch.comparison);
    if (!current)
      return bail();
    Value equal = createPackedCaseComparison(builder, kernel.getLoc(),
                                             sim::CompareKind::CaseEq, current,
                                             watch.previous);
    Value changed = arith::XOrIOp::create(
        builder, kernel.getLoc(), equal,
        arith::ConstantOp::create(builder, kernel.getLoc(), builder.getI1Type(),
                                  builder.getBoolAttr(true)));
    Value bit = arith::ConstantOp::create(
        builder, kernel.getLoc(), maskType,
        builder.getI64IntegerAttr(uint64_t{1} << watch.candidate));
    Value selected =
        arith::SelectOp::create(builder, kernel.getLoc(), changed, bit, dirty);
    dirty = arith::OrIOp::create(builder, kernel.getLoc(), dirty, selected);
  }
  Value allDirty = arith::ConstantOp::create(
      builder, kernel.getLoc(), maskType,
      builder.getI64IntegerAttr(candidates.size() == 64
                                    ? UINT64_MAX
                                    : (uint64_t{1} << candidates.size()) - 1));
  dirty = arith::SelectOp::create(builder, kernel.getLoc(), initialize,
                                  allDirty, dirty);

  auto downstreamMasks = getDownstreamMasks(/*liveOnly=*/false);
  if (!downstreamMasks)
    return bail();

  Value currentMask = dirty;
  Block *test = body;
  for (auto [candidateIndex, pair] :
       llvm::enumerate(llvm::zip_equal(candidates, mappings))) {
    auto &[candidate, mapping] = pair;
    builder.setInsertionPointToEnd(test);
    Value bit = arith::ConstantOp::create(
        builder, kernel.getLoc(), maskType,
        builder.getI64IntegerAttr(uint64_t{1} << candidateIndex));
    Value selectedBits =
        arith::AndIOp::create(builder, kernel.getLoc(), currentMask, bit);
    Value selected = arith::CmpIOp::create(
        builder, kernel.getLoc(), arith::CmpIPredicate::ne, selectedBits,
        arith::ConstantOp::create(builder, kernel.getLoc(), maskType,
                                  builder.getI64IntegerAttr(0)));
    Block *execute = new Block;
    Block *next = new Block;
    BlockArgument nextMask = next->addArgument(maskType, kernel.getLoc());
    SmallVector<BlockArgument> nextStates;
    for (Value state : currentStates)
      nextStates.push_back(next->addArgument(state.getType(), kernel.getLoc()));
    kernel.getBody().push_back(execute);
    kernel.getBody().push_back(next);
    SmallVector<Value> skippedStates{currentMask};
    llvm::append_range(skippedStates, currentStates);
    cf::CondBranchOp::create(builder, kernel.getLoc(), selected, execute,
                             ValueRange{}, next, skippedStates);

    builder.setInsertionPointToStart(execute);
    unsigned stateOffset = stateOffsets[candidateIndex];
    for (auto [argument, state] : llvm::zip_equal(
             candidate.body->getArguments(),
             ArrayRef<Value>(currentStates)
                 .slice(stateOffset, candidate.initialState.size())))
      mapping->map(argument, state);
    SmallVector<Value> callOperands;
    callOperands.push_back(
        mapping->lookup(candidate.function.getBody().front().getArgument(0)));
    for (Value value : memberExternals[candidateIndex]) {
      Value mapped = mapping->lookupOrNull(value);
      if (!mapped)
        return bail();
      callOperands.push_back(mapped);
    }
    sim::SimCallOp call = sim::SimCallOp::create(
        builder, kernel.getLoc(), helperResults, helper.getSymNameAttr(),
        callOperands, ArrayAttr{}, ArrayAttr{});
    Value rawChanged = call.getResults().back();
    Value changed =
        arith::ConstantOp::create(builder, kernel.getLoc(), builder.getI1Type(),
                                  builder.getBoolAttr(false));
    unsigned resultIndex = candidate.nextState.size();
    if (!resolveDriveOperations.empty()) {
      Block *resolve = new Block;
      Block *afterResolve = new Block;
      BlockArgument resolvedChanged =
          afterResolve->addArgument(builder.getI1Type(), kernel.getLoc());
      kernel.getBody().push_back(resolve);
      kernel.getBody().push_back(afterResolve);
      Value unchanged = arith::ConstantOp::create(builder, kernel.getLoc(),
                                                  builder.getI1Type(),
                                                  builder.getBoolAttr(false));
      cf::CondBranchOp::create(builder, kernel.getLoc(), rawChanged, resolve,
                               ValueRange{}, afterResolve,
                               ValueRange{unchanged});
      builder.setInsertionPointToStart(resolve);
      Value publishedChanged = unchanged;
      for (unsigned operationIndex : resolveDriveOperations) {
        auto drive = cast<sim::SimDriverDriveOp>(
            memberOperations[candidateIndex][operationIndex]);
        Value driver = mapping->lookupOrNull(drive.getDriver());
        if (!driver)
          return bail();
        Value value = sim::SimDriverReadOp::create(
            builder, drive.getLoc(), drive.getValue().getType(), driver);
        auto resolver = sim::SimDriverDriveChangedOp::create(
            builder, drive.getLoc(), driver, value);
        resolver->setAttrs(drive->getAttrs());
        if (std::optional<ExactDriverSlice> exact =
                resolveExactDriverSlice(driver)) {
          ::talos::schedule::set<::talos::schedule::Field::ExactDriverId>(
              resolver, builder.getI64IntegerAttr(exact->id));
          ::talos::schedule::set<::talos::schedule::Field::ExactDriverLow>(
              resolver, builder.getI64IntegerAttr(exact->lowBit));
        }
        publishedChanged = arith::OrIOp::create(
            builder, drive.getLoc(), publishedChanged, resolver.getChanged());
      }
      cf::BranchOp::create(builder, kernel.getLoc(), afterResolve,
                           ValueRange{publishedChanged});
      builder.setInsertionPointToStart(afterResolve);
      changed = resolvedChanged;
    }
    for (unsigned operationIndex : deferredDriveOperations) {
      auto drive = cast<sim::SimDriverDriveInertialOp>(
          memberOperations[candidateIndex][operationIndex]);
      IRMapping driveMapping;
      Value driver = mapping->lookupOrNull(drive.getDriver());
      if (!driver)
        return bail();
      driveMapping.map(drive.getDriver(), driver);
      driveMapping.map(drive.getValue(), call.getResult(resultIndex++));
      for (Value delay : {drive.getRiseDelay(), drive.getFallDelay(),
                          drive.getTurnoffDelay()}) {
        Value mapped = driveMapping.lookupOrNull(delay);
        if (!mapped) {
          auto constant = delay.getDefiningOp<sim::SimTimeConstantOp>();
          if (!constant)
            return bail();
          Operation *cloned = builder.clone(*constant, driveMapping);
          mapped = cloned->getResult(0);
        }
      }
      builder.clone(*drive, driveMapping);
    }
    if (resultIndex + 1 != call.getNumResults())
      return bail();
    Value nextValue = currentMask;
    if ((*downstreamMasks)[candidateIndex] != 0) {
      Value downstream = arith::ConstantOp::create(
          builder, kernel.getLoc(), maskType,
          builder.getI64IntegerAttr((*downstreamMasks)[candidateIndex]));
      Value propagated = arith::OrIOp::create(builder, kernel.getLoc(),
                                              currentMask, downstream);
      nextValue = arith::SelectOp::create(builder, kernel.getLoc(), changed,
                                          propagated, currentMask);
    }
    SmallVector<Value> updatedStates(currentStates);
    for (auto [index, state] : llvm::enumerate(
             call.getResults().take_front(candidate.nextState.size())))
      updatedStates[stateOffset + index] = state;
    SmallVector<Value> nextOperands{nextValue};
    llvm::append_range(nextOperands, updatedStates);
    cf::BranchOp::create(builder, kernel.getLoc(), next, nextOperands);
    test = next;
    currentMask = nextMask;
    currentStates.assign(nextStates.begin(), nextStates.end());
  }
  builder.setInsertionPointToEnd(test);
  cf::BranchOp::create(builder, kernel.getLoc(), wait);

  SmallVector<Value> watched;
  SmallVector<int32_t> edges;
  for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
    if (auto change = dyn_cast<sim::SimSuspendChangeOp>(candidate.suspend)) {
      watched.push_back(mapping->lookup(change.getWatched()));
      edges.push_back(static_cast<int32_t>(sim::EdgeKind::Change));
    } else {
      auto any = cast<sim::SimSuspendAnyOp>(candidate.suspend);
      for (auto [value, edge] :
           llvm::zip_equal(any.getWatched(), any.getEdges())) {
        watched.push_back(mapping->lookup(value));
        edges.push_back(edge);
      }
    }
  }
  builder.setInsertionPointToStart(wait);
  Value resumed =
      arith::ConstantOp::create(builder, kernel.getLoc(), builder.getI1Type(),
                                builder.getBoolAttr(false));
  SmallVector<Value> waitOperands(watched);
  waitOperands.push_back(resumed);
  for (const Watch &watch : watchSnapshots) {
    Value snapshot =
        loadWatched(builder, kernel.getLoc(), watch.handle, watch.comparison);
    if (!snapshot)
      return bail();
    waitOperands.push_back(snapshot);
  }
  llvm::append_range(waitOperands, currentStates);
  sim::SimSuspendAnyOp::create(builder, kernel.getLoc(), waitOperands,
                               builder.getDenseI32ArrayAttr(edges), ownerSite,
                               sim::EventRegionAttr{}, body);

  builder.setInsertionPoint(insertionSpawn);
  sim::SimSpawnOp::create(builder, kernel.getLoc(), kernel.getSymNameAttr(),
                          operands, ArrayAttr{}, ArrayAttr{});
  for (Candidate &candidate : candidates)
    candidate.spawn.erase();
  for (Candidate &candidate : candidates) {
    inputIndex.retargetCoverageKeepalives(candidate.function, kernel);
    symbols.erase(candidate.function);
  }
  // Publish only completed helpers; rejected cohorts erase their temporary
  // helper without leaving a stale entry for the next cohort.
  inputIndex.primitiveHelpers.try_emplace(helperKey, helper);
  return kernel;
}

FailureOr<sim::SimFuncOp> materializeFusion(
    sim::SimDesignOp design, SymbolTable &symbols, CodeUnitIndex &codeUnits,
    FusionInputIndex &inputIndex, schedule::ComputeFusionAttr fusion,
    schedule::ComputeGraphAttr graph,
    const analysis::HandleDataflowAnalysis &provenance,
    const DenseMap<uint32_t, uint32_t> &scheduleOrder,
    const DenseMap<uint32_t, uint32_t> &resumeTargets,
    const DenseMap<StringAttr, uint32_t> &entryOrder,
    const DenseMap<StringAttr, SmallVector<sim::SimSpawnOp>> &spawnsByCallee,
    bool evalBodyFusion, uint64_t &eliminatedTerminationPolls,
    uint64_t &ifConvertedNBAs, uint64_t &sharedStableConditions,
    uint64_t &promotedPrivateStores,
    std::unique_ptr<PrivateStaticAccessIndex> &accessIndex,
    llvm::StringMap<uint64_t> &rejections) {
  // Tally the reason instead of emitting a diagnostic per rejection: a remark
  // here is attached to design IR and would serialize the module once per
  // rejected cohort. The caller reports the distribution once.
  auto rejectEval = [&](StringRef reason) -> FailureOr<sim::SimFuncOp> {
    ++rejections[reason];
    return failure();
  };
  SmallVector<BodyFusionCandidate, 4> candidates;
  schedule::ComputeEffectAttr commonSensitivity;
  for (int64_t member : fusion.getFragments().asArrayRef()) {
    if (member < 0 || static_cast<uint64_t>(member) >= graph.getNodes().size())
      return rejectEval("invalid member");
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
        graph.getNodes()[static_cast<size_t>(member)]);
    if (!fragment)
      return rejectEval("member is not a fragment");
    schedule::ComputeEffectAttr sensitivity = getDirectSensitivity(fragment);
    if (!sensitivity || (commonSensitivity && sensitivity != commonSensitivity))
      return rejectEval("sensitivity mismatch");
    commonSensitivity = sensitivity;
    sim::SimFuncOp function =
        symbols.lookup<sim::SimFuncOp>(fragment.getFunction().getValue());
    auto spawns = function ? spawnsByCallee.find(function.getSymNameAttr())
                           : spawnsByCallee.end();
    auto resume = resumeTargets.find(static_cast<uint32_t>(member));
    sim::SimFuncOp spawningFunction =
        function && spawns != spawnsByCallee.end() && spawns->second.size() == 1
            ? spawns->second.front()->getParentOfType<sim::SimFuncOp>()
            : sim::SimFuncOp{};
    if (!function || !isSupportedEntryKind(function.getEntryKind()) ||
        !isComputeBodyFusionEligible(function, provenance,
                                     /*bindsSourceRandom=*/false, &symbols) ||
        spawns == spawnsByCallee.end() || spawns->second.size() != 1 ||
        !spawningFunction ||
        spawningFunction.getEntryKind() != sim::EntryKind::RootInitializer ||
        !spawns->second.front()->getResult(0).use_empty() ||
        resume == resumeTargets.end())
      return rejectEval("actor/spawn/resume eligibility");

    Block *wait =
        analysis::lookupComputeGraphBlock(function, fragment.getBlock());
    bool coverageWait =
        wait &&
        llvm::all_of(wait->without_terminator(), [](Operation &operation) {
          return isa<arith::ConstantOp, sim::SimCoveragePointHitOp>(operation);
        });
    if (!coverageWait || !isTypedDirectWait(wait->getTerminator()) ||
        wait->getNumSuccessors() != 1 ||
        !hasOnlyPureEntryPreamble(function, wait)) {
      return rejectEval("wait shape");
    }
    unsigned suspensionCount = 0;
    function.walk([&](Operation *operation) {
      suspensionCount += sim::isTypedSuspensionOp(operation);
    });
    if (suspensionCount != 1)
      return rejectEval("multiple suspensions");

    BodyFusionCandidate candidate;
    candidate.function = function;
    candidate.instanceScope = codeUnits.getScope(function).value_or(0);
    candidate.spawn = spawns->second.front();
    candidate.wait = wait;
    candidate.body = wait->getSuccessor(0);
    auto entryBranch = cast<cf::BranchOp>(
        candidate.function.getBody().front().getTerminator());
    candidate.threadedEntryValues.append(entryBranch.getDestOperands().begin(),
                                         entryBranch.getDestOperands().end());
    if (candidate.threadedEntryValues.size() != wait->getNumArguments() ||
        candidate.body->getNumArguments() != wait->getNumArguments())
      return rejectEval("threaded wait/body arity mismatch");
    if (!hasInvariantWaitArguments(candidate))
      return rejectEval("changing wait arguments");
    candidate.resumeTarget = resume->second;
    auto functionEntry = entryOrder.find(function.getSymNameAttr());
    if (functionEntry == entryOrder.end())
      return rejectEval("missing entry order");
    candidate.entryOrder = functionEntry->second;
    if (!collectBodyBlocks(candidate) || !hasOnlyTerminationReturns(candidate))
      return rejectEval("body reachability/return shape");
    collectLiveEntryPreamble(candidate);
    candidates.push_back(std::move(candidate));
  }
  if (candidates.size() < 2)
    return rejectEval("too few candidates");
  for (BodyFusionCandidate &candidate : candidates) {
    auto order = scheduleOrder.find(candidate.resumeTarget);
    if (order == scheduleOrder.end())
      return rejectEval("missing ready order");
    candidate.resumeOrder = order->second;
  }
  llvm::sort(candidates, [](const auto &lhs, const auto &rhs) {
    return lhs.resumeOrder < rhs.resumeOrder;
  });

  {
    uint64_t instanceScope = candidates.front().instanceScope;
    sim::EventRegion homeRegion = candidates.front().function.getHomeRegion();
    sim::ExecutionDomain domain = candidates.front().function.getDomain();
    if (llvm::any_of(candidates, [&](BodyFusionCandidate &candidate) {
          return candidate.instanceScope != instanceScope ||
                 candidate.function.getHomeRegion() != homeRegion ||
                 candidate.function.getDomain() != domain;
        }))
      return rejectEval("members cross an elaborated instance or domain");
  }

  // IEEE 1800-2023 4.6-4.7 permit choosing these same-trigger Active events
  // consecutively, even if an earlier member wakes an outside consumer. Keep
  // every publication and enqueue; the common loop runs those consumers after
  // this activation. This changes only cross-process race ordering.
  //
  // A member must not change the cohort's own trigger: an earlier member can
  // already be waiting again when a later member publishes that transition.
  // Collapsing their rearm points would lose that activation. NBA edges are
  // different: commits occur only after all Active work has returned.
  llvm::SmallDenseSet<uint32_t> candidateFragments;
  for (BodyFusionCandidate &candidate : candidates) {
    auto found = inputIndex.fragments.find(candidate.function.getSymNameAttr());
    if (found == inputIndex.fragments.end())
      continue;
    for (uint32_t index : found->second) {
      auto fragment =
          cast<schedule::ComputeFragmentAttr>(graph.getNodes()[index]);
      if (fragment.getTier() != schedule::ComputeTierKind::Native)
        return rejectEval("non-native member fragment");
      candidateFragments.insert(index);
    }
  }
  for (uint32_t fragment : candidateFragments) {
    auto outgoing = inputIndex.outgoingEdges.find(fragment);
    if (outgoing == inputIndex.outgoingEdges.end())
      continue;
    for (schedule::ComputeEdgeAttr edge : outgoing->second) {
      if (edge.getKind() == schedule::ComputeEdgeKind::Spawn)
        return rejectEval("spawn within cohort");
      if (edge.getKind() == schedule::ComputeEdgeKind::Sensitivity &&
          candidateFragments.contains(edge.getTarget()))
        return rejectEval("cohort changes its own trigger");
    }
  }

  // Pure entry preambles and unobserved root-spawn handles allow the common
  // wait to be registered once. Eligibility excludes task/control boundaries;
  // always_comb/always_latch startup and sensitivity retain their own path.

  SmallVector<Value> operands;
  SmallVector<Type> inputTypes;
  SmallVector<DictionaryAttr> argumentAttrs;
  DenseMap<Value, unsigned> operandIndices;
  sim::SimSpawnOp insertionSpawn = candidates.front().spawn;
  for (BodyFusionCandidate &candidate : candidates) {
    if (candidate.spawn->getBlock() != insertionSpawn->getBlock())
      return rejectEval("spawns in different blocks");
    if (insertionSpawn->isBeforeInBlock(candidate.spawn))
      insertionSpawn = candidate.spawn;
    Block &entry = candidate.function.getBody().front();
    if (entry.getNumArguments() != candidate.spawn.getNumOperands())
      return rejectEval("spawn arity mismatch");
    for (auto [argument, operand] :
         llvm::zip_equal(entry.getArguments(), candidate.spawn.getOperands())) {
      auto [found, inserted] =
          operandIndices.try_emplace(operand, operands.size());
      unsigned index = found->second;
      DictionaryAttr attrs =
          candidate.function.getArgAttrDict(argument.getArgNumber());
      if (inserted) {
        operands.push_back(operand);
        inputTypes.push_back(argument.getType());
        argumentAttrs.push_back(attrs);
      } else if (inputTypes[index] != argument.getType() ||
                 argumentAttrs[index] != attrs) {
        return rejectEval("incompatible shared capture");
      }
      candidate.fusedArguments.push_back(index);
    }
  }

  sim::SimFuncOp first = candidates.front().function;
  unsigned symbolCounter = 0;
  SmallString<32> symbolBase;
  ("__talos_fused_" + Twine(fusion.getId())).toVector(symbolBase);
  SmallString<32> name = SymbolTable::generateSymbolName<32>(
      symbolBase,
      [&](StringRef candidate) { return symbols.lookup(candidate) != nullptr; },
      symbolCounter);
  SmallVector<NamedAttribute> fusedAttributes;
  if (IntegerAttr codeUnit = first.getCodeUnitIdAttr())
    fusedAttributes.emplace_back(first.getCodeUnitIdAttrName(), codeUnit);
  OpBuilder builder = OpBuilder::atBlockEnd(&design.getBody().front());
  sim::SimFuncOp fused = sim::SimFuncOp::create(
      builder, first.getLoc(), name,
      FunctionType::get(design.getContext(), inputTypes, TypeRange{}),
      first.getEntryKind(), fusedAttributes, argumentAttrs);
  fused.setHomeRegion(first.getHomeRegion());
  fused.setDomain(first.getDomain());
  symbols.insert(fused);
  SymbolTable::setSymbolVisibility(fused, SymbolTable::Visibility::Private);
  schedule::addEvalRoles(fused, schedule::EvalRole::FusedKernel);
  ::talos::schedule::set<schedule::metadata::nativeRegionBody>(
      fused, builder.getUnitAttr());
  ::talos::schedule::set<schedule::metadata::evalReconstructsContinuationArgs>(
      fused, builder.getUnitAttr());
  ::talos::schedule::set<::talos::schedule::Field::EvalFusionGroup>(
      fused, builder.getI32IntegerAttr(fusion.getId()));
  // Preserve typed source identities across graph rebuilding. Native eval
  // lowering resolves these actor continuations into the new graph's fragment
  // inventory; it never compares the old fragment ordinals directly.
  SmallVector<Attribute> sourceOwners;
  sourceOwners.reserve(candidates.size());
  for (BodyFusionCandidate &candidate : candidates) {
    ContinuationSiteAttrInterface site;
    if (auto suspend =
            dyn_cast<sim::SimSuspendChangeOp>(candidate.wait->getTerminator()))
      site = suspend.getSiteAttr();
    else if (auto suspend = dyn_cast<sim::SimSuspendEdgeOp>(
                 candidate.wait->getTerminator()))
      site = suspend.getSiteAttr();
    if (!site)
      return rejectEval("source owner has no stable continuation");
    auto source =
        inputIndex.sourceCodeUnits.find(candidate.function.getSymNameAttr());
    IntegerAttr codeUnit = source == inputIndex.sourceCodeUnits.end()
                               ? candidate.function.getCodeUnitIdAttr()
                               : source->second;
    if (!codeUnit)
      return rejectEval("source owner has no stable code unit");
    sourceOwners.push_back(schedule::SourceOwnerAttr::get(
        builder.getContext(), codeUnit,
        builder.getI32IntegerAttr(site.getId())));
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalSourceOwners>(
      fused, builder.getArrayAttr(sourceOwners));
  // This closed-world fused activation cannot call foreign code or suspend
  // while its body is running. Mark it so native lowering can prove which NBA
  // sites are safe in the clean body selected by AOT actor dispatch.
  if (analysis::SimulationVPIAnalysis::compute(design).allowsWrite())
    ::talos::schedule::set<schedule::metadata::nativeGuardedSpecializationBody>(
        fused, builder.getUnitAttr());

  Block &entry = fused.getBody().front();
  Block *wait = new Block;
  fused.getBody().push_back(wait);
  SmallVector<std::unique_ptr<IRMapping>> mappings;
  mappings.reserve(candidates.size());
  SmallVector<DenseMap<Block *, Block *>> clonedBlocks(candidates.size());
  for (auto [candidateIndex, candidate] : llvm::enumerate(candidates)) {
    auto mapping = std::make_unique<IRMapping>();
    for (auto [argument, fusedIndex] :
         llvm::zip_equal(candidate.function.getBody().front().getArguments(),
                         candidate.fusedArguments))
      mapping->map(argument, entry.getArgument(fusedIndex));
    for (Block *source : candidate.bodyBlocks) {
      Block *cloned = new Block;
      fused.getBody().push_back(cloned);
      mapping->map(source, cloned);
      if (source == candidate.body && !candidate.threadedEntryValues.empty()) {
        clonedBlocks[candidateIndex][source] = cloned;
        continue;
      }
      for (BlockArgument argument : source->getArguments()) {
        BlockArgument clonedArgument =
            cloned->addArgument(argument.getType(), argument.getLoc());
        mapping->map(argument, clonedArgument);
      }
      clonedBlocks[candidateIndex][source] = cloned;
    }
    mappings.push_back(std::move(mapping));
  }
  for (auto [index, candidate] : llvm::enumerate(candidates)) {
    Block *next =
        index + 1 == candidates.size()
            ? wait
            : clonedBlocks[index + 1].lookup(candidates[index + 1].body);
    mappings[index]->map(candidate.wait, next);
  }

  auto applySourceOwner = [](Operation *root, Attribute sourceOwner) {
    root->walk([&](Operation *operation) {
      if (!::talos::schedule::has<schedule::metadata::evalSourceOwner>(
              operation))
        ::talos::schedule::set<schedule::metadata::evalSourceOwner>(
            operation, cast<schedule::SourceOwnerAttr>(sourceOwner));
    });
  };

  builder.setInsertionPointToStart(&entry);
  for (auto [candidateIndex, pair] :
       llvm::enumerate(llvm::zip_equal(candidates, mappings))) {
    auto &[candidate, mapping] = pair;
    for (Operation *operation : candidate.entryPreamble) {
      Operation *cloned = builder.clone(*operation, *mapping);
      applySourceOwner(cloned, sourceOwners[candidateIndex]);
    }
  }
  for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
    for (auto [argument, value] : llvm::zip_equal(
             candidate.wait->getArguments(), candidate.threadedEntryValues))
      mapping->map(argument, mapping->lookup(value));
  }
  cf::BranchOp::create(builder, fused.getLoc(), wait);

  builder.setInsertionPointToStart(wait);
  // Each original actor executes its wait instrumentation at bootstrap and
  // after an activation. Keep those hits in the shared suspension block.
  for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings))
    for (Operation &operation : candidate.wait->without_terminator())
      builder.clone(operation, *mapping);
  // A forwarded value may also be a constant defined in the wait block.
  // Reconstruct activation arguments only after cloning that preamble.
  for (auto [candidate, mapping] : llvm::zip_equal(candidates, mappings)) {
    auto forwarded = cast<BranchOpInterface>(candidate.wait->getTerminator())
                         .getSuccessorOperands(0)
                         .getForwardedOperands();
    for (auto [argument, value] :
         llvm::zip_equal(candidate.body->getArguments(), forwarded))
      mapping->map(argument, mapping->lookup(value));
  }
  Operation *fusedWait = builder.clone(
      *candidates.front().wait->getTerminator(), *mappings.front());
  cast<BranchOpInterface>(fusedWait)
      .getSuccessorOperands(0)
      .getMutableForwardedOperands()
      .clear();
  for (auto [candidateIndex, pair] :
       llvm::enumerate(llvm::zip_equal(candidates, mappings))) {
    auto &[candidate, mapping] = pair;
    // The fused layout keeps the source block order, in which a dominating
    // definition can follow its use. Clone in depth-first order from the
    // activation entry so every definition is mapped before its uses.
    for (Block *source : llvm::depth_first(candidate.body)) {
      if (source == candidate.wait)
        continue;
      Block *destination = mapping->lookup(source);
      builder.setInsertionPointToEnd(destination);
      for (Operation &operation : *source) {
        Operation *cloned = builder.clone(operation, *mapping);
        if (auto branch = dyn_cast<BranchOpInterface>(cloned))
          for (auto [index, successor] :
               llvm::enumerate(operation.getSuccessors()))
            if (successor == candidate.wait)
              branch.getSuccessorOperands(index)
                  .getMutableForwardedOperands()
                  .clear();
        applySourceOwner(cloned, sourceOwners[candidateIndex]);
      }
    }
  }

  // LowerUnit inserts a termination poll after every direct function call.
  // Inlining intentionally leaves that control boundary behind because a
  // general callee may request termination. Compute-body fusion has a stronger
  // closed-world proof: every operation in every transitive callee was checked
  // by isComputeBodyFusionEligible, which excludes finish, stop, fatal, task
  // calls, and every other scheduler-writing operation. The scheduler also
  // never starts ordinary Active work after a pre-existing termination
  // request. Consequently these post-inline polls are invariantly false for
  // the duration of the fused activation.
  //
  // Remove the return diamonds here, before rebuilding the compute graph. In
  // addition to avoiding runtime scheduler reads, this joins the arithmetic
  // into larger basic blocks that downstream scalar and vector optimizers can
  // analyze together.
  SmallVector<cf::CondBranchOp> redundantPolls;
  fused.walk([&](cf::CondBranchOp branch) {
    auto requested =
        branch.getCondition().getDefiningOp<sim::SimTerminationRequestedOp>();
    if (!requested ||
        !isa<sim::SimReturnOp>(branch.getTrueDest()->getTerminator()))
      return;
    redundantPolls.push_back(branch);
  });
  for (cf::CondBranchOp branch : redundantPolls) {
    sim::SimTerminationRequestedOp requested =
        branch.getCondition().getDefiningOp<sim::SimTerminationRequestedOp>();
    Block *source = branch->getBlock();
    Block *continuation = branch.getFalseDest();
    bool canMerge = llvm::hasSingleElement(continuation->getPredecessors()) &&
                    continuation->getNumArguments() == 0 &&
                    branch.getFalseDestOperands().empty();
    // A loop header or a join takes arguments from the poll that precedes it.
    SmallVector<Value> forwarded(branch.getFalseDestOperands());
    branch.erase();
    if (requested->use_empty())
      requested.erase();
    if (canMerge) {
      source->getOperations().splice(source->end(),
                                     continuation->getOperations());
      continuation->erase();
    } else {
      builder.setInsertionPointToEnd(source);
      cf::BranchOp::create(builder, fused.getLoc(), continuation, forwarded);
    }
    ++eliminatedTerminationPolls;
  }

  builder.setInsertionPoint(insertionSpawn);
  sim::SimFuncOp spawningFunction =
      insertionSpawn->getParentOfType<sim::SimFuncOp>();
  sim::SimSpawnOp::create(builder, fused.getLoc(), fused.getSymNameAttr(),
                          operands, ArrayAttr{}, ArrayAttr{});
  for (BodyFusionCandidate &candidate : candidates)
    candidate.spawn.erase();
  for (BodyFusionCandidate &candidate : candidates) {
    if (accessIndex)
      accessIndex->erase(candidate.function);
    inputIndex.retargetCoverageKeepalives(candidate.function, fused);
    symbols.erase(candidate.function);
  }

  // Remove private activation temporaries before if-converting NBA diamonds.
  // Besides avoiding canonical state publication, this turns overwrite-arm
  // loads into SSA values so only genuinely speculatable arithmetic is moved
  // out of the branch.
  if (!accessIndex)
    accessIndex = std::make_unique<PrivateStaticAccessIndex>(design);
  else {
    accessIndex->refresh(spawningFunction);
    accessIndex->refresh(fused);
  }
  promotedPrivateStores += promotePrivateStaticTemporaries(fused, *accessIndex);
  ifConvertedNBAs += ifConvertConditionalNBAWrites(
      fused, wait, analysis::NBAMergeSafety(design));
  sharedStableConditions += shareStableBranchConditions(
      fused, clonedBlocks.front().lookup(candidates.front().body));

  // The true arms above are now unreachable single-return blocks. Erase only
  // blocks with no predecessors; any unexpected structure remains intact and
  // will be validated by the rebuilt graph.
  for (auto block = fused.getBody().begin(), end = fused.getBody().end();
       block != end;) {
    Block &current = *block++;
    if (&current != &entry && &current != wait && current.hasNoPredecessors() &&
        current.without_terminator().empty() &&
        isa<sim::SimReturnOp>(current.getTerminator()))
      current.erase();
  }

  if (evalBodyFusion) {
    SmallString<40> evalBase;
    (fused.getSymName() + ".__talos_eval_body").toVector(evalBase);
    unsigned evalCounter = 0;
    SmallString<40> evalName = SymbolTable::generateSymbolName<40>(
        evalBase,
        [&](StringRef candidate) {
          return symbols.lookup(candidate) != nullptr;
        },
        evalCounter);
    builder.setInsertionPointToEnd(&design.getBody().front());
    uint64_t evalScope = candidates.front().instanceScope;
    uint64_t evalCodeUnit = codeUnits.allocate(evalScope);
    sim::SimCodeUnitDeclOp::create(
        builder, fused.getLoc(), evalCodeUnit, evalScope,
        sim::EntryKind::Function, builder.getStringAttr(evalName),
        builder.getStringAttr("generated native eval body"),
        builder.getUnitAttr());
    SmallVector<NamedAttribute> evalAttributes{builder.getNamedAttr(
        "code_unit_id", builder.getI64IntegerAttr(evalCodeUnit))};
    sim::SimFuncOp evalBody = sim::SimFuncOp::create(
        builder, fused.getLoc(), evalName,
        FunctionType::get(design.getContext(), inputTypes, TypeRange{}),
        sim::EntryKind::Function, evalAttributes, argumentAttrs);
    symbols.insert(evalBody);
    schedule::inheritEvalRoles(fused, evalBody);
    schedule::addEvalRoles(evalBody, schedule::EvalRole::EvalBody);
    ::talos::schedule::set<::talos::schedule::Field::EvalBorrowedCaptures>(
        evalBody, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::EvalRawCaptures>(
        evalBody, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::EvalInstanceCoordinator>(
        evalBody, builder.getUnitAttr());
    ::talos::schedule::set<::talos::schedule::Field::EvalFusionGroup>(
        evalBody,
        ::talos::schedule::get<::talos::schedule::Field::EvalFusionGroup>(
            fused));
    ::talos::schedule::set<::talos::schedule::Field::EvalSourceOwners>(
        evalBody,
        ::talos::schedule::get<::talos::schedule::Field::EvalSourceOwners>(
            fused));
    ContinuationSiteAttrInterface activationSite;
    if (auto suspend = dyn_cast<sim::SimSuspendChangeOp>(wait->getTerminator()))
      activationSite = suspend.getSiteAttr();
    else if (auto suspend =
                 dyn_cast<sim::SimSuspendEdgeOp>(wait->getTerminator()))
      activationSite = suspend.getSiteAttr();
    else if (auto suspend =
                 dyn_cast<sim::SimSuspendAnyOp>(wait->getTerminator()))
      activationSite = suspend.getSiteAttr();
    else if (auto suspend =
                 dyn_cast<sim::SimSuspendObserveOp>(wait->getTerminator()))
      activationSite = suspend.getSiteAttr();
    if (!activationSite || activationSite.getId() == 0) {
      symbols.erase(evalBody);
      return fused;
    }
    // The source suspension may be erased by later fusion and CFG cleanup.
    // Carry its stable identity on the generated body so native scheduling
    // never has to retain or dereference transformation-owned operations.
    ::talos::schedule::set<::talos::schedule::Field::EvalContinuation>(
        evalBody, builder.getI32IntegerAttr(activationSite.getId()));
    SymbolTable::setSymbolVisibility(evalBody,
                                     SymbolTable::Visibility::Private);

    // The fusion plan is partitioned by elaborated instance.  Clone the
    // instance's scheduled activation bodies into one owner so the native
    // backend can optimize across process boundaries just as it can across
    // ordinary inlined module methods.  Large helpers within those bodies
    // remain subject to the normal inliner profitability model.
    Block &evalEntry = evalBody.getBody().front();
    IRMapping evalMapping;
    for (auto [source, destination] : llvm::zip_equal(
             fused.getBody().front().getArguments(), evalEntry.getArguments()))
      evalMapping.map(source, destination);
    builder.setInsertionPointToStart(&evalEntry);
    for (Operation &operation : fused.getBody().front().without_terminator())
      if (!isa<sim::SimCoveragePointHitOp>(operation))
        builder.clone(operation, evalMapping);
    // The shared wait may define constants forwarded into an activation.
    // Recreate them in the eval entry so cloned bodies never capture a value
    // from the original coroutine region. Coverage still belongs at rearm.
    for (Operation &operation : wait->without_terminator())
      if (isa<arith::ConstantOp>(operation))
        builder.clone(operation, evalMapping);

    Block *activation = wait->getSuccessor(0);
    SmallVector<Block *> activationBlocks;
    SmallVector<Block *> pending{activation};
    llvm::SmallPtrSet<Block *, 32> seen;
    while (!pending.empty()) {
      Block *source = pending.pop_back_val();
      if (source == wait || !seen.insert(source).second)
        continue;
      activationBlocks.push_back(source);
      for (Block *successor : source->getSuccessors())
        if (successor != wait)
          pending.push_back(successor);
    }
    for (Block *source : activationBlocks) {
      Block *destination = new Block;
      evalBody.getBody().push_back(destination);
      evalMapping.map(source, destination);
      for (BlockArgument argument : source->getArguments())
        evalMapping.map(argument, destination->addArgument(argument.getType(),
                                                           argument.getLoc()));
    }
    builder.setInsertionPointToEnd(&evalEntry);
    auto forwarded = cast<BranchOpInterface>(wait->getTerminator())
                         .getSuccessorOperands(0)
                         .getForwardedOperands();
    SmallVector<Value> entryOperands;
    for (Value value : forwarded)
      entryOperands.push_back(evalMapping.lookup(value));
    cf::BranchOp::create(builder, fused.getLoc(),
                         evalMapping.lookup(activation), entryOperands);

    bool cloneSupported = true;
    for (Block *source : activationBlocks) {
      builder.setInsertionPointToEnd(evalMapping.lookup(source));
      for (Operation &operation : *source) {
        if (&operation == source->getTerminator()) {
          if (auto branch = dyn_cast<cf::BranchOp>(operation);
              branch && branch.getDest() == wait) {
            for (Operation &waitOperation : wait->without_terminator())
              builder.clone(waitOperation, evalMapping);
            sim::SimReturnOp::create(builder, branch.getLoc(), ValueRange{});
            continue;
          }
          if (auto branch = dyn_cast<cf::CondBranchOp>(operation)) {
            bool trueWait = branch.getTrueDest() == wait;
            bool falseWait = branch.getFalseDest() == wait;
            if (trueWait || falseWait) {
              if (trueWait && falseWait) {
                for (Operation &waitOperation : wait->without_terminator())
                  builder.clone(waitOperation, evalMapping);
                sim::SimReturnOp::create(builder, branch.getLoc(),
                                         ValueRange{});
                continue;
              }
              Block *returnBlock = new Block;
              evalBody.getBody().push_back(returnBlock);
              OpBuilder returnBuilder = OpBuilder::atBlockEnd(returnBlock);
              for (Operation &waitOperation : wait->without_terminator())
                returnBuilder.clone(waitOperation, evalMapping);
              sim::SimReturnOp::create(returnBuilder, branch.getLoc(),
                                       ValueRange{});
              SmallVector<Value> trueOperands;
              SmallVector<Value> falseOperands;
              for (Value value : branch.getTrueDestOperands())
                trueOperands.push_back(evalMapping.lookup(value));
              for (Value value : branch.getFalseDestOperands())
                falseOperands.push_back(evalMapping.lookup(value));
              cf::CondBranchOp::create(
                  builder, branch.getLoc(),
                  evalMapping.lookup(branch.getCondition()),
                  trueWait ? returnBlock
                           : evalMapping.lookup(branch.getTrueDest()),
                  trueWait ? ValueRange{} : ValueRange{trueOperands},
                  falseWait ? returnBlock
                            : evalMapping.lookup(branch.getFalseDest()),
                  falseWait ? ValueRange{} : ValueRange{falseOperands});
              continue;
            }
          }
          if (llvm::is_contained(operation.getSuccessors(), wait)) {
            cloneSupported = false;
            break;
          }
        }
        builder.clone(operation, evalMapping);
      }
      if (!cloneSupported)
        break;
    }
    if (!cloneSupported) {
      symbols.erase(evalBody);
    } else {
      analysis::propagateActivationValueRoots(evalBody);
      preserveEvalNBASiteOrigins(evalBody);
      ::talos::schedule::set<::talos::schedule::Field::EvalBody>(
          fused, FlatSymbolRefAttr::get(evalBody.getSymNameAttr()));
      accessIndex->refresh(evalBody);
    }
  }

  accessIndex->refresh(fused);
  return fused;
}

/// A fusion needs settled-value and observer certificates. An Active
/// preemption of an original process needs neither: its reads, publications,
/// identity and original event control all remain (1800-2023 4.6/4.7/9.4.2).
/// Only a proved possible pulse cycle selects a different execution order.
std::optional<SmallVector<Operation *>>
mapPreemptionSites(ArrayRef<analysis::ActivationRegionStep> preemptions,
                   const analysis::HandleDataflowAnalysis &handles) {
  SmallVector<Operation *> sites;
  for (auto point : preemptions) {
    auto *source = point.activation->getSourceActivation();
    if (!point.operation) {
      sites.push_back(source->getSuspension());
      continue;
    }
    const auto *node = point.activation->getNode(point.operation);
    const auto &memory = point.activation->getMemory();
    SmallVector<Operation *> reads;
    if (!node->isRegion())
      reads.push_back(point.operation);
    else {
      DenseSet<Block *> visited;
      SmallVector<Block *> pending(node->operation->getSuccessors());
      while (!pending.empty()) {
        Block *block = pending.pop_back_val();
        if (block == node->join) {
          sites.push_back(source->getSuspension());
          continue;
        }
        if (!visited.insert(block).second)
          continue;
        Operation *first = nullptr;
        for (Operation &op : *block)
          if (memory.getReads().contains(&op) ||
              memory.getWrites().contains(&op)) {
            first = &op;
            break;
          }
        if (first)
          reads.push_back(first);
        else
          llvm::append_range(pending, block->getSuccessors());
      }
    }
    auto function = source->getSuspension()->getParentOfType<sim::SimFuncOp>();
    auto facts = handles.derive(function);
    DominanceInfo dominance(function);
    Block *body = source->getSuspension()->getSuccessor(0);
    for (Operation *read : reads) {
      auto load = dyn_cast<sim::SimRefLoadOp>(read);
      auto found = memory.getReads().find(read);
      if (!load || found == memory.getReads().end() ||
          found->second.size() != 1)
        return std::nullopt;
      auto range = found->second.front();
      Operation *matched = nullptr;
      bool ambiguous = false;
      function.walk([&](sim::SimRefLoadOp original) {
        // A unique exact memory site has one source snapshot. Debug
        // locations are not identity, and two same-range loads must never
        // be conflated to manufacture a handoff boundary.
        if (!dominance.dominates(body, original->getBlock()))
          return;
        auto handle = facts.find(original.getReference());
        if (handle == facts.end() || handle->second.dynamic ||
            !handle->second.descriptor || handle->second.low != range.low ||
            handle->second.width != range.width)
          return;
        auto root = analysis::ActivationMemoryAnalysis::getRoot(
            handle->second.resource, *handle->second.descriptor);
        if (!root || *root != range.root)
          return;
        ambiguous |= matched != nullptr;
        matched = original;
      });
      if (!matched || ambiguous)
        return std::nullopt;
      sites.push_back(matched);
    }
  }
  return sites;
}

/// Only delay a return to a repeating event control. A separate entry
/// edge to the wait lets the process arm normally when it starts. Leave
/// other suspensions and controls in other regions to the original order.
static Operation *getAnswerWait(sim::SimFuncOp function) {
  if (function.getEntryKind() != sim::EntryKind::Always ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      function.isExternal())
    return nullptr;
  auto entry = dyn_cast<cf::BranchOp>(function.getBody().front().getTerminator());
  if (!entry || entry.getDest()->getNumArguments())
    return nullptr;
  Operation *wait = entry.getDest()->getTerminator();
  if (!isa<sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
           sim::SimSuspendObserveOp, sim::SimSuspendChangeOp>(wait) ||
      !schedule::has<schedule::Field::RepeatingAlwaysWait>(wait) ||
      !analysis::resumesInEvalRegion(wait) || wait->getAttr("resume_region"))
    return nullptr;
  for (Block &block : function.getBody())
    if (block.getTerminator() != wait &&
        sim::isSuspensionOp(block.getTerminator()))
      return nullptr;
  return wait;
}

/// A process that watches a group output and makes a blocking write to
/// a group input can answer a pulse directly. Only use known ranges to
/// select a different order. No access is removed on the strength of this
/// query, including when the inventory is incomplete.
static bool answersDirectly(sim::SimFuncOp function,
                            ArrayRef<analysis::Range> inputs,
                            ArrayRef<analysis::Range> outputs) {
  auto summary = function.getEffectSummaryAttr();
  if (!summary)
    return false;
  bool watches = false, writes = false;
  for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
    if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor ||
        effect.getDeferred() || effect.getDynamic() || !effect.getWidth())
      continue;
    auto root = analysis::ActivationMemoryAnalysis::getRoot(
        effect.getResource(), effect.getDescriptor());
    if (!root)
      continue;
    analysis::Range range{*root, effect.getLow(), effect.getWidth()};
    if (effect.getEffect() == schedule::ComputeEffectKind::Watch)
      watches |= !analysis::intersect(outputs, {range}).empty();
    if (effect.getEffect() == schedule::ComputeEffectKind::Write)
      writes |= !analysis::intersect(inputs, {range}).empty();
  }
  return watches && writes;
}

/// Can the responders wait again without feeding a change back into their
/// own answers? This selects an order only. Each edge still evaluates its
/// qualifier (9.4.2.3) and every store runs.
static bool
answersSettle(sim::SimDesignOp design, ArrayRef<Operation *> waits,
              DenseI64ArrayAttr immediateWriters,
              const analysis::HandleDataflowAnalysis &handles,
              std::optional<analysis::ActivationPhaseAnalysis> &phases) {
  using Resource = schedule::ComputeResourceKind;
  using Influence = analysis::NBAInfluenceAnalysis;
  SmallVector<Influence::Root> inputs;
  DenseMap<uint64_t, TypedAttr> stored;
  for (Operation *wait : waits) {
    auto function = wait->getParentOfType<sim::SimFuncOp>();
    bool readsInputs = false;
    WalkResult walk = function.walk([&](Operation *operation) {
      if (operation == function || sim::isSuspensionOp(operation) ||
          isMemoryEffectFree(operation) ||
          isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimReturnOp>(
              operation))
        return WalkResult::advance();
      auto store = dyn_cast<sim::SimRefStoreOp>(operation);
      if (!store)
        return WalkResult::interrupt();
      auto root = resolveStorageRoot(store.getReference());
      if (!root)
        return WalkResult::interrupt();
      TypedAttr value;
      readsInputs |= !matchPattern(store.getValue(), m_Constant(&value));
      auto [it, inserted] = stored.try_emplace(*root, value);
      if (!inserted && (!value || it->second != value))
        return WalkResult::interrupt();
      return WalkResult::advance();
    });
    if (walk.wasInterrupted())
      return false;
    if (!readsInputs)
      continue;
    auto summary = function.getEffectSummaryAttr();
    if (!immediateWriters || !summary)
      return false;
    for (auto effect : summary.getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getEffect() != schedule::ComputeEffectKind::Read)
        continue;
      auto resource = effect.getResource();
      uint64_t id = effect.getDescriptor();
      auto root = analysis::ActivationMemoryAnalysis::getRoot(resource, id);
      if (!root ||
          effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
        return false;
      // A register written only by NBA is fixed throughout Active. A
      // blocking clocked writer can also finish before the NBA that wakes
      // the pulse group (4.4.2). Check startup and later slots separately.
      if (resource == Resource::Storage &&
          !llvm::binary_search(immediateWriters.asArrayRef(), int64_t(id)))
        continue;
      if (!design.getComputeGraphAttr())
        return false;
      if (!phases)
        phases.emplace(design, handles);
      if (!phases->isValid())
        return false;
      if (phases->getChangePhases(*root).meets(
              phases->getPhases(wait->getSuccessor(0))))
        inputs.emplace_back(resource, id);
    }
  }
  if (inputs.empty())
    return true;
  // Copies, including ports, can still be settling (4.9.1). Trace their
  // immediate dependencies back to the NBA boundary. If no answer can
  // change an input, another pulse with a different answer requires an
  // independent publication. Let the whole bodies run again in that case
  // (4.7). The caller has excluded writable VPI.
  Influence influence(design, inputs, /*guardedVPI=*/true);
  return llvm::none_of(stored, [&](const auto &entry) {
    return influence.mayReachObserver({Resource::Storage, entry.first});
  });
}

/// The handles of a wait for any change of a value.
static std::optional<SmallVector<Value>> watchedHandles(Operation *wait) {
  if (auto change = dyn_cast<sim::SimSuspendChangeOp>(wait))
    return SmallVector<Value>{change.getWatched()};
  auto any = dyn_cast<sim::SimSuspendAnyOp>(wait);
  if (!any || llvm::any_of(any.getEdges(), [](int32_t edge) {
        return !sim::isChangeWait(edge);
      }))
    return std::nullopt;
  return SmallVector<Value>(any.getWatched());
}

/// The packed scalar that a watched handle holds, or null.
static Type watchedPackedScalar(Value handle) {
  if (auto ref = dyn_cast<sim::RefType>(handle.getType()))
    return sim::getPackedScalarType(ref.getElementType());
  if (auto net = dyn_cast<sim::NetType>(handle.getType()))
    return sim::getPackedScalarType(net.getElementType());
  return {};
}

/// The packed scalar (or bitcast integer for a real) that a watched handle
/// holds, or null.
static Type watchedScalar(Value handle) {
  Type element;
  if (auto ref = dyn_cast<sim::RefType>(handle.getType()))
    element = ref.getElementType();
  else if (auto net = dyn_cast<sim::NetType>(handle.getType()))
    element = net.getElementType();
  else
    return {};
  if (element.isF32() || element.isF64())
    return IntegerType::get(handle.getContext(),
                            element.getIntOrFloatBitWidth());
  return sim::getPackedScalarType(element);
}

static Value loadWatched(OpBuilder &builder, Location loc, Value handle,
                         int32_t comparison) {
  Type scalar = watchedScalar(handle);
  if (!scalar)
    return {};
  Value value;
  if (auto ref = dyn_cast<sim::RefType>(handle.getType()))
    value =
        sim::SimRefLoadOp::create(builder, loc, ref.getElementType(), handle);
  else
    value = sim::SimNetReadOp::create(
        builder, loc, cast<sim::NetType>(handle.getType()).getElementType(),
        handle);
  if (value.getType().isF32() || value.getType().isF64())
    return arith::BitcastOp::create(builder, loc, scalar, value);
  if (value.getType() != scalar)
    value = sim::SimPackedFlattenOp::create(builder, loc, scalar, value);
  return compareAsRead(builder, loc, value, comparison);
}

static Value emitElementDefault(OpBuilder &builder, Location loc,
                                Type element) {
  if (auto flt = dyn_cast<FloatType>(element))
    return arith::ConstantFloatOp::create(
        builder, loc, flt, APFloat::getZero(flt.getFloatSemantics()));
  Type scalar = sim::getPackedScalarType(element);
  Value value;
  if (auto integer = dyn_cast<IntegerType>(scalar)) {
    value = arith::ConstantOp::create(
        builder, loc, integer,
        builder.getIntegerAttr(integer, APInt(integer.getWidth(), 0)));
  } else {
    auto logic = cast<sim::LogicType>(scalar);
    IntegerType bits = builder.getIntegerType(logic.getWidth());
    value = sim::SimLogicConstantOp::create(
        builder, loc, logic,
        builder.getIntegerAttr(bits, APInt(logic.getWidth(), 0)),
        builder.getIntegerAttr(bits, APInt::getAllOnes(logic.getWidth())));
  }
  if (element != scalar)
    value = sim::SimPackedUnflattenOp::create(builder, loc, element, value);
  return value;
}

static Value loadWatchedElement(OpBuilder &builder, Location loc,
                                Block *insertBefore, Value container,
                                Type containerType,
                                const sim::ElementWatchEntry &entry) {
  Type element = sim::getContainerElement(containerType);
  unsigned elemWidth = *sim::getElementWatchWidth(element);
  Value raw;
  if (isa<sim::QueueType, sim::DynamicArrayType>(containerType)) {
    Value idx = arith::ConstantIntOp::create(
        builder, loc, static_cast<int64_t>(entry.key), 64);
    raw =
        sim::SimContainerReadOp::create(builder, loc, element, container, idx);
  } else {
    auto assoc = cast<sim::AssocArrayType>(containerType);
    Region *region = insertBefore->getParent();
    auto *nullBlock = new Block;
    auto *readBlock = new Block;
    auto *mergeBlock = new Block;
    region->getBlocks().insert(insertBefore->getIterator(), nullBlock);
    region->getBlocks().insert(insertBefore->getIterator(), readBlock);
    region->getBlocks().insert(insertBefore->getIterator(), mergeBlock);
    mergeBlock->addArgument(element, loc);
    Value isNull = sim::SimManagedIsNullOp::create(
        builder, loc, builder.getI1Type(), container);
    cf::CondBranchOp::create(builder, loc, isNull, nullBlock, ValueRange{},
                             readBlock, ValueRange{});
    builder.setInsertionPointToEnd(nullBlock);
    Value def = emitElementDefault(builder, loc, element);
    cf::BranchOp::create(builder, loc, mergeBlock, ValueRange{def});
    builder.setInsertionPointToEnd(readBlock);
    Type keyType = assoc.getKeyType();
    Value keyVal;
    if (entry.isString) {
      keyVal = sim::SimStringLiteralOp::create(
          builder, loc, keyType, builder.getStringAttr(entry.text));
    } else {
      Type scalarKey = sim::getPackedScalarType(keyType);
      unsigned kw = *sim::getPackedWidth(keyType);
      APInt bits(kw, entry.key);
      if (auto integer = dyn_cast<IntegerType>(scalarKey)) {
        keyVal = arith::ConstantOp::create(
            builder, loc, integer, builder.getIntegerAttr(integer, bits));
      } else {
        auto logic = cast<sim::LogicType>(scalarKey);
        IntegerType intBits = builder.getIntegerType(kw);
        keyVal = sim::SimLogicConstantOp::create(
            builder, loc, logic, builder.getIntegerAttr(intBits, bits),
            builder.getIntegerAttr(intBits, APInt(kw, 0)));
      }
      if (keyType != scalarKey)
        keyVal =
            sim::SimPackedUnflattenOp::create(builder, loc, keyType, keyVal);
    }
    Value read = sim::SimAssocReadOp::create(builder, loc, element, container,
                                             keyVal, builder.getUnitAttr());
    cf::BranchOp::create(builder, loc, mergeBlock, ValueRange{read});
    builder.setInsertionPointToEnd(mergeBlock);
    raw = mergeBlock->getArgument(0);
  }
  Value bits;
  if (element.isF32() || element.isF64()) {
    bits = arith::BitcastOp::create(builder, loc,
                                    builder.getIntegerType(elemWidth), raw);
  } else {
    Type scalar = sim::getPackedScalarType(element);
    bits = element == scalar
               ? raw
               : sim::SimPackedFlattenOp::create(builder, loc, scalar, raw)
                     .getResult();
  }
  if (entry.low == 0 && entry.width == elemWidth)
    return bits;
  if (auto integer = dyn_cast<IntegerType>(bits.getType())) {
    if (entry.low != 0) {
      Value shift = arith::ConstantOp::create(
          builder, loc, integer,
          builder.getIntegerAttr(integer, APInt(elemWidth, entry.low)));
      bits = arith::ShRUIOp::create(builder, loc, bits, shift);
    }
    return arith::TruncIOp::create(builder, loc,
                                   builder.getIntegerType(entry.width), bits);
  }
  return sim::SimLogicExtractOp::create(
      builder, loc, sim::LogicType::get(builder.getContext(), entry.width),
      bits, builder.getI64IntegerAttr(static_cast<int64_t>(entry.low)));
}

static bool canRebuildHandle(Block *entry, Value handle) {
  if (auto argument = dyn_cast<BlockArgument>(handle))
    return argument.getOwner() == entry;
  Operation *definition = handle.getDefiningOp();
  if (auto watch = dyn_cast<sim::SimManagedWatchOp>(definition))
    return watch.getKind() == sim::ManagedWatchKind::Element &&
           canRebuildHandle(entry, watch.getInput());
  if (definition->getNumRegions() || !isMemoryEffectFree(definition) ||
      !isSpeculatable(definition))
    return false;
  return llvm::all_of(definition->getOperands(), [&](Value operand) {
    return canRebuildHandle(entry, operand);
  });
}

/// Copy the views that lead from the arguments of the entry block to `handle`
/// to the insertion point. Returns null if another operation is on the way.
/// When `cache` is provided, identical handles reuse the same rebuilt value.
static Value rebuildHandle(OpBuilder &builder, Block *entry, Value handle,
                           IRMapping *cache = nullptr) {
  if (cache)
    if (Value existing = cache->lookupOrNull(handle))
      return existing;
  if (auto argument = dyn_cast<BlockArgument>(handle))
    return argument.getOwner() == entry ? handle : Value{};
  Operation *definition = handle.getDefiningOp();
  if (definition->getNumRegions() || !isMemoryEffectFree(definition) ||
      !isSpeculatable(definition))
    return {};
  IRMapping mapping;
  for (Value operand : definition->getOperands()) {
    Value rebuilt = rebuildHandle(builder, entry, operand, cache);
    if (!rebuilt)
      return {};
    mapping.map(operand, rebuilt);
  }
  Operation *copy = builder.clone(*definition, mapping);
  Value result = copy->getResult(cast<OpResult>(handle).getResultNumber());
  if (cache)
    cache->map(handle, result);
  return result;
}

/// An evaluator run breaks a streak of consecutive source activations.
static void resetExchangeStreak(OpBuilder &builder, Location loc,
                                sim::SimFuncOp body, uint64_t repeated) {
  Value ref = sim::SimContextStorageOp::create(
      builder, loc,
      sim::RefType::get(builder.getContext(), builder.getI32Type()),
      body.getBody().front().getArgument(0),
      builder.getI64IntegerAttr(repeated));
  Value zero = arith::ConstantIntOp::create(builder, loc, 0, 32);
  sim::SimRefStoreOp::create(builder, loc, zero, ref);
}

/// The container type held by a watched storage reference, or null.
static Type watchedContainerType(Value handle) {
  if (auto ref = dyn_cast<sim::RefType>(handle.getType())) {
    Type element = ref.getElementType();
    if (sim::getContainerElement(element))
      return element;
  }
  return {};
}

/// The fixed array of packed elements held by a watched storage reference, or
/// null. An activation must be able to keep a copy of it on its stack.
static Type watchedArrayType(Value handle) {
  auto ref = dyn_cast<sim::RefType>(handle.getType());
  if (!ref)
    return {};
  auto layout = sim::getArrayCompareLayout(ref.getElementType());
  if (!layout ||
      !analysis::fitsStackBuffer(llvm::divideCeil(layout->totalBits, 8u)))
    return {};
  return ref.getElementType();
}

/// The type of a watched variable that a late rearm must copy as a whole, or
/// null.
static Type watchedCopiedType(Value handle) {
  if (Type container = watchedContainerType(handle))
    return container;
  return watchedArrayType(handle);
}

/// Whether the copy of a watched variable can cost more than its process: a
/// container has any size, but an array of a few words costs no more than some
/// other watched variables.
static bool isLargeCopy(Type type) {
  auto layout = sim::getArrayCompareLayout(type);
  return !layout || layout->totalBits > 512;
}

/// Unique watched storage/net dependencies of a condition-free change
/// `suspend.observe`.
static std::optional<SmallVector<Value>>
observedHandles(sim::SimSuspendObserveOp observe) {
  if (observe.getConditionCount() != 0 ||
      !llvm::all_of(observe.getEdges(), sim::isChangeWait))
    return std::nullopt;
  llvm::SmallSetVector<Value, 4> result;
  for (Value primary : observe.getPrimaries()) {
    auto bind = primary.getDefiningOp<sim::SimObserverBindOp>();
    if (!bind)
      return std::nullopt;
    auto deps = bind.getDependencies();
    for (Value dep : deps) {
      if (isa<sim::ManagedWatchType>(dep.getType())) {
        if (dep.getDefiningOp<sim::SimManagedWatchNullOp>())
          continue;
        if (auto watch = dep.getDefiningOp<sim::SimManagedWatchOp>()) {
          Value input = watch.getInput();
          if (auto load = input.getDefiningOp<sim::SimRefLoadOp>())
            input = load.getReference();
          if (llvm::is_contained(deps, input))
            continue;
        }
        return std::nullopt;
      }
      if (!isa<sim::RefType, sim::NetType>(dep.getType()))
        return std::nullopt;
      result.insert(dep);
    }
  }
  if (result.empty())
    return std::nullopt;
  return result.takeVector();
}

static bool canRebuildHandle(Block *entry, Value handle);

/// Start of the wait-setup slice in `observe`'s block so `observer.bind`,
/// `managed.watch`, and private observer snapshots move into the rearm block
/// after `suspend.delay` while all body stores stay before it.
static std::optional<Block::iterator>
observeWaitSplitPoint(sim::SimSuspendObserveOp observe, Block *entry) {
  if (observe.getConditionCount() != 0 ||
      !llvm::all_of(observe.getEdges(), sim::isChangeWait))
    return std::nullopt;
  Block *from = observe->getBlock();
  DenseSet<Operation *> setup;
  SmallVector<Value> worklist;
  llvm::append_range(worklist, observe.getPrimaries());
  llvm::append_range(worklist, observe.getInitialValues());
  while (!worklist.empty()) {
    Value value = worklist.pop_back_val();
    Operation *def = value.getDefiningOp();
    if (!def || def->getBlock() != from)
      continue;
    if (!setup.insert(def).second)
      continue;
    if (isa<sim::SimRefStoreOp, sim::SimDriverDriveOp, sim::SimCallOp,
            sim::SimDisplayOp, sim::SimDPICallOp>(def))
      return std::nullopt;
    llvm::append_range(worklist, def->getOperands());
    if (isa<sim::SimContainerCreateOp, sim::SimAssocCreateOp>(def)) {
      for (Operation *user : def->getResult(0).getUsers()) {
        if (user->getBlock() != from)
          return std::nullopt;
        if (isa<sim::SimContainerWriteOp, sim::SimAssocWriteOp,
                sim::SimAssocSetDefaultOp>(user) &&
            user->getOperand(0) == def->getResult(0)) {
          if (setup.insert(user).second)
            llvm::append_range(worklist, user->getOperands());
        }
      }
    }
  }
  Operation *splitOp = observe;
  for (Operation &op : from->without_terminator())
    if (setup.contains(&op)) {
      splitOp = &op;
      break;
    }
  DenseSet<Operation *> inRearm;
  for (auto it = splitOp->getIterator(), end = from->end(); it != end; ++it) {
    Operation *op = &*it;
    inRearm.insert(op);
    if (op != observe && !setup.contains(op) && !isMemoryEffectFree(op))
      return std::nullopt;
    if (op != observe)
      for (Operation *user : op->getUsers())
        if (user->getBlock() != from || user->isBeforeInBlock(splitOp))
          return std::nullopt;
  }
  for (auto it = splitOp->getIterator(), end = from->end(); it != end; ++it) {
    Operation *op = &*it;
    unsigned operandLimit = op->getNumOperands();
    if (op == observe)
      operandLimit -= observe.getContinuationOperands().size();
    for (unsigned idx = 0; idx < operandLimit; ++idx) {
      Value operand = op->getOperand(idx);
      if (Operation *def = operand.getDefiningOp();
          def && inRearm.contains(def))
        continue;
      if (isa_and_nonnull<sim::SimManagedWatchNullOp>(operand.getDefiningOp()))
        continue;
      if (!canRebuildHandle(entry, operand))
        return std::nullopt;
    }
  }
  return splitOp->getIterator();
}

static bool hasInitialWait(sim::SimFuncOp function, Operation *wait) {
  if (function.getEntryKind() != sim::EntryKind::Always ||
      schedule::has<schedule::Field::ArmedCombinational>(function) ||
      function.getBody().empty())
    return false;
  auto entryBranch =
      dyn_cast<cf::BranchOp>(function.getBody().front().getTerminator());
  return entryBranch && entryBranch.getDest() == wait->getBlock();
}

static bool canRecheckWait(sim::SimFuncOp function, Operation *wait) {
  if (function.getBody().empty())
    return false;
  Block *entry = &function.getBody().front();
  if (function.getEntryKind() == sim::EntryKind::Always &&
      !schedule::has<schedule::Field::ArmedCombinational>(function)) {
    auto entryBranch = dyn_cast<cf::BranchOp>(entry->getTerminator());
    if (!entryBranch || entryBranch.getDest() != wait->getBlock() ||
        !entryBranch.getDestOperands().empty())
      return false;
  }
  if (auto observe = dyn_cast<sim::SimSuspendObserveOp>(wait)) {
    if (!observeWaitSplitPoint(observe, entry))
      return false;
    auto handles = observedHandles(observe);
    if (!handles)
      return false;
    return llvm::all_of(*handles, [&](Value handle) {
      return (watchedScalar(handle) || watchedCopiedType(handle)) &&
             canRebuildHandle(entry, handle);
    });
  }
  auto handles = watchedHandles(wait);
  if (!handles)
    return false;
  for (auto [index, handle] : llvm::enumerate(*handles)) {
    if (sim::SimManagedWatchOp::coversVariable(*handles, index))
      continue;
    if (auto watch = handle.getDefiningOp<sim::SimManagedWatchOp>()) {
      if (!sim::parseElementWatchEntries(watch) ||
          !canRebuildHandle(entry, watch.getInput()))
        return false;
      continue;
    }
    if (watchedScalar(handle))
      continue;
    if (watchedCopiedType(handle) && canRebuildHandle(entry, handle))
      continue;
    return false;
  }
  return true;
}

/// Whether insertExchangeFilter can compare all that `wait` watches.
static bool canInsertExchangeFilter(sim::SimFuncOp function, Operation *wait) {
  auto handles = watchedHandles(wait);
  Block *entry = &function.getBody().front();
  return handles && entry->getNumArguments() != 0 &&
         wait->getBlock() != entry &&
         isa<sim::ContextType>(entry->getArgument(0).getType()) &&
         llvm::all_of(*handles,
                      [](Value handle) {
                        return watchedPackedScalar(handle) ||
                               watchedArrayType(handle);
                      }) &&
         llvm::all_of(wait->getOperands(), [&](Value operand) {
           return canRebuildHandle(entry, operand);
         });
}

/// Let `wait` pass over a change that is gone again when its process runs,
/// once the process has run `repeats` times in a row in one Active iteration
/// for nothing else. A block whose inputs have their old values can have waited
/// to rearm until after the writes (IEEE 1800-2023 4.7, 9.4.2), and that order
/// ends an exchange of default values between two blocks. The body must not
/// write what it waits for.
///
/// The inputs are compared in one activation of `period` only, so a process
/// that takes no part in an exchange pays for a counter alone, also when it
/// waits for a large array. Eval bodies do not even count
/// (dropExchangeFilters): the generated coordinator settles an exchange among
/// them.
static bool insertExchangeFilter(sim::SimDesignOp design,
                                 CodeUnitIndex &codeUnits,
                                 sim::SimFuncOp function, Operation *wait,
                                 int64_t &nextStorage, bool keepEvaluator) {
  constexpr int64_t period = 32, repeats = 4;
  if (!canInsertExchangeFilter(function, wait))
    return false;
  auto handles = watchedHandles(wait);
  Region &region = function.getBody();
  Block *entry = &region.front();
  // The wait gets a block of its own, to which a passed change returns.
  Block *body = wait->getSuccessor(0), *from = wait->getBlock(),
        *rearm = new Block;
  region.getBlocks().insertAfter(from->getIterator(), rearm);
  Location loc = wait->getLoc();
  OpBuilder builder = OpBuilder::atBlockEnd(rearm);
  SmallVector<Value> operands;
  IRMapping rearmCache;
  for (Value operand : wait->getOperands())
    operands.push_back(rebuildHandle(builder, entry, operand, &rearmCache));
  wait->moveBefore(rearm, rearm->end());
  wait->setOperands(operands);
  handles = watchedHandles(wait);
  builder.setInsertionPointToEnd(from);
  auto toWait = cf::BranchOp::create(builder, loc, rearm);

  MLIRContext *context = design.getContext();
  OpBuilder declarations(function);
  uint64_t scope = codeUnits.getScope(function).value_or(0);
  Value execution = entry->getArgument(0);
  // Private state of the process: no source variable, and none that a wait or
  // VPI can see.
  auto declare = [&](Type type) {
    auto declaration = sim::SimStorageDeclOp::create(
        declarations, loc, nextStorage++, scope, type, sim::Lifetime::Design,
        StringAttr{}, StringAttr{},
        schedule::ComputeObservabilityKindAttr::get(
            context, schedule::ComputeObservabilityKind::Invisible),
        sim::VPITypeSemanticsAttr{});
    sim::set<sim::metadata::InternalState>(declaration, UnitAttr::get(context));
    schedule::set<schedule::Field::ExchangeState>(declaration,
                                                  UnitAttr::get(context));
    return declaration;
  };
  auto load = [&](sim::SimStorageDeclOp storage) -> Value {
    Type type = storage.getType();
    Value ref = sim::SimContextStorageOp::create(
        builder, loc, sim::RefType::get(context, type), execution,
        builder.getI64IntegerAttr(storage.getId()));
    return sim::SimRefLoadOp::create(builder, loc, type, ref);
  };
  auto store = [&](sim::SimStorageDeclOp storage, Value value) {
    Value ref = sim::SimContextStorageOp::create(
        builder, loc, sim::RefType::get(context, storage.getType()), execution,
        builder.getI64IntegerAttr(storage.getId()));
    sim::SimRefStoreOp::create(builder, loc, value, ref);
  };
  auto constant = [&](int64_t value) -> Value {
    return arith::ConstantIntOp::create(builder, loc, value, 32);
  };
  Type i32 = declarations.getI32Type(), i64 = declarations.getI64Type();
  // With only the source process running, its countdown can travel with
  // the continuation. There is no need to publish a private store on every
  // wake. A generated evaluator needs the shared filter state instead.
  auto scheduler = schedule::get<schedule::Field::NativeScheduler>(
      design->getParentOfType<ModuleOp>());
  auto start = dyn_cast<cf::BranchOp>(entry->getTerminator());
  bool carry = scheduler &&
               scheduler.getValue() == schedule::NativeSchedulerMode::Generic &&
               start && start.getDest() == body &&
               !schedule::has<schedule::Field::EvalBody>(function) &&
               llvm::hasNItems(body->getPredecessors(), 2);
  auto countdown = carry ? sim::SimStorageDeclOp{} : declare(i32);
  auto repeated = declare(i32), cohort = declare(i64);
  // An evaluator already extracted before the filter was inserted has the
  // same body and wait. As for an evaluator extracted later, the generated
  // coordinator handles repeated inputs within an Active drain (4.4.2).
  if (auto name = schedule::get<schedule::Field::EvalBody>(function)) {
    auto eval = design.lookupSymbol<sim::SimFuncOp>(name.getValue());
    if (keepEvaluator && eval && !eval.isExternal() && eval.getNumArguments() &&
        isa<sim::ContextType>(eval.getArgument(0).getType())) {
      OpBuilder start = OpBuilder::atBlockBegin(&eval.getBody().front());
      resetExchangeStreak(start, loc, eval, repeated.getId());
    } else
      schedule::remove<schedule::Field::EvalBody>(function);
  }
  if (countdown)
    schedule::set<schedule::Field::ExchangeCountdown>(
        countdown, declarations.getI64IntegerAttr(repeated.getId()));
  SmallVector<sim::SimStorageDeclOp> snapshots;
  for (auto [index, handle] : llvm::enumerate(*handles)) {
    Type type = watchedPackedScalar(handle);
    if (!type)
      type = watchedArrayType(handle);
    else if (changeComparison(wait, index) == sim::changeToBits)
      type = builder.getIntegerType(*sim::getPackedWidth(type));
    snapshots.push_back(declare(type));
  }

  auto newBlock = [&] {
    auto *block = new Block;
    region.getBlocks().insert(body->getIterator(), block);
    return block;
  };
  Block *count = newBlock(), *compare = newBlock(), *same = newBlock(),
        *check = newBlock(), *pass = newBlock(), *fresh = newBlock();
  SmallVector<Value> arguments;
  for (BlockArgument argument : body->getArguments())
    arguments.push_back(
        count->addArgument(argument.getType(), argument.getLoc()));
  wait->setSuccessor(count, 0);
  Value left;
  if (carry) {
    builder.setInsertionPoint(start);
    Value initial = constant(1);
    start.getDestOperandsMutable().append(initial);
    Value remaining = body->addArgument(i32, loc);
    toWait.getDestOperandsMutable().append(remaining);
    Value saved = rearm->addArgument(i32, loc);
    cast<BranchOpInterface>(wait).getSuccessorOperands(0).append(saved);
    schedule::set<schedule::Field::ExchangeState>(wait, builder.getUnitAttr());
    left = count->addArgument(i32, loc);
    arguments.push_back(left);
  }
  auto setCountdown = [&](Value value) {
    if (carry)
      arguments.back() = value;
    else
      store(countdown, value);
  };
  builder.setInsertionPointToEnd(count);
  if (!carry)
    left = load(countdown);
  Value one = constant(1);
  Value lower = arith::SubIOp::create(builder, loc, left, one);
  setCountdown(lower);
  Value due =
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::sle, left, one);
  cf::CondBranchOp::create(builder, loc, due, compare, ValueRange{}, body,
                           arguments)
      .setBranchWeights(ArrayRef<int32_t>{1, 1 << 10});

  builder.setInsertionPointToEnd(compare);
  // Only compare successive activations. The first one after a gap
  // (including execution of an eval body) just records a snapshot.
  Value runs = load(repeated);
  Value zero = constant(0);
  Value hasSnapshot =
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne, runs, zero);
  Value equal = hasSnapshot;
  // A block that takes a snapshot loads an array again: nothing runs between
  // the two loads, and no copy of it has to live in between.
  auto loadInput = [&](size_t index) -> Value {
    Value input = rebuildHandle(builder, entry, (*handles)[index]);
    if (Type array = watchedArrayType(input))
      return sim::SimRefLoadOp::create(builder, loc, array, input);
    return loadWatched(builder, loc, input, changeComparison(wait, index));
  };
  SmallVector<Value> values;
  for (size_t index = 0; index != handles->size(); ++index)
    values.push_back(loadInput(index));
  for (auto [value, snapshot] : llvm::zip_equal(values, snapshots)) {
    Value old = load(snapshot);
    Value unchanged =
        sim::getArrayCompareLayout(value.getType())
            ? Value(sim::SimArrayCompareOp::create(
                  builder, loc, builder.getI1Type(), sim::CompareKind::CaseEq,
                  value, old))
            : createPackedCaseComparison(builder, loc, sim::CompareKind::CaseEq,
                                         value, old);
    equal = arith::AndIOp::create(builder, loc, equal, unchanged);
  }
  cf::CondBranchOp::create(builder, loc, equal, same, ValueRange{}, fresh,
                           ValueRange{});

  // Avoid enabling cohort tracking for an isolated pulse. Start with
  // two consecutive equal samples, and record the cohort on the third.
  // The count stops above the limit: the runtime settles the rest of the
  // exchange only once no variable changes any more (SlotConvergence.h).
  builder.setInsertionPointToEnd(same);
  one = constant(1);
  Value more = arith::AddIOp::create(builder, loc, runs, one);
  Value most = constant(repeats + 1);
  more = arith::MinUIOp::create(builder, loc, more, most);
  store(repeated, more);
  setCountdown(one);
  Value repeatedPulse =
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ugt, runs, one);
  cf::CondBranchOp::create(builder, loc, repeatedPulse, check, ValueRange{},
                           body, arguments);

  // Rearming may be postponed only while the previous activation could
  // still be pending (IEEE 1800-2023 4.7). Every Active process has finished
  // at an Inactive or NBA boundary, even if time and all inputs are unchanged
  // (4.4.2.2-4.4.2.4).
  builder.setInsertionPointToEnd(check);
  auto now = sim::SimSchedulerCohortOp::create(builder, loc, i64, execution);
  schedule::set<schedule::Field::ExchangeState>(now, builder.getUnitAttr());
  Value before = load(cohort);
  store(cohort, now);
  Value consecutive = arith::CmpIOp::create(
      builder, loc, arith::CmpIPredicate::eq, now, before);
  Value streak = arith::SelectOp::create(builder, loc, consecutive, more, one);
  store(repeated, streak);
  Value limit = constant(repeats);
  Value enough = arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::sgt,
                                       streak, limit);
  cf::CondBranchOp::create(builder, loc, enough, pass, ValueRange{}, body,
                           arguments);

  // Keep the count. One run of a block can wake several others, so more than
  // one wake-up can go around, and each has to end here while the values stay
  // the same.
  builder.setInsertionPointToEnd(pass);
  cf::BranchOp::create(builder, loc, rearm,
                       carry ? ValueRange{one} : ValueRange{});

  // Take new values, and look at the next activation if the last one that was
  // compared had been one of a row.
  builder.setInsertionPointToEnd(fresh);
  for (auto [index, snapshot] : llvm::enumerate(snapshots))
    store(snapshot, sim::getArrayCompareLayout(snapshot.getType())
                        ? loadInput(index)
                        : values[index]);
  Value later = constant(period);
  one = constant(1);
  Value next = arith::SelectOp::create(builder, loc, hasSnapshot, later, one);
  setCountdown(next);
  Value isZero =
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::eq, runs, zero);
  Value phase = arith::ExtUIOp::create(builder, loc, i32, isZero);
  store(repeated, phase);
  cf::BranchOp::create(builder, loc, body, arguments);
  if (carry) {
    IRRewriter rewriter(context);
    DominanceInfo dom(function);
    eliminateCommonSubExpressions(rewriter, dom, function);
  }
  return true;
}

/// Remove the exchange filters from eval bodies. A body resets the count of
/// equal comparisons in a row, so the source process counts only runs of its
/// own that follow each other.
static void dropExchangeFilters(sim::SimDesignOp design) {
  DenseMap<uint64_t, uint64_t> counters;
  for (auto storage : design.getOps<sim::SimStorageDeclOp>())
    if (auto repeated =
            schedule::get<schedule::Field::ExchangeCountdown>(storage))
      counters[storage.getId()] = repeated.getValue().getZExtValue();
  if (counters.empty())
    return;
  IRRewriter rewriter(design.getContext());
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    if (!schedule::hasEvalRoles(function, schedule::EvalRole::EvalBody))
      continue;
    SmallVector<std::pair<Operation *, uint64_t>> accesses;
    function.walk([&](Operation *operation) {
      Value ref;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation))
        ref = load.getReference();
      else if (auto store = dyn_cast<sim::SimRefStoreOp>(operation))
        ref = store.getReference();
      if (!ref)
        return;
      if (auto root = resolveStorageRoot(ref))
        if (auto found = counters.find(*root); found != counters.end())
          accesses.push_back({operation, found->second});
    });
    if (accesses.empty())
      continue;
    for (auto [operation, repeated] : accesses) {
      if (auto load = dyn_cast<sim::SimRefLoadOp>(operation)) {
        rewriter.setInsertionPoint(load);
        Location loc = load.getLoc();
        resetExchangeStreak(rewriter, loc, function, repeated);
        // No comparison is due while the count is more than one.
        Value two = arith::ConstantIntOp::create(rewriter, loc, 2, 32);
        rewriter.replaceAllUsesWith(load.getResult(), two);
      }
      rewriter.eraseOp(operation);
    }
    // Remove the comparison, which nothing reaches now.
    for (Block &block : function.getBody())
      if (auto branch = dyn_cast<cf::CondBranchOp>(block.getTerminator())) {
        auto test = branch.getCondition().getDefiningOp<arith::CmpIOp>();
        APInt left, right;
        if (!test || !matchPattern(test.getLhs(), m_ConstantInt(&left)) ||
            !matchPattern(test.getRhs(), m_ConstantInt(&right)))
          continue;
        bool taken = arith::applyCmpPredicate(test.getPredicate(), left, right);
        rewriter.setInsertionPoint(branch);
        rewriter.replaceOpWithNewOp<cf::BranchOp>(
            branch, taken ? branch.getTrueDest() : branch.getFalseDest(),
            taken ? branch.getTrueDestOperands()
                  : branch.getFalseDestOperands());
      }
    (void)eraseUnreachableBlocks(rewriter, function.getBody());
  }
}

/// A comparison requiring a bit that no write can set cannot enable
/// a second store. This affects only the choice of rearm order (4.7).
static bool
impossibleGuard(Block *block,
                function_ref<const DenseMap<uint64_t, APInt> &()> masks,
                const analysis::ActivationMemoryAnalysis &memory) {
  Block *pred = block->getSinglePredecessor();
  if (!pred)
    return false;
  auto branch = dyn_cast<cf::CondBranchOp>(pred->getTerminator());
  if (!branch || branch.getTrueDest() == branch.getFalseDest())
    return false;
  auto match = branch.getCondition().getDefiningOp<arith::CmpIOp>();
  if (!match || (branch.getTrueDest() == block
                     ? match.getPredicate() != arith::CmpIPredicate::eq
                     : match.getPredicate() != arith::CmpIPredicate::ne))
    return false;
  Value value = match.getLhs(), fixed = match.getRhs();
  APInt wanted;
  if (!matchPattern(fixed, m_ConstantInt(&wanted))) {
    std::swap(value, fixed);
    if (!matchPattern(fixed, m_ConstantInt(&wanted)))
      return false;
  }
  if (wanted.isZero())
    return false;
  if (auto ext = value.getDefiningOp<arith::ExtUIOp>())
    value = ext.getIn();
  if (auto flat = value.getDefiningOp<sim::SimPackedFlattenOp>())
    value = flat.getInput();
  auto load = value.getDefiningOp<sim::SimRefLoadOp>();
  if (!load || memory.getPrivateReads().contains(load))
    return false;
  // An indexed load could shift a one into a different position.
  Value ref = load.getReference();
  if (auto arg = dyn_cast<BlockArgument>(ref)) {
    if (!arg.getOwner()->isEntryBlock())
      return false;
  } else if (!ref.getDefiningOp<sim::SimContextStorageOp>())
    return false;
  auto reads = memory.getReads().find(load);
  if (reads == memory.getReads().end() || reads->second.size() != 1)
    return false;
  auto range = reads->second.front();
  if (range.low || range.width != sim::getPackedWidth(value.getType()))
    return false;
  const auto &bits = masks();
  auto mask = bits.find(range.root);
  return mask != bits.end() && mask->second.getBitWidth() == range.width &&
         !wanted.isSubsetOf(mask->second.zextOrTrunc(wanted.getBitWidth()));
}

/// `allowBodyCuts`: the compiler's inventory of writers is complete, so a
/// source-ordered cut inside a body can be certified; otherwise only virtual
/// re-arms after complete bodies are realized.
void materializeRearmInterleavings(sim::SimDesignOp design, bool allowBodyCuts,
                                   bool evalScheduler) {
  // A pulse component needs two distinct processes with repeated writes
  // (getActivationPulseComponents). Check that before solving for handles
  // and preparing the control and memory footprints of the whole design.
  SmallVector<sim::SimFuncOp> candidates;
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    if (schedule::has<schedule::Field::NativeRegionBody>(function))
      continue;
    sim::EntryKind kind = function.getEntryKind();
    bool eligibleKind = kind == sim::EntryKind::AlwaysComb ||
                        kind == sim::EntryKind::AlwaysLatch;
    if (!eligibleKind && kind == sim::EntryKind::Always) {
      unsigned waits = 0;
      Operation *wait = nullptr;
      function.walk([&](Operation *op) {
        if (sim::isSuspensionOp(op)) {
          ++waits;
          wait = op;
        }
      });
      eligibleKind = waits == 1 && wait &&
                     schedule::has<schedule::Field::TopLevelWildcardWait>(wait);
    }
    if (!eligibleKind)
      continue;
    unsigned stores = 0;
    if (!function
             .walk([&](Operation *op) {
               if (!isa<sim::SimRefStoreOp, sim::SimContainerWriteOp,
                        sim::SimAssocWriteOp, sim::SimAssocSetDefaultOp,
                        sim::SimContainerDeleteOp, sim::SimContainerSwapOp,
                        sim::SimContainerImportFixedOp, sim::SimQueueDeleteOp,
                        sim::SimQueuePopOp, sim::SimQueueInsertOp,
                        sim::SimQueuePushBackOp, sim::SimAssocDeleteOp>(op))
                 return WalkResult::advance();
               return ++stores == 2 ? WalkResult::interrupt()
                                    : WalkResult::advance();
             })
             .wasInterrupted())
      continue;
    candidates.push_back(function);
  }
  if (candidates.size() < 2)
    return;
  analysis::HandleDataflowAnalysis handles(design);
  handles.prepare(design);
  analysis::ControlActivationAnalysis controlActivations(design);
  SmallVector<std::unique_ptr<analysis::ActivationRegionAnalysis>> owned;
  SmallVector<const analysis::ActivationRegionAnalysis *> activations;
  DenseMap<const analysis::ActivationRegionAnalysis *, sim::SimFuncOp> sources;
  for (auto function : candidates) {
    analysis::ActivationPreparationOptions preparation;
    preparation.controls = &controlActivations;
    // A re-arm plan keeps every body and its reports intact and in statement
    // order (4.6(a)); it only orders the existing executors (4.7). An
    // ordering footprint therefore suffices, as for an always_comb that
    // reports with $display or an immediate or deferred assertion, whose
    // report epoch (16.4.2) the body keeps advancing.
    preparation.omitReportEpochs = true;
    preparation.allowInitialWait = true;
    preparation.allowObserveWait = true;
    auto activation = std::make_unique<analysis::ActivationRegionAnalysis>(
        analysis::prepareActivation(function, preparation), handles,
        analysis::ActivationMemoryAnalysis::DependencyMode::OrderingAccesses);
    if (!activation->isValid())
      continue;
    sources[activation.get()] = function;
    activations.push_back(activation.get());
    owned.push_back(std::move(activation));
  }
  // One realizable choice of source handoffs: its sites and their encodings.
  struct Encoding {
    SmallVector<Operation *> sites;
    DenseMap<Operation *, ArrayAttr> afters, runOrders;
    DenseMap<Operation *, unsigned> resumeRuns;
    DenseSet<Operation *> answerSites;
    bool hasBodyCut() const {
      return llvm::any_of(sites, [](Operation *site) {
        return !sim::isSuspensionOp(site);
      });
    }
  };
  struct CohortPlan {
    SmallVector<sim::SimFuncOp> members;
    SmallVector<Encoding> alternatives;
  };
  SmallVector<CohortPlan, 1> cohortPlans;
  // The first member of these pairs can have an exchange filter instead.
  SmallVector<CohortPlan, 1> filteredPlans;
  auto canFilter = [](const analysis::ActivationRegionAnalysis *source) {
    return analysis::intersect(*source->getWatchedRanges(),
                               source->getMemory().getMayWrites())
        .empty();
  };
  DenseSet<Operation *> claimed;
  std::optional<ConvexActivationGraph> paths;
  std::optional<analysis::ActivationPhaseAnalysis> phases;
  bool trace =
      native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>());
  std::optional<analysis::StorageCopySources> storage;
  auto masks = [&]() -> const DenseMap<uint64_t, APInt> & {
    if (!storage) {
      storage.emplace();
      if (allowBodyCuts || native::has<native::NoVPIApplication>(
                               design->getParentOfType<ModuleOp>())) {
        SymbolTable symbols(design);
        *storage = analysis::getStorageCopySources(
            design, handles, symbols, {}, /*collectMasks=*/true);
      }
    }
    return storage->possibleOnes;
  };
  auto cohorts = analysis::getActivationPulseComponents(activations);
  for (size_t next = 0; next < cohorts.size(); ++next) {
    const auto cohort = cohorts[next];
    if (trace) {
      llvm::errs() << "talos Active pulse component:";
      for (auto *activation : cohort)
        llvm::errs() << " " << sources.lookup(activation).getSymName();
      llvm::errs() << '\n';
    }
    auto canPreempt = [&](const analysis::ActivationRegionAnalysis *act) {
      return canRecheckWait(sources.lookup(act), act->getSuspension());
    };
    // Without a plan for the whole group, leave out the processes that cannot
    // wait late. The others can still wake each other for ever.
    auto planRest = [&] {
      SmallVector<const analysis::ActivationRegionAnalysis *> rest;
      llvm::copy_if(cohort, std::back_inserter(rest), canPreempt);
      if (rest.size() < cohort.size())
        llvm::append_range(cohorts,
                           analysis::getActivationPulseComponents(rest));
    };
    auto plan = analysis::getActivationRearmPlan(cohort, {}, canPreempt);
    if (trace && (!plan || plan->preemptions.empty()))
      llvm::errs() << "talos Active re-arm candidate: members=" << cohort.size()
                   << " witness=" << (plan ? "unproved" : "unavailable")
                   << '\n';
    if (!plan)
      planRest();
    if (!plan || plan->preemptions.empty())
      continue;
    // Check whether the cohort contains only packed variables and packed
    // watches (no container elements, reals, or computed observers).
    auto isPurePacked = [&](const analysis::ActivationRegionAnalysis *act) {
      if (act->getActivationFunction().getEntryKind() !=
          sim::EntryKind::AlwaysComb)
        return false;
      auto handles = watchedHandles(act->getSuspension());
      if (!handles || !llvm::all_of(*handles, watchedPackedScalar))
        return false;
      for (const auto &[op, ranges] : act->getMemory().getWrites()) {
        auto store = dyn_cast<sim::SimRefStoreOp>(op);
        if (!store || !sim::getPackedWidth(store.getValue().getType()))
          return false;
      }
      return true;
    };
    auto sendsEdge = [&](const auto *from, const auto *to, bool requireVector) {
      const auto &memory = from->getMemory();
      if (!requireVector &&
          !analysis::writesOverlapWatches(*from, *to, /*repeatedOnly=*/true))
        return false;
      auto repeated = requireVector
                          ? analysis::intersect(memory.getRepeatedWrites(),
                                                memory.getMustWrites())
                          : analysis::Ranges(memory.getRepeatedWrites().begin(),
                                             memory.getRepeatedWrites().end());
      auto watched = analysis::intersect(repeated, *to->getWatchedRanges());
      if (watched.empty() ||
          (requireVector && llvm::none_of(watched, [](analysis::Range r) {
             return r.width > 1;
           })))
        return false;
      // Container element repeated writes cannot be pruned by packed-store
      // impossibleGuard; check them directly against `to`'s watches.
      if (!requireVector && !memory.getElementRepeatedWrites().empty()) {
        const auto &watchedElemRoots = to->getWatchedElementRoots();
        for (const auto &we : memory.getElementRepeatedWrites()) {
          if (watchedElemRoots.contains(we.container.root)) {
            for (const auto &re : *to->getWatchedElements())
              if (we.overlaps(re))
                return true;
          } else if (!analysis::intersect({we.container},
                                          *to->getWatchedRanges())
                          .empty()) {
            return true;
          }
        }
      }
      // If the only remaining feedback writes a constant or copies a variable
      // written only with one constant, the feedback can settle without
      // postponing a rearm (4.7, 9.4.2).
      Operation *only = nullptr;
      bool excluded = false;
      for (const auto &[op, ranges] : memory.getWrites()) {
        if (analysis::intersect(*to->getWatchedRanges(), ranges).empty())
          continue;
        if (!isa<sim::SimRefStoreOp>(op) || ranges.size() != 1)
          return true;
        if (impossibleGuard(op->getBlock(), masks, memory)) {
          excluded = true;
          continue;
        }
        if (only)
          return true;
        only = op;
      }
      if (!excluded || !only)
        return true;
      auto target = memory.getWrites().at(only).front();
      const auto &bits = masks();
      auto mask = bits.find(target.root);
      return mask == bits.end() || target.low ||
             target.width != mask->second.getBitWidth() ||
             simlowering::getReexecutingBlocks(from->getActivationFunction())
                 .contains(only->getBlock());
    };
    if (!plan->hasPulseWitness) {
      // Which processes can wake which, as far as the guards of the stores do
      // not rule the feedback out (4.7, 9.4.2). A set is a mask of positions in
      // the cohort, which has at most eight.
      SmallVector<uint8_t, 8> wakes(cohort.size());
      for (auto [from, set] : llvm::enumerate(wakes))
        for (unsigned to = 0; to < cohort.size(); ++to)
          if (to != from &&
              sendsEdge(cohort[from], cohort[to], /*requireVector=*/false))
            set |= 1u << to;
      auto hasCycle = [&] {
        uint8_t left = (1u << cohort.size()) - 1;
        for (bool removed = true; removed;) {
          removed = false;
          for (unsigned n = 0; n < cohort.size(); ++n)
            if ((left & (1u << n)) && !(wakes[n] & left)) {
              left &= ~(1u << n);
              removed = true;
            }
        }
        return left != 0;
      };
      if (!hasCycle())
        continue;
      // Of two processes that exchange packed values, one can wait with a
      // filter: a change that is gone when it runs does not wake it (4.4.2,
      // 4.7, 9.4.2). That costs less than a second activation, and it is
      // enough if each cycle has a process with a filter.
      SmallVector<unsigned, 8> order =
          llvm::to_vector<8>(llvm::seq<unsigned>(0, cohort.size()));
      // Prefer few values to compare, and least of all a whole array.
      auto effort = [&](unsigned n) {
        auto watched = watchedHandles(cohort[n]->getSuspension());
        return std::pair(watched && llvm::any_of(*watched, watchedArrayType),
                         cohort[n]->getWatchedRanges()->size());
      };
      llvm::stable_sort(order, [&](unsigned lhs, unsigned rhs) {
        return effort(lhs) < effort(rhs);
      });
      SmallVector<std::pair<const analysis::ActivationRegionAnalysis *,
                            const analysis::ActivationRegionAnalysis *>>
          filters;
      for (unsigned n : order) {
        auto *first = cohort[n];
        auto function = sources.lookup(first);
        if (!hasCycle())
          break;
        if (!canFilter(first) ||
            !canInsertExchangeFilter(function, first->getSuspension()))
          continue;
        auto partner = llvm::find_if(cohort, [&](const auto *second) {
          return first != second &&
                 sendsEdge(first, second, /*requireVector=*/false) &&
                 sendsEdge(second, first, /*requireVector=*/false);
        });
        if (partner == cohort.end())
          continue;
        for (uint8_t &set : wakes)
          set &= ~(1u << n);
        filters.push_back({first, *partner});
      }
      if (!hasCycle()) {
        for (auto [first, second] : filters) {
          auto a = sources.lookup(first), b = sources.lookup(second);
          Encoding encoding;
          Operation *wait = first->getSuspension();
          encoding.sites.push_back(wait);
          encoding.afters[wait] =
              ArrayAttr::get(design.getContext(), {FlatSymbolRefAttr::get(b)});
          CohortPlan &pair = filteredPlans.emplace_back();
          pair.members = {a, b};
          pair.alternatives.push_back(std::move(encoding));
          if (trace)
            llvm::errs() << "talos Active vector re-arm: " << a.getSymName()
                         << " after " << b.getSymName() << '\n';
        }
        continue;
      }
      // A late rearm copies each container and each whole array that it watches
      // in every run. Prefer a process that copies nothing, then one that
      // copies only small arrays. A variable that the group does not write
      // takes no part in the exchange: if it is large, do not copy it for an
      // exchange that may never happen.
      enum class Copied { Anything, Large, LargeForeign };
      DenseSet<uint64_t> written;
      for (const auto *activation : cohort)
        for (analysis::Range range : activation->getMemory().getMayWrites())
          written.insert(range.root);
      auto copies = [&](const auto *activation, Copied kind) {
        Operation *wait = activation->getSuspension();
        auto observe = dyn_cast<sim::SimSuspendObserveOp>(wait);
        auto handles =
            observe ? observedHandles(observe) : watchedHandles(wait);
        if (!handles)
          return true;
        for (auto [index, handle] : llvm::enumerate(*handles)) {
          Type copied = watchedCopiedType(handle);
          if (!copied || (kind != Copied::Anything && !isLargeCopy(copied)) ||
              (!observe &&
               sim::SimManagedWatchOp::coversVariable(*handles, index)))
            continue;
          auto root = resolveStorageRoot(handle);
          if (kind != Copied::LargeForeign || !root || !written.contains(*root))
            return true;
        }
        return false;
      };
      for (Copied kind :
           {Copied::Anything, Copied::Large, Copied::LargeForeign}) {
        if (llvm::none_of(plan->preemptions, [&](const auto *activation) {
              return copies(activation, kind);
            }))
          break;
        auto other = analysis::getActivationRearmPlan(
            cohort, {}, [&](const analysis::ActivationRegionAnalysis *act) {
              return canPreempt(act) && !copies(act, kind);
            });
        if (other && !other->preemptions.empty())
          plan = std::move(other);
        else if (kind == Copied::LargeForeign)
          plan->preemptions.clear();
      }
      if (plan->preemptions.empty())
        continue;
    }
    bool hasOrdered = false;
    SmallVector<Operation *> orderedSites;
    std::optional<analysis::ActivationInterleavingPreparation> preparation;
    std::optional<analysis::ActivationInterleavingAnalysis> interleaving;
    if (plan->hasPulseWitness) {
      preparation.emplace(handles);
      preparation->prepare(cohort);
      interleaving.emplace(*preparation);
      auto order = interleaving->getOrder(cohort);
      if (order && interleaving->hasProvenLivelock())
        if (auto sites =
                mapPreemptionSites(interleaving->getPreemptions(), handles)) {
          orderedSites = *sites;
          // A cut inside a body needs the whole inventory of writers, and a
          // late wait must be able to compare what it watches.
          hasOrdered = !sites->empty() && llvm::all_of(*sites, [&](auto *site) {
            if (!sim::isSuspensionOp(site))
              return allowBodyCuts;
            return canRecheckWait(
                site->template getParentOfType<sim::SimFuncOp>(), site);
          });
        }
      // Without a proven livelock the source order settles by itself. With one
      // whose source-ordered handoff sites cannot be realized, the whole-body
      // plan below still breaks it.
      if (order && !hasOrdered && !interleaving->hasProvenLivelock())
        continue;
      if (!hasOrdered && !llvm::all_of(plan->preemptions, canPreempt)) {
        planRest();
        continue;
      }
    }
    // If an event-controlled process answers a pulse, it can change an
    // input that a suspended prefix has already consumed. Run complete
    // bodies, and let the answer run through its stores but not back to its
    // event control until after the group (IEEE 1800-2023 4.7, 9.4.2).
    // A new pulse produced in response then reaches a still active writer.
    analysis::Ranges inputs, outputs;
    DenseSet<Operation *> cohortMembers;
    for (const auto *activation : cohort) {
      cohortMembers.insert(sources.lookup(activation));
      analysis::unite(inputs, *activation->getWatchedRanges());
      analysis::unite(outputs, activation->getMemory().getMayWrites());
    }
    SmallVector<Operation *> answers;
    for (auto function : design.getOps<sim::SimFuncOp>())
      if (function.getEntryKind() == sim::EntryKind::Always &&
          !claimed.contains(function) && !cohortMembers.contains(function) &&
          answersDirectly(function, inputs, outputs))
        if (auto *wait = getAnswerWait(function)) {
          answers.push_back(wait);
          claimed.insert(function);
        }
    // An answer relayed by other processes can also invalidate a prefix.
    // Ask the activation graph for a path out of the group and back. A
    // whole-body handoff already has no prefix reads to protect.
    if (answers.empty() && allowBodyCuts && design.getComputeGraphAttr() &&
        llvm::any_of(orderedSites, [](Operation *site) {
          return !sim::isSuspensionOp(site);
        })) {
      if (!paths)
        paths.emplace(design, schedule::getComputeGraph(design));
      SmallVector<StringAttr> members, path;
      for (auto *activation : cohort)
        members.push_back(sources.lookup(activation).getSymNameAttr());
      if (!paths->isConvex(members, &path))
        for (StringAttr name : path) {
          auto function = design.lookupSymbol<sim::SimFuncOp>(name);
          if (!function || claimed.contains(function) ||
              cohortMembers.contains(function))
            continue;
          if (Operation *wait = getAnswerWait(function)) {
            answers.push_back(wait);
            claimed.insert(function);
          }
        }
    }
    auto encode = [&](bool ordered,
                      bool withAnswers) -> std::optional<Encoding> {
      Encoding encoding;
      SmallVector<Operation *> selectedSites;
      if (ordered)
        selectedSites = orderedSites;
      else
        for (const auto *activation : plan->preemptions)
          selectedSites.push_back(activation->getSuspension());
      llvm::SetVector<Operation *> selectedOwners;
      for (Operation *site : selectedSites)
        selectedOwners.insert(site->getParentOfType<sim::SimFuncOp>());
      SmallVector<sim::SimFuncOp> runs;
      for (const auto *activation :
           ordered ? interleaving->getRuns() : ArrayRef(plan->runs))
        runs.push_back(sources.lookup(activation->getSourceActivation()));
      unsigned handoffs =
          ordered ? *interleaving->getMinimumHandoffs() : plan->minimumHandoffs;
      if (runs.size() != handoffs + 1 ||
          llvm::is_contained(runs, sim::SimFuncOp{}))
        return std::nullopt;
      if (withAnswers) {
        for (Operation *wait : answers) {
          auto writer = wait->getParentOfType<sim::SimFuncOp>();
          runs.insert(runs.begin(), writer);
          runs.push_back(writer);
          selectedSites.push_back(wait);
          selectedOwners.insert(writer);
          encoding.answerSites.insert(wait);
        }
      }
      // Keep the compact legacy encoding when exactly one actor hands off
      // once. General orders must distinguish every run of an actor,
      // including virtual re-arms; whole-peer priorities would add cycles.
      auto interrupted = cast<sim::SimFuncOp>(selectedOwners.front());
      DenseSet<Operation *> peersSeen;
      bool compact = selectedOwners.size() == 1 &&
                     runs.size() == cohort.size() + 1 &&
                     handoffs == cohort.size() &&
                     runs.front() == interrupted && runs.back() == interrupted;
      SmallVector<Attribute> peers;
      if (compact)
        for (auto peer :
             ArrayRef<sim::SimFuncOp>(runs).drop_front().drop_back()) {
          if (peer == interrupted || !peersSeen.insert(peer).second) {
            compact = false;
            break;
          }
          peers.push_back(FlatSymbolRefAttr::get(peer));
        }
      if (compact) {
        ArrayAttr after = ArrayAttr::get(design.getContext(), peers);
        for (Operation *site : selectedSites) {
          if (!llvm::is_contained(encoding.sites, site))
            encoding.sites.push_back(site);
          encoding.afters[site] = after;
        }
        return encoding;
      }
      SmallVector<Attribute> names;
      DenseMap<Operation *, SmallVector<unsigned>> occurrences;
      for (auto [index, function] : llvm::enumerate(runs)) {
        names.push_back(FlatSymbolRefAttr::get(function));
        occurrences[function].push_back(index);
      }
      DenseMap<Operation *, unsigned> nextOccurrence, targets;
      bool supported = true;
      auto addBoundary = [&](ArrayRef<Operation *> sites,
                             sim::SimFuncOp function) {
        unsigned occurrence = ++nextOccurrence[function];
        auto &positions = occurrences[function];
        if (occurrence >= positions.size()) {
          supported = false;
          return;
        }
        unsigned resume = positions[occurrence];
        for (Operation *site : sites) {
          auto [found, inserted] = targets.try_emplace(site, resume);
          // Distinct proof boundaries cannot share one executable operation.
          // Mapping ambiguity stays unsupported instead of losing a phase.
          supported &= inserted || found->second == resume;
        }
      };
      if (ordered) {
        for (auto point : interleaving->getPreemptions()) {
          auto sites = mapPreemptionSites({point}, handles);
          if (!sites) {
            supported = false;
            break;
          }
          addBoundary(*sites,
                      sources.lookup(point.activation->getSourceActivation()));
        }
      } else {
        for (const auto *activation : plan->preemptions)
          addBoundary({activation->getSuspension()},
                      sources.lookup(activation));
        if (withAnswers)
          for (Operation *wait : answers)
            addBoundary({wait}, wait->getParentOfType<sim::SimFuncOp>());
      }
      for (auto &[owner, positions] : occurrences)
        supported &= nextOccurrence.lookup(owner) + 1 == positions.size();
      if (!supported)
        return std::nullopt;
      ArrayAttr runOrder = ArrayAttr::get(design.getContext(), names);
      for (auto [site, resume] : targets) {
        encoding.sites.push_back(site);
        encoding.runOrders[site] = runOrder;
        encoding.resumeRuns[site] = resume;
      }
      return encoding;
    };
    // A source-ordered cut settles in one pass but needs prefix-input
    // proofs. Whole bodies with virtual re-arms and net-change rechecks need
    // none and remain the fallback (IEEE 1800-2023 4.7, 9.4.2).
    //
    // A body cut's prefix-input proof covers the design's own writers only.
    // With --vpi=full, a foreign write can also land in the handoff window:
    // a vpiNoDelay put from a cbValueChange callback that a peer's write
    // triggers, or from a context import that a process running in the
    // window calls (IEEE 1800-2023 38.34, 38.36.1). A write to an input read
    // before the cut would occur while the event control is unarmed and be
    // lost (9.4.2). A virtual re-arm compares its watched values after the
    // window, whoever wrote them.
    auto realizable = [&](const Encoding &encoding) {
      return allowBodyCuts || !encoding.hasBodyCut();
    };
    CohortPlan cohortPlan;
    for (const auto *activation : cohort)
      cohortPlan.members.push_back(sources.lookup(activation));
    // An extra handoff can keep a qualified wait out of the compiled loop.
    DenseI64ArrayAttr immediateWriters;
    if (!answers.empty() && allowBodyCuts)
      immediateWriters =
          schedule::get<schedule::Field::NbaImmediateWriters>(design);
    const bool rearmAnswers =
        !answers.empty() &&
        answersSettle(design, answers, immediateWriters, handles, phases);
    if (rearmAnswers) {
      if (auto encoding = encode(false, false);
          encoding && realizable(*encoding))
        cohortPlan.alternatives.push_back(std::move(*encoding));
      // In the runtime, settle a packed pair at its single re-arm site as for
      // vectors, without scheduling another suspension on every activation.
      if (!evalScheduler && allowBodyCuts && cohort.size() == 2 &&
          llvm::all_of(cohort, isPurePacked) && plan->preemptions.size() == 1 &&
          !cohortPlan.alternatives.empty() &&
          canFilter(plan->preemptions.front())) {
        if (cohortPlan.members.front() !=
            sources.lookup(plan->preemptions.front()))
          std::swap(cohortPlan.members[0], cohortPlan.members[1]);
        filteredPlans.push_back(std::move(cohortPlan));
        continue;
      }
    } else if (!answers.empty()) {
      if (auto encoding = encode(false, true)) {
        for (Operation *wait : answers)
          cohortPlan.members.push_back(wait->getParentOfType<sim::SimFuncOp>());
        cohortPlan.alternatives.push_back(std::move(*encoding));
      }
    }
    if (hasOrdered)
      if (auto encoding = encode(true, false); encoding && realizable(*encoding))
        cohortPlan.alternatives.push_back(std::move(*encoding));
    if (!rearmAnswers)
      if (auto encoding = encode(false, false);
          encoding && realizable(*encoding))
        cohortPlan.alternatives.push_back(std::move(*encoding));
    if (cohortPlan.alternatives.empty() ||
        llvm::is_contained(cohortPlan.members, sim::SimFuncOp{}))
      continue;
    if (trace)
      llvm::errs() << "talos Active re-arm interleaving: members="
                   << cohort.size()
                   << " handoffs=" << plan->minimumHandoffs
                   << " source-ordered=" << hasOrdered << " alternatives="
                   << cohortPlan.alternatives.size() << '\n';
    cohortPlans.push_back(std::move(cohortPlan));
  }
  // Finish all revision-local queries before changing an executable body.
  auto originalGraph = schedule::getComputeGraph(design);
  // A virtual re-arm runs after the complete body. If a peer then changes a
  // watched value, choose the legal interleaving in which this process
  // re-armed just before that last write (4.7, 9.4.2): resume its body
  // instead of losing the change. A glitch that restores the snapshot value
  // needs no new activation; that is what ends a pulse ping-pong.
  // Snapshot before `delay`; its resumption compares and either re-enters
  // the body or continues to `rearm`, the block holding the original wait.
  auto insertRecheck = [&](sim::SimSuspendDelayOp delay, Operation *wait,
                           Block *rearm) {
    auto function = wait->getParentOfType<sim::SimFuncOp>();
    Block *entry = &function.getBody().front();
    auto observe = dyn_cast<sim::SimSuspendObserveOp>(wait);
    auto handles = observe ? observedHandles(observe) : watchedHandles(wait);
    if (!handles)
      return false;
    struct WatchedElementSpec {
      Value input;
      Type containerType;
      SmallVector<sim::ElementWatchEntry> entries;
    };
    SmallVector<std::optional<WatchedElementSpec>> elementSpecs(
        handles->size());
    SmallVector<Type> copiedTypes(handles->size());
    bool hasAssocWatch = false;
    for (auto [index, handle] : llvm::enumerate(*handles)) {
      if (!observe && sim::SimManagedWatchOp::coversVariable(*handles, index))
        continue;
      if (!observe)
        if (auto watch = handle.getDefiningOp<sim::SimManagedWatchOp>()) {
          auto parsed = sim::parseElementWatchEntries(watch);
          if (!parsed || !canRebuildHandle(entry, watch.getInput()))
            return false;
          auto ref = cast<sim::RefType>(watch.getInput().getType());
          hasAssocWatch |= isa<sim::AssocArrayType>(ref.getElementType());
          elementSpecs[index] = WatchedElementSpec{
              watch.getInput(), ref.getElementType(), std::move(*parsed)};
          continue;
        }
      if (watchedScalar(handle))
        continue;
      if (Type copiedType = watchedCopiedType(handle);
          copiedType && canRebuildHandle(entry, handle)) {
        copiedTypes[index] = copiedType;
        continue;
      }
      return false;
    }
    Location loc = wait->getLoc();
    if (observe) {
      // Keep managed-watch null tokens local to `rearm` so no managed-watch
      // value crosses the Active preemption delay.
      OpBuilder rearmBuilder = OpBuilder::atBlockBegin(rearm);
      Value localNull;
      for (Operation &op : *rearm)
        for (OpOperand &operand : op.getOpOperands())
          if (auto nullOp =
                  operand.get().getDefiningOp<sim::SimManagedWatchNullOp>();
              nullOp && nullOp->getBlock() != rearm) {
            if (!localNull)
              localNull = sim::SimManagedWatchNullOp::create(rearmBuilder, loc);
            operand.set(localNull);
          }
    } else {
      // Keep managed watches inside `rearm` so no managed-watch token crosses
      // the Active preemption delay. Remap matching variable operands through
      // the same cache so `SimManagedWatchOp::coversVariable` stays intact.
      OpBuilder rearmBuilder(wait);
      IRMapping rearmCache;
      bool rebuiltAny = false;
      for (Value operand : wait->getOperands())
        if (auto watch = operand.getDefiningOp<sim::SimManagedWatchOp>()) {
          rebuiltAny = true;
          rebuildHandle(rearmBuilder, entry, watch.getInput(), &rearmCache);
        }
      if (rebuiltAny) {
        SmallVector<Value> newOperands;
        llvm::SmallSetVector<Operation *, 4> oldWatches;
        for (Value operand : wait->getOperands()) {
          if (auto watch = operand.getDefiningOp<sim::SimManagedWatchOp>()) {
            Value rebuiltInput = rearmCache.lookupOrDefault(watch.getInput());
            Value rebuiltWatch = sim::SimManagedWatchOp::create(
                rearmBuilder, watch.getLoc(), watch.getType(), rebuiltInput,
                watch.getKind(), watch.getElementAttr());
            newOperands.push_back(rebuiltWatch);
            oldWatches.insert(watch);
          } else if (Value mapped = rearmCache.lookupOrNull(operand)) {
            newOperands.push_back(mapped);
          } else {
            newOperands.push_back(operand);
          }
        }
        wait->setOperands(newOperands);
        handles = watchedHandles(wait);
        for (Operation *oldWatch : oldWatches)
          if (oldWatch->use_empty())
            oldWatch->erase();
      }
    }
    // Place `delay` in its own block only when associative-array null guards
    // emitted during snapshotting need a branch merge before `delay`.
    Block *snapBlock = delay->getBlock();
    Block *delayBlock =
        hasAssocWatch ? snapBlock->splitBlock(delay->getIterator()) : nullptr;
    OpBuilder builder =
        hasAssocWatch ? OpBuilder::atBlockEnd(snapBlock) : OpBuilder(delay);
    auto resolveHandle = [&](OpBuilder &b, Value handle) -> Value {
      if (Operation *def = handle.getDefiningOp();
          def && def->getBlock() == rearm)
        return rebuildHandle(b, entry, handle);
      return handle;
    };
    SmallVector<Value> snapshot;
    for (auto [index, handle] : llvm::enumerate(*handles)) {
      if (!observe && sim::SimManagedWatchOp::coversVariable(*handles, index))
        continue;
      if (const auto &spec = elementSpecs[index]) {
        Value containerRef = rebuildHandle(builder, entry, spec->input);
        Value container = sim::SimRefLoadOp::create(
            builder, loc, spec->containerType, containerRef);
        for (const sim::ElementWatchEntry &elemEntry : spec->entries)
          snapshot.push_back(loadWatchedElement(builder, loc, delayBlock,
                                                container, spec->containerType,
                                                elemEntry));
        continue;
      }
      if (Type copiedType = copiedTypes[index]) {
        Value ref = rebuildHandle(builder, entry, handle);
        Value current =
            sim::SimRefLoadOp::create(builder, loc, copiedType, ref);
        if (sim::getContainerElement(copiedType))
          current = sim::SimContainerCloneOp::create(builder, loc, copiedType,
                                                     current);
        snapshot.push_back(current);
        continue;
      }
      Value resolved = resolveHandle(builder, handle);
      if (!resolved)
        return false;
      Value value = loadWatched(builder, loc, resolved,
                                observe ? 0 : changeComparison(wait, index));
      if (!value)
        return false;
      snapshot.push_back(value);
    }
    if (hasAssocWatch)
      cf::BranchOp::create(builder, loc, delayBlock);
    auto *recheck = new Block;
    rearm->getParent()->getBlocks().insert(rearm->getIterator(), recheck);
    delay->setSuccessor(recheck, 0);
    builder.setInsertionPointToEnd(recheck);
    Value changed = arith::ConstantIntOp::create(builder, loc, 0, 1);
    size_t snapIndex = 0;
    for (auto [index, handle] : llvm::enumerate(*handles)) {
      if (!observe && sim::SimManagedWatchOp::coversVariable(*handles, index))
        continue;
      if (const auto &spec = elementSpecs[index]) {
        Value containerRef = rebuildHandle(builder, entry, spec->input);
        Value container = sim::SimRefLoadOp::create(
            builder, loc, spec->containerType, containerRef);
        for (const sim::ElementWatchEntry &elemEntry : spec->entries) {
          Value now = loadWatchedElement(builder, loc, rearm, container,
                                         spec->containerType, elemEntry);
          Value before = snapshot[snapIndex++];
          Value ne = createPackedCaseComparison(
              builder, loc, sim::CompareKind::CaseNe, now, before);
          changed = arith::OrIOp::create(builder, loc, changed, ne);
        }
        continue;
      }
      if (Type copiedType = copiedTypes[index]) {
        Value ref = rebuildHandle(builder, entry, handle);
        Value now = sim::SimRefLoadOp::create(builder, loc, copiedType, ref);
        Value before = snapshot[snapIndex++];
        if (!sim::getContainerElement(copiedType)) {
          Value same = sim::SimArrayCompareOp::create(
              builder, loc, builder.getI1Type(), sim::CompareKind::CaseEq, now,
              before);
          Value one = arith::ConstantIntOp::create(builder, loc, 1, 1);
          Value ne = arith::XOrIOp::create(builder, loc, same, one);
          changed = arith::OrIOp::create(builder, loc, changed, ne);
          continue;
        }
        Value eq = sim::SimContainerEqualOp::create(
            builder, loc, builder.getI32Type(), now, before,
            /*caseEquality=*/true);
        Value zero = arith::ConstantIntOp::create(builder, loc, 0, 32);
        Value ne = arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::eq,
                                         eq, zero);
        changed = arith::OrIOp::create(builder, loc, changed, ne);
        continue;
      }
      Value resolved = resolveHandle(builder, handle);
      Value now = loadWatched(builder, loc, resolved,
                              observe ? 0 : changeComparison(wait, index));
      Value before = snapshot[snapIndex++];
      Value ne = createPackedCaseComparison(
          builder, loc, sim::CompareKind::CaseNe, now, before);
      changed = arith::OrIOp::create(builder, loc, changed, ne);
    }
    SmallVector<Value> forwarded(cast<BranchOpInterface>(wait)
                                     .getSuccessorOperands(0)
                                     .getForwardedOperands());
    cf::CondBranchOp::create(builder, loc, changed, wait->getSuccessor(0),
                             forwarded, rearm, ValueRange{});
    return true;
  };
  auto createPreemption = [&](const Encoding &encoding, Operation *point) {
    ArrayAttr after = encoding.afters.lookup(point);
    Block *from = point->getBlock();
    auto function = point->getParentOfType<sim::SimFuncOp>();
    // A responder or top-level `always @*` may evaluate wait setup before
    // suspending. Leave that evaluation with the wait, including on the
    // initial path. For `suspend.observe`, move its wait-setup slice into the
    // rearm block so observer and managed-watch tokens stay local to rearm.
    Block::iterator splitPoint = point->getIterator();
    if (hasInitialWait(function, point) ||
        encoding.answerSites.contains(point)) {
      splitPoint = from->begin();
    } else if (auto observe = dyn_cast<sim::SimSuspendObserveOp>(point)) {
      if (auto split =
              observeWaitSplitPoint(observe, &function.getBody().front()))
        splitPoint = *split;
    }
    Block *continuation = from->splitBlock(splitPoint);
    OpBuilder builder = OpBuilder::atBlockEnd(from);
    Value zero = sim::SimTimeConstantOp::create(builder, point->getLoc(), 0);
    auto delay = sim::SimSuspendDelayOp::create(
        builder, point->getLoc(), zero, schedule::TimingSiteAttr{},
        ValueRange{}, schedule::ContinuationSiteAttr{},
        sim::EventRegionAttr::get(design.getContext(),
                                  sim::EventRegion::Active),
        continuation);
    if (after)
      schedule::set<schedule::Field::ActivePreemptionAfter>(delay, after);
    else {
      schedule::set<schedule::Field::ActivePreemptionRuns>(
          delay, encoding.runOrders.lookup(point));
      schedule::set<schedule::Field::ActivePreemptionResume>(
          delay, builder.getI32IntegerAttr(encoding.resumeRuns.lookup(point)));
    }
    if (sim::isSuspensionOp(point))
      schedule::set<schedule::Field::ActivePreemptionRearm>(
          delay, builder.getUnitAttr());
    return delay;
  };
  // Cohorts own disjoint processes. Each one is applied, then certified
  // together with every cohort already accepted, and withdrawn on failure.
  auto applyCohort = [&](const Encoding &encoding) {
    ArrayRef<Operation *> preemptions = encoding.sites;
    DenseSet<Operation *> interruptedBodies;
    for (Operation *site : preemptions)
      if (!sim::isSuspensionOp(site))
        interruptedBodies.insert(site->getParentOfType<sim::SimFuncOp>());
    llvm::MapVector<Operation *, Operation *> conditionalRearms;
    DenseSet<Operation *> bodyCuts;
    bool supported = true;
    for (Operation *wait : preemptions) {
      auto function = wait->getParentOfType<sim::SimFuncOp>();
      if (sim::isSuspensionOp(wait) && interruptedBodies.contains(function))
        conditionalRearms[function] = wait;
      else {
        auto delay = createPreemption(encoding, wait);
        bool isAnswer = encoding.answerSites.contains(wait);
        bool initialWait =
            isAnswer ||
            (function.getEntryKind() == sim::EntryKind::Always &&
             !schedule::has<schedule::Field::ArmedCombinational>(function));
        if (initialWait)
          function.getBody().front().getTerminator()->setSuccessor(
              wait->getBlock(), 0);
        if (!sim::isSuspensionOp(wait))
          bodyCuts.insert(delay);
        else if (!isAnswer)
          supported &= insertRecheck(delay, wait, wait->getBlock());
      }
      function.removeEffectSummaryAttr();
      function.removeFragmentAbiAttr();
      // A previously prepared atomic evaluator no longer implements this
      // source activation's handoffs. The original process keeps its
      // identity; native planning must use its updated continuations.
      schedule::remove<schedule::Field::EvalBody>(function);
    }
    for (auto [owner, wait] : conditionalRearms) {
      auto function = cast<sim::SimFuncOp>(owner);
      Region &region = function.getBody();
      Block *from = wait->getBlock();
      Block *rearm = from->splitBlock(wait->getIterator());
      auto *empty = new Block;
      region.getBlocks().insert(rearm->getIterator(), empty);
      OpBuilder entry = OpBuilder::atBlockBegin(&region.front());
      Value no = arith::ConstantIntOp::create(entry, wait->getLoc(), 0, 1);
      Value yes = arith::ConstantIntOp::create(entry, wait->getLoc(), 1, 1);
      OpBuilder builder = OpBuilder::atBlockEnd(from);
      auto choice = cf::CondBranchOp::create(builder, wait->getLoc(), no,
                                             rearm, ValueRange{}, empty,
                                             ValueRange{});
      builder.setInsertionPointToEnd(empty);
      Value zero = sim::SimTimeConstantOp::create(builder, wait->getLoc(), 0);
      auto delay = sim::SimSuspendDelayOp::create(
          builder, wait->getLoc(), zero, schedule::TimingSiteAttr{},
          ValueRange{}, schedule::ContinuationSiteAttr{},
          sim::EventRegionAttr::get(design.getContext(),
                                    sim::EventRegion::Active),
          rearm);
      if (auto after = encoding.afters.lookup(wait))
        schedule::set<schedule::Field::ActivePreemptionAfter>(delay, after);
      else {
        schedule::set<schedule::Field::ActivePreemptionRuns>(
            delay, encoding.runOrders.lookup(wait));
        schedule::set<schedule::Field::ActivePreemptionResume>(
            delay, builder.getI32IntegerAttr(encoding.resumeRuns.lookup(wait)));
      }
      schedule::set<schedule::Field::ActivePreemptionRearm>(
          delay, builder.getUnitAttr());
      supported &= insertRecheck(delay, wait, rearm);
      // Carry only the execution path: a body which already handed off must
      // encounter its original wait directly. Empty conditional paths hand
      // off there instead. This is SSA control state, never a design
      // variable. A recheck that re-enters the body passes false as well.
      DenseMap<Block *, Value> passed;
      passed[&region.front()] = no;
      for (Block &block : llvm::drop_begin(region))
        passed[&block] = block.addArgument(builder.getI1Type(), wait->getLoc());
      choice.getConditionMutable().assign(passed.lookup(from));
      for (Block &block : region) {
        Operation *term = block.getTerminator();
        auto branch = cast<BranchOpInterface>(term);
        // Only an alternative boundary of this same run bypasses its wait
        // handoff. An earlier, distinct run does not discharge a later re-arm.
        bool sameBoundary = bodyCuts.contains(term);
        if (auto run = encoding.runOrders.lookup(wait))
          sameBoundary &=
              schedule::get<schedule::Field::ActivePreemptionRuns>(term) ==
                  run &&
              schedule::get<schedule::Field::ActivePreemptionResume>(term)
                      .getInt() == encoding.resumeRuns.lookup(wait);
        Value value = term == wait   ? no
                      : sameBoundary ? yes
                                     : passed.lookup(&block);
        for (unsigned index = 0; index < term->getNumSuccessors(); ++index)
          branch.getSuccessorOperands(index).append(value);
      }
    }
    return supported;
  };
  bool changed = false;
  if (!filteredPlans.empty()) {
    // A runtime actor can interrupt the drain between two publications.
    // Its next entry starts with fresh snapshots. Keep the source filter
    // in charge unless the generated plan covers all actors (4.4.2, 4.7).
    bool keepEvaluators = false;
    if (design.getComputeGraphAttr() &&
        llvm::any_of(filteredPlans, [](const CohortPlan &pair) {
          return schedule::has<schedule::Field::EvalBody>(pair.members.front());
        })) {
      auto plan = analysis::NativeAOTAnalysis::compute(
          design->getParentOfType<ModuleOp>());
      keepEvaluators = plan.isEligible() && !plan.getExcludedActorCost() &&
                       !plan.getExcludedBlockCost();
    }
    CodeUnitIndex codeUnits(design);
    int64_t nextStorage = 0;
    for (auto storage :
         design.getBody().front().getOps<sim::SimStorageDeclOp>())
      nextStorage = std::max<int64_t>(nextStorage, storage.getId() + 1);
    for (CohortPlan &pair : filteredPlans) {
      sim::SimFuncOp function = pair.members.front();
      if (!insertExchangeFilter(design, codeUnits, function,
                                pair.alternatives.front().sites.front(),
                                nextStorage, keepEvaluators)) {
        cohortPlans.push_back(std::move(pair));
        continue;
      }
      if (trace)
        llvm::errs() << "talos exchange filter: " << function.getSymName()
                     << '\n';
      function.removeEffectSummaryAttr();
      function.removeFragmentAbiAttr();
      changed = true;
    }
  }
  // One alternative of one plan, applied to the source processes. It keeps
  // their originals until the proof below.
  struct Realization {
    CohortPlan *plan;
    unsigned alternative;
    bool hasBodyCut = false;
    IRMapping backup;
    llvm::MapVector<Operation *, OwningOpRef<sim::SimFuncOp>> originals;
  };
  // A withdrawn alternative restores clones of the members, so later
  // alternatives address their sites through the restore mapping.
  DenseMap<Operation *, Operation *> current;
  auto siteNow = [&](Operation *site) {
    Operation *now = current.lookup(site);
    return now ? now : site;
  };
  auto apply = [&](Realization &realization) {
    const Encoding &source =
        realization.plan->alternatives[realization.alternative];
    Encoding encoding;
    for (Operation *site : source.sites) {
      Operation *now = siteNow(site);
      encoding.sites.push_back(now);
      if (auto after = source.afters.lookup(site))
        encoding.afters[now] = after;
      if (auto run = source.runOrders.lookup(site))
        encoding.runOrders[now] = run;
      if (auto found = source.resumeRuns.find(site);
          found != source.resumeRuns.end())
        encoding.resumeRuns[now] = found->second;
      if (source.answerSites.contains(site))
        encoding.answerSites.insert(now);
    }
    realization.hasBodyCut = encoding.hasBodyCut();
    for (sim::SimFuncOp member : realization.plan->members)
      if (!realization.originals.count(member))
        realization.originals.insert(
            {member, cast<sim::SimFuncOp>(member->clone(realization.backup))});
    return applyCohort(encoding);
  };
  auto withdraw = [&](Realization &realization) {
    for (auto &[operation, original] : realization.originals) {
      auto function = cast<sim::SimFuncOp>(operation);
      function->setAttrs(original.get()->getAttrs());
      function.getBody().takeBody(original->getBody());
    }
    for (const Encoding &other : realization.plan->alternatives)
      for (Operation *site : other.sites)
        if (Operation *restored =
                realization.backup.lookupOrNull(siteNow(site)))
          current[site] = restored;
  };
  // Locally optimal choices need a global realization certificate too:
  // independent input prerequisites can connect otherwise disjoint pulse
  // SCCs into a rank cycle, and a body cut's prefix input whose producers
  // cannot be ordered around it would expose partial state or lose an
  // update. A failed optional proof restores this cohort's source IR; it
  // must not reject a legal design or drop arbitrary priority edges.
  auto certify = [&]() -> std::string {
    std::string first;
    ScopedDiagnosticHandler speculative(design.getContext(),
                                        [&](Diagnostic &diagnostic) {
                                          if (first.empty())
                                            first = diagnostic.str();
                                          return success();
                                        });
    auto graph = simlowering::deriveComputeGraph(
        design, {1, schedule::ComputeVPIMode::Off});
    if (failed(graph))
      return "compute graph: " + first;
    design.setComputeGraphAttr(graph->graph);
    auto ranks = analysis::SimulationScheduleAnalysis::compute(design);
    if (failed(ranks))
      return "phase ranks: " + first;
    std::string reason;
    for (Operation *owner : ranks->getUnprovedPreemptionOwners())
      reason += (reason.empty() ? "unproved prefix input of @" : " @") +
                cast<sim::SimFuncOp>(owner).getSymName().str();
    return reason;
  };
  // The proof covers the whole design, so all plans share one. Only where it
  // fails are they divided, down to the plan whose alternative is at fault.
  auto realize = [&](auto &self, MutableArrayRef<CohortPlan> plans,
                     unsigned alternative) -> void {
    SmallVector<Realization, 1> applied;
    std::string reason;
    for (CohortPlan &plan : plans) {
      if (alternative >= plan.alternatives.size())
        continue;
      Realization &realization = applied.emplace_back();
      realization.plan = &plan;
      realization.alternative = alternative;
      if (!apply(realization)) {
        reason = "unsupported recheck";
        break;
      }
    }
    if (applied.empty())
      return;
    if (reason.empty())
      reason = certify();
    if (reason.empty()) {
      changed = true;
      if (trace)
        for (const Realization &realization : applied)
          llvm::errs() << "talos Active re-arm interleaving realized: "
                       << (realization.hasBodyCut ? "source-ordered cut"
                                                  : "whole-body re-arm")
                       << '\n';
      return;
    }
    for (Realization &realization : llvm::reverse(applied))
      withdraw(realization);
    if (plans.size() == 1) {
      if (trace)
        llvm::errs() << "talos Active re-arm interleaving withdrawn: " << reason
                     << "; preserved source processes\n";
      self(self, plans, alternative + 1);
      return;
    }
    self(self, plans.take_front(plans.size() / 2), alternative);
    self(self, plans.drop_front(plans.size() / 2), alternative);
  };
  if (!cohortPlans.empty())
    realize(realize, cohortPlans, 0);
  design.removeComputeGraphAttr();
  if (!changed && originalGraph)
    design.setComputeGraphAttr(originalGraph);
}

void TalosSimMaterializeComputeFusionPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  auto originalGraph = schedule::getComputeGraph(design);
  bool rearm =
      interleaveRearms && originalGraph && originalGraph.getWorkers() == 1;
  bool allowBodyCuts =
      rearm && analysis::SimulationVPIAnalysis::compute(design)
                   .preservesStaticDependencies();
  // Fusion analyses below are destroyed first. The new query then sees the
  // final original owners; materialized evaluators are never preempted.
  bool evalScheduler = false;
  llvm::scope_exit finishRearms([&] {
    dropExchangeFilters(design);
    if (rearm)
      materializeRearmInterleavings(design, allowBodyCuts, evalScheduler);
  });
  // One mutable index serves every cohort and standalone activation. Keep
  // creations and rejected clones in sync so lookup is independent of the
  // total design size without retaining erased operations.
  SymbolTable symbols(design);
  // Preserve smallest-free-ID allocation, including rejected helper rollback,
  // without rebuilding the complete declaration inventory for each clone.
  CodeUnitIndex codeUnits(design);
  // Fusion changes function bodies but never driver declarations. Reuse the
  // immutable driver-to-net index while deriving fresh per-body value facts.
  analysis::HandleDataflowAnalysis provenance(design);
  provenance.prepare(design);
  analysis::ObserverWriteAnalysis observers(design, provenance);
  DenseSet<uint64_t> controlTargets;
  // Foreign code can reach a named block only through a context export
  // (IEEE 1800-2023 35.5.3); a transparent export closure disables nothing.
  analysis::DPIEffectAnalysis dpi(design);
  bool foreignControl = dpi.anyCallMayAccessDesign();
  auto module = design->getParentOfType<ModuleOp>();
  bool guardedReadControls =
      module && native::has<native::ReadableEvalState>(module) &&
      originalGraph &&
      originalGraph.getVpi() == schedule::ComputeVPIMode::Read &&
      dpi.exportsAreTransparent() &&
      !sim::has<sim::metadata::SnapshotPublications>(module);
  design.walk([&](Operation *operation) {
    if (auto disable = dyn_cast<sim::SimControlDisableOp>(operation))
      controlTargets.insert(disable.getTargetId());
    if (auto disable = dyn_cast<sim::SimControlDisableSelectedOp>(operation))
      controlTargets.insert(disable.getTargetId());
    if (isa<sim::SimControlDisableSelectedOp, sim::SimObserverBindOp>(
            operation))
      guardedReadControls = false;
    if (auto observer = dyn_cast<sim::SimFuncOp>(operation))
      if (observer.getEntryKind() == sim::EntryKind::Observer)
        guardedReadControls = false;
  });
  bool forgedDiscardableStore = false;
  design.walk([&](sim::SimRefStoreOp store) {
    forgedDiscardableStore |=
        ::talos::schedule::has<schedule::metadata::evalDiscardableStore>(store);
  });
  if (forgedDiscardableStore) {
    design.emitOpError("contains a preexisting internal eval-store proof");
    signalPassFailure();
    return;
  }
  ArrayAttr fusions =
      ::talos::schedule::get<schedule::metadata::staticBodyFusion>(design);
  schedule::ComputeGraphAttr graph = schedule::getComputeGraph(design);
  if (fusions && graph) {
    // A plan is not a revision token. An intervening edit to an outside wait
    // or writer can invalidate every member-local certificate while leaving
    // the requested fragment IDs unchanged. Re-derive the complete inventory
    // before any executable mutation, using the graph's recorded options.
    auto current = simlowering::deriveComputeGraph(
        design, {graph.getWorkers(), graph.getVpi()});
    if (failed(current))
      return signalPassFailure();
    if (current->graph != graph) {
      schedule::remove<schedule::metadata::staticBodyFusion>(design);
      design.removeComputeGraphAttr();
      // Drop stale source proofs too. The pipeline rebuilds the graph before
      // native ownership; the original actors remain the execution fallback.
      for (auto function : design.getOps<sim::SimFuncOp>()) {
        function.removeEffectSummaryAttr();
        function.removeFragmentAbiAttr();
      }
      schedule::remove<schedule::metadata::nbaTransientObservable>(design);
      schedule::remove<schedule::metadata::nbaChangeWatched>(design);
      schedule::remove<schedule::metadata::nbaPerRootOrdered>(design);
      schedule::remove<schedule::metadata::nbaMergeExempt>(design);
      schedule::remove<schedule::Field::NbaPrivateInfluence>(design);
      schedule::remove<schedule::Field::NbaGuardedPrivateInfluence>(design);
      schedule::remove<schedule::Field::NbaImmediateWriters>(design);
      schedule::remove<schedule::Field::NbaHoldRanges>(design);
      return;
    }
  }
  evalScheduler = useEvalBodyFusion(design);
  bool cloneEvaluators = evalScheduler && materializeEvalBodies;
  // Inventory NBA transient observers while every process still has its
  // source shape. Fusion merges bodies and their waits, which would hide an
  // idempotent observer inside a larger activation.
  if (!::talos::schedule::has<schedule::metadata::nbaTransientObservable>(
          design))
    if (std::optional<NBATransientObservers> observers =
            computeNBATransientObservers(design)) {
      auto sorted = [&](const llvm::DenseSet<uint64_t> &set) {
        SmallVector<int64_t> values(set.begin(), set.end());
        llvm::sort(values);
        return DenseI64ArrayAttr::get(design.getContext(), values);
      };
      ::talos::schedule::set<schedule::metadata::nbaTransientObservable>(
          design, sorted(observers->observable));
      ::talos::schedule::set<schedule::metadata::nbaChangeWatched>(
          design, sorted(observers->changeWatched));
      ::talos::schedule::set<schedule::metadata::nbaPerRootOrdered>(
          design, sorted(observers->perRootOrdered));
      if (native::has<native::CheckWakeups>(
              design->getParentOfType<ModuleOp>()))
        ::talos::schedule::set<schedule::metadata::nbaMergeExempt>(
            design, sorted(observers->mergeExempt));
      recordNBAWriterFacts(design, *observers);
      // Keep original activation dependencies: a fused summary would connect
      // unrelated reads and writes. Sparse backward dataflow closes observer
      // influence through immediate state updates and aliases before fusion.
      using Influence = analysis::NBAInfluenceAnalysis;
      SmallVector<Influence::Root> sinks;
      for (uint64_t root : observers->observable)
        sinks.emplace_back(schedule::ComputeResourceKind::Storage, root);
      // A plain change consumer is reproduced by the batch's transient mask
      // and pending activation. Only value-sequence observers seed the cone;
      // native ownership separately rejects runtime change consumers.
      for (uint64_t root : observers->netObservable)
        sinks.emplace_back(schedule::ComputeResourceKind::Net, root);
      Influence influence(design, sinks);
      llvm::DenseSet<uint64_t> privateRoots;
      sim::forEachDesignOp(design, [&](sim::SimStorageDeclOp storage) {
        if (!influence.mayReachObserver(
                {schedule::ComputeResourceKind::Storage, storage.getId()}))
          privateRoots.insert(storage.getId());
      });
      schedule::set<schedule::Field::NbaPrivateInfluence>(design,
                                                          sorted(privateRoots));
    }
  // Graph rebuilding renumbers the canonical actors as well as their eval
  // clones. Preserve both sides before fusion changes traversal order;
  // tagging only the clone makes one source NBA look like two distinct sites.
  if (evalScheduler)
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      preserveEvalNBASiteOrigins(function);
  analysis::SimulationVPIAnalysis vpi =
      analysis::SimulationVPIAnalysis::compute(design);
  if (vpi.getMode() == schedule::ComputeVPIMode::Read && evalScheduler)
    recordReadOnlyNBAWriters(design);
  if (vpi.allowsWrite() &&
      !schedule::has<schedule::Field::NbaGuardedPrivateInfluence>(design))
    if (auto observers = computeNBATransientObservers(design, true)) {
      // LRM 38.15/38.34, 4.9.4: capability alone is not a live observer.
      // Preserve a separate source-only proof before fusion; native lowering
      // may use it only behind its writable visibility guard and foreign cut.
      // Source DPI/unknown effects still reject this certificate.
      using Influence = analysis::NBAInfluenceAnalysis;
      SmallVector<Influence::Root> sinks;
      for (uint64_t root : observers->observable)
        sinks.emplace_back(schedule::ComputeResourceKind::Storage, root);
      for (uint64_t root : observers->netObservable)
        sinks.emplace_back(schedule::ComputeResourceKind::Net, root);
      Influence influence(design, sinks, true);
      SmallVector<int64_t> roots;
      sim::forEachDesignOp(design, [&](sim::SimStorageDeclOp storage) {
        if (!observers->changeWatched.contains(storage.getId()) &&
            !observers->perRootOrdered.contains(storage.getId()) &&
            !influence.mayReachObserver(
                {schedule::ComputeResourceKind::Storage, storage.getId()}))
          roots.push_back(storage.getId());
      });
      llvm::sort(roots);
      schedule::set<schedule::Field::NbaGuardedPrivateInfluence>(
          design, DenseI64ArrayAttr::get(design.getContext(), roots));
      // Writer completeness is independent of observation. Keep this source
      // inventory in full too, without authorizing unread-state elimination.
      if (observers->immediateWriters) {
        SmallVector<int64_t> writers(observers->immediateWriters->begin(),
                                     observers->immediateWriters->end());
        llvm::sort(writers);
        schedule::set<schedule::Field::NbaImmediateWriters>(
            design, DenseI64ArrayAttr::get(design.getContext(), writers));
      }
    }
  bool prepareTier1Promotion =
      evalScheduler && !vpi.allowsWrite() &&
      (cloneEvaluators || vpi.getMode() == schedule::ComputeVPIMode::Off);
  bool prepareDormantTier1 = prepareTier1Promotion &&
                             vpi.getMode() == schedule::ComputeVPIMode::Read &&
                             !native::has<native::ReadableEvalState>(
                                 design->getParentOfType<ModuleOp>());
  // Handoff continuations have no runtime realization of their own: a VPI
  // guard or fine fallback would run the canonical process instead. With VPI,
  // or when asked, the runtime runs the handoffs.
  bool handoffBodies = this->handoffBodies && vpi.hasComputeGraph() &&
                       vpi.getMode() == schedule::ComputeVPIMode::Off;
  uint64_t preparedPrivateStores = 0;
  bool changed = false;
  auto invalidateGraph = llvm::scope_exit([&] {
    if (!changed)
      return;
    // Private-storage forwarding changes canonical accesses even when no
    // fusion materializes. Every exit after such a change must discard the
    // graph and its executable site inventory. Retain immutable source and
    // NBA-origin identities, plus the frozen source observation proofs.
    design.walk([&](Operation *operation) {
      if (auto function = dyn_cast<sim::SimFuncOp>(operation)) {
        function.removeEffectSummaryAttr();
        function.removeFragmentAbiAttr();
      }
      SmallVector<StringAttr> derivedAttributes;
      for (NamedAttribute named : operation->getAttrs())
        if (isa<schedule::ContinuationSiteAttr, schedule::TimingSiteAttr,
                schedule::NBASiteAttr, schedule::EventSiteAttr>(
                named.getValue()))
          derivedAttributes.push_back(named.getName());
      for (StringAttr name : derivedAttributes)
        operation->removeAttr(name);
    });
    design.removeComputeGraphAttr();
  });
  if (prepareTier1Promotion) {
    // Promote before any activation cloning.  Off mode erases Invisible
    // publication immediately.  Read mode keeps canonical safe-point stores
    // with a transient tag, while every cloned Tier-1 body inherits enough
    // proof to discard its hot publication afterward.
    SmallVector<sim::SimFuncOp> functions;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      if (!function.isExternal() &&
          !::talos::schedule::has<
              ::talos::schedule::Field::EvalBorrowedCaptures>(function))
        functions.push_back(function);
    PrivateStaticAccessIndex accessIndex(design);
    for (sim::SimFuncOp function : functions) {
      uint64_t promoted = promotePrivateStaticTemporaries(function, accessIndex,
                                                          prepareDormantTier1);
      preparedPrivateStores += promoted;
      changed |= promoted != 0;
    }
  }
  if ((!fusions || !graph || graph.getWorkers() != 1) && cloneEvaluators) {
    // Standalone activation cloning is not conditional on finding a profitable
    // multi-actor fusion.  Keeping it behind the fusion-inventory early return
    // made explicit eval plans depend on an unrelated optimization decision.
    SmallVector<sim::SimFuncOp> actors;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      actors.push_back(function);
    SmallVector<HandoffRequest> handoffRequests;
    for (sim::SimFuncOp function : actors)
      if (failed(materializeStandaloneEvalBody(
              design, symbols, codeUnits, function, controlTargets,
              foreignControl, guardedReadControls,
              handoffBodies ? &handoffRequests : nullptr))) {
        if (prepareDormantTier1)
          finalizeDormantTier1Stores(design);
        signalPassFailure();
        return;
      }
    materializeHandoffRequests(design, symbols, codeUnits, handoffRequests,
                               controlTargets, foreignControl,
                               guardedReadControls);
    if (prepareDormantTier1)
      finalizeDormantTier1Stores(design);
    promotedPrivateStores += preparedPrivateStores;
  }
  if (!fusions || !graph || graph.getWorkers() != 1)
    return;

  DenseMap<uint32_t, uint32_t> scheduleOrder;
  uint32_t nextOrder = 0;
  for (Attribute regionAttribute : graph.getRegions()) {
    auto region = cast<schedule::ComputeRegionAttr>(regionAttribute);
    if (region.getKind() != schedule::ComputeRegionKind::Active)
      continue;
    for (Attribute groupAttribute : region.getGroups())
      for (int64_t member : cast<schedule::ComputeGroupAttr>(groupAttribute)
                                .getFragments()
                                .asArrayRef())
        scheduleOrder[static_cast<uint32_t>(member)] = nextOrder++;
  }

  // These indices describe the frozen input graph, not the progressively
  // rewritten functions. Build them once, preserving each consumer's resume
  // selection and the region's stable source activation order.
  DenseMap<int64_t, int64_t> firstResumeTargets;
  DenseMap<uint32_t, uint32_t> resumeTargets;
  SmallVector<uint32_t> entryTargets;
  for (Attribute attribute : graph.getEdges()) {
    auto edge = cast<schedule::ComputeEdgeAttr>(attribute);
    if (edge.getKind() == schedule::ComputeEdgeKind::Resume) {
      firstResumeTargets.try_emplace(edge.getSource(), edge.getTarget());
      resumeTargets[edge.getSource()] = edge.getTarget();
    }
    if (edge.getKind() == schedule::ComputeEdgeKind::Spawn &&
        scheduleOrder.contains(edge.getTarget()))
      entryTargets.push_back(edge.getTarget());
  }
  llvm::sort(entryTargets, [&](uint32_t lhs, uint32_t rhs) {
    return scheduleOrder.at(lhs) < scheduleOrder.at(rhs);
  });
  entryTargets.erase(std::unique(entryTargets.begin(), entryTargets.end()),
                     entryTargets.end());
  DenseMap<StringAttr, uint32_t> entryOrder;
  for (auto [order, target] : llvm::enumerate(entryTargets)) {
    auto fragment =
        target < graph.getNodes().size()
            ? dyn_cast<schedule::ComputeFragmentAttr>(graph.getNodes()[target])
            : schedule::ComputeFragmentAttr{};
    if (fragment)
      entryOrder.try_emplace(fragment.getFunction().getAttr(),
                             static_cast<uint32_t>(order));
  }

  DenseMap<StringAttr, SmallVector<sim::SimSpawnOp>> spawnsByCallee;
  design.walk([&](sim::SimSpawnOp spawn) {
    spawnsByCallee[spawn.getCalleeAttr().getAttr()].push_back(spawn);
  });

  uint64_t removedPolls = 0;
  uint64_t convertedNBAs = 0;
  uint64_t sharedConditions = 0;
  uint64_t promotedStores = 0;
  std::unique_ptr<PrivateStaticAccessIndex> fusionAccessIndex;
  SmallVector<sim::SimFuncOp> newKernels;
  llvm::StringMap<uint64_t> fusionRejections;
  CombinationalFusionAnalysis combinational(
      design, provenance, &symbols,
      analysis::ActivationMemoryAnalysis::DependencyMode::ReachingValues,
      CombinationalFusionAnalysis::ObservationContext::ConvexActivation);
  FusionInputIndex inputIndex(design, graph, provenance, foreignControl);
  ConvexActivationGraph contractions(design, graph, &combinational);
  for (Attribute attribute : fusions) {
    auto fusion = dyn_cast<schedule::ComputeFusionAttr>(attribute);
    if (!fusion)
      continue;
    bool primitiveContinuous =
        isPrimitiveContinuousFusion(symbols, fusion, graph);
    FailureOr<sim::SimFuncOp> fused = failure();
    if (!fusion.getInterleaved())
      fused = materializeFusion(
          design, symbols, codeUnits, inputIndex, fusion, graph, provenance,
          scheduleOrder, resumeTargets, entryOrder, spawnsByCallee,
          cloneEvaluators, removedPolls, convertedNBAs, sharedConditions,
          promotedStores, fusionAccessIndex, fusionRejections);
    // The model-wide eval coordinator already owns a fine dirty bit for each
    // ordinary activation, so keep its general straight-line region fusion in
    // the actor scheduler.  A primitive-only cohort is different: replacing
    // a bounded cohort of independent coroutines and eval bodies with one
    // exact union-wait kernel bounds native code growth. Its
    // typed source owners preserve the original fine identities for eval
    // handoff.
    if (failed(fused) &&
        (!evalScheduler || primitiveContinuous || fusion.getInterleaved())) {
      fused = materializeStraightLineKernel(
          design, symbols, codeUnits, inputIndex, fusion, graph, provenance,
          observers, combinational, contractions, firstResumeTargets,
          spawnsByCallee,
          [&](sim::SimFuncOp kernel) {
            return runPipeline(kernelSimplification, kernel);
          },
          fusionRejections, cloneEvaluators && vpi.requiresPublicationGuards());
      // This path can also outline shared member helpers. Rebuild lazily if a
      // later clocked cohort needs storage proofs; do not retain erased owners
      // or overlook accessors introduced by a different transformation.
      if (succeeded(fused)) {
        fusionAccessIndex.reset();
        newKernels.push_back(*fused);
      }
    }
    changed |= succeeded(fused);
    if (succeeded(fused)) {
      SmallVector<StringAttr> members;
      for (int64_t member : fusion.getFragments().asArrayRef())
        members.push_back(
            cast<schedule::ComputeFragmentAttr>(graph.getNodes()[member])
                .getFunction()
                .getAttr());
      contractions.contract(members);
      ++materializedFusions;
    } else
      ++rejectedFusions;
  }
  // Kernel load forwarding and removal of the original actors can establish
  // new exclusive storage ownership. Recompute that proof before cloning the
  // evaluator; counting its fallback clone as another accessor hides it.
  if (prepareTier1Promotion && !newKernels.empty()) {
    PrivateStaticAccessIndex accessIndex(design);
    for (sim::SimFuncOp kernel : newKernels) {
      preparedPrivateStores += promotePrivateStaticTemporaries(
          kernel, accessIndex, prepareDormantTier1);
      accessIndex.refresh(kernel);
    }
  }
  // Report why planned cohorts failed to materialize, ordered by frequency.
  if (native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>())) {
    SmallVector<StringRef> ordered;
    for (const auto &entry : fusionRejections)
      ordered.push_back(entry.first());
    llvm::sort(ordered, [&](StringRef lhs, StringRef rhs) {
      return std::make_pair(fusionRejections.lookup(rhs), rhs) <
             std::make_pair(fusionRejections.lookup(lhs), lhs);
    });
    for (StringRef reason : ordered)
      llvm::errs() << "talos fusion rejection: count="
                   << fusionRejections.lookup(reason) << " reason=" << reason
                   << '\n';
  }
  // Materialize every eligible eval actor body so generated dispatch does
  // not fall back to per-activation coroutine scheduling.
  if (cloneEvaluators) {
    SmallVector<sim::SimFuncOp> actors;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      actors.push_back(function);
    SmallVector<HandoffRequest> handoffRequests;
    for (sim::SimFuncOp function : actors) {
      // Eligibility is entirely structural. Symbol spelling is an identity
      // and debugging concern; generated bodies must not depend on the
      // frontend's current `unit_N` naming convention.
      if (failed(materializeStandaloneEvalBody(
              design, symbols, codeUnits, function, controlTargets,
              foreignControl, guardedReadControls,
              handoffBodies ? &handoffRequests : nullptr))) {
        if (prepareDormantTier1)
          finalizeDormantTier1Stores(design);
        signalPassFailure();
        return;
      }
    }
    materializeHandoffRequests(design, symbols, codeUnits, handoffRequests,
                               controlTargets, foreignControl,
                               guardedReadControls);
  }
  if (prepareDormantTier1)
    finalizeDormantTier1Stores(design);
  eliminatedTerminationPolls += removedPolls;
  ifConvertedNBAs += convertedNBAs;
  sharedStableConditions += sharedConditions;
  promotedPrivateStores += promotedStores + preparedPrivateStores;
  ::talos::schedule::remove<schedule::metadata::staticBodyFusion>(design);
}

} // namespace
} // namespace talos
