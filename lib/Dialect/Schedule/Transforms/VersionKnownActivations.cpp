//===- VersionKnownActivations.cpp - Guarded activation copies ===//
//
// Clones single-entry activation segments for value-plane specialization.
// Entry checks cover root unknown summaries, required private slots, and
// live-ins known only in the copy. A failed check runs the original segment.
// Reads outside that proof are checked where they load; on X/Z execution
// continues after the same read in the original body, without replaying
// effects.
//
// LocalUnknownAnalysis proves which accesses can omit unknown planes and which
// must retain steady-pattern X values. Known stores require zero unknown bits
// at the destination as well as a known value.
//
// Original blocks retain their positions because compute-graph fragments name
// them by ordinal. Split blocks and copies are appended to the body.
//
//===----------------------------------------------------------------------===//

#include "../../../Conversion/SimulationToSchedule/NativePipeline.h"
#include "../../Simulation/SimulationVerifiers.h"
#include "KnownCasts.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/KnownVersioningAnalysis.h"
#include "talos/Analysis/LocalUnknownAnalysis.h"
#include "talos/Analysis/StateDomainAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Analysis/CFGLoopInfo.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/Support/GenericIteratedDominanceFrontier.h"

using namespace mlir;
namespace talos {
#define GEN_PASS_DEF_VERSIONKNOWNACTIVATIONSPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"

namespace {
using analysis::LocalUnknownAnalysis;

/// Operations per segment of a large clocked kernel. The segment's
/// profitability test still rejects a run whose savings do not pay for its
/// check.
constexpr uint64_t largeSegmentOperations = 128;

/// Segment size for a fused kernel above the module's native inline budget.
uint64_t largeKernelSegmentSize(sim::SimFuncOp function) {
  bool clocked =
      schedule::hasEvalRoles(function, schedule::EvalRole::ClockedKernel);
  if (!clocked &&
      !(schedule::has<schedule::Field::EvalFusionGroup>(function) &&
        schedule::has<schedule::Field::EvalInductiveTwoState>(function)))
    return 0;
  uint64_t budget =
      schedule::getMaxInlineOperations(function->getParentOfType<ModuleOp>());
  uint64_t operations = 0;
  if (!function
           .walk([&](Operation *) {
             return ++operations < budget ? WalkResult::advance()
                                          : WalkResult::interrupt();
           })
           .wasInterrupted())
    return 0;
  // A clocked segment stages independent updates. Combinational statements
  // forward values between many owners, so use larger cuts to amortize
  // their live-in checks.
  return clocked ? largeSegmentOperations : budget;
}

/// Bound local copies in a large kernel to half of its segments, keeping the
/// greatest residual savings. With an operation budget, also bound the cloned
/// operations and prefer the greatest savings per copied operation. The other
/// segments use the original body.
void limitLargeKernelCopies(ArrayRef<LocalUnknownAnalysis::Segment> segments,
                            SmallVectorImpl<bool> &admitted,
                            const LocalUnknownAnalysis::Segmentation &partition,
                            std::optional<uint64_t> budget) {
  SmallVector<uint64_t> sizes(segments.size());
  for (const auto &entry : partition.segments)
    ++sizes[entry.second];
  SmallVector<unsigned> candidates;
  for (unsigned index = 0; index != segments.size(); ++index)
    if (admitted[index])
      candidates.push_back(index);
  llvm::stable_sort(candidates, [&](unsigned lhs, unsigned rhs) {
    if (!budget)
      return segments[lhs].benefit > segments[rhs].benefit;
    return double(segments[lhs].benefit) / sizes[lhs] >
           double(segments[rhs].benefit) / sizes[rhs];
  });
  unsigned remaining = segments.size() / 2;
  for (unsigned i : candidates) {
    if (remaining && (!budget || sizes[i] <= *budget)) {
      --remaining;
      if (budget)
        *budget -= sizes[i];
    } else {
      admitted[i] = false;
    }
  }
}

// The copy is the expected path once reset has cleared X/Z.
constexpr int32_t likelyWeight = (1 << 20) - 1;
constexpr int32_t unlikelyWeight = 1;

/// Read-only design facts shared by the function workers.
struct DesignInputs {
  DesignInputs(sim::SimDesignOp design, bool variants)
      : handles(design),
        topology(analysis::getIsolatedWireDriverTopology(design)),
        callees(LocalUnknownAnalysis::summarize(design, handles)) {
    for (auto storage :
         design.getBody().front().getOps<sim::SimStorageDeclOp>()) {
      storageTypes[storage.getId()] = storage.getType();
      if (auto ranges = sim::get<sim::metadata::SteadyUnknown>(storage))
        steadyUnknown[storage.getId()] = ranges;
    }
    for (auto net : design.getBody().front().getOps<sim::SimNetDeclOp>())
      netTypes[net.getId()] = net.getType();
    // A guarded two-state variant already loads only the value planes of
    // its inductively two-state reads; those need no check.
    if (variants &&
        llvm::any_of(
            design.getBody().front().getOps<sim::SimFuncOp>(),
            [](sim::SimFuncOp function) {
              return schedule::has<schedule::Field::EvalInductiveTwoState>(
                  function);
            })) {
      auto proofs = StateDomainAnalysis::computeForSpecialization(design);
      if (succeeded(proofs))
        domains.emplace(std::move(*proofs));
    }
  }
  /// Whether the variant `function` proves `read` known.
  bool provesKnown(sim::SimFuncOp function,
                   const analysis::HandleDataflowResult &handles,
                   Operation *read) const {
    if (!domains ||
        !schedule::has<schedule::Field::EvalInductiveTwoState>(function))
      return false;
    const StateDomainAnalysis &guarded =
        schedule::has<schedule::Field::EvalConditionallyTwoState>(function)
            ? domains->second
            : domains->first;
    Value reference = read->getOperand(0);
    auto fact = handles.facts.find(reference);
    if (fact == handles.facts.end() || !fact->second.descriptor ||
        !fact->second.width)
      return false;
    // Match packed lowering: a bounded, unclipped dynamic read already
    // loads only its value plane under the outer certificate. An invalid
    // selection can still synthesize X and must retain its fallback.
    if (fact->second.dynamic) {
      auto proof = handles.certificates.find(reference);
      if (proof == handles.certificates.end() || !proof->second.inBounds ||
          proof->second.clipped)
        return false;
    }
    return guarded.isTwoStateWithInductiveRoots(read->getResult(0)) &&
           guarded.isInductivelyTwoState(fact->second.resource,
                                         *fact->second.descriptor);
  }
  /// Packed lowering already omits this store's unknown-plane work under
  /// the outer certificate. Match its valid-selection and root/value proof
  /// rather than crediting the same saving to another activation copy.
  bool provesKnownStore(sim::SimFuncOp function,
                        const analysis::HandleDataflowResult &handles,
                        Operation *store) const {
    if (!domains ||
        !schedule::has<schedule::Field::EvalInductiveTwoState>(function))
      return false;
    const StateDomainAnalysis &guarded =
        schedule::has<schedule::Field::EvalConditionallyTwoState>(function)
            ? domains->second
            : domains->first;
    Value reference, value;
    if (auto ref = dyn_cast<sim::SimRefStoreOp>(store)) {
      reference = ref.getReference();
      value = ref.getValue();
    } else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(store)) {
      reference = drive.getDriver();
      value = drive.getValue();
    } else {
      return false;
    }
    auto fact = handles.facts.find(reference);
    if (fact == handles.facts.end() || !fact->second.descriptor ||
        !fact->second.width)
      return false;
    if (fact->second.dynamic) {
      auto proof = handles.certificates.find(reference);
      if (proof == handles.certificates.end() || !proof->second.inBounds ||
          proof->second.clipped)
        return false;
    }
    return guarded.isTwoStateWithInductiveRoots(value) &&
           guarded.isInductivelyTwoState(fact->second.resource,
                                         *fact->second.descriptor);
  }
  /// Whether bits [low, high) of root `descriptor` include bits of its
  /// steady pattern.
  bool staysUnknown(uint64_t descriptor, uint64_t low, uint64_t high) const {
    auto ranges = steadyUnknown.lookup(descriptor);
    if (!ranges)
      return false;
    for (size_t index = 0; index + 1 < size_t(ranges.size()); index += 2)
      if (uint64_t(ranges[index]) < high &&
          low < uint64_t(ranges[index] + ranges[index + 1]))
        return true;
    return false;
  }
  analysis::HandleDataflowAnalysis handles;
  std::shared_ptr<const analysis::IsolatedWireDriverTopology> topology;
  LocalUnknownAnalysis::CalleeSummaries callees;
  DenseMap<uint64_t, Type> storageTypes, netTypes;
  DenseMap<uint64_t, DenseI64ArrayAttr> steadyUnknown;
  std::optional<std::pair<StateDomainAnalysis, StateDomainAnalysis>> domains;
};

/// The segments of a body. `begins[k]` is segment k's first operation; a
/// segment ends where the next begins.
struct Segments {
  LocalUnknownAnalysis::Segmentation segmentation;
  SmallVector<Operation *> begins;
};

unsigned countOperations(Operation *op) {
  unsigned count = 0;
  op->walk([&](Operation *) { ++count; });
  return count;
}

/// Cut the body along its chain of post-dominators: every path from the
/// entry passes each chain block in turn, so an operation of a chain block
/// outside every loop starts a segment entered only there. A segment closes
/// at the first such cut after `targetSize` operations; zero keeps one
/// segment.
Segments cut(sim::SimFuncOp function, uint64_t targetSize) {
  Region &body = function.getBody();
  Block *entry = &body.front();
  Segments result;
  auto &segments = result.segmentation.segments;
  auto assign = [&](Operation *op, unsigned segment) {
    op->walk([&](Operation *nested) { segments[nested] = segment; });
  };
  result.begins.push_back(&entry->front());

  SmallVector<Block *> chain{entry};
  DenseMap<Block *, SmallVector<Block *>> owned;
  std::unique_ptr<DominanceInfo> dominance;
  std::unique_ptr<CFGLoopInfo> loops;
  if (!body.hasOneBlock()) {
    dominance = std::make_unique<DominanceInfo>(function);
    PostDominanceInfo postDominance(function);
    loops = std::make_unique<CFGLoopInfo>(dominance->getDomTree(&body));
    for (Block *block = entry;;) {
      auto *node = postDominance.getNode(block);
      auto *parent = node ? node->getIDom() : nullptr;
      Block *next = parent ? parent->getBlock() : nullptr;
      if (!next || !dominance->dominates(block, next))
        break;
      chain.push_back(next);
      block = next;
    }
    // Every other block belongs to the nearest chain block dominating it.
    llvm::SmallPtrSet<Block *, 16> inChain(chain.begin(), chain.end());
    for (Block &block : body) {
      if (inChain.contains(&block))
        continue;
      auto *node = dominance->getNode(&block);
      while (node && !inChain.contains(node->getBlock()))
        node = node->getIDom();
      if (node)
        owned[node->getBlock()].push_back(&block);
    }
  }

  unsigned segment = 0;
  uint64_t size = 0;
  for (Block *block : chain) {
    bool inLoop = loops && loops->getLoopFor(block);
    for (Operation &op : *block) {
      if (targetSize && size >= targetSize && !inLoop &&
          &op != &entry->front() && !op.hasTrait<OpTrait::IsTerminator>()) {
        ++segment;
        size = 0;
        result.begins.push_back(&op);
        result.segmentation.begins.insert(&op);
      }
      assign(&op, segment);
      size += countOperations(&op);
    }
    for (Block *other : owned.lookup(block))
      for (Operation &op : *other) {
        assign(&op, segment);
        size += countOperations(&op);
      }
  }
  // Blocks the dominator tree does not reach never execute.
  for (Block &block : body)
    for (Operation &op : block)
      if (!segments.contains(&op))
        assign(&op, 0);
  result.segmentation.count = segment + 1;
  return result;
}

/// Whether a block argument may merge values of `type`: neither a reference,
/// whose provenance must stay a static chain of views, nor a managed-heap
/// word.
bool isMergeable(Type type) {
  if (sim::isSimulationHandleType(type))
    return false;
  SmallVector<sim::ManagedHandleSlot> slots;
  return sim::getManagedHandleSlots(type, slots) && slots.empty();
}

/// Whether `sim::materializeDefaultValue` supports `type`.
bool hasDefaultValue(Type type) {
  return sim::isAggregateType(type) ||
         isa<IntegerType, FloatType, sim::LogicType, sim::TimeType>(type);
}

/// Versions the profitable segments of one body, in program order.
class Versioner {
public:
  Versioner(sim::SimFuncOp function, const LocalUnknownAnalysis &analysis,
            const DesignInputs &inputs)
      : function(function), analysis(analysis), inputs(inputs),
        builder(function.getContext()), dominance(function) {}

  /// Version the segment from `begin` up to, excluding, `end` (null: the end
  /// of the body). Leaves the IR unchanged and fails when a value the copy
  /// must hand to the original cannot reach it.
  bool version(Operation *begin, Operation *end,
               const LocalUnknownAnalysis::Segment &segment) {
    SmallVector<Operation *> checked;
    llvm::SetVector<sim::SimRefAllocOp> hoisted;
    if (!prepare(begin, end, segment, checked, hoisted))
      return false;
    for (sim::SimRefAllocOp allocation : hoisted) {
      Operation *store = hoist(allocation);
      if (allocation == begin)
        begin = store;
    }
    Location loc = begin->getLoc();
    Block *head = begin->getBlock();
    Block *entry = splitBefore(begin);
    builder.setInsertionPointToEnd(head);
    auto enter = cf::BranchOp::create(builder, loc, entry);
    Block *exit = nullptr;
    if (end) {
      exit = end->getBlock();
      if (&exit->front() != end) {
        Block *last = exit;
        exit = splitBefore(end);
        builder.setInsertionPointToEnd(last);
        cf::BranchOp::create(builder, loc, exit);
      }
    }
    llvm::SetVector<Block *> blocks = collectBlocks(entry, exit);
    // Live-outs need a merge point entered only from the two copies.
    if (exit && llvm::any_of(exit->getPredecessors(), [&](Block *pred) {
          return !blocks.contains(pred);
        }))
      exit = dedicatedExit(exit, blocks.getArrayRef());

    // The check: the gated roots, then the slots and live-ins only the copy
    // treats as known.
    builder.setInsertionPoint(enter);
    Value known;
    auto conjoin = [&](Value next) {
      known = known
                  ? arith::AndIOp::create(builder, loc, known, next).getResult()
                  : next;
    };
    Value activation = function.getBody().front().getArgument(0);
    SmallVector<Value> liveIns = checkedLiveIns(blocks.getArrayRef(), segment);
    if (!segment.gate.empty()) {
      SmallVector<Value> references;
      for (uint64_t root : segment.gate)
        references.push_back(sim::SimContextStorageOp::create(
            builder, loc,
            sim::RefType::get(function.getContext(),
                              inputs.storageTypes.lookup(root)),
            activation, root));
      Value roots = schedule::NativeKnownRootsOp::create(
          builder, loc, builder.getI1Type(), references);
      if (segment.netGate.empty() && segment.slotChecks.empty() &&
          liveIns.empty()) {
        conjoin(roots);
      } else {
        // Branch on the root summary alone, then test the rest. A test that
        // only feeds the branch right after it lowers as branches: each of
        // its cached, backed-off and refreshed answers goes straight to the
        // rest or to the four-state body, while a conjunction would keep a
        // merged flag live across the other probes. A failed summary skips
        // them: either way the four-state body runs (IEEE 1800-2023 6.3.1).
        Block *rest = builder.createBlock(entry);
        builder.setInsertionPoint(enter);
        auto branch = cf::CondBranchOp::create(
            builder, loc, roots, rest, ValueRange(), entry, ValueRange());
        branch.setBranchWeights(
            ArrayRef<int32_t>{likelyWeight, unlikelyWeight});
        enter->moveBefore(rest, rest->end());
        builder.setInsertionPoint(enter);
      }
    }
    // Read only the demanded net ranges still coming from entry state.
    // These probes read entry state each time this activation's check runs:
    // unlike cached root summaries they need no invalidation protocol. They
    // read no value plane after lowering and cannot turn an undriven Z hole
    // into zero (IEEE 1800-2023 6.3.1, 6.7.1). The copy retains X-producing
    // effects.
    for (const auto &range : segment.netGate) {
      Value net = sim::SimContextNetOp::create(
          builder, loc,
          sim::NetType::get(function.getContext(),
                            inputs.netTypes.lookup(range.descriptor)),
          activation, range.descriptor);
      uint64_t end = range.low + range.width;
      for (uint64_t low = range.low; low < end;) {
        uint64_t width = std::min<uint64_t>(end - low, 64 - low % 64);
        Type type = sim::LogicType::get(function.getContext(), width);
        Value view = sim::SimNetExtractOp::create(
            builder, loc, sim::NetType::get(function.getContext(), type), net,
            builder.getI64IntegerAttr(low));
        Value contents = sim::SimNetReadOp::create(builder, loc, type, view);
        conjoin(schedule::NativeKnownValueOp::create(
            builder, loc, builder.getI1Type(), contents));
        low += width;
      }
    }
    for (sim::SimRefAllocOp allocation : segment.slotChecks) {
      Value slot = slotOf(allocation);
      Value contents = sim::SimRefLoadOp::create(
          builder, loc, cast<sim::RefType>(slot.getType()).getElementType(),
          slot);
      conjoin(schedule::NativeKnownValueOp::create(
          builder, loc, builder.getI1Type(), contents));
    }
    for (Value liveIn : liveIns)
      conjoin(schedule::NativeKnownValueOp::create(
          builder, loc, builder.getI1Type(), liveIn));

    // The copy uses checked live-ins through their two-state view.
    SmallVector<Value> casts;
    for (Value liveIn : liveIns)
      if (analysis::KnownVersioningAnalysis::isCastable(liveIn.getType()))
        casts.push_back(liveIn);
    Block *castBlock = nullptr;
    IRMapping mapping;
    if (!casts.empty()) {
      castBlock = new Block;
      function.getBody().push_back(castBlock);
      builder.setInsertionPointToEnd(castBlock);
      for (Value liveIn : casts)
        mapping.map(liveIn, detail::castKnown(builder, loc, liveIn));
    }
    SmallVector<Block *> copies = cloneBlocks(blocks.getArrayRef(), mapping);
    if (castBlock) {
      builder.setInsertionPointToEnd(castBlock);
      cf::BranchOp::create(builder, loc, copies.front());
    }
    builder.setInsertionPoint(enter);
    Block *copy = castBlock ? castBlock : copies.front();
    if (!known) {
      cf::BranchOp::create(builder, loc, copy);
    } else {
      auto branch = cf::CondBranchOp::create(builder, loc, known, copy,
                                             ValueRange(), entry, ValueRange());
      branch.setBranchWeights(ArrayRef<int32_t>{likelyWeight, unlikelyWeight});
    }
    enter.erase();
    markKnownAccesses(blocks.getArrayRef(), mapping);
    if (exit)
      mergeLiveOuts(blocks.getArrayRef(), copies, mapping, exit);
    if (!checked.empty())
      transfer(checked, mapping, head, entry, exit);
    transfers += checked.size();
    dominance.invalidate();
    return true;
  }

  /// Checked reads versioned so far, and two-state views inserted.
  unsigned transfers = 0, knownCasts = 0;

private:
  /// The value an exit argument merges, for analysis queries.
  Value original(Value value) const {
    for (auto it = merged.find(value); it != merged.end();
         it = merged.find(value))
      value = it->second;
    return value;
  }

  /// The body operation holding `op`.
  Operation *anchorOf(Operation *op) {
    return function.getBody().findAncestorOpInRegion(*op);
  }
  /// The body block holding `op`'s outermost enclosing operation.
  Block *bodyBlock(Operation *op) {
    Operation *ancestor = anchorOf(op);
    return ancestor ? ancestor->getBlock() : nullptr;
  }
  Block *bodyBlock(Value value) {
    if (auto argument = dyn_cast<BlockArgument>(value)) {
      Block *owner = argument.getOwner();
      return owner->getParent() == &function.getBody()
                 ? owner
                 : bodyBlock(owner->getParentOp());
    }
    return bodyBlock(value.getDefiningOp());
  }

  /// The blocks control reaches from `entry` before `exit`.
  static llvm::SetVector<Block *> collectBlocks(Block *entry, Block *exit) {
    llvm::SetVector<Block *> blocks;
    SmallVector<Block *> pending{entry};
    while (!pending.empty()) {
      Block *block = pending.pop_back_val();
      if (block == exit || !blocks.insert(block))
        continue;
      llvm::append_range(pending, block->getSuccessors());
    }
    return blocks;
  }

  /// Whether `allocation` can move to the entry block, leaving a store of
  /// its initializer: it runs at most once per activation, so one lifetime
  /// serves both copies.
  bool isHoistable(sim::SimRefAllocOp allocation) {
    Block *block = allocation->getBlock();
    return block->getParent() == &function.getBody() &&
           hasDefaultValue(allocation.getType().getElementType()) &&
           llvm::none_of(block->getPredecessors(), [&](Block *predecessor) {
             return block->isReachable(predecessor);
           });
  }

  /// The reference to `allocation`'s storage, which may have moved to the
  /// entry block.
  Value slotOf(sim::SimRefAllocOp allocation) const {
    auto found = hoistedSlots.find(allocation);
    return found != hoistedSlots.end() ? found->second : allocation.getResult();
  }

  /// Move `allocation` to the entry block; returns the store of its
  /// initializer that takes its place.
  Operation *hoist(sim::SimRefAllocOp allocation) {
    Location loc = allocation.getLoc();
    OpBuilder entry = OpBuilder::atBlockBegin(&function.getBody().front());
    auto hoisted = sim::SimRefAllocOp::create(
        entry, loc, allocation.getType(),
        sim::materializeDefaultValue(entry, loc,
                                     allocation.getType().getElementType()));
    OpBuilder here(allocation);
    auto store = sim::SimRefStoreOp::create(
        here, loc, allocation.getInitialValue(), hoisted);
    allocation.replaceAllUsesWith(hoisted.getResult());
    hoistedSlots[allocation] = hoisted.getResult();
    allocation.erase();
    return store;
  }

  /// Decide whether the segment from `begin` to `end` can be versioned, and
  /// collect its checked reads and the allocations that must move to the
  /// entry. Every reference the segment defines and later code uses needs a
  /// pure producer chain from values defined before the segment; at each
  /// checked read, every value defined before and used after it must reach
  /// the original body from the copy: plain values merge at block
  /// arguments, references are recomputed from pure views.
  bool prepare(Operation *begin, Operation *end,
               const LocalUnknownAnalysis::Segment &segment,
               SmallVectorImpl<Operation *> &checked,
               llvm::SetVector<sim::SimRefAllocOp> &hoisted) {
    // The entry check loads each tested slot before the segment.
    if (!llvm::all_of(segment.slotChecks, [&](sim::SimRefAllocOp slot) {
          return dominance.properlyDominates(slotOf(slot), begin);
        }))
      return false;
    llvm::SmallPtrSet<Operation *, 32> inSegment;
    llvm::SmallPtrSet<Block *, 16> segmentBlocks;
    SmallVector<Operation *> order;
    llvm::SmallPtrSet<Block *, 16> visited{begin->getBlock()};
    SmallVector<Operation *> pending{begin};
    while (!pending.empty()) {
      Operation *first = pending.pop_back_val();
      Block *block = first->getBlock();
      // The head block keeps its arguments.
      if (first == &block->front() && first != begin && first != end)
        segmentBlocks.insert(block);
      bool stopped = false;
      for (Operation *op = first; op; op = op->getNextNode()) {
        if (op == end) {
          stopped = true;
          break;
        }
        inSegment.insert(op);
        order.push_back(op);
        if (analysis.getKind(op) == LocalUnknownAnalysis::ReadKind::Checked)
          checked.push_back(op);
      }
      if (stopped)
        continue;
      for (Block *successor : block->getSuccessors())
        if (visited.insert(successor).second && !successor->empty())
          pending.push_back(&successor->front());
    }
    auto definedInside = [&](Value value) {
      if (Operation *producer = value.getDefiningOp())
        return inSegment.contains(producer);
      Block *owner = cast<BlockArgument>(value).getOwner();
      return owner->getParent() == &function.getBody() &&
             segmentBlocks.contains(owner);
    };
    // `outside`: recompute from values defined before the segment only.
    std::function<bool(Value, bool)> recomputable = [&](Value value,
                                                        bool outside) -> bool {
      if (!definedInside(value))
        return true;
      if (!sim::isSimulationHandleType(value.getType()))
        return !outside && isMergeable(value.getType());
      Operation *producer = value.getDefiningOp();
      if (!producer)
        return false;
      if (auto allocation = dyn_cast<sim::SimRefAllocOp>(producer)) {
        if (!isHoistable(allocation))
          return false;
        hoisted.insert(allocation);
        return true;
      }
      if (producer->getNumRegions() || !isPure(producer))
        return false;
      return llvm::all_of(producer->getOperands(), [&](Value operand) {
        return recomputable(operand, outside);
      });
    };
    for (Operation *op : order)
      for (Value result : op->getResults())
        if (sim::isSimulationHandleType(result.getType()) &&
            llvm::any_of(result.getUsers(),
                         [&](Operation *user) {
                           Operation *ancestor = anchorOf(user);
                           return !ancestor || !inSegment.contains(ancestor);
                         }) &&
            !recomputable(result, /*outside=*/true))
          return false;
    if (checked.empty())
      return true;

    // The blocks each checked read reaches after it.
    SmallVector<llvm::SmallPtrSet<Block *, 16>> after(checked.size());
    for (auto [index, read] : llvm::enumerate(checked)) {
      SmallVector<Block *> worklist(read->getBlock()->getSuccessors());
      while (!worklist.empty()) {
        Block *block = worklist.pop_back_val();
        if (segmentBlocks.contains(block) || block == read->getBlock())
          if (after[index].insert(block).second)
            llvm::append_range(worklist, block->getSuccessors());
      }
    }
    auto crosses = [&](Value value) {
      for (auto [index, read] : llvm::enumerate(checked)) {
        if (!dominance.properlyDominates(value, read))
          continue;
        for (Operation *user : value.getUsers()) {
          Operation *ancestor = anchorOf(user);
          if (!ancestor || !inSegment.contains(ancestor) ||
              after[index].contains(ancestor->getBlock()) ||
              (ancestor->getBlock() == read->getBlock() &&
               read->isBeforeInBlock(ancestor)))
            return true;
        }
      }
      return false;
    };
    auto reaches = [&](Value value) {
      return isMergeable(value.getType()) || !crosses(value) ||
             recomputable(value, /*outside=*/false);
    };
    for (Block *block : segmentBlocks)
      if (!llvm::all_of(block->getArguments(), reaches))
        return false;
    for (Operation *op : order)
      if (!llvm::all_of(op->getResults(), reaches))
        return false;
    return true;
  }

  /// The values the segment uses but does not define that only the copy
  /// proves known (LocalUnknownAnalysis::Segment::liveIns): the check must
  /// test them.
  SmallVector<Value>
  checkedLiveIns(ArrayRef<Block *> blocks,
                 const LocalUnknownAnalysis::Segment &segment) {
    llvm::SmallPtrSet<Block *, 16> inSegment(blocks.begin(), blocks.end());
    llvm::SetVector<Value> liveIns;
    for (Block *block : blocks)
      block->walk([&](Operation *op) {
        for (Value operand : op->getOperands()) {
          Block *owner = bodyBlock(operand);
          if (owner && !inSegment.contains(owner) &&
              segment.liveIns.contains(original(operand)))
            liveIns.insert(operand);
        }
      });
    return liveIns.takeVector();
  }

  /// Gated reads in the copy load only their value planes, whose unknown
  /// plane is then a constant zero for every later operation; known stores
  /// write only theirs. A value the analysis proves known although its
  /// operands may hold X/Z elsewhere in their bits (a field of a partially
  /// assigned aggregate, a bit of a private slot) takes its two-state view,
  /// so later operations see a zero plane as well.
  void markKnownAccesses(ArrayRef<Block *> blocks, IRMapping &mapping) {
    UnitAttr unit = UnitAttr::get(function.getContext());
    SmallVector<Operation *> casts;
    for (Block *block : blocks)
      block->walk([&](Operation *op) {
        if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op) &&
            analysis.isGated(op)) {
          schedule::set<schedule::Field::NativeKnownRead>(mapping.lookup(op),
                                                          unit);
          // Make the guard's scalar fact visible to typed canonicalization,
          // rather than expanding its arithmetic into two planes first. A
          // steady X pattern is not known, and wide memory-backed values
          // must retain their representation (IEEE 1800-2023 6.3.1/6.11.2).
          Value result = op->getResult(0);
          auto width = sim::getPackedWidth(result.getType());
          if (width && *width <= 64 && analysis.isKnownInCopy(result) &&
              analysis::KnownVersioningAnalysis::isCastable(result.getType()))
            casts.push_back(op);
          return;
        }
        if (analysis.isKnownStore(op)) {
          schedule::set<schedule::Field::NativeKnownStore>(mapping.lookup(op),
                                                           unit);
          return;
        }
        if (op->getNumResults() != 1 || op->getNumRegions() != 0)
          return;
        Value result = op->getResult(0);
        if (!hasUnknownPlane(result.getType()) ||
            !analysis.isKnownInCopy(result) ||
            !analysis::KnownVersioningAnalysis::isCastable(result.getType()))
          return;
        bool fromUnknown =
            isa<sim::SimRefLoadOp>(op)
                ? analysis.getKind(op) == LocalUnknownAnalysis::ReadKind::Local
                : llvm::any_of(op->getOperands(), [&](Value operand) {
                    return hasUnknownPlane(operand.getType()) &&
                           !analysis.isKnownInCopy(operand);
                  });
        if (fromUnknown)
          casts.push_back(op);
      });
    knownCasts += casts.size();
    for (Operation *op : casts) {
      Operation *copy = mapping.lookup(op);
      Value result = copy->getResult(0);
      builder.setInsertionPointAfter(copy);
      Value cast = detail::castKnown(builder, copy->getLoc(), result);
      Operation *first = cast.getDefiningOp();
      while (first->getOperand(0) != result)
        first = first->getOperand(0).getDefiningOp();
      result.replaceAllUsesExcept(cast, first);
    }
  }

  /// The copy tests each checked read where it loads. On X/Z it continues
  /// in the original body right after the same read: both copies perform
  /// the same effects with the same values up to there (LocalUnknownAnalysis),
  /// so the activation runs every operation once, in order (IEEE 1800-2023
  /// 4.3). Later copy operations use the read's two-state view.
  ///
  ///   copy:  %v = load; %ok = known.value %v; cond_br %ok, ^more, ^leave
  ///   ^leave: br ^rest(...)       original: %v = load; br ^rest(...)
  ///
  /// Values the original defines before such a read and uses after it gain
  /// the copy's counterparts as second definitions. References are
  /// recomputed where they are used; other values merge at block arguments
  /// placed on the iterated dominance frontier of their definitions, as
  /// SSA construction places them.
  void transfer(ArrayRef<Operation *> checked, IRMapping &mapping, Block *head,
                Block *entry, Block *exit) {
    DenseMap<Block *, Operation *> leaves;
    for (Operation *read : checked) {
      Block *block = read->getBlock();
      Block *rest = splitBefore(read->getNextNode());
      builder.setInsertionPointToEnd(block);
      cf::BranchOp::create(builder, read->getLoc(), rest);

      Operation *copy = mapping.lookup(read);
      Value result = copy->getResult(0);
      Block *copyBlock = copy->getBlock();
      Block *more = copyBlock->splitBlock(copy->getNextNode());
      Block *leave = new Block;
      function.getBody().push_back(leave);
      builder.setInsertionPointToEnd(copyBlock);
      Value known = schedule::NativeKnownValueOp::create(
          builder, copy->getLoc(), builder.getI1Type(), result);
      auto branch =
          cf::CondBranchOp::create(builder, copy->getLoc(), known, more,
                                   ValueRange(), leave, ValueRange());
      branch.setBranchWeights(ArrayRef<int32_t>{likelyWeight, unlikelyWeight});
      builder.setInsertionPointToEnd(leave);
      cf::BranchOp::create(builder, copy->getLoc(), rest);
      builder.setInsertionPointToStart(more);
      Value cast = detail::castKnown(builder, copy->getLoc(), result);
      // The cast's first operation is the only other use that keeps it.
      SmallPtrSet<Operation *, 4> keep{known.getDefiningOp(), &more->front()};
      result.replaceAllUsesExcept(cast, keep);
      leaves[leave] = read;
    }

    dominance.invalidate();
    llvm::SetVector<Block *> original = collectBlocks(entry, exit);
    auto badUses = [&](Value value, auto &&each) {
      for (OpOperand &use : llvm::make_early_inc_range(value.getUses()))
        if (Operation *anchor = anchorOf(use.getOwner());
            anchor && !dominance.properlyDominates(value, anchor))
          each(use, anchor);
    };
    auto forEachValue = [&](auto &&each) {
      for (Block *block : original) {
        for (BlockArgument argument : block->getArguments())
          each(argument);
        for (Operation &op : *block)
          for (Value result : op.getResults())
            each(result);
      }
    };

    // Recompute references where their definition no longer dominates.
    SmallVector<std::pair<OpOperand *, Operation *>> references;
    forEachValue([&](Value value) {
      if (sim::isSimulationHandleType(value.getType()))
        badUses(value, [&](OpOperand &use, Operation *anchor) {
          references.push_back({&use, anchor});
        });
    });
    DenseMap<Operation *, IRMapping> recomputed;
    for (auto [use, anchor] : references) {
      OpBuilder at(anchor);
      use->set(recompute(
          at, use->get(),
          [&, &anchor = anchor](Value handle) {
            return !dominance.properlyDominates(handle, anchor);
          },
          recomputed[anchor]));
    }

    // Merge the other values.
    SmallVector<Value> values;
    DenseMap<Value, unsigned> indices;
    DenseMap<Operation *, SmallVector<std::pair<OpOperand *, unsigned>, 1>>
        uses;
    forEachValue([&](Value value) {
      if (!isMergeable(value.getType()))
        return;
      badUses(value, [&](OpOperand &use, Operation *anchor) {
        auto [it, inserted] = indices.try_emplace(value, values.size());
        if (inserted)
          values.push_back(value);
        uses[anchor].push_back({&use, it->second});
      });
    });
    if (values.empty())
      return;
    Region &body = function.getBody();
    auto &tree = dominance.getDomTree(&body);
    DenseMap<Block *, SmallVector<unsigned, 4>> merges, defined;
    for (auto [index, value] : llvm::enumerate(values)) {
      llvm::SmallPtrSet<Block *, 16> definitions{bodyBlock(value)};
      if (Value counterpart = mapping.lookupOrNull(value))
        for (auto [leave, read] : leaves)
          if (dominance.properlyDominates(counterpart,
                                          leave->getTerminator())) {
            definitions.insert(leave);
            defined[leave].push_back(index);
          }
      // A use the definition no longer dominates lies after a transfer;
      // each path to it passes the definition or one of those transfers.
      llvm::SmallPtrSet<Block *, 16> liveIn;
      SmallVector<Block *> worklist;
      badUses(value, [&](OpOperand &, Operation *anchor) {
        worklist.push_back(anchor->getBlock());
      });
      while (!worklist.empty()) {
        Block *block = worklist.pop_back_val();
        if (!liveIn.insert(block).second)
          continue;
        for (Block *predecessor : block->getPredecessors())
          if (!definitions.contains(predecessor) &&
              (original.contains(predecessor) || leaves.count(predecessor)))
            worklist.push_back(predecessor);
      }
      llvm::IDFCalculatorBase<Block, false> frontier(tree);
      frontier.setLiveInBlocks(liveIn);
      frontier.setDefiningBlocks(definitions);
      SmallVector<Block *> blocks;
      frontier.calculate(blocks);
      for (Block *block : blocks)
        merges[block].push_back(index);
    }

    // Rename along the dominator tree from the segment's head. The exit and
    // everything it dominates use none of these values.
    auto rename = [&](Block *block, SmallVectorImpl<Value> &reaching) {
      if (auto found = merges.find(block); found != merges.end())
        for (unsigned index : found->second)
          reaching[index] = block->addArgument(values[index].getType(),
                                               values[index].getLoc());
      for (BlockArgument argument : block->getArguments())
        if (auto found = indices.find(argument); found != indices.end())
          reaching[found->second] = argument;
      if (auto found = defined.find(block); found != defined.end())
        for (unsigned index : found->second)
          reaching[index] = mapping.lookup(values[index]);
      for (Operation &op : *block) {
        if (auto found = uses.find(&op); found != uses.end())
          for (auto [use, index] : found->second)
            use->set(reaching[index]);
        for (Value result : op.getResults())
          if (auto found = indices.find(result); found != indices.end())
            reaching[found->second] = result;
      }
      auto terminator = dyn_cast<BranchOpInterface>(block->getTerminator());
      if (!terminator)
        return;
      for (BlockOperand &successor : terminator->getBlockOperands())
        if (auto found = merges.find(successor.get()); found != merges.end()) {
          SuccessorOperands operands =
              terminator.getSuccessorOperands(successor.getOperandNumber());
          for (unsigned index : found->second)
            operands.append(reaching[index] ? reaching[index] : values[index]);
        }
    };
    struct Job {
      llvm::DomTreeNodeBase<Block> *node;
      SmallVector<Value> reaching;
    };
    SmallVector<Job> stack;
    stack.push_back({tree.getNode(head), SmallVector<Value>(values.size())});
    while (!stack.empty()) {
      Job job = stack.pop_back_val();
      rename(job.node->getBlock(), job.reaching);
      for (auto *child : job.node->children())
        if (child->getBlock() != exit)
          stack.push_back({child, job.reaching});
    }
  }

  /// Recompute `handle` at the builder's insertion point, cloning the view
  /// producers of every `stale` reference it depends on; other operands keep
  /// their values. `prepare` admitted only pure producer chains.
  static Value recompute(OpBuilder &builder, Value handle,
                         function_ref<bool(Value)> stale, IRMapping &cloned) {
    if (Value existing = cloned.lookupOrNull(handle))
      return existing;
    if (!stale(handle))
      return handle;
    Operation *producer = handle.getDefiningOp();
    for (Value operand : producer->getOperands())
      if (sim::isSimulationHandleType(operand.getType()))
        cloned.map(operand, recompute(builder, operand, stale, cloned));
    Operation *copy = builder.clone(*producer, cloned);
    for (auto [from, to] :
         llvm::zip_equal(producer->getResults(), copy->getResults()))
      cloned.map(from, to);
    return cloned.lookup(handle);
  }

  /// Split `op`'s block before `op`. The tail goes to the end of the body,
  /// so every existing block keeps its position.
  Block *splitBefore(Operation *op) {
    Block *tail = op->getBlock()->splitBlock(op);
    Region &body = function.getBody();
    body.getBlocks().splice(body.end(), body.getBlocks(), tail->getIterator());
    return tail;
  }

  /// Route the segment's edges into `exit` through a block entered only from
  /// the segment.
  Block *dedicatedExit(Block *exit, ArrayRef<Block *> blocks) {
    Block *dedicated = new Block;
    function.getBody().push_back(dedicated);
    SmallVector<Value> arguments;
    for (BlockArgument argument : exit->getArguments())
      arguments.push_back(
          dedicated->addArgument(argument.getType(), argument.getLoc()));
    OpBuilder exitBuilder = OpBuilder::atBlockEnd(dedicated);
    cf::BranchOp::create(exitBuilder, exit->front().getLoc(), exit, arguments);
    for (Block *block : blocks) {
      Operation *terminator = block->getTerminator();
      for (unsigned index = 0; index < terminator->getNumSuccessors(); ++index)
        if (terminator->getSuccessor(index) == exit)
          terminator->setSuccessor(dedicated, index);
    }
    return dedicated;
  }

  /// Copy `blocks`; a value used before its definition is copied (a block
  /// listed before one that dominates it) is remapped afterwards.
  SmallVector<Block *> cloneBlocks(ArrayRef<Block *> blocks,
                                   IRMapping &mapping) {
    SmallVector<Block *> copies;
    for (Block *block : blocks) {
      Block *copy = new Block;
      function.getBody().push_back(copy);
      mapping.map(block, copy);
      for (BlockArgument argument : block->getArguments())
        mapping.map(argument,
                    copy->addArgument(argument.getType(), argument.getLoc()));
      copies.push_back(copy);
    }
    for (auto [block, copy] : llvm::zip_equal(blocks, copies)) {
      builder.setInsertionPointToEnd(copy);
      for (Operation &op : *block)
        builder.clone(op, mapping);
    }
    for (Block *copy : copies)
      copy->walk([&](Operation *op) {
        for (OpOperand &operand : op->getOpOperands())
          if (Value mapped = mapping.lookupOrNull(operand.get()))
            operand.set(mapped);
      });
    return copies;
  }

  /// Merge the values the segment defines and later code uses at its exit.
  /// References are recomputed after it instead: their provenance must stay
  /// a static chain of views for state layout, NBA planning and alias proofs.
  void mergeLiveOuts(ArrayRef<Block *> blocks, ArrayRef<Block *> copies,
                     IRMapping &mapping, Block *exit) {
    llvm::SmallPtrSet<Block *, 16> inSegment(blocks.begin(), blocks.end());
    llvm::SmallPtrSet<Block *, 16> inCopy(copies.begin(), copies.end());
    llvm::SetVector<Value> values;
    SmallVector<OpOperand *> uses;
    OpBuilder exitBuilder = OpBuilder::atBlockBegin(exit);
    IRMapping rematerialized;
    auto definedInSegment = [&](Value handle) {
      Operation *producer = handle.getDefiningOp();
      return producer && inSegment.contains(producer->getBlock());
    };
    auto collect = [&](Value value) {
      for (OpOperand &use : llvm::make_early_inc_range(value.getUses())) {
        Block *user = bodyBlock(use.getOwner());
        if (!user || inSegment.contains(user) || inCopy.contains(user))
          continue;
        if (sim::isSimulationHandleType(value.getType())) {
          use.set(
              recompute(exitBuilder, value, definedInSegment, rematerialized));
          continue;
        }
        values.insert(value);
        uses.push_back(&use);
      }
    };
    for (Block *block : blocks) {
      for (BlockArgument argument : block->getArguments())
        collect(argument);
      for (Operation &op : *block)
        for (Value result : op.getResults())
          collect(result);
    }
    if (values.empty())
      return;
    DenseMap<Value, Value> mergedValues;
    for (Value value : values) {
      Value argument = exit->addArgument(value.getType(), value.getLoc());
      mergedValues[value] = argument;
      merged[argument] = value;
    }
    // A block with several edges into `exit` is listed once per edge.
    llvm::SetVector<Block *> preds(exit->pred_begin(), exit->pred_end());
    for (Block *pred : preds) {
      auto terminator = cast<BranchOpInterface>(pred->getTerminator());
      bool fromOriginal = inSegment.contains(pred);
      for (unsigned index = 0; index < terminator->getNumSuccessors();
           ++index) {
        if (terminator->getSuccessor(index) != exit)
          continue;
        SuccessorOperands operands = terminator.getSuccessorOperands(index);
        for (Value value : values)
          operands.append(fromOriginal ? value : mapping.lookup(value));
      }
    }
    for (OpOperand *use : uses)
      use->set(mergedValues.lookup(use->get()));
  }

  sim::SimFuncOp function;
  const LocalUnknownAnalysis &analysis;
  const DesignInputs &inputs;
  OpBuilder builder;
  /// Exit arguments merging a segment's copies, mapped to the merged value.
  DenseMap<Value, Value> merged;
  /// Allocations moved to the entry block, by their original operation.
  DenseMap<Operation *, Value> hoistedSlots;
  /// Valid until the next rewrite.
  DominanceInfo dominance;
};

/// Versions one function. Each worker reads and rewrites only its own body.
/// Callee resolution shared by the function workers of one design. Workers
/// rewrite only function bodies, and only the design is a symbol table, so
/// one locked table serves every worker.
struct SharedSymbols {
  SymbolTableCollection tables;
  LockedSymbolTableCollection locked{tables};
};

class VersionKnownActivationsFunctionPass final
    : public PassWrapper<VersionKnownActivationsFunctionPass,
                         OperationPass<sim::SimFuncOp>> {
public:
  MLIR_DEFINE_EXPLICIT_INTERNAL_INLINE_TYPE_ID(
      VersionKnownActivationsFunctionPass)
  VersionKnownActivationsFunctionPass(
      std::shared_ptr<const DesignInputs> inputs,
      std::shared_ptr<SharedSymbols> symbols, uint64_t minimumBenefit,
      uint64_t segmentSize, bool variants, bool checkedReads, bool diagnostics,
      std::shared_ptr<const FrozenRewritePatternSet> valuePatterns)
      : inputs(std::move(inputs)), symbols(std::move(symbols)),
        minimumBenefit(minimumBenefit),
        segmentSize(segmentSize), variants(variants),
        checkedReads(checkedReads), diagnostics(diagnostics),
        valuePatterns(std::move(valuePatterns)) {}
  StringRef getArgument() const final {
    return "schedule-version-known-activations-function";
  }

  void runOnOperation() override {
    sim::SimFuncOp function = getOperation();
    // Repeating nonsuspending bodies only, as for region versioning. A source
    // with a two-state variant runs only while its inputs hold X/Z, and a
    // path predicate only classifies an activation. A large clocked kernel
    // fuses many independent processes, so one X/Z among all their inputs
    // would otherwise send every member to its four-state body. Runs of its
    // members choose for themselves instead (IEEE 1800-2023 6.3.1).
    uint64_t largeSegmentSize = largeKernelSegmentSize(function);
    bool large = largeSegmentSize != 0;
    if (function.isExternal() ||
        function.getEntryKind() != sim::EntryKind::Function ||
        schedule::has<schedule::Field::EvalPathKnownPredicate>(function) ||
        (schedule::has<schedule::metadata::evalTwoStateVariant>(function) &&
         !large) ||
        schedule::has<schedule::Field::NativeKnownActivation>(function) ||
        (!variants &&
         schedule::has<schedule::Field::EvalInductiveTwoState>(function)))
      return markAllAnalysesPreserved();
    Block &entry = function.getBody().front();
    // Suspension would carry a copy across activations.
    if (entry.getNumArguments() == 0 ||
        !isa<sim::ContextType>(entry.getArgument(0).getType()) ||
        function
            .walk([](Operation *op) {
              return sim::isSuspensionOp(op) ? WalkResult::interrupt()
                                             : WalkResult::advance();
            })
            .wasInterrupted())
      return markAllAnalysesPreserved();
    Segments segments = cut(function, large ? largeSegmentSize : segmentSize);
    analysis::HandleDataflowResult handles = inputs->handles.analyze(function);
    auto provenKnown = [&](Operation *read) {
      return inputs->provesKnown(function, handles, read);
    };
    auto staysUnknown = [&](uint64_t descriptor, uint64_t low, uint64_t high) {
      return inputs->staysUnknown(descriptor, low, high);
    };
    auto provenKnownStore = [&](Operation *store) {
      return inputs->provesKnownStore(function, handles, store);
    };
    LocalUnknownAnalysis analysis(
        function, handles,
        LocalUnknownAnalysis::Options{&segments.segmentation, &inputs->callees,
                                      false, provenKnown, checkedReads,
                                      staysUnknown, provenKnownStore,
                                      large ? 1u : 0u, inputs->topology.get(),
                                      &symbols->locked});
    // A large kernel's two-state variant also gets one copy of its whole body
    // under one check (below). Plan it on the untouched body too. The segment
    // plan is then applied to the original operations after that copy, so
    // only a whole-body copy that changes none of them qualifies: one with no
    // checked reads (their transfer renames later uses) and no private slot
    // to test (its allocation would be hoisted).
    std::optional<Segments> wholeSegments;
    std::optional<LocalUnknownAnalysis> wholeAnalysis;
    if (large && !checkedReads &&
        schedule::has<schedule::Field::EvalInductiveTwoState>(function)) {
      wholeSegments.emplace(cut(function, 0));
      wholeAnalysis.emplace(
          function, handles,
          LocalUnknownAnalysis::Options{&wholeSegments->segmentation,
                                        &inputs->callees, false, provenKnown,
                                        checkedReads, staysUnknown,
                                        provenKnownStore, 0u,
                                        inputs->topology.get(),
                                        &symbols->locked});
    }
    // A copy must save clearly more than its checks cost: about three
    // instructions per tested summary word, slot or live-in and two per
    // tested read. A segment's roots are numbered together, so a word covers
    // several of them.
    bool nested =
        schedule::has<schedule::Field::EvalInductiveTwoState>(function);
    auto checkCost = [&](const LocalUnknownAnalysis::Segment &segment) {
      uint64_t words = (segment.gate.size() + 7) / 8;
      uint64_t netWords = 0;
      for (const auto &range : segment.netGate)
        netWords += (range.low % 64 + range.width + 63) / 64;
      return 3 * words + 2 * segment.checks + 3 * netWords +
             3 * (segment.slotChecks.size() + segment.liveIns.size()) + 4;
    };
    auto profitable = [&](const LocalUnknownAnalysis::Segment &segment,
                          bool countUnchanged) {
      uint64_t cost = 2 * checkCost(segment);
      // A guarded variant has already removed the work covered by its
      // inductive proof. Penalize another copy for executable work that
      // earns no residual savings under the extra proof. This is a static
      // profitability heuristic, independent of function size or an arbitrary
      // segmentation threshold. Weak candidates remain available to the
      // existing smaller-region versioner.
      if (countUnchanged)
        cost += segment.unchangedWork;
      return !segment.untestable &&
             (!segment.gate.empty() || !segment.netGate.empty() ||
              segment.checks) &&
             segment.benefit >= minimumBenefit && segment.benefit > cost;
    };
    ArrayRef<LocalUnknownAnalysis::Segment> results = analysis.getSegments();
    unsigned versioned = 0;
    uint64_t benefit = 0, roots = 0;
    bool wholeVersioned = false;
    // Once its inputs are known, a large kernel's two-state variant usually
    // finds every member's inputs known together: one check then covers the
    // whole body, as one copy. Where some member's inputs hold X/Z, that check
    // fails and the original body runs, still carrying the members' own
    // segment copies, versioned next into those original operations, which
    // the whole-body copy only cloned. Each failed whole-body check costs one
    // summary scan (IEEE 1800-2023 6.3.1).
    if (wholeAnalysis && wholeAnalysis->getSegments().size() == 1 &&
        wholeAnalysis->getSegments().front().checks == 0 &&
        wholeAnalysis->getSegments().front().slotChecks.empty() &&
        profitable(wholeAnalysis->getSegments().front(), nested)) {
      Versioner outer(function, *wholeAnalysis, *inputs);
      const auto &whole = wholeAnalysis->getSegments().front();
      if (outer.version(wholeSegments->begins.front(), nullptr, whole)) {
        wholeVersioned = true;
        if (diagnostics) {
          std::string text;
          llvm::raw_string_ostream os(text);
          os << "talos known activation whole body: " << function.getSymName()
             << " benefit=" << whole.benefit
             << " gate-roots=" << whole.gate.size() << '\n';
          llvm::errs() << text;
        }
      }
    }
    // With a whole-body known path, local combinational checks execute
    // only on its fallback. Charge them for the checks they execute there
    // and cap their count, as below.
    bool fallbackSegments =
        wholeVersioned &&
        !schedule::hasEvalRoles(function, schedule::EvalRole::ClockedKernel);
    SmallVector<bool> admissions;
    for (const auto &segment : results)
      admissions.push_back(profitable(segment, nested && !fallbackSegments));
    // A large kernel's canonical four-state source runs whenever its
    // variant's check fails, or always without a variant, so X/Z may reach
    // any member's inputs there: bound its copies by count and by cloned
    // operations. A variant's fallback runs only after the variant's own
    // guard has passed. X/Z can then remain only in its residual reads, so
    // its local checks usually pass; bound only the count of its copies.
    if (large && !nested)
      limitLargeKernelCopies(results, admissions, segments.segmentation,
                             schedule::getMaxInlineOperations(
                                 function->getParentOfType<ModuleOp>()));
    else if (fallbackSegments)
      limitLargeKernelCopies(results, admissions, segments.segmentation,
                             std::nullopt);
    Versioner versioner(function, analysis, *inputs);
    for (auto [index, segment] : llvm::enumerate(results)) {
      bool admitted = admissions[index];
      if (diagnostics && nested &&
          (!segment.gate.empty() || !segment.netGate.empty() ||
           segment.checks)) {
        std::string text;
        llvm::raw_string_ostream os(text);
        os << "talos nested activation cost: " << function.getSymName()
           << " segment=" << index << " residual=" << segment.benefit
           << " check=" << checkCost(segment)
           << " unchanged=" << segment.unchangedWork << " accepted=" << admitted
           << '\n';
        llvm::errs() << text;
      }
      if (!admitted)
        continue;
      Operation *end = index + 1 < segments.begins.size()
                           ? segments.begins[index + 1]
                           : nullptr;
      if (!versioner.version(segments.begins[index], end, segment))
        continue;
      ++versioned;
      benefit += segment.benefit;
      roots += segment.gate.size();
    }
    if (diagnostics && versioned) {
      std::string text;
      llvm::raw_string_ostream os(text);
      os << "talos known activation: " << function.getSymName()
         << " segments=" << versioned << '/' << results.size()
         << " checks=" << versioner.transfers << " benefit=" << benefit
         << " gate-roots=" << roots << " casts=" << versioner.knownCasts
         << '\n';
      llvm::errs() << text;
    }
    if (!versioned && !wholeVersioned)
      return markAllAnalysesPreserved();
    MLIRContext *context = function.getContext();
    schedule::set<schedule::Field::NativeKnownVersioned>(
        function, UnitAttr::get(context));
    schedule::set<schedule::Field::NativeKnownActivation>(
        function, UnitAttr::get(context));
    if (failed(detail::canonicalizeKnownValues(function, *valuePatterns)))
      signalPassFailure();
  }

private:
  std::shared_ptr<const DesignInputs> inputs;
  std::shared_ptr<SharedSymbols> symbols;
  uint64_t minimumBenefit;
  uint64_t segmentSize;
  bool variants;
  bool checkedReads;
  bool diagnostics;
  std::shared_ptr<const FrozenRewritePatternSet> valuePatterns;
};

class VersionKnownActivationsPass final
    : public impl::VersionKnownActivationsPassBase<
          VersionKnownActivationsPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    ModuleOp module = getOperation();
    if (native::has<native::DisableTwoStateSpecialization>(module))
      return markAllAnalysesPreserved();
    auto level = native::get<native::OptimizationLevel>(module);
    if (!level || level.getInt() < 1)
      return markAllAnalysesPreserved();
    bool diagnostics = native::has<native::DebugTiming>(module);
    auto valuePatterns = std::make_shared<const FrozenRewritePatternSet>(
        detail::knownValuePatterns(module.getContext()));
    for (auto design : module.getOps<sim::SimDesignOp>()) {
      if (design.getBody().empty())
        continue;
      auto inputs = std::make_shared<const DesignInputs>(design, variants);
      OpPassManager designs(sim::SimDesignOp::getOperationName());
      designs.addNestedPass<sim::SimFuncOp>(
          std::make_unique<VersionKnownActivationsFunctionPass>(
              inputs, std::make_shared<SharedSymbols>(), minimumBenefit,
              segmentSize, variants, checkedReads, diagnostics,
              valuePatterns));
      if (failed(runPipeline(designs, design)))
        return signalPassFailure();
    }
    // Only nonsuspending bodies change, by adding equivalent code paths.
    // Actor identity, capture ABI, canonical storage, frames and the frozen
    // bytecode stay valid.
    markAnalysesPreserved<detail::NativePipelineAnalysis>();
  }
};
} // namespace
} // namespace talos
