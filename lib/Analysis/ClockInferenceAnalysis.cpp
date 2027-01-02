//===- ClockInferenceAnalysis.cpp - Physical clock data flow --------------===//

#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/BoundedLoopAnalysis.h"
#include "talos/Analysis/ClassDispatchAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/OrderedDenseAnalysis.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/DenseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "llvm/ADT/SetVector.h"

using namespace mlir;

namespace talos::analysis {

bool ClockFact::operator==(const ClockFact &other) const {
  return kind == other.kind && source == other.source &&
         period == other.period && constant == other.constant &&
         inverted == other.inverted;
}

ClockFact ClockFact::join(ClockFact lhs, ClockFact rhs) {
  if (lhs.kind == Kind::Bottom)
    return rhs;
  if (rhs.kind == Kind::Bottom || lhs == rhs)
    return lhs;
  if (lhs.hasTickBound() && rhs.hasTickBound() && lhs.source == rhs.source &&
      lhs.period == rhs.period)
    return {Kind::TickDriven, lhs.source, lhs.period};
  return {Kind::Unknown};
}

namespace {

/// Product of per-output {0, 1, many} write counts. Bottom represents an
/// unreachable point; joins take the maximum, writes saturate at many, and
/// suspension edges start a new activation with zero counts. Both increment
/// and reset are monotone, so the solver terminates even for zero-time loops.
class WriteCountLattice : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  SmallVector<uint8_t> counts;

  ChangeResult joinCounts(ArrayRef<uint8_t> rhs) {
    if (!reachable) {
      reachable = true;
      counts.assign(rhs.begin(), rhs.end());
      return ChangeResult::Change;
    }
    bool changed = false;
    for (auto [count, incoming] : llvm::zip(counts, rhs))
      if (incoming > count) {
        count = incoming;
        changed = true;
      }
    return changed ? ChangeResult::Change : ChangeResult::NoChange;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const WriteCountLattice &>(rhs);
    return other.reachable ? joinCounts(other.counts) : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    if (!reachable)
      os << "unreachable";
    else
      llvm::interleaveComma(counts, os);
  }
};

class ActivationWriteAnalysis
    : public OrderedDenseForwardDataFlowAnalysis<WriteCountLattice> {
public:
  ActivationWriteAnalysis(
      DataFlowSolver &solver,
      const DenseMap<Operation *, SmallVector<unsigned>> &writes,
      unsigned count)
      : OrderedDenseForwardDataFlowAnalysis(solver), writes(writes),
        count(count) {}

  LogicalResult visitOperation(Operation *op, const WriteCountLattice &before,
                               WriteCountLattice *after) override {
    if (!before.reachable)
      return success();
    SmallVector<uint8_t> next = before.counts;
    if (sim::isSuspensionOp(op))
      std::fill(next.begin(), next.end(), 0);
    else if (auto write = writes.find(op); write != writes.end())
      for (unsigned index : write->second)
        next[index] = std::min<unsigned>(2, next[index] + 1);
    propagateIfChanged(after, after->joinCounts(next));
    return success();
  }

private:
  void setToEntryState(WriteCountLattice *lattice) override {
    SmallVector<uint8_t> zero(count, 0);
    propagateIfChanged(lattice, lattice->joinCounts(zero));
  }
  const DenseMap<Operation *, SmallVector<unsigned>> &writes;
  unsigned count;
};

SmallVector<bool> proveSingleWrites(
    sim::SimFuncOp function,
    const DenseMap<Operation *, std::pair<uint64_t, uint64_t>> &ranges,
    ArrayRef<ClockBit> candidates) {
  DenseMap<Operation *, SmallVector<unsigned>> writes;
  for (auto [op, range] : ranges)
    for (auto [index, bit] : llvm::enumerate(candidates))
      if (bit.second >= range.first && bit.second - range.first < range.second)
        writes[op].push_back(index);

  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<ActivationWriteAnalysis>(writes, candidates.size());
  SmallVector<bool> single(candidates.size(), true);
  if (failed(solver.initializeAndRun(function)))
    return SmallVector<bool>(candidates.size(), false);
  for (const auto &[op, indices] : writes) {
    auto *state =
        solver.lookupState<WriteCountLattice>(solver.getProgramPointAfter(op));
    // Unreachable writes impose no bound. A missing analysis state cannot
    // establish a certificate, whereas any reachable count of many rejects it.
    for (unsigned index : indices)
      if (!state || (state->reachable && state->counts[index] > 1))
        single[index] = false;
  }
  return single;
}

using Writer = ClockWriter;
struct Transfer {
  ClockBit source, target;
  Operation *owner;
  bool cadence;
  bool inverted = false;
  /// Every value of the target, x and z included, follows the source, so
  /// edges correspond exactly (IEEE 1800-2023 Table 9-2). A wired-logic,
  /// pull or charge-storage resolution can replace z.
  bool exact = true;
};

using Bound = NativeStateLayoutAnalysis::Bound;

/// The physical range a handle fact may touch: its exact bits, or the whole
/// root for a dynamic selection.
std::optional<std::pair<uint64_t, uint64_t>>
physicalRange(const NativeStateLayoutAnalysis &layout, const HandleFact &fact) {
  if (!fact.descriptor || !fact.width)
    return std::nullopt;
  const auto &offsets = fact.resource == schedule::ComputeResourceKind::Net
                            ? layout.netOffsets
                            : layout.storageOffsets;
  auto offset = offsets.find(*fact.descriptor);
  if (offset == offsets.end() || fact.low > UINT64_MAX - offset->second)
    return std::nullopt;
  return std::make_pair(offset->second + (fact.dynamic ? 0 : fact.low),
                        fact.dynamic ? fact.rootWidth : fact.width);
}

const Bound *boundAt(ArrayRef<const Bound *> boundsByOffset, uint64_t bit) {
  auto end = llvm::upper_bound(
      boundsByOffset, bit,
      [](uint64_t bit, const Bound *bound) { return bit < bound->offset; });
  if (end == boundsByOffset.begin())
    return nullptr;
  const Bound *bound = *std::prev(end);
  return bit - bound->offset < bound->width ? bound : nullptr;
}

/// A clock copy may apply 0/1-preserving conversions and complements to its
/// source bit (IEEE 1800-2023 11.4.8: `~` maps 0 and 1 to each other and
/// x and z to x). Returns the copied value and whether it is complemented.
std::pair<Value, bool> stripClockTransfer(Value value) {
  bool inverted = false;
  while (value) {
    if (auto convert = value.getDefiningOp<sim::SimLogicFromBitsOp>()) {
      value = convert.getInput();
      continue;
    }
    if (auto unary = value.getDefiningOp<sim::SimLogicUnaryOp>();
        unary && unary.isBitwiseNegation()) {
      inverted = !inverted;
      value = unary.getInput();
      continue;
    }
    if (auto toggle = value.getDefiningOp<arith::XOrIOp>()) {
      APInt one;
      Value other;
      if (matchPattern(toggle.getRhs(), m_ConstantInt(&one)))
        other = toggle.getLhs();
      else if (matchPattern(toggle.getLhs(), m_ConstantInt(&one)))
        other = toggle.getRhs();
      if (other && one.getBitWidth() == 1 && one.isOne()) {
        inverted = !inverted;
        value = other;
        continue;
      }
    }
    break;
  }
  return {value, inverted};
}

std::optional<uint8_t> constantBit(Value value) {
  if (auto constant = value.getDefiningOp<sim::SimLogicConstantOp>();
      constant && constant.getValue().getBitWidth() == 1)
    return constant.getValue().getZExtValue() |
           (constant.getUnknown().getZExtValue() << 1);
  if (auto constant = value.getDefiningOp<arith::ConstantOp>())
    if (auto integer = dyn_cast<IntegerAttr>(constant.getValue());
        integer && integer.getValue().getBitWidth() == 1)
      return integer.getValue().getZExtValue();
  return std::nullopt;
}

} // namespace

ClockInferenceAnalysis::ClockInferenceAnalysis(
    ModuleOp module, const NativeStateLayoutAnalysis &layout,
    ArrayRef<PeriodicClockSeed> seeds, ClockWriterIndex *writerIndex)
    : layout(layout) {
  SmallVector<Transfer> transfers;
  DenseMap<uint32_t, SmallVector<Writer>> writers;
  DenseMap<uint32_t, SmallVector<std::pair<uint64_t, uint64_t>>> exportWriters;
  bool unknownWriter = false;
  DenseMap<ClockBit, ClockFact> initialConstants;
  DenseSet<ClockBit> startingClocks;
  for (const auto &bound : layout.bounds)
    if (bound.width)
      boundsByOffset.push_back(&bound);
  llvm::sort(boundsByOffset, [](const auto *lhs, const auto *rhs) {
    return lhs->offset < rhs->offset;
  });
  DenseMap<uint64_t, SmallVector<const NativeStateLayoutAnalysis::Driver *>>
      driversByNet;
  DenseMap<uint64_t, const NativeStateLayoutAnalysis::Net *> netsByID;
  for (const auto &driver : layout.driverLayouts)
    driversByNet[driver.netId].push_back(&driver);
  for (const auto &net : layout.netLayouts)
    netsByID[net.id] = &net;
  sim::forEachDesignOp(module, [&](sim::SimDesignOp design) {
    HandleDataflowAnalysis analysis(design);
    // Outlined activations are another representation of their owning actor,
    // not additional physical drivers. Ordinary subroutines still contribute
    // conservative writer coverage below.
    llvm::SmallPtrSet<Operation *, 16> outlinedBodies;
    SymbolTable symbols(design);
    ReferenceWriteAnalysis referenceWrites(symbols);
    ClassDispatchAnalysis dispatch(design);
    for (sim::SimFuncOp actor : design.getOps<sim::SimFuncOp>()) {
      if (auto body = schedule::get<schedule::Field::EvalBody>(actor))
        if (Operation *function = symbols.lookup(body.getValue()))
          outlinedBodies.insert(function);
      if (auto handoffs = schedule::get<schedule::Field::EvalHandoffBodies>(actor))
        for (Attribute handoff : handoffs)
          if (Operation *function =
                  symbols.lookup(cast<FlatSymbolRefAttr>(handoff).getValue()))
            outlinedBodies.insert(function);
    }
    DenseMap<Operation *, SmallVector<Operation *>> callees;
    SmallVector<Operation *> initialEntries, runtimeEntries;
    auto exports = DPIEffectAnalysis::getReachableExports(design);
    for (sim::SimFuncOp function : exports)
      runtimeEntries.push_back(function);
    if (ArrayAttr writes =
            DPIEffectAnalysis::getExportWrites(design, exports)) {
      for (auto effect : writes.getAsRange<schedule::ComputeEffectAttr>()) {
        using Resource = schedule::ComputeResourceKind;
        if (effect.getResource() != Resource::Storage &&
            effect.getResource() != Resource::Net)
          continue;
        const auto &offsets = effect.getResource() == Resource::Net
                                  ? layout.netOffsets
                                  : layout.storageOffsets;
        auto offset = offsets.find(effect.getDescriptor());
        if (offset == offsets.end())
          continue;
        const Bound *bound = boundAt(boundsByOffset, offset->second);
        if (!bound)
          continue;
        uint64_t low = effect.getDynamic() ? 0 : effect.getLow();
        uint64_t width = effect.getDynamic()
                             ? bound->width - (offset->second - bound->offset)
                             : effect.getWidth();
        exportWriters[bound->handleID].emplace_back(offset->second + low,
                                                    width);
      }
    } else {
      unknownWriter = true;
    }
    for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>()) {
      if (function.getEntryKind() == sim::EntryKind::RootInitializer)
        initialEntries.push_back(function);
      else if (function.getEntryKind() != sim::EntryKind::Function)
        runtimeEntries.push_back(function);
      function.walk([&](sim::SimCallOp call) {
        if (Operation *callee = symbols.lookup(call.getCallee()))
          callees[function].push_back(callee);
      });
      function.walk([&](sim::SimClassDirectCallOp call) {
        if (Operation *callee = symbols.lookup(call.getCallee()))
          callees[function].push_back(callee);
      });
      // IEEE 1800-2023 8.20 selects the dynamic receiver's implementation.
      // A method called during bootstrap can also be a runtime writer through
      // any compatible virtual target, including writes to hidden globals.
      function.walk([&](sim::SimClassVirtualCallOp call) {
        auto receiver =
            cast<sim::ClassHandleType>(call.getReceiver().getType());
        for (auto method : dispatch.compatibleImplementations(
                 dispatch.lookup(receiver), call.getSlot(),
                 call.getSignatureId(), false))
          if (Operation *callee = symbols.lookup(*method.getImplementation()))
            callees[function].push_back(callee);
      });
    }
    auto closure = [&](SmallVector<Operation *> pending) {
      llvm::DenseSet<Operation *> reached;
      while (!pending.empty()) {
        Operation *op = pending.pop_back_val();
        if (reached.insert(op).second)
          llvm::append_range(pending, callees[op]);
      }
      return reached;
    };
    forEachWriteWithoutReference(
        design, [&](Operation *owner, schedule::ComputeResourceKind resource,
                    uint64_t descriptor) {
          const auto &offsets = resource == schedule::ComputeResourceKind::Net
                                    ? layout.netOffsets
                                    : layout.storageOffsets;
          auto offset = offsets.find(descriptor);
          if (offset == offsets.end())
            unknownWriter = true;
          else if (const auto *bound = boundAt(boundsByOffset, offset->second))
            writers[bound->handleID].push_back(
                {owner, bound->offset, bound->width});
        });
    auto initialization = closure(std::move(initialEntries));
    auto runtime = closure(std::move(runtimeEntries));
    // Handle facts are read-only per-function solves. Compute them
    // concurrently, then consume them in design order.
    SmallVector<sim::SimFuncOp> analyzed;
    for (sim::SimFuncOp function : design.getOps<sim::SimFuncOp>())
      if (!function.isExternal() && !function.getBody().empty() &&
          !outlinedBodies.contains(function.getOperation()))
        analyzed.push_back(function);
    SmallVector<HandleFacts> provenances(analyzed.size());
    parallelFor(design.getContext(), 0, analyzed.size(), [&](size_t index) {
      provenances[index] = analysis.derive(analyzed[index]);
    });
    for (auto [function, provenance] : llvm::zip_equal(analyzed, provenances)) {
      // Declaration initializers called only by bootstrap execute before the
      // periodic regime. A subroutine reachable from a running actor remains
      // a writer even if bootstrap calls it too.
      bool initializer =
          function.getEntryKind() == sim::EntryKind::RootInitializer ||
          (function.isPrivate() && initialization.contains(function) &&
           !runtime.contains(function));
      auto range = [&, &provenance = provenance, &function = function](
                       Value reference) -> std::optional<Writer> {
        auto found = provenance.find(reference);
        if (found == provenance.end())
          return std::nullopt;
        auto r = physicalRange(layout, found->second);
        if (!r)
          return std::nullopt;
        return Writer{function.getOperation(), r->first, r->second};
      };
      // The state that holds a variable or net, whatever part is accessed.
      auto stateOf = [&](const HandleFact &fact) -> const Bound * {
        const auto &offsets =
            fact.resource == schedule::ComputeResourceKind::Net
                ? layout.netOffsets
                : layout.storageOffsets;
        auto offset = offsets.find(*fact.descriptor);
        return offset == offsets.end()
                   ? nullptr
                   : boundAt(boundsByOffset, offset->second);
      };
      auto bit = [&, &provenance = provenance](
                     Value reference) -> std::optional<ClockBit> {
        auto p = provenance.find(reference);
        return p == provenance.end() ? std::nullopt : getBit(p->second);
      };
      auto recordWriter = [&](Value reference, Operation *update = nullptr) {
        if (initializer)
          return;
        if (auto r = range(reference)) {
          if (const auto *bound = boundAt(boundsByOffset, r->low)) {
            r->update = update;
            writers[bound->handleID].push_back(*r);
          }
          return;
        }
        // A formal, a block argument and a value derived from another
        // reference are writes of the reference they come from, which records
        // them below. Local storage and the options of a covergroup are no
        // state of the design. A write whose target remains unknown can change
        // any bit.
        auto found = provenance.find(reference);
        if (found != provenance.end() && found->second.descriptor) {
          if (const auto *bound = stateOf(found->second))
            writers[bound->handleID].push_back(
                {function.getOperation(), bound->offset, bound->width});
          return;
        }
        Operation *origin = reference.getDefiningOp();
        unknownWriter |=
            origin &&
            !isa<sim::SimRefAllocOp, sim::SimArgumentRefFromManagedOp,
                 sim::SimCovergroupOptionReferenceOp>(origin) &&
            llvm::none_of(origin->getOperandTypes(), isReferenceType);
      };
      Value input, output;
      std::optional<bool> inverted;
      bool exact = true;
      Operation *wait = nullptr;
      SmallVector<Value> watched;
      bool pure = true;
      bool unsupportedWrite = false;
      unsigned waits = 0;
      DenseMap<Operation *, ClockBit> destinations;
      DenseMap<Operation *, std::pair<uint64_t, uint64_t>> writeRanges;
      function.walk([&, &provenance = provenance,
                     &function = function](Operation *op) {
        Value destination, value;
        if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
          destination = store.getReference();
          value = store.getValue();
        } else if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op)) {
          destination = drive.getDriver();
          value = drive.getValue();
          auto p = provenance.find(destination);
          if (p == provenance.end() || !p->second.descriptor) {
            pure = false;
          } else {
            ArrayRef<const NativeStateLayoutAnalysis::Driver *> drivers =
                driversByNet[*p->second.descriptor];
            pure &= drivers.size() == 1;
            for (const auto *driver : drivers)
              pure &= driver->width == 1 && driver->drivenWidth == 1 &&
                      driver->strength0 != sim::Strength::HighZ &&
                      driver->strength1 != sim::Strength::HighZ;
            if (const auto *net = netsByID.lookup(*p->second.descriptor)) {
              pure &=
                  llvm::none_of(net->propagationDelays, [](const auto &delay) {
                    return delay.has_value();
                  });
              exact &= net->resolution == sim::NetResolutionKind::Wire ||
                       net->resolution == sim::NetResolutionKind::Tri ||
                       net->resolution == sim::NetResolutionKind::UWire;
            } else {
              exact = false;
            }
          }
        } else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op)) {
          destination = nba.getDestination();
        }
        if (destination) {
          if (auto r = range(destination))
            writeRanges.try_emplace(op, r->low, r->width);
          if (auto target = bit(destination)) {
            destinations.try_emplace(op, *target);
            if (initializer) {
              ClockFact fact{ClockFact::Kind::Unknown};
              if (auto constant = value ? constantBit(value) : std::nullopt)
                fact = {ClockFact::Kind::Constant, {}, 0, *constant};
              auto &existing = initialConstants[*target];
              existing = ClockFact::join(existing, fact);
            }
          }
          bool sameSlot = isa<sim::SimRefStoreOp>(op);
          if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op)) {
            auto delay = nba.getDelay();
            auto time = delay ? delay.getDefiningOp<sim::SimTimeConstantOp>()
                              : sim::SimTimeConstantOp{};
            sameSlot = !nba.getClockingOutputAttr() &&
                       (!delay || (time && !time.getValue()));
          }
          recordWriter(destination,
                       sameSlot || isa<sim::SimDriverDriveOp>(op) ? op : nullptr);
          auto [copied, complement] = stripClockTransfer(value);
          auto load = copied ? copied.getDefiningOp<sim::SimRefLoadOp>()
                             : sim::SimRefLoadOp{};
          auto read = copied ? copied.getDefiningOp<sim::SimNetReadOp>()
                             : sim::SimNetReadOp{};
          Value source = load   ? load.getReference()
                         : read ? read.getNet()
                                : Value{};
          pure &= source && (!input || bit(input) == bit(source)) &&
                  (!output || bit(output) == bit(destination)) &&
                  (!inverted || *inverted == complement);
          input = source;
          output = destination;
          inverted = complement;
        } else if (sim::isSuspensionOp(op)) {
          ++waits;
          wait = op;
          auto any = dyn_cast<sim::SimSuspendAnyOp>(op);
          if (auto change = dyn_cast<sim::SimSuspendChangeOp>(op))
            watched.push_back(change.getWatched());
          else if (any)
            watched.append(any.getWatched().begin(), any.getWatched().end());
          pure &= isa<sim::SimSuspendChangeOp>(op) ||
                  (any && llvm::all_of(any.getEdges(), sim::isChangeWait));
        } else if (op != function.getOperation() &&
                   !isa<sim::SimRefLoadOp, sim::SimNetReadOp,
                        sim::SimContextStorageOp, sim::SimContextDriverOp,
                        sim::SimContextNetOp, sim::SimRefSubelementOp,
                        sim::SimLogicFromBitsOp, sim::SimLogicUnaryOp,
                        arith::XOrIOp, arith::ConstantOp, cf::BranchOp>(op))
          pure = false;
        // Every other use of a reference counts as a write unless it is known
        // not to write. That includes other physical writes (copy, overrides,
        // inertial stores, net writes), which have no clock transfer rule, so
        // that they cannot establish cadence. A reference that leaves the
        // values with a known range, as the argument of a subroutine does, is
        // a write if anything may be written through it there (IEEE 1800-2023 13.5.2).
        for (OpOperand &use : op->getOpOperands()) {
          Value reference = use.get();
          if (reference == destination || !isReferenceType(reference.getType()))
            continue;
          bool escapes = false;
          if (referenceWrites.visitUse(
                  use,
                  [&](Value next) {
                    escapes |= !ReferenceWriteAnalysis::isBoundFormal(next) &&
                               !range(next) && referenceWrites.mayWrite(next);
                  }) ||
              escapes) {
            recordWriter(reference);
            unsupportedWrite = true;
          }
        }
      });
      if (initializer || function.getEntryKind() == sim::EntryKind::Function)
        continue;
      // A copy evaluates once on its own at time zero (IEEE 1800-2023 4.9.1). If the oscillator also writes in its first activation,
      // the copy can change twice. Keep its original startup owner and
      // withhold the tick bound, even for an otherwise exclusive source.
      if (destinations.size() > 1)
        if (auto clock = matchClockToggle(function);
            clock && clock->startupStore)
          if (auto initial = bit(clock->startupStore.getReference());
              initial && initial == bit(clock->store.getReference()))
            startingClocks.insert(*initial);
      auto source = input ? bit(input) : std::nullopt;
      auto target = output ? bit(output) : std::nullopt;
      if (pure && waits == 1 && source && target &&
          wait->getNumSuccessors() == 1 &&
          wait->getSuccessor(0) == wait->getBlock() && watched.size() == 1 &&
          bit(watched.front()) == source) {
        transfers.push_back({*source, *target, function.getOperation(), false,
                             inverted.value_or(false), exact});
        ++copyCount;
      }
      std::optional<ClockBit> cadence;
      bool uniform = !unsupportedWrite;
      function.walk([&, &function = function](Operation *op) {
        if (sim::isSuspensionOp(op)) {
          auto edge = dyn_cast<sim::SimSuspendEdgeOp>(op);
          auto source = edge ? bit(edge.getWatched()) : std::nullopt;
          uniform &= source && (!cadence || cadence == source) &&
                     op->getNumSuccessors() == 1;
          if (source)
            cadence = source;
        } else if (op != function.getOperation()) {
          // Unsummarized calls or nested regions may write behind a handle.
          // They cannot establish a per-activation write certificate.
          uniform &= op->getNumRegions() == 0 && !isa<CallOpInterface>(op) &&
                     !isa<sim::SimCallOp, sim::SimClassDirectCallOp,
                          sim::SimClassVirtualCallOp>(op);
          if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op))
            uniform &= !nba.getDelay();
        }
      });
      if (!uniform || !cadence || destinations.empty())
        continue;
      SmallVector<ClockBit> candidates;
      for (const auto &entry : destinations)
        candidates.push_back(entry.second);
      llvm::sort(candidates);
      candidates.erase(std::unique(candidates.begin(), candidates.end()),
                       candidates.end());
      // Count every overlapping write, including wider stores and dynamic
      // selections through another view of a candidate's physical root.
      auto single = proveSingleWrites(function, writeRanges, candidates);
      for (auto [index, candidate] : llvm::enumerate(candidates))
        if (single[index]) {
          transfers.push_back(
              {*cadence, candidate, function.getOperation(), true});
          ++cadenceCount;
        }
    }
  });

  auto overlaps = [](ClockBit bit, const Writer &writer) {
    return bit.second >= writer.low && bit.second - writer.low < writer.width;
  };
  auto mayWriteThroughDPI = [&](ClockBit bit) {
    auto found = exportWriters.find(bit.first);
    return unknownWriter || (found != exportWriters.end() &&
                             llvm::any_of(found->second, [&](auto range) {
                               return bit.second >= range.first &&
                                      bit.second - range.first < range.second;
                             }));
  };
  // A nonsuspending initial procedure runs once (IEEE 1800-2023 9.2.1).
  // Its stores and same-slot NBAs settle in the initial drain. A delayed
  // update can outlive the procedure (IEEE 1800-2023 4.4.2.4).
  auto startupStore = [](const Writer &writer) {
    auto actor = dyn_cast<sim::SimFuncOp>(writer.owner);
    return isa_and_nonnull<sim::SimRefStoreOp, sim::SimNBAEnqueueOp>(
               writer.update) &&
           actor &&
           actor.getEntryKind() == sim::EntryKind::Initial &&
           hasFiniteControlFlow(actor.getBody());
  };
  auto exclusive = [&](ClockBit bit, Operation *owner,
                       bool afterStartup = false) {
    return !mayWriteThroughDPI(bit) &&
           llvm::all_of(writers[bit.first], [&](const Writer &writer) {
             return !overlaps(bit, writer) || writer.owner == owner ||
                    (afterStartup && startupStore(writer));
           });
  };
  if (native::has<native::DebugTiming>(module))
    for (const auto &seed : seeds)
      for (const auto &writer : writers[seed.bit.first])
        if (overlaps(seed.bit, writer) && writer.owner != seed.writer)
          llvm::errs() << "talos clock writer conflict: state="
                       << seed.bit.first << " owner="
                       << (isa<sim::SimFuncOp>(writer.owner)
                               ? cast<sim::SimFuncOp>(writer.owner).getSymName()
                               : writer.owner->getName().getStringRef())
                       << '\n';
  auto &facts = result.waveforms;
  DenseMap<ClockBit, SmallVector<unsigned>> dependents;
  llvm::DenseSet<ClockBit> modeled;
  llvm::SmallSetVector<ClockBit, 32> worklist;
  auto join = [&](ClockBit bit, ClockFact fact) {
    auto &current = facts[bit];
    auto next = ClockFact::join(current, fact);
    if (!(current == next)) {
      current = next;
      worklist.insert(bit);
    }
  };
  for (auto [index, transfer] : llvm::enumerate(transfers)) {
    modeled.insert(transfer.target);
    dependents[transfer.source].push_back(index);
    facts.try_emplace(transfer.source);
    facts.try_emplace(transfer.target);
    if ((!transfer.cadence && startingClocks.contains(transfer.source)) ||
        !exclusive(transfer.target, transfer.owner))
      join(transfer.target, {ClockFact::Kind::Unknown});
    else if (!transfer.cadence && transfer.exact &&
             !mayWriteThroughDPI(transfer.source))
      copies.try_emplace(transfer.target,
                         ClockOrigin{transfer.source, transfer.inverted});
  }
  for (const auto &seed : seeds) {
    modeled.insert(seed.bit);
    if (seed.period && exclusive(seed.bit, seed.writer, /*afterStartup=*/true))
      result.exclusiveAfterStartup.insert(seed.bit);
    join(seed.bit,
         seed.period && exclusive(seed.bit, seed.writer)
             ? ClockFact{ClockFact::Kind::Periodic, seed.bit, seed.period}
             : ClockFact{ClockFact::Kind::Unknown});
  }
  for (auto [bit, constant] : initialConstants)
    if (!mayWriteThroughDPI(bit) &&
        llvm::none_of(writers[bit.first],
                      [&, &bit = bit](const Writer &writer) {
                        return overlaps(bit, writer);
                      })) {
      modeled.insert(bit);
      join(bit, constant);
    }
  // Unmodeled inputs are top, not bottom. Bottom is reserved for cycles whose
  // equations have not received information, so it cannot certify a clock.
  for (auto &entry : facts) {
    if (!modeled.contains(entry.first))
      join(entry.first, {ClockFact::Kind::Unknown});
  }
  while (!worklist.empty()) {
    ClockBit bit = worklist.pop_back_val();
    for (unsigned index : dependents[bit]) {
      const auto &transfer = transfers[index];
      ClockFact fact = lookup(bit);
      if (transfer.cadence && fact.hasTickBound())
        fact.kind = ClockFact::Kind::TickDriven;
      if (transfer.inverted) {
        if (fact.kind == ClockFact::Kind::Periodic)
          fact.inverted = !fact.inverted;
        else if (fact.kind == ClockFact::Kind::Constant)
          fact = fact.constant & 2 ? ClockFact{ClockFact::Kind::Unknown}
                                   : ClockFact{ClockFact::Kind::Constant,
                                               {},
                                               0,
                                               uint8_t(fact.constant ^ 1)};
      }
      // A constant trigger does not imply its consumer's initial output value.
      if (transfer.cadence && fact.kind == ClockFact::Kind::Constant)
        fact = {ClockFact::Kind::Unknown};
      join(transfer.target, fact);
    }
  }
  if (writerIndex) {
    for (auto &[handle, ranges] : exportWriters)
      for (auto [low, width] : ranges)
        writers[handle].push_back({nullptr, low, width});
    writerIndex->byHandle = std::move(writers);
    writerIndex->unknownWriter = unknownWriter;
  }
}

std::optional<ClockOrigin>
ClockInferenceAnalysis::getCopySource(ClockBit bit) const {
  auto copy = copies.find(bit);
  if (copy == copies.end())
    return std::nullopt;
  return copy->second;
}

ClockOrigin ClockInferenceAnalysis::getOrigin(ClockBit bit) const {
  ClockOrigin origin{bit, false};
  llvm::DenseSet<ClockBit> visited;
  while (visited.insert(origin.bit).second) {
    auto copy = copies.find(origin.bit);
    if (copy == copies.end())
      return origin;
    origin = {copy->second.bit, origin.inverted != copy->second.inverted};
  }
  // A copy cycle has no external source.
  return {bit, false};
}

std::optional<ClockBit>
ClockInferenceAnalysis::getBit(const HandleFact &fact) const {
  if (fact.dynamic)
    return std::nullopt;
  auto range = physicalRange(layout, fact);
  if (!range || range->second != 1)
    return std::nullopt;
  const Bound *bound = boundAt(boundsByOffset, range->first);
  return bound ? std::optional<ClockBit>{{bound->handleID, range->first}}
               : std::nullopt;
}

ClockFact ClockInferenceAnalysis::lookup(ClockBit bit) const {
  const auto &facts = result.waveforms;
  auto found = facts.find(bit);
  return found == facts.end() ? ClockFact{ClockFact::Kind::Unknown}
                              : found->second;
}

std::optional<ClockBit>
getPhysicalBit(sim::SimFuncOp function, Value reference,
               const NativeStateLayoutAnalysis &layout) {
  // Resolve a fixed packed subelement back to its physical root. Multiple
  // periodic generators may occupy distinct bits of the same descriptor;
  // the clock identity therefore includes this exact packed offset.
  Value physicalReference = reference;
  uint64_t localBitOffset = 0;
  while (auto view =
             physicalReference.getDefiningOp<sim::SimRefSubelementOp>()) {
    Type type = cast<sim::RefType>(view.getInput().getType()).getElementType();
    for (int64_t index : view.getIndices()) {
      if (index < 0)
        return std::nullopt;
      auto child = sim::getAggregateProvenanceSubelement(
          type, static_cast<unsigned>(index));
      if (!child || child->first > UINT64_MAX - localBitOffset)
        return std::nullopt;
      localBitOffset += child->first;
      type = sim::getAggregateElementType(type, static_cast<unsigned>(index));
    }
    physicalReference = view.getInput();
  }
  auto argument = dyn_cast<BlockArgument>(physicalReference);
  auto storage = physicalReference.getDefiningOp<sim::SimContextStorageOp>();
  if ((!argument || argument.getOwner() != &function.getBody().front()) &&
      !storage)
    return std::nullopt;
  if (storage && (function.getBody().front().getNumArguments() == 0 ||
                  storage.getExecutionContext() !=
                      function.getBody().front().getArgument(0)))
    return std::nullopt;
  std::optional<uint64_t> descriptor;
  if (argument) {
    auto attribute = function.getArgAttrOfType<IntegerAttr>(
        argument.getArgNumber(), sim::metadata::DescriptorId::getNameStr());
    if (attribute)
      descriptor = attribute.getInt();
    if (auto low = function.getArgAttrOfType<IntegerAttr>(
            argument.getArgNumber(),
            sim::metadata::DescriptorLow::getNameStr())) {
      if (low.getValue().isNegative() || low.getValue().getActiveBits() > 64 ||
          low.getUInt() > UINT64_MAX - localBitOffset)
        return std::nullopt;
      localBitOffset += low.getUInt();
    }
  } else {
    descriptor = storage.getId();
  }
  if (!descriptor)
    return std::nullopt;
  // Nets and variables have descriptors of their own.
  const auto &offsets = isa<sim::NetType>(physicalReference.getType())
                            ? layout.netOffsets
                            : layout.storageOffsets;
  auto rootOffset = offsets.find(*descriptor);
  if (rootOffset == offsets.end() ||
      localBitOffset > UINT64_MAX - rootOffset->second)
    return std::nullopt;
  uint64_t bitOffset = rootOffset->second + localBitOffset;
  auto bound = llvm::find_if(layout.bounds, [&](const auto &candidate) {
    return candidate.offset <= bitOffset &&
           bitOffset - candidate.offset < candidate.width;
  });
  if (bound == layout.bounds.end())
    return std::nullopt;
  return ClockBit{bound->handleID, bitOffset};
}

} // namespace talos::analysis
