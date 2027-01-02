//===- ForwardActivationState.cpp - Activation-local state in SSA ---------===//
//
// Within one activation, a read of state bits that the activation itself wrote
// or read earlier takes that SSA value instead of loading the state again. The
// writes are kept, so update events, change detection and observers see what
// they saw before; only reads disappear. An activation's statements run in
// order (IEEE 1800-2023 4.6) without interleaving (4.7) and blocking updates
// take effect at once (4.9.3), so the read would load exactly that value.
// This keeps a fused body's values in registers instead of round-tripping
// them through the state planes, where a wide load of bytes several narrower
// stores just wrote cannot be forwarded by the CPU.
//
// The runtime evaluates the expressions of waits that write while it publishes
// a change (ObserverWriteAnalysis): what they may write is read again after a
// write or an event trigger.
//
//===----------------------------------------------------------------------===//

#include "../../../Conversion/SimulationToSchedule/NativePipeline.h"
#include "talos/Analysis/ContributionMirrorAnalysis.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/ObserverWriteAnalysis.h"
#include "talos/Analysis/OrderedDenseAnalysis.h"
#include "talos/Analysis/PersistentIntMap.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/Transforms/Passes.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationResources.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"

#include "mlir/Analysis/DataFlow/ConstantPropagationAnalysis.h"
#include "mlir/Analysis/DataFlow/DeadCodeAnalysis.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "mlir/Pass/PassManager.h"
#include "llvm/ADT/Statistic.h"

#include <atomic>
#include <memory>

namespace talos {
#define GEN_PASS_DEF_TALOSSIMFORWARDACTIVATIONSTATEPASS
#define GEN_PASS_DEF_FORWARDACTIVATIONSTATEFUNCTIONPASS
#include "talos/Dialect/Schedule/Transforms/Passes.h.inc"
} // namespace talos

using namespace mlir;

namespace talos {
namespace {

/// A design root: a net (true) or a variable (false), and its descriptor.
using RootKey = std::pair<bool, uint64_t>;

/// Root bits [low, high) hold bits [valueLow, valueLow + high - low) of the
/// packed scalar form of `value`. `low` is part of the key.
struct Entry {
  uint64_t high;
  Value value;
  uint64_t valueLow;
  bool operator==(const Entry &other) const {
    return high == other.high && value == other.value &&
           valueLow == other.valueLow;
  }
};
/// The known bits by root and first bit; the entries of a root are disjoint.
/// Persistent, so a program point shares every entry its operation leaves
/// alone with the point before, also those of the same root.
using State = analysis::PersistentIntMap<Entry>;
constexpr unsigned lowBits = 40, descriptorBits = 23;
constexpr uint64_t lowMask = (uint64_t(1) << lowBits) - 1;
constexpr uint64_t netKey = uint64_t(1) << 63;
/// The key of the first bit of `root`. Nothing is known about a root without
/// a key.
std::optional<uint64_t> baseOf(RootKey root) {
  if (root.second >> descriptorBits)
    return std::nullopt;
  return (root.first ? netKey : 0) | root.second << lowBits;
}
/// Calls `fn(low, entry)` for each entry of the root at `base` that overlaps
/// [low, high), in ascending order.
template <typename Fn>
void forEachOverlap(const State &state, uint64_t base, uint64_t low,
                    uint64_t high, Fn fn) {
  if (low >= high || low > lowMask)
    return;
  if (low)
    if (auto before = state.findAtOrBefore(base | (low - 1));
        before && before->first >= base && before->second->high > low)
      fn(before->first - base, *before->second);
  state.forEachIn(
      base | low, base | std::min(high - 1, lowMask),
      [&](uint64_t key, const Entry &entry) { fn(key - base, entry); });
}

/// Must-information at one program point: the root bits whose current value
/// is a known SSA value on every path that reaches it.
class KnownLattice final : public dataflow::AbstractDenseLattice {
public:
  using AbstractDenseLattice::AbstractDenseLattice;
  bool reachable = false;
  State state;

  ChangeResult merge(const State &incoming) {
    if (!reachable) {
      reachable = true;
      state = incoming;
      return ChangeResult::Change;
    }
    if (state.sameAs(incoming))
      return ChangeResult::NoChange;
    // Keep only facts that hold on both paths. A value present on every
    // incoming path is defined on every path, so it dominates this point.
    bool changed = state.intersectWith(
        incoming, [](const Entry &mine, const Entry &theirs) {
          return mine == theirs ? std::optional(mine) : std::nullopt;
        });
    return changed ? ChangeResult::Change : ChangeResult::NoChange;
  }
  ChangeResult join(const AbstractDenseLattice &rhs) override {
    const auto &other = static_cast<const KnownLattice &>(rhs);
    return other.reachable ? merge(other.state) : ChangeResult::NoChange;
  }
  void print(raw_ostream &os) const override {
    os << (reachable ? state.size() : 0) << " ranges";
  }
};

/// Design facts every function's forwarding reads: built once per design and
/// shared, read-only, by the function passes.
struct StateForwardingFacts {
  explicit StateForwardingFacts(sim::SimDesignOp design) {
    Block &body = design.getBody().front();
    for (auto driver : body.getOps<sim::SimDriverDeclOp>()) {
      driverNets[driver.getId()] = driver.getNetId();
      if (sim::has<sim::metadata::ContributionMirrorsNet>(driver))
        mirrorNets[driver.getId()] = driver.getNetId();
    }
    // IEEE 1800-2023 23.3.3.7: connected nets are one simulated net, so a
    // write of any member changes the others' bits.
    for (auto connection : body.getOps<sim::SimNetConnectDeclOp>()) {
      connectedNets.insert(connection.getLhsNetId());
      connectedNets.insert(connection.getRhsNetId());
    }
    // 28.8, 4.9.5: a drive in a design with pass switches resolves the
    // switch channels at once, changing nets other than the driven one.
    netsKnown = body.getOps<sim::SimPassSwitchDeclOp>().empty();
    // Each function pass derives its own handles, which reads only that
    // function, so the derivation runs in parallel with the forwarding.
    handles = std::make_unique<analysis::HandleDataflowAnalysis>(design);
    observers =
        std::make_unique<analysis::ObserverWriteAnalysis>(design, *handles);
  }

  /// Net of every driver, and of the contribution mirrors among them, whose
  /// lone strong contribution is the net's value.
  DenseMap<uint64_t, uint64_t> driverNets, mirrorNets;
  /// Nets merged with others; their bits are never known.
  DenseSet<uint64_t> connectedNets;
  /// Whether any net's bits may be known.
  bool netsKnown = true;
  std::unique_ptr<analysis::HandleDataflowAnalysis> handles;
  /// What the expressions of waits may write during a publication.
  std::unique_ptr<analysis::ObserverWriteAnalysis> observers;
};

std::optional<uint64_t> packedWidth(Type type) {
  if (isa<IntegerType, sim::LogicType>(type) || sim::isAggregateType(type))
    if (auto width = sim::getPackedWidth(type))
      return *width;
  return std::nullopt;
}

/// The width- and state-matched scalar of a packed value type (what
/// `packed.flatten` produces), or the type itself for a scalar.
Type scalarOf(Type type) {
  if (isa<IntegerType, sim::LogicType>(type))
    return type;
  if (sim::isAggregateType(type))
    return sim::getPackedScalarType(type);
  return {};
}

class KnownStateAnalysis final
    : public analysis::OrderedDenseForwardDataFlowAnalysis<KnownLattice> {
public:
  KnownStateAnalysis(DataFlowSolver &solver, const StateForwardingFacts &design,
                     const analysis::HandleFacts &facts)
      : OrderedDenseForwardDataFlowAnalysis(solver), design(design),
        facts(facts) {}

  LogicalResult visitOperation(Operation *op, const KnownLattice &before,
                               KnownLattice *after) override {
    if (!before.reachable)
      return success();
    propagateIfChanged(after, after->merge(transfer(op, before.state)));
    return success();
  }

private:
  void setToEntryState(KnownLattice *lattice) override {
    propagateIfChanged(lattice, lattice->merge(State()));
  }

  /// The root and bits a handle names, when its selection is static.
  std::optional<std::pair<RootKey, std::pair<uint64_t, uint64_t>>>
  sliceOf(Value handle) const {
    auto fact = facts.find(handle);
    if (fact == facts.end() || !fact->second.descriptor ||
        fact->second.dynamic || !fact->second.width)
      return std::nullopt;
    bool net = fact->second.resource == schedule::ComputeResourceKind::Net;
    if (!net && fact->second.resource != schedule::ComputeResourceKind::Storage)
      return std::nullopt;
    return std::make_pair(
        RootKey{net, *fact->second.descriptor},
        std::make_pair(fact->second.low,
                       fact->second.low + fact->second.width));
  }

  /// What is known after `op`. IEEE 1800-2023 9.4.2, 9.4.3: an operation that
  /// changes state or triggers an event may make the runtime evaluate the
  /// expressions of waits before it returns, and these may write.
  State transfer(Operation *op, const State &in) const {
    State out = transferAlone(op, in);
    if (!design.observers->any() || isMemoryEffectFree(op) ||
        isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op))
      return out;
    // One question for each root that has known bits.
    for (auto entry = out.findAtOrAfter(0); entry;) {
      uint64_t first = entry->first & ~lowMask, last = first | lowMask;
      if (design.observers->mayWrite(
              first & netKey ? schedule::ComputeResourceKind::Net
                             : schedule::ComputeResourceKind::Storage,
              (first & ~netKey) >> lowBits))
        out.eraseRange(first, last);
      if (last == UINT64_MAX)
        break;
      entry = out.findAtOrAfter(last + 1);
    }
    return out;
  }

  /// The same without what the expressions of waits write.
  State transferAlone(Operation *op, const State &in) const {
    // A suspension ends the activation: other processes, the scheduler and
    // the runtime may change any state before the next one.
    if (sim::isSuspensionOp(op))
      return State();
    State out = in;
    auto forget = [&](RootKey root, uint64_t low, uint64_t high) {
      auto base = baseOf(root);
      if (!base)
        return;
      // Drop every entry overlapping [low, high); keep the parts outside.
      SmallVector<std::pair<uint64_t, Entry>> outside;
      SmallVector<uint64_t> overlapping;
      forEachOverlap(
          out, *base, low, high, [&](uint64_t start, const Entry &entry) {
            overlapping.push_back(*base | start);
            if (start < low)
              outside.push_back(
                  {start, Entry{low, entry.value, entry.valueLow}});
            if (entry.high > high)
              outside.push_back({high, Entry{entry.high, entry.value,
                                             entry.valueLow + (high - start)}});
          });
      for (uint64_t key : overlapping)
        out.erase(key);
      for (auto &[start, entry] : outside)
        out.insert(*base | start, entry);
    };
    auto forgetRoot = [&](RootKey root) {
      if (auto base = baseOf(root))
        out.eraseRange(*base, *base | lowMask);
    };
    auto forgetKind = [&](bool net) {
      out.eraseRange(net ? netKey : 0, net ? UINT64_MAX : netKey - 1);
    };
    auto record = [&](RootKey root, uint64_t low, uint64_t high, Value value,
                      bool overwrite) {
      if (!scalarOf(value.getType()) ||
          (root.first &&
           (!design.netsKnown || design.connectedNets.contains(root.second))))
        return forget(root, low, high);
      auto base = baseOf(root);
      if (!base || low >= high)
        return;
      if (high > lowMask)
        return forget(root, low, high);
      if (overwrite) {
        forget(root, low, high);
        out.insert(*base | low, Entry{high, value, 0});
        return;
      }
      // A read fills only the bits no earlier fact already names.
      SmallVector<std::pair<uint64_t, uint64_t>> gaps;
      uint64_t cursor = low;
      forEachOverlap(out, *base, low, high,
                     [&](uint64_t start, const Entry &entry) {
                       if (start > cursor)
                         gaps.push_back({cursor, start});
                       cursor = std::max(cursor, entry.high);
                     });
      if (cursor < high)
        gaps.push_back({cursor, high});
      for (auto [start, stop] : gaps)
        out.insert(*base | start, Entry{stop, value, start - low});
    };

    if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op)) {
      auto target = analysis::getStaticDriveTarget(op, drive.getDriver());
      auto width = packedWidth(drive.getValue().getType());
      if (target.id && target.low && width) {
        auto net = design.driverNets.find(*target.id);
        if (net != design.driverNets.end()) {
          RootKey root{true, net->second};
          // IEEE 1800-2023 6.6.1, Table 6-2: a lone strong contribution
          // resolves to its own value, so the net now holds the driven bits.
          if (design.mirrorNets.count(*target.id))
            record(root, *target.low, *target.low + *width, drive.getValue(),
                   true);
          else
            forget(root, *target.low, *target.low + *width);
          return out;
        }
      }
      if (auto slice = sliceOf(drive.getDriver()))
        forgetRoot(slice->first);
      else
        forgetKind(true);
      return out;
    }
    if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
      if (auto slice = sliceOf(store.getReference());
          slice && !slice->first.first)
        record(slice->first, slice->second.first, slice->second.second,
               store.getValue(), true);
      else if (auto fact = facts.find(store.getReference());
               fact != facts.end() && fact->second.descriptor &&
               fact->second.resource == schedule::ComputeResourceKind::Storage)
        forgetRoot({false, *fact->second.descriptor});
      else if (auto fact = facts.find(store.getReference());
               fact != facts.end() &&
               fact->second.resource == schedule::ComputeResourceKind::Local)
        ; // Activation-local storage is not design state.
      else
        forgetKind(false);
      return out;
    }
    if (auto read = dyn_cast<sim::SimNetReadOp>(op)) {
      if (auto slice = sliceOf(read.getNet()); slice && slice->first.first)
        record(slice->first, slice->second.first, slice->second.second,
               read.getResult(), false);
      return out;
    }
    if (auto load = dyn_cast<sim::SimRefLoadOp>(op)) {
      if (auto slice = sliceOf(load.getReference());
          slice && !slice->first.first)
        record(slice->first, slice->second.first, slice->second.second,
               load.getResult(), false);
      return out;
    }
    // Everything else: operations that cannot write design state keep the
    // facts; any possible write forgets what it may change.
    if (isMemoryEffectFree(op) && op->getNumRegions() == 0)
      return in;
    auto effects = dyn_cast<MemoryEffectOpInterface>(op);
    if (!effects || op->getNumRegions() != 0)
      return State();
    SmallVector<MemoryEffects::EffectInstance> instances;
    effects.getEffects(instances);
    for (const auto &instance : instances) {
      if (isa<MemoryEffects::Read>(instance.getEffect()))
        continue;
      SideEffects::Resource *resource = instance.getResource();
      if (resource == sim::NetResource::get() ||
          resource == sim::StorageResource::get()) {
        bool net = resource == sim::NetResource::get();
        if (Value handle = instance.getValue())
          if (auto slice = sliceOf(handle);
              slice && slice->first.first == net) {
            forget(slice->first, slice->second.first, slice->second.second);
            continue;
          }
        forgetKind(net);
        continue;
      }
      // IEEE 1800-2023 35.5.3: a context import may call exported subroutines
      // or VPI, which may write any state.
      if (resource == sim::ExternalResource::get() &&
          analysis::mayRunForeignDesignCode(op, /*contextOnly=*/true))
        return State();
      // Writes to the scheduler, heap, I/O and other runtime resources do
      // not change design state now; NBA updates apply in a later region
      // (4.9.4). An unnamed resource may be anything.
      if (resource == SideEffects::DefaultResource::get() ||
          resource == SideEffects::AutomaticAllocationScopeResource::get())
        return State();
    }
    return out;
  }

  const StateForwardingFacts &design;
  const analysis::HandleFacts &facts;
};

/// Takes no operation's result for a constant, so that every branch stays open
/// both ways.
class OpenBranchAnalysis final : public dataflow::SparseConstantPropagation {
public:
  using SparseConstantPropagation::SparseConstantPropagation;

  LogicalResult visitOperation(
      Operation *, ArrayRef<const dataflow::Lattice<dataflow::ConstantValue> *>,
      ArrayRef<dataflow::Lattice<dataflow::ConstantValue> *> results) override {
    setAllToEntryStates(results);
    return success();
  }
};

/// Whether bits [low, low + width) of the scalar form of `value` can be
/// materialized as `type`, which needs the same representation.
bool canMaterialize(Value value, uint64_t low, uint64_t width, Type type) {
  Type scalar = scalarOf(value.getType());
  Type target = scalarOf(type);
  if (!scalar || !target ||
      isa<IntegerType>(scalar) != isa<IntegerType>(target))
    return false;
  auto scalarWidth = sim::getPackedWidth(scalar);
  auto targetWidth = sim::getPackedWidth(target);
  return scalarWidth && targetWidth && *targetWidth == width &&
         low + width <= *scalarWidth;
}

/// Bits [low, low + width) of the scalar form of `value`, as `type`; see
/// `canMaterialize`. Integer selections take the canonical shrui/trunci form
/// and logic ones `logic.extract`, as the frontend and canonicalizer build
/// them; later lowering assembles wide integers into words.
Value materialize(OpBuilder &builder, Location location, Value value,
                  uint64_t low, uint64_t width, Type type) {
  Type scalar = scalarOf(value.getType());
  Type target = scalarOf(type);
  Value bits = value;
  if (bits.getType() != scalar)
    bits = sim::SimPackedFlattenOp::create(builder, location, scalar, bits);
  if (low != 0 || width != *sim::getPackedWidth(scalar)) {
    if (auto integer = dyn_cast<IntegerType>(scalar)) {
      if (low)
        bits = arith::ShRUIOp::create(
            builder, location, bits,
            arith::ConstantOp::create(builder, location, integer,
                                      builder.getIntegerAttr(integer, low)));
      bits = arith::TruncIOp::create(builder, location, target, bits);
    } else {
      bits = sim::SimLogicExtractOp::create(builder, location, target, bits,
                                            builder.getI64IntegerAttr(low));
    }
  }
  if (bits.getType() != type)
    bits = sim::SimPackedUnflattenOp::create(builder, location, type, bits);
  return bits;
}

struct FunctionResult {
  uint64_t reads = 0, extracts = 0;
};

FunctionResult forwardFunction(sim::SimFuncOp function,
                               const StateForwardingFacts &design) {
  FunctionResult result;
  if (function.getBody().empty())
    return result;
  analysis::HandleDataflowResult handles = design.handles->analyze(function);
  // Calls are opaque: the callee may write any state (13.3, 13.4).
  DataFlowSolver solver(DataFlowConfig().setInterprocedural(false));
  solver.load<dataflow::DeadCodeAnalysis>();
  // A process keeps its planned suspensions even behind a branch that never
  // goes there, and the coroutine enters each continuation from its resume. A
  // value taken past such a wait has no slot in the planned frame.
  bool suspends = function
                      .walk([](Operation *op) {
                        return sim::isSuspensionOp(op) ? WalkResult::interrupt()
                                                       : WalkResult::advance();
                      })
                      .wasInterrupted();
  if (suspends)
    solver.load<OpenBranchAnalysis>();
  else
    solver.load<dataflow::SparseConstantPropagation>();
  solver.load<KnownStateAnalysis>(design, handles.facts);
  if (failed(solver.initializeAndRun(function)))
    return result;

  SmallVector<Operation *> reads;
  function.walk([&](Operation *op) {
    if (isa<sim::SimNetReadOp, sim::SimRefLoadOp>(op))
      reads.push_back(op);
  });
  // The join keeps facts from live edges only, and region exits pass their
  // facts on: a known value may not dominate a read behind a dead edge or
  // after a region, and then stays unused.
  DominanceInfo dominance(function);
  SmallVector<Operation *> touched;
  for (Operation *read : reads) {
    if (read->use_empty())
      continue;
    auto *lattice =
        solver.lookupState<KnownLattice>(solver.getProgramPointBefore(read));
    if (!lattice || !lattice->reachable)
      continue;
    Value handle = read->getOperand(0);
    auto fact = handles.facts.find(handle);
    if (fact == handles.facts.end() || !fact->second.descriptor ||
        fact->second.dynamic || !fact->second.width)
      continue;
    bool net = isa<sim::SimNetReadOp>(read);
    auto base = baseOf({net, *fact->second.descriptor});
    if (!base)
      continue;
    OpBuilder builder(read);
    // Replace `value` (root bits [low, low + width)) when the facts cover it
    // without a gap: each fact supplies its bits, concatenated in order.
    auto replace = [&](Value value, uint64_t low, uint64_t width) {
      Type target = scalarOf(value.getType());
      if (!target)
        return false;
      bool integer = isa<IntegerType>(target);
      SmallVector<std::tuple<Value, uint64_t, uint64_t>> pieces;
      uint64_t cursor = low;
      forEachOverlap(lattice->state, *base, low, low + width,
                     [&](uint64_t start, const Entry &entry) {
                       if (start > cursor)
                         return;
                       uint64_t stop = std::min(entry.high, low + width);
                       pieces.emplace_back(entry.value,
                                           entry.valueLow + (cursor - start),
                                           stop - cursor);
                       cursor = stop;
                     });
      if (cursor != low + width)
        return false;
      auto pieceType = [&](uint64_t count) -> Type {
        if (pieces.size() == 1)
          return value.getType();
        return integer ? Type(builder.getIntegerType(count))
                       : Type(sim::LogicType::get(read->getContext(), count));
      };
      // Check every piece before building anything.
      for (auto [source, from, count] : pieces)
        if (!dominance.properlyDominates(source, read) ||
            !canMaterialize(source, from, count, pieceType(count)))
          return false;
      Location location = read->getLoc();
      SmallVector<Value> parts; // least significant first
      for (auto [source, from, count] : pieces)
        parts.push_back(materialize(builder, location, source, from, count,
                                    pieceType(count)));
      Value known = parts.front();
      if (parts.size() > 1) {
        // Concatenate like the frontend: integers as or(shl(zext)) trees,
        // logic values with `logic.concat`, most significant first.
        if (integer) {
          uint64_t shift = 0;
          for (auto [index, part] : llvm::enumerate(parts)) {
            Value wide =
                arith::ExtUIOp::create(builder, location, target, part);
            if (shift)
              wide = arith::ShLIOp::create(
                  builder, location, wide,
                  arith::ConstantOp::create(
                      builder, location, target,
                      builder.getIntegerAttr(target, shift)));
            known = index ? arith::OrIOp::create(builder, location, known, wide)
                                .getResult()
                          : wide;
            shift += cast<IntegerType>(part.getType()).getWidth();
          }
        } else {
          SmallVector<Value> mostFirst(llvm::reverse(parts));
          known = sim::SimLogicConcatOp::create(builder, location, target,
                                                mostFirst);
        }
        if (known.getType() != value.getType())
          known = sim::SimPackedUnflattenOp::create(builder, location,
                                                    value.getType(), known);
      }
      value.replaceAllUsesWith(known);
      return true;
    };
    uint64_t low = fact->second.low;
    if (replace(read->getResult(0), low, fact->second.width)) {
      ++result.reads;
      touched.push_back(read);
      continue;
    }
    // Otherwise forward the constant subelements that are known.
    std::function<void(Value, uint64_t)> visit = [&](Value value,
                                                     uint64_t base) {
      for (Operation *user : llvm::make_early_inc_range(value.getUsers())) {
        auto extract = dyn_cast<sim::SimAggregateExtractOp>(user);
        if (!extract || !sim::getPackedWidth(value.getType()))
          continue;
        auto sub = sim::getAggregateProvenanceSubelement(
            value.getType(), unsigned(extract.getIndex()));
        if (!sub)
          continue;
        if (replace(extract.getResult(), base + sub->first, sub->second)) {
          ++result.extracts;
          touched.push_back(read);
        } else {
          visit(extract.getResult(), base + sub->first);
        }
      }
    };
    visit(read->getResult(0), low);
  }
  // Erase what forwarding left without uses: extract trees bottom-up, then
  // the reads.
  std::function<void(Operation *)> sweep = [&](Operation *op) {
    for (Operation *user : llvm::make_early_inc_range(op->getUsers()))
      if (isa<sim::SimAggregateExtractOp>(user))
        sweep(user);
    if (op->use_empty())
      op->erase();
  };
  llvm::SmallPtrSet<Operation *, 8> swept;
  for (Operation *read : touched)
    if (swept.insert(read).second)
      sweep(read);
  return result;
}

class ForwardActivationStateFunctionPass final
    : public impl::ForwardActivationStateFunctionPassBase<
          ForwardActivationStateFunctionPass> {
public:
  using Base::Base;
  ForwardActivationStateFunctionPass() = default;
  ForwardActivationStateFunctionPass(
      std::shared_ptr<const StateForwardingFacts> facts,
      std::shared_ptr<std::atomic<uint64_t>> reads,
      std::shared_ptr<std::atomic<uint64_t>> extracts)
      : facts(std::move(facts)), reads(std::move(reads)),
        extracts(std::move(extracts)) {}
  void runOnOperation() override {
    if (!facts || !reads || !extracts) {
      getOperation().emitError(
          "activation state forwarding requires parent design facts");
      return signalPassFailure();
    }
    FunctionResult result = forwardFunction(getOperation(), *facts);
    *reads += result.reads;
    *extracts += result.extracts;
    if (!result.reads && !result.extracts)
      markAllAnalysesPreserved();
  }

private:
  std::shared_ptr<const StateForwardingFacts> facts;
  std::shared_ptr<std::atomic<uint64_t>> reads, extracts;
};

class TalosSimForwardActivationStatePass final
    : public impl::TalosSimForwardActivationStatePassBase<
          TalosSimForwardActivationStatePass> {
public:
  using Base::Base;

  void runOnOperation() override {
    ModuleOp module = getOperation();
    // Only the function bodies of the design change, by replacing reads with
    // the values they would load: actors, captures, storage, frames and the
    // frozen bytecode stay valid, and so does the native pipeline state.
    markAnalysesPreserved<detail::NativePipelineAnalysis>();
    auto level = native::get<native::OptimizationLevel>(module);
    if (!level || level.getInt() < 1)
      return markAllAnalysesPreserved();
    // 10.6.1, 10.6.2: an assigned or forced variable or net ignores the
    // writes forwarding would pass on until it is deassigned or released.
    if (module
            .walk([](Operation *op) {
              return isa<sim::SimOverrideOp, sim::SimDynamicOverrideOp,
                         sim::SimReleaseOverrideOp>(op)
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted())
      return markAllAnalysesPreserved();
    auto reads = std::make_shared<std::atomic<uint64_t>>(0);
    auto extracts = std::make_shared<std::atomic<uint64_t>>(0);
    for (auto design : module.getOps<sim::SimDesignOp>()) {
      if (design.getBody().empty())
        continue;
      // IEEE 1800-2023 38.34: a writable VPI client may put or force any
      // value between an activation's writes and reads.
      auto graph = schedule::getComputeGraph(design);
      if (!graph || graph.getVpi() == schedule::ComputeVPIMode::Full)
        continue;
      auto facts = std::make_shared<const StateForwardingFacts>(design);
      OpPassManager functions(sim::SimDesignOp::getOperationName());
      functions.addNestedPass<sim::SimFuncOp>(
          std::make_unique<ForwardActivationStateFunctionPass>(facts, reads,
                                                               extracts));
      if (failed(runPipeline(functions, design)))
        return signalPassFailure();
    }
    forwardedReads += *reads;
    forwardedExtracts += *extracts;
  }

private:
  Statistic forwardedReads{this, "forwarded-reads",
                           "state reads replaced by known SSA values"};
  Statistic forwardedExtracts{
      this, "forwarded-extracts",
      "subelements of state reads replaced by known SSA values"};
};

} // namespace
} // namespace talos
