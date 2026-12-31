#include "talos/Analysis/GraphAlgorithms.h"
#include "talos/Dialect/Native/FallbackReport.h"
#include "talos/Dialect/Native/NativeDialect.h"
//===- NativeAOTAnalysis.cpp - Native scheduler eligibility --------------===//

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/MonitorWatchAnalysis.h"
#include "talos/Analysis/NativeAOTAnalysis.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/PeriodicClock.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"

#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/SimulationScheduleAnalysis.h"
#include "talos/Analysis/TaskActivationAnalysis.h"
#include "talos/Analysis/WaiterLoadAnalysis.h"
#include "talos/Dialect/Coverage/CoverageDialect.h"
#include "talos/Dialect/DPI/DPIDialect.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/RegionGraphTraits.h"

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/Support/MathExtras.h"

#include <algorithm>
#include <functional>

using namespace mlir;

namespace talos::analysis {
namespace {

/// Visits `root` and every operation under it except those in function
/// bodies, in the post order of Operation::walk. Like walkNativeFunctions,
/// this relies on the construction invariant that no function or design is
/// nested in a function body, so it visits those as a whole-module walk
/// would, without the bodies.
void walkOutsideFunctionBodies(Operation *root,
                               llvm::function_ref<void(Operation *)> visit) {
  if (!isa<sim::SimFuncOp>(root))
    for (Region &region : root->getRegions())
      for (Block &block : region)
        for (Operation &child : block)
          walkOutsideFunctionBodies(&child, visit);
  visit(root);
}

bool isManagedType(Type type) {
  if (isa<sim::StringType, sim::ClassHandleType, sim::DynamicArrayType,
          sim::QueueType, sim::BoxType, sim::AssocArrayType,
          sim::ReferencePathType, sim::ManagedRefType, sim::ArgumentRefType>(
          type))
    return true;
  if (auto ref = dyn_cast<sim::RefType>(type))
    return isManagedType(ref.getElementType());
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return isManagedType(array.getElementType());
  if (auto record = dyn_cast<sim::UnpackedStructType>(type))
    return llvm::any_of(record.getFields(), [](Attribute field) {
      return isManagedType(cast<sim::FieldAttr>(field).getType());
    });
  if (auto record = dyn_cast<sim::UnpackedUnionType>(type))
    return llvm::any_of(record.getFields(), [](Attribute field) {
      return isManagedType(cast<sim::FieldAttr>(field).getType());
    });
  return false;
}

/// Certify the lifecycle CFG emitted for a persistent $monitor/$fmonitor
/// callback. The marker provides compiler provenance; the structural checks
/// ensure this is one bounded actor which either waits for its next argument
/// change or terminates after being replaced.
bool isPersistentMonitorActor(sim::SimFuncOp function) {
  if (!function || !sim::has<sim::metadata::PersistentMonitor>(function) ||
      !function->hasAttr("internal") ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private ||
      function.getEntryKind() != sim::EntryKind::Fork ||
      function.getHomeRegion() != sim::EventRegion::Postponed ||
      function.getDomain() != sim::ExecutionDomain::Design)
    return false;

  // A $monitor first waits for $monitoron if the display is off (IEEE
  // 1800-2023 21.2.3).
  if (function.getBody().getBlocks().size() < 4)
    return false;
  const bool gated = !std::next(function.getBody().begin())->empty() &&
                     isa<sim::SimMonitorEnabledOp>(
                         std::next(function.getBody().begin())->front());
  if (gated && function.getBody().getBlocks().size() < 6)
    return false;
  auto next = function.getBody().begin();
  Block &entry = *next++;
  Block *gate = gated ? &*next++ : nullptr, *off = gated ? &*next++ : nullptr;
  Block &dispatch = *next++;
  Block &body = *next;
  Block &stale = function.getBody().back();
  // The body compares the arguments and may skip the display. It waits in one
  // place.
  Operation *wait = nullptr;
  for (Block &block : llvm::make_range(next, stale.getIterator())) {
    Operation *terminator = block.getTerminator();
    if (sim::isSuspensionOp(terminator)) {
      if (std::exchange(wait, terminator))
        return false;
    } else if (!isa<cf::BranchOp, cf::CondBranchOp>(terminator) ||
               llvm::any_of(block.getSuccessors(), [&](Block *successor) {
                 return successor == &stale || successor == &dispatch ||
                        successor == &entry || successor == gate;
               })) {
      return false;
    }
  }
  auto entryBranch = dyn_cast<cf::BranchOp>(entry.getTerminator());
  if (gated) {
    auto enabled = dyn_cast<sim::SimMonitorEnabledOp>(gate->front());
    auto choose = dyn_cast<cf::CondBranchOp>(gate->getTerminator());
    auto wait = dyn_cast<sim::SimSuspendForeverOp>(off->front());
    if (!enabled || std::distance(gate->begin(), gate->end()) != 2 ||
        !choose || choose.getCondition() != enabled.getResult() ||
        choose.getTrueDest() != &dispatch || choose.getFalseDest() != off ||
        !wait || wait->getNumSuccessors() != 1 ||
        wait->getSuccessor(0) != gate)
      return false;
  }
  auto monitor = dispatch.empty()
                     ? sim::SimMonitorCurrentOp{}
                     : dyn_cast<sim::SimMonitorCurrentOp>(dispatch.front());
  auto choose = dyn_cast<cf::CondBranchOp>(dispatch.getTerminator());
  auto terminate = dyn_cast<sim::SimReturnOp>(stale.getTerminator());
  bool fixedWait =
      isa_and_nonnull<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp,
                      sim::SimSuspendObserveOp, sim::SimSuspendForeverOp>(wait);
  return entryBranch &&
         entryBranch.getDest() == (gated ? gate : &dispatch) && monitor &&
         std::distance(dispatch.begin(), dispatch.end()) == 2 && choose &&
         choose.getCondition() == monitor.getResult() &&
         choose.getTrueDest() == &body && choose.getFalseDest() == &stale &&
         stale.getNumArguments() == 0 &&
         std::distance(stale.begin(), stale.end()) == 1 && terminate &&
         terminate.getOperands().empty() && fixedWait &&
         wait->getNumSuccessors() == 1 && wait->getSuccessor(0) == &dispatch;
}

/// Certify the compiler-owned covergroup clock-event registration actor. It
/// executes once during bootstrap, installs one process-owned registration,
/// and then parks forever; all subsequent sampling is runtime observer work.
/// Keeping this exact shape as a cold island lets unrelated periodic model
/// actors retain their native AOT schedule without admitting general Fork
/// control.
bool isCovergroupClockingSamplerActorImpl(sim::SimFuncOp function) {
  if (!function ||
      !::talos::schedule::has<
          ::talos::schedule::Field::CovergroupClockingSampler>(function) ||
      !::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
          function) ||
      !::talos::schedule::has<::talos::schedule::Field::PrimeOnSpawn>(
          function) ||
      !function->hasAttr("internal") ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private ||
      function.getEntryKind() != sim::EntryKind::Fork ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      function.getDomain() != sim::ExecutionDomain::Design ||
      function.getBody().getBlocks().size() != 2)
    return false;

  Block &entry = function.getBody().front();
  Block &parked = function.getBody().back();
  if (std::distance(parked.begin(), parked.end()) != 1 ||
      function.getNumArguments() < 2)
    return false;
  SmallVector<sim::SimObserverBindOp> bindings;
  sim::SimCovergroupClockEventRegisterOp registration;
  for (Operation &operation : entry.without_terminator()) {
    if (registration)
      return false;
    if (auto storage = dyn_cast<sim::SimContextStorageOp>(operation)) {
      if (storage.getExecutionContext() != function.getArgument(0))
        return false;
    } else if (auto net = dyn_cast<sim::SimContextNetOp>(operation)) {
      if (net.getExecutionContext() != function.getArgument(0))
        return false;
    } else if (auto driver = dyn_cast<sim::SimContextDriverOp>(operation)) {
      if (driver.getExecutionContext() != function.getArgument(0))
        return false;
    } else if (auto binding = dyn_cast<sim::SimObserverBindOp>(operation)) {
      bindings.push_back(binding);
    } else if (auto candidate =
                   dyn_cast<sim::SimCovergroupClockEventRegisterOp>(
                       operation)) {
      registration = candidate;
      continue;
    }
    // The compiler-owned actor may compute packed construction-time event
    // values before registration. Keep the structural certificate narrow:
    // regionless operations may be pure or read state, but may not allocate,
    // write, free, call unknown code, or alter control flow.
    if (operation.getNumRegions() != 0 || operation.getNumSuccessors() != 0)
      return false;
    if (!isMemoryEffectFree(&operation)) {
      auto effects = dyn_cast<MemoryEffectOpInterface>(operation);
      if (!effects)
        return false;
      SmallVector<MemoryEffects::EffectInstance> instances;
      effects.getEffects(instances);
      if (llvm::any_of(instances, [](const auto &effect) {
            return !isa<MemoryEffects::Read>(effect.getEffect());
          }))
        return false;
    }
  }
  auto wait = dyn_cast<sim::SimSuspendForeverOp>(entry.getTerminator());
  auto terminate = dyn_cast<sim::SimReturnOp>(parked.getTerminator());
  if (!registration || bindings.empty())
    return false;
  auto sampler =
      registration.getSampler().getDefiningOp<sim::SimObserverBindOp>();
  if (!sampler || !llvm::is_contained(bindings, sampler) ||
      llvm::any_of(bindings, [&](sim::SimObserverBindOp binding) {
        return !llvm::is_contained(registration.getValues(),
                                   binding.getResult());
      }))
    return false;
  return sampler.getDependencies().empty() && !sampler.getCaptures().empty() &&
         sampler.getCaptures().front() == function.getArgument(1) &&
         registration.getExecutionContext() == function.getArgument(0) &&
         registration.getHandle() == function.getArgument(1) &&
         registration.getSampler() == sampler.getResult() && wait &&
         wait->getNumSuccessors() == 1 && wait->getSuccessor(0) == &parked &&
         terminate && terminate.getOperands().empty();
}

} // namespace

namespace {

/// A design process of the Active region. Program delays resume in Reactive
/// (lrm-2023.txt:51159-51161), which the generated calendar does not cover.
bool isRootDesignProcess(sim::SimFuncOp function) {
  return !function.isExternal() && !function.getBody().empty() &&
         (function.getEntryKind() == sim::EntryKind::Initial ||
          function.getEntryKind() == sim::EntryKind::Always) &&
         function.getDomain() == sim::ExecutionDomain::Design &&
         function.getHomeRegion() == sim::EventRegion::Active;
}

/// Whether two values name the same part of the same variable. Lowering for
/// frames computes a reference anew in each block that uses it.
bool isSameReference(Value lhs, Value rhs) {
  if (lhs == rhs)
    return true;
  Operation *one = lhs.getDefiningOp(), *two = rhs.getDefiningOp();
  return one && two &&
         isa<sim::SimContextStorageOp, sim::SimRefSubelementOp>(one) &&
         one->getName() == two->getName() &&
         one->getAttrDictionary() == two->getAttrDictionary() &&
         one->getResultTypes() == two->getResultTypes() &&
         llvm::all_of_zip(one->getOperands(), two->getOperands(),
                          isSameReference);
}

/// Matches a wait for as long as the level of `reference` lasts: a constant,
/// or a choice between two by the bit itself. Adds its operations to `used`.
std::optional<std::pair<uint64_t, uint64_t>>
matchLevelTime(Value delay, SmallPtrSetImpl<Operation *> &used,
               Value &reference) {
  if (auto constant = delay.getDefiningOp<sim::SimTimeConstantOp>())
    return std::pair(constant.getValue(), constant.getValue());
  auto select = delay.getDefiningOp<arith::SelectOp>();
  if (!select)
    return std::nullopt;
  auto high = select.getTrueValue().getDefiningOp<sim::SimTimeConstantOp>();
  auto low = select.getFalseValue().getDefiningOp<sim::SimTimeConstantOp>();
  Value level = select.getCondition();
  if (auto isTrue = level.getDefiningOp<sim::SimLogicIsTrueOp>()) {
    used.insert(isTrue);
    level = isTrue.getInput();
  }
  auto load = level.getDefiningOp<sim::SimRefLoadOp>();
  if (!high || !low || !load || load->getBlock() != select->getBlock())
    return std::nullopt;
  used.insert(select);
  used.insert(load);
  reference = load.getReference();
  return std::pair(high.getValue(), low.getValue());
}

} // namespace

std::optional<PeriodicClock> matchPeriodicClock(sim::SimFuncOp function) {
  if (!isRootDesignProcess(function))
    return std::nullopt;

  // Follow the unique control path from entry. The first repeated block
  // starts the cycle. Everything before it executes in the source frame.
  SmallVector<Block *, 4> blocks;
  llvm::SmallDenseMap<Block *, unsigned, 4> order;
  Block *block = &function.getBody().front();
  while (order.try_emplace(block, blocks.size()).second) {
    blocks.push_back(block);
    Operation *term = block->getTerminator();
    if (auto br = dyn_cast<cf::BranchOp>(term)) {
      block = br.getDest();
      continue;
    }
    auto delay = dyn_cast<sim::SimSuspendDelayOp>(term);
    if (!delay ||
        (delay.getResumeRegionAttr() &&
         delay.getResumeRegionAttr().getValue() != sim::EventRegion::Active))
      return std::nullopt;
    std::optional<uint64_t> period = getConstantDelayBound(delay.getDelay());
    if (!period || !*period)
      return std::nullopt;
    block = delay.getContinuation();
  }

  PeriodicClock clock;
  SmallVector<Operation *, 4> cycle;
  SmallPtrSet<Operation *, 4> levelTime;
  Value levelReference;
  unsigned first = order.lookup(block);
  // The stores in front of the cycle, for each time slot.
  SmallVector<SmallVector<sim::SimRefStoreOp, 2>, 2> startup(1);
  for (auto [index, current] : llvm::enumerate(blocks)) {
    // The loop inverts the bit in place; it carries no value around.
    if (index >= first && current->getNumArguments())
      return std::nullopt;
    for (Operation &op : *current) {
      if (isa<cf::BranchOp, sim::SimContextStorageOp, sim::SimRefSubelementOp,
              sim::SimTimeConstantOp, sim::SimLogicConstantOp,
              arith::ConstantOp>(op))
        continue;
      if (auto hit = dyn_cast<sim::SimCoveragePointHitOp>(op)) {
        if (index < first)
          continue;
        auto enabled = hit.getEnabled().getDefiningOp<arith::ConstantOp>();
        auto value =
            enabled ? dyn_cast<IntegerAttr>(enabled.getValue()) : IntegerAttr{};
        if (!value)
          return std::nullopt;
        if (!value.getValue().isZero())
          clock.coveragePoints.push_back(hit.getPoint());
        continue;
      }
      if (index < first) {
        if (isa<sim::SimSuspendDelayOp>(op)) {
          startup.emplace_back();
          continue;
        }
        if (auto store = dyn_cast<sim::SimRefStoreOp>(op)) {
          startup.back().push_back(store);
          continue;
        }
        if (isa<sim::SimRefLoadOp>(op) ||
            (isMemoryEffectFree(&op) && !op.getNumRegions()))
          continue;
        return std::nullopt;
      }
      if (auto delay = dyn_cast<sim::SimSuspendDelayOp>(op)) {
        auto times =
            matchLevelTime(delay.getDelay(), levelTime, levelReference);
        if (clock.delay || !times || !times->first || !times->second)
          return std::nullopt;
        clock.delay = delay;
        std::tie(clock.highTime, clock.lowTime) = *times;
      }
      cycle.push_back(&op);
    }
  }
  // The cycle can start at any of its blocks.
  auto wait = llvm::find(cycle, clock.delay.getOperation());
  if (wait == cycle.end())
    return std::nullopt;
  bool startsWithInversion =
      std::any_of(cycle.begin(), wait, llvm::IsaPred<sim::SimRefStoreOp>);
  std::rotate(cycle.begin(), wait, cycle.end());
  // It waits, reads the bit, inverts it and stores it. Only then does it look
  // at the new level, in each round, to choose the next time: the level before
  // the inversion, or in front of the cycle, is another one.
  if (cycle.size() != 4 + levelTime.size() ||
      !llvm::all_of(ArrayRef(cycle).drop_front(4),
                    [&](Operation *op) { return levelTime.contains(op); }))
    return std::nullopt;

  auto load = dyn_cast<sim::SimRefLoadOp>(cycle[1]);
  clock.store = dyn_cast<sim::SimRefStoreOp>(cycle[3]);
  if (!load || !clock.store ||
      !isSameReference(load.getReference(), clock.store.getReference()) ||
      (levelReference &&
       !isSameReference(levelReference, load.getReference())) ||
      clock.store.getValue().getDefiningOp() != cycle[2] ||
      sim::getPackedWidth(load.getResult().getType()) != 1)
    return std::nullopt;
  if (auto invert = dyn_cast<sim::SimLogicUnaryOp>(cycle[2])) {
    if (!invert.isBitwiseNegation() || invert.getInput() != load.getResult())
      return std::nullopt;
  } else if (auto invert = dyn_cast<arith::XOrIOp>(cycle[2])) {
    Value other = invert.getLhs() == load.getResult()   ? invert.getRhs()
                  : invert.getRhs() == load.getResult() ? invert.getLhs()
                                                        : Value{};
    if (!other || !matchPattern(other, m_One()))
      return std::nullopt;
  } else {
    return std::nullopt;
  }
  // At most one store of the bit in a later time slot preserves the proof that
  // it changes once there. At time zero it may change more often, as in
  // `clk = 0; forever begin clk = ~clk; #5; end`: the first activation runs in
  // the source frame and publishes each change, and the clients of
  // `startupStore` claim nothing about that slot. The first inversion can fall
  // into the last slot of the startup.
  if (startsWithInversion)
    startup.back().push_back(clock.store);
  std::optional<HandleFacts> facts;
  auto writesClock = [&](sim::SimRefStoreOp store) {
    if (isSameReference(store.getReference(), clock.store.getReference()))
      return true;
    if (!facts)
      facts = deriveHandleFacts(function);
    HandleFact target = facts->lookup(store.getReference());
    HandleFact bit = facts->lookup(clock.store.getReference());
    if (!target.descriptor || !bit.descriptor ||
        target.resource != bit.resource)
      return true;
    if (target.descriptor != bit.descriptor)
      return false;
    return target.dynamic || bit.dynamic || !target.width || !bit.width ||
           (target.low < bit.low + bit.width &&
            bit.low < target.low + target.width);
  };
  for (auto [slot, stores] : llvm::enumerate(startup)) {
    llvm::erase_if(stores, [&](auto store) { return !writesClock(store); });
    if (slot != 0 && stores.size() > 1)
      return std::nullopt;
    if (slot == 0 && !stores.empty())
      clock.startupStore = stores.front();
  }
  return clock;
}

std::optional<uint64_t> getConstantDelayBound(Value delay) {
  if (auto constant = delay.getDefiningOp<sim::SimTimeConstantOp>())
    return constant.getValue();
  if (auto select = delay.getDefiningOp<arith::SelectOp>()) {
    auto one = getConstantDelayBound(select.getTrueValue());
    auto two = getConstantDelayBound(select.getFalseValue());
    // A choice between zero and a positive delay is neither.
    if (one && two && !*one == !*two)
      return std::min(*one, *two);
  }
  return std::nullopt;
}

namespace {

/// Bounds the abstract execution of one process, in operations.
constexpr unsigned maxExecutedOperations = 1u << 12;

/// The value of the bit: 0, 1, x and z.
enum Level : uint8_t { Zero, One, Unknown, HighImpedance };

/// One assignment of the clock bit.
struct ClockEvent {
  uint64_t time = 0;
  Level level = Zero;
  /// The number of operations executed before and with it.
  size_t executed = 0;
};

struct ClockTrace {
  SmallVector<ExecutedOperation> executed;
  SmallVector<ClockEvent> events;
  SmallVector<Value> otherTargets;
  /// After the last event, the state from before `events[cycleStart]` is back.
  size_t cycleStart = 0;
  uint64_t cycleTime = 0;
  /// The regime can start only after this many operations.
  size_t lastEffect = 0;
  bool dependsOnStartup = false;
};

Attribute getLevelAttr(Type type, Level level) {
  auto bit = [&](bool value) {
    return IntegerAttr::get(IntegerType::get(type.getContext(), 1), value);
  };
  // The planes encode z as an unknown one.
  bool value = level == One || level == HighImpedance;
  if (type.isInteger(1))
    return bit(value);
  return ArrayAttr::get(type.getContext(), {bit(value), bit(level >= Unknown)});
}

std::optional<Level> getLevel(Attribute attribute) {
  if (auto bit = dyn_cast_or_null<IntegerAttr>(attribute))
    return bit.getValue().isZero() ? Zero : One;
  auto planes = dyn_cast_or_null<ArrayAttr>(attribute);
  if (!planes || planes.size() != 2)
    return std::nullopt;
  bool value = !cast<IntegerAttr>(planes[0]).getValue().isZero();
  bool unknown = !cast<IntegerAttr>(planes[1]).getValue().isZero();
  return unknown ? value ? HighImpedance : Unknown : value ? One : Zero;
}

/// Runs `function` until its state at a delay repeats, with the bit at `level`
/// when the process first looks at it.
std::optional<ClockTrace> traceClock(sim::SimFuncOp function, Value clock,
                                     Level level) {
  ClockTrace trace;
  // The value of everything computed so far, null where it is not a constant.
  llvm::MapVector<Value, Attribute> known;
  struct State {
    Block *block;
    Level level;
    llvm::MapVector<Value, Attribute> known;
    size_t events;
    size_t executed;
    uint64_t time;
  };
  SmallVector<State> states;
  uint64_t time = 0;
  bool usedAtTimeZero = false, assignedLater = false;
  Block *block = &function.getBody().front();
  auto enter = [&](Block *target, OperandRange operands) {
    SmallVector<Attribute> values;
    for (Value operand : operands)
      values.push_back(known.lookup(operand));
    for (auto [argument, value] :
         llvm::zip_equal(target->getArguments(), values))
      known[argument] = value;
    block = target;
  };
  for (;;) {
    for (Operation &op : *block) {
      if (trace.executed.size() == maxExecutedOperations || op.getNumRegions())
        return std::nullopt;
      trace.executed.push_back({&op});
      if (auto branch = dyn_cast<cf::BranchOp>(op)) {
        enter(branch.getDest(), branch.getDestOperands());
        break;
      }
      if (auto branch = dyn_cast<cf::CondBranchOp>(op)) {
        auto condition =
            dyn_cast_or_null<IntegerAttr>(known.lookup(branch.getCondition()));
        if (!condition)
          return std::nullopt;
        if (condition.getValue().isZero()) {
          trace.executed.back().successor = 1;
          enter(branch.getFalseDest(), branch.getFalseDestOperands());
        } else {
          enter(branch.getTrueDest(), branch.getTrueDestOperands());
        }
        break;
      }
      if (auto delay = dyn_cast<sim::SimSuspendDelayOp>(op)) {
        auto amount =
            dyn_cast_or_null<IntegerAttr>(known.lookup(delay.getDelay()));
        if (!amount || amount.getValue().getActiveBits() > 62)
          return std::nullopt;
        // Only a positive delay resumes in the Active region of a new slot.
        if (amount.getValue().isZero() ||
            (delay.getResumeRegionAttr() &&
             delay.getResumeRegionAttr().getValue() !=
                 sim::EventRegion::Active))
          trace.lastEffect = trace.executed.size();
        time += amount.getValue().getZExtValue();
        if (time >> 62)
          return std::nullopt;
        enter(delay.getContinuation(), delay.getContinuationOperands());
        for (const State &state : states)
          if (state.block == block && state.level == level &&
              state.known.size() == known.size() &&
              llvm::equal(state.known, known)) {
            // An effect within the cycle comes back in every period.
            if (state.executed < trace.lastEffect)
              return std::nullopt;
            trace.cycleStart = state.events;
            trace.cycleTime = time - state.time;
            return trace;
          }
        states.push_back({block, level, known, trace.events.size(),
                          trace.executed.size(), time});
        break;
      }
      if (op.hasTrait<OpTrait::IsTerminator>())
        return std::nullopt;
      if (auto load = dyn_cast<sim::SimRefLoadOp>(op);
          load && load.getReference() == clock) {
        // Another process may have written the bit since time zero.
        trace.dependsOnStartup |= time && !assignedLater && usedAtTimeZero;
        usedAtTimeZero |= !time;
        known[load.getResult()] =
            getLevelAttr(load.getResult().getType(), level);
        continue;
      }
      if (auto store = dyn_cast<sim::SimRefStoreOp>(op);
          store && store.getReference() == clock) {
        auto value = getLevel(known.lookup(store.getValue()));
        if (!value)
          return std::nullopt;
        level = *value;
        usedAtTimeZero |= !time;
        assignedLater |= time != 0;
        trace.events.push_back({time, level, trace.executed.size()});
        continue;
      }
      if (llvm::is_contained(op.getOperands(), clock))
        return std::nullopt;
      if (isMemoryEffectFree(&op)) {
        SmallVector<Attribute> operands;
        for (Value operand : op.getOperands())
          operands.push_back(known.lookup(operand));
        // Fold a copy: a folder may also update its operation in place.
        Operation *copy = op.clone();
        SmallVector<OpFoldResult> results;
        bool folded = succeeded(copy->fold(operands, results)) &&
                      results.size() == op.getNumResults();
        for (auto [index, result] : llvm::enumerate(op.getResults())) {
          Attribute value;
          if (folded) {
            value = dyn_cast<Attribute>(results[index]);
            if (!value)
              value = known.lookup(cast<Value>(results[index]));
          }
          known[result] = value;
        }
        copy->destroy();
        continue;
      }
      for (Value result : op.getResults())
        known[result] = {};
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op))
        continue;
      // An assignment of another variable belongs in front of the regime. A
      // call could write the bit behind a handle, and the generated loop takes
      // no other effect in the startup of a clock.
      auto store = dyn_cast<sim::SimRefStoreOp>(op);
      if (!store)
        return std::nullopt;
      trace.otherTargets.push_back(store.getReference());
      trace.lastEffect = trace.executed.size();
    }
  }
}

/// How long the bit stays at one and at zero from event `entry` on. An
/// assignment that keeps the level is no event of the bit.
std::optional<std::pair<uint64_t, uint64_t>>
getRecurrence(const ClockTrace &trace, size_t entry) {
  // Only what repeats goes on for ever: the changes in front of the cycle prove
  // nothing. The cycle ends at the level that it starts from, so it has a
  // change exactly when one of its assignments leaves that level.
  if (llvm::all_of(ArrayRef(trace.events).drop_front(trace.cycleStart),
                   [&](const ClockEvent &event) {
                     return event.level == trace.events.back().level;
                   }))
    return std::nullopt;
  SmallVector<ClockEvent> changes{trace.events[entry]};
  auto append = [&](ClockEvent event) {
    if (event.level == changes.back().level)
      return true;
    if (event.time == changes.back().time)
      return false;
    changes.push_back(event);
    return true;
  };
  for (const ClockEvent &event : ArrayRef(trace.events).drop_front(entry + 1))
    if (!append(event))
      return std::nullopt;
  // Repeat the cycle until each of its changes has a next one.
  for (unsigned round = 1; round != 4; ++round)
    for (ClockEvent event :
         ArrayRef(trace.events).drop_front(trace.cycleStart)) {
      event.time += round * trace.cycleTime;
      if (!append(event))
        return std::nullopt;
    }
  if (changes.size() < 3)
    return std::nullopt;
  uint64_t duration[2] = {0, 0};
  for (auto [from, to] : llvm::zip(changes, ArrayRef(changes).drop_front())) {
    if (from.level >= Unknown || to.level >= Unknown)
      return std::nullopt;
    uint64_t &expected = duration[from.level];
    if (expected && expected != to.time - from.time)
      return std::nullopt;
    expected = to.time - from.time;
  }
  return std::pair(duration[One], duration[Zero]);
}

std::optional<ClockWave> deriveClockWave(sim::SimFuncOp function, Value clock) {
  bool twoState =
      cast<sim::RefType>(clock.getType()).getElementType().isInteger(1);
  SmallVector<ClockTrace, 4> traces;
  for (Level level : {Zero, One, Unknown, HighImpedance}) {
    if (twoState && level >= Unknown)
      break;
    auto trace = traceClock(function, clock, level);
    if (!trace)
      return std::nullopt;
    traces.push_back(std::move(*trace));
  }
  const ClockTrace &first = traces.front();
  for (size_t entry = 0; entry != first.events.size(); ++entry) {
    const ClockEvent &event = first.events[entry];
    // Whatever the bit held before, the process takes the same way. What it
    // computes from the bit on that way may differ: the copy computes it too.
    auto prefix = ArrayRef(first.executed).take_front(event.executed);
    if (llvm::any_of(traces, [&](const ClockTrace &trace) {
          return entry >= trace.events.size() ||
                 trace.events[entry].time != event.time ||
                 trace.events[entry].executed != event.executed ||
                 ArrayRef(trace.executed).take_front(event.executed) != prefix;
        }))
      return std::nullopt;
    auto times = getRecurrence(first, entry);
    if (!times || getRecurrence(traces[One], entry) != times ||
        llvm::any_of(traces, [&](const ClockTrace &trace) {
          return event.executed < trace.lastEffect;
        }))
      continue;
    // Either the process assigns constants, or it inverts what it found. An
    // inversion keeps x, and both levels must last equally long, as the bit
    // can start at either.
    if (traces[One].events[entry].level != event.level) {
      if (times->first != times->second)
        continue;
      if (!twoState) {
        auto staysUnknown = [&](const ClockTrace &trace) {
          return llvm::all_of(
              ArrayRef(trace.events).drop_front(entry),
              [](const ClockEvent &event) { return event.level == Unknown; });
        };
        if (!staysUnknown(traces[Unknown]) ||
            !staysUnknown(traces[HighImpedance]))
          continue;
      }
    } else if (!twoState &&
               (traces[Unknown].events[entry].level != event.level ||
                traces[HighImpedance].events[entry].level != event.level ||
                getRecurrence(traces[Unknown], entry) != times ||
                getRecurrence(traces[HighImpedance], entry) != times)) {
      continue;
    }
    // One assignment per time slot, also before the regime.
    for (auto [one, two] :
         llvm::zip(first.events, ArrayRef(first.events).drop_front()))
      if (one.time == two.time && two.executed <= event.executed)
        return std::nullopt;
    ClockWave wave;
    wave.reference = clock;
    wave.prefix.assign(prefix.begin(), prefix.end());
    wave.entry = cast<sim::SimRefStoreOp>(prefix.back().op);
    wave.otherTargets = first.otherTargets;
    wave.dependsOnStartup =
        !event.time || llvm::any_of(traces, [](const ClockTrace &trace) {
          return trace.dependsOnStartup;
        });
    std::tie(wave.highTime, wave.lowTime) = *times;
    return wave;
  }
  return std::nullopt;
}

} // namespace

std::optional<ClockWave> deriveClockWave(sim::SimFuncOp function) {
  if (!isRootDesignProcess(function))
    return std::nullopt;
  // Only processes that wait for time alone can qualify.
  llvm::SmallSetVector<Value, 4> candidates;
  bool waitsForTime = false;
  for (Block &block : function.getBody())
    for (Operation &op : block) {
      if (sim::isSuspensionOp(&op)) {
        if (!isa<sim::SimSuspendDelayOp>(op))
          return std::nullopt;
        waitsForTime = true;
      }
      if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
        if (sim::getPackedWidth(store.getValue().getType()) == 1)
          candidates.insert(store.getReference());
    }
  if (!waitsForTime)
    return std::nullopt;
  for (Value clock : candidates)
    if (auto wave = deriveClockWave(function, clock))
      return wave;
  return std::nullopt;
}

bool isCovergroupClockingSamplerActor(sim::SimFuncOp function) {
  return isCovergroupClockingSamplerActorImpl(function);
}

bool isNegativeTimingDelayCommit(sim::SimFuncOp function) {
  if (!function ||
      !sim::has<sim::metadata::NegativeTimingDelayCommit>(function) ||
      !function->hasAttr("internal") ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private ||
      function.getEntryKind() != sim::EntryKind::Fork ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      function.getDomain() != sim::ExecutionDomain::Design ||
      function.getNumArguments() != 2 ||
      function.getBody().getBlocks().size() != 2)
    return false;
  Block &entry = function.getBody().front();
  Block &publish = function.getBody().back();
  if (publish.getNumArguments() != 1 ||
      publish.getArgument(0).getType() != entry.getArgument(1).getType())
    return false;
  auto entryIt = entry.begin();
  auto constant = entryIt == entry.end()
                      ? sim::SimTimeConstantOp{}
                      : dyn_cast<sim::SimTimeConstantOp>(&*entryIt++);
  auto delay = entryIt == entry.end()
                   ? sim::SimSuspendDelayOp{}
                   : dyn_cast<sim::SimSuspendDelayOp>(&*entryIt++);
  if (!constant || !delay || entryIt != entry.end() ||
      constant.getValue() == 0 || !delay.getTimingAttr() ||
      delay.getTimingAttr().getKind() !=
          schedule::ComputeTimingKind::Calendar ||
      delay.getResumeRegion() != sim::EventRegion::Active ||
      delay.getDelay() != constant.getResult() ||
      delay.getContinuation() != &publish ||
      delay.getContinuationOperands().size() != 1 ||
      delay.getContinuationOperands().front() != entry.getArgument(1))
    return false;
  auto publishIt = publish.begin();
  auto storage = publishIt == publish.end()
                     ? sim::SimContextStorageOp{}
                     : dyn_cast<sim::SimContextStorageOp>(&*publishIt++);
  auto store = publishIt == publish.end()
                   ? sim::SimRefStoreOp{}
                   : dyn_cast<sim::SimRefStoreOp>(&*publishIt++);
  auto terminate = publishIt == publish.end()
                       ? sim::SimReturnOp{}
                       : dyn_cast<sim::SimReturnOp>(&*publishIt++);
  return storage && store && terminate && publishIt == publish.end() &&
         storage.getExecutionContext() == entry.getArgument(0) &&
         store.getReference() == storage.getResult() &&
         store.getValue() == publish.getArgument(0) &&
         terminate.getOperands().empty();
}

bool isNegativeTimingDelayMonitorSpawn(sim::SimSpawnOp spawn,
                                       sim::SimFuncOp target) {
  sim::SimFuncOp monitor = spawn->getParentOfType<sim::SimFuncOp>();
  if (!monitor || !target || !isNegativeTimingDelayCommit(target) ||
      !sim::has<sim::metadata::NegativeTimingTransportActivation>(spawn) ||
      !sim::has<sim::metadata::NegativeTimingDelayMonitor>(monitor) ||
      !monitor->hasAttr("internal") ||
      SymbolTable::getSymbolVisibility(monitor) !=
          SymbolTable::Visibility::Private ||
      monitor.getEntryKind() != sim::EntryKind::Always ||
      monitor.getHomeRegion() != sim::EventRegion::Active ||
      monitor.getDomain() != sim::ExecutionDomain::Design ||
      monitor.getNumArguments() != 2 ||
      monitor.getBody().getBlocks().size() != 3 ||
      spawn.getCallee() != target.getSymName() ||
      !spawn.getResult().use_empty())
    return false;
  Value context = monitor.getBody().front().getArgument(0);
  Value source = monitor.getBody().front().getArgument(1);
  auto capture = monitor.getArgAttrOfType<sim::CaptureKindAttr>(
      1, sim::metadata::CaptureKind::getNameStr());
  auto descriptor = monitor.getArgAttrOfType<IntegerAttr>(
      1, sim::metadata::DescriptorId::getNameStr());
  bool exactSource = (isa<sim::RefType>(source.getType()) && capture &&
                      capture.getValue() == sim::CaptureKind::Storage) ||
                     (isa<sim::NetType>(source.getType()) && capture &&
                      capture.getValue() == sim::CaptureKind::Net);
  if (!exactSource || !descriptor)
    return false;

  Block &entry = monitor.getBody().front();
  Block &wait = *std::next(monitor.getBody().begin());
  Block &changed = monitor.getBody().back();
  auto entryBranch = dyn_cast<cf::BranchOp>(entry.getTerminator());
  auto suspend = dyn_cast<sim::SimSuspendChangeOp>(wait.getTerminator());
  auto back = dyn_cast<cf::BranchOp>(changed.getTerminator());
  if (entry.getNumArguments() != 2 || wait.getNumArguments() != 0 ||
      changed.getNumArguments() != 0 ||
      std::distance(entry.begin(), entry.end()) != 1 ||
      std::distance(wait.begin(), wait.end()) != 1 ||
      std::distance(changed.begin(), changed.end()) != 3 || !entryBranch ||
      entryBranch.getDest() != &wait || !suspend ||
      suspend.getWatched() != source || suspend.getContinuation() != &changed ||
      !suspend.getContinuationOperands().empty() || !back ||
      back.getDest() != &wait || !back.getDestOperands().empty())
    return false;
  Operation &readOperation = changed.front();
  Value current;
  if (auto read = dyn_cast<sim::SimRefLoadOp>(readOperation)) {
    if (read.getReference() != source)
      return false;
    current = read.getResult();
  } else if (auto read = dyn_cast<sim::SimNetReadOp>(readOperation)) {
    if (read.getNet() != source)
      return false;
    current = read.getResult();
  } else {
    return false;
  }
  return &*std::next(changed.begin()) == spawn.getOperation() &&
         spawn.getNumOperands() == 2 && spawn.getOperand(0) == context &&
         spawn.getOperand(1) == current;
}

bool isNegativeTimingDelayMonitor(sim::SimFuncOp function) {
  // The marker comes first: an uncached symbol lookup below scans the design.
  if (!function ||
      !sim::has<sim::metadata::NegativeTimingDelayMonitor>(function) ||
      function.getBody().getBlocks().size() != 3)
    return false;
  Block &changed = function.getBody().back();
  if (std::distance(changed.begin(), changed.end()) != 3)
    return false;
  auto spawn = dyn_cast<sim::SimSpawnOp>(&*std::next(changed.begin()));
  sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
  sim::SimFuncOp target =
      design && spawn ? design.lookupSymbol<sim::SimFuncOp>(spawn.getCallee())
                      : sim::SimFuncOp{};
  return spawn && isNegativeTimingDelayMonitorSpawn(spawn, target);
}

namespace {
/// The signals that may be a free-running clock: those that such a source
/// writes, and those that a process writes that reads nothing but one of them,
/// as the port of a module does.
class ClockSignals {
  using Signal = std::pair<schedule::ComputeResourceKind, uint64_t>;

public:
  explicit ClockSignals(ArrayRef<sim::SimFuncOp> functions) {
    SmallVector<std::pair<Signal, Signal>> copies;
    for (sim::SimFuncOp function : functions) {
      ArrayAttr effects = function.getEffectSummaryAttr();
      if (!effects)
        continue;
      llvm::SmallSetVector<Signal, 2> reads, writes;
      for (auto effect : effects.getAsRange<schedule::ComputeEffectAttr>()) {
        if (effect.getTarget() != schedule::ComputeTargetKind::Descriptor)
          continue;
        Signal signal{effect.getResource(), effect.getDescriptor()};
        if (effect.getEffect() == schedule::ComputeEffectKind::Read)
          reads.insert(signal);
        else if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
          writes.insert(signal);
      }
      if (matchPeriodicClock(function))
        signals.insert(writes.begin(), writes.end());
      else if (reads.size() == 1 && writes.size() == 1)
        copies.emplace_back(reads.front(), writes.front());
    }
    for (bool changed = true; changed;) {
      changed = false;
      for (auto [source, copy] : copies)
        changed |= signals.contains(source) && signals.insert(copy).second;
    }
  }
  /// Whether nothing but these signals ends the wait. Any other one that it
  /// lists needs an owner beside the preparation of the periodic loop.
  bool coverWaitOf(schedule::ComputeFragmentAttr fragment) const {
    bool watches = false;
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
        continue;
      watches = true;
      if (!signals.contains({effect.getResource(), effect.getDescriptor()}))
        return false;
    }
    return watches;
  }

private:
  llvm::SmallDenseSet<Signal, 8> signals;
};
} // namespace

bool isUnguardedFinishingWaiter(sim::SimFuncOp function) {
  if (!function || function.isExternal() ||
      function.getEntryKind() != sim::EntryKind::Initial ||
      schedule::has<schedule::Field::InitialLiveSlot>(function) ||
      schedule::has<schedule::Field::ClockedControl>(function) ||
      schedule::has<schedule::Field::ArmingCopy>(function))
    return false;
  // The shape a generated eval body starts from (MaterializeComputeFusion.cpp):
  // one typed suspension, a signal wait. Its resume region is not checked: a
  // wait that resumes outside Active gets no eval body either, so withholding
  // it costs nothing.
  unsigned suspensions = 0, signalWaits = 0;
  bool finishes = false;
  function.walk([&](Operation *operation) {
    suspensions += sim::isTypedSuspensionOp(operation);
    signalWaits += isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                       sim::SimSuspendAnyOp, sim::SimSuspendObserveOp>(
        operation);
    finishes |= isa<sim::SimReturnOp>(operation);
  });
  return finishes && suspensions == 1 && signalWaits == 1;
}

InitialBootstrap classifyInitialBootstrapWait(Operation *wait) {
  if (!wait || wait->getNumSuccessors() != 1)
    return InitialBootstrap::None;
  if (wait->getSuccessor(0)->getNumArguments() != 0)
    return InitialBootstrap::Loop;
  Block *start = wait->getBlock();
  SmallVector<Block *> pending(start->getSuccessors().begin(),
                               start->getSuccessors().end());
  llvm::SmallPtrSet<Block *, 16> seen;
  while (!pending.empty()) {
    Block *block = pending.pop_back_val();
    if (block == start)
      return InitialBootstrap::None;
    if (seen.insert(block).second)
      llvm::append_range(pending, block->getSuccessors());
  }
  return InitialBootstrap::Once;
}

bool resumesInEvalRegion(Operation *wait) {
  if (schedule::has<schedule::Field::BlockEventClauses>(wait))
    return false;
  auto region = wait->getAttrOfType<sim::EventRegionAttr>("resume_region");
  return !region || region.getValue() == sim::EventRegion::Active ||
         region.getValue() == sim::EventRegion::Inactive;
}

// An eval body starts at one event control. A second suspension or a
// resumable exit from a named block needs the process frame (IEEE 1800-2023
// 9.2.2, 9.4.2, 9.6.2). A delay alone has no signal fanout to own.
static bool needsRuntimeContinuation(sim::SimFuncOp function,
                                     const DenseSet<Block *> &uncertified) {
  using Kind = sim::EntryKind;
  auto kind = function.getEntryKind();
  if ((kind != Kind::Always && kind != Kind::AlwaysFF &&
       kind != Kind::AlwaysComb && kind != Kind::AlwaysLatch) ||
      function.getHomeRegion() != sim::EventRegion::Active)
    return false;
  unsigned continuations = 0;
  bool signalWait = false;
  for (Block &block : function.getBody()) {
    // An uncertified fragment gives the entire actor a checkpoint.
    if (uncertified.contains(&block))
      return false;
    Operation *op = block.getTerminator();
    if (!sim::isSuspensionOp(op))
      continue;
    // A later region already gives the runtime every continuation of this
    // process (hasRuntimeRegionWait).
    if (!resumesInEvalRegion(op))
      return false;
    ++continuations;
    signalWait |= isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                      sim::SimSuspendAnyOp>(op);
  }
  return signalWait && continuations > 1;
}

bool mayBecomeEvalPlan(ModuleOp module) {
  auto scheduler = schedule::get<schedule::Field::NativeScheduler>(module);
  return scheduler &&
         (scheduler.getValue() == schedule::NativeSchedulerMode::Eval ||
          scheduler.getValue() == schedule::NativeSchedulerMode::Auto) &&
         !schedule::has<schedule::Field::NativeSchedulerEvalDeclined>(module);
}

DelayRole classifyDelay(sim::SimSuspendDelayOp delay,
                        const NativeAOTAnalysis &plan) {
  DelayRole role;
  auto bound = getConstantDelayBound(delay.getDelay());
  if (bound && *bound)
    return role;
  role.mayBeZero = true;
  role.constant = bound.has_value();
  auto actor = delay->getParentOfType<sim::SimFuncOp>();
  role.activeHandoff =
      role.constant && delay.getResumeRegion() == sim::EventRegion::Active &&
      (schedule::has<schedule::Field::ActivePreemptionAfter>(delay) ||
       schedule::has<schedule::Field::ActivePreemptionRuns>(delay));
  // A ranked Active continuation returns to the runtime at its exact
  // checkpoint, or is another generated eval owner of the same actor
  // (EvalHandoffBodies). Its zero duration never enters Inactive.
  bool ranked = role.activeHandoff &&
                (plan.getRuntimeCheckpointActors().contains(actor) ||
                 schedule::has<schedule::Field::EvalHandoffBodies>(actor));
  // A zero wait for this time step's clocking block event resumes
  // after the Observed region, so no Inactive region intervenes
  // (1800-2023 14.10, 14.11). The runtime owns it (hasRuntimeRegionWait).
  bool lateResume = role.constant && !resumesInEvalRegion(delay);
  // An initial's only suspension, reached once, sets its deadline
  // during startup. A zero delay settles in the bootstrap drain,
  // before the clock loop takes ownership. A positive delay is an
  // ordinary runtime deadline (IEEE 1800-2023 4.4.2.3, 9.2.1, 9.4.1).
  bool slotted = plan.getActorSlots().contains(actor);
  bool initial = actor.getEntryKind() == sim::EntryKind::Initial;
  bool once = initial && !role.constant &&
              classifyInitialBootstrapWait(delay) == InitialBootstrap::Once;
  role.startup = once && slotted &&
                 llvm::count_if(actor.getBody(), [](Block &block) {
                   return sim::isSuspensionOp(block.getTerminator());
                 }) == 1;
  // Fork children, tasks, always procedures without a slot and one-shot
  // stimulus suspend on their runtime frame. The shared calendar puts
  // positive delays on the heap and drains #0 in Inactive before the NBA
  // barrier (IEEE 1800-2023 4.4.2.3-4, 4.5, 9.3.2, 9.4.1).
  auto module = actor->getParentOfType<ModuleOp>();
  role.runtimeFrame =
      (actor.getEntryKind() == sim::EntryKind::Fork ||
       actor.getEntryKind() == sim::EntryKind::Task ||
       (actor.getEntryKind() == sim::EntryKind::Always && !slotted) ||
       (once && !role.startup) ||
       (initial && role.constant &&
        schedule::has<schedule::Field::ForceGenericNBA>(module))) &&
      actor.getHomeRegion() == sim::EventRegion::Active &&
      !schedule::has<schedule::Field::EvalBody>(actor) &&
      (!delay.getResumeRegion() ||
       delay.getResumeRegion() == sim::EventRegion::Inactive);
  role.unshared =
      !ranked && !role.runtimeFrame && !lateResume && !role.startup;
  return role;
}

// A separate evaluator has a fixed cost even for a single flop.
static constexpr uint64_t minimumIslandCost = 1024;

// A split also pays for the shared calendar and the runtime subscriptions.
// Require enough generated work to save at least 8000 instructions per
// period, even with only a single light waiter (see hasLightWaiters).
static constexpr uint64_t minimumSplitCost = 4096;

static bool hasSplitCost(schedule::ComputeGraphAttr graph) {
  uint64_t cost = 0;
  if (graph)
    for (Attribute node : graph.getNodes())
      if (auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
          fragment && fragment.getTier() == schedule::ComputeTierKind::Native)
        cost += std::max<uint64_t>(fragment.getCost(), 1);
  return cost >= minimumSplitCost;
}

// A plan with repeating processes on the runtime pays only if the generated
// closure shares its time slots with them. An exclusive clock loop starts
// when the runtime waits for nothing that generated code writes, which such a
// process does on every pass, and the generic scheduler runs the whole design
// (IEEE 1800-2023 4.5, 9.4.2). Every fact that native planning needs to share
// the calendar has to hold in the two functions below; it decides the same
// from the physical plan. The first has the facts that no plan changes.
static bool mayShareCalendar(ModuleOp module, sim::SimDesignOp design,
                             ArrayRef<sim::SimFuncOp> functions) {
  if (cov::has<cov::Metrics>(module))
    return false;
  // Where VPI can write, a generated body may have to ask the runtime before
  // an access or pass its nonblocking assignments to it (10.6.2, 38.34). Only
  // the lowering finds out, and a plan of such bodies is worse than none.
  if (design.getComputeGraphAttr().getVpi() == schedule::ComputeVPIMode::Full)
    return false;
  const MonitorWatchAnalysis monitors(functions);
  return llvm::none_of(functions, [&](sim::SimFuncOp function) {
    // A foreign caller can enter through an export at any point (35.5.3).
    if (dpi::has<dpi::Export>(function))
      return true;
    // Only the predicate of a disable iff has its complete read set on the
    // transition bridge (16.12). The end of a time slot evaluates the arguments
    // of a watched monitor.
    if (function.getEntryKind() == sim::EntryKind::Observer &&
        !monitors.isArgument(function) &&
        !schedule::has<schedule::Field::ConcurrentCancelObserver>(function))
      return true;
    return function
        .walk([](Operation *op) {
          return isa<sim::SimCovergroupClockEventRegisterOp,
                     sim::SimCovergroupBlockEventRegisterOp>(op)
                     ? WalkResult::interrupt()
                     : WalkResult::advance();
        })
        .wasInterrupted();
  });
}

static bool canShareCalendar(sim::SimDesignOp design,
                             ArrayRef<sim::SimFuncOp> functions,
                             const NativeAOTAnalysis &plan) {
  schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
  llvm::StringMap<sim::SimFuncOp> actors;
  for (sim::SimFuncOp function : functions)
    actors.try_emplace(function.getSymName(), function);
  const MonitorWatchAnalysis monitors(functions);
  ComputeGraphBlockIndex blocks;
  for (Attribute node : graph.getNodes()) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(node);
    if (!fragment)
      continue;
    auto actor = actors.lookup(fragment.getFunction().getValue());
    if (!actor)
      return false;
    if (monitors.isWatched(actor))
      continue;
    bool slotted = plan.getActorSlots().contains(actor);
    bool runtimeFanout = plan.getRuntimeOwnedFanoutActors().contains(actor);
    bool watches = false;
    for (auto effect :
         fragment.getEffects().getAsRange<schedule::ComputeEffectAttr>()) {
      if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
        continue;
      watches = true;
      if (!slotted && isRuntimeWakeup(effect))
        continue;
      if (!isExactWatch(effect) &&
          !(slotted && effect.getDynamic() &&
            (effect.getResource() == schedule::ComputeResourceKind::Storage ||
             effect.getResource() == schedule::ComputeResourceKind::Net) &&
            effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
            !effect.getDeferred() && effect.getWidth() != 0))
        return false;
    }
    if (!watches || runtimeFanout)
      continue;
    // A generated owner needs one of the waits with a fanout row. The runtime
    // also tests the condition of an edge and counts repeated events.
    Block *block = blocks.lookup(actor, fragment.getBlock());
    Operation *wait = block ? block->getTerminator() : nullptr;
    auto clocks = dyn_cast_or_null<sim::SimSuspendClockSetOp>(wait);
    if (!isa_and_nonnull<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                         sim::SimSuspendAnyOp>(wait) &&
        (slotted || !(isa_and_nonnull<sim::SimSuspendEdgeIffOp,
                                      sim::SimSuspendEventOp>(wait) ||
                      (clocks && clocks.getRepeatEvent()))))
      return false;
  }
  return llvm::none_of(functions, [&](sim::SimFuncOp function) {
    return function
        .walk([&](Operation *op) {
          auto delay = dyn_cast<sim::SimSuspendDelayOp>(op);
          return delay && classifyDelay(delay, plan).unshared
                     ? WalkResult::interrupt()
                     : WalkResult::advance();
        })
        .wasInterrupted();
  });
}

bool isRuntimeClockCoordinator(sim::SimFuncOp function) {
  if (!function ||
      SymbolTable::getSymbolVisibility(function) !=
          SymbolTable::Visibility::Private ||
      function.getEntryKind() != sim::EntryKind::Always ||
      function.getHomeRegion() != sim::EventRegion::Observed ||
      function.getDomain() != sim::ExecutionDomain::Design ||
      (!sim::has<sim::metadata::TimingCheckCoordinator>(function) &&
       !sim::has<sim::metadata::MulticlockSequenceCoordinator>(function)))
    return false;
  unsigned clockWaits = 0;
  function.walk([&](sim::SimSuspendClockSetOp) { ++clockWaits; });
  return clockWaits == 1;
}

bool NativeAOTAnalysis::hasLightWaiters(sim::SimDesignOp design) const {
  if (!periodicClockCandidate || nativeGraphCost < minimumSplitCost)
    return false;

  // Retired instructions per slowest period. With one sampler the loop
  // saved about 6000 at 80 registers and 38000 at 2000. Allow 6000 for
  // scheduler dispatch and half an instruction per native graph cost unit
  // (the bank grew from 2100 to 52000 units). Count only admitted work.
  uint64_t saving = 6000 + nativeGraphCost / 2;
  // Every split process needs at least one resume. Avoid the clock and
  // writer analysis altogether for a large population of waiters.
  constexpr uint64_t safetyFactor = 4;
  constexpr uint64_t resumeCost = 500;
  if (runtimeWaiters.size() > saving / (safetyFactor * resumeCost))
    return false;

  WaiterLoadAnalysis loads(design);
  WaiterLoad total;
  for (Operation *actor : runtimeWaiters) {
    auto load = loads.compute(cast<sim::SimFuncOp>(actor));
    if (!load)
      return false;
    total.add(*load);
  }

  // Going from one to five delayed samples on an edge used up about
  // 3000 of the saving: 500 per resume plus the queue cost of a word.
  uint64_t cost =
      llvm::SaturatingMultiplyAdd(total.wakeups, resumeCost, total.queueCost);
  // A list of 64-bit variables changing together costs about 2000
  // instructions per published update, even with only one wakeup.
  cost = llvm::SaturatingMultiplyAdd(total.variablePublications, uint64_t{2000},
                                     cost);
  // Publishing a watched net can send its driver through a checkpoint.
  // A clock copy toggling twice per period lost about 10000 instructions
  // relative to waiting on the clock directly. Each driver pays to
  // publish even when several changes end just one wait.
  cost =
      llvm::SaturatingMultiplyAdd(total.netPublications, uint64_t{5000}, cost);
  // Settling and rearming can cause more than one wake-up in a wave.
  // Keep the unsplit plan unless the saving covers four times the estimate.
  return saving > llvm::SaturatingMultiply(cost, safetyFactor);
}

static bool isExplicitEval(ModuleOp module) {
  return schedule::get<schedule::Field::NativeScheduler>(module).getValue() ==
             schedule::NativeSchedulerMode::Eval &&
         !schedule::has<schedule::Field::NativeSchedulerAutoRequested>(module);
}

NativeAOTAnalysis NativeAOTAnalysis::compute(ModuleOp module) {
  // Explicit eval has no other executor for a process with several waits.
  bool split = false;
  if (mayBecomeEvalPlan(module))
    split = isExplicitEval(module) ||
            llvm::any_of(module.getOps<sim::SimDesignOp>(), [](auto design) {
              return schedule::has<schedule::Field::RuntimeWaiters>(design);
            });
  return compute(module, split);
}

// Whether a plan can leave a process to the runtime for its waits alone: the
// tests of compute() that need no other analysis.
static bool mayNeedRuntimeWaiter(sim::SimFuncOp function) {
  if (needsRuntimeContinuation(function, /*uncertified=*/{}))
    return true;
  return function.getEntryKind() != sim::EntryKind::Initial &&
         function
             .walk([](sim::SimSuspendClockSetOp clocks) {
               return clocks.getRepeatEvent() ? WalkResult::interrupt()
                                              : WalkResult::advance();
             })
             .wasInterrupted();
}

std::optional<NativeAOTAnalysis>
NativeAOTAnalysis::chooseSplit(ModuleOp module) {
  SmallVector<sim::SimFuncOp> functions;
  sim::SimDesignOp design;
  walkOutsideFunctionBodies(module, [&](Operation *operation) {
    if (auto function = dyn_cast<sim::SimFuncOp>(operation))
      functions.push_back(function);
    else if (auto candidate = dyn_cast<sim::SimDesignOp>(operation))
      design = candidate;
  });
  if (!design || !hasSplitCost(design.getComputeGraphAttr()) ||
      llvm::none_of(functions, mayNeedRuntimeWaiter) ||
      !mayShareCalendar(module, design, functions))
    return std::nullopt;
  NativeAOTAnalysis plan = compute(module, /*splitWaiters=*/true);
  // Even without clocked kernels the alternative may already be a partial
  // schedule. Keep it whenever a waiter's rate cannot be bounded.
  if (!plan.splitsWaiters() || !plan.isAOTCostEffective() ||
      !canShareCalendar(design, functions, plan) ||
      !plan.hasLightWaiters(design))
    return std::nullopt;
  return plan;
}

NativeAOTAnalysis NativeAOTAnalysis::choose(ModuleOp module) {
  bool mayBeEval = mayBecomeEvalPlan(module);
  bool explicitEval = mayBeEval && isExplicitEval(module);
  if (mayBeEval && !explicitEval)
    if (auto split = chooseSplit(module))
      return std::move(*split);
  return compute(module, /*splitWaiters=*/explicitEval);
}

bool NativeAOTAnalysis::choosesCostEffectivePlan(ModuleOp module) {
  bool mayBeEval = mayBecomeEvalPlan(module);
  bool explicitEval = mayBeEval && isExplicitEval(module);
  NativeAOTAnalysis whole = compute(module, /*splitWaiters=*/explicitEval);
  // choose() replaces a plan only by another cost-effective one.
  return whole.isAOTCostEffective() ||
         (mayBeEval && !explicitEval && chooseSplit(module));
}

NativeAOTAnalysis NativeAOTAnalysis::compute(ModuleOp module,
                                             bool splitWaiters) {
  NativeAOTAnalysis result;
  bool evalSchedulerRequested = mayBecomeEvalPlan(module);
  llvm::SmallDenseSet<Operation *> repeatEventCounters;
  auto isRuntimeClockActor = [&](sim::SimFuncOp function) {
    return isRuntimeClockCoordinator(function) ||
           (function && repeatEventCounters.contains(function));
  };
  bool invalidPlan = false;
  bool onlyConcurrentColdBoundaries = true;
  bool hasRuntimePathPublication = false;
  llvm::SmallDenseSet<Operation *> dynamicActors;
  llvm::SmallDenseSet<Operation *> bytecodeActors;
  // Boundary attribution is diagnostic only: it records which reason withheld
  // which fragment so a partial-admission decision can be measured instead of
  // inferred. It never participates in the admission proof itself.
  llvm::StringMap<unsigned> reasonIndices;
  SmallVector<std::string> reasonNames;
  llvm::DenseMap<Block *, SmallVector<unsigned>> blockReasons;
  // The first operation that sent each uncertified block to bytecode.
  llvm::DenseMap<Block *, Operation *> blockBlockers;
  llvm::DenseMap<Operation *, SmallVector<unsigned>> actorReasons;
  auto internReason = [&](StringRef reason) {
    auto [entry, inserted] =
        reasonIndices.try_emplace(reason, reasonNames.size());
    if (inserted)
      reasonNames.emplace_back(reason.str());
    return entry->second;
  };
  auto noteReason = [](SmallVector<unsigned> &indices, unsigned index) {
    if (!llvm::is_contained(indices, index))
      indices.push_back(index);
  };
  auto findContainingFunction = [](Operation *operation) {
    auto function = dyn_cast_or_null<sim::SimFuncOp>(operation);
    if (!function && operation)
      function = operation->getParentOfType<sim::SimFuncOp>();
    return function;
  };
  auto isConcurrentColdActor = [&](Operation *operation) {
    auto function = findContainingFunction(operation);
    if (!function)
      return false;
    // IEEE 1800-2017 16.14 multiclock assertions and Clause 31 timing checks
    // both require exact event-cohort ordering. Keep only their coordinator
    // actors as feature-local bytecode islands; surrounding ordinary actors
    // retain the generated AOT plan.
    if (isRuntimeClockActor(function))
      return true;
    if (isNegativeTimingDelayMonitor(function))
      return true;
    if (isNegativeTimingDelayCommit(function))
      return true;
    if (isCovergroupClockingSamplerActor(function))
      return true;
    if (sim::has<sim::metadata::SkewDeadlineHelper>(function)) {
      unsigned eventWaits = 0;
      unsigned delayedTriggers = 0;
      unsigned spawns = 0;
      function.walk([&](sim::SimSuspendEventOp) { ++eventWaits; });
      function.walk([&](sim::SimEventTriggerOp trigger) {
        delayedTriggers += trigger.getDelay() && trigger.getNonblocking();
      });
      function.walk([&](sim::SimSpawnOp) { ++spawns; });
      // IEEE 1800-2017 31.4.2/.3 timer checks use one compiler-owned,
      // once-spawned Reactive actor. Keep precisely that bounded helper as a
      // feature-local bytecode island; arbitrary user event loops cannot gain
      // forced-hybrid admission from the marker alone.
      return SymbolTable::getSymbolVisibility(function) ==
                 SymbolTable::Visibility::Private &&
             function->hasAttr("internal") &&
             function.getEntryKind() == sim::EntryKind::Always &&
             function.getHomeRegion() == sim::EventRegion::Reactive &&
             function.getDomain() == sim::ExecutionDomain::Design &&
             eventWaits == 1 && delayedTriggers == 0 && spawns == 0;
    }
    if (sim::has<sim::metadata::MulticlockSequenceEosCoordinator>(function))
      return SymbolTable::getSymbolVisibility(function) ==
                 SymbolTable::Visibility::Private &&
             function->hasAttr("internal") &&
             ::talos::schedule::has<
                 ::talos::schedule::Field::ConcurrentEosCoordinator>(
                 function) &&
             ::talos::schedule::has<
                 ::talos::schedule::Field::ConcurrentEosCounted>(function) &&
             ::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
                 function) &&
             function.getEntryKind() == sim::EntryKind::Final &&
             function.getHomeRegion() == sim::EventRegion::Active &&
             function.getDomain() == sim::ExecutionDomain::Design;
    if (!function->hasAttr("internal"))
      return false;
    return (::talos::schedule::has<::talos::schedule::Field::ConcurrentReport>(
                function) &&
            ::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
                function) &&
            function.getEntryKind() == sim::EntryKind::Fork &&
            function.getHomeRegion() == sim::EventRegion::Reactive) ||
           (::talos::schedule::has<::talos::schedule::Field::ConcurrentCancel>(
                function) &&
            ::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
                function) &&
            ::talos::schedule::has<
                ::talos::schedule::Field::PrioritySignalResume>(function) &&
            function.getEntryKind() == sim::EntryKind::Fork &&
            (function.getHomeRegion() == sim::EventRegion::Active ||
             function.getHomeRegion() == sim::EventRegion::Reactive)) ||
           (::talos::schedule::has<::talos::schedule::Field::ConcurrentAbort>(
                function) &&
            ::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
                function) &&
            ::talos::schedule::has<
                ::talos::schedule::Field::PrioritySignalResume>(function) &&
            function.getEntryKind() == sim::EntryKind::Fork &&
            function.getHomeRegion() == sim::EventRegion::Reactive) ||
           (::talos::schedule::has<
                ::talos::schedule::Field::ConcurrentCancelObserver>(function) &&
            ::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
                function) &&
            function.getEntryKind() == sim::EntryKind::Observer) ||
           (::talos::schedule::has<
                ::talos::schedule::Field::ConcurrentAbortObserver>(function) &&
            ::talos::schedule::has<::talos::schedule::Field::DetachedControls>(
                function) &&
            function.getEntryKind() == sim::EntryKind::Observer);
  };
  auto rejectPlan = [&](StringRef reason, Operation *operation = nullptr) {
    invalidPlan = true;
    onlyConcurrentColdBoundaries = false;
    result.reasons.emplace_back(reason);
    result.designBlockers.push_back({reason.str(), operation});
  };
  // Bytecode blocks that are not exact cold boundaries.
  DenseSet<Block *> uncertifiedBlocks;
  auto requireBytecodeFragment = [&](Operation *operation, StringRef reason,
                                     bool certifiedCold = false) {
    bool uncertified = !certifiedCold && !isConcurrentColdActor(operation);
    if (uncertified)
      onlyConcurrentColdBoundaries = false;
    result.reasons.emplace_back(reason);
    auto function = operation->getParentOfType<sim::SimFuncOp>();
    if (!function || !operation->getBlock())
      return;
    if (uncertified) {
      uncertifiedBlocks.insert(operation->getBlock());
      blockBlockers.try_emplace(operation->getBlock(), operation);
    }
    noteReason(blockReasons[operation->getBlock()], internReason(reason));
    auto &fragments = result.bytecodeFragments[function.getOperation()];
    if (!llvm::is_contained(fragments, operation->getBlock()))
      fragments.push_back(operation->getBlock());
  };
  // Every caller pairs this with the requireBytecodeFragment above it, so the
  // actor inherits the reasons already recorded against its own blocks.
  DesignBlocker rootExclusion;
  auto excludeBytecodeActor = [&](Operation *operation) {
    if (auto function = operation->getParentOfType<sim::SimFuncOp>()) {
      bytecodeActors.insert(function.getOperation());
      if (function.getEntryKind() == sim::EntryKind::RootInitializer &&
          !rootExclusion.operation && native::isFallbackReportEnabled(module))
        rootExclusion = {result.reasons.back(), operation};
    }
  };
  auto excludeDynamicActor = [&](Operation *function, StringRef reason) {
    dynamicActors.insert(function);
    noteReason(actorReasons[function], internReason(reason));
  };

  // Every function and the last design, in walk order.
  SmallVector<sim::SimFuncOp> functions;
  sim::SimDesignOp design;
  walkOutsideFunctionBodies(module, [&](Operation *operation) {
    if (auto function = dyn_cast<sim::SimFuncOp>(operation))
      functions.push_back(function);
    else if (auto candidate = dyn_cast<sim::SimDesignOp>(operation))
      design = candidate;
  });

  // The runtime owns a watched monitor and the evaluation of its arguments, and
  // needs both only in a time slot that changes an argument.
  const MonitorWatchAnalysis monitors(functions);
  auto isMonitorWork = [&](sim::SimFuncOp function) {
    return monitors.isWatched(function) || monitors.isArgument(function);
  };

  // Native planning resolves the same recurrence to a physical bit.
  result.periodicClockCandidate = llvm::any_of(functions, [](auto function) {
    return matchClockToggle(function).has_value();
  });

  if (!design || !design.getComputeGraphAttr()) {
    rejectPlan("missing compute-graph metadata");
    return result;
  }
  DPIEffectAnalysis dpiEffects(design);
  // IEEE 1800-2023 35.5.3: a context import may write design state through
  // an export or VPI (H.9.5: only a context import may call VPI). A call that
  // may reach a design-visible export reenters SystemVerilog and stays
  // runtime-owned. A VPI write does not reenter: with VPI on, an eval
  // activation stops at every DPI call as a kernel checkpoint, and the runtime
  // publishes a write made inside a generated activation to its readers in
  // the same time slot (38.34, 9.4.2). The calltf of a user-defined system
  // task (36.8.3) is such VPI code: whether it may call an export is
  // simulator defined (35.5.3), and the runtime refuses an export call
  // outside an import call chain, so a simulation.vpi.user_system_task never
  // reenters and its caller stays native too.
  auto dpiCallMayReenter = [&](sim::SimDPICallOp call) {
    return dpiEffects.mayReachDesignThroughExports(call);
  };
  llvm::StringMap<sim::SimFuncOp> functionsByName;
  for (Operation &operation : design.getBody().front())
    if (auto function = dyn_cast<sim::SimFuncOp>(operation))
      functionsByName.try_emplace(function.getSymName(), function);
  auto lookupFunction = [&](StringRef name) -> sim::SimFuncOp {
    auto found = functionsByName.find(name);
    return found == functionsByName.end() ? sim::SimFuncOp{} : found->second;
  };
  ComputeGraphBlockIndex graphBlocks;
  schedule::ComputeGraphAttr graph = design.getComputeGraphAttr();
  if (graph.getVersion() != schedule::metadata::schemaVersion)
    rejectPlan("unsupported compute-graph version");
  if (graph.getWorkers() != 1)
    rejectPlan("AOT scheduling requires one worker");
  ArrayAttr nodes = graph.getNodes();
  // The AOT scheduler treats a repeat event counter as a clock coordinator.
  // When splitting waiters, eval can publish its primaries to the runtime
  // (9.4.5). Spawning a counter for an NBA needs a checkpoint (10.4.2).
  module.walk([&](sim::SimSuspendClockSetOp clocks) {
    auto function = clocks->getParentOfType<sim::SimFuncOp>();
    if (!function || !clocks.getRepeatEvent())
      return;
    if (!splitWaiters || function.getEntryKind() == sim::EntryKind::Initial)
      repeatEventCounters.insert(function);
    else
      result.runtimeWaiters.insert(function);
  });
  // Fragments ending in a latch whose termination the bounded-loop marker
  // proved (IEEE 1800-2023 12.7.1). Their process-order edge is the loop
  // backedge.
  auto isBoundedLatchFragment = [&](uint32_t node) {
    if (node >= nodes.size())
      return false;
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(nodes[node]);
    sim::SimFuncOp function =
        fragment ? lookupFunction(fragment.getFunction().getValue())
                 : sim::SimFuncOp{};
    Block *block =
        function ? graphBlocks.lookup(function, fragment.getBlock()) : nullptr;
    return block && block->mightHaveTerminator() &&
           ::talos::schedule::has<schedule::metadata::boundedLoopLatch>(
               block->getTerminator());
  };
  DenseMap<Operation *, bool> coldActors;
  auto isColdActor = [&](sim::SimFuncOp function) {
    auto [found, inserted] = coldActors.try_emplace(function);
    if (inserted)
      found->second = isConcurrentColdActor(function);
    return found->second;
  };
  DenseMap<uint32_t, SmallVector<schedule::ComputeEdgeAttr>> edgesBySource;
  DenseMap<uint32_t, bool> coldDeferredCommits;
  for (Attribute edgeAttribute : graph.getEdges()) {
    auto edge = dyn_cast<schedule::ComputeEdgeAttr>(edgeAttribute);
    if (edge)
      edgesBySource[edge.getSource()].push_back(edge);
    if (!edge || edge.getKind() != schedule::ComputeEdgeKind::DeferredStage ||
        edge.getSource() >= nodes.size())
      continue;
    auto source =
        dyn_cast<schedule::ComputeFragmentAttr>(nodes[edge.getSource()]);
    sim::SimFuncOp function =
        source ? lookupFunction(source.getFunction().getValue())
               : sim::SimFuncOp{};
    bool cold = function && isColdActor(function);
    auto [found, inserted] =
        coldDeferredCommits.try_emplace(edge.getTarget(), cold);
    if (!inserted)
      found->second &= cold;
  }
  DenseMap<Block *, schedule::ComputeFragmentAttr> fragmentsByBlock;
  for (auto [index, attribute] : llvm::enumerate(nodes)) {
    if (auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute)) {
      if (fragment.getId() != index)
        rejectPlan("compute-fragment IDs do not match the node inventory");
      sim::SimFuncOp function =
          lookupFunction(fragment.getFunction().getValue());
      Block *block = function
                         ? graphBlocks.lookup(function, fragment.getBlock())
                         : nullptr;
      if (!function || !block)
        rejectPlan("compute graph references a stale function or block");
      else {
        fragmentsByBlock.try_emplace(block, fragment);
        if (fragment.getTier() == schedule::ComputeTierKind::Native)
          continue;
        result.reasons.emplace_back(
            "compute graph contains a bytecode-only fragment");
        if (!isColdActor(function))
          onlyConcurrentColdBoundaries = false;
        auto &fragments = result.bytecodeFragments[function.getOperation()];
        if (!llvm::is_contained(fragments, block))
          fragments.push_back(block);
      }
      continue;
    }
    if (auto commit = dyn_cast<schedule::ComputeNBACommitAttr>(attribute)) {
      if (commit.getId() != index)
        rejectPlan("NBA commit IDs do not match the node inventory");
      if (!commit.getFrontierSites().empty())
        result.reasons.emplace_back(
            "NBA site requires DynamicFrontier storage");
      if (!commit.getFrontierSites().empty())
        onlyConcurrentColdBoundaries = false;
      continue;
    }
    if (auto commit = dyn_cast<schedule::ComputeEventCommitAttr>(attribute)) {
      if (commit.getId() != index)
        rejectPlan("event commit IDs do not match the node inventory");
      if (!commit.getSites().empty())
        result.reasons.emplace_back("deferred events require dynamic storage");
      if (!commit.getSites().empty() &&
          !coldDeferredCommits.lookup(commit.getId()))
        onlyConcurrentColdBoundaries = false;
      continue;
    }
    rejectPlan("compute graph contains an unknown node kind");
  }

  // Each worker only reads its own body.
  std::vector<SmallVector<std::pair<sim::SimSuspendDelayOp, ArrayAttr>, 0>>
      preemptions(functions.size());
  auto collectPreemptions = [&](size_t index) {
    functions[index].walk([&](sim::SimSuspendDelayOp delay) {
      ArrayAttr order =
          schedule::get<schedule::Field::ActivePreemptionAfter>(delay);
      if (!order)
        order = schedule::get<schedule::Field::ActivePreemptionRuns>(delay);
      if (order)
        preemptions[index].emplace_back(delay, order);
    });
  };
  if (walksConcurrently(module, functions.size()))
    parallelForChunked(module.getContext(), functions.size(),
                       collectPreemptions);
  else
    for (size_t index = 0; index != functions.size(); ++index)
      collectPreemptions(index);
  for (size_t index = 0; index != functions.size(); ++index) {
    sim::SimFuncOp function = functions[index];
    // A compiler-selected Active handoff can resume in the middle of this
    // activation (1800-2023 4.7). Its frame and re-arm check belong to the
    // canonical process. The named peers must participate in the same
    // ranked Active selection as the interrupted process.
    // With eval bodies for each handoff continuation, the generated evaluator
    // realizes the same suspension and ranked resumption itself.
    if (schedule::has<schedule::Field::EvalHandoffBodies>(function))
      continue;
    for (const auto &preemption : preemptions[index]) {
      sim::SimSuspendDelayOp delay = preemption.first;
      ArrayAttr order = preemption.second;
      auto admitRankedProcess = [&](sim::SimFuncOp member) {
        if (!member || !result.runtimeCheckpointActors.insert(member).second)
          return;
        result.runtimeCheckpointCauses[member] = {"active-preemption", delay};
      };
      admitRankedProcess(function);
      for (Attribute attr : order) {
        auto name = dyn_cast<FlatSymbolRefAttr>(attr);
        auto peer = name ? lookupFunction(name.getValue()) : sim::SimFuncOp{};
        if (!peer) {
          rejectPlan("Active preemption has an invalid source actor");
          break;
        }
        admitRankedProcess(peer);
      }
    }
    // IEEE 1800-2023 16.12: disable iff observes unsampled state, including
    // off-clock pulses. These detached compiler cancellation actors already
    // have priority runtime subscriptions. Keep those subscriptions on the
    // transition bridge instead of rejecting the independent static island.
    // Ordinary conditional waiters still need their own admission proof.
    if (isConcurrentColdActor(function) &&
        sim::isPrioritySignalResumeActor(function) &&
        schedule::has<schedule::Field::ConcurrentCancel>(function))
      result.runtimeOwnedFanoutActors.insert(function.getOperation());
    if (isCovergroupClockingSamplerActor(function))
      result.runtimeOwnedFanoutActors.insert(function.getOperation());
    if (isRuntimeClockActor(function)) {
      result.runtimeOwnedFanoutActors.insert(function.getOperation());
      if (sim::has<sim::metadata::NegativeTimingAdjusted>(function))
        result.negativeTimingFanoutActors.insert(function.getOperation());
    }
    if (!isNegativeTimingDelayMonitor(function))
      continue;
    result.runtimeOwnedFanoutActors.insert(function.getOperation());
    result.negativeTimingFanoutActors.insert(function.getOperation());
    // IEEE 1800-2017 31.9.1 makes the implicit delayed terminal a transport
    // copy of the original terminal. Keep this exact generated monitor in the
    // generic scheduler so its source wait is a real runtime subscription and
    // every source occurrence can register the positive-delay commit before
    // generated run-until advances time.
    result.reasons.emplace_back(
        "negative timing delay monitor requires runtime ordering");
    bytecodeActors.insert(function.getOperation());
  }

  // Clause 31.9.1 accepts only whole direct terminals in this tranche, so a
  // resource+descriptor key is the complete overlap index. Deduplicating here
  // makes writer classification linear in graph effects rather than quadratic
  // in the number of timing checks.
  DenseSet<uint64_t> runtimeObservedStorage;
  DenseSet<uint64_t> pathOutputs;
  bool unknownPathOutput = false;
  DenseSet<uint64_t> runtimeObservedNets;
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    sim::SimFuncOp function =
        fragment ? lookupFunction(fragment.getFunction().getValue())
                 : sim::SimFuncOp{};
    // Only the exact negative component joins the delayed-source publication
    // cohort. Unrelated Clause 31.7 coordinators in the same design retain
    // their established AOT plan.
    if (!fragment || !function ||
        !result.negativeTimingFanoutActors.contains(function.getOperation()))
      continue;
    for (Attribute effectAttribute : fragment.getEffects()) {
      auto effect = cast<schedule::ComputeEffectAttr>(effectAttribute);
      if (effect.getEffect() == schedule::ComputeEffectKind::Watch &&
          effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
          (effect.getResource() == schedule::ComputeResourceKind::Storage ||
           effect.getResource() == schedule::ComputeResourceKind::Net) &&
          !effect.getDynamic() && !effect.getDeferred() &&
          effect.getWidth() != 0)
        (effect.getResource() == schedule::ComputeResourceKind::Storage
             ? runtimeObservedStorage
             : runtimeObservedNets)
            .insert(effect.getDescriptor());
    }
  }
  for (sim::SimFuncOp function : functions) {
    if (function.getEntryKind() != sim::EntryKind::RootInitializer)
      continue;
    function.walk([&](sim::SimProceduralPathRegisterOp reg) {
      if (isa<sim::NetType>(reg.getDestination().getType()))
        return;
      if (auto root =
              reg.getDestination().getDefiningOp<sim::SimContextStorageOp>())
        pathOutputs.insert(root.getId());
      else
        unknownPathOutput = true;
      for (Value input : reg.getInputs()) {
        while (Operation *def = input.getDefiningOp()) {
          if (auto ex = dyn_cast<sim::SimNetExtractOp>(def))
            input = ex.getInput();
          else if (auto ex = dyn_cast<sim::SimRefExtractOp>(def))
            input = ex.getInput();
          else
            break;
        }
        if (auto net = input.getDefiningOp<sim::SimContextNetOp>())
          runtimeObservedNets.insert(net.getId());
        else if (auto storage = input.getDefiningOp<sim::SimContextStorageOp>())
          runtimeObservedStorage.insert(storage.getId());
      }
    });
  }
  auto overlapsRuntimeObservedSource = [&](schedule::ComputeEffectAttr write) {
    if (write.getEffect() != schedule::ComputeEffectKind::Write ||
        write.getTarget() != schedule::ComputeTargetKind::Descriptor ||
        (write.getResource() != schedule::ComputeResourceKind::Storage &&
         write.getResource() != schedule::ComputeResourceKind::Net) ||
        write.getDynamic() || write.getDeferred() || write.getWidth() == 0)
      return false;
    const DenseSet<uint64_t> &descriptors =
        write.getResource() == schedule::ComputeResourceKind::Storage
            ? runtimeObservedStorage
            : runtimeObservedNets;
    return descriptors.contains(write.getDescriptor());
  };
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    sim::SimFuncOp function =
        fragment ? lookupFunction(fragment.getFunction().getValue())
                 : sim::SimFuncOp{};
    if (!fragment || !function || isRuntimeClockActor(function) ||
        isNegativeTimingDelayMonitor(function) ||
        function.getEntryKind() == sim::EntryKind::RootInitializer)
      continue;
    // The fragment summary includes writes through callees and ref
    // actuals. Such a writer can also put a delivery on the runtime
    // calendar after the current activation (30.5.3).
    if ((unknownPathOutput || !pathOutputs.empty()) &&
        llvm::any_of(fragment.getEffects(), [&](Attribute attr) {
          auto effect = cast<schedule::ComputeEffectAttr>(attr);
          return effect.getDeferred() &&
                 effect.getEffect() == schedule::ComputeEffectKind::Write &&
                 (unknownPathOutput ||
                  effect.getTarget() !=
                      schedule::ComputeTargetKind::Descriptor ||
                  (effect.getResource() ==
                       schedule::ComputeResourceKind::Storage &&
                   pathOutputs.contains(effect.getDescriptor())));
        })) {
      hasRuntimePathPublication = true;
      if (Block *block = graphBlocks.lookup(function, fragment.getBlock())) {
        requireBytecodeFragment(block->getTerminator(),
                                "procedural path scheduling is runtime-owned");
        excludeBytecodeActor(block->getTerminator());
      }
    }
    if (!llvm::any_of(fragment.getEffects(), [&](Attribute effect) {
          return overlapsRuntimeObservedSource(
              cast<schedule::ComputeEffectAttr>(effect));
        }))
      continue;
    Block *block = graphBlocks.lookup(function, fragment.getBlock());
    if (!block)
      continue;
    // IEEE 1800-2017 Clause 31.7 primary occurrences and Clause 31.9.1
    // delayed-terminal source occurrences must reach their runtime-owned
    // observers in the publication cohort. Keep every non-root overlapping
    // writer activation behind a generic checkpoint; otherwise a generated
    // island could publish and advance time without waking the observer.
    if (!result.runtimeCheckpointActors.insert(function.getOperation()).second)
      continue;
    result.runtimeCheckpointCauses[function.getOperation()] = {
        "runtime-observed-source", nullptr};
    for (Block &owned : function.getBody())
      requireBytecodeFragment(owned.getTerminator(),
                              "runtime-observed source publication",
                              /*certifiedCold=*/true);
  }

  auto isolatesConcurrentColdActors = [&](schedule::ComputeGroupAttr group) {
    llvm::DenseSet<uint32_t> nonColdMembers;
    bool hasConcurrentColdActor = false;
    for (int64_t member : group.getFragments().asArrayRef()) {
      if (member < 0 || static_cast<uint64_t>(member) >= nodes.size())
        continue;
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
          nodes[static_cast<size_t>(member)]);
      sim::SimFuncOp function =
          fragment ? lookupFunction(fragment.getFunction().getValue())
                   : sim::SimFuncOp{};
      if (function && isColdActor(function))
        hasConcurrentColdActor = true;
      else if (fragment)
        nonColdMembers.insert(static_cast<uint32_t>(member));
    }
    if (!hasConcurrentColdActor)
      return false;

    llvm::DenseMap<uint32_t, SmallVector<uint32_t>> successors;
    llvm::DenseMap<uint32_t, unsigned> indegree;
    for (uint32_t source : nonColdMembers)
      for (auto edge : edgesBySource.lookup(source)) {
        if (!edge || edge.getKind() == schedule::ComputeEdgeKind::Resume ||
            edge.getKind() == schedule::ComputeEdgeKind::Spawn ||
            !nonColdMembers.contains(edge.getSource()) ||
            !nonColdMembers.contains(edge.getTarget()))
          continue;
        auto &targets = successors[edge.getSource()];
        if (llvm::is_contained(targets, edge.getTarget()))
          continue;
        targets.push_back(edge.getTarget());
      }

    SmallVector<uint32_t> members(nonColdMembers.begin(), nonColdMembers.end());
    auto components =
        computeStronglyConnectedComponents<uint32_t>(members, successors);

    llvm::DenseMap<uint32_t, unsigned> componentOf;
    for (auto [index, component] : llvm::enumerate(components))
      for (uint32_t member : component)
        componentOf[member] = index;
    llvm::DenseMap<uint32_t, SmallVector<uint32_t>> processSuccessors;
    for (uint32_t member : nonColdMembers)
      indegree.try_emplace(member, 0);
    for (uint32_t source : nonColdMembers)
      for (auto edge : edgesBySource.lookup(source)) {
        if (!edge ||
            edge.getKind() != schedule::ComputeEdgeKind::ProcessOrder ||
            isBoundedLatchFragment(edge.getSource()) ||
            !nonColdMembers.contains(edge.getSource()) ||
            !nonColdMembers.contains(edge.getTarget()) ||
            componentOf[edge.getSource()] != componentOf[edge.getTarget()])
          continue;
        auto &targets = processSuccessors[edge.getSource()];
        if (llvm::is_contained(targets, edge.getTarget()))
          continue;
        targets.push_back(edge.getTarget());
        ++indegree[edge.getTarget()];
      }
    SmallVector<uint32_t> ready;
    for (uint32_t member : nonColdMembers)
      if (indegree[member] == 0)
        ready.push_back(member);
    size_t visited = 0;
    while (!ready.empty()) {
      uint32_t member = ready.pop_back_val();
      ++visited;
      for (uint32_t successor : processSuccessors[member])
        if (--indegree[successor] == 0)
          ready.push_back(successor);
    }
    if (visited != nonColdMembers.size())
      return false;
    // IEEE 1800-2017 Clause 31 coordinators can close scheduling SCCs around
    // ordinary actors. Recompute the induced SCCs with every scheduling edge
    // (all except resume/spawn, matching ComputeGraph.cpp), then apply the same
    // ProcessOrder-cycle test used to distinguish a generic control loop from
    // native-ready-node convergence. Any remaining procedural cycle belongs
    // to the user design and cannot inherit coordinator-only hybrid admission.
    return true;
  };
  // Only fragments on a process-order cycle need control-loop fallback;
  // descendants of the cycle and state-driven members of the same SCC do not.
  // Condense the process-order subgraph and retain nontrivial components and
  // self-loops. Ignore proven bounded-loop backedges, as ComputeGraph.cpp does.
  // Finite activations may execute atomically under IEEE 1800 4.7 without
  // changing source or NBA order. Index edges once to avoid rescanning the
  // whole graph for each group.
  llvm::DenseMap<uint32_t, SmallVector<uint32_t>> processOrderSuccessors;
  for (Attribute edgeAttribute : graph.getEdges()) {
    auto edge = dyn_cast<schedule::ComputeEdgeAttr>(edgeAttribute);
    if (!edge || edge.getKind() != schedule::ComputeEdgeKind::ProcessOrder ||
        isBoundedLatchFragment(edge.getSource()))
      continue;
    processOrderSuccessors[edge.getSource()].push_back(edge.getTarget());
  }
  auto proceduralControlResidue = [&](schedule::ComputeGroupAttr group) {
    llvm::DenseSet<uint32_t> members;
    for (int64_t member : group.getFragments().asArrayRef())
      if (member >= 0 && static_cast<uint64_t>(member) < nodes.size())
        members.insert(static_cast<uint32_t>(member));
    llvm::DenseMap<uint32_t, SmallVector<uint32_t>> successors;
    for (uint32_t member : members)
      for (uint32_t target : processOrderSuccessors.lookup(member))
        if (members.contains(target))
          successors[member].push_back(target);

    // Iterative Tarjan: these subgraphs follow user process CFGs, so recursion
    // depth is attacker-visible in the worst case.
    llvm::DenseSet<uint32_t> residue;
    llvm::DenseMap<uint32_t, unsigned> discovery;
    llvm::DenseMap<uint32_t, unsigned> lowlink;
    llvm::DenseSet<uint32_t> onStack;
    SmallVector<uint32_t> componentStack;
    unsigned nextIndex = 0;
    struct Frame {
      uint32_t node;
      size_t next;
    };
    for (uint32_t root : members) {
      if (discovery.contains(root))
        continue;
      SmallVector<Frame> work{{root, 0}};
      discovery[root] = lowlink[root] = nextIndex++;
      componentStack.push_back(root);
      onStack.insert(root);
      while (!work.empty()) {
        Frame &frame = work.back();
        // lookup() returns the vector by value; keep a view of the map entry.
        ArrayRef<uint32_t> targets;
        if (auto found = successors.find(frame.node); found != successors.end())
          targets = found->second;
        if (frame.next < targets.size()) {
          uint32_t successor = targets[frame.next++];
          if (!discovery.contains(successor)) {
            discovery[successor] = lowlink[successor] = nextIndex++;
            componentStack.push_back(successor);
            onStack.insert(successor);
            work.push_back({successor, 0});
          } else if (onStack.contains(successor)) {
            lowlink[frame.node] =
                std::min(lowlink[frame.node], discovery[successor]);
          }
          continue;
        }
        uint32_t node = frame.node;
        work.pop_back();
        if (!work.empty())
          lowlink[work.back().node] =
              std::min(lowlink[work.back().node], lowlink[node]);
        if (lowlink[node] != discovery[node])
          continue;
        SmallVector<uint32_t> component;
        while (true) {
          uint32_t member = componentStack.pop_back_val();
          onStack.erase(member);
          component.push_back(member);
          if (member == node)
            break;
        }
        // A single fragment is only a control loop if it re-enters itself.
        bool cyclic = component.size() > 1 ||
                      llvm::is_contained(successors.lookup(node), node);
        if (cyclic)
          residue.insert(component.begin(), component.end());
      }
    }
    // ComputeGraph.cpp classified this group as a control loop because the same
    // process-order test found a cycle, so an empty residue means the two views
    // disagree. Withhold the whole group rather than admit it on a lost proof.
    if (residue.empty())
      return members;
    return residue;
  };
  for (Attribute regionAttribute : graph.getRegions()) {
    auto region = dyn_cast<schedule::ComputeRegionAttr>(regionAttribute);
    if (!region)
      continue;
    for (Attribute groupAttribute : region.getGroups()) {
      auto group = dyn_cast<schedule::ComputeGroupAttr>(groupAttribute);
      if (!group)
        continue;
      StringRef reason;
      bool actorLocalColdLoop = false;
      std::optional<llvm::DenseSet<uint32_t>> controlResidue;
      if (group.getSchedule() == schedule::ComputeScheduleKind::ControlLoop) {
        reason = "control-loop group requires bytecode scheduling";
        actorLocalColdLoop = isolatesConcurrentColdActors(group);
        // A process-order cycle never suspends, so it is a loop inside one
        // activation. IEEE 1800-2023 4.7 lets a simulator execute such a
        // statement sequence as one event, and compiled code runs the loop to
        // completion exactly as the interpreter does; a loop that cannot
        // finish hangs either executor (12.7.6). Its progress is decided by
        // its own control flow rather than by state change, which makes it
        // Tier-2 native work, not bytecode. Only the concurrent cold actors
        // of a Clause 31 coordinator loop keep the bytecode handoff.
        if (!actorLocalColdLoop)
          continue;
        controlResidue = proceduralControlResidue(group);
      }
      // Native ready-node scheduling is itself a dirty-set fixpoint: a write
      // that wakes an earlier-ranked member restarts the scan at that member.
      // Convergence SCCs therefore need no bytecode handoff.
      else if (group.getSchedule() ==
               schedule::ComputeScheduleKind::Convergence)
        continue;
      else if (group.getFragments().size() > 1)
        reason = "multi-member compute group requires bytecode scheduling";
      else
        continue;
      for (int64_t member : group.getFragments().asArrayRef()) {
        if (member < 0 || static_cast<uint64_t>(member) >= nodes.size())
          continue;
        if (controlResidue &&
            !controlResidue->contains(static_cast<uint32_t>(member)))
          continue;
        auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
            nodes[static_cast<size_t>(member)]);
        if (!fragment)
          continue;
        sim::SimFuncOp function =
            lookupFunction(fragment.getFunction().getValue());
        if (actorLocalColdLoop && !isColdActor(function))
          continue;
        Block *block = function
                           ? graphBlocks.lookup(function, fragment.getBlock())
                           : nullptr;
        if (block)
          requireBytecodeFragment(block->getTerminator(), reason);
      }
    }
  }

  sim::SimFuncOp root;
  for (sim::SimFuncOp function : functions)
    if (function.getEntryKind() == sim::EntryKind::RootInitializer)
      root = function;
  if (!root)
    rejectPlan("missing root initializer");
  // One concurrent walk gathers, in module walk order, every operation the
  // whole-module scans below look for. Nothing here changes the IR.
  SmallVector<Operation *> inventory =
      collectInWalkOrder<Operation *>(module, [](Operation *operation) {
        return isa<sim::SimSpawnOp, sim::SimClassMethodDeclOp,
                   sim::SimClassVirtualCallOp, sim::SimClassVirtualTaskCallOp,
                   sim::SimDPICallOp, sim::SimCallOp, sim::SimTaskCallOp,
                   sim::SimClassDirectCallOp, sim::SimProcessCurrentOp,
                   sim::SimProcessStatusOp, sim::SimSuspendAwaitOp,
                   sim::SimStorageDeclOp, sim::SimPassSwitchDeclOp,
                   sim::SimDisplayOp, sim::SimFinishOp>(operation);
      });
  DenseMap<StringRef, unsigned> rootSpawnCounts;
  DenseMap<StringRef, unsigned> totalSpawnCounts;
  if (root)
    root.walk(
        [&](sim::SimSpawnOp spawn) { ++rootSpawnCounts[spawn.getCallee()]; });
  SmallVector<sim::SimSpawnOp> allSpawns;
  for (Operation *operation : inventory)
    if (auto spawn = dyn_cast<sim::SimSpawnOp>(operation))
      allSpawns.push_back(spawn);
  for (sim::SimSpawnOp spawn : allSpawns)
    ++totalSpawnCounts[spawn.getCallee()];
  SmallVector<sim::SimFuncOp> staticNestedActors;
  // Evaluators of epoch-guarded deferred reports (IEEE 1800-2023 16.4.1,
  // 12.4.2.1) and $strobe displays (21.2.2). They run only when a report is
  // queued or a strobe executed, as runtime processes in the Observed or
  // Postponed region, and leave the rest of the design eligible.
  DenseSet<Operation *> reportEvaluators;
  auto isStaticPersistentMonitorSpawn = [&](sim::SimSpawnOp spawn,
                                            sim::SimFuncOp owner,
                                            sim::SimFuncOp target) {
    if (!isPersistentMonitorActor(target) ||
        owner.getEntryKind() != sim::EntryKind::Initial ||
        rootSpawnCounts.lookup(owner.getSymName()) != 1 ||
        totalSpawnCounts.lookup(target.getSymName()) != 1 ||
        spawn->getBlock() != &owner.getBody().front() ||
        !spawn.getResult().hasOneUse())
      return false;
    auto registration =
        dyn_cast<sim::SimMonitorRegisterOp>(*spawn.getResult().user_begin());
    return registration && registration.getProcess() == spawn.getResult();
  };
  // IEEE 1800-2023 16.4.1: a matured deferred report runs its action block, a
  // subroutine call, in the Reactive region. The evaluator, a runtime process
  // itself, starts it as another runtime process that runs to completion;
  // that start is no boundary of the plan. Find the evaluators first: walk
  // order may reach one before its spawn.
  DenseSet<Operation *> runtimeReportProcesses;
  for (sim::SimSpawnOp spawn : allSpawns)
    if (sim::isDeferredReportSpawn(spawn) || sim::isPostponedDisplaySpawn(spawn))
      if (sim::SimFuncOp target = lookupFunction(spawn.getCallee()))
        runtimeReportProcesses.insert(target.getOperation());
  SmallVector<Operation *> reportActions;
  for (sim::SimSpawnOp spawn : allSpawns) {
    auto owner = spawn->getParentOfType<sim::SimFuncOp>();
    sim::SimFuncOp target = lookupFunction(spawn.getCallee());
    if (owner && target && runtimeReportProcesses.contains(owner) &&
        !target
             .walk([](Operation *operation) {
               return sim::isSuspensionOp(operation) ? WalkResult::interrupt()
                                                     : WalkResult::advance();
             })
             .wasInterrupted())
      reportActions.push_back(target.getOperation());
  }
  runtimeReportProcesses.insert(reportActions.begin(), reportActions.end());
  llvm::for_each(allSpawns, [&](sim::SimSpawnOp spawn) {
    sim::SimFuncOp owner = spawn->getParentOfType<sim::SimFuncOp>();
    sim::SimFuncOp target = lookupFunction(spawn.getCallee());
    if (owner && target &&
        runtimeReportProcesses.contains(owner.getOperation()) &&
        runtimeReportProcesses.contains(target.getOperation())) {
      excludeDynamicActor(target.getOperation(), "deferred assertion report");
      reportEvaluators.insert(target.getOperation());
      return;
    }
    if (!owner || owner != root) {
      if (target && monitors.isWatched(target)) {
        // IEEE 1800-2023 21.2.3: starting a monitor is a cold runtime leaf of
        // the spawning activation, like a $strobe display below, wherever it
        // is and however often it runs. The monitor stays a runtime process,
        // and no generated code has to wake it.
        excludeDynamicActor(target.getOperation(), "monitor");
        reportEvaluators.insert(target.getOperation());
        return;
      }
      if (owner && target &&
          isStaticPersistentMonitorSpawn(spawn, owner, target)) {
        if (!llvm::is_contained(staticNestedActors, target))
          staticNestedActors.push_back(target);
        return;
      }
      bool concurrentCold = target && isConcurrentColdActor(target);
      if (sim::isDeferredReportSpawn(spawn) &&
          llvm::any_of(spawn.getOperands(), [](Value operand) {
            auto enqueue = operand.getDefiningOp<sim::SimDeferredEnqueueOp>();
            return enqueue &&
                   sim::has<sim::metadata::DeferredEpochStorage>(enqueue);
          })) {
        // IEEE 1800-2023 16.4.1: a pending deferred assertion report runs its
        // evaluator in the Observed, Reactive or Postponed region. A generated
        // activation queues and starts it inline when its captures hold no
        // managed handle (analysis::isDirectOutput); otherwise starting it is
        // a cold runtime leaf of the spawning activation (see
        // isColdRuntimeCheckpoint), like an immediate $error. The evaluator
        // itself stays a runtime process. The report's flush epoch (16.4.2)
        // lets the spawning process resume without the runtime seeing it.
        if (target) {
          excludeDynamicActor(target.getOperation(),
                              "deferred assertion report");
          reportEvaluators.insert(target.getOperation());
        }
        return;
      }
      if (sim::isPostponedDisplaySpawn(spawn)) {
        // IEEE 1800-2023 21.2.2: a $strobe display runs once, in the
        // Postponed region, and nothing waits for it. Starting it is a cold
        // runtime leaf of the spawning activation, like a deferred report
        // above; the display itself stays a runtime process.
        if (target) {
          excludeDynamicActor(target.getOperation(), "postponed display");
          reportEvaluators.insert(target.getOperation());
        }
        return;
      }
      if (isNegativeTimingDelayMonitorSpawn(spawn, target)) {
        // IEEE 1800-2017 31.9.1 transport commits must execute their first
        // calendar suspension before generated run-until may advance time.
        // Keep the descriptor-bound monitor actor native, but hand this exact
        // source-activation block to bytecode so the generic scheduler
        // registers the positive-delay deadline before re-entering AOT.
        requireBytecodeFragment(spawn, "negative timing transport activation",
                                /*certifiedCold=*/true);
      } else if (concurrentCold && !isNegativeTimingDelayCommit(target)) {
        result.reasons.emplace_back("dynamic spawn multiplicity");
      } else {
        requireBytecodeFragment(spawn, "dynamic spawn multiplicity");
      }
      if (target)
        excludeDynamicActor(target.getOperation(),
                            "dynamic spawn multiplicity");
      return;
    }
    if (rootSpawnCounts.lookup(spawn.getCallee()) != 1) {
      result.reasons.emplace_back("duplicate statically spawned process");
      onlyConcurrentColdBoundaries = false;
      if (target)
        excludeDynamicActor(target.getOperation(),
                            "duplicate statically spawned process");
    }
  });

  // A task with no time control runs to completion inside its caller's
  // activation, so for the schedule its call is an ordinary call (IEEE
  // 1800-2023 13.3). Only a task that may suspend, spawn, dispatch
  // dynamically, or take part in process control needs the runtime's
  // activation records. Recursion stays conservative: a cycle never settles.
  // A generated eval body cannot make a task call (MaterializeComputeFusion),
  // and an eval plan cannot own a process without one. Where the plan may
  // become an eval plan, every task enable therefore keeps its caller on the
  // runtime, and a task that enables another task is no plain task either.
  // This includes the auto scheduler, which the driver represents as eval
  // with auto_requested until it selects a backend: a missed owner would
  // disable its eval plan altogether. Without VPI most enables of a task that
  // never suspends are ordinary calls by now (TalosSimInline).
  TaskActivationAnalysis taskActivations(design, dpiCallMayReenter);
  auto isNonSuspendingTask = [&](sim::SimFuncOp task) {
    return taskActivations.isNonSuspending(
        task, /*taskEnables=*/!evalSchedulerRequested);
  };
  auto isNonSuspendingTaskCall = [&](Operation *operation) {
    auto call = dyn_cast<sim::SimTaskCallOp>(operation);
    return call && !evalSchedulerRequested &&
           isNonSuspendingTask(lookupFunction(call.getCallee()));
  };

  for (sim::SimFuncOp function : functions) {
    if ((function.getEntryKind() == sim::EntryKind::Task &&
         !isNonSuspendingTask(function)) ||
        (function.getEntryKind() == sim::EntryKind::Fork &&
         !llvm::is_contained(staticNestedActors, function) &&
         !reportEvaluators.contains(function.getOperation()))) {
      result.reasons.emplace_back("task, await, or join control is present");
      onlyConcurrentColdBoundaries &= isColdActor(function);
      excludeDynamicActor(function.getOperation(),
                          "task, await, or join control is present");
    }
    // Statically bound actors retain their semantic home region in the
    // scheduler record.  Native ready nodes are ranked from the region-ordered
    // compute graph, while hybrid arbitration compares queuedRegion before
    // rank and insertion sequence.  Observed, Reactive, and Postponed actors
    // therefore need no generic-only exclusion merely because they are not
    // Active.
  }
  bool processControlPresent = false, programExitPresent = false;
  llvm::SetVector<Operation *> netResolutionFunctions;
  // Generated eval owners call only scheduler-free code, so a net whose value
  // the runtime resolves (NativeEvalSpecialization's runtime driver
  // resolution: delayed nets, and every driven net once pass switches
  // connect components) keeps its drivers runtime-owned in the plans that
  // may become eval plans.
  bool evalCandidate = mayBecomeEvalPlan(module);
  bool hasPassSwitch = llvm::any_of(inventory, [](Operation *operation) {
    return isa<sim::SimPassSwitchDeclOp>(operation);
  });
  auto resolvesNetInRuntime = [&](Operation *operation) {
    return evalCandidate &&
           (isa<sim::SimDriverDriveDelayedNetOp>(operation) ||
            (hasPassSwitch &&
             isa<sim::SimDriverDriveOp, sim::SimDriverDriveInertialOp,
                 sim::SimDriverDriveInertialStrengthPairOp,
                 sim::SimDriverDriveChangedOp>(operation)));
  };
  // Only these operations reach a check below.
  SmallVector<Operation *> restricted = collectInWalkOrder<
      Operation *>(module, [&](Operation *operation) {
    return sim::isSuspensionOp(operation) || resolvesNetInRuntime(operation) ||
           isa<sim::SimProcessControlOp, sim::SimProgramExitOp,
               sim::SimPowerCancelNBAOp, sim::SimEventSnapshotRegisterOp,
               sim::SimEventSnapshotMaskOp, sim::SimEventSnapshotFlushOp,
               sim::SimPowerNBAOp, sim::SimPowerNBAViewOp,
               sim::SimProcessEventPendingOp, sim::SimSchedulerCohortOp,
               sim::SimDPICallOp, sim::SimDynamicOverrideOp,
               sim::SimRefStoreProceduralPathOp, sim::SimContinuousUpdateOp,
               sim::SimDriverDriveInertialOp,
               sim::SimDriverDriveInertialStrengthPairOp,
               sim::SimPassSwitchControlOp, sim::SimPassSwitchControlDelayedOp,
               sim::SimMosDriveDelayedOp, sim::SimOverrideOp,
               sim::SimReleaseOverrideOp, sim::SimManagedNBAEnqueueOp,
               sim::SimManagedNBAEnqueueMaskedOp,
               sim::SimReferencePathNBAEnqueueOp, sim::SimTaskCallOp,
               sim::SimClassVirtualTaskCallOp, sim::SimNBAEnqueueOp>(operation);
  });
  DenseSet<Operation *> eventWatchers;
  auto noteEventWatcher = [&](Operation *wait, ValueRange watched) {
    bool event = false;
    for (Value value : watched) {
      if (auto token = value.getDefiningOp<sim::SimManagedWatchOp>();
          token && token.getKind() == sim::ManagedWatchKind::Event) {
        event = true;
        continue;
      }
      auto ref = dyn_cast<sim::RefType>(value.getType());
      if (!ref)
        return;
      Type type = ref.getElementType();
      while (auto array = dyn_cast<sim::UnpackedArrayType>(type))
        type = array.getElementType();
      if (!isa<sim::EventType>(type))
        return;
    }
    auto fn = wait->getParentOfType<sim::SimFuncOp>();
    if (event &&
        (fn.getInternal() || fn.getEntryKind() == sim::EntryKind::Continuous ||
         fn.getEntryKind() == sim::EntryKind::PortInput ||
         fn.getEntryKind() == sim::EntryKind::PortOutput))
      eventWatchers.insert(fn);
  };
  for (Operation *operation : restricted) {
    sim::SimFuncOp container = findContainingFunction(operation);
    if (monitors.isWatched(container))
      continue;
    // IEEE 1800-2023 20.10 makes $fatal an implicit $finish. Both native
    // coordinators honor the shared finish request, including final actors;
    // generated eval requests a taken $finish or $fatal inline and stops at
    // the owner's termination poll, and routes a taken $stop through its
    // checkpoint transaction. An untaken fatal/stop must not disable the
    // entire native schedule. Batch-mode $stop uses the same runtime policy.
    if (isa<sim::SimProcessControlOp, sim::SimProgramExitOp>(operation)) {
      // A process handle names only a process that executed process::self()
      // (IEEE 1800-2023 9.7), and $exit kills the processes of its program
      // (24.7). Generated plans have no transactional actor
      // suspend/resume/kill protocol, and the runtime refuses control of an
      // actor a live plan owns, so the controller and every process it can
      // name (handle sources and their subprocesses, or the program's
      // processes; below) are runtime-owned. Other processes keep the plan
      // (two-tier P1e).
      requireBytecodeFragment(operation,
                              isa<sim::SimProgramExitOp>(operation)
                                  ? "program exit is runtime-owned"
                                  : "process control is runtime-owned");
      excludeBytecodeActor(operation);
      processControlPresent |= isa<sim::SimProcessControlOp>(operation);
      programExitPresent |= isa<sim::SimProgramExitOp>(operation);
    } else if (isa<sim::SimPowerCancelNBAOp>(operation)) {
      // IEEE 1801-2018 9.5.3: cancellation must see every pending update,
      // including one enqueued earlier in the same Active region. Generated
      // NBA accumulators do not yet expose cancellation, so retain the shared
      // runtime calendar for this design before assigning any NBA ownership.
      rejectPlan("power-loss NBA cancellation requires generic ordering",
                 operation);
    } else if (isa<sim::SimEventSnapshotRegisterOp, sim::SimEventSnapshotMaskOp,
                   sim::SimEventSnapshotFlushOp>(operation)) {
      rejectPlan("event snapshots require runtime publication boundaries",
                 operation);
    } else if (isa<sim::SimPowerNBAOp, sim::SimPowerNBAViewOp>(operation)) {
      rejectPlan("retention NBA guards require runtime commit ordering",
                 operation);
    } else if (isa<sim::SimProcessEventPendingOp>(operation) &&
               !isConcurrentColdActor(operation)) {
      // A concurrent disable revoker queries its runtime-owned canceller
      // from the same feature-local runtime island (IEEE 1800-2023 16.12).
      rejectPlan("pending signal events require runtime calendar ordering",
                 operation);
    } else if (isa<sim::SimSchedulerCohortOp>(operation)) {
      // Only the runtime activation consults an exchange snapshot. Its
      // evaluator resets the count instead (dropExchangeFilters), and the
      // coordinator's snapshots live within a single Active drain (4.4.2).
      auto actor = operation->getParentOfType<sim::SimFuncOp>();
      if (schedule::has<schedule::Field::ExchangeState>(operation) && actor &&
          actor.getEntryKind() == sim::EntryKind::AlwaysComb)
        continue;
      // IEEE 1801-2018 6.50/9.7 needs actual region boundaries. The closed
      // generated clock loop can advance time and commit NBAs without
      // entering that runtime protocol. Keep native coroutines until a
      // cohort-aware shared-calendar proof admits such a plan.
      rejectPlan("scheduler cohort requires runtime calendar ordering",
                 operation);
    } else if (auto call = dyn_cast<sim::SimDPICallOp>(operation)) {
      // An import whose exports cannot reach design state (IEEE 1800-2023
      // 35.5.1.3, 35.5.3; see DPIEffectAnalysis) neither suspends (35.5.1.5)
      // nor writes anything the compute graph does not already see through
      // its operands and results, so it runs inside the native activation
      // like a call.
      if (dpiCallMayReenter(call)) {
        requireBytecodeFragment(operation, "DPI reentrancy is present");
        excludeBytecodeActor(operation);
      }
    } else if (isa<sim::SimDynamicOverrideOp>(operation)) {
      // Dynamic override ownership (IEEE 1800-2023 10.6, an evaluator per
      // force or procedural assign with a variable expression) is outside
      // the static root inventory, so its targets have no guarded root
      // policy, and with a generated plan the native net resolver writes
      // resolved nets directly. Keep the scheduler runtime-owned until
      // force/release is reworked (two-tier V7); scoping it to the evaluator
      // alone would not protect a dynamically forced net (two-tier P1e).
      rejectPlan("dynamic override ownership requires generic ordering",
                 operation);
    } else if (isa<sim::SimRefStoreProceduralPathOp>(operation)) {
      hasRuntimePathPublication = true;
      // This operation may either publish storage immediately or insert a
      // keyed calendar transaction after per-bit path arbitration. The AOT
      // compute graph has no node/effect encoding for that dynamic choice, so
      // a generated ready-node closure could miss the storage notification or
      // fail to hand the timed transaction back to the runtime scheduler.
      // Keep only the containing procedural actor runtime-owned; unrelated
      // actors remain eligible for the native AOT plan.
      requireBytecodeFragment(operation,
                              "procedural path scheduling is runtime-owned");
      excludeBytecodeActor(operation);
    } else if (isa<sim::SimContinuousUpdateOp, sim::SimDriverDriveInertialOp,
                   sim::SimDriverDriveInertialStrengthPairOp>(operation) &&
               operation->getParentOfType<sim::SimFuncOp>().getEntryKind() ==
                   sim::EntryKind::Continuous) {
      // An explicit delayed continuous assignment evaluates once at time
      // zero, before it becomes event-driven (IEEE 1800-2023 10.3.3, 4.9.1),
      // and its update is an inertial calendar event. Keep only
      // that continuous process runtime-owned: the runtime runs its time-zero
      // evaluation and every later one, and its delayed update reaches tier-1
      // readers as an ordinary publication (ready bits). The rest of the
      // design keeps its generated plan (two-tier P1e).
      requireBytecodeFragment(operation,
                              "delayed continuous assignment is runtime-owned");
      excludeBytecodeActor(operation);
    } else if (isa<sim::SimPassSwitchControlOp>(operation)) {
      // IEEE 1800-2023 4.9.5, 28.8: a control change re-resolves the
      // channel's connected nets. The runtime applies that topology change,
      // resolves the nets and publishes their values like any runtime net
      // driver; a generated closure can neither make that call nor observe
      // the scheduler epoch, so only the controlling process is
      // runtime-owned. Readers of the nets keep the plan and are woken by
      // the publication (two-tier P1e).
      requireBytecodeFragment(operation, "switch control is runtime-owned");
      excludeBytecodeActor(operation);
    } else if (isa<sim::SimPassSwitchControlDelayedOp,
                   sim::SimMosDriveDelayedOp>(operation)) {
      // A delayed control or MOS contribution changes connectivity from a
      // runtime calendar event (IEEE 1800-2023 28.16): the runtime owns that
      // event, re-resolves the nets and publishes their values. Only the
      // process that schedules it is runtime-owned; readers keep the plan
      // and are woken by the publication (two-tier P1e).
      requireBytecodeFragment(operation,
                              "delayed switch contribution is runtime-owned");
      excludeBytecodeActor(operation);
    } else if (isa<sim::SimOverrideOp, sim::SimReleaseOverrideOp>(operation)) {
      requireBytecodeFragment(operation, "force/release state is present");
      excludeBytecodeActor(operation);
    } else if (isa<sim::SimManagedNBAEnqueueOp,
                   sim::SimManagedNBAEnqueueMaskedOp,
                   sim::SimReferencePathNBAEnqueueOp>(operation)) {
      requireBytecodeFragment(operation,
                              "managed or automatic NBA destination");
      excludeBytecodeActor(operation);
    } else if (auto clocks = dyn_cast<sim::SimSuspendClockSetOp>(operation)) {
      // Exact occurrence cohorts retain publication-wave state in the generic
      // scheduler. Keep only the feature coordinator in hybrid bytecode; all
      // ordinary assertion and procedural actors remain statically eligible.
      if (!clocks.getRepeatEvent() &&
          !isRuntimeClockCoordinator(findContainingFunction(operation))) {
        rejectPlan("clock cohort wait lacks exact coordinator provenance",
                   operation);
      } else {
        requireBytecodeFragment(operation,
                                "clock cohort wait requires runtime ordering");
        excludeBytecodeActor(operation);
      }
    } else if (isa<sim::SimSuspendEdgeIffOp, sim::SimSuspendObserveOp>(
                   operation)) {
      requireBytecodeFragment(operation, "computed or conditional wait");
      excludeBytecodeActor(operation);
    } else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(operation)) {
      // An explicit sensitivity list is a fixed direct wait when graph
      // provenance resolved every watched range to a storage/net descriptor.
      // Such waits use the same stable continuation and fanout records as the
      // one-handle change/edge forms.
      auto fragment = fragmentsByBlock.find(operation->getBlock());
      bool fixed =
          any.getSiteAttr() && any.getSiteAttr().getId() != 0 &&
          any.getWatched().size() != 0 && fragment != fragmentsByBlock.end() &&
          !::talos::schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(
              operation);
      unsigned watchCount = 0;
      if (fixed)
        for (Attribute effectAttribute : fragment->second.getEffects()) {
          auto effect = cast<schedule::ComputeEffectAttr>(effectAttribute);
          if (effect.getEffect() != schedule::ComputeEffectKind::Watch)
            continue;
          ++watchCount;
          fixed &=
              effect.getTarget() == schedule::ComputeTargetKind::Descriptor &&
              !effect.getDeferred() && effect.getWidth() != 0 &&
              (effect.getResource() == schedule::ComputeResourceKind::Storage ||
               effect.getResource() == schedule::ComputeResourceKind::Net) &&
              effect.getTrigger() != schedule::ComputeTriggerKind::None &&
              effect.getTrigger() != schedule::ComputeTriggerKind::Event;
        }
      fixed &= watchCount != 0;
      if (!fixed) {
        noteEventWatcher(operation, any.getWatched());
        requireBytecodeFragment(operation, "computed or conditional wait");
        excludeBytecodeActor(operation);
      }
    } else if (isa<sim::SimSuspendEventOp, sim::SimSuspendEventOrderOp>(
                   operation)) {
      requireBytecodeFragment(operation, "event wait requires dynamic state");
      excludeBytecodeActor(operation);
    } else if (isa<sim::SimSuspendMailboxOp, sim::SimSuspendSemaphoreOp>(
                   operation)) {
      requireBytecodeFragment(operation,
                              "managed wait requires dynamic runtime state");
      excludeBytecodeActor(operation);
    } else if (isNonSuspendingTaskCall(operation)) {
      // Completes within this activation, like a function call.
    } else if (isa<sim::SimSuspendAwaitOp, sim::SimSuspendJoinOp,
                   sim::SimSuspendChildrenOp, sim::SimTaskCallOp,
                   sim::SimClassVirtualTaskCallOp>(operation)) {
      requireBytecodeFragment(operation,
                              "task, await, or join control is present");
      excludeBytecodeActor(operation);
    } else if (auto delay = dyn_cast<sim::SimSuspendDelayOp>(operation)) {
      auto timing = delay.getTimingAttr();
      if (!timing ||
          timing.getKind() != schedule::ComputeTimingKind::Calendar) {
        result.reasons.emplace_back("dynamic deadline");
        onlyConcurrentColdBoundaries = false;
      }
    } else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(operation)) {
      auto site = nba->getAttrOfType<schedule::NBASiteAttr>("site");
      if (!site)
        requireBytecodeFragment(operation, "NBA site metadata is missing");
      else if (site.getTiming())
        requireBytecodeFragment(operation, "delayed NBA site");
      else if (site.getStorage() ==
               schedule::ComputeNBAStorageKind::DynamicFrontier)
        requireBytecodeFragment(operation,
                                "NBA site requires DynamicFrontier storage");
      if (!site || site.getTiming() ||
          site.getStorage() == schedule::ComputeNBAStorageKind::DynamicFrontier)
        excludeBytecodeActor(operation);
    } else if (isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp>(operation)) {
      if (auto change = dyn_cast<sim::SimSuspendChangeOp>(operation);
          change && isa<sim::ManagedWatchType>(change.getWatched().getType())) {
        noteEventWatcher(operation, change.getWatched());
        requireBytecodeFragment(operation,
                                "managed watch requires dynamic runtime state");
        excludeBytecodeActor(operation);
      } else if (::talos::schedule::has<
                     schedule::metadata::ownUpdatesIgnoredWait>(operation)) {
        requireBytecodeFragment(operation,
                                "own-update suppression requires runtime wait");
        excludeBytecodeActor(operation);
      } else if (!operation->getAttrOfType<schedule::ContinuationSiteAttr>(
                     "site")) {
        requireBytecodeFragment(operation,
                                "continuation-site metadata is missing");
      }
    }
    // IEEE 1800-2023 28.8 and 28.13 resolve a pass-connected net over its
    // whole component after every publication, and a delayed net (6.7)
    // schedules its own calendar update; the runtime does both. Only the
    // driving process leaves the plan; readers are woken by the runtime's
    // publication (two-tier P1e).
    if (resolvesNetInRuntime(operation)) {
      requireBytecodeFragment(operation, "net resolution is runtime-owned");
      excludeBytecodeActor(operation);
      if (auto function = operation->getParentOfType<sim::SimFuncOp>())
        netResolutionFunctions.insert(function.getOperation());
    }
    // IEEE 1800-2023 13.4: an ordinary class function returns without
    // suspending its caller. Managed values within an activation use native
    // root instrumentation; their presence does not require bytecode. The
    // direct continuation ABI still cannot transport managed live values
    // through a wait, so retain a boundary at that actual suspension.
    if (sim::isSuspensionOp(operation) &&
        llvm::any_of(operation->getOperandTypes(), isManagedType)) {
      requireBytecodeFragment(operation, "suspension retains managed state");
      excludeBytecodeActor(operation);
    }
  }
  // A construct that makes its process runtime-owned does so also from a
  // subroutine the process calls (a call runs in the caller's process, IEEE
  // 1800-2023 13.3, 13.4), unless inlining already moved it into the caller.
  // callerClosure returns the functions that may execute a seed function for
  // their caller and the call operations that reach one: direct and method
  // calls follow their callee, a virtual call every implementation of its
  // signature family (overrides share it, as Finalize resolves dispatch), and
  // a reentrant DPI import every export. Linear in the number of calls.
  DenseMap<Operation *, SmallVector<Operation *>> callersOf;
  bool callGraphBuilt = false;
  auto buildCallGraph = [&] {
    if (callGraphBuilt)
      return;
    callGraphBuilt = true;
    DenseMap<uint64_t, SmallVector<Operation *>> families;
    for (Operation *operation : inventory) {
      auto method = dyn_cast<sim::SimClassMethodDeclOp>(operation);
      if (!method || !method.getSignatureId() || !method.getImplementation())
        continue;
      if (sim::SimFuncOp function = lookupFunction(*method.getImplementation()))
        families[*method.getSignatureId()].push_back(function.getOperation());
    }
    SmallVector<Operation *> exports;
    for (sim::SimFuncOp function : functions)
      if (dpi::has<dpi::Export>(function))
        exports.push_back(function.getOperation());
    for (Operation *call : inventory) {
      if (!call->getParentOfType<sim::SimFuncOp>())
        continue;
      auto add = [&](Operation *callee) { callersOf[callee].push_back(call); };
      if (auto virtualCall = dyn_cast<sim::SimClassVirtualCallOp>(call)) {
        llvm::for_each(families.lookup(virtualCall.getSignatureId()), add);
      } else if (auto virtualTask =
                     dyn_cast<sim::SimClassVirtualTaskCallOp>(call)) {
        llvm::for_each(families.lookup(virtualTask.getSignatureId()), add);
      } else if (auto dpiCall = dyn_cast<sim::SimDPICallOp>(call)) {
        if (dpiCallMayReenter(dpiCall))
          llvm::for_each(exports, add);
      } else if (isa<sim::SimCallOp, sim::SimTaskCallOp,
                     sim::SimClassDirectCallOp>(call)) {
        auto callee = call->getAttrOfType<FlatSymbolRefAttr>("callee");
        if (sim::SimFuncOp function =
                callee ? lookupFunction(callee.getValue()) : sim::SimFuncOp{})
          add(function.getOperation());
      }
    }
  };
  // When initialization reaches process::self() through calls, name the
  // lookup itself. The synthetic root has no source location.
  DenseMap<Operation *, Operation *> handleSources;
  auto callerClosure = [&](ArrayRef<Operation *> seeds,
                           llvm::SmallDenseSet<Operation *> &closure,
                           SmallVectorImpl<Operation *> &reachingCalls,
                           bool includeRoot) {
    buildCallGraph();
    SmallVector<Operation *> worklist;
    for (Operation *seed : seeds)
      if (closure.insert(seed).second)
        worklist.push_back(seed);
    while (!worklist.empty()) {
      Operation *function = worklist.pop_back_val();
      for (Operation *call : callersOf.lookup(function)) {
        Operation *owner =
            call->getParentOfType<sim::SimFuncOp>().getOperation();
        if (!includeRoot && owner == root.getOperation())
          continue;
        reachingCalls.push_back(call);
        if (closure.insert(owner).second) {
          if (auto source = handleSources.lookup(function))
            handleSources.try_emplace(owner, source);
          worklist.push_back(owner);
        }
      }
    }
  };
  auto excludeCallers = [&](ArrayRef<Operation *> seeds, StringRef reason,
                            bool includeRoot,
                            llvm::SmallDenseSet<Operation *> &closure) {
    SmallVector<Operation *> reachingCalls;
    callerClosure(seeds, closure, reachingCalls, includeRoot);
    for (Operation *call : reachingCalls) {
      requireBytecodeFragment(call, reason);
      excludeBytecodeActor(call);
    }
  };
  // kill() ends a process's fork descendants (9.7) and $exit every thread of
  // its program (24.7). A $monitor evaluator is the only static process a
  // non-root process spawns, and the runtime links every process spawned
  // during the root initializer (the static processes) to it, so all spawn
  // targets of a process that can be killed this way are runtime-owned.
  auto excludeSpawnTargets = [&](const llvm::SmallDenseSet<Operation *> &owners,
                                 StringRef reason) {
    for (Operation *owner : owners)
      owner->walk([&](sim::SimSpawnOp spawn) {
        if (sim::SimFuncOp target = lookupFunction(spawn.getCallee()))
          if (bytecodeActors.insert(target.getOperation()).second)
            noteReason(actorReasons[target.getOperation()],
                       internReason(reason));
      });
  };
  // Controllers: the process executing process control or $exit, also from a
  // called function or task.
  if (processControlPresent || programExitPresent) {
    SmallVector<Operation *> controlSeeds, exitSeeds;
    // `restricted` holds every process control and program exit in walk
    // order.
    for (Operation *operation : restricted) {
      if (!isa<sim::SimProcessControlOp, sim::SimProgramExitOp>(operation))
        continue;
      auto function = operation->getParentOfType<sim::SimFuncOp>();
      if (!function)
        continue;
      if (isa<sim::SimProcessControlOp>(operation))
        controlSeeds.push_back(function.getOperation());
      else
        exitSeeds.push_back(function.getOperation());
    }
    llvm::SmallDenseSet<Operation *> controllers, exiters;
    excludeCallers(controlSeeds, "process control is runtime-owned",
                   /*includeRoot=*/true, controllers);
    excludeCallers(exitSeeds, "program exit is runtime-owned",
                   /*includeRoot=*/true, exiters);
  }
  // IEEE 1800-2023 9.7, 18.13.4, 18.13.5. Identity comparisons and random
  // state reads and restores cannot pass the process handle on. Keep all
  // other uses in the caller search, including another lookup on the same
  // thread. A spawn result can also expose a static process to control.
  if (processControlPresent) {
    auto localHandle = [](Value handle) {
      return llvm::all_of(handle.getUsers(), [](Operation *user) {
        return isa<sim::SimProcessEqualOp, sim::SimProcessRandomStateOp,
                   sim::SimProcessSetRandomStateOp>(user);
      });
    };
    bool privateLaunches =
        root && llvm::all_of(allSpawns, [&](sim::SimSpawnOp spawn) {
          return spawn->getParentOfType<sim::SimFuncOp>() != root ||
                 localHandle(spawn.getResult());
        });
    SmallVector<Operation *> seeds, localSeeds, localUses;
    for (Operation *current : inventory) {
      if (!isa<sim::SimProcessCurrentOp>(current))
        continue;
      if (privateLaunches && localHandle(current->getResult(0))) {
        if (auto owner = current->getParentOfType<sim::SimFuncOp>()) {
          localSeeds.push_back(owner);
          localUses.push_back(current);
          continue;
        }
      }
      requireBytecodeFragment(current,
                              "process handle source is runtime-owned");
      excludeBytecodeActor(current);
      if (auto function = current->getParentOfType<sim::SimFuncOp>()) {
        seeds.push_back(function.getOperation());
        if (native::isFallbackReportEnabled(module))
          handleSources.try_emplace(function.getOperation(), current);
      }
    }
    llvm::SmallDenseSet<Operation *> sources;
    excludeCallers(seeds, "process handle source is runtime-owned",
                   /*includeRoot=*/true, sources);
    if (!localSeeds.empty()) {
      llvm::SmallDenseSet<Operation *> local;
      callerClosure(localSeeds, local, localUses, /*includeRoot=*/true);
      // Only initialization and its independent launches can regain slots.
      // A non-root lookup still keeps its thread and launches runtime-owned.
      if (local.erase(root) && !sources.contains(root)) {
        // A named disable resumes at the end of the disabled scope (9.6.2).
        // disable fork reaches even the children of finished children
        // (9.6.3). Keep these activations, including calls, with the runtime.
        SmallVector<Operation *> controls;
        SmallVector<sim::SimControlEnterOp> enters;
        DenseSet<uint64_t> targets;
        design.walk([&](Operation *op) {
          if (auto enter = dyn_cast<sim::SimControlEnterOp>(op)) {
            enters.push_back(enter);
            return;
          }
          if (auto disable = dyn_cast<sim::SimControlDisableOp>(op))
            targets.insert(disable.getTargetId());
          else if (auto selected =
                       dyn_cast<sim::SimControlDisableSelectedOp>(op))
            targets.insert(selected.getTargetId());
          else if (!isa<sim::SimDisableChildrenOp>(op))
            return;
          controls.push_back(op);
        });
        for (auto enter : enters)
          if (targets.contains(enter.getTargetId()))
            controls.push_back(enter);
        constexpr StringLiteral reason = "process disable is runtime-owned";
        SmallVector<Operation *> owners;
        for (Operation *op : controls) {
          owners.push_back(op->getParentOfType<sim::SimFuncOp>());
          requireBytecodeFragment(op, reason);
          excludeBytecodeActor(op);
        }
        llvm::SmallDenseSet<Operation *> disabled;
        excludeCallers(owners, reason, /*includeRoot=*/true, disabled);
        excludeSpawnTargets(disabled, reason);
      }
      for (Operation *use : localUses) {
        if (use->getParentOfType<sim::SimFuncOp>() == root)
          continue;
        requireBytecodeFragment(use, "process handle source is runtime-owned");
        excludeBytecodeActor(use);
      }
      sources.insert(local.begin(), local.end());
    }
    excludeSpawnTargets(sources, "subprocess of a process handle source is "
                                 "runtime-owned");
  }
  // IEEE 1800-2023 9.7: status() tells whether a process has finished, and
  // await() returns when it has. Generated code that runs an initial procedure
  // to its end keeps that fact to itself, so while either is used, a procedure
  // that can finish and that a handle can name must finish in the runtime.
  // Processes that join, wait fork and disable fork see are spawned
  // dynamically and belong to the runtime in any case.
  if (llvm::any_of(inventory, [](Operation *operation) {
        return isa<sim::SimProcessStatusOp, sim::SimSuspendAwaitOp>(operation);
      })) {
    SmallVector<Operation *> seeds, reachingCalls;
    for (Operation *current : inventory)
      if (isa<sim::SimProcessCurrentOp>(current))
        if (auto function = current->getParentOfType<sim::SimFuncOp>())
          seeds.push_back(function.getOperation());
    llvm::SmallDenseSet<Operation *> sources;
    callerClosure(seeds, sources, reachingCalls, /*includeRoot=*/false);
    for (sim::SimFuncOp function : functions)
      if (sources.contains(function.getOperation()) &&
          function.getEntryKind() == sim::EntryKind::Initial &&
          llvm::any_of(function.getBody(), [](Block &block) {
            return isa<sim::SimReturnOp>(block.getTerminator());
          }))
        result.observedEndActors.insert(function.getOperation());
  }
  // $exit kills every process of the calling program instance (24.7), so
  // every program-owned actor and what it spawns is runtime-owned.
  if (programExitPresent) {
    llvm::SmallDenseSet<Operation *> programProcesses;
    for (sim::SimFuncOp function : functions) {
      if (!schedule::get<schedule::Field::ProgramOwnerId>(function) ||
          function.getBody().empty())
        continue;
      programProcesses.insert(function.getOperation());
      requireBytecodeFragment(function.getBody().front().getTerminator(),
                              "program exit is runtime-owned");
      excludeBytecodeActor(function.getBody().front().getTerminator());
    }
    excludeSpawnTargets(programProcesses, "program exit is runtime-owned");
  }
  // Net resolution also from a called function (NativeEvalSpecialization
  // checks an owner's whole call closure). The root initializer is not an
  // eval owner.
  if (!netResolutionFunctions.empty()) {
    llvm::SmallDenseSet<Operation *> resolvers;
    excludeCallers(netResolutionFunctions.getArrayRef(),
                   "net resolution is runtime-owned", /*includeRoot=*/false,
                   resolvers);
  }

  llvm::sort(result.reasons);
  result.reasons.erase(
      std::unique(result.reasons.begin(), result.reasons.end()),
      result.reasons.end());
  if (invalidPlan || !root)
    return result;

  // An initial signal waiter belongs to the Active queue even if every one
  // of its operations can compile natively. It is not part of the periodic
  // model closure; that closure must not drain NBA before the waiter reads
  // pre-NBA state (IEEE 1800-2023 4.4.2, 4.5, 10.4.2). A deferred clocked
  // kernel can store an NBA result directly only after the waiter's
  // ordinary Active read (4.5, 4.7).
  bool hasPostActiveWork = llvm::any_of(nodes, [](Attribute node) {
    return isa<schedule::ComputeNBACommitAttr>(node);
  });
  // `restricted` holds every suspension.
  hasPostActiveWork |= llvm::any_of(restricted, [](Operation *operation) {
    auto region =
        operation->getAttrOfType<sim::EventRegionAttr>("resume_region");
    return region && region.getValue() == sim::EventRegion::Inactive &&
           sim::isSuspensionOp(operation);
  });
  if (hasPostActiveWork && result.reasons.empty() &&
      mayBecomeEvalPlan(module)) {
    // Internal control state (simulation.internal_state) that no NBA writes.
    llvm::DenseSet<uint64_t> internalStorage;
    for (Operation *operation : inventory)
      if (auto storage = dyn_cast<sim::SimStorageDeclOp>(operation))
        if (sim::has<sim::metadata::InternalState>(storage))
          internalStorage.insert(storage.getId());
    for (sim::SimFuncOp function : functions) {
      if (function.getEntryKind() != sim::EntryKind::Initial)
        continue;
      // Materialized clocked controls already execute their complete Active
      // activation inside the generated closure, before its NBA barrier.
      if (schedule::has<schedule::Field::ClockedControl>(function))
        continue;
      bool signalWait = false, readsState = false;
      // The live bit is the procedure's own internal state
      // (MaterializeClockedControl.cpp): no other process, VPI or dump
      // accesses it. An arming copy reads its block's armed bit and the
      // arming counter (ArmEventCombinational.cpp), internal state passed to
      // it that only arming copies write; reading either later leaves a block
      // or a clocked kernel unarmed for longer, which is the conservative
      // state.
      IntegerAttr liveSlot =
          schedule::get<schedule::Field::InitialLiveSlot>(function);
      llvm::SmallDenseSet<uint64_t, 2> armingState;
      if (schedule::has<schedule::Field::ArmingCopy>(function))
        for (unsigned index = 0; index != function.getNumArguments(); ++index)
          if (auto descriptor = function.getArgAttrOfType<IntegerAttr>(
                  index, sim::metadata::DescriptorId::getNameStr()))
            if (internalStorage.contains(descriptor.getUInt()))
              armingState.insert(descriptor.getUInt());
      for (Block &block : function.getBody()) {
        auto fragment = fragmentsByBlock.find(&block);
        if (fragment == fragmentsByBlock.end())
          continue;
        for (Attribute raw : fragment->second.getEffects()) {
          auto effect = cast<schedule::ComputeEffectAttr>(raw);
          bool storage =
              effect.getResource() == schedule::ComputeResourceKind::Storage &&
              effect.getTarget() == schedule::ComputeTargetKind::Descriptor;
          bool ownLiveBit = storage && liveSlot &&
                            effect.getDescriptor() == liveSlot.getUInt();
          bool ownArmingState =
              storage && armingState.contains(effect.getDescriptor());
          readsState |= effect.getEffect() == schedule::ComputeEffectKind::Read &&
                        !ownLiveBit && !ownArmingState;
        }
      }
      function.walk([&](Operation *op) {
        signalWait |= isa<sim::SimSuspendEdgeOp, sim::SimSuspendEdgeIffOp,
                          sim::SimSuspendChangeOp, sim::SimSuspendAnyOp,
                          sim::SimSuspendClockSetOp>(op);
      });
      if (signalWait && readsState) {
        result.runtimeOwnedFanoutActors.insert(function.getOperation());
        bytecodeActors.insert(function.getOperation());
        result.reasons.emplace_back(
            "initial signal waiter requires Active ordering");
        noteReason(
            actorReasons[function.getOperation()],
            internReason("initial signal waiter requires Active ordering"));
        onlyConcurrentColdBoundaries = false;
      }
    }
  }
  // IEEE 1800-2023 9.2.1: no eval body runs an initial procedure whose eval
  // activations could run after it finished (MaterializeComputeFusion.cpp).
  if (mayBecomeEvalPlan(module))
    for (sim::SimFuncOp function : functions) {
      if (!isUnguardedFinishingWaiter(function) ||
          bytecodeActors.contains(function.getOperation()))
        continue;
      constexpr StringLiteral reason =
          "initial procedure finishes after a signal wait without a live bit";
      result.runtimeOwnedFanoutActors.insert(function.getOperation());
      bytecodeActors.insert(function.getOperation());
      result.reasons.emplace_back(reason);
      noteReason(actorReasons[function.getOperation()], internReason(reason));
      onlyConcurrentColdBoundaries = false;
    }
  // One runtime process arms just the wait it has reached, including on
  // return to the outer event control (IEEE 1800-2023 9.2.2.1, 9.4.2).
  // Without a slot, every watch needs the ordinary transition bridge proof
  // in buildNativeStaticFanoutPlan. A ranked Active handoff already has a
  // checkpoint or generated bodies for its continuations (4.7).
  if (splitWaiters)
    for (sim::SimFuncOp function : functions) {
      if (bytecodeActors.contains(function) ||
          dynamicActors.contains(function) ||
          result.runtimeCheckpointActors.contains(function) ||
          schedule::has<schedule::Field::EvalHandoffBodies>(function) ||
          !needsRuntimeContinuation(function, uncertifiedBlocks))
        continue;
      constexpr StringLiteral reason =
          "repeating procedure requires a runtime continuation";
      result.runtimeWaiters.insert(function);
      bytecodeActors.insert(function);
      result.reasons.emplace_back(reason);
      noteReason(actorReasons[function], internReason(reason));
      onlyConcurrentColdBoundaries = false;
    }

  // IEEE 1800-2023 9.2.1, 9.4.2: an eval body starts from the one suspension
  // of its process. An initial procedure with more of them has none, and a
  // signal wait of it that is not part of a finite bootstrap prefix has no
  // generated owner: the runtime keeps the process, as one that computes its
  // conditions, and generated writers publish what it watches. In a design
  // without other runtime processes the common AOT loop runs it.
  if (!result.reasons.empty() && mayBecomeEvalPlan(module)) {
    std::optional<ClockSignals> clocks;
    // A static superstep has made the choice, on waits that a later pass may
    // have given other block arguments.
    std::optional<llvm::SmallDenseSet<StringRef>> planned;
    if (auto superstep =
            schedule::get<schedule::metadata::staticSuperstep>(design)) {
      planned.emplace();
      for (auto actor : superstep.getActors().getAsRange<FlatSymbolRefAttr>())
        planned->insert(actor.getValue());
    }
    for (sim::SimFuncOp function : functions) {
      if (planned && planned->contains(function.getSymName()))
        continue;
      if (function.getEntryKind() != sim::EntryKind::Initial ||
          bytecodeActors.contains(function.getOperation()) ||
          schedule::has<schedule::Field::InitialLiveSlot>(function) ||
          schedule::has<schedule::Field::ClockedControl>(function) ||
          schedule::has<schedule::Field::ArmingCopy>(function))
        continue;
      unsigned suspensions = 0;
      bool unowned = false;
      for (Block &block : function.getBody()) {
        Operation *wait = block.getTerminator();
        if (!sim::isTypedSuspensionOp(wait))
          continue;
        ++suspensions;
        if (!isa<sim::SimSuspendChangeOp, sim::SimSuspendEdgeOp,
                 sim::SimSuspendAnyOp>(wait))
          continue;
        InitialBootstrap prefix = classifyInitialBootstrapWait(wait);
        if (!planned && prefix == InitialBootstrap::Loop)
          continue;
        if (!planned && prefix == InitialBootstrap::Once) {
          // The periodic loop's preparation runs up to a wait for a clock.
          if (!clocks)
            clocks.emplace(functions);
          auto fragment = fragmentsByBlock.find(&block);
          if (fragment == fragmentsByBlock.end() ||
              clocks->coverWaitOf(fragment->second))
            continue;
        }
        unowned = true;
      }
      if (!unowned || suspensions < 2)
        continue;
      constexpr StringLiteral reason =
          "initial procedure waits for signals in more than one place";
      result.runtimeOwnedFanoutActors.insert(function.getOperation());
      bytecodeActors.insert(function.getOperation());
      result.reasons.emplace_back(reason);
      noteReason(actorReasons[function.getOperation()], internReason(reason));
      onlyConcurrentColdBoundaries = false;
    }
  }
  // An exchange-filtered always_comb relies on the compiled coordinator to
  // settle its cycle only while every peer in its sensitivity SCC runs in the
  // same compiled plan (IEEE 1800-2023 4.4.2, 4.7). Keep the filtered process
  // runtime-owned when a peer is excluded so its source filter runs.
  SmallVector<sim::SimFuncOp> exchangeFiltered;
  for (sim::SimFuncOp function : functions) {
    if (function.getEntryKind() != sim::EntryKind::AlwaysComb ||
        bytecodeActors.contains(function.getOperation()) ||
        dynamicActors.contains(function.getOperation()))
      continue;
    if (function
            .walk([](sim::SimSchedulerCohortOp query) {
              return schedule::has<schedule::Field::ExchangeState>(query)
                         ? WalkResult::interrupt()
                         : WalkResult::advance();
            })
            .wasInterrupted())
      exchangeFiltered.push_back(function);
  }
  if (!exchangeFiltered.empty()) {
    DenseMap<uint32_t, StringAttr> fragmentFunction;
    DenseMap<StringAttr, unsigned> numberOf;
    SmallVector<StringAttr> names;
    SmallVector<unsigned> numbers;
    for (Attribute attribute : nodes) {
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
      if (!fragment)
        continue;
      StringAttr name = fragment.getFunction().getAttr();
      fragmentFunction[fragment.getId()] = name;
      auto [it, inserted] = numberOf.try_emplace(name, numbers.size());
      if (inserted) {
        numbers.push_back(numbers.size());
        names.push_back(name);
      }
    }
    DenseMap<unsigned, SmallVector<unsigned>> wakes;
    for (auto edge : design.getComputeGraphAttr()
                         .getEdges()
                         .getAsRange<schedule::ComputeEdgeAttr>()) {
      if (edge.getKind() != schedule::ComputeEdgeKind::Sensitivity)
        continue;
      StringAttr from = fragmentFunction.lookup(edge.getSource()),
                 to = fragmentFunction.lookup(edge.getTarget());
      if (from && to)
        wakes[numberOf.lookup(from)].push_back(numberOf.lookup(to));
    }
    DenseMap<StringAttr, SmallVector<StringAttr>> peersByFunction;
    for (const auto &component :
         computeStronglyConnectedComponents<unsigned>(numbers, wakes)) {
      if (component.size() < 2)
        continue;
      for (unsigned member : component) {
        auto &peers = peersByFunction[names[member]];
        for (unsigned other : component)
          if (other != member)
            peers.push_back(names[other]);
      }
    }
    for (sim::SimFuncOp function : exchangeFiltered) {
      auto found = peersByFunction.find(function.getSymNameAttr());
      if (found == peersByFunction.end())
        continue;
      bool hasExcludedPeer =
          llvm::any_of(found->second, [&](StringAttr peerName) {
            sim::SimFuncOp peer = lookupFunction(peerName.getValue());
            return peer && (bytecodeActors.contains(peer.getOperation()) ||
                            dynamicActors.contains(peer.getOperation()));
          });
      if (!hasExcludedPeer)
        continue;
      constexpr StringLiteral reason = "exchange peer is runtime-owned";
      result.runtimeOwnedFanoutActors.insert(function.getOperation());
      bytecodeActors.insert(function.getOperation());
      result.reasons.emplace_back(reason);
      noteReason(actorReasons[function.getOperation()], internReason(reason));
      onlyConcurrentColdBoundaries = false;
    }
  }
  uint32_t slot = 0;
  if (!dynamicActors.contains(root.getOperation()) &&
      !bytecodeActors.contains(root.getOperation()))
    result.actorSlots[root.getOperation()] = slot++;
  root.walk([&](sim::SimSpawnOp spawn) {
    sim::SimFuncOp target = lookupFunction(spawn.getCallee());
    if (!target || dynamicActors.contains(target.getOperation()) ||
        bytecodeActors.contains(target.getOperation()))
      return;
    if (result.actorSlots.try_emplace(target.getOperation(), slot).second)
      ++slot;
  });
  for (sim::SimFuncOp function : staticNestedActors) {
    if (dynamicActors.contains(function.getOperation()) ||
        bytecodeActors.contains(function.getOperation()))
      continue;
    if (result.actorSlots.try_emplace(function.getOperation(), slot).second)
      ++slot;
  }
  // An actor that keeps its slot but has an uncertified bytecode fragment
  // would leave generated fanout into it without an executor, and the whole
  // design would fall back to the generic scheduler. Keep only that actor on
  // the lower tier instead: like a runtime-observed writer, every activation
  // goes to the generic scheduler at an exact checkpoint, where the runtime
  // keeps its process identity (for example the deferred assertion queue that
  // a resume flushes, IEEE 1800-2023 16.4.2), and the rest of the design
  // keeps the generated plan.
  SmallVector<sim::SimFuncOp> checkpointActors;
  for (const auto &[operation, blocks] : result.bytecodeFragments) {
    auto function = dyn_cast<sim::SimFuncOp>(operation);
    if (function && result.actorSlots.contains(operation) &&
        function.getEntryKind() != sim::EntryKind::RootInitializer &&
        !result.runtimeCheckpointActors.contains(operation) &&
        llvm::any_of(blocks, [&](Block *block) {
          return uncertifiedBlocks.contains(block);
        }))
      checkpointActors.push_back(function);
  }
  for (sim::SimFuncOp function : checkpointActors) {
    result.runtimeCheckpointActors.insert(function.getOperation());
    // Name the first uncertified block's reasons and the operation that
    // sent it to bytecode.
    for (Block *block : result.bytecodeFragments.lookup(function)) {
      if (!uncertifiedBlocks.contains(block))
        continue;
      std::string reason;
      for (unsigned index : blockReasons.lookup(block)) {
        if (!reason.empty())
          reason += ",";
        reason += reasonNames[index];
      }
      result.runtimeCheckpointCauses[function.getOperation()] = {
          reason.empty() ? std::string("uncertified-bytecode") : reason,
          blockBlockers.lookup(block)};
      break;
    }
    for (Block &owned : function.getBody())
      requireBytecodeFragment(owned.getTerminator(),
                              "bytecode fragment in a slotted actor",
                              /*certifiedCold=*/true);
  }
  result.eligible = !result.actorSlots.empty();
  result.fullyEligible = result.eligible && result.reasons.empty();
  // Forced hybrid admission is actor/block-provenance based. Every bytecode
  // boundary must have been classified at the operation that created it as an
  // exact coordinator or one of the preexisting internal assertion callback
  // shapes. No global reason-string allowlist can make an unrelated user
  // control loop eligible merely because a coordinator is also present.
  result.forcedHybridEligible =
      result.eligible && !result.fullyEligible && onlyConcurrentColdBoundaries;
  // Reasons recorded against any block of an actor also explain that actor's
  // removal from the static inventory, since exclusion is always paired with a
  // fragment requirement at the same operation.
  llvm::DenseMap<Operation *, SmallVector<unsigned>> actorBlockReasons;
  for (const auto &[function, blocks] : result.bytecodeFragments)
    for (Block *block : blocks)
      for (unsigned index : blockReasons.lookup(block))
        noteReason(actorBlockReasons[function], index);
  uint64_t eventWatchCost = 0;
  SmallVector<NativeAOTBoundaryCost> attribution(reasonNames.size());
  for (auto [index, name] : llvm::enumerate(reasonNames))
    attribution[index].reason = name;
  for (Attribute attribute : nodes) {
    auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
    if (!fragment)
      continue;
    sim::SimFuncOp function = lookupFunction(fragment.getFunction().getValue());
    if (isMonitorWork(function))
      continue;
    uint64_t weight = std::max<uint64_t>(fragment.getCost(), 1);
    result.totalGraphCost += weight;
    Block *block =
        function ? graphBlocks.lookup(function, fragment.getBlock()) : nullptr;
    auto charge = [&](ArrayRef<unsigned> indices, bool wholeActor) {
      for (unsigned index : indices) {
        attribution[index].cost += weight;
        ++attribution[index].fragments;
        if (wholeActor)
          ++attribution[index].actors;
      }
    };
    if (!function || !block ||
        !result.actorSlots.contains(function.getOperation())) {
      result.excludedActorCost += weight;
      if (function && eventWatchers.contains(function))
        eventWatchCost += weight;
      if (function) {
        Operation *actor = function.getOperation();
        SmallVector<unsigned> indices = actorReasons.lookup(actor);
        for (unsigned index : actorBlockReasons.lookup(actor))
          noteReason(indices, index);
        charge(indices, /*wholeActor=*/true);
      }
      continue;
    }
    auto bytecode = result.bytecodeFragments.find(function.getOperation());
    if (bytecode != result.bytecodeFragments.end() &&
        llvm::is_contained(bytecode->second, block)) {
      result.excludedBlockCost += weight;
      charge(blockReasons.lookup(block), /*wholeActor=*/false);
      continue;
    }
    result.nativeGraphCost += weight;
  }
  if (native::has<native::DebugTiming>(module)) {
    llvm::StringMap<std::pair<uint64_t, uint32_t>> byFunction;
    for (Attribute attribute : nodes) {
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
      if (!fragment)
        continue;
      sim::SimFuncOp function =
          lookupFunction(fragment.getFunction().getValue());
      Block *block = function
                         ? graphBlocks.lookup(function, fragment.getBlock())
                         : nullptr;
      if (!function || !block ||
          !result.actorSlots.contains(function.getOperation()))
        continue;
      auto bytecode = result.bytecodeFragments.find(function.getOperation());
      if (bytecode == result.bytecodeFragments.end() ||
          !llvm::is_contained(bytecode->second, block))
        continue;
      // Aggregate by source position, not by generated actor name: the point of
      // this report is to name the HDL construct that withheld the work.
      std::string where;
      {
        llvm::raw_string_ostream stream(where);
        block->getTerminator()->getLoc().print(stream);
      }
      auto &entry = byFunction[where];
      entry.first += std::max<uint64_t>(fragment.getCost(), 1);
      ++entry.second;
    }
    SmallVector<StringRef> ordered;
    for (const auto &entry : byFunction)
      ordered.push_back(entry.first());
    llvm::sort(ordered, [&](StringRef lhs, StringRef rhs) {
      return std::make_pair(byFunction.lookup(rhs).first, rhs) <
             std::make_pair(byFunction.lookup(lhs).first, lhs);
    });
    for (StringRef name : ArrayRef<StringRef>(ordered).take_front(20))
      llvm::errs() << "talos native withheld block: cost="
                   << byFunction.lookup(name).first
                   << " fragments=" << byFunction.lookup(name).second
                   << " at=" << name << '\n';
    // Whole actors withheld from the plan, by source position and reason.
    llvm::StringMap<std::pair<uint64_t, std::string>> byActor;
    for (Attribute attribute : nodes) {
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(attribute);
      if (!fragment)
        continue;
      sim::SimFuncOp function =
          lookupFunction(fragment.getFunction().getValue());
      if (!function || result.actorSlots.contains(function.getOperation()) ||
          function.getEntryKind() == sim::EntryKind::Function ||
          function.getEntryKind() == sim::EntryKind::Task)
        continue;
      std::string where;
      {
        llvm::raw_string_ostream stream(where);
        function.getLoc().print(stream);
      }
      auto &entry = byActor[where];
      entry.first += std::max<uint64_t>(fragment.getCost(), 1);
      if (entry.second.empty()) {
        SmallVector<unsigned> indices =
            actorReasons.lookup(function.getOperation());
        for (unsigned index : actorBlockReasons.lookup(function.getOperation()))
          noteReason(indices, index);
        llvm::sort(indices);
        for (unsigned index : indices)
          entry.second +=
              (entry.second.empty() ? "" : "; ") + reasonNames[index];
      }
    }
    ordered.clear();
    for (const auto &entry : byActor)
      ordered.push_back(entry.first());
    llvm::sort(ordered, [&](StringRef lhs, StringRef rhs) {
      return std::make_pair(byActor.lookup(rhs).first, rhs) <
             std::make_pair(byActor.lookup(lhs).first, lhs);
    });
    for (StringRef name : ArrayRef<StringRef>(ordered).take_front(40))
      llvm::errs() << "talos native withheld actor: cost="
                   << byActor.lookup(name).first << " at=" << name
                   << " reason=" << byActor.lookup(name).second << '\n';
  }
  llvm::stable_sort(attribution, [](const NativeAOTBoundaryCost &lhs,
                                    const NativeAOTBoundaryCost &rhs) {
    return lhs.cost > rhs.cost;
  });
  llvm::copy_if(
      attribution, std::back_inserter(result.boundaryCosts),
      [](const NativeAOTBoundaryCost &entry) { return entry.cost != 0; });
  // A partially admitted island can use generated eval when its exact fanout
  // and direct-owner proofs succeed during lowering. A periodic clock makes
  // even a small island useful; a large clockless island can instead use the
  // shared calendar-driven AOT node loop. Do not clone the evaluator for a
  // tiny clockless partial schedule just to reach that same scheduler. Require
  // at least 1024 native cost units and more than three quarters of the graph.
  bool largeClocklessIsland =
      result.nativeGraphCost >= minimumIslandCost &&
      result.nativeGraphCost >
          result.totalGraphCost - result.totalGraphCost / 4;
  // A cold process may stay with the runtime beside a generated plan.
  auto keepsPlan = [&](Operation *actor) {
    auto function = cast<sim::SimFuncOp>(actor);
    return function.getEntryKind() == sim::EntryKind::Initial ||
           (isConcurrentColdActor(function) &&
            sim::isPrioritySignalResumeActor(function) &&
            schedule::has<schedule::Field::ConcurrentCancel>(function));
  };
  // An event-only reader runs on a trigger, expiration or rebinding
  // (10.3, 15.5.3). None of that work runs on ordinary clock edges.
  uint64_t loopCost = result.totalGraphCost -
                      (result.periodicClockCandidate ? eventWatchCost : 0);
  // A periodic loop can pay for itself even if setup dominates the IR.
  // Initial procedures run once (9.2.1). Count their loops but exclude
  // acyclic blocks and the root initializer from the steady-state estimate.
  // This affects profitability only, never which actors the plan may own.
  bool mostlyNative = result.nativeGraphCost > loopCost / 2;
  // Discount startup only when the periodic plan can share its calendar.
  // A delay requiring a separate Inactive drain (4.4.2.3) prevents that.
  if (!mostlyNative && result.periodicClockCandidate && result.eligible &&
      llvm::none_of(restricted, [&](Operation *op) {
        auto delay = dyn_cast<sim::SimSuspendDelayOp>(op);
        return delay && classifyDelay(delay, result).unshared;
      })) {
    uint64_t total = loopCost, admitted = result.nativeGraphCost;
    for (auto function : functions) {
      if (function.isExternal() ||
          (function != root &&
           function.getEntryKind() != sim::EntryKind::Initial))
        continue;
      // loopCost leaves out an event-only reader already.
      if (eventWatchers.contains(function) &&
          !result.actorSlots.contains(function))
        continue;
      auto excluded = result.bytecodeFragments.find(function);
      for (auto scc = llvm::scc_begin(&function.getBody()); !scc.isAtEnd();
           ++scc) {
        if (scc.hasCycle())
          continue;
        Block *block = scc->front();
        // An assign or force can outlive the initial block (10.6).
        // Its evaluator has its own cost. Count the setup only once.
        auto fragment = fragmentsByBlock.find(block);
        if (fragment == fragmentsByBlock.end())
          continue;
        uint64_t cost = std::max<uint64_t>(fragment->second.getCost(), 1);
        total -= cost;
        if (result.actorSlots.contains(function) &&
            (excluded == result.bytecodeFragments.end() ||
             !llvm::is_contained(excluded->second, block)))
          admitted -= cost;
      }
    }
    mostlyNative = admitted > total / 2;
  }
  result.aotCostEffective =
      result.eligible && mostlyNative &&
      (result.fullyEligible ||
       ((result.periodicClockCandidate || largeClocklessIsland) &&
        llvm::all_of(result.runtimeOwnedFanoutActors, keepsPlan) &&
        !hasRuntimePathPublication));
  if (!result.aotCostEffective && !result.fullyEligible &&
      native::isFallbackReportEnabled(module)) {
    if (!result.eligible) {
      // With no slots the cost comparison cannot select a plan. The root
      // and its launches may all belong to the runtime (9.7).
      if (Operation *source = handleSources.lookup(root))
        result.designBlockers.push_back({"startup-process-handle", source});
      else if (rootExclusion.operation)
        result.designBlockers.push_back(rootExclusion);
      return result;
    }
    // Functions in walk order, so the report is deterministic.
    for (sim::SimFuncOp function : functions)
      if (result.runtimeOwnedFanoutActors.contains(function) &&
          !keepsPlan(function))
        result.designBlockers.push_back({"runtime-owned-process", function});
    if (hasRuntimePathPublication)
      result.designBlockers.push_back({"path-delay-publication", nullptr});
    if (!result.periodicClockCandidate && !largeClocklessIsland)
      result.designBlockers.push_back({"no-clock-process", nullptr});
    if (!mostlyNative)
      result.designBlockers.push_back({"mostly-runtime-design", nullptr});
  }
  return result;
}

} // namespace talos::analysis
