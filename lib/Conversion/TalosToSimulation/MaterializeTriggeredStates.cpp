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
// trigger of the event is known, each one also counts in a variable, and the
// block waits for this variable in place of the event.
//
//===----------------------------------------------------------------------===//

#include "LowerUnit.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Conversion/TalosToSimulation.h"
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

void collectPath(Value ref, SmallVectorImpl<int64_t> &path) {
  if (auto sub = ref.getDefiningOp<sim::SimRefSubelementOp>()) {
    collectPath(sub.getInput(), path);
    llvm::append_range(path, sub.getIndices());
  } else if (auto index = ref.getDefiningOp<sim::SimRefArrayElementOp>()) {
    collectPath(index.getInput(), path);
    path.push_back(-1);
  }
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

std::optional<Source> capture(sim::SimFuncOp function, Value value) {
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

/// The wait of a block that reads signals and the states of declared events.
struct BlockWait {
  sim::SimSuspendObserveOp wait;
  sim::SimSpawnOp spawn;
  SmallVector<Value> signals;
  llvm::SmallSetVector<uint64_t, 2> events;
};

std::optional<BlockWait>
matchBlockWait(sim::SimFuncOp function, sim::SimSpawnOp spawn,
               sim::SimSuspendObserveOp wait,
               llvm::function_ref<bool(FlatSymbolRefAttr)> alwaysResumes) {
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
      result.signals.push_back(value);
      continue;
    }
    auto event = capture(
        function, value.getDefiningOp<sim::SimManagedWatchOp>().getInput());
    if (!event || event->first != sim::CaptureKind::Event)
      return std::nullopt;
    result.events.insert(event->second);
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
      auto input = capture(function, base);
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
          llvm::any_of(function.getArgumentTypes(),
                       llvm::IsaPred<sim::EventType>))
        blocks.try_emplace(function.getSymNameAttr(), function);
      if (kind != sim::EntryKind::Continuous &&
          kind != sim::EntryKind::PortInput &&
          kind != sim::EntryKind::PortOutput)
        continue;
      if (llvm::any_of(function.getArgumentTypes(), [](Type type) {
            if (auto ref = dyn_cast<sim::RefType>(type))
              type = ref.getElementType();
            return bool(stateType(type));
          }))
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
    stateByFunction.clear();
    nextStorageID = 0;
    unitIDs.clear();
    for (Operation &op : design.getBody().front()) {
      if (auto storage = dyn_cast<sim::SimStorageDeclOp>(op))
        nextStorageID = std::max(nextStorageID, storage.getId() + 1);
      else if (auto unit = dyn_cast<sim::SimCodeUnitDeclOp>(op))
        unitIDs.insert(unit.getId());
    }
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
        if (auto source = capture(function, arg);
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

  /// Lets the blocks wait for a count of the triggers of each event that they
  /// read. This needs every trigger: a nonblocking or delayed one happens
  /// later, and one through a handle can fire any event.
  void
  countTriggers(sim::SimDesignOp design,
                const llvm::DenseMap<StringAttr, sim::SimFuncOp> &blocks,
                ArrayRef<sim::SimEventTriggerOp> triggers,
                const llvm::DenseMap<StringAttr, sim::SimSpawnOp> &soleSpawns) {
    if (blocks.empty())
      return;
    llvm::DenseSet<uint64_t> uncounted;
    for (sim::SimEventTriggerOp trigger : triggers) {
      auto event = triggeredEvent(trigger);
      if (!event)
        return;
      auto function = trigger->getParentOfType<sim::SimFuncOp>();
      if (trigger.getNonblocking() || trigger.getDelay() ||
          function.getNumArguments() == 0 ||
          !isa<sim::ContextType>(function.getArgumentTypes().front()))
        uncounted.insert(event->second);
    }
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
    llvm::MapVector<uint64_t, State> counts;
    // The order of the declarations, not that of the map.
    for (auto function :
         llvm::to_vector(design.getBody().front().getOps<sim::SimFuncOp>())) {
      sim::SimSpawnOp spawn = soleSpawns.lookup(function.getSymNameAttr());
      if (!spawn || !blocks.contains(function.getSymNameAttr()))
        continue;
      SmallVector<BlockWait> waits;
      function.walk([&](sim::SimSuspendObserveOp wait) {
        auto match = matchBlockWait(function, spawn, wait, alwaysResumes);
        if (match && llvm::none_of(match->events, [&](uint64_t event) {
              return uncounted.contains(event);
            }))
          waits.push_back(std::move(*match));
      });
      for (BlockWait &wait : waits) {
        for (uint64_t event : wait.events) {
          if (!counts.contains(event)) {
            OpBuilder b = OpBuilder::atBlockBegin(&design.getBody().front());
            counts[event] = declareState(
                b, function.getLoc(), b.getI32Type(),
                (Twine("__talos_event_count.") + Twine(event)).str());
          }
          wait.signals.push_back(stateIn(function, spawn, counts[event]));
        }
        replaceWait(wait);
      }
    }
    for (sim::SimEventTriggerOp trigger : triggers) {
      auto count = counts.find(triggeredEvent(trigger)->second);
      if (count == counts.end())
        continue;
      auto function = trigger->getParentOfType<sim::SimFuncOp>();
      Value reference =
          stateIn(function, soleSpawns.lookup(function.getSymNameAttr()),
                  count->second);
      Location loc = trigger.getLoc();
      OpBuilder b(trigger->getContext());
      b.setInsertionPointAfter(trigger);
      Value old = sim::SimRefLoadOp::create(b, loc, b.getI32Type(), reference);
      Value one = arith::ConstantIntOp::create(b, loc, 1, 32);
      Value next = arith::AddIOp::create(b, loc, old, one);
      sim::SimRefStoreOp::create(b, loc, next, reference);
    }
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
    uint64_t unitID = simlowering::stableCodeUnitID(name);
    while (!unitIDs.insert(unitID).second)
      unitID = simlowering::stableCodeUnitID(
          (Twine(name) + "." + Twine(unitID)).str());

    OpBuilder declarations(&body, body.begin());
    Type bits =
        direct
            ? declarations.getI1Type()
            : stateType(cast<sim::RefType>(event.getType()).getElementType());
    State state = declareState(declarations, loc, bits, name);
    uint64_t storageID = state.id;
    Type reference = state.type;
    sim::SimCodeUnitDeclOp::create(
        declarations, loc, unitID, uint64_t{0}, sim::EntryKind::Always,
        declarations.getStringAttr(name), declarations.getStringAttr(name),
        declarations.getUnitAttr());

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
    SmallVector<NamedAttribute> attributes{
        functionsEnd.getNamedAttr("code_unit_id",
                                  functionsEnd.getI64IntegerAttr(unitID)),
        functionsEnd.getNamedAttr("internal", functionsEnd.getUnitAttr()),
        schedule::named<schedule::Field::DetachedRandom>(
            functionsEnd.getUnitAttr()),
        functionsEnd.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        functionsEnd.getNamedAttr("domain",
                                  sim::ExecutionDomainAttr::get(
                                      context, sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            functionsEnd.getStringAttr(name)),
    };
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
                                      schedule::ContinuationSiteAttr{},
                                      sim::EventRegionAttr{}, loop);
    } else {
      SmallVector<int32_t> edges(watches.size(), 0);
      sim::SimSuspendAnyOp::create(
          b, loc, watches, b.getDenseI32ArrayAttr(edges),
          schedule::ContinuationSiteAttr{}, sim::EventRegionAttr{}, loop);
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

  /// The bit `storageID` in `function`. A process that `spawn` alone creates
  /// captures it, so that the native schedule knows it from the start.
  Value stateIn(sim::SimFuncOp function, sim::SimSpawnOp spawn,
                const State &info) {
    uint64_t storageID = info.id;
    Value &state = stateByFunction[{function.getOperation(), storageID}];
    if (state)
      return state;
    for (auto arg : function.getArguments())
      if (arg.getType() == info.type &&
          capture(function, arg) ==
              Source{sim::CaptureKind::Storage, storageID})
        return state = arg;
    MLIRContext *context = &getContext();
    Location loc = function.getLoc();
    OpBuilder b(context);
    Type reference = info.type;
    if (!spawn) {
      b.setInsertionPointToStart(&function.getBody().front());
      return state = sim::SimContextStorageOp::create(
                 b, loc, reference, function.getArgument(0),
                 b.getI64IntegerAttr(storageID));
    }
    b.setInsertionPoint(spawn);
    DictionaryAttr capture =
        simlowering::captureMetadata(b, sim::CaptureKind::Storage, storageID);
    Value rootState = sim::SimContextStorageOp::create(
        b, loc, reference, spawn.getOperands().front(),
        b.getI64IntegerAttr(storageID));
    (void)function.insertArgument(function.getNumArguments(), reference,
                                  capture, loc);
    spawn.getOperandsMutable().append(rootState);
    if (auto attributes = spawn.getArgAttrsAttr()) {
      SmallVector<Attribute> expanded(attributes.getValue());
      expanded.push_back(capture);
      spawn.setArgAttrsAttr(b.getArrayAttr(expanded));
    }
    return state = function.getArguments().back();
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
  llvm::DenseMap<std::pair<Operation *, uint64_t>, Value> stateByFunction;
};

} // namespace
} // namespace talos
