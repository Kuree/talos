//===- MaterializeTriggeredStates.cpp - Triggered states of events --------===//
//
// A continuous assignment or port connection that reads `e.triggered` follows
// the event (IEEE 1800-2023 10.3, 15.5.3), and only the runtime knows when the
// event triggers and when its state ends. If the expression reads a variable or
// net also, each change of that would have to pass the runtime with it. This
// pass therefore gives such an event a bit that holds its triggered state, and
// one process that keeps the bit. The readers then depend on ordinary signals.
//
// A blocking trigger also updates the bit itself. A reader can run before the
// process that keeps the bit, and would otherwise see what its process assigned
// after the trigger, but not the trigger.
//
// An always_comb, always_latch or @* block runs again when such an event
// triggers, but not when its state ends (9.2.2.2.1, 9.4.2.2, 15.5.3). If every
// trigger of the event is a blocking one, the first of each time step also
// counts in a variable, and the block waits for this variable in place of the
// event. A trigger through a handle counts if it fires the event that the block
// reads.
//
// Each handle in a variable that nothing assigns keeps the event that the root
// initializer creates for it. The pass turns that event into a declared one.
//
//===----------------------------------------------------------------------===//

#include "LowerUnit.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
#include "talos/Dialect/Schedule/ScheduleDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/ViewLikeInterface.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SetVector.h"

#include <map>
#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMMATERIALIZETRIGGEREDSTATESPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

// Mirror the storage of event handles, including the declared index ranges.
// A selector then chooses a bit with the very same index. Changing the
// selection costs no runtime subscription, even for an already fired event.
Type stateType(Type type) {
  if (isa<sim::EventType>(type))
    return IntegerType::get(type.getContext(), 1);
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    if (Type element = stateType(array.getElementType()))
      return sim::UnpackedArrayType::get(type.getContext(), element,
                                         array.getLeft(), array.getRight());
  return {};
}

// Whether a captured value is an event, or a variable that holds handles.
bool holdsEvent(Type type) {
  if (auto ref = dyn_cast<sim::RefType>(type))
    type = ref.getElementType();
  return bool(stateType(type));
}

// Whether some part of a variable of this type is an event handle. A container
// has its elements elsewhere.
bool containsEvent(Type type) {
  if (auto ref = dyn_cast<sim::RefType>(type))
    type = ref.getElementType();
  if (isa<sim::EventType>(type))
    return true;
  if (auto array = dyn_cast<sim::UnpackedArrayType>(type))
    return containsEvent(array.getElementType());
  if (!isa<sim::UnpackedStructType, sim::UnpackedUnionType>(type))
    return false;
  return llvm::any_of(
      llvm::seq<unsigned>(0, sim::getAggregateNumElements(type)),
      [&](unsigned index) {
        return containsEvent(sim::getAggregateElementType(type, index));
      });
}

// Whether a variable of this type has a union with an event handle. The members
// share their storage, so a store to another one changes the handle also (7.3).
bool hasUnionWithEvent(Type type) {
  if (!containsEvent(type))
    return false;
  auto find = [](sim::UnpackedUnionType part) {
    return containsEvent(part) ? WalkResult::interrupt()
                               : WalkResult::advance();
  };
  return type.walk(find).wasInterrupted();
}

Value baseRef(Value value) {
  while (auto view = value.getDefiningOp<ViewLikeOpInterface>())
    value = view.getViewSource();
  return value;
}

// The event and storage descriptor spaces are independent.
using Source = std::pair<sim::CaptureKind, uint64_t>;

// An offset in each dimension, or -1 for a dynamic index. A fixed
// selection needs just its own subscriptions, including after rebinding.
using Paths = SmallVector<SmallVector<int64_t, 2>, 1>;

// Appends the indices that lead from the base of `ref` to it. Returns false if
// a view on the way selects something else.
bool collectPath(Value ref, SmallVectorImpl<int64_t> &path) {
  if (auto sub = ref.getDefiningOp<sim::SimRefSubelementOp>()) {
    if (!collectPath(sub.getInput(), path))
      return false;
    llvm::append_range(path, sub.getIndices());
    return true;
  }
  if (auto index = ref.getDefiningOp<sim::SimRefArrayElementOp>()) {
    if (!collectPath(index.getInput(), path))
      return false;
    path.push_back(-1);
    return true;
  }
  return !ref.getDefiningOp<ViewLikeOpInterface>();
}

struct State {
  uint64_t id;
  Type type;
  Type sourceType = {};
  Paths paths = {};
};

/// A process that waits for signals and for the triggers of design events.
struct Reader {
  sim::SimFuncOp function;
  sim::SimSpawnOp spawn;
  SmallVector<sim::SimManagedWatchOp> watches;
  SmallVector<sim::SimEventTriggeredOp> reads;
  llvm::MapVector<Value, Source> sources;
  SmallVector<sim::SimSuspendAnyOp> waits;
};

bool isEventWatch(Value value) {
  auto watch = value.getDefiningOp<sim::SimManagedWatchOp>();
  return watch && watch.getKind() == sim::ManagedWatchKind::Event;
}

// The event or variable that `value` captures, or of which it captures a part.
std::optional<Source> capturedRoot(sim::SimFuncOp function, Value value) {
  auto argument = dyn_cast<BlockArgument>(value);
  if (!argument || argument.getOwner() != &function.getBody().front())
    return std::nullopt;
  unsigned index = argument.getArgNumber();
  auto kind = function.getArgAttrOfType<sim::CaptureKindAttr>(
      index, sim::metadata::CaptureKind::getNameStr());
  auto descriptor = function.getArgAttrOfType<IntegerAttr>(
      index, sim::metadata::DescriptorId::getNameStr());
  if (!kind || !descriptor)
    return std::nullopt;
  return Source{kind.getValue(), descriptor.getValue().getZExtValue()};
}

// The type of the whole variable if `value` captures only a part of it, as for
// a ref port that is connected to an array element (23.3.3.2).
TypeAttr partOf(sim::SimFuncOp function, Value value) {
  auto argument = dyn_cast<BlockArgument>(value);
  if (!argument || argument.getOwner() != &function.getBody().front())
    return {};
  return function.getArgAttrOfType<TypeAttr>(
      argument.getArgNumber(), sim::metadata::DescriptorRootType::getNameStr());
}

// The event or the whole variable that `value` captures.
std::optional<Source> capture(sim::SimFuncOp function, Value value) {
  if (partOf(function, value))
    return std::nullopt;
  return capturedRoot(function, value);
}

// A handle can occur independently, e.g. in (h == a) ^ h.triggered.
// Keep its signal wait if any such use remains after replacing the reads.
bool readsHandle(Value value) {
  return llvm::any_of(value.getUsers(), [](Operation *user) {
    if (isa<sim::SimSuspendAnyOp>(user) ||
        (isa<sim::SimManagedWatchOp>(user) && isEventWatch(user->getResult(0))))
      return false;
    if (isa<ViewLikeOpInterface, sim::SimRefLoadOp, arith::SelectOp>(user))
      return readsHandle(user->getResult(0));
    return true;
  });
}

// An out-of-range selection returns null. Each dimension can have its own
// check, and the state of a null event is false (15.5.3).
Value selectedHandle(Value event) {
  while (auto select = event.getDefiningOp<arith::SelectOp>()) {
    if (!select.getFalseValue().getDefiningOp<sim::SimEventNullOp>())
      break;
    event = select.getTrueValue();
  }
  return event;
}

// The declared event that `trigger` fires, if that is known.
std::optional<Source> triggeredEvent(sim::SimEventTriggerOp trigger) {
  if (auto event = trigger.getEvent().getDefiningOp<sim::SimContextEventOp>())
    return Source{sim::CaptureKind::Event, event.getId()};
  auto source =
      capture(trigger->getParentOfType<sim::SimFuncOp>(), trigger.getEvent());
  if (source && source->first == sim::CaptureKind::Event)
    return source;
  return std::nullopt;
}

/// An event that a block reads or a statement triggers: a declared event, or
/// the one that a handle in a variable refers to at the time.
struct EventName {
  Source source;
  SmallVector<int64_t, 2> path = {};
  /// The type of the variable, or null for a declared event.
  Type type = {};

  bool isDeclared() const { return !type; }
  bool isDynamic() const { return llvm::is_contained(path, -1); }
  bool operator==(const EventName &other) const {
    return source == other.source && path == other.path;
  }
};

std::optional<EventName> nameEvent(sim::SimFuncOp function, Value event) {
  event = selectedHandle(event);
  if (auto declared = event.getDefiningOp<sim::SimContextEventOp>())
    return EventName{{sim::CaptureKind::Event, declared.getId()}};
  if (auto load = event.getDefiningOp<sim::SimRefLoadOp>()) {
    Value base = baseRef(load.getReference());
    std::optional<Source> source;
    if (auto storage = base.getDefiningOp<sim::SimContextStorageOp>())
      source = Source{sim::CaptureKind::Storage, storage.getId()};
    else
      source = capturedRoot(function, base);
    if (!source || source->first != sim::CaptureKind::Storage)
      return std::nullopt;
    EventName name{*source, {}, base.getType()};
    if (TypeAttr whole = partOf(function, base)) {
      unsigned index = cast<BlockArgument>(base).getArgNumber();
      auto indices = function.getArgAttrOfType<DenseI64ArrayAttr>(
          index, sim::metadata::DescriptorIndices::getNameStr());
      if (!indices ||
          function.getArgAttr(index,
                              sim::metadata::DescriptorPackedLow::getNameStr()))
        return std::nullopt;
      llvm::append_range(name.path, indices.asArrayRef());
      name.type = sim::RefType::get(function.getContext(), whole.getValue());
    }
    if (!collectPath(load.getReference(), name.path))
      return std::nullopt;
    return name;
  }
  auto source = capture(function, event);
  if (source && source->first == sim::CaptureKind::Event)
    return EventName{*source};
  return std::nullopt;
}

/// The wait of a block that reads signals and the states of events.
struct BlockWait {
  sim::SimSuspendObserveOp wait;
  sim::SimSpawnOp spawn;
  SmallVector<Value> signals;
  SmallVector<EventName, 2> events;
};

std::optional<BlockWait>
matchBlockWait(sim::SimFuncOp function, sim::SimSpawnOp spawn,
               sim::SimSuspendObserveOp wait,
               llvm::function_ref<bool(FlatSymbolRefAttr)> alwaysResumes,
               llvm::function_ref<bool(Value)> isFixedHandle) {
  if (wait.getPrimaries().size() != 1 || !wait.getConditions().empty() ||
      wait.getEdges().front() != static_cast<int32_t>(sim::EdgeKind::Change) ||
      sim::has<sim::metadata::ReportsManagedReads>(wait))
    return std::nullopt;
  auto bind =
      wait.getPrimaries().front().getDefiningOp<sim::SimObserverBindOp>();
  if (!bind || bind.getCaptureCount() != 0 ||
      bind.getDirectSignalConvertedCount() != 0 ||
      !alwaysResumes(bind.getEvaluatorAttr()))
    return std::nullopt;
  BlockWait result{wait, spawn, {}, {}};
  for (Value value : bind.getValues()) {
    if (value.getDefiningOp<sim::SimManagedWatchNullOp>())
      continue;
    if (!isEventWatch(value)) {
      if (!isa<sim::RefType>(value.getType()))
        return std::nullopt;
      if (!isFixedHandle(value))
        result.signals.push_back(value);
      continue;
    }
    auto event = nameEvent(
        function, value.getDefiningOp<sim::SimManagedWatchOp>().getInput());
    if (!event || event->isDynamic())
      return std::nullopt;
    if (!llvm::is_contained(result.events, *event))
      result.events.push_back(std::move(*event));
  }
  if (result.events.empty())
    return std::nullopt;
  return result;
}

// With no possible trigger every event is low, even if its binding changes
// (15.5.3). Keep the binding wait if the expression reads the handle
// independently or a call can observe another evaluation.
void foldQuietEvents(sim::SimFuncOp function) {
  function.walk([](sim::SimEventTriggeredOp read) {
    OpBuilder b(read);
    Value zero = arith::ConstantIntOp::create(b, read.getLoc(), 0, 1);
    read.getResult().replaceAllUsesWith(zero);
    read.erase();
  });
  bool calls =
      function
          .walk([](Operation *op) {
            return isa<sim::SimCallOp, sim::SimClassDirectCallOp,
                       sim::SimClassVirtualCallOp, sim::SimDPICallOp>(op)
                       ? WalkResult::interrupt()
                       : WalkResult::advance();
          })
          .wasInterrupted();
  function.walk([&](Operation *op) {
    if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(op)) {
      if (!isEventWatch(wait.getWatched()))
        return;
    } else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(op)) {
      SmallVector<Value> signals;
      SmallVector<int32_t> edges;
      for (auto [v, edge] : llvm::zip(any.getWatched(), any.getEdges()))
        if (!isEventWatch(v) &&
            (calls || !isa<sim::RefType>(v.getType()) ||
             !stateType(cast<sim::RefType>(v.getType()).getElementType()) ||
             readsHandle(v))) {
          signals.push_back(v);
          edges.push_back(edge);
        }
      if (!signals.empty()) {
        llvm::append_range(signals, any.getContinuationOperands());
        any->setOperands(signals);
        any.setEdges(edges);
        return;
      }
    } else {
      return;
    }
    OpBuilder b(op);
    sim::SimReturnOp::create(b, op->getLoc(), ValueRange{});
    op->erase();
  });
  function.walk([](sim::SimManagedWatchOp watch) {
    if (watch.getKind() == sim::ManagedWatchKind::Event && watch->use_empty())
      watch.erase();
  });
}

std::optional<Reader>
matchReader(sim::SimFuncOp function, sim::SimSpawnOp spawn,
            const llvm::DenseSet<uint64_t> &initial,
            llvm::function_ref<bool(sim::SimCallOp)> harmless) {
  Reader reader{function, spawn, {}, {}, {}, {}};
  bool mixed = false;
  bool dynamic = false;
  SmallVector<sim::SimCallOp> calls;
  bool indirect = false;
  auto visit = function.walk([&](Operation *op) {
    if (auto watch = dyn_cast<sim::SimManagedWatchOp>(op)) {
      if (watch.getKind() != sim::ManagedWatchKind::Event ||
          !llvm::all_of(watch->getUsers(), [](Operation *user) {
            return isa<sim::SimSuspendAnyOp>(user);
          }))
        return WalkResult::interrupt();
      Value source = watch.getInput();
      if (auto load = source.getDefiningOp<sim::SimRefLoadOp>()) {
        source = load.getReference();
        while (Operation *view = source.getDefiningOp()) {
          if (!isa<sim::SimRefArrayElementOp, sim::SimRefSubelementOp>(view))
            return WalkResult::interrupt();
          dynamic |= isa<sim::SimRefArrayElementOp>(view);
          source = view->getOperand(0);
        }
        if (!stateType(cast<sim::RefType>(source.getType()).getElementType()))
          return WalkResult::interrupt();
      }
      auto key = capture(function, source);
      if (!key || key->first != (isa<sim::RefType>(source.getType())
                                     ? sim::CaptureKind::Storage
                                     : sim::CaptureKind::Event))
        return WalkResult::interrupt();
      reader.sources[source] = *key;
      reader.watches.push_back(watch);
    } else if (auto read = dyn_cast<sim::SimEventTriggeredOp>(op)) {
      reader.reads.push_back(read);
    } else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(op)) {
      reader.waits.push_back(any);
    } else if (auto call = dyn_cast<sim::SimCallOp>(op)) {
      calls.push_back(call);
    } else if (isa<sim::SimClassDirectCallOp, sim::SimClassVirtualCallOp,
                   sim::SimDPICallOp>(op)) {
      indirect = true;
    }
    return WalkResult::advance();
  });
  // A dynamic selection watches the array of bits. If evaluating the
  // expression has side effects, an unselected trigger must not cause
  // an extra call. Keep the exact managed wait in that case.
  if (visit.wasInterrupted() || reader.watches.empty() ||
      (dynamic && (indirect || !llvm::all_of(calls, harmless))))
    return std::nullopt;
  // Splitting a wait on setup inputs alone adds an idle actor to the
  // generated clock loop. This is only a profitability decision.
  for (auto wait : reader.waits)
    for (Value value : wait.getWatched()) {
      auto base = baseRef(value);
      if (isEventWatch(value) || reader.sources.contains(base))
        continue;
      auto input = capturedRoot(function, base);
      if (!input || input->first != sim::CaptureKind::Storage ||
          !initial.contains(input->second))
        mixed = true;
    }
  if (!mixed)
    return std::nullopt;
  for (auto read : reader.reads) {
    Value event = selectedHandle(read.getEvent());
    if (llvm::none_of(reader.watches, [event](sim::SimManagedWatchOp watch) {
          return watch.getInput() == event;
        }))
      return std::nullopt;
  }
  return reader;
}

class TalosSimMaterializeTriggeredStatesPass
    : public impl::TalosSimMaterializeTriggeredStatesPassBase<
          TalosSimMaterializeTriggeredStatesPass> {
public:
  using Base::Base;

  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    // Most designs have no such reader. Inspect only the signatures of
    // continuous assignments, ports and always blocks before building symbol
    // indexes.
    sim::SimFuncOp root;
    llvm::DenseMap<StringAttr, sim::SimFuncOp> functions, blocks;
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
      auto kind = function.getEntryKind();
      if (kind == sim::EntryKind::RootInitializer)
        root = function;
      if (closedEvents &&
          (kind == sim::EntryKind::Always ||
           kind == sim::EntryKind::AlwaysComb ||
           kind == sim::EntryKind::AlwaysLatch) &&
          llvm::any_of(function.getArgumentTypes(), containsEvent))
        blocks.try_emplace(function.getSymNameAttr(), function);
      if (kind != sim::EntryKind::Continuous &&
          kind != sim::EntryKind::PortInput &&
          kind != sim::EntryKind::PortOutput)
        continue;
      if (llvm::any_of(function.getArgumentTypes(), holdsEvent))
        functions.try_emplace(function.getSymNameAttr(), function);
    }
    if ((functions.empty() && blocks.empty()) || !root) {
      markAllAnalysesPreserved();
      return;
    }

    SmallVector<sim::SimEventTriggerOp> triggers;
    design.walk(
        [&](sim::SimEventTriggerOp trigger) { triggers.push_back(trigger); });
    // A process that the root initializer creates once, and nobody else.
    llvm::DenseMap<StringAttr, unsigned> uses;
    if (std::optional<SymbolTable::UseRange> range =
            SymbolTable::getSymbolUses(&design.getBody()))
      for (SymbolTable::SymbolUse use : *range)
        ++uses[use.getSymbolRef().getRootReference()];
    llvm::DenseMap<StringAttr, sim::SimSpawnOp> soleSpawns;
    root.walk([&](sim::SimSpawnOp spawn) {
      StringAttr callee = spawn.getCalleeAttr().getAttr();
      if (uses.lookup(callee) == 1)
        soleSpawns[callee] = spawn;
    });
    valueByFunction.clear();
    rebound.clear();
    variableOf.clear();
    nextStorageID = 0;
    unitIDs.clear();
    for (Operation &op : design.getBody().front()) {
      if (auto storage = dyn_cast<sim::SimStorageDeclOp>(op))
        nextStorageID = std::max(nextStorageID, storage.getId() + 1);
      else if (auto unit = dyn_cast<sim::SimCodeUnitDeclOp>(op))
        unitIDs.insert(unit.getId());
    }
    if (closedEvents)
      declareFixedEvents(design, root, soleSpawns);
    countTriggers(design, blocks, triggers, soleSpawns);
    if (functions.empty())
      return;
    if (closedEvents && triggers.empty()) {
      for (auto &entry : functions)
        foldQuietEvents(entry.second);
      return;
    }
    llvm::DenseSet<uint64_t> initial, recurring;
    llvm::DenseSet<StringAttr> names;
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
      names.insert(function.getSymNameAttr());
      if (function.getBody().empty() ||
          functions.contains(function.getSymNameAttr()))
        continue;
      bool setup = function.getEntryKind() == sim::EntryKind::Initial &&
                   llvm::all_of(function.getBody(), [](Block &block) {
                     auto *end = block.getTerminator();
                     return !sim::isTypedSuspensionOp(end) ||
                            isa<sim::SimSuspendDelayOp>(end);
                   });
      for (auto arg : function.getArguments())
        if (auto source = capturedRoot(function, arg);
            source && source->first == sim::CaptureKind::Storage)
          (setup ? initial : recurring).insert(source->second);
    }
    for (auto id : recurring)
      initial.erase(id);

    SmallVector<Reader, 0> readers;
    SymbolTableCollection symbols;
    auto harmless = [&](sim::SimCallOp call) {
      auto callee = symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
          call, call.getCalleeAttr());
      return callee &&
             getAnalysis<analysis::SimulationEffectAnalysis>().isHarmless(
                 callee);
    };
    root.walk([&](sim::SimSpawnOp spawn) {
      StringAttr callee = spawn.getCalleeAttr().getAttr();
      if (!soleSpawns.contains(callee))
        return;
      if (sim::SimFuncOp function = functions.lookup(callee))
        if (std::optional<Reader> reader =
                matchReader(function, spawn, initial, harmless))
          readers.push_back(std::move(*reader));
    });
    if (readers.empty())
      return;

    llvm::DenseMap<Source, Paths> paths;
    for (Reader &reader : readers)
      for (auto watch : reader.watches)
        if (auto load = watch.getInput().getDefiningOp<sim::SimRefLoadOp>()) {
          auto &selected =
              paths[reader.sources.lookup(baseRef(load.getReference()))];
          SmallVector<int64_t, 2> path;
          collectPath(load.getReference(), path);
          if (!llvm::is_contained(selected, path))
            selected.push_back(std::move(path));
        }
    llvm::MapVector<Source, State> states;
    for (Reader &reader : readers) {
      for (auto [source, key] : reader.sources) {
        if (states.contains(key))
          continue;
        unsigned index = cast<BlockArgument>(source).getArgNumber();
        Value actual = reader.spawn.getOperand(index);
        states[key] = createState(design, reader.spawn, actual, key.second,
                                  names, std::move(paths[key]));
      }
      useStates(reader, states);
    }
    for (sim::SimEventTriggerOp trigger : triggers)
      updateStates(trigger, soleSpawns, states);
  }

private:
  /// Declares a hidden variable and returns its reference type and descriptor.
  State declareState(OpBuilder &b, Location loc, Type type, StringRef name) {
    uint64_t id = nextStorageID++;
    auto storage = sim::SimStorageDeclOp::create(
        b, loc, id, uint64_t{0}, type, sim::Lifetime::Design,
        b.getStringAttr(name), b.getStringAttr(name),
        schedule::ComputeObservabilityKindAttr::get(
            b.getContext(), schedule::ComputeObservabilityKind::Invisible),
        sim::VPITypeSemanticsAttr{});
    sim::mark<sim::metadata::InternalState>(storage);
    return {id, sim::RefType::get(b.getContext(), type)};
  }

  /// A hidden variable that counts how often the triggered state of an event
  /// begins.
  struct Count {
    EventName event;
    bool usable = true;
    State state = {};
  };

  /// Counts that some triggers have to compare their events with, because the
  /// event or the one that a count stands for is known only at run time.
  struct Candidates {
    SmallVector<unsigned, 0> counts;
    /// The function that compares them, if there are many.
    sim::SimFuncOp helper;
  };

  /// Whether `store` gives one handle an event of its own, once, before the
  /// design starts.
  static bool createsHandle(sim::SimFuncOp root, sim::SimRefStoreOp store) {
    SmallVector<int64_t, 2> path;
    return store && store->getBlock() == &root.getBody().front() &&
           store.getValue().getDefiningOp<sim::SimEventCreateOp>() &&
           store.getValue().hasOneUse() &&
           collectPath(store.getReference(), path) &&
           !llvm::is_contained(path, -1);
  }

  /// Finds the variables whose event handles can change after the design has
  /// started. Each handle of any other variable has an event of its own.
  void findRebound(sim::SimDesignOp design, sim::SimFuncOp root) {
    SymbolTableCollection symbols;
    auto check = [&](sim::SimFuncOp function, Value variable, uint64_t id) {
      SmallVector<Value> refs{variable};
      while (!refs.empty()) {
        Value ref = refs.pop_back_val();
        for (OpOperand &use : ref.getUses()) {
          Operation *user = use.getOwner();
          if (isa<ViewLikeOpInterface>(user) && use.getOperandNumber() == 0) {
            for (Value part : user->getResults())
              if (containsEvent(part.getType()))
                refs.push_back(part);
            continue;
          }
          if (isa<sim::SimRefLoadOp, sim::SimObserverBindOp>(user))
            continue;
          // A wait can also hand a reference to the next block.
          if (auto wait = dyn_cast<BranchOpInterface>(user);
              wait && sim::isTypedSuspensionOp(user) &&
              !wait.getSuccessorBlockArgument(use.getOperandNumber()))
            continue;
          if (createsHandle(root, dyn_cast<sim::SimRefStoreOp>(user)))
            continue;
          if (auto spawn = dyn_cast<sim::SimSpawnOp>(user)) {
            auto callee = symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(
                design, spawn.getCalleeAttr());
            if (callee && capturedRoot(callee, callee.getArgument(
                                                   use.getOperandNumber())) ==
                              Source{sim::CaptureKind::Storage, id})
              continue;
          }
          rebound.insert(id);
          return;
        }
      }
    };
    for (auto variable : design.getOps<sim::SimStorageDeclOp>())
      if (hasUnionWithEvent(variable.getType()))
        rebound.insert(variable.getId());
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (function.getBody().empty())
        continue;
      for (Value argument : function.getArguments())
        if (isa<sim::RefType>(argument.getType()) &&
            containsEvent(argument.getType()))
          if (auto source = capturedRoot(function, argument))
            check(function, argument, source->second);
      function.walk([&](sim::SimContextStorageOp storage) {
        if (containsEvent(storage.getType()))
          check(function, storage, storage.getId());
      });
    }
  }

  /// Whether `value` refers to handles that nothing assigns.
  bool isFixedHandle(sim::SimFuncOp function, Value value) const {
    if (!isa<sim::RefType>(value.getType()) || !holdsEvent(value.getType()))
      return false;
    auto source = capturedRoot(function, baseRef(value));
    return closedEvents && source &&
           source->first == sim::CaptureKind::Storage &&
           !rebound.contains(source->second);
  }

  /// Declares the event of each fixed handle that a process reads at constant
  /// indices. The process then needs neither the handle nor a wait for it.
  void declareFixedEvents(
      sim::SimDesignOp design, sim::SimFuncOp root,
      const llvm::DenseMap<StringAttr, sim::SimSpawnOp> &soleSpawns) {
    findRebound(design, root);
    struct Creation {
      // Null if the root initializer fills the handle more than once.
      sim::SimRefStoreOp store;
      std::optional<uint64_t> event = {};
    };
    std::map<std::pair<uint64_t, SmallVector<int64_t, 2>>, Creation> creations;
    root.walk([&](sim::SimRefStoreOp store) {
      auto variable = baseRef(store.getReference())
                          .getDefiningOp<sim::SimContextStorageOp>();
      if (!variable || rebound.contains(variable.getId()) ||
          !createsHandle(root, store))
        return;
      SmallVector<int64_t, 2> path;
      collectPath(store.getReference(), path);
      auto [entry, first] =
          creations.try_emplace({variable.getId(), path}, Creation{store});
      if (!first)
        entry->second.store = {};
    });
    if (creations.empty())
      return;

    uint64_t nextEvent = 0;
    SmallVector<sim::SimRefLoadOp> loads;
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (function.getBody().empty())
        continue;
      for (Value argument : function.getArguments())
        if (auto source = capture(function, argument);
            source && source->first == sim::CaptureKind::Event)
          nextEvent = std::max(nextEvent, source->second + 1);
      bool hasContext =
          function.getNumArguments() != 0 &&
          isa<sim::ContextType>(function.getArgumentTypes().front());
      function.walk([&](Operation *op) {
        if (auto event = dyn_cast<sim::SimContextEventOp>(op))
          nextEvent = std::max(nextEvent, event.getId() + 1);
        else if (auto load = dyn_cast<sim::SimRefLoadOp>(op);
                 load && function != root && hasContext &&
                 isa<sim::EventType>(load.getType()))
          loads.push_back(load);
      });
    }
    for (auto binding :
         design.getBody().front().getOps<sim::SimVPIEventBindingOp>())
      nextEvent = std::max(nextEvent, binding.getEventId() + 1);

    for (sim::SimRefLoadOp load : loads) {
      auto function = load->getParentOfType<sim::SimFuncOp>();
      auto name = nameEvent(function, load);
      if (!name || name->isDeclared())
        continue;
      auto found = creations.find({name->source.second, name->path});
      if (found == creations.end() || !found->second.store)
        continue;
      Creation &creation = found->second;
      if (!creation.event) {
        creation.event = nextEvent++;
        variableOf[*creation.event] = name->source.second;
        Operation *create = creation.store.getValue().getDefiningOp();
        OpBuilder b(create);
        Value declared = sim::SimContextEventOp::create(
            b, create->getLoc(), load.getType(), root.getArgument(0),
            b.getI64IntegerAttr(*creation.event));
        create->replaceAllUsesWith(ValueRange{declared});
        create->erase();
      }
      load.getResult().replaceAllUsesWith(
          valueIn(function, soleSpawns.lookup(function.getSymNameAttr()),
                  {sim::CaptureKind::Event, *creation.event}, load.getType()));
      load.erase();
    }
    if (variableOf.empty())
      return;
    design.walk([&](sim::SimSuspendAnyOp wait) {
      auto function = wait->getParentOfType<sim::SimFuncOp>();
      SmallVector<Value> values;
      SmallVector<int32_t> edges;
      for (auto [value, edge] : llvm::zip(wait.getWatched(), wait.getEdges()))
        if (!isFixedHandle(function, value)) {
          values.push_back(value);
          edges.push_back(edge);
        }
      if (values.empty() || values.size() == wait.getWatched().size())
        return;
      llvm::append_range(values, wait.getContinuationOperands());
      wait->setOperands(values);
      wait.setEdges(edges);
    });
  }

  /// The event that `name` stands for when `b` runs.
  Value currentEvent(OpBuilder &b, Location loc, sim::SimFuncOp function,
                     sim::SimSpawnOp spawn, const EventName &name) {
    Type event = sim::EventType::get(b.getContext());
    if (name.isDeclared())
      return valueIn(function, spawn, name.source, event);
    Value handle = valueIn(function, spawn, name.source, name.type);
    if (!name.path.empty())
      handle = sim::SimRefSubelementOp::create(
          b, loc, sim::RefType::get(b.getContext(), event), handle,
          b.getDenseI64ArrayAttr(name.path));
    return sim::SimRefLoadOp::create(b, loc, event, handle);
  }

  /// Lets the blocks wait for a count of the triggers of each event that they
  /// read. A nonblocking or delayed trigger happens later, so an event that
  /// one can fire has no count.
  void
  countTriggers(sim::SimDesignOp design,
                const llvm::DenseMap<StringAttr, sim::SimFuncOp> &blocks,
                ArrayRef<sim::SimEventTriggerOp> triggers,
                const llvm::DenseMap<StringAttr, sim::SimSpawnOp> &soleSpawns) {
    if (blocks.empty())
      return;
    SymbolTableCollection symbols;
    auto alwaysResumes = [&](FlatSymbolRefAttr name) {
      auto evaluator =
          symbols.lookupNearestSymbolFrom<sim::SimFuncOp>(design, name);
      if (!evaluator || !evaluator.getBody().hasOneBlock())
        return false;
      auto end = dyn_cast<sim::SimReturnOp>(
          evaluator.getBody().front().getTerminator());
      return end && end->getNumOperands() == 1 &&
             matchPattern(end->getOperand(0), m_One()) &&
             llvm::all_of(evaluator.getBody().front(), [](Operation &op) {
               return isa<arith::ConstantOp, sim::SimReturnOp>(op);
             });
    };
    SmallVector<std::pair<sim::SimFuncOp, BlockWait>, 0> waits;
    // The order of the declarations, not that of the map.
    for (auto function : design.getBody().front().getOps<sim::SimFuncOp>()) {
      sim::SimSpawnOp spawn = soleSpawns.lookup(function.getSymNameAttr());
      if (!spawn || !blocks.contains(function.getSymNameAttr()))
        continue;
      function.walk([&](sim::SimSuspendObserveOp wait) {
        auto fixed = [&](Value value) {
          return isFixedHandle(function, value);
        };
        if (auto match =
                matchBlockWait(function, spawn, wait, alwaysResumes, fixed))
          waits.emplace_back(function, std::move(*match));
      });
    }
    if (waits.empty())
      return;

    SmallVector<Count, 0> counts;
    llvm::DenseMap<Source, SmallVector<unsigned, 1>> countsOf;
    auto find = [&](const EventName &event) -> Count * {
      for (unsigned index : countsOf.lookup(event.source))
        if (counts[index].event == event)
          return &counts[index];
      return nullptr;
    };
    for (auto &[function, wait] : waits)
      for (const EventName &event : wait.events)
        if (!find(event)) {
          countsOf[event.source].push_back(counts.size());
          counts.push_back({event});
        }

    // Any trigger can fire the event of a handle that something assigns. One of
    // a computed element of a variable that nothing assigns can also fire each
    // event of that variable, and one of any other handle every declared event.
    Candidates handles, declared;
    std::map<uint64_t, Candidates> elements;
    for (auto [index, count] : llvm::enumerate(counts)) {
      if (!count.event.isDeclared()) {
        handles.counts.push_back(index);
        continue;
      }
      declared.counts.push_back(index);
      if (auto variable = variableOf.find(count.event.source.second);
          variable != variableOf.end())
        elements[variable->second].counts.push_back(index);
    }
    struct Trigger {
      sim::SimEventTriggerOp op;
      Count *own;
      SmallVector<Candidates *, 2> others;
    };
    SmallVector<Trigger, 0> fired;
    for (sim::SimEventTriggerOp trigger : triggers) {
      auto function = trigger->getParentOfType<sim::SimFuncOp>();
      auto event = nameEvent(function, trigger.getEvent());
      Count *own = event && event->isDeclared() ? find(*event) : nullptr;
      SmallVector<Candidates *, 2> others{&handles};
      if (!event ||
          (!event->isDeclared() && rebound.contains(event->source.second)))
        others.push_back(&declared);
      else if (!event->isDeclared())
        others.push_back(&elements[event->source.second]);
      if (!trigger.getNonblocking() && !trigger.getDelay() &&
          function.getNumArguments() != 0 &&
          isa<sim::ContextType>(function.getArgumentTypes().front())) {
        fired.push_back({trigger, own, std::move(others)});
        continue;
      }
      if (own)
        own->usable = false;
      for (Candidates *group : others)
        for (unsigned index : group->counts)
          counts[index].usable = false;
    }

    for (auto &[function, wait] : waits) {
      if (!llvm::all_of(wait.events, [&](const EventName &event) {
            return find(event)->usable;
          }))
        continue;
      for (const EventName &event : wait.events) {
        Count &count = *find(event);
        if (!count.state.type) {
          OpBuilder b = OpBuilder::atBlockBegin(&design.getBody().front());
          std::string name = "__talos_event_count.";
          if (!event.isDeclared())
            name += "storage.";
          name += std::to_string(event.source.second);
          for (int64_t index : event.path)
            name += "." + std::to_string(index);
          count.state =
              declareState(b, function.getLoc(), b.getI32Type(), name);
        }
        wait.signals.push_back(stateIn(function, wait.spawn, count.state));
      }
      replaceWait(wait);
    }

    auto dropUnused = [&](Candidates &group) {
      llvm::erase_if(group.counts,
                     [&](unsigned index) { return !counts[index].state.type; });
    };
    dropUnused(handles);
    dropUnused(declared);
    for (auto &entry : elements)
      dropUnused(entry.second);

    // Another trigger in the same time step does not change e.triggered
    // (15.5.3), so it must not start the readers again. A null event has no
    // triggered state.
    for (auto &[trigger, own, others] : fired) {
      if (own && !own->state.type)
        own = nullptr;
      llvm::erase_if(others,
                     [](Candidates *group) { return group->counts.empty(); });
      if (!own && others.empty())
        continue;
      auto function = trigger->getParentOfType<sim::SimFuncOp>();
      sim::SimSpawnOp spawn = soleSpawns.lookup(function.getSymNameAttr());
      Location loc = trigger.getLoc();
      OpBuilder b(trigger);
      Value event = trigger.getEvent();
      Value before = sim::SimEventTriggeredOp::create(b, loc, event);
      b.setInsertionPointAfter(trigger);
      Value after = sim::SimEventTriggeredOp::create(b, loc, event);
      Value begins = arith::XOrIOp::create(b, loc, before, after);
      if (own)
        add(b, loc, function, spawn, *own,
            arith::ExtUIOp::create(b, loc, b.getI32Type(), begins));
      if (others.empty())
        continue;
      Block *rest = beginIf(b, loc, begins);
      for (Candidates *group : others) {
        // The size of the code must not grow with triggers times events.
        constexpr size_t maxInlineComparisons = 4;
        if (group->counts.size() <= maxInlineComparisons) {
          countMatches(b, loc, function, spawn, event, counts, group->counts);
          continue;
        }
        if (!group->helper)
          group->helper = createHelper(design, loc, counts, group->counts);
        sim::SimCallOp::create(
            b, loc, TypeRange{},
            FlatSymbolRefAttr::get(group->helper.getSymNameAttr()),
            ValueRange{function.getArgument(0), event}, ArrayAttr{},
            ArrayAttr{});
      }
      cf::BranchOp::create(b, loc, rest);
    }
  }

  /// Moves what follows `b` to a new block, which it returns, and lets `b`
  /// continue in a block that runs only if `condition` holds.
  static Block *beginIf(OpBuilder &b, Location loc, Value condition) {
    Block *start = b.getInsertionBlock();
    Block *rest = start->splitBlock(b.getInsertionPoint());
    Block *body = b.createBlock(rest);
    b.setInsertionPointToEnd(start);
    cf::CondBranchOp::create(b, loc, condition, body, rest);
    b.setInsertionPointToEnd(body);
    return rest;
  }

  /// Adds `step` to `count`.
  void add(OpBuilder &b, Location loc, sim::SimFuncOp function,
           sim::SimSpawnOp spawn, const Count &count, Value step) {
    Value reference = stateIn(function, spawn, count.state);
    Value old = sim::SimRefLoadOp::create(b, loc, b.getI32Type(), reference);
    Value next = arith::AddIOp::create(b, loc, old, step);
    sim::SimRefStoreOp::create(b, loc, next, reference);
  }

  /// Counts for each of `candidates` that stands for `event`.
  void countMatches(OpBuilder &b, Location loc, sim::SimFuncOp function,
                    sim::SimSpawnOp spawn, Value event, ArrayRef<Count> counts,
                    ArrayRef<unsigned> candidates) {
    for (unsigned index : candidates) {
      const Count &count = counts[index];
      Value read = currentEvent(b, loc, function, spawn, count.event);
      Value same = sim::SimEventEqualOp::create(b, loc, event, read);
      Block *rest = beginIf(b, loc, same);
      Value one = arith::ConstantIntOp::create(b, loc, 1, 32);
      add(b, loc, function, spawn, count, one);
      cf::BranchOp::create(b, loc, rest);
      b.setInsertionPointToStart(rest);
    }
  }

  /// Creates a function that calls `countMatches` for its argument.
  sim::SimFuncOp createHelper(sim::SimDesignOp design, Location loc,
                              ArrayRef<Count> counts,
                              ArrayRef<unsigned> candidates) {
    MLIRContext *context = &getContext();
    std::string name = "__talos_count_event_trigger";
    while (SymbolTable::lookupSymbolIn(design, name))
      name += "_";
    uint64_t unitID = declareUnit(design, loc, sim::EntryKind::Function, name);
    OpBuilder b = OpBuilder::atBlockEnd(&design.getBody().front());
    SmallVector<Type> types{sim::ContextType::get(context),
                            sim::EventType::get(context)};
    SmallVector<DictionaryAttr> captures{
        simlowering::captureMetadata(b, sim::CaptureKind::Context),
        simlowering::captureMetadata(b, sim::CaptureKind::Formal)};
    SmallVector<NamedAttribute> attributes = unitAttributes(b, unitID, name);
    attributes.push_back(
        sim::named<sim::metadata::VoidFunction>(b.getUnitAttr()));
    auto helper = sim::SimFuncOp::create(
        b, loc, name, FunctionType::get(context, types, TypeRange{}),
        sim::EntryKind::Function, attributes, captures);
    SymbolTable::setSymbolVisibility(helper, SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(helper);
    b.setInsertionPointToEnd(&helper.getBody().front());
    countMatches(b, loc, helper, {}, helper.getArgument(1), counts, candidates);
    sim::SimReturnOp::create(b, loc, ValueRange{});
    return helper;
  }

  /// Declares the code unit of a function `name` and returns its number.
  uint64_t declareUnit(sim::SimDesignOp design, Location loc,
                       sim::EntryKind kind, StringRef name) {
    uint64_t id = simlowering::stableCodeUnitID(name);
    while (!unitIDs.insert(id).second)
      id = simlowering::stableCodeUnitID((name + "." + Twine(id)).str());
    OpBuilder b = OpBuilder::atBlockBegin(&design.getBody().front());
    sim::SimCodeUnitDeclOp::create(b, loc, id, uint64_t{0}, kind,
                                   b.getStringAttr(name), b.getStringAttr(name),
                                   b.getUnitAttr());
    return id;
  }

  static SmallVector<NamedAttribute>
  unitAttributes(OpBuilder &b, uint64_t unitID, StringRef name) {
    return {b.getNamedAttr("code_unit_id", b.getI64IntegerAttr(unitID)),
            b.getNamedAttr("internal", b.getUnitAttr()),
            b.getNamedAttr("home_region",
                           sim::EventRegionAttr::get(b.getContext(),
                                                     sim::EventRegion::Active)),
            b.getNamedAttr("domain",
                           sim::ExecutionDomainAttr::get(
                               b.getContext(), sim::ExecutionDomain::Design)),
            sim::named<sim::metadata::HierarchicalName>(b.getStringAttr(name))};
  }

  static void replaceWait(BlockWait &block) {
    sim::SimSuspendObserveOp wait = block.wait;
    OpBuilder b(wait);
    SmallVector<int32_t> edges(block.signals.size(),
                               static_cast<int32_t>(sim::EdgeKind::Change));
    Operation *result;
    if (block.signals.size() == 1) {
      result = sim::SimSuspendChangeOp::create(
          b, wait.getLoc(), block.signals.front(),
          wait.getContinuationOperands(), wait.getSiteAttr(),
          wait.getResumeRegionAttr(), wait.getContinuation());
    } else {
      llvm::append_range(block.signals, wait.getContinuationOperands());
      result = sim::SimSuspendAnyOp::create(
          b, wait.getLoc(), block.signals, b.getDenseI32ArrayAttr(edges),
          wait.getSiteAttr(), wait.getResumeRegionAttr(),
          wait.getContinuation());
    }
    result->setDiscardableAttrs(wait->getDiscardableAttrDictionary());
    // A trigger in the block, or in a function or task that it calls, happens
    // before the wait and does not end it (9.4.2).
    schedule::set<schedule::metadata::proceduralEventWait>(result,
                                                           b.getUnitAttr());
    auto bind =
        wait.getPrimaries().front().getDefiningOp<sim::SimObserverBindOp>();
    wait.erase();
    if (!bind->use_empty())
      return;
    SmallVector<Value> values(bind.getValues());
    bind.erase();
    for (Value value : values)
      if (isa<sim::ManagedWatchType>(value.getType()) && value.use_empty())
        value.getDefiningOp()->erase();
  }

  /// Creates the bit of an event and the process that keeps it, which starts
  /// before the process of `before`. Returns the descriptor of the bit.
  State createState(sim::SimDesignOp design, sim::SimSpawnOp before,
                    Value event, uint64_t eventID,
                    llvm::DenseSet<StringAttr> &names, Paths paths) {
    MLIRContext *context = &getContext();
    Location loc = before.getLoc();
    Block &body = design.getBody().front();
    bool direct = isa<sim::EventType>(event.getType());
    std::string name = (Twine("__talos_event_triggered.") +
                        (direct ? "" : "storage.") + Twine(eventID))
                           .str();
    while (!names.insert(StringAttr::get(context, name)).second)
      name += "_";
    OpBuilder declarations(&body, body.begin());
    Type bits =
        direct
            ? declarations.getI1Type()
            : stateType(cast<sim::RefType>(event.getType()).getElementType());
    State state = declareState(declarations, loc, bits, name);
    uint64_t storageID = state.id;
    Type reference = state.type;
    uint64_t unitID = declareUnit(design, loc, sim::EntryKind::Always, name);

    OpBuilder functionsEnd = OpBuilder::atBlockEnd(&body);
    Type contextType = before.getOperands().front().getType();
    SmallVector<Type> types{contextType, event.getType(), reference};
    SmallVector<DictionaryAttr> captures{
        simlowering::captureMetadata(functionsEnd, sim::CaptureKind::Context),
        simlowering::captureMetadata(functionsEnd,
                                     direct ? sim::CaptureKind::Event
                                            : sim::CaptureKind::Storage,
                                     eventID),
        simlowering::captureMetadata(functionsEnd, sim::CaptureKind::Storage,
                                     storageID)};
    SmallVector<NamedAttribute> attributes =
        unitAttributes(functionsEnd, unitID, name);
    attributes.push_back(schedule::named<schedule::Field::DetachedRandom>(
        functionsEnd.getUnitAttr()));
    auto function = sim::SimFuncOp::create(
        functionsEnd, loc, name, FunctionType::get(context, types, TypeRange{}),
        sim::EntryKind::Always, attributes, captures);
    SymbolTable::setSymbolVisibility(function,
                                     SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(function);

    Block *entry = &function.getBody().front();
    auto *loop = new Block();
    function.getBody().push_back(loop);
    OpBuilder b = OpBuilder::atBlockEnd(entry);
    cf::BranchOp::create(b, loc, loop);
    b.setInsertionPointToEnd(loop);
    SmallVector<Value> watches;
    bool reports = refresh(b, loc, entry->getArgument(1), entry->getArgument(2),
                           paths, &watches);
    if (watches.size() == 1) {
      sim::SimSuspendChangeOp::create(b, loc, watches.front(), ValueRange{},
                                      ContinuationSiteAttrInterface{},
                                      sim::EventRegionAttr{}, loop);
    } else {
      SmallVector<int32_t> edges(watches.size(), 0);
      sim::SimSuspendAnyOp::create(
          b, loc, watches, b.getDenseI32ArrayAttr(edges),
          ContinuationSiteAttrInterface{}, sim::EventRegionAttr{}, loop);
    }

    if (reports)
      sim::mark<sim::metadata::ReportsManagedReads>(
          b.getInsertionBlock()->getTerminator());
    OpBuilder rootBuilder(before);
    Value rootContext = before.getOperands().front();
    Value rootState = sim::SimContextStorageOp::create(
        rootBuilder, loc, reference, rootContext,
        rootBuilder.getI64IntegerAttr(storageID));
    sim::SimSpawnOp::create(rootBuilder, loc, function.getSymNameAttr(),
                            ValueRange{rootContext, event, rootState},
                            ArrayAttr{}, ArrayAttr{});
    return {storageID, reference, event.getType(), std::move(paths)};
  }

  // Emit one loop per variable dimension. The process reports the watches
  // it visits to the runtime, just as it does for a computed wait. The last
  // watch dominates the loop exit and keeps the wait runtime-owned.
  static bool refresh(OpBuilder &b, Location loc, Value source, Value output,
                      const Paths &paths, SmallVectorImpl<Value> *watches) {
    Value context;
    if (watches && llvm::any_of(paths, [](const auto &path) {
          return llvm::is_contained(path, -1);
        })) {
      context = cast<BlockArgument>(source).getOwner()->getArgument(0);
      sim::SimObserverReadsBeginOp::create(b, loc, context);
    }
    if (paths.empty())
      refreshPath(b, loc, source, output, {}, watches, {});
    for (const auto &path : paths)
      refreshPath(b, loc, source, output, path, watches, context);
    return static_cast<bool>(context);
  }

  static void refreshPath(OpBuilder &b, Location loc, Value source,
                          Value output, ArrayRef<int64_t> path,
                          SmallVectorImpl<Value> *watches, Value context,
                          bool inLoop = false) {
    if (!path.empty()) {
      auto array = cast<sim::UnpackedArrayType>(
          cast<sim::RefType>(source.getType()).getElementType());
      auto element = array.getElementType();
      auto inputRef = sim::RefType::get(b.getContext(), element);
      auto bitRef = sim::RefType::get(b.getContext(), stateType(element));
      if (path.front() >= 0) {
        auto offset = b.getDenseI64ArrayAttr(path.take_front());
        Value input =
            sim::SimRefSubelementOp::create(b, loc, inputRef, source, offset);
        Value bit =
            sim::SimRefSubelementOp::create(b, loc, bitRef, output, offset);
        refreshPath(b, loc, input, bit, path.drop_front(), watches, context,
                    inLoop);
        return;
      }
      if (watches && !inLoop)
        watches->push_back(source);
      Block *start = b.getInsertionBlock();
      Block *done = start->splitBlock(b.getInsertionPoint());
      Block *body = b.createBlock(done, b.getI64Type(), loc);
      Value index = body->getArgument(0);
      b.setInsertionPointToEnd(start);
      auto bounds = std::minmax({array.getLeft(), array.getRight()});
      Value first = arith::ConstantIntOp::create(b, loc, bounds.first, 64);
      Value last = arith::ConstantIntOp::create(b, loc, bounds.second, 64);
      cf::BranchOp::create(b, loc, body, ValueRange{first});
      b.setInsertionPointToEnd(body);
      Value input =
          sim::SimRefArrayElementOp::create(b, loc, inputRef, source, index);
      Value bit =
          sim::SimRefArrayElementOp::create(b, loc, bitRef, output, index);
      refreshPath(b, loc, input, bit, path.drop_front(), watches, context,
                  true);
      Value one = arith::ConstantIntOp::create(b, loc, 1, 64);
      Value next = arith::AddIOp::create(b, loc, index, one);
      Value more =
          arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne, index, last);
      cf::CondBranchOp::create(b, loc, more, body, ValueRange{next}, done,
                               ValueRange{});
      b.setInsertionPointToStart(done);
      return;
    }
    if (isa<sim::RefType>(source.getType())) {
      if (watches && !inLoop)
        watches->push_back(source);
      source = sim::SimRefLoadOp::create(
          b, loc, sim::EventType::get(b.getContext()), source);
    }
    Value state =
        sim::SimEventTriggeredOp::create(b, loc, b.getI1Type(), source);
    sim::SimRefStoreOp::create(b, loc, state, output);
    if (watches) {
      Value watch = sim::SimManagedWatchOp::create(
          b, loc, sim::ManagedWatchType::get(b.getContext()), source,
          sim::ManagedWatchKind::Event);
      if (inLoop)
        sim::SimObserverManagedReadOp::create(b, loc, context, watch);
      watches->push_back(watch);
    }
  }

  /// The hidden variable `info` in `function`.
  Value stateIn(sim::SimFuncOp function, sim::SimSpawnOp spawn,
                const State &info) {
    return valueIn(function, spawn, {sim::CaptureKind::Storage, info.id},
                   info.type);
  }

  /// The variable or event `source` in `function`. A process that `spawn` alone
  /// creates captures it, so that the native schedule knows it from the start.
  Value valueIn(sim::SimFuncOp function, sim::SimSpawnOp spawn, Source source,
                Type type) {
    Value &value = valueByFunction[{function.getOperation(), source}];
    if (value)
      return value;
    for (auto arg : function.getArguments())
      if (arg.getType() == type && capture(function, arg) == source)
        return value = arg;
    Location loc = function.getLoc();
    OpBuilder b(&getContext());
    auto resolve = [&](Value context) -> Value {
      IntegerAttr id = b.getI64IntegerAttr(source.second);
      if (source.first == sim::CaptureKind::Event)
        return sim::SimContextEventOp::create(b, loc, type, context, id);
      return sim::SimContextStorageOp::create(b, loc, type, context, id);
    };
    if (!spawn) {
      b.setInsertionPointToStart(&function.getBody().front());
      return value = resolve(function.getArgument(0));
    }
    b.setInsertionPoint(spawn);
    DictionaryAttr metadata =
        simlowering::captureMetadata(b, source.first, source.second);
    Value actual = resolve(spawn.getOperands().front());
    (void)function.insertArgument(function.getNumArguments(), type, metadata,
                                  loc);
    spawn.getOperandsMutable().append(actual);
    if (auto attributes = spawn.getArgAttrsAttr()) {
      SmallVector<Attribute> expanded(attributes.getValue());
      expanded.push_back(metadata);
      spawn.setArgAttrsAttr(b.getArrayAttr(expanded));
    }
    return value = function.getArguments().back();
  }

  // Project the same static path and dynamic indices into the state bits.
  static Value project(OpBuilder &b, Value input, Value bits) {
    Operation *op = input.getDefiningOp();
    if (!op)
      return bits;
    Value base = project(b, op->getOperand(0), bits);
    Type type = stateType(cast<sim::RefType>(input.getType()).getElementType());
    auto ref = sim::RefType::get(b.getContext(), type);
    if (auto sub = dyn_cast<sim::SimRefSubelementOp>(op))
      return sim::SimRefSubelementOp::create(b, op->getLoc(), ref, base,
                                             sub.getIndicesAttr());
    return sim::SimRefArrayElementOp::create(b, op->getLoc(), ref, base,
                                             op->getOperand(1));
  }

  void useStates(Reader &reader,
                 const llvm::MapVector<Source, State> &storage) {
    auto stateOf = [&](Value event) {
      if (auto load = event.getDefiningOp<sim::SimRefLoadOp>())
        event = baseRef(load.getReference());
      return stateIn(reader.function, reader.spawn,
                     storage.lookup(reader.sources.lookup(event)));
    };
    for (sim::SimEventTriggeredOp read : reader.reads) {
      OpBuilder b(read);
      Value event = selectedHandle(read.getEvent());
      Value state = stateOf(event);
      if (auto load = event.getDefiningOp<sim::SimRefLoadOp>())
        state = project(b, load.getReference(), state);
      Value value =
          sim::SimRefLoadOp::create(b, read.getLoc(), b.getI1Type(), state);
      for (Value arm = read.getEvent(); arm != event;) {
        auto select = arm.getDefiningOp<arith::SelectOp>();
        arm = select.getTrueValue();
        Value zero = arith::ConstantIntOp::create(b, read.getLoc(), 0, 1);
        value = arith::SelectOp::create(b, read.getLoc(), select.getCondition(),
                                        value, zero);
      }
      read.getResult().replaceAllUsesWith(value);
      read.erase();
    }
    for (auto watch : reader.watches) {
      Value state = stateOf(watch.getInput());
      if (auto load = watch.getInput().getDefiningOp<sim::SimRefLoadOp>()) {
        // Keep the longest fixed prefix, just as for the handle itself.
        Value fixed = load.getReference();
        for (Value ref = fixed; ref.getDefiningOp();
             ref = ref.getDefiningOp()->getOperand(0))
          if (auto index = ref.getDefiningOp<sim::SimRefArrayElementOp>())
            fixed = index.getInput();
        OpBuilder b(watch);
        state = project(b, fixed, state);
      }
      watch.getResult().replaceAllUsesWith(state);
      watch.erase();
    }
    for (auto wait : reader.waits) {
      SmallVector<Value> values;
      SmallVector<int32_t> edges;
      for (auto [value, edge] : llvm::zip(wait.getWatched(), wait.getEdges())) {
        if (reader.sources.contains(baseRef(value)) && !readsHandle(value))
          continue;
        values.push_back(value);
        edges.push_back(edge);
      }
      llvm::append_range(values, wait.getContinuationOperands());
      wait->setOperands(values);
      wait.setEdges(edges);
    }
  }

  /// Makes a blocking trigger update the bit of its event, or every bit if the
  /// event is known only at run time.
  void
  updateStates(sim::SimEventTriggerOp trigger,
               const llvm::DenseMap<StringAttr, sim::SimSpawnOp> &soleSpawns,
               const llvm::MapVector<Source, State> &states) {
    auto function = trigger->getParentOfType<sim::SimFuncOp>();
    if (trigger.getNonblocking() || trigger.getDelay() || !function ||
        function.getNumArguments() == 0 ||
        !isa<sim::ContextType>(function.getArgumentTypes().front()))
      return;
    auto triggered = triggeredEvent(trigger);
    sim::SimSpawnOp spawn = soleSpawns.lookup(function.getSymNameAttr());
    Location loc = trigger.getLoc();
    OpBuilder b(trigger->getContext());
    b.setInsertionPointAfter(trigger);
    for (const auto &[key, bits] : states) {
      auto [kind, id] = key;
      if (kind == sim::CaptureKind::Event && triggered && *triggered != key)
        continue;
      Value output = stateIn(function, spawn, bits);
      if (kind == sim::CaptureKind::Storage) {
        // Handles may have been merged or rebound since the last wakeup.
        // Read the current bindings before the triggering process continues.
        Value input = stateIn(function, spawn, {id, bits.sourceType});
        refresh(b, loc, input, output, bits.paths, nullptr);
      } else if (triggered) {
        Value one = arith::ConstantIntOp::create(b, loc, 1, 1);
        sim::SimRefStoreOp::create(b, loc, one, output);
      } else {
        Value event = sim::SimContextEventOp::create(
            b, loc, sim::EventType::get(b.getContext()),
            function.getArgument(0), b.getI64IntegerAttr(id));
        refresh(b, loc, event, output, {}, nullptr);
      }
    }
  }

  uint64_t nextStorageID = 0;
  llvm::DenseSet<uint64_t> unitIDs;
  llvm::DenseMap<std::pair<Operation *, Source>, Value> valueByFunction;
  /// The variables whose event handles can change after the design has started.
  llvm::DenseSet<uint64_t> rebound;
  /// The variable of each event that `declareFixedEvents` has declared.
  llvm::DenseMap<uint64_t, uint64_t> variableOf;
};

} // namespace
} // namespace talos
