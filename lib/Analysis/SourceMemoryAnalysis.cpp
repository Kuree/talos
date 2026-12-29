#include "talos/Analysis/SourceMemoryAnalysis.h"
#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Analysis/DataFlow/DenseAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Dominance.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Analysis/OrderedDenseAnalysis.h"
#include "talos/Analysis/PersistentIntMap.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/MapVector.h"

using namespace mlir;
namespace talos::analysis {
namespace {
// Identity distinguishes two exact dynamically selected addresses whose
// may-access hulls overlap. The hull is used for kills, never for equality.
using Range = std::tuple<Value, uint64_t, uint64_t, uint64_t, Type, unsigned>;
/// SSA names known to equal a location's contents: the oldest, and the newest
/// when it differs. Each is defined on every live path to the program point,
/// so both dominate it and the oldest dominates the newest. Keeping only these
/// two bounds the work per location; a name dropped in between would only be
/// forwarded to the oldest anyway.
struct Names {
  Value oldest, newest;
  bool contains(Value name) const {
    return name && (name == oldest || name == newest);
  }
  /// The names that `other` has too.
  Names intersect(const Names &other) const {
    Value first = other.contains(oldest) ? oldest : Value{};
    Value second = other.contains(newest) ? newest : Value{};
    return first ? Names{first, second} : Names{second, Value{}};
  }
  bool operator==(const Names &other) const {
    return oldest == other.oldest && newest == other.newest;
  }
};
/// A position in the storage: the ordinal of the root or local slot, and the
/// bit offset in it.
using Position = std::pair<unsigned, uint64_t>;
/// One range that the function accesses. Locations are numbered in the order
/// of their storage.
struct Location {
  enum Flag : unsigned {
    /// The address is an SSA value that is not a local slot.
    Selected = 1,
    /// The expressions of waits may write the location.
    Observed = 2
  };
  Range range;
  Position begin, end;
  unsigned flags = 0;
};
/// The known contents of a location.
struct Contents {
  Names names;
  Position begin, end;
  unsigned flags;
  bool operator==(const Contents &other) const {
    return names == other.names && begin == other.begin && end == other.end &&
           flags == other.flags;
  }
};
/// The extent and the flags of a group of locations. A write finds the
/// locations that it kills without a visit to the others.
struct Extent {
  Position begin, end;
  unsigned flags = 0;
  static Extent of(const Contents &contents) {
    return {contents.begin, contents.end, contents.flags};
  }
  static Extent merge(const Extent &a, const Extent &b) {
    return {std::min(a.begin, b.begin), std::max(a.end, b.end),
            a.flags | b.flags};
  }
};
/// The known contents by the number of the location. There is one state for
/// each operation, and a fused body has thousands of locations, so the states
/// share what they have in common.
class Memory {
  PersistentIntMap<Contents, Extent> map;

public:
  void set(unsigned key, const Location &location, Names names) {
    map.insert(key, {names, location.begin, location.end, location.flags});
  }
  Names lookup(unsigned key) const {
    const Contents *found = map.find(key);
    return found ? found->names : Names{};
  }
  /// The oldest name of a location's contents, or null if none is known.
  Value lookupOldest(unsigned key) const { return lookup(key).oldest; }
  void clear() { map.clear(); }
  /// Forgets the locations that share a bit with `location`.
  void eraseOverlapping(const Location &location) {
    map.eraseIf([&](const Extent &extent, const uint64_t *) {
      return extent.begin < location.end && location.begin < extent.end;
    });
  }
  /// Forgets the locations with `flag` for which `drop(number)` holds.
  void eraseFlagged(unsigned flag,
                    llvm::function_ref<bool(unsigned)> drop = {}) {
    map.eraseIf([&](const Extent &extent, const uint64_t *key) {
      return (extent.flags & flag) && (!key || !drop || drop(*key));
    });
  }
  /// Keeps only the names that `other` has too. Returns whether any was lost.
  bool intersectWith(const Memory &other) {
    return map.intersectWith(
        other.map,
        [](const Contents &mine,
           const Contents &theirs) -> std::optional<Contents> {
          Contents common = mine;
          common.names = mine.names.intersect(theirs.names);
          return common.names.oldest ? std::optional(common) : std::nullopt;
        });
  }
  size_t size() const { return map.size(); }
};
/// The locations of a function's references.
struct Locations {
  SmallVector<Location, 0> table;
  DenseMap<Value, unsigned> references;
  DenseMap<Range, unsigned> numbers;
  std::optional<unsigned> find(Value reference) const {
    auto found = references.find(reference);
    return found == references.end() ? std::nullopt
                                     : std::optional(found->second);
  }
};
class MemoryLattice final : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  Memory values;
  /// A join keeps, per location, only the names known on every incoming
  /// path; a location left without one is unknown.
  ChangeResult merge(Memory incoming) {
    if (!reachable) {
      reachable = true;
      values = std::move(incoming);
      return ChangeResult::Change;
    }
    return values.intersectWith(incoming) ? ChangeResult::Change
                                          : ChangeResult::NoChange;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const MemoryLattice &>(rhs);
    return other.reachable ? merge(other.values) : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override { os << values.size(); }
};
class MemoryDataflow final
    : public OrderedDenseForwardDataFlowAnalysis<MemoryLattice> {
public:
  MemoryDataflow(DataFlowSolver &solver, const Locations &locations,
                 const DenseSet<Value> &sharedLocals, bool canonicalWrites,
                 DominanceInfo &dominance)
      : OrderedDenseForwardDataFlowAnalysis(solver), locations(locations),
        sharedLocals(sharedLocals), canonicalWrites(canonicalWrites),
        dominance(dominance) {}
  LogicalResult visitOperation(Operation *op, const MemoryLattice &before,
                               MemoryLattice *after) override {
    if (!before.reachable)
      return success();
    Memory next = before.values;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(op)) {
      // The load's result becomes the newest name of the contents. Keeping
      // the oldest too, rather than only one of them, lets a join keep a name
      // all of its predecessors share (a loop header, a re-read below a
      // branch) and keeps an optimistic first visit from leaving a name the
      // settled visit lacks.
      if (auto key = locations.find(load.getReference())) {
        Names names = next.lookup(*key);
        if (!names.oldest)
          names.oldest = load.getResult();
        else
          names.newest =
              names.oldest == load.getResult() ? Value{} : load.getResult();
        next.set(*key, locations.table[*key], names);
      }
    } else if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
      auto key = locations.find(store.getReference());
      if (!key) {
        next.clear();
      } else {
        const Location &location = locations.table[*key];
        bool local = std::get<5>(location.range);
        if (local || canonicalWrites) {
          next.eraseOverlapping(location);
          next.set(*key, location, {store.getValue(), {}});
        } else {
          next.clear();
        }
        if (!local || sharedLocals.contains(std::get<0>(location.range)))
          next.eraseFlagged(Location::Observed);
      }
    } else if (auto allocation = dyn_cast<sim::SimRefAllocOp>(op)) {
      if (auto key = locations.find(allocation.getResult()))
        next.set(*key, locations.table[*key],
                 {allocation.getInitialValue(), {}});
    } else if (!isMemoryEffectFree(op)) {
      next.clear();
    }
    propagateIfChanged(after, after->merge(std::move(next)));
    return success();
  }
  void visitCallControlFlowTransfer(CallOpInterface call,
                                    dataflow::CallControlFlowAction,
                                    const MemoryLattice &before,
                                    MemoryLattice *after) override {
    (void)visitOperation(call, before, after);
  }
  void visitBlockTransfer(Block *block, ProgramPoint *, Block *,
                          const MemoryLattice &before,
                          MemoryLattice *after) override {
    if (!before.reachable)
      return;
    Memory next = before.values;
    // A dominating reference keeps its exact SSA address binding through
    // branches and inner loops. Entering its defining block can recompute the
    // reference (or rebind a block argument), so discard that snapshot there.
    // Bounds prove validity, not identity across a loop backedge (LRM 7.4.5).
    next.eraseFlagged(Location::Selected, [&](unsigned key) {
      Value identity = std::get<0>(locations.table[key].range);
      Block *binding = identity.getParentBlock();
      return binding == block || !dominance.dominates(binding, block);
    });
    propagateIfChanged(after, after->merge(std::move(next)));
  }

private:
  void setToEntryState(MemoryLattice *state) override {
    propagateIfChanged(state, state->merge(Memory{}));
  }
  const Locations &locations;
  /// The local slots that something else holds a reference to.
  const DenseSet<Value> &sharedLocals;
  bool canonicalWrites;
  DominanceInfo &dominance;
};
/// Whether anything but a load, a store or a selection uses `reference`.
static bool isShared(Value reference) {
  return llvm::any_of(reference.getUses(), [](OpOperand &use) {
    Operation *user = use.getOwner();
    if (isa<sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
            sim::SimRefExtractOp, sim::SimRefDynExtractOp>(user))
      return isShared(user->getResult(0));
    if (auto store = dyn_cast<sim::SimRefStoreOp>(user))
      return use.get() != store.getReference();
    return !isa<sim::SimRefLoadOp, sim::SimRefReleaseOwnerOp>(user);
  });
}
/// Numbers the distinct ranges in the order of their storage.
static Locations number(const llvm::MapVector<Value, Range> &ranges,
                        const DenseSet<Value> &sharedLocals,
                        const ObserverWriteAnalysis *observers) {
  Locations locations;
  DenseMap<Value, unsigned> slots;
  DenseMap<uint64_t, unsigned> roots;
  unsigned storages = 0;
  for (const auto &[reference, range] : ranges) {
    if (!locations.numbers.try_emplace(range, 0).second)
      continue;
    const auto &[identity, root, low, width, type, local] = range;
    unsigned &storage = local ? slots[identity] : roots[root];
    if (!storage)
      storage = ++storages;
    Location location{range, {storage, low}, {storage, low + width}};
    if (!local && identity)
      location.flags |= Location::Selected;
    // IEEE 1800-2023 9.4.2, 9.4.3: a store that others can see may make the
    // runtime evaluate the expressions of waits before it returns, and these
    // may write.
    if (observers && observers->any() &&
        (local ? observers->mayWriteUnknown() && sharedLocals.contains(identity)
               : observers->mayWrite(schedule::ComputeResourceKind::Storage,
                                     root)))
      location.flags |= Location::Observed;
    locations.table.push_back(location);
  }
  llvm::stable_sort(locations.table, [](const Location &a, const Location &b) {
    return std::tie(a.begin, a.end) < std::tie(b.begin, b.end);
  });
  for (auto [index, location] : llvm::enumerate(locations.table))
    locations.numbers[location.range] = index;
  for (const auto &[reference, range] : ranges)
    locations.references[reference] = locations.numbers.lookup(range);
  return locations;
}
} // namespace
SourceMemoryAnalysis::SourceMemoryAnalysis(
    sim::SimFuncOp function, bool canonicalWrites,
    const HandleDataflowAnalysis *designHandles,
    const ObserverWriteAnalysis *observers) {
  auto handles = designHandles
                     ? designHandles->analyze(function)
                     : HandleDataflowAnalysis(function).analyze(function);
  std::optional<ObserverWriteAnalysis> ownObservers;
  auto design = function->getParentOfType<sim::SimDesignOp>();
  if (!observers && design) {
    ownObservers.emplace(design, designHandles
                                     ? *designHandles
                                     : HandleDataflowAnalysis(design));
    observers = &*ownObservers;
  }
  llvm::MapVector<Value, Range> ranges;
  DenseSet<Value> sharedLocals;
  auto collect = [&](Value reference) {
    Type type = cast<sim::RefType>(reference.getType()).getElementType();
    if (reference.getDefiningOp<sim::SimRefAllocOp>()) {
      // An exact local slot, never an invalid or partially clipped selector.
      if (ranges.try_emplace(reference, reference, 0, 0, 1, type, true)
              .second &&
          observers && observers->any() && isShared(reference))
        sharedLocals.insert(reference);
      return;
    }
    auto fact = handles.facts.find(reference);
    auto certificate = handles.certificates.find(reference);
    if (fact == handles.facts.end() || !fact->second.descriptor ||
        fact->second.resource != schedule::ComputeResourceKind::Storage ||
        certificate == handles.certificates.end() ||
        certificate->second.clipped)
      return;
    const auto &range = fact->second;
    uint64_t width = range.width ? range.width : range.rootWidth;
    auto actualWidth = sim::getProvenanceSpan(reference.getType());
    if (width && range.low <= range.rootWidth &&
        width <= range.rootWidth - range.low && actualWidth &&
        ((!range.dynamic && width == *actualWidth) ||
         (range.dynamic && certificate->second.inBounds &&
          *actualWidth <= width)))
      ranges.try_emplace(reference, range.dynamic ? reference : Value{},
                         *range.descriptor, range.low, width, type, false);
  };
  function.walk([&](Operation *op) {
    Value reference;
    if (auto load = dyn_cast<sim::SimRefLoadOp>(op))
      reference = load.getReference();
    else if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
      reference = store.getReference();
    while (reference) {
      collect(reference);
      Operation *view = reference.getDefiningOp();
      reference =
          isa_and_nonnull<sim::SimRefSubelementOp, sim::SimRefArrayElementOp,
                          sim::SimRefExtractOp, sim::SimRefDynExtractOp>(view)
              ? view->getOperand(0)
              : Value{};
    }
  });
  const Locations locations = number(ranges, sharedLocals, observers);
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  DominanceInfo dominance(function);
  solver.load<dataflow::DeadCodeAnalysis>();
  solver.load<dataflow::SparseConstantPropagation>();
  solver.load<MemoryDataflow>(locations, sharedLocals, canonicalWrites,
                              dominance);
  if (failed(solver.initializeAndRun(function)))
    return;
  function.walk([&](sim::SimRefLoadOp load) {
    auto key = locations.find(load.getReference());
    const auto *before =
        solver.lookupState<MemoryLattice>(solver.getProgramPointBefore(load));
    if (key && before && before->reachable)
      if (Value previous = before->values.lookupOldest(*key);
          previous && previous != load.getResult())
        forwarded.try_emplace(load, previous);
    if (before && before->reachable) {
      Value parent;
      OpFoldResult offset;
      if (auto slice =
              load.getReference().getDefiningOp<sim::SimRefExtractOp>()) {
        parent = slice.getInput();
        offset = slice.getLowBitAttr();
      } else if (auto slice = load.getReference()
                                  .getDefiningOp<sim::SimRefDynExtractOp>()) {
        parent = slice.getInput();
        offset = slice.getLowBit();
      }
      if (parent && sim::getPackedScalarType(
                        cast<sim::RefType>(parent.getType()).getElementType()))
        if (auto key = locations.find(parent))
          if (Value snapshot = before->values.lookupOldest(*key))
            slices.try_emplace(load, SliceSnapshot{snapshot, offset});
    }
    // A field read may use a dominating whole-aggregate store even when the
    // aggregate address is dynamically selected. Match the parent's exact
    // address identity, never its may-alias hull. Intervening overlapping
    // writes and address rebinding have already killed that snapshot.
    if (before && before->reachable) {
      Value reference = load.getReference();
      SmallVector<int64_t> indices;
      while (auto field = reference.getDefiningOp<sim::SimRefSubelementOp>()) {
        Type type = field.getInput().getType().getElementType();
        bool representable = true;
        for (int64_t index : field.getIndices()) {
          auto packed = dyn_cast<sim::PackedUnionType>(type);
          if (isa<sim::UnpackedUnionType>(type) ||
              (packed && packed.getIsTagged())) {
            representable = false;
            break;
          }
          type = sim::getAggregateElementType(type, index);
        }
        // Tagged union reference access must retain its active-member check
        // (IEEE 1800-2023 7.3.2); this snapshot handles raw packed/array lanes.
        if (!representable)
          break;
        indices.insert(indices.begin(), field.getIndices().begin(),
                       field.getIndices().end());
        reference = field.getInput();
        auto parent = locations.find(reference);
        if (!parent)
          continue;
        if (Value snapshot = before->values.lookupOldest(*parent)) {
          subelements.try_emplace(load, SubelementSnapshot{snapshot, indices});
          break;
        }
      }
    }
    // A whole-array snapshot is also a relational certificate: distinct
    // physical arrays assigned that snapshot have equal contents in this
    // scope. Share the SSA value, never either array's address or identity.
    // Any possible overlapping write has already killed the whole snapshot.
    auto element =
        load.getReference().getDefiningOp<sim::SimRefArrayElementOp>();
    if (!element || !before || !before->reachable)
      return;
    auto parent = handles.facts.find(element.getInput());
    auto proof = handles.certificates.find(element.getInput());
    auto parentType = element.getInput().getType().getElementType();
    auto parentWidth = sim::getProvenanceSpan(parentType);
    if (!isa<sim::UnpackedArrayType>(parentType) || !parentWidth ||
        parent == handles.facts.end() || parent->second.dynamic ||
        !parent->second.descriptor || proof == handles.certificates.end() ||
        !proof->second.inBounds || proof->second.clipped ||
        parent->second.width != *parentWidth)
      return;
    auto &range = parent->second;
    Range whole{Value{},      *range.descriptor, range.low,
                *parentWidth, parentType,        false};
    auto number = locations.numbers.find(whole);
    if (number == locations.numbers.end())
      return;
    if (Value snapshot = before->values.lookupOldest(number->second))
      elements.try_emplace(load, ElementSnapshot{snapshot, element.getIndex()});
  });
}
uint64_t
forwardSourceMemoryLoads(sim::SimFuncOp function, bool canonicalWrites,
                         llvm::function_ref<bool(Operation *)> canForward,
                         const HandleDataflowAnalysis *designHandles,
                         const ObserverWriteAnalysis *observers) {
  SourceMemoryAnalysis memory(function, canonicalWrites, designHandles,
                              observers);
  DominanceInfo dominance(function);
  SmallVector<sim::SimRefLoadOp> loads;
  function.walk([&](sim::SimRefLoadOp load) { loads.push_back(load); });
  DenseMap<Value, Value> replacements;
  SmallVector<sim::SimRefLoadOp> forwarded;
  auto resolve = [&](Value value) {
    while (value && replacements.contains(value))
      value = replacements.lookup(value);
    return value;
  };
  for (auto load : loads) {
    if (canForward && !canForward(load))
      continue;
    Value previous = resolve(memory.getForwarded(load));
    OpBuilder builder(load);
    if (auto field = memory.getSubelementSnapshot(load)) {
      Value aggregate = resolve(field->aggregate);
      if (dominance.dominates(aggregate, load)) {
        previous = aggregate;
        for (int64_t index : field->indices) {
          Type type = sim::getAggregateElementType(previous.getType(), index);
          previous = isa<sim::PackedUnionType>(previous.getType())
                         ? sim::SimUnionExtractOp::create(
                               builder, load.getLoc(), type, previous, index)
                               .getResult()
                         : sim::SimAggregateExtractOp::create(
                               builder, load.getLoc(), type, previous, index)
                               .getResult();
        }
      }
    } else if (auto element = memory.getElementSnapshot(load)) {
      Value aggregate = resolve(element->aggregate);
      if (dominance.dominates(aggregate, load))
        previous = sim::SimArrayDynExtractOp::create(builder, load.getLoc(),
                                                     load.getType(), aggregate,
                                                     resolve(element->index));
    } else if (auto slice = memory.getSliceSnapshot(load)) {
      Value aggregate = resolve(slice->aggregate);
      if (dominance.dominates(aggregate, load)) {
        Type scalar = sim::getPackedScalarType(aggregate.getType());
        if (aggregate.getType() != scalar)
          aggregate = sim::SimPackedFlattenOp::create(builder, load.getLoc(),
                                                      scalar, aggregate);
        Value offset = resolve(dyn_cast<Value>(slice->offset));
        if (!offset) {
          auto constant = cast<IntegerAttr>(cast<Attribute>(slice->offset));
          offset = arith::ConstantOp::create(builder, load.getLoc(), constant);
        }
        Type result = sim::getPackedScalarType(load.getType());
        unsigned width = *sim::getPackedWidth(result);
        Type physical =
            isa<sim::LogicType>(scalar)
                ? Type(sim::LogicType::get(function.getContext(), width))
                : Type(builder.getIntegerType(width));
        if (isa<sim::LogicType>(scalar))
          previous = sim::SimLogicDynExtractOp::create(
              builder, load.getLoc(), physical, aggregate, offset);
        else
          previous = sim::SimBitsDynExtractOp::create(
              builder, load.getLoc(), physical, aggregate, offset);
        if (physical != result) {
          if (isa<sim::LogicType>(physical))
            previous = sim::SimLogicToBitsOp::create(builder, load.getLoc(),
                                                     result, previous);
          else
            previous = sim::SimLogicFromBitsOp::create(builder, load.getLoc(),
                                                       result, previous);
        }
        if (load.getType() != result)
          previous = sim::SimPackedUnflattenOp::create(
              builder, load.getLoc(), load.getType(), previous);
      }
    }
    if (!previous || previous.getType() != load.getType() ||
        !dominance.dominates(previous, load))
      continue;
    replacements.try_emplace(load.getResult(), previous);
    load.replaceAllUsesWith(previous);
    forwarded.push_back(load);
  }
  // The snapshot facts and replacement keys name load results. Erasing a load
  // inside the loop lets a newly built extract reuse its storage, and resolve
  // would then follow the stale entry to an unrelated value.
  for (auto load : forwarded)
    load.erase();
  return forwarded.size();
}
} // namespace talos::analysis
