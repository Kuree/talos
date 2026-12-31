//===- StorageWriteAnalysis.cpp - Storage-write dataflow
//--------------------===//
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/DenseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/OrderedDenseAnalysis.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/OutputItemFlags.h"

using namespace mlir;
namespace talos::analysis {

/// A two-state vector starts at zero (6.8, Table 6-7). A whole-vector
/// assignment of a repeated bit, or a complement of the old vector,
/// preserves equality of all its bits. Check the induction step at *every*
/// possible write, including indirect uses. Unknown aliases lose the proof.
StorageCopySources getStorageCopySources(
    sim::SimDesignOp design, const HandleDataflowAnalysis &handles,
    SymbolTable &symbols,
    const llvm::StringMap<SmallVector<Operation *, 1>> &usersOf,
    bool collectMasks) {
  using Resource = schedule::ComputeResourceKind;
  StorageCopySources sources;
  auto &uniform = sources.uniform;
  auto &direct = sources.direct;
  auto &masks = sources.possibleOnes;
  DenseMap<uint64_t, SmallVector<uint64_t>> copies;
  DenseSet<uint64_t> constantSeen, varying;
  if (DPIEffectAnalysis(design).anyCallMayAccessDesign())
    return sources;
  for (auto decl : design.getOps<sim::SimStorageDeclOp>())
    if (decl.getLifetime() == sim::Lifetime::Design &&
        sim::getPackedWidth(decl.getType())) {
      direct.insert(decl.getId());
      if (auto type = dyn_cast_or_null<IntegerType>(
              sim::getPackedScalarType(decl.getType()))) {
        uniform.insert(decl.getId());
        if (collectMasks && type.getWidth() <= 64)
          masks.try_emplace(decl.getId(), type.getWidth(), 0);
      }
    }
  forEachWriteWithoutReference(design,
                               [&](Operation *, Resource r, uint64_t id) {
                                 if (r == Resource::Storage) {
                                   direct.erase(id);
                                   uniform.erase(id);
                                 }
                               });
  ReferenceWriteAnalysis writes(symbols);
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    if (function.isExternal())
      continue;
    auto facts = handles.derive(function);
    function.walk([&](Operation *op) {
      for (OpOperand &use : op->getOpOperands()) {
        Value ref = use.get();
        if (!isReferenceType(ref.getType()) ||
            isa<sim::DriverType, sim::NetType>(ref.getType()))
          continue;
        auto fact = facts.lookup(ref);
        if (fact.resource == Resource::Local ||
            (fact.descriptor && !direct.contains(*fact.descriptor)))
          continue;
        bool escapes = false;
        bool write = writes.visitUse(use, [&](Value next) {
          if (auto arg = dyn_cast<BlockArgument>(next);
              arg && arg.getOwner()->isEntryBlock()) {
            auto callee =
                dyn_cast<sim::SimFuncOp>(arg.getOwner()->getParentOp());
            auto id = callee ? callee.getArgAttrOfType<IntegerAttr>(
                                   arg.getArgNumber(),
                                   sim::metadata::DescriptorId::getNameStr())
                             : IntegerAttr();
            escapes |= !id || fact.descriptor != id.getUInt();
          }
        });
        if (!write && !escapes)
          continue;
        if (!fact.descriptor) {
          // A private process can capture an automatic local. Its stores
          // cannot affect design storage if every actual is such a local.
          auto arg = dyn_cast<BlockArgument>(ref);
          auto users = usersOf.find(function.getSymName());
          if (arg && arg.getOwner() == &function.getBody().front() &&
              function.isPrivate() && users != usersOf.end() &&
              llvm::all_of(users->second, [&](Operation *user) {
                auto spawn = dyn_cast<sim::SimSpawnOp>(user);
                return spawn && spawn.getCallee() == function.getSymName() &&
                       arg.getArgNumber() < spawn.getNumOperands() &&
                       spawn.getOperand(arg.getArgNumber())
                           .getDefiningOp<sim::SimRefAllocOp>();
              }))
            continue;
          direct.clear();
          uniform.clear();
          return WalkResult::interrupt();
        }
        // A counter need not have equal bits for two loads of one slice
        // to agree. Keep that weaker fact only for direct, local writes.
        if (escapes || !isa<sim::SimRefStoreOp, sim::SimNBAEnqueueOp>(op)) {
          direct.erase(*fact.descriptor);
          uniform.erase(*fact.descriptor);
          continue;
        }
        auto store = dyn_cast<sim::SimRefStoreOp>(op);
        uint64_t id = *fact.descriptor;
        if (!store || fact.dynamic || fact.low || fact.width != fact.rootWidth ||
            fact.width != sim::getPackedWidth(store.getValue().getType())) {
          if (collectMasks)
            masks.erase(id);
          uniform.erase(id);
          continue;
        }
        Value value = store.getValue();
        if (auto unpack = value.getDefiningOp<sim::SimPackedUnflattenOp>())
          value = unpack.getInput();
        APInt constant;
        if (matchPattern(value, m_ConstantInt(&constant))) {
          if (collectMasks && masks.contains(id)) {
            auto &mask = masks.at(id);
            if (mask.getBitWidth() != constant.getBitWidth())
              masks.erase(id);
            else {
              if (!constantSeen.insert(id).second && mask != constant)
                varying.insert(id);
              mask |= constant;
            }
          }
          if (!constant.isZero() && !constant.isAllOnes())
            uniform.erase(id);
          continue;
        }
        if (collectMasks && masks.contains(id)) {
          Value source = value;
          if (auto flat = source.getDefiningOp<sim::SimPackedFlattenOp>())
            source = flat.getInput();
          auto load = source.getDefiningOp<sim::SimRefLoadOp>();
          auto input = load ? facts.lookup(load.getReference()) : HandleFact{};
          if (input.resource == Resource::Storage && input.descriptor &&
              !input.dynamic && !input.low && input.width == input.rootWidth &&
              input.width == fact.width)
            copies[id].push_back(*input.descriptor);
          else
            masks.erase(id);
        }
        if (auto invert = value.getDefiningOp<arith::XOrIOp>();
            invert && matchPattern(invert.getRhs(), m_ConstantInt(&constant)) &&
            constant.isAllOnes())
          value = invert.getLhs();
        if (auto flat = value.getDefiningOp<sim::SimPackedFlattenOp>())
          value = flat.getInput();
        if (auto load = value.getDefiningOp<sim::SimRefLoadOp>();
            load && load->getOperand(0) == ref)
          continue;
        uniform.erase(*fact.descriptor);
      }
      return WalkResult::advance();
    });
    if (direct.empty())
      break;
  }
  // A copied source can change only from the default zero to a single
  // constant (6.8). Never use the mask of a copy as an input here.
  masks.remove_if(
      [&](const auto &entry) { return !direct.contains(entry.first); });
  for (auto &[target, inputs] : copies) {
    auto mask = masks.find(target);
    if (mask == masks.end())
      continue;
    for (uint64_t input : inputs) {
      if (copies.contains(input) || varying.contains(input) ||
          !masks.contains(input) ||
          masks.at(input).getBitWidth() != mask->second.getBitWidth()) {
        masks.erase(target);
        break;
      }
      mask->second |= masks.at(input);
    }
  }
  return sources;
}

void StorageViewFact::print(raw_ostream &os) const {
  if (!hasRoot())
    os << "unknown";
  else {
    os << "root=" << descriptor << " bits=" << rootWidth;
    if (hasLane())
      os << " lane=" << low << ":" << width << " stride=" << stride
         << " dynamic=" << dynamic << " clipped=" << clipped;
  }
}

namespace {
class MustDefinitionLattice : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  /// The indices of the definitions, as lanes of root 0. There is a state for
  /// each operation, and these share what they have in common.
  RangeSet definitions;
  ChangeResult joinDefinitions(const RangeSet &incoming) {
    if (!reachable) {
      reachable = true;
      definitions = incoming;
      return ChangeResult::Change;
    }
    return definitions.intersectWith(incoming) ? ChangeResult::Change
                                               : ChangeResult::NoChange;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const MustDefinitionLattice &>(rhs);
    return other.reachable ? joinDefinitions(other.definitions)
                           : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    os << (reachable ? "must-defined" : "unreachable");
  }
};
class MustDefinitionDataflow
    : public OrderedDenseForwardDataFlowAnalysis<MustDefinitionLattice> {
public:
  MustDefinitionDataflow(DataFlowSolver &solver,
                         const DenseMap<Operation *, unsigned> &indices,
                         const DenseSet<Operation *> &barriers,
                         bool initiallyDefined = false)
      : OrderedDenseForwardDataFlowAnalysis(solver), indices(indices),
        barriers(barriers), initiallyDefined(initiallyDefined) {}
  LogicalResult visitOperation(Operation *op,
                               const MustDefinitionLattice &before,
                               MustDefinitionLattice *after) override {
    if (!before.reachable)
      return success();
    RangeSet next = before.definitions;
    if (barriers.contains(op))
      next.clear();
    if (auto found = indices.find(op); found != indices.end())
      next.unite({{0, found->second, 1}});
    propagateIfChanged(after, after->joinDefinitions(next));
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const MustDefinitionLattice &before,
                                    MustDefinitionLattice *after) override {
    (void)visitOperation(call, before, after);
  }

private:
  void setToEntryState(MustDefinitionLattice *state) override {
    RangeSet entry;
    if (initiallyDefined)
      entry.unite({{0, 0, indices.size()}});
    propagateIfChanged(state, state->joinDefinitions(entry));
  }
  const DenseMap<Operation *, unsigned> &indices;
  const DenseSet<Operation *> &barriers;
  bool initiallyDefined;
};

class HotPathLattice : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    bool incoming = static_cast<const HotPathLattice &>(rhs).reachable;
    if (reachable || !incoming)
      return ChangeResult::NoChange;
    reachable = true;
    return ChangeResult::Change;
  }
  void print(raw_ostream &os) const override { os << reachable; }
};
class HotPathAnalysis
    : public OrderedDenseForwardDataFlowAnalysis<HotPathLattice> {
public:
  HotPathAnalysis(DataFlowSolver &solver, const DenseSet<Block *> &cold)
      : OrderedDenseForwardDataFlowAnalysis(solver), cold(cold) {}
  LogicalResult visitOperation(Operation *op, const HotPathLattice &before,
                               HotPathLattice *after) override {
    if (!cold.contains(op->getBlock()))
      propagateIfChanged(after, after->join(before));
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const HotPathLattice &before,
                                    HotPathLattice *after) override {
    (void)visitOperation(call, before, after);
  }

private:
  void setToEntryState(HotPathLattice *state) override {
    HotPathLattice entry(state->getAnchor());
    entry.reachable = true;
    propagateIfChanged(state, state->join(entry));
  }
  const DenseSet<Block *> &cold;
};
class WriteExecutionLattice : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  // The product of {0, 1, many} counts is two may-bitsets. Keeping the
  // representation packed makes joins word-parallel without losing any
  // per-statement execution or mutual-exclusion information.
  llvm::BitVector seen, repeated;
  ChangeResult joinCounts(const llvm::BitVector &incomingSeen,
                          const llvm::BitVector &incomingRepeated) {
    if (!reachable) {
      reachable = true;
      seen = incomingSeen;
      repeated = incomingRepeated;
      return ChangeResult::Change;
    }
    if (!incomingSeen.test(seen) && !incomingRepeated.test(repeated))
      return ChangeResult::NoChange;
    seen |= incomingSeen;
    repeated |= incomingRepeated;
    return ChangeResult::Change;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const WriteExecutionLattice &>(rhs);
    return other.reachable ? joinCounts(other.seen, other.repeated)
                           : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    if (!reachable)
      os << "unreachable";
    else
      for (unsigned index = 0; index != seen.size(); ++index)
        os << (repeated.test(index) ? 2 : seen.test(index) ? 1 : 0) << ' ';
  }
};

class WriteExecutionAnalysis
    : public OrderedDenseForwardDataFlowAnalysis<WriteExecutionLattice> {
public:
  WriteExecutionAnalysis(DataFlowSolver &solver,
                         const DenseMap<Operation *, unsigned> &writes,
                         bool unknownCallEffects, ExecutionWindow window)
      : OrderedDenseForwardDataFlowAnalysis(solver), writes(writes),
        unknownCallEffects(unknownCallEffects), window(window) {}
  LogicalResult visitOperation(Operation *op,
                               const WriteExecutionLattice &before,
                               WriteExecutionLattice *after) override {
    if (!before.reachable)
      return success();
    auto write = writes.find(op);
    if (resetsWindow(op)) {
      llvm::BitVector zero(writes.size());
      propagateIfChanged(after, after->joinCounts(zero, zero));
    } else if (write != writes.end()) {
      llvm::BitVector seen = before.seen, repeated = before.repeated;
      if (seen.test(write->second))
        repeated.set(write->second);
      seen.set(write->second);
      propagateIfChanged(after, after->joinCounts(seen, repeated));
    } else if (hasUnknownCallEffects(op)) {
      llvm::BitVector many(writes.size(), true);
      propagateIfChanged(after, after->joinCounts(many, many));
    } else if (&before != after) {
      propagateIfChanged(after, after->join(before));
    }
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const WriteExecutionLattice &before,
                                    WriteExecutionLattice *after) override {
    if (!before.reachable)
      return;
    (void)visitOperation(call.getOperation(), before, after);
  }

private:
  bool resetsWindow(Operation *op) const {
    // Event controls and delays always suspend (IEEE 1800-2023 9.4.1-2;
    // #0 waits in the Inactive region). A task call, join or mailbox
    // access may continue the same activation (9.4.3), so it keeps
    // counting; native lowerings of these waits keep counting as well.
    if (window == ExecutionWindow::Activation)
      return isa<sim::SimSuspendDelayOp, sim::SimSuspendChangeOp,
                 sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
                 sim::SimSuspendAnyOp, sim::SimSuspendClockSetOp>(op);
    auto delay = dyn_cast<sim::SimSuspendDelayOp>(op);
    if (window != ExecutionWindow::PositiveDelay || !delay)
      return false;
    auto bound = getConstantDelayBound(delay.getDelay());
    return bound && *bound;
  }
  bool hasUnknownCallEffects(Operation *op) const {
    return unknownCallEffects &&
           isa<CallOpInterface, sim::SimCallOp, sim::SimClassDirectCallOp,
               sim::SimClassVirtualCallOp>(op);
  }
  void buildOperationEquivalentLatticeAnchor(Operation *op) override {
    // Most operations have an identity transfer. Use the solver's lattice
    // equivalence classes so a long arithmetic cone shares one execution
    // state, rather than propagating the entire write product at every op.
    // Region/call/CFG transfers remain under the dense framework's control.
    if (op->getNumRegions() || op->getNumSuccessors() ||
        op->hasTrait<OpTrait::IsTerminator>() || isa<CallOpInterface>(op) ||
        writes.contains(op) || resetsWindow(op) || hasUnknownCallEffects(op))
      return;
    unionLatticeAnchors<WriteExecutionLattice>(getProgramPointBefore(op),
                                               getProgramPointAfter(op));
  }
  void setToEntryState(WriteExecutionLattice *lattice) override {
    llvm::BitVector zero(writes.size());
    propagateIfChanged(lattice, lattice->joinCounts(zero, zero));
  }
  const DenseMap<Operation *, unsigned> &writes;
  bool unknownCallEffects;
  ExecutionWindow window;
};
} // namespace

MustDefinitionAnalysis::MustDefinitionAnalysis(
    sim::SimFuncOp function, ArrayRef<Operation *> definitions,
    llvm::function_ref<bool(Operation *)> isBarrier) {
  for (Operation *definition : definitions)
    indices.try_emplace(definition, indices.size());
  if (indices.empty())
    return;
  DenseSet<Operation *> barriers;
  function.walk([&](Operation *op) {
    if (isBarrier(op))
      barriers.insert(op);
  });
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<MustDefinitionDataflow>(indices, barriers);
  if (failed(solver.initializeAndRun(function)))
    return;
  function.walk([&](Operation *op) {
    const auto *state = solver.lookupState<MustDefinitionLattice>(
        solver.getProgramPointBefore(op));
    if (state && state->reachable)
      before.try_emplace(op, state->definitions);
  });
}
bool MustDefinitionAnalysis::containsBefore(Operation *definition,
                                            Operation *use) const {
  auto index = indices.find(definition);
  auto state = before.find(use);
  return index != indices.end() && state != before.end() &&
         state->second.covers({0, index->second, 1});
}

NoBarrierAnalysis::NoBarrierAnalysis(
    sim::SimFuncOp function, llvm::function_ref<bool(Operation *)> isBarrier) {
  // One must fact is seeded at entry, killed by barriers and never generated
  // by an operation. Null is an internal index key, not an IR definition.
  DenseMap<Operation *, unsigned> indices{{nullptr, 0}};
  DenseSet<Operation *> barriers;
  function.walk([&](Operation *op) {
    if (isBarrier(op))
      barriers.insert(op);
  });
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<MustDefinitionDataflow>(indices, barriers, true);
  if (failed(solver.initializeAndRun(function)))
    return;
  function.walk([&](Operation *op) {
    const auto *state = solver.lookupState<MustDefinitionLattice>(
        solver.getProgramPointBefore(op));
    if (state && state->reachable && state->definitions.covers({0, 0, 1}))
      safe.insert(op);
  });
}

// A private generated activation may print snapshots without scheduling a
// process or consulting canonical design state. Its channel may be any value:
// $fwrite and $fdisplay to a file descriptor or a multichannel descriptor only
// append to that channel's stream at the call (IEEE 1800-2023 21.3.1, 21.3.2),
// and the evaluator writes them like the runtime display. A string item (IEEE
// 1800-2023 6.16) is read in place. Keep other
// managed values, literal strength queries and the $monitor/$fmonitor
// callback, whose output depends on the monitor's state (21.2.3), on the
// checkpoint route.
static bool isDirectOutputDisplay(sim::SimDisplayOp display) {
  if (!display.getScopeAttr())
    return false;
  if (auto function = display->getParentOfType<sim::SimFuncOp>();
      function && sim::has<sim::metadata::PersistentMonitor>(function))
    return false;
  constexpr uint32_t allowed =
      TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_OMITTED |
      TALOS_RT_OUTPUT_ITEM_REAL | TALOS_RT_OUTPUT_ITEM_NET |
      TALOS_RT_OUTPUT_ITEM_STRING;
  for (int32_t flags : display.getItemFlags())
    if (uint32_t(flags) & ~allowed)
      return false;
  for (Value item : display.getItems()) {
    if (isa<sim::BytesType>(item.getType())) {
      auto literal = item.getDefiningOp<sim::SimBytesConstantOp>();
      if (!literal)
        return false;
      // Over-accept format modifiers here only to reject possible strength
      // queries conservatively. The formatter still validates the syntax.
      // Escaped %% and literal text containing 'v' do not query strengths.
      StringRef format = literal.getValue();
      while (!format.empty()) {
        size_t percent = format.find('%');
        if (percent == StringRef::npos)
          break;
        format = format.drop_front(percent + 1);
        if (format.consume_front("%"))
          continue;
        format = format.ltrim("0123456789-.");
        if (format.starts_with_insensitive("v"))
          return false;
        if (!format.empty())
          format = format.drop_front();
      }
    } else if (isa<sim::StringType>(item.getType())) {
      // Only a string the activation itself holds inline: a variable's word
      // or the result of an inline string operator. A formatted string
      // ($sformatf, a %p rendering) keeps its runtime service, and with it the
      // display's checkpoint.
      Operation *definition = item.getDefiningOp();
      if (!definition || !(isa<sim::SimRefLoadOp>(definition) ||
                           sim::isInlineStringOperation(definition)))
        return false;
    } else if (!isa<IntegerType, Float64Type, sim::LogicType, sim::NetType>(
                   item.getType())) {
      return false;
    }
  }
  return true;
}

// A pending deferred report (a unique/priority violation, IEEE 1800-2023
// 12.4.2.1 and 12.5.3.1, or a deferred assertion, 16.4.1) is detected in the
// activation and matures in the Observed region. When the report carries the
// compiler-maintained flush epoch (16.4.2), a flush point needs no runtime
// process: the evaluator discards the report if the epoch has moved on. Queuing
// its ticket and starting the evaluator then neither execute an actor, publish
// design state nor advance time, so both stay inline in a generated
// activation. The evaluator itself remains a runtime process. A capture holding
// a managed handle (a string, class object, container, ...) needs the actor's
// collector roots, so such a report keeps its checkpoint.
static bool capturesNoManagedHandle(sim::SimSpawnOp spawn) {
  return llvm::all_of(spawn.getOperands(), [](Value operand) {
    if (operand.getDefiningOp<sim::SimDeferredEnqueueOp>() ||
        isa<sim::ContextType>(operand.getType()))
      return true;
    SmallVector<uint64_t, 2> offsets;
    return sim::getManagedHandleOffsets(operand.getType(), offsets) &&
           offsets.empty();
  });
}
static bool isEpochDeferredReportEnqueue(sim::SimDeferredEnqueueOp enqueue) {
  return sim::has<sim::metadata::DeferredEpochStorage>(enqueue) &&
         !enqueue->use_empty() &&
         llvm::all_of(enqueue->getUsers(), [](Operation *user) {
           auto spawn = dyn_cast<sim::SimSpawnOp>(user);
           return spawn && sim::isDeferredReportSpawn(spawn) &&
                  capturesNoManagedHandle(spawn);
         });
}

// A nonterminating error only latches the final exit status (IEEE 1800-2023
// 20.10), so an immediate assertion's `$error` report stays inline with its
// direct display rather than checkpointing the activation.
bool isDirectOutput(Operation *operation) {
  // $fflush (21.3.6) operates on the file table at the call site. It neither
  // publishes a design value nor enters the scheduler. A speculative route
  // probe must skip the flush just as it skips a display.
  if (isa<sim::SimErrorOp, sim::SimFileFlushOp>(operation))
    return true;
  // Likewise a flush of the process's report queue, which is empty for a
  // generated activation.
  if (isa<sim::SimDeferredFlushOp>(operation))
    return true;
  // $finish and $fatal (an implicit $finish) only request the end of the
  // simulation (IEEE 1800-2023 20.2, 20.10); the activation returns right
  // after the request, and the coordinator tests for termination after every
  // owner that may terminate, so no further owner runs and the slot's NBAs
  // stay uncommitted before the final procedures (9.2.3). $stop also enters
  // VPI's interactive callbacks (38.36.3) and stays a checkpoint.
  if (isa<sim::SimFinishOp, sim::SimFatalOp>(operation))
    return true;
  if (auto enqueue = dyn_cast<sim::SimDeferredEnqueueOp>(operation))
    return isEpochDeferredReportEnqueue(enqueue);
  if (auto spawn = dyn_cast<sim::SimSpawnOp>(operation))
    return sim::isDeferredReportSpawn(spawn) &&
           llvm::all_of(spawn.getOperands(), [](Value operand) {
             auto enqueue = operand.getDefiningOp<sim::SimDeferredEnqueueOp>();
             return !enqueue || isEpochDeferredReportEnqueue(enqueue);
           });
  auto display = dyn_cast<sim::SimDisplayOp>(operation);
  return display && isDirectOutputDisplay(display);
}

NativeHotPathReachability::NativeHotPathReachability(sim::SimFuncOp function) {
  DenseSet<Block *> cold;
  function.walk([&](Operation *op) {
    // A direct output stays inline in the generated body, also before eval
    // specialization marks it, so its block is not a cold checkpoint.
    if (schedule::has<schedule::Field::EvalDirectOutput>(op) ||
        isDirectOutput(op))
      return;
    if (sim::isColdRuntimeCheckpoint(op))
      cold.insert(op->getBlock());
  });
  if (cold.empty())
    return;
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<HotPathAnalysis>(cold);
  if (failed(solver.initializeAndRun(function)))
    return;
  function.walk([&](Operation *op) {
    auto *before =
        solver.lookupState<HotPathLattice>(solver.getProgramPointBefore(op));
    if (!cold.contains(op->getBlock()) && before && before->reachable)
      hot.insert(op);
  });
  valid = true;
}
bool NativeHotPathReachability::canExecute(Operation *op) const {
  return !valid || hot.contains(op);
}

StorageWriteAnalysis::StorageWriteAnalysis(
    sim::SimFuncOp function, const HandleDataflowAnalysis &analysis)
    : StorageWriteAnalysis(function, analysis.analyze(function)) {}

StorageWriteAnalysis::StorageWriteAnalysis(sim::SimFuncOp function,
                                           HandleDataflowResult handles,
                                           bool trackExecution)
    : handles(std::move(handles)) {
  if (!trackExecution || function.isExternal() || function.getBody().empty())
    return;
  SmallVector<Operation *> writes;
  function.walk([&](Operation *op) {
    if (isa<sim::SimRefStoreOp, sim::SimNBAEnqueueOp, sim::SimPowerNBAOp,
            sim::SimPowerNBAViewOp>(op))
      writes.push_back(op);
  });
  execution = std::make_unique<WriteExecutionBounds>(function, writes);
}

WriteExecutionBounds::WriteExecutionBounds(Operation *scope,
                                           ArrayRef<Operation *> tracked,
                                           bool unknownCallEffects,
                                           ExecutionWindow window) {
  for (Operation *op : tracked)
    indices.try_emplace(op, indices.size());
  if (indices.empty())
    return;
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<WriteExecutionAnalysis>(indices, unknownCallEffects, window);
  if (failed(solver.initializeAndRun(scope)))
    return;
  bounds.resize(indices.size(), 2);
  preceding.resize(indices.size(), llvm::BitVector(indices.size()));
  for (auto [write, index] : indices) {
    auto *before = solver.lookupState<WriteExecutionLattice>(
        solver.getProgramPointBefore(write));
    auto *after = solver.lookupState<WriteExecutionLattice>(
        solver.getProgramPointAfter(write));
    if (!before || !after)
      preceding[index].set();
    else {
      bounds[index] = !after->reachable        ? 0
                      : after->repeated[index] ? 2
                      : after->seen[index]     ? 1
                                               : 0;
      if (before->reachable)
        preceding[index] = before->seen;
    }
  }
  valid = true;
}
StorageViewFact StorageWriteAnalysis::lookup(Value reference) const {
  auto fact = handles.facts.find(reference);
  if (fact == handles.facts.end() || !fact->second.descriptor ||
      fact->second.resource != schedule::ComputeResourceKind::Storage)
    return {StorageViewFact::Kind::Unknown};
  const auto &p = fact->second;
  auto certificate = handles.certificates.find(reference);
  if (certificate == handles.certificates.end() ||
      !certificate->second.laneKnown)
    return {StorageViewFact::Kind::Root, *p.descriptor, p.rootWidth};
  const auto &lane = certificate->second;
  return {StorageViewFact::Kind::Lane,
          *p.descriptor,
          p.rootWidth,
          lane.low,
          lane.width,
          lane.stride,
          p.dynamic,
          lane.clipped};
}
bool StorageWriteAnalysis::executesAtMostOnce(Operation *write) const {
  return execution && execution->executesAtMostOnce(write);
}
bool StorageWriteAnalysis::mutuallyExclusive(Operation *lhs,
                                             Operation *rhs) const {
  return execution && execution->mutuallyExclusive(lhs, rhs);
}
bool WriteExecutionBounds::executesAtMostOnce(Operation *write) const {
  auto found = indices.find(write);
  return valid && found != indices.end() && bounds[found->second] <= 1;
}
bool WriteExecutionBounds::mutuallyExclusive(Operation *lhs,
                                             Operation *rhs) const {
  auto a = indices.find(lhs), b = indices.find(rhs);
  return valid && a != indices.end() && b != indices.end() && lhs != rhs &&
         !preceding[a->second].test(b->second) &&
         !preceding[b->second].test(a->second);
}
bool StorageWriteAnalysis::hasDirectDynamicSelection(Value reference) const {
  auto proof = handles.certificates.find(reference);
  return proof != handles.certificates.end() &&
         proof->second.directDynamicSelection == reference;
}

} // namespace talos::analysis
