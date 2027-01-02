//===- WaiterLoadAnalysis.cpp - How often a waiting process runs ---------===//

#include "talos/Analysis/WaiterLoadAnalysis.h"
#include "talos/Analysis/ClockInferenceAnalysis.h"
#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Simulation/SimulationDesignOps.h"

#include "mlir/Analysis/DataFlowFramework.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>

using namespace mlir;

namespace talos::analysis {

bool isRuntimeWakeup(schedule::ComputeEffectAttr watch) {
  return watch.getResource() == schedule::ComputeResourceKind::Object ||
         watch.getTrigger() == schedule::ComputeTriggerKind::Event;
}

bool isExactWatch(schedule::ComputeEffectAttr watch) {
  return (watch.getResource() == schedule::ComputeResourceKind::Storage ||
          watch.getResource() == schedule::ComputeResourceKind::Net) &&
         watch.getTarget() == schedule::ComputeTargetKind::Descriptor &&
         !watch.getDynamic() && !watch.getDeferred() && watch.getWidth() != 0;
}

void WaiterLoad::add(WaiterLoad other, uint64_t count) {
  // Neither a large clock ratio nor a sum of paths may wrap to a low cost.
  wakeups = llvm::SaturatingMultiplyAdd(count, other.wakeups, wakeups);
  assignments =
      llvm::SaturatingMultiplyAdd(count, other.assignments, assignments);
  queueCost = llvm::SaturatingMultiplyAdd(count, other.queueCost, queueCost);
  netPublications = llvm::SaturatingMultiplyAdd(count, other.netPublications,
                                                netPublications);
  variablePublications = llvm::SaturatingMultiplyAdd(
      count, other.variablePublications, variablePublications);
}

namespace {

WaiterLoad maximum(WaiterLoad a, WaiterLoad b) {
  return {std::max(a.wakeups, b.wakeups),
          std::max(a.assignments, b.assignments),
          std::max(a.queueCost, b.queueCost)};
}

// Only these operations resume from one of their watched edges. In particular
// a task may have watches in its effects, but also waits inside the callee.
bool isSignalWait(Operation *op) {
  return isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
             sim::SimSuspendAnyOp>(op);
}

using Edge = std::pair<uint64_t, unsigned>;
using Trigger = schedule::ComputeTriggerKind;

// Keep the estimate for small sets of sources. Bound the work both to find
// a watch's writers and to propagate facts through a long chain of them.
constexpr unsigned maxWriters = 16;
constexpr unsigned maxSources = 128;
constexpr unsigned maxEdges = 8;

using Watch = schedule::ComputeEffectAttr;
struct Input {
  Watch watch;
  std::optional<Edge> skip;
};
using Events = DenseMap<Block *, SmallVector<Input, 2>>;

// Each update contributes to the same state for all users of a watch. In
// particular, a change to one bus writer does not make every waiter walk
// all the other writers again.
class SignalAnchor final
    : public GenericLatticeAnchorBase<SignalAnchor, Watch> {
public:
  using Base::Base;
  Location getLoc() const override {
    return UnknownLoc::get(getValue().getContext());
  }
  void print(raw_ostream &os) const override { os << getValue(); }
};

struct Waves {
  llvm::SmallSetVector<Edge, 2> edges;
  llvm::SmallSetVector<Operation *, 2> sources;
  bool unknown = false;
};

struct WaveState : AnalysisState {
  using AnalysisState::AnalysisState;
  Waves waves;

  ChangeResult setUnknown() {
    if (waves.unknown)
      return ChangeResult::NoChange;
    waves.unknown = true;
    return ChangeResult::Change;
  }

  ChangeResult join(const Waves &other, std::optional<Edge> skip = {}) {
    if (waves.unknown)
      return ChangeResult::NoChange;
    auto before = waves.edges.size() + waves.sources.size();
    for (Edge edge : other.edges)
      if (edge != skip)
        waves.edges.insert(edge);
    waves.sources.insert(other.sources.begin(), other.sources.end());
    if (other.unknown || waves.edges.size() > maxEdges ||
        waves.sources.size() > maxSources)
      return setUnknown();
    return before == waves.edges.size() + waves.sources.size()
               ? ChangeResult::NoChange
               : ChangeResult::Change;
  }

  void print(raw_ostream &os) const override {
    os << waves.edges.size() << " edges, unknown=" << waves.unknown;
  }
};

struct Signal {
  Waves initial;
  llvm::SmallSetVector<Operation *, 2> writers;
  llvm::SmallSetVector<uint64_t, 1> drivers;
  std::optional<Edge> rising;
  bool wideUpdate = false;

  std::optional<Edge> opposite(Trigger trigger) const {
    if (!rising || (trigger != Trigger::Posedge && trigger != Trigger::Negedge))
      return std::nullopt;
    return Edge{rising->first, rising->second ^ (trigger == Trigger::Posedge)};
  }
};

/// A block publishes on the activation that entered it. An event control
/// starts a new activation. A register follows its clock, independently of
/// what it samples. Combinational blocks and port connections pass on the
/// sources that wake them, including the identities of the writing processes.
class WaveAnalysis : public DataFlowAnalysis {
public:
  WaveAnalysis(DataFlowSolver &solver, const DenseMap<Watch, Signal> &signals,
               const Events &events)
      : DataFlowAnalysis(solver), signals(signals), events(events) {
    registerAnchorKind<SignalAnchor>();
  }

  LogicalResult initialize(Operation *op) override {
    for (const auto &[watch, signal] : signals) {
      auto *state =
          getOrCreate<WaveState>(getLatticeAnchor<SignalAnchor>(watch));
      propagateIfChanged(state, state->join(signal.initial));
      if (!signal.initial.unknown && signal.initial.edges.empty())
        for (Operation *update : signal.writers)
          outputs[update->getBlock()].push_back(state);
    }
    for (auto function : cast<sim::SimDesignOp>(op).getOps<sim::SimFuncOp>())
      for (Block &block : function.getBody())
        if (failed(visit(getProgramPointAfter(&block))))
          return failure();
    return success();
  }

  LogicalResult visit(ProgramPoint *point) override {
    Block *block = point->getBlock();
    Operation *end = block->getTerminator();
    auto *input =
        getOrCreateFor<WaveState>(point, getProgramPointBefore(block));
    auto *actor = getProgramPointBefore(block->getParentOp());
    if (auto it = outputs.find(block); it != outputs.end()) {
      auto *dependencies = getOrCreateFor<WaveState>(point, actor);
      for (WaveState *signal : it->second) {
        auto changed = signal->join(input->waves);
        changed |= signal->join(dependencies->waves);
        propagateIfChanged(signal, changed);
      }
    }

    auto *state = getOrCreate<WaveState>(point);
    ChangeResult changed = ChangeResult::NoChange;
    if (auto it = events.find(block); it != events.end()) {
      if (it->second.size() > maxSources)
        changed = state->setUnknown();
      else
        for (const Input &source : it->second) {
          auto *signal = getOrCreateFor<WaveState>(
              point, getLatticeAnchor<SignalAnchor>(source.watch));
          changed |= state->join(signal->waves, source.skip);
        }
      // All the process's controls can enable a write. Only its last
      // control sets the rate. Carry writer identities across controls
      // without attributing the earlier clocks to the later activation.
      Waves sources;
      sources.sources = state->waves.sources;
      sources.unknown = state->waves.unknown;
      auto *dependencies = getOrCreate<WaveState>(actor);
      propagateIfChanged(dependencies, dependencies->join(sources));
    } else if (!sim::isSuspensionOp(end)) {
      changed = state->join(input->waves);
    } else {
      // A one-shot reset sequence has no steady-state rate (9.2.1).
      // A recurring timer or an unmodelled suspension can wake at any time.
      auto function = cast<sim::SimFuncOp>(block->getParentOp());
      if (function.getEntryKind() != sim::EntryKind::Initial ||
          !isa<sim::SimSuspendDelayOp>(end) ||
          classifyInitialBootstrapWait(end) != InitialBootstrap::Once)
        changed = state->setUnknown();
    }
    if (changed == ChangeResult::Change)
      for (Block *next : end->getSuccessors()) {
        auto *target = getOrCreate<WaveState>(getProgramPointBefore(next));
        propagateIfChanged(target, target->join(state->waves));
      }
    return success();
  }

private:
  const DenseMap<Watch, Signal> &signals;
  const Events &events;
  DenseMap<Block *, SmallVector<WaveState *, 2>> outputs;
};

/// Use the physical writer inventory of clock inference. A vector may span
/// several registers and a collapsed net can be driven from either port.
class WaveSources {
public:
  WaveSources(const NativeStateLayoutAnalysis &layout,
              const ClockInferenceAnalysis &clocks,
              const ClockWriterIndex &writers)
      : layout(layout), clocks(clocks), writers(writers) {
    for (const auto &net : layout.netLayouts)
      nets.try_emplace(net.id, &net);
  }

  bool find(Signal &signal, Watch watch) const {
    if (!isExactWatch(watch))
      return false;
    HandleFact handle;
    handle.resource = watch.getResource();
    handle.descriptor = watch.getDescriptor();
    handle.low = watch.getLow();
    handle.width = 1;
    auto bit = clocks.getBit(handle);
    if (!bit)
      return false;
    uint64_t width = watch.getWidth();
    auto *bound = layout.findBound(bit->first);
    if (!bound || bound->offset + handle.low != bit->second ||
        width > bound->width - handle.low)
      return false;
    // Bound work on disjoint writes and connected port bits too, even
    // when only a single writer ultimately overlaps the watched range.
    unsigned budget = 4096;
    if (!addRange(signal, *bit, width, budget))
      return false;
    if (handle.resource == schedule::ComputeResourceKind::Net) {
      auto *net = nets.lookup(watch.getDescriptor());
      if (!net || net->handleID != bit->first || width > budget)
        return false;
      budget -= width;
      for (uint64_t i = 0; i < width; ++i) {
        uint64_t offset = handle.low + i;
        if (net->propagationDelays[offset])
          return false;
        auto alias = layout.connectivityCanonical.find({net->id, offset});
        if (alias == layout.connectivityCanonical.end())
          continue;
        for (NetBit member : layout.connectivityComponents.at(alias->second)) {
          if (member.net == net->id && member.offset == offset)
            continue;
          auto *other = nets.lookup(member.net);
          if (!other || other->propagationDelays[member.offset] ||
              !addRange(signal,
                        {other->handleID, other->offset + member.offset}, 1,
                        budget))
            return false;
        }
      }
      for (Operation *op : signal.writers) {
        auto drive = dyn_cast<sim::SimDriverDriveOp>(op);
        if (!drive)
          return false;
        auto id = getNativeStaticDriverID(drive.getDriver());
        if (!id)
          return false;
        signal.drivers.insert(*id);
      }
    }
    // Only a periodic bit has a known direction. Keep both edges on the
    // signal itself: even a transition that fails the test is published.
    if (width == 1) {
      ClockFact fact = clocks.lookup(*bit);
      if (fact.kind == ClockFact::Kind::Periodic) {
        signal.rising = Edge{fact.source.second, !fact.inverted};
        if (fact.source == *bit) {
          signal.initial.edges.insert({bit->second, 0});
          signal.initial.edges.insert({bit->second, 1});
        }
      }
    }
    return true;
  }

private:
  bool addRange(Signal &signal, ClockBit low, uint64_t width,
                unsigned &budget) const {
    if (!budget)
      return false;
    --budget;
    auto it = writers.byHandle.find(low.first);
    if (it == writers.byHandle.end())
      return true;
    if (it->second.size() > budget)
      return false;
    budget -= it->second.size();
    for (const ClockWriter &writer : it->second) {
      if (writer.low >= low.second + width ||
          low.second >= writer.low + writer.width)
        continue;
      auto actor = dyn_cast_or_null<sim::SimFuncOp>(writer.owner);
      if (!writer.update || !actor || writer.update->getParentOp() != actor)
        return false;
      auto kind = actor.getEntryKind();
      if (!isSettlingEntryKind(kind) && kind != sim::EntryKind::Always &&
          kind != sim::EntryKind::AlwaysFF && kind != sim::EntryKind::Initial &&
          kind != sim::EntryKind::PortInitialize)
        return false;
      signal.wideUpdate |= writer.width > 64;
      signal.initial.sources.insert(writer.owner);
      signal.writers.insert(writer.update);
      if (signal.writers.size() > maxWriters)
        return false;
    }
    return true;
  }

  const NativeStateLayoutAnalysis &layout;
  const ClockInferenceAnalysis &clocks;
  const ClockWriterIndex &writers;
  DenseMap<uint64_t, const NativeStateLayoutAnalysis::Net *> nets;
};

/// Follow paths between event controls. A counted loop visits its header with a
/// new induction value each time (IEEE 1800-2023 12.7.2). A repeated state on
/// the current path leaves the remaining number of iterations unknown.
class PathSearch {
  using Values = llvm::SmallDenseMap<Value, Attribute, 4>;
  struct State {
    Values values;
    std::optional<WaiterLoad> load;
  };
  DenseMap<Block *, SmallVector<State, 1>> states;
  unsigned count = 0;

  // Bound both the number of paths through branches and the stack used for
  // long loops. A few hundred block visits cover short nested testbench loops
  // without making compile time depend on a large iteration count.
  static constexpr unsigned maximumStates = 256;

  // A value defined in a dominating block may use an outer induction variable
  // directly. Fold its SSA slice with this path's bindings, caching shared
  // operands only until the next branch rebinds the arguments.
  static Attribute evaluate(Value value, Values &values, unsigned depth = 0) {
    auto [it, inserted] = values.try_emplace(value, Attribute{});
    if (!inserted)
      return it->second;
    Attribute constant;
    if (matchPattern(value, m_Constant(&constant)))
      return it->second = constant;
    Operation *op = value.getDefiningOp();
    // A few dozen levels suffice for induction arithmetic and casts. Bound
    // the stack for deeper expressions and explore both arms if needed.
    constexpr unsigned maximumDepth = 32;
    if (!op || depth == maximumDepth || op->getNumRegions() ||
        !isMemoryEffectFree(op))
      return {};
    SmallVector<Attribute> operands;
    for (Value operand : op->getOperands())
      operands.push_back(evaluate(operand, values, depth + 1));
    // Folders can update their operation in place.
    OwningOpRef<Operation *> copy(op->clone());
    SmallVector<OpFoldResult> folded;
    if (failed(copy->fold(operands, folded)) ||
        folded.size() != op->getNumResults())
      return {};
    auto result = folded[cast<OpResult>(value).getResultNumber()];
    if (auto attr = dyn_cast<Attribute>(result))
      return values[value] = attr;
    return values[value] = values.lookup(cast<Value>(result));
  }

  static Values successorValues(Operation *end, unsigned index,
                                Values &values) {
    Block *target = end->getSuccessor(index);
    Values next;
    for (auto [value, attr] : values)
      if (auto arg = dyn_cast<BlockArgument>(value);
          attr && arg && arg.getOwner() != target)
        next.try_emplace(value, attr);
    if (auto branch = dyn_cast<BranchOpInterface>(end)) {
      auto operands = branch.getSuccessorOperands(index);
      for (BlockArgument arg : target->getArguments())
        if (Value operand = operands[arg.getArgNumber()])
          if (Attribute attr = evaluate(operand, values))
            next.try_emplace(arg, attr);
    }
    return next;
  }

public:
  std::optional<WaiterLoad> visit(Block *block, Values values = Values()) {
    auto &visited = states[block];
    for (const State &state : visited)
      if (state.values == values)
        return state.load;
    if (++count > maximumStates)
      return std::nullopt;
    size_t index = visited.size();
    visited.push_back({values, std::nullopt});

    WaiterLoad load;
    for (Operation &op : *block) {
      // A child or callee can schedule work not visible on the caller's CFG.
      if (op.getNumRegions() ||
          isa<sim::SimSpawnOp, sim::SimCovergroupClockingSpawnOp,
              CallOpInterface, sim::SimClassDirectCallOp,
              sim::SimClassVirtualCallOp>(op))
        return std::nullopt;
      if (isa<sim::SimNBAEnqueueOp, sim::SimManagedNBAEnqueueOp,
              sim::SimManagedNBAEnqueueMaskedOp,
              sim::SimReferencePathNBAEnqueueOp, sim::SimPowerNBAOp,
              sim::SimPowerNBAViewOp>(op)) {
        // Extra instructions per queued update over an unsplit kernel.
        // In a sweep of 12-25 distinct byte lanes the gap grew by about
        // 370 per lane. At 24 lanes a word recovered 3500 instructions,
        // a 128-bit vector over 8000. Round up and assume distinct lanes.
        auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op);
        unsigned width =
            nba ? getSimulationStorageBitWidth(nba.getValue().getType())
                      .value_or(0)
                : 0;
        load.add({0, 1, width <= 8 ? 400u : width <= 64 ? 250u : 100u});
      }
    }
    Operation *end = block->getTerminator();
    if (!isSignalWait(end)) {
      bool delay = isa<sim::SimSuspendDelayOp>(end);
      // Execution enters the body immediately. A disable can also resume the
      // process at the exit once per entry (IEEE 1800-2023 9.6.2). Charge
      // both paths since some of the body may already have run.
      bool boundary = isa<sim::SimControlBoundaryOp>(end);
      if (sim::isSuspensionOp(end) && !delay && !boundary)
        return std::nullopt;
      load.wakeups = delay || boundary;
      std::optional<unsigned> taken;
      if (auto branch = dyn_cast<cf::CondBranchOp>(end))
        if (auto test = dyn_cast_or_null<IntegerAttr>(
                evaluate(branch.getCondition(), values)))
          taken = test.getValue().isZero() ? 1 : 0;

      WaiterLoad after;
      for (auto [i, target] : llvm::enumerate(end->getSuccessors())) {
        if (taken && i != *taken)
          continue;
        auto path = visit(target, successorValues(end, i, values));
        if (!path)
          return std::nullopt;
        if (boundary)
          after.add(*path);
        else
          after = maximum(after, *path);
      }
      load.add(after);
    }
    // Recursive visits may have grown either container.
    states[block][index].load = load;
    return load;
  }

  std::optional<WaiterLoad> afterEvent(Operation *wait) {
    Values values;
    return visit(wait->getSuccessor(0), successorValues(wait, 0, values));
  }
};

} // namespace

WaiterLoadAnalysis::WaiterLoadAnalysis(sim::SimDesignOp design) {
  auto graph = schedule::getComputeGraph(design);
  auto module = design->getParentOfType<ModuleOp>();
  if (!graph || !module || graph.getVpi() == schedule::ComputeVPIMode::Full)
    return;
  auto layout = NativeStateLayoutAnalysis::compute(module);
  if (failed(layout))
    return;

  llvm::StringMap<sim::SimFuncOp> functions;
  SmallVector<PeriodicClockSeed> seeds;
  uint64_t longest = 0;
  for (auto function : design.getOps<sim::SimFuncOp>()) {
    functions.try_emplace(function.getSymName(), function);
    auto clock = matchPeriodicClock(function);
    if (!clock)
      continue;
    auto bit = getPhysicalBit(function, clock->store.getReference(), *layout);
    if (!bit || clock->highTime > UINT64_MAX - clock->lowTime)
      return;
    uint64_t period = clock->highTime + clock->lowTime;
    longest = std::max(longest, period);
    seeds.push_back({*bit, function, period});
  }
  if (seeds.empty())
    return;

  ClockWriterIndex writers;
  ClockInferenceAnalysis clocks(module, *layout, seeds, &writers);
  if (writers.unknownWriter)
    return;
  for (auto seed : seeds)
    cycles[seed.bit.second] = llvm::divideCeil(longest, seed.period);

  WaveSources sources(*layout, clocks, writers);
  DenseMap<Watch, Signal> signals;
  Events events;
  ComputeGraphBlockIndex blocks;
  for (Attribute node : graph.getNodes()) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    auto function = functions.lookup(fragment.getFunction().getValue());
    Block *block =
        function ? blocks.lookup(function, fragment.getBlock()) : nullptr;
    if (!block || !isSignalWait(block->getTerminator()))
      continue;
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
        continue;
      // Rising, falling and change controls subscribe to the same signal.
      auto watch = Watch::get(
          effect.getContext(), effect.getEffect(), effect.getResource(),
          effect.getTarget(), effect.getDescriptor(), effect.getFormal(),
          effect.getLow(), effect.getWidth(), effect.getDynamic(),
          effect.getDeferred(), Trigger::Change);
      auto [it, inserted] = signals.try_emplace(watch);
      Signal &signal = it->second;
      if (inserted && !sources.find(signal, watch))
        signal.initial.unknown = true;
      events[block].push_back({watch, signal.opposite(effect.getTrigger())});
    }
  }

  DataFlowSolver solver;
  solver.load<WaveAnalysis>(signals, events);
  if (failed(solver.initializeAndRun(design)))
    return;
  for (auto &[block, event] : events) {
    auto *state =
        solver.lookupState<WaveState>(solver.getProgramPointAfter(block));
    if (state && !state->waves.unknown && state->waves.edges.empty())
      quietWaits.insert(block);
    // A waiter can rearm before its own update is committed, even
    // repeatedly in one slot (IEEE 1800-2023 4.5, 9.4.2, 10.4.2).
    // Reject it, but keep the rate of its independently clocked writes
    // available to other processes.
    if (!state || state->waves.unknown ||
        state->waves.sources.contains(block->getParentOp()))
      continue;
    // Publishing a vector can cost much more than waking the waiter.
    // Restrict the split to scalar-sized watches and updates, including
    // a narrow selection written as part of a wider word.
    if (llvm::any_of(event, [&](const Input &source) {
          return source.watch.getWidth() > 64 ||
                 signals.at(source.watch).wideUpdate;
        }))
      continue;
    auto &wait = clockWaits[block];
    llvm::append_range(wait.edges, state->waves.edges);
    for (const Input &source : event) {
      Watch watch = source.watch;
      const Signal &signal = signals.at(watch);
      llvm::append_range(wait.writers, signal.writers);
      // The clock loop already publishes its own transitions. Copies
      // and data writes need the runtime bridge on every source edge.
      if (!signal.initial.edges.empty())
        continue;
      auto *published = solver.lookupState<WaveState>(
          solver.getLatticeAnchor<SignalAnchor>(watch));
      for (Edge edge : published->waves.edges) {
        for (uint64_t driver : signal.drivers)
          wait.nets.push_back({edge, {watch.getDescriptor(), driver}});
        if (watch.getResource() == schedule::ComputeResourceKind::Storage)
          for (Operation *writer : signal.writers)
            wait.variables.emplace_back(edge, writer);
      }
    }
  }
}

bool WaiterLoadAnalysis::mayFollowClock(sim::SimFuncOp function) const {
  return llvm::any_of(function.getBody(), [&](Block &block) {
    Operation *end = block.getTerminator();
    if (!sim::isSuspensionOp(end) ||
        isa<sim::SimSuspendDelayOp, sim::SimSuspendForeverOp>(end))
      return false;
    // An initial procedure starts once (IEEE 1800-2023 9.2.1), so a wait
    // outside of its loops ends at most once.
    if (function.getEntryKind() == sim::EntryKind::Initial &&
        llvm::none_of(end->getSuccessors(),
                      [&](Block *next) { return next->isReachable(&block); }))
      return false;
    return !quietWaits.contains(&block);
  });
}

std::optional<WaiterLoad>
WaiterLoadAnalysis::compute(sim::SimFuncOp function) const {
  PathSearch search;
  // A branch at entry may loop or spawn before the first event control.
  // A finite prefix contributes nothing to the steady-state rate.
  if (function.getBody().empty() || !search.visit(&function.getBody().front()))
    return std::nullopt;

  DenseMap<Edge, WaiterLoad> edges;
  DenseSet<Operation *> writers;
  DenseSet<NetPublication> nets;
  DenseSet<VariablePublication> variables;
  for (Block &block : function.getBody()) {
    Operation *wait = block.getTerminator();
    if (!isSignalWait(wait))
      continue;
    auto found = clockWaits.find(&block);
    if (found == clockWaits.end())
      return std::nullopt;
    auto path = search.afterEvent(wait);
    if (!path)
      return std::nullopt;
    writers.insert(found->second.writers.begin(), found->second.writers.end());
    if (writers.size() > maxWriters)
      return std::nullopt;
    nets.insert(found->second.nets.begin(), found->second.nets.end());
    variables.insert(found->second.variables.begin(),
                     found->second.variables.end());
    path->add({1}); // Resume at the edge.
    for (Edge edge : found->second.edges) {
      auto &cost = edges[edge];
      cost = maximum(cost, *path);
    }
  }
  if (edges.empty())
    return std::nullopt;
  WaiterLoad total;
  for (auto &[edge, cost] : edges)
    total.add(cost, cycles.at(edge.first));
  for (auto &[edge, driver] : nets)
    total.add({0, 0, 0, 1}, cycles.at(edge.first));
  for (auto &[edge, writer] : variables)
    total.add({0, 0, 0, 0, 1}, cycles.at(edge.first));
  return total;
}

} // namespace talos::analysis
