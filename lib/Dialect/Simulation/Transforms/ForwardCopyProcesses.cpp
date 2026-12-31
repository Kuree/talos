//===- ForwardCopyProcesses.cpp - Substitute single-driver assignments ===//
//
// Replaces unobserved continuous assignments with source views or cloned RHS
// expressions, then removes their processes. IEEE 1800 4.3, 4.7, and 10.3.2
// require the substitution to preserve observable value sequences.
//
// Net candidates are plain wires with complete, disjoint, strong, undelayed
// copy drivers. Pulls, charge storage, strength queries, resolution, net
// delays, VPI, waveform dumps, and toggle observers prevent forwarding.
// Variable candidates need design lifetime, exclusive complete writers, and
// startup assignment before any scheduled reader; initialization reads keep
// storage.
//
// Retargeting waits can expose transients or wake readers when an expression's
// result is unchanged. Such readers must be quiet, including their downstream
// consumers. This is a least-fixed-point proof so cycles cannot certify each
// other. Relocations can instead use a transient-free writer certificate:
// blocking writers store each bit once per activation, and immediate NBA
// writers once between proven positive delays. Unknown or nonzero NBA delays
// cannot use that certificate.
//
// Iff qualifiers, clocking events, and Reactive readers that could
// precede the copy retain it. Vector edge waits follow the source of bit zero.
// State-domain conversions stay in the cloned RHS before reader selections.
// Chains resolve over successive rounds, starting with leaves.
//
//===----------------------------------------------------------------------===//

#include "PackedValue.h"
#include "WaveformObservation.h"
#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/AttrTypeSubElements.h"
#include "mlir/IR/Builders.h"
#include "mlir/IR/Dominance.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/IR/OwningOpRef.h"
#include "mlir/IR/PatternMatch.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Threading.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"
#include "talos/Analysis/DPIEffectAnalysis.h"
#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Analysis/NetConnectivityAnalysis.h"
#include "talos/Analysis/OperationAttributes.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/SimulationEffectAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Dialect/Coverage/CoverageDialect.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Simulation/SimulationTypes.h"
#include "talos/Dialect/Simulation/Transforms/FoldSmallDomains.h"
#include "talos/Dialect/Simulation/Transforms/Passes.h"
#include "talos/Dialect/Simulation/Transforms/TwoStateEvaluation.h"
#include "talos/Runtime/OutputItemFlags.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SCCIterator.h"
#include "llvm/ADT/ScopeExit.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/Support/raw_ostream.h"

#include <map>
#include <memory>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMFORWARDCOPYPROCESSESPASS
#include "talos/Dialect/Simulation/Transforms/Passes.h.inc"

namespace {
namespace sim = ::talos::sim;

/// A root identity: resource kind and descriptor.
struct Root {
  bool net = false;
  uint64_t id = 0;
  bool operator==(const Root &o) const { return net == o.net && id == o.id; }
  bool operator!=(const Root &o) const { return !(*this == o); }
  bool operator<(const Root &o) const {
    return std::tie(net, id) < std::tie(o.net, o.id);
  }
};

struct SourceRead {
  Operation *read; // ref.load / net.read inside the copy
  Root root;
  uint64_t low = 0, width = 0;
};

struct Copy {
  sim::SimFuncOp function;
  Operation *write = nullptr;
  Root sink;
  uint64_t sinkLow = 0, width = 0;
  SmallVector<SourceRead> reads;
  /// Reads not covered by the copy's own change waits (or raw reads behind a
  /// ChangeToBits watch). Forwarding is only valid if none of these bits can
  /// be written.
  SmallVector<SourceRead> unwatchedReads;
  // Relocation: sink bits == source bits [sourceLow, +width) of reads[0].
  bool relocation = false;
  uint64_t sourceLow = 0;
  unsigned cost = 0; // pure operations cloned per reader for a non-relocation
};

Value copyDestination(Operation *write) {
  if (auto store = dyn_cast<sim::SimRefStoreOp>(write))
    return store.getReference();
  return write->getOperand(0);
}

Value copyValue(Operation *write) {
  if (auto store = dyn_cast<sim::SimRefStoreOp>(write))
    return store.getValue();
  return write->getOperand(1);
}

bool isViewOp(Operation *op) {
  return isa<sim::SimRefExtractOp, sim::SimRefSubelementOp,
             sim::SimNetExtractOp, sim::SimDriverExtractOp,
             sim::SimDriverSubelementOp, sim::SimContextStorageOp,
             sim::SimContextNetOp, sim::SimContextDriverOp>(op);
}

std::optional<Root> rootOf(const analysis::HandleFacts &facts, Value v,
                           uint64_t &low, uint64_t &width) {
  auto fact = facts.find(v);
  if (fact == facts.end() || !fact->second.descriptor || fact->second.dynamic ||
      !fact->second.width)
    return std::nullopt;
  if (fact->second.resource != schedule::ComputeResourceKind::Storage &&
      fact->second.resource != schedule::ComputeResourceKind::Net)
    return std::nullopt;
  low = fact->second.low;
  width = fact->second.width;
  return Root{fact->second.resource == schedule::ComputeResourceKind::Net,
              *fact->second.descriptor};
}

struct ConsumedBitRange {
  uint64_t low;
  uint64_t width;
  bool twoStateOnly;
};

/// Return the bit sub-intervals of `loadedValue` (spanning `[baseLow,
/// baseLow + fullWidth)` in its root storage/net) actually consumed by its
/// users, together with whether each sub-interval is used only after two-state
/// conversion (so X/Z transitions that leave converted bits unchanged cannot
/// alter any consumer).
SmallVector<ConsumedBitRange> collectConsumedBitRanges(Value loadedValue,
                                                       uint64_t baseLow,
                                                       uint64_t fullWidth) {
  auto isTwoStateType = [](Type type) {
    Type scalar = sim::getPackedScalarType(type);
    return scalar && !isa<sim::LogicType>(scalar);
  };
  auto packedWidthOf = [](Type type) -> std::optional<uint64_t> {
    if (auto w = sim::getPackedWidth(type))
      return *w;
    return sim::getProvenanceSpan(type);
  };
  DenseMap<Value, SmallVector<ConsumedBitRange>> memo;
  DenseSet<Value> active;
  std::function<SmallVector<ConsumedBitRange>(Value, uint64_t)> collect =
      [&](Value value, uint64_t width) -> SmallVector<ConsumedBitRange> {
    if (width == 0)
      return {};
    if (auto it = memo.find(value); it != memo.end())
      return it->second;
    bool twoState = isTwoStateType(value.getType());
    if (!active.insert(value).second)
      return {{0, width, twoState}};
    SmallVector<ConsumedBitRange> result;
    auto addClamped = [&](uint64_t low, uint64_t span, bool isTwoState) {
      if (span == 0 || low >= width)
        return;
      uint64_t clamped = std::min(span, width - low);
      result.push_back({low, clamped, isTwoState || twoState});
    };
    for (Operation *user : value.getUsers()) {
      if (auto toBits = dyn_cast<sim::SimLogicToBitsOp>(user)) {
        auto sub = collect(toBits.getResult(), width);
        for (const ConsumedBitRange &u : sub)
          addClamped(u.low, u.width, /*isTwoState=*/true);
      } else if (isa<sim::SimPackedFlattenOp, sim::SimPackedUnflattenOp>(
                     user)) {
        auto sub = collect(user->getResult(0), width);
        for (const ConsumedBitRange &u : sub)
          addClamped(u.low, u.width, u.twoStateOnly);
      } else if (auto extract = dyn_cast<sim::SimLogicExtractOp>(user)) {
        auto subW = packedWidthOf(extract.getType());
        int64_t lowBit = extract.getLowBit();
        if (!subW || lowBit < 0 || static_cast<uint64_t>(lowBit) >= width) {
          addClamped(0, width, false);
          continue;
        }
        auto sub = collect(extract.getResult(), *subW);
        for (const ConsumedBitRange &u : sub)
          if (u.low <= width - static_cast<uint64_t>(lowBit))
            addClamped(static_cast<uint64_t>(lowBit) + u.low, u.width,
                       u.twoStateOnly);
      } else if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(user)) {
        auto elem = sim::getAggregateProvenanceSubelement(
            extract.getInput().getType(), unsigned(extract.getIndex()));
        auto subW = packedWidthOf(extract.getType());
        if (!elem || !subW || elem->first >= width) {
          addClamped(0, width, false);
          continue;
        }
        auto sub = collect(extract.getResult(), *subW);
        for (const ConsumedBitRange &u : sub)
          if (u.low <= width - elem->first)
            addClamped(elem->first + u.low, u.width, u.twoStateOnly);
      } else if (auto trunc = dyn_cast<arith::TruncIOp>(user)) {
        uint64_t subW = trunc.getType().getIntOrFloatBitWidth();
        auto sub = collect(trunc.getResult(), std::min(subW, width));
        for (const ConsumedBitRange &u : sub)
          addClamped(u.low, u.width, /*isTwoState=*/true);
      } else if (auto shrui = dyn_cast<arith::ShRUIOp>(user)) {
        APInt shiftAmt;
        if (shrui.getLhs() == value &&
            matchPattern(shrui.getRhs(), m_ConstantInt(&shiftAmt)) &&
            shiftAmt.ult(width)) {
          uint64_t shift = shiftAmt.getZExtValue();
          auto sub = collect(shrui.getResult(), width);
          for (const ConsumedBitRange &u : sub)
            if (u.low <= width - shift)
              addClamped(shift + u.low, u.width, /*isTwoState=*/true);
        } else {
          addClamped(0, width, false);
        }
      } else {
        addClamped(0, width, false);
      }
    }
    active.erase(value);
    memo[value] = result;
    return result;
  };
  auto relative = collect(loadedValue, fullWidth);
  SmallVector<ConsumedBitRange> shifted;
  shifted.reserve(relative.size());
  for (const ConsumedBitRange &u : relative)
    shifted.push_back({baseLow + u.low, u.width, u.twoStateOnly});
  return shifted;
}

/// `cf.br ^b; ^b: views, reads, pure ops, one write; suspend.change/any`.
std::optional<Copy> matchCopy(sim::SimFuncOp function,
                              const analysis::HandleFacts &facts,
                              bool waveforms, std::string &why) {
  if (function.isExternal() || !function.isPrivate() ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      (function.getEntryKind() != sim::EntryKind::PortInput &&
       function.getEntryKind() != sim::EntryKind::PortOutput &&
       function.getEntryKind() != sim::EntryKind::Continuous))
    return std::nullopt;
  if (function.getBody().getBlocks().size() != 2) {
    why = "blocks";
    return std::nullopt;
  }
  // Gate and user-defined primitives keep their terminals (the design
  // database describes them); timing constructs keep their nets.
  for (NamedAttribute attr : analysis::collectAttributes(function)) {
    StringRef name = attr.getName().getValue();
    if (name.contains("primitive") || name.contains("timing") ||
        name.contains("path") || name.contains("pulse")) {
      why = "special process";
      return std::nullopt;
    }
  }
  Block &entry = function.getBody().front();
  Block &body = function.getBody().back();
  auto branch = dyn_cast<cf::BranchOp>(entry.getTerminator());
  if (!branch || branch.getDest() != &body || body.getNumArguments() != 0 ||
      !branch.getDestOperands().empty()) {
    why = "entry";
    return std::nullopt;
  }
  for (Operation &op : entry.without_terminator())
    if (!isViewOp(&op) &&
        !(op.getNumResults() == 1 && op.getNumRegions() == 0 &&
          isMemoryEffectFree(&op))) {
      why = "entry op:" + op.getName().getStringRef().str();
      return std::nullopt;
    }
  Operation *terminator = body.getTerminator();
  bool waitOK = false;
  SmallVector<std::pair<Value, int32_t>> watchedInputs;
  if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(terminator)) {
    waitOK = wait.getContinuation() == &body &&
             wait.getContinuationOperands().empty();
    watchedInputs.push_back(
        {wait.getWatched(), int32_t(sim::EdgeKind::Change)});
  } else if (auto wait = dyn_cast<sim::SimSuspendAnyOp>(terminator)) {
    waitOK = wait.getContinuation() == &body &&
             wait.getContinuationOperands().empty() &&
             llvm::all_of(wait.getEdges(), sim::isChangeWait);
    for (auto [w, edge] : llvm::zip_equal(wait.getWatched(), wait.getEdges()))
      watchedInputs.push_back({w, edge});
  }
  if (!waitOK) {
    why = "wait";
    return std::nullopt;
  }
  // Every capture must be a plain context/storage/net/driver capture.
  for (unsigned i = 0; i < entry.getNumArguments(); ++i) {
    auto kind = function.getArgAttrOfType<IntegerAttr>(
        i, sim::metadata::CaptureKind::getNameStr());
    if (!kind || (kind.getInt() != int32_t(sim::CaptureKind::Context) &&
                  kind.getInt() != int32_t(sim::CaptureKind::Storage) &&
                  kind.getInt() != int32_t(sim::CaptureKind::Net) &&
                  kind.getInt() != int32_t(sim::CaptureKind::Driver))) {
      why = "capture";
      return std::nullopt;
    }
  }
  Copy copy;
  copy.function = function;
  // Captures must be whole roots (no view attributes) so handles substitute.
  for (unsigned i = 0; i < entry.getNumArguments(); ++i)
    if (DictionaryAttr attrs = function.getArgAttrDict(i))
      for (NamedAttribute attr : attrs)
        if (attr.getName() != sim::metadata::CaptureKind::getNameStr() &&
            attr.getName() != sim::metadata::DescriptorId::getNameStr()) {
          why = "capture view";
          return std::nullopt;
        }
  unsigned pure = 0;
  SmallVector<Operation *> reads;
  for (Operation &op : body.without_terminator()) {
    if (isViewOp(&op))
      continue;
    if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op)) {
      reads.push_back(&op);
    } else if (isa<sim::SimDriverDriveOp>(op)) {
      if (copy.write) {
        why = "writes";
        return std::nullopt;
      }
      copy.write = &op;
    } else if (isa<sim::SimRefStoreOp>(op)) {
      if (copy.write) {
        why = "writes";
        return std::nullopt;
      }
      copy.write = &op;
    } else if (op.getNumResults() == 1 && op.getNumRegions() == 0 &&
               isMemoryEffectFree(&op) && op.getNumSuccessors() == 0) {
      ++pure;
    } else {
      why = "op:" + op.getName().getStringRef().str();
      return std::nullopt;
    }
  }
  if (!copy.write || reads.empty()) {
    why = "no read/write";
    return std::nullopt;
  }
  if (!rootOf(facts, copyDestination(copy.write), copy.sinkLow, copy.width)) {
    why = "sink facts";
    return std::nullopt;
  }
  copy.sink =
      *rootOf(facts, copyDestination(copy.write), copy.sinkLow, copy.width);
  for (Operation *read : reads) {
    SourceRead source{read, {}, 0, 0};
    auto root = rootOf(facts, read->getOperand(0), source.low, source.width);
    if (!root) {
      why = "source facts";
      return std::nullopt;
    }
    source.root = *root;
    if (source.root == copy.sink) {
      why = "self";
      return std::nullopt;
    }
    copy.reads.push_back(source);
  }
  // Forwarding re-evaluates the RHS at reader sites; every bit read by the
  // continuous assignment must therefore be covered by its own change waits
  // (IEEE 1800-2023 10.3.2), with ChangeToBits only covering two-state uses.
  struct WatchedSlice {
    Root root;
    uint64_t low, high;
    int32_t edge;
  };
  SmallVector<WatchedSlice> copyWaits;
  for (auto [w, edge] : watchedInputs) {
    uint64_t low = 0, width = 0;
    if (auto root = rootOf(facts, w, low, width))
      copyWaits.push_back({*root, low, low + width, edge});
  }
  for (const SourceRead &source : copy.reads) {
    auto consumed = collectConsumedBitRanges(source.read->getResult(0),
                                             source.low, source.width);
    for (const ConsumedBitRange &use : consumed) {
      SmallVector<std::pair<uint64_t, uint64_t>> intervals;
      for (const WatchedSlice &w : copyWaits)
        if (w.root == source.root &&
            (w.edge == int32_t(sim::EdgeKind::Change) || use.twoStateOnly))
          intervals.emplace_back(w.low, w.high);
      llvm::sort(intervals);
      uint64_t covered = use.low;
      for (auto [low, high] : intervals) {
        if (low > covered)
          break;
        covered = std::max(covered, high);
      }
      if (covered < use.low + use.width)
        copy.unwatchedReads.push_back(
            {source.read, source.root, use.low, use.width});
    }
  }
  Value value = copyValue(copy.write);
  auto width = sim::getPackedWidth(value.getType());
  if (!width || *width != copy.width) {
    why = "width";
    return std::nullopt;
  }
  copy.cost = pure;
  // Relocation: one read, and the written value is the loaded value through
  // extracts and packed casts only.
  if (reads.size() == 1) {
    uint64_t offset = 0;
    Value v = value;
    bool relocation = true;
    while (v != reads[0]->getResult(0)) {
      Operation *def = v.getDefiningOp();
      if (!def) {
        relocation = false;
        break;
      }
      if (auto extract = dyn_cast<sim::SimLogicExtractOp>(def)) {
        offset += extract.getLowBit();
        v = extract.getInput();
      } else if (auto extract = dyn_cast<sim::SimAggregateExtractOp>(def)) {
        auto sub = sim::getAggregateProvenanceSubelement(
            extract.getInput().getType(), unsigned(extract.getIndex()));
        if (!sub) {
          relocation = false;
          break;
        }
        offset += sub->first;
        v = extract.getInput();
      } else if (auto cast = dyn_cast<sim::SimPackedFlattenOp>(def)) {
        v = cast.getInput();
      } else if (auto cast = dyn_cast<sim::SimPackedUnflattenOp>(def)) {
        v = cast.getInput();
      } else if (waveforms && isa<arith::TruncIOp>(def) &&
                 isa<IntegerType>(v.getType())) {
        // A two-state packed slice lowers to a logical shift and a low-bit
        // truncation. The VCD alias must select only actual input bits.
        v = def->getOperand(0);
      } else if (auto shift = dyn_cast<arith::ShRUIOp>(def);
                 waveforms && shift) {
        auto type = dyn_cast<IntegerType>(shift.getType());
        APInt amount;
        if (!type || !matchPattern(shift.getRhs(), m_ConstantInt(&amount)) ||
            type.getWidth() < copy.width ||
            offset > type.getWidth() - copy.width ||
            amount.ugt(type.getWidth() - copy.width - offset)) {
          relocation = false;
          break;
        }
        offset += amount.getZExtValue();
        v = shift.getLhs();
      } else {
        relocation = false;
        break;
      }
    }
    if (relocation && offset + copy.width <= copy.reads[0].width) {
      copy.relocation = true;
      copy.sourceLow = copy.reads[0].low + offset;
    }
  }
  why = copy.relocation ? "relocation" : "expression";
  return copy;
}

struct Piece {
  uint64_t low = 0, width = 0; // within the sink
  const Copy *copy = nullptr;
};

struct Sink {
  Root root;
  uint64_t width = 0;
  Type type; // declared element type
  SmallVector<Piece> pieces;
  unsigned readers = 0;
  bool blocked = false;
  std::string blocker; // the first reason found
  void block(StringRef reason) {
    if (!blocked)
      blocker = reason.str();
    blocked = true;
  }
};

bool isHandle(Value value) {
  return isa<sim::RefType, sim::NetType, sim::DriverType>(value.getType());
}

/// Calls `write(handle, plain)` for each handle `op` may write. Plain writes
/// (one update event each) are modeled exactly. Any other write has an
/// unknown shape, and so has a handle passed to an operation with unknown
/// effects: a task's ref or output formal (IEEE 1800-2023 13.5) may be
/// stored through any number of times on one activation of the caller.
void forEachWrite(Operation *op,
                  llvm::function_ref<void(Value handle, bool plain)> write) {
  if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
    return write(store.getReference(), true);
  if (auto enqueue = dyn_cast<sim::SimNBAEnqueueOp>(op)) {
    // Positive producer delays separate immediate NBA windows, but delayed
    // enqueues can still commit together in a later slot (4.9.4). Clocking
    // output scheduling likewise defers publication beyond the issuing code.
    bool immediate = !enqueue.getClockingOutputAttr();
    if (Value delay = enqueue.getDelay()) {
      auto constant = delay.getDefiningOp<sim::SimTimeConstantOp>();
      immediate &= constant && constant.getValue() == 0;
    }
    return write(enqueue.getDestination(), immediate);
  }
  if (auto drive = dyn_cast<sim::SimDriverDriveOp>(op))
    return write(drive.getDriver(), true);
  if (auto copy = dyn_cast<sim::SimRefCopyOp>(op))
    return write(copy.getDestination(), false);
  // Reads, views and captures transport handles; displays read them.
  if (isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimSpawnOp,
          sim::SimDisplayOp>(op) ||
      isViewOp(op))
    return;
  // An operation that writes design storage or nets as a whole (a task call
  // is a terminator with such effects) may write through every handle it
  // receives. Waits write only the scheduler and process resources.
  bool writesState = true;
  if (auto effects = dyn_cast<MemoryEffectOpInterface>(op)) {
    writesState = false;
    SmallVector<MemoryEffects::EffectInstance> instances;
    effects.getEffects(instances);
    for (const MemoryEffects::EffectInstance &instance : instances) {
      if (!isa<MemoryEffects::Write>(instance.getEffect()))
        continue;
      if (Value value = instance.getValue()) {
        if (isHandle(value))
          write(value, false);
      } else {
        writesState |=
            isa<sim::StorageResource, sim::NetResource>(instance.getResource());
      }
    }
  }
  if (writesState)
    for (Value operand : op->getOperands())
      if (isHandle(operand))
        write(operand, false);
}

Type vectorTypeLike(MLIRContext *context, Type scalar, unsigned width) {
  if (isa<sim::LogicType>(scalar))
    return sim::LogicType::get(context, width);
  return IntegerType::get(context, width);
}

/// Half-open bit intervals [first, second).
using Interval = std::pair<uint64_t, uint64_t>;

/// Removes `cut` from every interval of `set`.
void subtract(SmallVectorImpl<Interval> &set, Interval cut) {
  SmallVector<Interval> next;
  for (Interval interval : set) {
    if (interval.second <= cut.first || cut.second <= interval.first) {
      next.push_back(interval);
      continue;
    }
    if (interval.first < cut.first)
      next.push_back({interval.first, cut.first});
    if (cut.second < interval.second)
      next.push_back({cut.second, interval.second});
  }
  set.assign(next.begin(), next.end());
}

bool overlaps(uint64_t low, uint64_t width, uint64_t otherLow,
              uint64_t otherWidth) {
  return low < otherLow + otherWidth && otherLow < low + width;
}

/// A design root a handle selects. A dynamic or unbounded selection covers
/// the whole root.
struct Access {
  Operation *op = nullptr;
  Root root;
  uint64_t low = 0, width = 0;
  bool dynamic = false;
};

struct Write : Access {
  bool plain = false; // one update event, see forEachWrite
  bool nonblocking = false;
};

struct Wait : Access {
  unsigned operand = 0;
  int32_t edge = 0;
};

struct DisplayItem : Access {
  unsigned operand = 0, flag = 0;
  bool strength = false;
};

/// An unresolved handle whose producer gives no bounded design provenance.
/// Resolve this against the design's declarations, independently each round.
struct UnboundedAccess {
  Operation *op = nullptr;
  bool net = false;
  bool write = false;
  bool nonblocking = false;
  /// An entry formal can instead be observed through every closed call site.
  /// Other opaque origins always retain the design-wide fallback.
  std::optional<unsigned> formal;
};

/// What one round needs to know about one function, derived from its body,
/// captures and attributes alone. The summary of a function a round did not
/// edit carries over to the next round, and so do its lazily solved facts.
struct Summary {
  sim::SimFuncOp function;
  std::optional<Copy> copy;
  std::string why; // how matchCopy classified it, for the census
  Value context;
  /// A continuous, port or always_comb process in the Active region whose
  /// body only reads, stores and drives known roots and evaluates pure
  /// operations.
  bool combinational = false;
  bool timing = false;  // a timing check, specify path or primitive
  bool unknown = false; // accesses a handle of no single known root
  /// Suspends other than at change, edge or `suspend.any` waits: a delay, a
  /// join, a task call, a return.
  bool otherSuspension = false;
  bool deferredReports = false;
  SmallVector<Root> captured;
  SmallVector<Access> reads;
  SmallVector<Write> writes;
  SmallVector<Wait> waits;
  SmallVector<DisplayItem> displays;
  SmallVector<Access> displayReferences;
  /// Any other operand naming a root: the condition of an `iff`, a clocking
  /// event, an unknown operation.
  SmallVector<Access> uses;
  SmallVector<UnboundedAccess> unbounded;
  /// Nets named by a `*net_id` attribute of an operation in the body.
  SmallVector<std::pair<StringRef, uint64_t>> namedNets;
  std::unique_ptr<analysis::WriteExecutionBounds> bounds, nbaBounds;
  std::optional<bool> storesOnce, evaluatesOnInputs;
};

bool isSpecial(StringRef name) {
  return name.contains("timing") || name.contains("inertial") ||
         name.contains("pulse") || name.contains("primitive") ||
         name.contains("path");
}

/// Operand `index` of `op` is forwarded to a successor block.
bool isForwarded(Operation *op, unsigned index) {
  auto branch = dyn_cast<BranchOpInterface>(op);
  if (!branch)
    return false;
  for (unsigned successor = 0; successor < op->getNumSuccessors();
       ++successor) {
    OperandRange forwarded =
        branch.getSuccessorOperands(successor).getForwardedOperands();
    if (!forwarded.empty() && index >= forwarded.getBeginOperandIndex() &&
        index < forwarded.getBeginOperandIndex() + forwarded.size())
      return true;
  }
  return false;
}

/// Reads only `function`: safe to run concurrently with the summaries of
/// other functions.
std::unique_ptr<Summary>
summarize(sim::SimFuncOp function,
          const analysis::HandleDataflowAnalysis &analysis, bool waveforms,
          const std::map<Root, Type> &types) {
  auto summary = std::make_unique<Summary>();
  summary->function = function;
  analysis::HandleFacts facts = analysis.derive(function);
  summary->copy = matchCopy(function, facts, waveforms, summary->why);
  if (auto &copy = summary->copy; copy && copy->relocation) {
    auto source = types.find(copy->reads.front().root);
    uint64_t low = copy->sourceLow;
    Type leaf = source == types.end()
                    ? Type{}
                    : sim::getPackedArrayLeaf(source->second, low, copy->width);
    // A two-state member read from a four-state source converts X/Z to zero.
    // Its expression must be cloned before any reader reinterprets the bits.
    if (leaf && isa<sim::LogicType>(sim::getPackedScalarType(leaf)) &&
        !isa<sim::LogicType>(
            sim::getPackedScalarType(copyValue(copy->write).getType()))) {
      copy->relocation = false;
      summary->why = "expression";
    }
  }
  for (unsigned i = 0; i < function.getNumArguments(); ++i) {
    auto kind = function.getArgAttrOfType<IntegerAttr>(
        i, sim::metadata::CaptureKind::getNameStr());
    if (kind && kind.getInt() == int32_t(sim::CaptureKind::Context)) {
      summary->context = function.getArgument(i);
      break;
    }
  }
  auto access = [&](Operation *op, Value handle) -> std::optional<Access> {
    auto fact = facts.find(handle);
    if (fact == facts.end() || !fact->second.descriptor ||
        (fact->second.resource != schedule::ComputeResourceKind::Net &&
         fact->second.resource != schedule::ComputeResourceKind::Storage))
      return std::nullopt;
    Access result;
    result.op = op;
    result.root =
        Root{fact->second.resource == schedule::ComputeResourceKind::Net,
             *fact->second.descriptor};
    result.dynamic = fact->second.dynamic || !fact->second.width;
    result.low = result.dynamic ? 0 : fact->second.low;
    result.width = result.dynamic ? fact->second.rootWidth : fact->second.width;
    return result;
  };
  // A join may forget its descriptor while still selecting a live design
  // root. Retain every possible source until that observation can be
  // rewritten. Proven local allocations cannot alias design declarations.
  // Unknown factories (including virtual-interface accessors) and unbound
  // arguments conservatively observe the design roots of the handle's kind.
  auto unresolved = [&](Operation *op, Value handle, bool write = false) {
    summary->unknown = true;
    DenseSet<Value> visited;
    SmallVector<Value> work{handle};
    std::map<Root, uint64_t> roots;
    llvm::SetVector<unsigned> formals;
    bool unbounded = false;
    while (!work.empty()) {
      Value value = work.pop_back_val();
      if (!visited.insert(value).second)
        continue;
      auto fact = facts.find(value);
      if (fact != facts.end()) {
        const auto &target = fact->second;
        if (target.resource == schedule::ComputeResourceKind::Local)
          continue;
        if (target.descriptor && target.rootWidth &&
            (target.resource == schedule::ComputeResourceKind::Storage ||
             target.resource == schedule::ComputeResourceKind::Net)) {
          Root root{target.resource == schedule::ComputeResourceKind::Net,
                    *target.descriptor};
          roots[root] = std::max(roots[root], target.rootWidth);
          continue;
        }
      }
      if (auto argument = dyn_cast<BlockArgument>(value)) {
        Block *block = argument.getOwner();
        if (block == &function.getBody().front()) {
          auto kind = function.getArgAttrOfType<IntegerAttr>(
              argument.getArgNumber(),
              sim::metadata::CaptureKind::getNameStr());
          if (kind && kind.getInt() == int32_t(sim::CaptureKind::Formal)) {
            formals.insert(argument.getArgNumber());
            continue;
          }
        }
        bool incoming = false;
        for (Block *predecessor : block->getPredecessors()) {
          auto branch =
              dyn_cast<BranchOpInterface>(predecessor->getTerminator());
          if (!branch) {
            unbounded = true;
            continue;
          }
          for (unsigned i = 0; i < branch->getNumSuccessors(); ++i) {
            if (branch->getSuccessor(i) != block)
              continue;
            incoming = true;
            SuccessorOperands operands = branch.getSuccessorOperands(i);
            unsigned index = argument.getArgNumber();
            if (index < operands.size() && operands[index])
              work.push_back(operands[index]);
            else
              unbounded = true;
          }
        }
        unbounded |= !incoming;
        continue;
      }
      Operation *definition = value.getDefiningOp();
      if (auto select = dyn_cast_or_null<arith::SelectOp>(definition)) {
        work.push_back(select.getTrueValue());
        work.push_back(select.getFalseValue());
        continue;
      }
      if (definition && isViewOp(definition) && definition->getNumOperands() &&
          isHandle(definition->getOperand(0))) {
        work.push_back(definition->getOperand(0));
        continue;
      }
      unbounded = true;
    }
    for (auto [root, width] : roots) {
      Access possible{op, root, 0, width, true};
      if (write) {
        Write possibleWrite;
        static_cast<Access &>(possibleWrite) = possible;
        possibleWrite.nonblocking = isa<sim::SimNBAEnqueueOp>(op);
        summary->writes.push_back(possibleWrite);
      } else {
        summary->uses.push_back(possible);
      }
    }
    if (unbounded)
      summary->unbounded.push_back(
          {op, isa<sim::NetType, sim::DriverType>(handle.getType()), write,
           isa<sim::SimNBAEnqueueOp>(op), std::nullopt});
    for (unsigned formal : formals)
      summary->unbounded.push_back(
          {op, isa<sim::NetType, sim::DriverType>(handle.getType()), write,
           isa<sim::SimNBAEnqueueOp>(op), formal});
  };
  bool combinational =
      (function.getEntryKind() == sim::EntryKind::Continuous ||
       function.getEntryKind() == sim::EntryKind::AlwaysComb ||
       function.getEntryKind() == sim::EntryKind::PortInput ||
       function.getEntryKind() == sim::EntryKind::PortOutput) &&
      function.getHomeRegion() == sim::EventRegion::Active;
  bool timing = false;
  for (NamedAttribute attr : analysis::collectAttributes(function))
    timing |= isSpecial(attr.getName().getValue());
  function.walk([&](Operation *op) {
    timing |= isSpecial(op->getName().getStringRef());
    for (NamedAttribute attr : analysis::collectAttributes(op)) {
      timing |= isSpecial(attr.getName().getValue());
      if (attr.getName().getValue().ends_with("net_id"))
        if (auto id = dyn_cast<IntegerAttr>(attr.getValue()))
          summary->namedNets.push_back(
              {op->getName().getStringRef(), id.getValue().getZExtValue()});
    }
    if (op == function.getOperation())
      return;
    summary->deferredReports |= isa<sim::SimDeferredEnqueueOp>(op);
    if (combinational &&
        !isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimRefStoreOp,
             sim::SimDriverDriveOp>(op) &&
        !isViewOp(op) && !op->hasTrait<OpTrait::IsTerminator>() &&
        !(op->getNumRegions() == 0 && isMemoryEffectFree(op)))
      combinational = false;
    bool writes = false;
    forEachWrite(op, [&](Value destination, bool plain) {
      writes = true;
      std::optional<Access> target = access(op, destination);
      if (!target) {
        combinational = false;
        unresolved(op, destination, /*write=*/true);
        return;
      }
      Write write;
      static_cast<Access &>(write) = *target;
      write.plain = plain;
      write.nonblocking = isa<sim::SimNBAEnqueueOp>(op);
      summary->writes.push_back(write);
    });
    if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op)) {
      if (std::optional<Access> source = access(op, op->getOperand(0)))
        summary->reads.push_back(*source);
      else
        unresolved(op, op->getOperand(0));
      return;
    }
    // A packed reference copy reads its source without a ref.load. Keep
    // that source materialized: substituting reads does not rewrite the
    // handle consumed here. Its destination remains an ordinary writer.
    if (auto copy = dyn_cast<sim::SimRefCopyOp>(op)) {
      if (std::optional<Access> source = access(op, copy.getSource()))
        summary->uses.push_back(*source);
      else
        unresolved(op, copy.getSource());
    }
    bool wait = isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp,
                    sim::SimSuspendEdgeOp>(op);
    if (!wait && (sim::isSuspensionOp(op) || isa<sim::SimReturnOp>(op)))
      summary->otherSuspension = true;
    if (writes)
      return;
    if (wait) {
      unsigned watched = 1;
      if (auto any = dyn_cast<sim::SimSuspendAnyOp>(op))
        watched = any.getEdges().size();
      for (unsigned i = 0;
           i < std::min<unsigned>(watched, op->getNumOperands()); ++i) {
        std::optional<Access> target = access(op, op->getOperand(i));
        if (!target) {
          unresolved(op, op->getOperand(i));
          continue;
        }
        Wait wait;
        static_cast<Access &>(wait) = *target;
        wait.operand = i;
        wait.edge = int32_t(sim::EdgeKind::Change);
        if (auto edge = dyn_cast<sim::SimSuspendEdgeOp>(op))
          wait.edge = int32_t(edge.getEdge());
        else if (auto any = dyn_cast<sim::SimSuspendAnyOp>(op))
          wait.edge = any.getEdges()[i];
        summary->waits.push_back(wait);
      }
      return;
    }
    if (auto display = dyn_cast<sim::SimDisplayOp>(op)) {
      bool strength = false;
      for (Value item : display.getItems())
        if (auto literal = item.getDefiningOp<sim::SimBytesConstantOp>()) {
          StringRef fmt = literal.getValue();
          for (size_t pos = 0; (pos = fmt.find('%', pos)) != StringRef::npos;) {
            ++pos;
            if (pos == fmt.size())
              break;
            if (fmt[pos] == '%') {
              ++pos;
              continue;
            }
            for (; pos != fmt.size(); ++pos) {
              if (fmt[pos] == 'v' || fmt[pos] == 'V') {
                strength = true;
                ++pos;
                break;
              }
              if (llvm::isAlpha(fmt[pos])) {
                ++pos;
                break;
              }
            }
          }
        }
      // The last operand of a net item is its handle.
      ArrayRef<int32_t> flags = display.getItemFlags();
      unsigned operand = 2; // after context and descriptor
      for (auto [flag, bits] : llvm::enumerate(flags)) {
        operand += talos_rt_output_item_operands(bits);
        if (!(bits & TALOS_RT_OUTPUT_ITEM_NET))
          continue;
        unsigned handle = operand - 1;
        if (handle >= op->getNumOperands())
          break;
        if (std::optional<Access> target = access(op, op->getOperand(handle))) {
          DisplayItem item;
          static_cast<Access &>(item) = *target;
          item.operand = handle;
          item.flag = unsigned(flag);
          item.strength = strength;
          summary->displays.push_back(item);
        } else
          unresolved(op, op->getOperand(handle));
      }
      for (Value value : display.getItems())
        if (isa<sim::RefType>(value.getType())) {
          if (std::optional<Access> target = access(op, value))
            summary->displayReferences.push_back(*target);
          else
            unresolved(op, value);
        }
      return;
    }
    // Captures and views transport handles.
    if (isa<sim::SimSpawnOp>(op) || isViewOp(op))
      return;
    for (OpOperand &operand : op->getOpOperands())
      if (isHandle(operand.get()) &&
          !isForwarded(op, operand.getOperandNumber())) {
        if (std::optional<Access> target = access(op, operand.get()))
          summary->uses.push_back(*target);
        else
          unresolved(op, operand.get());
      }
  });
  summary->combinational = combinational;
  summary->timing = timing;
  // Timing checks and specify paths observe the port nets themselves (their
  // coordinators name the captured nets): such a process keeps every root it
  // captures (IEEE 1800-2023 30, 31).
  if (timing) {
    for (BlockArgument argument : function.getArguments())
      if (std::optional<Access> target = access(nullptr, argument))
        summary->captured.push_back(target->root);
      else if (isHandle(argument))
        unresolved(function.getOperation(), argument);
  }
  return summary;
}

uint64_t keyOf(Root root) { return (root.id << 1) | uint64_t(root.net); }

/// Design facts that the rounds share. Declarations and connections never
/// change while copies are forwarded. Symbol users are reindexed after a
/// round edits bodies; function summaries carry over unless a round edited
/// the function.
struct DesignState {
  std::unique_ptr<analysis::HandleDataflowAnalysis> analysis;
  std::map<Root, Type> types; // declared element types
  std::shared_ptr<const analysis::IsolatedWireDriverTopology> topology;
  bool waveforms = false;
  bool immediateDump = false;
  /// $dumpports is present: its extended VCD shows each port's direction and
  /// driving strengths (21.7.4), which a forwarded copy no longer has.
  bool dumpPorts = false;
  /// Roots whose own update events are observed outside the processes:
  /// visible to VPI, toggle coverage.
  DenseSet<uint64_t> observed;
  /// Fixed roots whose storage exists for the entire simulation.
  DenseSet<uint64_t> permanent;
  /// Once-only, unconditional spawns before scheduled execution begins.
  DenseSet<Operation *> startupSpawns;
  SmallVector<sim::SimNetDeclOp> nets;
  /// Top-level operations other than declarations that name a net by id.
  SmallVector<std::pair<StringRef, uint64_t>> namedNets;
  std::map<uint64_t, unsigned> driverDecls;
  bool usesKnown = false;
  llvm::StringMap<SmallVector<Operation *, 2>> usersOf;
  DenseMap<Operation *, bool> processOf;
  /// Functions that run in, or are called or spawned from, the Reactive
  /// region set.
  DenseSet<Operation *> nonActive;
  DenseMap<Operation *, std::unique_ptr<Summary>> summaries;
};

/// A symbol reference on a spawn need not name its callee: discardable
/// attributes can refer to other functions on the same operation.
sim::SimSpawnOp getSpawnOf(Operation *user, StringRef callee) {
  auto spawn = dyn_cast<sim::SimSpawnOp>(user);
  return spawn && spawn.getCallee() == callee ? spawn : sim::SimSpawnOp();
}

/// Index all symbol users once per round rather than walking the design for
/// each copy. Cloning expressions can transport discardable symbol references,
/// so even non-spawn users must be refreshed after their bodies change.
void indexSymbolUsers(sim::SimDesignOp design, DesignState &state) {
  state.usersOf.clear();
  state.processOf.clear();
  std::optional<SymbolTable::UseRange> allUses =
      analysis::getSymbolUsesConcurrently(&design.getBody());
  state.usesKnown = allUses.has_value();
  if (allUses) {
    // An operation can name the same symbol in several attributes. Consumers
    // mutate each user once, independently of its number of symbol uses.
    DenseSet<std::pair<StringAttr, Operation *>> indexed;
    for (const SymbolTable::SymbolUse &use : *allUses) {
      StringAttr name = use.getSymbolRef().getRootReference();
      if (indexed.insert({name, use.getUser()}).second)
        state.usersOf[name.getValue()].push_back(use.getUser());
    }
  }
  if (!allUses || state.usersOf.empty())
    design.walk([&](sim::SimSpawnOp spawn) {
      state.usersOf[spawn.getCallee()].push_back(spawn);
    });
}

/// If-convert the pure short-circuit triangles of a small continuous
/// expression. Its i1 branch condition already encodes the four-state
/// controlling-value test, so selecting its original outgoing values keeps
/// X/Z behavior. Only permanent fixed-range reads and speculatable operations
/// can move out of an arm; calls, dynamic accesses and effects stay
/// conditional. The existing expression-cloning budget also bounds this
/// normalization.
bool normalizePureExpression(sim::SimFuncOp function,
                             const analysis::HandleFacts &facts,
                             const DesignState &state, unsigned budget,
                             bool assertionProof = false) {
  if (!budget || function.isExternal() || !function.isPrivate() ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      (function.getEntryKind() != sim::EntryKind::Continuous &&
       function.getEntryKind() != sim::EntryKind::PortInput &&
       function.getEntryKind() != sim::EntryKind::PortOutput &&
       !(assertionProof &&
         function.getEntryKind() == sim::EntryKind::AlwaysComb)))
    return false;
  bool special = false;
  uint64_t cost = 0;
  function.walk([&](Operation *op) {
    ++cost;
    special |= isSpecial(op->getName().getStringRef());
    for (NamedAttribute attr : analysis::collectAttributes(op))
      special |= isSpecial(attr.getName().getValue());
  });
  if (special || cost > budget)
    return false;
  IRRewriter rewriter(function.getContext());
  bool changed = false, again = true;
  while (again) {
    again = false;
    for (Block &head : function.getBody()) {
      auto conditional = dyn_cast<cf::CondBranchOp>(head.getTerminator());
      if (!conditional)
        continue;
      for (bool shortOnTrue : {true, false}) {
        Block *join = shortOnTrue ? conditional.getTrueDest()
                                  : conditional.getFalseDest();
        Block *arm = shortOnTrue ? conditional.getFalseDest()
                                 : conditional.getTrueDest();
        auto shortArgs = shortOnTrue ? conditional.getTrueDestOperands()
                                     : conditional.getFalseDestOperands();
        auto armArgs = shortOnTrue ? conditional.getFalseDestOperands()
                                   : conditional.getTrueDestOperands();
        if (arm == join || arm == &head || join == &head || !arm->hasOneUse() ||
            arm->getNumArguments() || !armArgs.empty() ||
            cost + join->getNumArguments() > budget)
          continue;
        auto toJoin = dyn_cast<cf::BranchOp>(arm->getTerminator());
        if (!toJoin || toJoin.getDest() != join ||
            toJoin.getDestOperands().size() != shortArgs.size())
          continue;
        bool safe = llvm::all_of(arm->without_terminator(), [&](Operation &op) {
          if (op.getNumRegions() || op.getNumSuccessors())
            return false;
          if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op)) {
            uint64_t low, width;
            auto root = rootOf(facts, op.getOperand(0), low, width);
            if (!root || !state.permanent.contains(keyOf(*root)))
              return false;
            auto type = state.types.find(*root);
            auto span = type == state.types.end()
                            ? std::nullopt
                            : sim::getPackedWidth(type->second);
            return span && low <= *span && width <= *span - low;
          }
          return isMemoryEffectFree(&op) && isSpeculatable(&op);
        });
        if (!safe)
          continue;
        Value condition = conditional.getCondition();
        Location loc = conditional.getLoc();
        SmallVector<Value> armValues(toJoin.getDestOperands());
        SmallVector<Value> shortValues(shortArgs);
        rewriter.eraseOp(toJoin);
        rewriter.setInsertionPoint(conditional);
        auto branch = rewriter.replaceOpWithNewOp<cf::BranchOp>(
            conditional, join, shortValues);
        if (arm->empty())
          rewriter.eraseBlock(arm);
        else
          rewriter.inlineBlockBefore(arm, branch);
        rewriter.setInsertionPoint(branch);
        SmallVector<Value> values;
        for (auto [shortValue, armValue] : llvm::zip(shortValues, armValues))
          values.push_back(arith::SelectOp::create(
              rewriter, loc, condition, shortOnTrue ? shortValue : armValue,
              shortOnTrue ? armValue : shortValue));
        rewriter.modifyOpInPlace(
            branch, [&] { branch.getDestOperandsMutable().assign(values); });
        cost += values.size();
        if (join->hasOneUse()) {
          rewriter.eraseOp(branch);
          rewriter.setInsertionPointToEnd(&head);
          rewriter.mergeBlocks(join, &head, values);
        }
        changed = again = true;
        break;
      }
      if (again)
        break;
    }
  }
  return changed;
}

/// A phase-specific proof, not an equality for Active-region loads. At
/// quiescence an undelayed continuous equation holds. If a change-sensitive
/// final assertion passes for every such value, every earlier failure must
/// flush before Postponed: at least one of its directly read predicate inputs
/// changes after that encounter and resumes its process
/// (1800-2023 16.4-16.4.2). Captured action arguments are still evaluated in
/// Active, so the matched path must have no effects except its report and
/// private epoch bookkeeping. Talos executes non-suspending activation
/// segments atomically, an allowed event granularity (4.6-4.7), so the monitor
/// rearms its original wait before another activation can publish a change.
class FinalReportProof {
public:
  FinalReportProof(sim::SimDesignOp design, DesignState &state,
                   ArrayRef<Summary *> summaries)
      : design(design), state(state), summaries(summaries) {
    for (Summary *summary : summaries) {
      for (const Write &write : summary->writes)
        writers[write.root].push_back(write.op);
      for (const UnboundedAccess &access : summary->unbounded)
        (access.write ? unknownWrites : unknownReads)[access.net] = true;
    }
    for (Summary *summary : summaries) {
      if (!summary->copy)
        continue;
      const Copy &copy = *summary->copy;
      if (!activeWait(summary->function.getBody().back().getTerminator()))
        continue;
      auto type = state.types.find(copy.sink);
      if (type == state.types.end() || unknownWrites[copy.sink.net] ||
          state.nonActive.contains(copy.function) ||
          !state.permanent.contains(keyOf(copy.sink)) || copy.sinkLow ||
          sim::getPackedWidth(type->second) != copy.width ||
          !sim::getTwoStateEvaluationWidth(type->second) ||
          writers[copy.sink].size() != 1 ||
          writers[copy.sink].front() != copy.write ||
          !coversReads(*summary, copy.reads))
        continue;
      if (copy.sink.net &&
          (!state.topology->partitionedDriverNets.contains(copy.sink.id) ||
           state.driverDecls[copy.sink.id] != 1))
        continue;
      auto users =
          state.usersOf.lookup(sim::SimFuncOp(copy.function).getSymName());
      if (!state.usesKnown || users.size() != 1 ||
          !state.startupSpawns.contains(users.front()))
        continue;
      auto spawn =
          getSpawnOf(users.front(), sim::SimFuncOp(copy.function).getSymName());
      if (!spawn || !spawn.getResult().use_empty())
        continue;
      equations[copy.sink] = &copy;
    }
  }

  unsigned fold() {
    bool debug =
        native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>());
    if (debug)
      llvm::errs() << "talos final report proof: equations=" << equations.size()
                   << " unknown-storage-reads=" << unknownReads[false]
                   << " unknown-storage-writes=" << unknownWrites[false]
                   << '\n';
    // A foreign write, force or process/assertion control can invalidate an
    // equation, prevent a flush, or preserve a report after disabling its
    // assertion. Keep those designs on their existing event schedule.
    if (!state.usesKnown || state.waveforms)
      return 0;
    // This pass requires VPI off and precedes compute-graph construction.
    // Context imports can still mutate the design through a DPI export;
    // query that route without assuming an already constructed graph.
    analysis::DPIEffectAnalysis foreign(design);
    SymbolTable symbols(design);
    bool controlled = false;
    design.walk([&](Operation *op) {
      // A nonlocal exit can disable a deferred report even though the
      // exit itself touches no storage (IEEE 1800-2023 9.6.2, 16.4.4).
      bool boundary =
          isa<sim::SimOverrideOp, sim::SimReleaseOverrideOp,
              sim::SimDynamicOverrideOp, sim::SimProcessControlOp,
              sim::SimControlDisableOp, sim::SimControlDisableSelectedOp,
              sim::SimControlNonlocalExitOp, sim::SimControlLocalBoundaryOp,
              sim::SimDisableChildrenOp, sim::SimAssertionControlOp,
              sim::SimAssertionControlDynamicOp>(op);
      controlled |= boundary;
      if (debug && boundary)
        llvm::errs() << "talos final report proof: control boundary "
                     << op->getName() << '\n';
      if (analysis::mayRunForeignDesignCode(op) && !isa<sim::SimDPICallOp>(op))
        controlled = true;
      if (auto call = dyn_cast<sim::SimDPICallOp>(op)) {
        if (debug && foreign.mayReachDesignThroughExports(call))
          llvm::errs() << "talos final report proof: context export boundary "
                       << call.getCIdentifier() << '\n';
        controlled |= foreign.mayReachDesignThroughExports(call);
        for (Attribute raw : call.getAbiSignature())
          controlled |=
              cast<dpi::ABIAttr>(raw).getKind() == dpi::ABIKind::OpenArray;
      }
      // The copy summaries resolve ordinary reference/net accesses. Other
      // access families (argument references, virtual calls, etc.) must not
      // disappear from the exclusive-writer or private-epoch inventories just
      // because they have no RefType operand. Closed direct callees are all
      // included in the inventory; an opaque global effect is a boundary.
      auto effects = dyn_cast<MemoryEffectOpInterface>(op);
      if (!effects) {
        if (op->getParentOfType<sim::SimFuncOp>() &&
            !op->hasTrait<OpTrait::HasRecursiveMemoryEffects>() &&
            !isMemoryEffectFree(op)) {
          if (debug && !controlled)
            llvm::errs() << "talos final report proof: unknown effect "
                         << op->getName() << '\n';
          controlled = true;
        }
        return;
      }
      SmallVector<MemoryEffects::EffectInstance> instances;
      effects.getEffects(instances);
      bool canonical = llvm::any_of(instances, [](const auto &effect) {
        return isa<sim::StorageResource, sim::NetResource>(
                   effect.getResource()) &&
               isa<MemoryEffects::Read, MemoryEffects::Write>(
                   effect.getEffect());
      });
      if (!canonical ||
          isa<sim::SimRefLoadOp, sim::SimNetReadOp, sim::SimRefStoreOp,
              sim::SimDriverDriveOp, sim::SimNBAEnqueueOp, sim::SimRefCopyOp,
              sim::SimRefAllocOp, sim::SimDisplayOp>(op) ||
          analysis::mayRunForeignDesignCode(op))
        return;
      sim::SimFuncOp callee;
      if (auto call = dyn_cast<sim::SimCallOp>(op))
        callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      else if (auto call = dyn_cast<sim::SimTaskCallOp>(op))
        callee = symbols.lookup<sim::SimFuncOp>(call.getCallee());
      if (!callee || callee.isExternal()) {
        if (debug && !controlled)
          llvm::errs() << "talos final report proof: opaque memory effect "
                       << op->getName() << '\n';
        controlled = true;
      }
    });
    if (controlled)
      return 0;
    SmallVector<Report> proven;
    unsigned matched = 0;
    for (Summary *summary : summaries) {
      if (!summary->deferredReports)
        continue;
      auto report = match(*summary);
      if (!report)
        continue;
      ++matched;
      if (debug)
        llvm::errs() << "talos final report proof: matched @"
                     << summary->function.getSymName() << '\n';
      if (!prove(*summary, *report))
        continue;
      proven.push_back(*report);
    }
    DenseSet<Operation *> changed;
    for (Report report : proven) {
      changed.insert(report.enqueue->getParentOfType<sim::SimFuncOp>());
      // Only the certified report effects disappear. Other assertions, their
      // captured argument computations, and the original wait/flush remain.
      // Initialized-storage propagation removes an epoch only after no arm
      // remains anywhere (including another report sharing that epoch).
      report.spawn.erase();
      report.arm.erase();
      report.enqueue.erase();
    }
    // The next proof uses every current publication. Refresh modified
    // summaries before constructing its independent invariant snapshot.
    if (!changed.empty()) {
      writers.clear();
      for (Summary *summary : summaries) {
        if (changed.contains(summary->function))
          *summary = std::move(*summarize(summary->function, *state.analysis,
                                          state.waveforms, state.types));
        for (const Write &write : summary->writes)
          writers[write.root].push_back(write.op);
      }
    }
    matchCountFolds = foldNeverZCounts();
    if (debug)
      llvm::errs() << "talos final report proof: matched=" << matched
                   << " folded=" << proven.size() << '\n';
    return proven.size();
  }

  unsigned getMatchCountFolds() const { return matchCountFolds; }

private:
  struct Report {
    sim::SimDeferredEnqueueOp enqueue;
    sim::SimSpawnOp spawn;
    sim::SimRefStoreOp arm;
    Root epoch;
  };
  using View = std::tuple<Root, uint64_t, uint64_t>;

  /// IEEE 1800-2023 6.8, 7.2.2: variables normally start with 0 or X, but
  /// member initializers can contain Z. Check the actual defaults and EVERY
  /// publication to prove an inductive invariant, including cycles and partial
  /// holds. This is an all-time invariant, not a reset assumption.
  unsigned foldNeverZCounts() {
    if (unknownWrites[false])
      return 0;
    DenseSet<uint64_t> rootScopes, topScopes, externalInputs;
    for (auto scope : design.getOps<sim::SimScopeDeclOp>())
      if (!scope.getParentAttr())
        rootScopes.insert(scope.getId());
    topScopes = rootScopes;
    for (auto scope : design.getOps<sim::SimScopeDeclOp>())
      if (auto parent = scope.getParentAttr();
          parent && rootScopes.contains(parent.getValue().getZExtValue()))
        topScopes.insert(scope.getId());
    for (auto port : design.getOps<sim::SimPortDeclOp>())
      if (!port.getSourceIsNet() && topScopes.contains(port.getScopeId()) &&
          port.getDirection() != sim::PortDirection::Output)
        externalInputs.insert(port.getSourceId());

    DenseMap<Type, bool> defaults;
    auto defaultNeverZ = [&](Type type) {
      auto [it, inserted] = defaults.try_emplace(type, false);
      if (inserted) {
        if (!analysis::hasExplicitDefault(type))
          it->second = true;
        else {
          auto planes = analysis::getDefaultStoragePlanes(type);
          it->second = (planes.value & planes.unknown).isZero();
        }
      }
      return it->second;
    };
    std::map<Root, bool> neverZ;
    for (auto storage : design.getOps<sim::SimStorageDeclOp>())
      if (storage.getLifetime() == sim::Lifetime::Design &&
          analysis::isPlainValueType(storage.getType()) &&
          defaultNeverZ(storage.getType()) &&
          (!storage.getObservability() ||
           *storage.getObservability() !=
               schedule::ComputeObservabilityKind::ExternallyWritable) &&
          !externalInputs.contains(storage.getId()))
        neverZ[{false, uint64_t(storage.getId())}] = true;

    using Requirements = SmallVector<Root, 2>;
    DenseMap<Value, std::optional<Requirements>> cache;
    DenseSet<Value> active;
    unsigned work = 0;
    std::function<std::optional<Requirements>(Value)> require;
    auto reference = [&](Value handle) -> std::optional<Requirements> {
      auto function = handle.getParentBlock()->getParentOp();
      while (function && !isa<sim::SimFuncOp>(function))
        function = function->getParentOp();
      if (!function)
        return std::nullopt;
      const auto &all = facts(cast<sim::SimFuncOp>(function));
      auto it = all.find(handle);
      if (it == all.end() || !it->second.descriptor ||
          it->second.resource != schedule::ComputeResourceKind::Storage)
        return std::nullopt;
      Root root{false, *it->second.descriptor};
      // A whole-root invariant covers dynamic selections, provided an invalid
      // selection's default (7.4.5, Table 7-1) also contains no Z initializer.
      // Nets have no seed because their undriven value can be Z (6.6).
      auto ref = dyn_cast<sim::RefType>(handle.getType());
      if (!neverZ.count(root) || !ref ||
          !defaultNeverZ(ref.getElementType()))
        return std::nullopt;
      return Requirements{root};
    };
    require = [&](Value value) -> std::optional<Requirements> {
      Type type = value.getType();
      if (!analysis::isPlainValueType(type))
        return std::nullopt;
      if (!sim::containsFourStateLeaf(type))
        return Requirements{};
      if (auto it = cache.find(value); it != cache.end())
        return it->second;
      if (++work > (1u << 22) || active.size() > 128 ||
          !active.insert(value).second)
        return std::nullopt;
      auto pop = llvm::scope_exit([&] { active.erase(value); });
      Requirements dependencies;
      auto merge = [&](Value input) {
        auto requirements = require(input);
        if (!requirements)
          return false;
        llvm::append_range(dependencies, *requirements);
        llvm::sort(dependencies);
        dependencies.erase(std::unique(dependencies.begin(), dependencies.end()),
                           dependencies.end());
        return dependencies.size() <= 512;
      };
      std::optional<Requirements> result;
      Operation *op = value.getDefiningOp();
      if (auto literal = dyn_cast_or_null<sim::SimLogicConstantOp>(op)) {
        if ((literal.getValue() & literal.getUnknown()).isZero())
          result = Requirements{};
      } else if (isa_and_nonnull<sim::SimLogicFromBitsOp, sim::SimLogicBinaryOp,
                                 sim::SimLogicPowerOp, sim::SimLogicLogicalOp,
                                 sim::SimLogicReductionOp,
                                 sim::SimLogicCompareOp,
                                 sim::SimArrayCompareOp>(op)) {
        // These operators produce known bits or canonical X, even when an
        // operand contains Z (11.4). They never propagate a Z symbol.
        result = Requirements{};
      } else if (isa_and_nonnull<sim::SimAggregateDefaultOp>(op)) {
        if (defaultNeverZ(type))
          result = Requirements{};
      } else if (auto unary = dyn_cast_or_null<sim::SimLogicUnaryOp>(op);
                 unary && unary.getKind() != sim::UnaryKind::Plus) {
        result = Requirements{};
      } else if (auto load = dyn_cast_or_null<sim::SimRefLoadOp>(op)) {
        result = reference(load.getReference());
      } else if (auto mux = dyn_cast_or_null<sim::SimLogicMuxOp>(op)) {
        if (merge(mux.getTrueValue()) && merge(mux.getFalseValue()))
          result = std::move(dependencies);
      } else if (auto mux = dyn_cast_or_null<sim::SimLogicBitwiseMuxOp>(op)) {
        // Z passes only from an operand; an X/Z condition bit yields X.
        if (merge(mux.getTrueValue()) && merge(mux.getFalseValue()))
          result = std::move(dependencies);
      } else if (auto select = dyn_cast_or_null<arith::SelectOp>(op)) {
        if (merge(select.getTrueValue()) && merge(select.getFalseValue()))
          result = std::move(dependencies);
      } else if (isa_and_nonnull<sim::SimArrayDynExtractOp>(op)) {
        if (defaultNeverZ(type) && llvm::all_of(op->getOperands(), merge))
          result = std::move(dependencies);
      } else if (isa_and_nonnull<
                     sim::SimLogicUnaryOp, sim::SimLogicShiftOp,
                     sim::SimLogicResizeOp, sim::SimLogicConcatOp,
                     sim::SimLogicReplicateOp, sim::SimLogicExtractOp,
                     sim::SimLogicDynExtractOp, sim::SimLogicInsertOp,
                     sim::SimLogicDynInsertOp, sim::SimPackedFlattenOp,
                     sim::SimPackedUnflattenOp, sim::SimAggregateConstructOp,
                     sim::SimAggregateSplatOp, sim::SimAggregateExtractOp,
                     sim::SimAggregateInsertOp, sim::SimArrayDynInsertOp>(op)) {
        if (llvm::all_of(op->getOperands(), merge))
          result = std::move(dependencies);
      } else if (auto argument = dyn_cast<BlockArgument>(value)) {
        Block *block = argument.getOwner();
        bool complete = !block->getPredecessors().empty();
        for (BlockOperand &edge : block->getUses()) {
          auto branch = dyn_cast<BranchOpInterface>(edge.getOwner());
          if (!branch) {
            complete = false;
            break;
          }
          auto operands = branch.getSuccessorOperands(edge.getOperandNumber());
          unsigned index = argument.getArgNumber();
          if (index >= operands.size() || !operands[index] ||
              !merge(operands[index])) {
            complete = false;
            break;
          }
        }
        if (complete)
          result = std::move(dependencies);
      }
      cache[value] = result;
      return result;
    };

    std::map<Root, Requirements> consumers;
    SmallVector<Root> pending;
    for (const auto &[root, valid] : neverZ) {
      bool preserves = true;
      for (Operation *op : writers[root]) {
        std::optional<Requirements> dependencies;
        if (auto store = dyn_cast<sim::SimRefStoreOp>(op))
          dependencies = require(store.getValue());
        else if (auto nba = dyn_cast<sim::SimNBAEnqueueOp>(op))
          dependencies = require(nba.getValue());
        else if (auto copy = dyn_cast<sim::SimRefCopyOp>(op))
          dependencies = reference(copy.getSource());
        if (!dependencies) {
          preserves = false;
          break;
        }
        for (Root dependency : *dependencies)
          consumers[dependency].push_back(root);
      }
      if (!preserves)
        pending.push_back(root);
    }
    // Remove every root depending on an uncertified producer. Cycles whose
    // writes preserve the common 0/X seed remain, by induction on actual
    // publications. Every transient and delayed NBA payload was included.
    while (!pending.empty()) {
      Root root = pending.pop_back_val();
      if (!neverZ[root])
        continue;
      neverZ[root] = false;
      llvm::append_range(pending, consumers[root]);
    }
    auto certified = [&](Value value) {
      auto dependencies = require(value);
      return dependencies &&
             llvm::all_of(*dependencies, [&](Root root) { return neverZ[root]; });
    };
    unsigned folded = 0;
    for (Summary *summary : summaries)
      folded += foldDisjointMatchCounts(summary->function, certified);
    if (native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>())) {
      unsigned roots = llvm::count_if(neverZ, [](const auto &entry) {
        return entry.second;
      });
      llvm::errs() << "talos never-Z proof: storage-roots=" << roots << '/'
                   << neverZ.size() << " disjoint-checks=" << folded << '\n';
    }
    return folded;
  }

  static bool activeWait(Operation *op) {
    std::optional<sim::EventRegion> region;
    if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(op))
      region = wait.getResumeRegion();
    else if (auto wait = dyn_cast<sim::SimSuspendAnyOp>(op))
      region = wait.getResumeRegion();
    else
      return false;
    return !region || *region == sim::EventRegion::Active;
  }

  const analysis::HandleFacts &facts(sim::SimFuncOp function) {
    auto [it, inserted] = handleFacts.try_emplace(function);
    if (inserted)
      it->second = state.analysis->derive(function);
    return it->second;
  }
  std::optional<View> view(Value handle) {
    auto function = handle.getParentBlock()->getParentOp();
    while (function && !isa<sim::SimFuncOp>(function))
      function = function->getParentOp();
    if (!function)
      return std::nullopt;
    uint64_t low = 0, width = 0;
    auto root =
        rootOf(facts(cast<sim::SimFuncOp>(function)), handle, low, width);
    if (!root || !state.permanent.contains(keyOf(*root)))
      return std::nullopt;
    auto type = state.types.find(*root);
    auto span = type == state.types.end() ? std::nullopt
                                          : sim::getPackedWidth(type->second);
    if (!span || low > *span || width > *span - low)
      return std::nullopt;
    return View{*root, low, width};
  }
  static bool constant(Value value, uint64_t expected) {
    APInt actual;
    return matchPattern(value, m_ConstantInt(&actual)) && actual == expected;
  }
  bool readOf(Value value, Root root) {
    auto load = value.getDefiningOp<sim::SimRefLoadOp>();
    auto target = load ? view(load.getReference()) : std::nullopt;
    return target && *target == View{root, 0, 32};
  }
  static bool coversReads(const Summary &summary, ArrayRef<SourceRead> reads) {
    for (const SourceRead &read : reads) {
      SmallVector<Interval> rest{{read.low, read.low + read.width}};
      for (const Wait &wait : summary.waits)
        if (wait.root == read.root && !wait.dynamic &&
            sim::isChangeWait(wait.edge))
          subtract(rest, {wait.low, wait.low + wait.width});
      if (!rest.empty())
        return false;
    }
    return true;
  }

  /// Match the lowered odd/even queue epoch, not a general user state write.
  /// Its only writers must be this report's arm and its source resumption.
  bool flushes(Summary &summary, Operation *suspension, Report report) {
    auto function = summary.function;
    auto arm = report.arm.getValue().getDefiningOp<arith::OrIOp>();
    if (!arm || arm->getBlock() != report.enqueue->getBlock() ||
        !((readOf(arm.getLhs(), report.epoch) && constant(arm.getRhs(), 1)) ||
          (readOf(arm.getRhs(), report.epoch) && constant(arm.getLhs(), 1))))
      return false;
    Value armedFrom = constant(arm.getRhs(), 1) ? arm.getLhs() : arm.getRhs();
    auto armLoad = armedFrom.getDefiningOp<sim::SimRefLoadOp>();
    if (!armLoad || armLoad->getBlock() != report.enqueue->getBlock() ||
        !report.enqueue->isBeforeInBlock(armLoad) ||
        !armLoad.getResult().hasOneUse() ||
        llvm::any_of(arm.getResult().getUsers(), [&](Operation *user) {
          return user != report.arm && user != report.spawn;
        }))
      return false;
    Block *resume = suspension->getSuccessor(0);
    auto branch = dyn_cast<cf::CondBranchOp>(resume->getTerminator());
    if (!branch || resume->getNumArguments())
      return false;
    auto condition = branch.getCondition().getDefiningOp<arith::CmpIOp>();
    if (!condition || condition->getBlock() != resume ||
        !condition.getResult().hasOneUse() ||
        condition.getPredicate() != arith::CmpIPredicate::ne ||
        !constant(condition.getRhs(), 0))
      return false;
    auto bit = condition.getLhs().getDefiningOp<arith::AndIOp>();
    if (!bit || bit->getBlock() != resume || !bit.getResult().hasOneUse() ||
        !constant(bit.getRhs(), 1) || !readOf(bit.getLhs(), report.epoch))
      return false;
    auto flushLoad = bit.getLhs().getDefiningOp<sim::SimRefLoadOp>();
    if (!flushLoad || flushLoad->getBlock() != resume)
      return false;
    Block *bump = branch.getTrueDest(), *body = branch.getFalseDest();
    auto next = dyn_cast<cf::BranchOp>(bump->getTerminator());
    if (!next || next.getDest() != body || bump->getNumArguments() ||
        !branch.getTrueDestOperands().empty() ||
        !branch.getFalseDestOperands().empty() ||
        !next.getDestOperands().empty())
      return false;
    Operation *flush = nullptr;
    for (Operation *writer : writers[report.epoch]) {
      if (writer == report.arm)
        continue;
      auto store = dyn_cast<sim::SimRefStoreOp>(writer);
      auto sum = store ? store.getValue().getDefiningOp<arith::AddIOp>()
                       : arith::AddIOp();
      if (flush || !store || store->getBlock() != bump || !sum ||
          sum->getBlock() != bump || !sum.getResult().hasOneUse() ||
          sum.getLhs() != bit.getLhs() || !constant(sum.getRhs(), 1) ||
          llvm::any_of(flushLoad.getResult().getUsers(), [&](Operation *user) {
            return user != bit && user != sum;
          }))
        return false;
      flush = writer;
    }
    if (!flush)
      return false;
    DominanceInfo dominance(function);
    for (const Access &read : summary.reads) {
      if (read.root == report.epoch) {
        if (read.op != flushLoad && read.op != armLoad)
          return false;
      } else if (!dominance.dominates(body, read.op->getBlock())) {
        // A watched root does not refresh an SSA snapshot loaded before the
        // original wait. Predicate and argument loads must belong to the
        // current activation, not its function-entry frame.
        return false;
      }
    }
    return dominance.dominates(body, suspension->getBlock()) &&
           dominance.dominates(body, report.enqueue->getBlock());
  }

  bool callback(Report report) {
    SymbolTable symbols(design);
    auto function = symbols.lookup<sim::SimFuncOp>(report.spawn.getCallee());
    if (!function || function.isExternal() || !function.isPrivate() ||
        function.getHomeRegion() != sim::EventRegion::Postponed ||
        function.getEntryKind() != sim::EntryKind::Fork ||
        state.usersOf.lookup(function.getSymName()).size() != 1)
      return false;
    auto args = report.spawn.getOperands();
    auto ticket = llvm::find(args, report.enqueue.getResult());
    auto epoch = llvm::find(args, report.arm.getValue());
    if (ticket == args.end() || epoch == args.end() ||
        function.getNumArguments() != args.size())
      return false;
    Value ticketArg = function.getArgument(ticket - args.begin());
    Value epochArg = function.getArgument(epoch - args.begin());
    Block &entry = function.getBody().front();
    auto gate = dyn_cast<cf::CondBranchOp>(entry.getTerminator());
    if (!gate || gate.getFalseDest()->getOperations().size() != 1 ||
        !isa<sim::SimReturnOp>(gate.getFalseDest()->front()))
      return false;
    bool mature = false, equalEpoch = false;
    SmallVector<Value> terms{gate.getCondition()};
    for (unsigned visits = 0; !terms.empty(); ++visits) {
      if (visits > 8)
        return false;
      Value term = terms.pop_back_val();
      if (auto both = term.getDefiningOp<arith::AndIOp>()) {
        terms.push_back(both.getLhs());
        terms.push_back(both.getRhs());
      } else if (auto check = term.getDefiningOp<sim::SimDeferredMatureOp>()) {
        mature |= check.getTicket() == ticketArg;
      } else if (auto check = term.getDefiningOp<arith::CmpIOp>()) {
        equalEpoch |= check.getPredicate() == arith::CmpIPredicate::eq &&
                      ((check.getLhs() == epochArg &&
                        readOf(check.getRhs(), report.epoch)) ||
                       (check.getRhs() == epochArg &&
                        readOf(check.getLhs(), report.epoch)));
      } else
        return false;
    }
    unsigned maturities = 0;
    for (Operation &op : entry.without_terminator()) {
      if (auto check = dyn_cast<sim::SimDeferredMatureOp>(op)) {
        // Even a canceled callback executes its entry. It must not consume
        // another report's ticket or perform any other queue operation.
        if (++maturities != 1 || check.getTicket() != ticketArg)
          return false;
      } else if (auto load = dyn_cast<sim::SimRefLoadOp>(op)) {
        if (!readOf(load.getResult(), report.epoch))
          return false;
      } else if (!isViewOp(&op) &&
                 !isa<arith::ConstantOp, arith::CmpIOp, arith::AndIOp,
                      sim::SimBytesConstantOp>(op)) {
        return false;
      }
    }
    // No other process may observe the private queue epoch we disarm.
    for (Summary *summary : summaries) {
      if (summary->function == function ||
          summary->function ==
              report.enqueue->getParentOfType<sim::SimFuncOp>())
        continue;
      for (const Access &read : summary->reads)
        if (read.root == report.epoch)
          return false;
      for (const Access &read : summary->uses)
        if (read.root == report.epoch)
          return false;
      for (const Wait &wait : summary->waits)
        if (wait.root == report.epoch)
          return false;
      for (const DisplayItem &display : summary->displays)
        if (display.root == report.epoch)
          return false;
      for (const Access &display : summary->displayReferences)
        if (display.root == report.epoch)
          return false;
      if (llvm::is_contained(summary->captured, report.epoch))
        return false;
    }
    return mature && equalEpoch;
  }

  std::optional<Report> match(Summary &summary) {
    auto function = summary.function;
    auto reject = [&](StringRef reason) -> std::optional<Report> {
      if (native::has<native::DebugTiming>(
              design->getParentOfType<ModuleOp>()))
        llvm::errs() << "talos final report proof: not matched @"
                     << function.getSymName() << ": " << reason << '\n';
      return std::nullopt;
    };
    if (!function.isPrivate() || function.isExternal() || summary.timing ||
        state.nonActive.contains(function) ||
        function.getEntryKind() != sim::EntryKind::AlwaysComb ||
        function.getHomeRegion() != sim::EventRegion::Active ||
        summary.otherSuspension || unknownReads[false])
      return reject("owner, suspension or alias boundary");
    auto users = state.usersOf.lookup(function.getSymName());
    if (users.size() != 1 || !state.startupSpawns.contains(users.front()) ||
        !getSpawnOf(users.front(), function.getSymName()))
      return reject("not a single unconditional startup process");
    Report report;
    Operation *suspension = nullptr;
    bool bad = false;
    function.walk([&](Operation *op) {
      if (op == function)
        return;
      if (auto enqueue = dyn_cast<sim::SimDeferredEnqueueOp>(op)) {
        bad |= bool(report.enqueue);
        report.enqueue = enqueue;
      } else if (auto spawn = dyn_cast<sim::SimSpawnOp>(op)) {
        bad |= bool(report.spawn) || !spawn.getResult().use_empty();
        report.spawn = spawn;
      } else if (sim::isSuspensionOp(op)) {
        bad |= suspension ||
               !isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp>(op);
        suspension = op;
      } else if (!isa<sim::SimRefStoreOp, sim::SimRefLoadOp, sim::SimNetReadOp,
                      cf::BranchOp, cf::CondBranchOp>(op) &&
                 !isViewOp(op) &&
                 (isa<sim::SimCallOp>(op) || op->getNumRegions() ||
                  !isMemoryEffectFree(op))) {
        bad = true;
      }
    });
    if (bad || !report.enqueue || !report.spawn || !suspension ||
        report.enqueue->getBlock() != report.spawn->getBlock() ||
        !report.enqueue.getResult().hasOneUse() ||
        *report.enqueue.getResult().getUsers().begin() != report.spawn)
      return reject("activation effects or report shape");
    auto epoch = sim::get<sim::metadata::DeferredEpochStorage>(report.enqueue);
    if (!epoch)
      return reject("missing epoch identity");
    report.epoch = Root{false, epoch.getValue().getZExtValue()};
    if (state.observed.contains(keyOf(report.epoch)) || unknownWrites[false] ||
        writers[report.epoch].size() != 2)
      return reject("epoch ownership or observation");
    for (const Write &write : summary.writes) {
      if (write.root != report.epoch || write.dynamic || write.low ||
          write.width != 32 || !write.plain)
        return reject("non-epoch publication");
      if (write.op->getBlock() == report.enqueue->getBlock()) {
        if (report.arm)
          return reject("multiple epoch arms");
        report.arm = dyn_cast<sim::SimRefStoreOp>(write.op);
      }
    }
    if (!report.arm || !activeWait(suspension))
      return reject("arm or resumption region");
    if (!flushes(summary, suspension, report))
      return reject("queue flush shape or snapshots");
    if (!callback(report))
      return reject("callback gate or epoch observers");
    for (const Access &use : summary.uses)
      if (use.root == report.epoch)
        return std::nullopt;
    for (const Wait &wait : summary.waits)
      if (wait.root == report.epoch || wait.dynamic ||
          !sim::isChangeWait(wait.edge))
        return std::nullopt;
    for (const Access &read : summary.reads)
      if (read.dynamic || !state.permanent.contains(keyOf(read.root)))
        return std::nullopt;
    analysis::WriteExecutionBounds bounds(
        function, {report.enqueue}, /*unknownCallEffects=*/false,
        analysis::ExecutionWindow::Activation);
    return bounds.executesAtMostOnce(report.enqueue)
               ? std::optional<Report>(report)
               : std::nullopt;
  }

  bool prove(Summary &summary, Report report) {
    bool debug =
        native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>());
    auto reject = [&](StringRef reason) {
      if (debug)
        llvm::errs() << "talos final report proof: retained @"
                     << summary.function.getSymName() << ": " << reason << '\n';
      return false;
    };
    // If-conversion happens only in a disposable proof view. The source
    // assertion still evaluates its original snapshots in its original CFG.
    OwningOpRef<sim::SimFuncOp> monitor =
        cast<sim::SimFuncOp>(summary.function->clone());
    auto forget =
        llvm::scope_exit([&] { handleFacts.erase(monitor->getOperation()); });
    normalizePureExpression(*monitor, state.analysis->derive(*monitor), state,
                            512, /*assertionProof=*/true);
    sim::SimDeferredEnqueueOp enqueue;
    monitor->walk([&](sim::SimDeferredEnqueueOp op) { enqueue = op; });
    Block *fail = enqueue->getBlock();
    if (!fail->hasOneUse())
      return reject("report block has multiple predecessors");
    auto branch = dyn_cast<cf::CondBranchOp>(*fail->getUsers().begin());
    auto merge = dyn_cast<cf::BranchOp>(fail->getTerminator());
    if (!branch || !merge || branch.getFalseDest() != fail ||
        branch.getTrueDest() != merge.getDest())
      return reject("report guard shape");
    // Build a separate pure bit DAG. Each cutpoint is one arbitrary canonical
    // two-state root; repeated reads share it, while distinct roots do not.
    Block scratch;
    OpBuilder builder(design.getContext());
    builder.setInsertionPointToEnd(&scratch);
    std::map<Root, Value> roots;
    DenseMap<Value, Value> values;
    DenseSet<Operation *> active;
    SmallVector<SourceRead> directReads;
    unsigned work = 0;
    std::function<Value(Value)> expand;
    std::function<Value(Root)> rootValue;
    auto extract = [&](Value value, uint64_t low, uint64_t width,
                       Type target) -> Value {
      if (!value)
        return {};
      Location loc = report.enqueue.getLoc();
      if (low) {
        Value shift = arith::ConstantOp::create(
            builder, loc, value.getType(),
            builder.getIntegerAttr(value.getType(), low));
        value = arith::ShRUIOp::create(builder, loc, value, shift);
      }
      Type bits = builder.getIntegerType(width);
      if (value.getType() != bits)
        value = arith::TruncIOp::create(builder, loc, bits, value);
      if (target != bits)
        value = sim::SimPackedUnflattenOp::create(builder, loc, target, value);
      return value;
    };
    rootValue = [&](Root root) -> Value {
      if (auto it = roots.find(root); it != roots.end())
        return it->second;
      auto type = state.types.find(root);
      if (type == state.types.end())
        return {};
      auto width = sim::getTwoStateEvaluationWidth(type->second);
      if (!width || *width > 64 || ++work > 512)
        return {};
      Value result;
      if (auto it = equations.find(root); it != equations.end()) {
        const Copy &copy = *it->second;
        if (!active.insert(copy.write).second)
          return {};
        result = expand(copyValue(copy.write));
        active.erase(copy.write);
        if (result && !isa<IntegerType>(result.getType()))
          result = sim::SimPackedFlattenOp::create(
              builder, report.enqueue.getLoc(), builder.getIntegerType(*width),
              result);
      } else {
        result = scratch.addArgument(builder.getIntegerType(*width),
                                     report.enqueue.getLoc());
      }
      roots[root] = result;
      return result;
    };
    expand = [&](Value source) -> Value {
      if (auto it = values.find(source); it != values.end())
        return it->second;
      if (++work > 512 || !sim::getTwoStateEvaluationWidth(source.getType()))
        return {};
      Operation *op = source.getDefiningOp();
      if (!op)
        return {};
      if (isa<sim::SimRefLoadOp, sim::SimNetReadOp>(op)) {
        auto target = view(op->getOperand(0));
        if (!target)
          return {};
        auto [root, low, width] = *target;
        if (op->getParentOfType<sim::SimFuncOp>() == *monitor)
          directReads.push_back({op, root, low, width});
        Value value = extract(rootValue(root), low, width, source.getType());
        values[source] = value;
        return value;
      }
      if (op->getNumResults() != 1 || op->getNumRegions() ||
          !isMemoryEffectFree(op) || !isSpeculatable(op))
        return {};
      IRMapping mapping;
      for (Value operand : op->getOperands()) {
        Value value = expand(operand);
        if (!value)
          return {};
        mapping.map(operand, value);
      }
      Value value = builder.clone(*op, mapping)->getResult(0);
      values[source] = value;
      return value;
    };
    Value condition = expand(branch.getCondition());
    if (!condition)
      return reject("unsupported settled predicate");
    if (!coversReads(summary, directReads))
      return reject("unwatched predicate input");
    auto slice = sim::buildTwoStateSlice({condition}, 16, 512);
    if (failed(slice) ||
        (uint64_t{1} << slice->width) * slice->ops.size() > (uint64_t{1} << 22))
      return reject("predicate domain or work budget");
    sim::TwoStateEvaluator evaluator(*slice);
    for (uint64_t input = 0; input < (uint64_t{1} << slice->width); ++input)
      if (failed(evaluator.run(input)) ||
          !evaluator.get(condition).getBoolValue()) {
        if (debug) {
          llvm::errs() << "talos final report proof: cutpoints";
          for (const auto &[root, value] : roots)
            if (value && isa<BlockArgument>(value))
              llvm::errs() << ' ' << (root.net ? "net" : "storage") << root.id
                           << ':' << value.getType();
          llvm::errs() << '\n';
        }
        return reject("predicate can fail");
      }
    return true;
  }

  sim::SimDesignOp design;
  DesignState &state;
  ArrayRef<Summary *> summaries;
  DenseMap<Operation *, analysis::HandleFacts> handleFacts;
  std::map<Root, SmallVector<Operation *>> writers;
  std::map<Root, const Copy *> equations;
  bool unknownWrites[2] = {}, unknownReads[2] = {};
  unsigned matchCountFolds = 0;
};

class TalosSimForwardCopyProcessesPass
    : public impl::TalosSimForwardCopyProcessesPassBase<
          TalosSimForwardCopyProcessesPass> {
public:
  using Base::Base;

private:
  void runOnOperation() override;
  /// One round: returns the number of eliminated copy processes.
  unsigned round(sim::SimDesignOp design, DesignState &state, bool last);
};

unsigned TalosSimForwardCopyProcessesPass::round(sim::SimDesignOp design,
                                                 DesignState &state,
                                                 bool last) {
  Block &designBlock = design.getBody().front();
  MLIRContext *context = design.getContext();
  // Summaries of functions edited by the previous round, solved in parallel.
  SmallVector<Summary *> all;
  {
    SmallVector<sim::SimFuncOp> missing;
    for (auto function : designBlock.getOps<sim::SimFuncOp>())
      if (!function.isExternal() && !state.summaries.count(function))
        missing.push_back(function);
    SmallVector<std::unique_ptr<Summary>> solved(missing.size());
    parallelFor(context, 0, missing.size(), [&](size_t index) {
      solved[index] = summarize(missing[index], *state.analysis,
                                state.waveforms, state.types);
    });
    for (auto [function, summary] : llvm::zip(missing, solved))
      state.summaries[function] = std::move(summary);
    for (auto function : designBlock.getOps<sim::SimFuncOp>())
      if (!function.isExternal())
        all.push_back(state.summaries[function].get());
  }
  DenseMap<Operation *, Summary *> summaryOf;
  for (Summary *summary : all)
    summaryOf[summary->function] = summary;
  std::map<Root, Type> &types = state.types;
  llvm::StringMap<SmallVector<Operation *, 2>> &usersOf = state.usersOf;
  auto contextOf = [&](Operation *function) {
    return summaryOf.lookup(function)->context;
  };
  std::map<std::string, unsigned> why;
  SmallVector<const Copy *> copies;
  unsigned processes = all.size();
  for (Summary *summary : all) {
    if (!summary->why.empty())
      ++why[summary->why];
    if (summary->copy)
      copies.push_back(&*summary->copy);
  }
  std::map<Root, Sink> sinks;
  for (const Copy *copy : copies) {
    Sink &sink = sinks[copy->sink];
    sink.root = copy->sink;
    auto type = types.find(copy->sink);
    if (type == types.end()) {
      sink.block("undeclared");
      continue;
    }
    sink.type = type->second;
    auto width = sim::getPackedWidth(sink.type);
    if (!width || !sim::getPackedScalarType(sink.type)) {
      sink.block("unpacked");
      continue;
    }
    sink.width = *width;
    if (!copy->sink.net && !state.permanent.contains(keyOf(copy->sink)))
      sink.block("nonpermanent storage");
    if (!copy->sink.net && state.observed.contains(keyOf(copy->sink)))
      sink.block("observable storage");
    if (!copy->sink.net && state.dumpPorts)
      sink.block("waveform dump: extended VCD");
    sink.pieces.push_back({copy->sinkLow, copy->width, copy});
    for (const SourceRead &read : copy->reads) {
      auto source = types.find(read.root);
      Type leaf = source == types.end() ? Type{} : source->second;
      if (leaf && !sim::getPackedScalarType(leaf)) {
        uint64_t low = copy->sourceLow;
        leaf = copy->relocation && !state.waveforms
                   ? sim::getPackedArrayLeaf(leaf, low, copy->width)
                   : Type{};
      }
      if (!leaf || !sim::getPackedScalarType(leaf))
        sink.block("source not packed");
      // Relocations preserve the selected leaf's value domain. Expression
      // copies into storage retain their explicit domain conversions.
      else if ((copy->sink.net || copy->relocation) &&
               isa<sim::LogicType>(sim::getPackedScalarType(sink.type)) !=
                   isa<sim::LogicType>(sim::getPackedScalarType(leaf)))
        sink.block("domain");
    }
  }
  // Coverage and value domains.
  for (auto &[root, sink] : sinks) {
    if (sink.blocked)
      continue;
    llvm::sort(sink.pieces,
               [](const Piece &a, const Piece &b) { return a.low < b.low; });
    uint64_t next = 0;
    for (const Piece &piece : sink.pieces) {
      if (piece.low != next) {
        sink.block("uncovered bits");
        break;
      }
      next = piece.low + piece.width;
    }
    if (next != sink.width)
      sink.block("uncovered bits");
  }
  // IEEE 1800-2023 21.7: a waveform dump may name any sink, and records its
  // value at the end of each time slot (4.4.2.9). A copy of one whole source
  // range holds that range's bits there, so the dumped name reads the source
  // instead (waveform_source, which the design database follows). Any other
  // sink keeps its process.
  if (state.waveforms)
    for (auto &[root, sink] : sinks) {
      if (sink.blocked)
        continue;
      if (state.immediateDump) {
        sink.block("waveform dump: immediate checkpoint");
        continue;
      }
      bool relocations = llvm::all_of(sink.pieces, [](const Piece &piece) {
        return piece.copy->relocation && piece.copy->reads.size() == 1;
      });
      if (!relocations) {
        sink.block(sink.pieces.size() == 1
                       ? "waveform dump: expression"
                       : "waveform dump: expression pieces");
        continue;
      }
      // Coverage above proves these pieces tile the sink from bit zero.
      // When they tile one source range in the same order, the VCD record
      // can describe that entire range with one identifier (21.7.2.3).
      const Copy &first = *sink.pieces.front().copy;
      for (const Piece &piece : llvm::drop_begin(sink.pieces))
        if (!(piece.copy->reads.front().root == first.reads.front().root) ||
            piece.copy->sourceLow < piece.low ||
            piece.copy->sourceLow - piece.low != first.sourceLow) {
          sink.block("waveform dump: relocation pieces");
          break;
        }
    }
  // The net's value must be its drivers' (IEEE 1800-2023 6.6.1): a plain,
  // undelayed wire whose strong drivers partition it, with no collapsed
  // connection, user resolution or pass switch (the shared single-driver
  // topology). Its own observers keep it: VPI, toggle coverage, and extended
  // VCD (21.7.4), whose port view needs the net's own drivers.
  for (sim::SimNetDeclOp decl : state.nets) {
    auto found = sinks.find(Root{true, uint64_t(decl.getId())});
    if (found == sinks.end())
      continue;
    Sink &sink = found->second;
    std::optional<schedule::ComputeObservabilityKind> observed =
        decl.getObservability();
    if (!state.topology->partitionedDriverNets.contains(decl.getId()))
      sink.block("not a plain single-driver wire");
    else if (observed &&
             *observed != schedule::ComputeObservabilityKind::Invisible)
      sink.block("observable net");
    else if (sim::hasTransitionObservers(decl))
      sink.block("toggle coverage");
    else if (state.dumpPorts)
      sink.block("waveform dump: extended VCD");
  }
  // Declarations and operations that name a sink net by id: a driver that is
  // not one of the copies (a gate, a specify path), a port collapse
  // (net.connect.decl), a resolution query. Port and collapsed-net
  // reflections (port.decl, vpi_net_identity.decl) only name the net for VPI,
  // which is off, and for waveform dumps and toggle coverage, which mark the
  // design or the canonical declaration and were checked above.
  auto namedBy = [&](StringRef name, uint64_t id) {
    auto found = sinks.find(Root{true, id});
    if (found != sinks.end())
      found->second.block("named by " + name.str());
  };
  for (auto [name, id] : state.namedNets)
    namedBy(name, id);
  for (Summary *summary : all)
    for (auto [name, id] : summary->namedNets)
      namedBy(name, id);
  for (auto &[root, sink] : sinks)
    if (root.net && state.driverDecls[root.id] != sink.pieces.size())
      sink.block("driver count");
  // Uses of the sinks across the design.
  struct ReadSite {
    Operation *op;
    Root sink;
    uint64_t low, width;
  };
  struct WaitSite {
    Operation *op;
    unsigned operand;
    Root sink;
    uint64_t low, width;
    int32_t edge;
  };
  // $display items that pass a net handle (printed by value unless the
  // format queries strength with %v, which observes the drivers).
  struct DisplaySite {
    Operation *op;
    unsigned operand, flag;
    Root sink;
    uint64_t low, width;
  };
  SmallVector<ReadSite> readSites;
  SmallVector<WaitSite> waitSites;
  SmallVector<DisplaySite> displaySites;
  // Every write of every root: per root, the sites whose activation shape
  // decides whether the root is transient-free.
  struct Writer {
    Operation *op;
    Operation *function;
    uint64_t low, width;
    bool nonblocking;
    bool unknownShape; // a write whose publication shape is not modeled
  };
  DenseMap<uint64_t, SmallVector<Writer, 1>> writersOf;
  // Every operation that observes a root's update events: waits, and the
  // other uses (`iff` conditions, clocking events).
  struct Watcher {
    Operation *function;
    uint64_t low, width;
    bool change; // a plain change wait (9.4.2), not an edge or level
  };
  DenseMap<uint64_t, SmallVector<Watcher, 1>> watchersOf;
  // Readers that wait on an expression sink: they must be quiet.
  SmallVector<std::pair<Summary *, Root>> expressionWaiters;
  auto onlyCalleeReference = [](Operation *user, StringRef name) {
    unsigned references = 0;
    for (NamedAttribute named : analysis::collectAttributes(user))
      named.getValue().walk([&](SymbolRefAttr reference) {
        references += reference.getRootReference().getValue() == name;
      });
    return references == 1;
  };
  DenseMap<std::pair<Operation *, unsigned>, bool> coveredFormals;
  auto coveredAtCalls = [&](sim::SimFuncOp function, unsigned formal) {
    auto key = std::make_pair(function.getOperation(), formal);
    auto found = coveredFormals.find(key);
    if (found != coveredFormals.end())
      return found->second;
    auto users = usersOf.find(function.getSymName());
    bool covered = function.isPrivate() && state.usesKnown &&
                   (function.getEntryKind() == sim::EntryKind::Function ||
                    function.getEntryKind() == sim::EntryKind::Task) &&
                   users != usersOf.end() && !users->second.empty();
    if (covered)
      for (Operation *user : users->second) {
        auto caller = user->getParentOfType<sim::SimFuncOp>();
        if (!caller || !summaryOf.contains(caller)) {
          covered = false;
          break;
        }
        Value actual;
        if (auto call = dyn_cast<sim::SimCallOp>(user)) {
          if (call.getCallee() == function.getSymName() &&
              formal < call.getNumOperands())
            actual = call.getOperand(formal);
        } else if (auto call = dyn_cast<sim::SimTaskCallOp>(user)) {
          if (call.getCallee() == function.getSymName() &&
              formal < call.getArguments().size())
            actual = call.getArguments()[formal];
        }
        covered &= actual && isHandle(actual);
        // The call must account for every reference on this operation:
        // another attribute may expose the helper as more than a callee.
        covered &= onlyCalleeReference(user, function.getSymName());
      }
    coveredFormals[key] = covered;
    return covered;
  };
  // A fork's reference formal is bound at its spawn, and continues to
  // designate that actual for the child's lifetime (1800-2023 6.21, 9.3.2,
  // 13.5.2). A private automatic allocation can outlive its parent without
  // becoming a design variable. Other known actuals pin their entire root.
  using CaptureKey = std::pair<Operation *, unsigned>;
  using CapturedRoots = std::optional<SmallVector<Root, 1>>;
  DenseMap<CaptureKey, CapturedRoots> spawnCaptures;
  DenseMap<Operation *, analysis::HandleFacts> captureFacts;
  auto spawnRoots = [&](sim::SimFuncOp child,
                        unsigned formal) -> const CapturedRoots & {
    auto [entry, inserted] =
        spawnCaptures.try_emplace({child.getOperation(), formal});
    CapturedRoots &result = entry->second;
    if (!inserted || !closedModel || !state.usesKnown || !child.isPrivate() ||
        child.getEntryKind() != sim::EntryKind::Fork)
      return result;
    auto sites = usersOf.find(child.getSymName());
    if (sites == usersOf.end() || sites->second.empty())
      return result;
    SmallVector<Root, 1> roots;
    for (Operation *site : sites->second) {
      auto spawn = getSpawnOf(site, child.getSymName());
      auto parent = site->getParentOfType<sim::SimFuncOp>();
      if (!spawn || !parent || formal >= spawn->getNumOperands() ||
          !onlyCalleeReference(site, child.getSymName()))
        return result;
      auto [facts, fresh] = captureFacts.try_emplace(parent);
      if (fresh)
        facts->second = state.analysis->derive(parent);
      auto found = facts->second.find(spawn->getOperand(formal));
      if (found == facts->second.end())
        return result;
      const auto &actual = found->second;
      if (actual.resource == schedule::ComputeResourceKind::Local)
        continue;
      bool net = actual.resource == schedule::ComputeResourceKind::Net;
      if ((!net && actual.resource != schedule::ComputeResourceKind::Storage) ||
          !actual.descriptor)
        return result;
      Root root{net, *actual.descriptor};
      if (!types.count(root))
        return result;
      if (!llvm::is_contained(roots, root))
        roots.push_back(root);
    }
    result = std::move(roots);
    return result;
  };
  for (Summary *summary : all) {
    Operation *function = summary->function;
    const Copy *asCopy = summary->copy ? &*summary->copy : nullptr;
    for (const UnboundedAccess &access : summary->unbounded) {
      // Direct calls and task calls conservatively read and write every
      // handle actual (forEachWrite). For a closed private helper, those
      // caller summaries already pin all possible formal targets and mark
      // their writers' publication shape unknown. Delegate only formal
      // origins: an opaque factory in the same body still needs fallback.
      if (access.formal && coveredAtCalls(summary->function, *access.formal))
        continue;
      auto pin = [&](Root root, Type type, StringRef reason) {
        auto width = sim::getProvenanceSpan(type);
        if (!width)
          return;
        if (access.write)
          writersOf[keyOf(root)].push_back(
              {access.op, function, 0, *width, access.nonblocking, true});
        else
          watchersOf[keyOf(root)].push_back({function, 0, *width, false});
        auto found = sinks.find(root);
        if (found != sinks.end())
          found->second.block(reason);
      };
      if (access.formal)
        if (const auto &roots = spawnRoots(summary->function, *access.formal)) {
          for (Root root : *roots)
            pin(root, types.at(root), "spawned reference access");
          continue;
        }
      for (auto [root, type] : types)
        if (root.net == access.net)
          pin(root, type, "unknown handle origin");
    }
    if (summary->timing)
      for (Root root : summary->captured) {
        auto found = sinks.find(root);
        if (found != sinks.end())
          found->second.block("timing construct");
      }
    auto hit = [&](const Access &access) -> Sink * {
      auto found = sinks.find(access.root);
      if (found == sinks.end())
        return nullptr;
      // Final procedures execute after termination (9.2.3, 20.2), when no
      // pending Active continuous assignment can run. A Reactive write just
      // before $finish, or a write in the final procedure itself, may leave
      // the materialized sink at its preceding value (4.4.2, 4.9.1). Reading
      // its RHS here would observe a value the assignment never published.
      if (summary->function.getEntryKind() == sim::EntryKind::Final)
        found->second.block("final observer");
      if (access.dynamic)
        found->second.block("dynamic access");
      return &found->second;
    };
    for (const Write &write : summary->writes) {
      writersOf[keyOf(write.root)].push_back({write.op, function, write.low,
                                              write.width, write.nonblocking,
                                              !write.plain});
      if (Sink *s = hit(write))
        if (!asCopy || !(asCopy->sink == s->root))
          s->block("other writer");
    }
    for (const Access &read : summary->reads) {
      if (Sink *s = hit(read)) {
        // Static initialization precedes continuous assignment activations
        // (6.8, 10.3.2); it must read the variable's original default value.
        // Helpers called by the initializer are also pinned by the existing
        // reader-not-spawned proof below.
        if (!s->root.net &&
            summary->function.getEntryKind() == sim::EntryKind::RootInitializer)
          s->block("storage read during initialization");
        ++s->readers;
        if (!summary->context)
          s->block("reader without context");
        readSites.push_back({read.op, s->root, read.low, read.width});
      }
    }
    for (const Wait &wait : summary->waits) {
      watchersOf[keyOf(wait.root)].push_back(
          {function, wait.low, wait.width, sim::isChangeWait(wait.edge)});
      Sink *s = hit(wait);
      if (!s)
        continue;
      if (!summary->context)
        s->block("waiter without context");
      bool expression = llvm::any_of(s->pieces, [](const Piece &piece) {
        return !piece.copy->relocation;
      });
      // A reader moved onto expression operands re-evaluates when the
      // expression keeps its value (9.4.2: such an operand change is no
      // event of the expression): only a combinational process can, an
      // explicit `@(y)` with effects observes y's own changes and so does an
      // edge on an expression.
      if (expression && !summary->combinational)
        s->block("wait on expression");
      else if (expression)
        expressionWaiters.push_back({summary, s->root});
      if (!sim::isChangeWait(wait.edge))
        for (const Piece &piece : s->pieces)
          if (piece.low <= wait.low && wait.low < piece.low + piece.width &&
              !piece.copy->relocation)
            s->block("edge on expression");
      waitSites.push_back(
          {wait.op, wait.operand, s->root, wait.low, wait.width, wait.edge});
    }
    for (const DisplayItem &item : summary->displays)
      if (Sink *s = hit(item)) {
        if (item.strength || !summary->context) {
          s->block("display strength");
          continue;
        }
        displaySites.push_back(
            {item.op, item.operand, item.flag, s->root, item.low, item.width});
      }
    for (const Access &reference : summary->displayReferences)
      if (Sink *s = hit(reference))
        s->block("display reference");
    for (const Access &use : summary->uses) {
      watchersOf[keyOf(use.root)].push_back(
          {function, use.low, use.width, false});
      if (Sink *s = hit(use))
        s->block("use:" + use.op->getName().getStringRef().str());
    }
  }
  // Every copy must actually start. Its spawns must be plain (unused
  // result) and the only uses; an unstarted copy never publishes its RHS.
  for (const Copy *copy : copies) {
    if (!copy->unwatchedReads.empty()) {
      Sink &sink = sinks[copy->sink];
      for (const SourceRead &read : copy->unwatchedReads) {
        if (state.observed.contains(keyOf(read.root)) ||
            (!read.root.net && !state.permanent.contains(keyOf(read.root)))) {
          sink.block("unwatched read");
          break;
        }
        auto writers = writersOf.find(keyOf(read.root));
        if (writers != writersOf.end() &&
            llvm::any_of(writers->second, [&](const Writer &writer) {
              return overlaps(writer.low, writer.width, read.low, read.width);
            })) {
          sink.block("unwatched read");
          break;
        }
      }
    }
    sim::SimFuncOp copyFunction = copy->function;
    const auto users = usersOf.lookup(copyFunction.getSymName());
    bool plain = state.usesKnown && !users.empty();
    for (Operation *user : users) {
      auto spawn = getSpawnOf(user, copyFunction.getSymName());
      plain &= spawn && spawn->getResult(0).use_empty();
      if (!copy->sink.net && !state.startupSpawns.contains(user))
        sinks[copy->sink].block("storage copy not started unconditionally");
    }
    if (!plain)
      sinks[copy->sink].block("spawn use");
  }
  // Expression pieces are cloned per reader: bound the duplication.
  for (auto &[root, sink] : sinks) {
    if (sink.blocked)
      continue;
    unsigned cost = 0;
    for (const Piece &piece : sink.pieces)
      if (!piece.copy->relocation)
        cost += piece.copy->cost + piece.copy->reads.size();
    if (cost && cost * sink.readers > maximumClones)
      sink.block("clone budget");
  }
  // A process is a function every use of which is a spawn passing the
  // context first; anything else (a called function) activates with its
  // caller, an unknown number of times.
  auto isProcess = [&](Operation *function) {
    auto found = state.processOf.find(function);
    if (found != state.processOf.end())
      return found->second;
    auto func = cast<sim::SimFuncOp>(function);
    auto users = usersOf.find(func.getSymName());
    bool ok =
        state.usesKnown && users != usersOf.end() && !users->second.empty();
    if (ok)
      for (Operation *user : users->second)
        ok &= bool(getSpawnOf(user, func.getSymName())) &&
              user->getNumOperands() > 0 &&
              isa<sim::ContextType>(user->getOperand(0).getType());
    state.processOf[function] = ok;
    return ok;
  };
  auto writesOverlap = [&](Operation *function, Root root, uint64_t low,
                           uint64_t width) {
    return llvm::any_of(summaryOf.lookup(function)->writes,
                        [&](const Write &write) {
                          return write.root == root &&
                                 overlaps(write.low, write.width, low, width);
                        });
  };
  // Readers gain captures at their spawns: a function reached otherwise
  // keeps its sinks.
  {
    auto blockIn = [&](Operation *op, Root root) {
      if (!isProcess(op->getParentOfType<sim::SimFuncOp>()))
        sinks[root].block("reader not spawned");
    };
    for (const ReadSite &site : readSites)
      blockIn(site.op, site.sink);
    for (const WaitSite &site : waitSites)
      blockIn(site.op, site.sink);
    for (const DisplaySite &site : displaySites)
      blockIn(site.op, site.sink);
  }
  // A waiter on a sink whose source it writes itself was woken by the copy
  // of its own output. Moved onto the source it would watch its own writes;
  // whether a process may wake itself is the scheduler's business, so the
  // copy stays (IEEE 1800-2023 9.2.2.2.1 b, 9.4.2).
  for (const WaitSite &site : waitSites) {
    Sink &sink = sinks[site.sink];
    if (sink.blocked)
      continue;
    Operation *function = site.op->getParentOfType<sim::SimFuncOp>();
    bool self = false;
    for (const Piece &piece : sink.pieces) {
      uint64_t begin = std::max(site.low, piece.low);
      uint64_t end = std::min(site.low + site.width, piece.low + piece.width);
      if (begin >= end)
        continue;
      const Copy &copy = *piece.copy;
      if (copy.relocation)
        self |=
            writesOverlap(function, copy.reads[0].root,
                          copy.sourceLow + (begin - piece.low), end - begin);
      else
        for (const SourceRead &read : copy.reads)
          self |= writesOverlap(function, read.root, read.low, read.width);
    }
    if (self)
      sink.block("self-sensitive reader");
  }
  // Blocking stores publish within each activation (9.4.1-2). Immediate
  // NBAs issued across #0 or event waits can still commit in one NBA drain
  // (4.4.2.4): only a proven positive delay separates their issue windows.
  auto boundsFor =
      [&](Summary &summary,
          bool nonblocking) -> const analysis::WriteExecutionBounds & {
    auto &bounds = nonblocking ? summary.nbaBounds : summary.bounds;
    if (!bounds) {
      SmallVector<Operation *> tracked;
      for (const Write &write : summary.writes)
        tracked.push_back(write.op);
      bounds = std::make_unique<analysis::WriteExecutionBounds>(
          summary.function, tracked, /*unknownCallEffects=*/false,
          nonblocking ? analysis::ExecutionWindow::PositiveDelay
                      : analysis::ExecutionWindow::Activation);
    }
    return *bounds;
  };
  auto onceInWindow = [&](Summary &summary, Operation *a, Operation *b,
                          bool nonblocking) {
    const analysis::WriteExecutionBounds &bounds =
        boundsFor(summary, nonblocking);
    if (a == b)
      return bounds.executesAtMostOnce(a);
    return bounds.mutuallyExclusive(a, b);
  };
  // A copy can filter intermediate stores before its Active evaluation,
  // whereas a waiter moved onto the source observes every update event
  // (IEEE 1800-2023 4.3, 9.4.2). Both
  // agree when every writer stores each bit at most once within the
  // applicable publication window: no transient (default, then override)
  // value is published. Delayed or opaque writes have no such certificate.
  std::map<Root, bool> transientFreeOf;
  auto transientFree = [&](Root root) {
    auto found = transientFreeOf.find(root);
    if (found != transientFreeOf.end())
      return found->second;
    bool &result = transientFreeOf[root];
    result = true;
    auto writers = writersOf.find(keyOf(root));
    if (writers == writersOf.end())
      return result;
    bool blocking = false, nonblocking = false;
    for (const Writer &writer : writers->second) {
      (writer.nonblocking ? nonblocking : blocking) = true;
      if (writer.unknownShape || !isProcess(writer.function) ||
          !onceInWindow(*summaryOf.lookup(writer.function), writer.op,
                        writer.op, writer.nonblocking))
        result = false;
    }
    if (blocking && nonblocking)
      result = false;
    for (size_t i = 0; result && i < writers->second.size(); ++i) {
      const Writer &a = writers->second[i];
      for (size_t j = i + 1; result && j < writers->second.size(); ++j) {
        const Writer &b = writers->second[j];
        if (a.op == b.op || !overlaps(a.low, a.width, b.low, b.width))
          continue;
        // Two processes' nonblocking writes of one bit commit in the same
        // NBA region and may round-trip before any Active process runs.
        if (b.function != a.function)
          result = !(a.nonblocking && b.nonblocking);
        else
          result = onceInWindow(*summaryOf.lookup(a.function), a.op, b.op,
                                a.nonblocking);
      }
    }
    return result;
  };
  // A process stores each bit at most once per activation.
  auto storesOnce = [&](Summary &summary) {
    if (summary.storesOnce)
      return *summary.storesOnce;
    ArrayRef<Write> writes = summary.writes;
    bool once = true;
    for (size_t i = 0; once && i < writes.size(); ++i) {
      once =
          writes[i].plain && onceInWindow(summary, writes[i].op, writes[i].op,
                                          /*nonblocking=*/false);
      for (size_t j = i + 1; once && j < writes.size(); ++j)
        if (writes[i].op != writes[j].op && writes[i].root == writes[j].root &&
            overlaps(writes[i].low, writes[i].width, writes[j].low,
                     writes[j].width))
          once = onceInWindow(summary, writes[i].op, writes[j].op,
                              /*nonblocking=*/false);
    }
    summary.storesOnce = once;
    return once;
  };
  // A combinational process whose activation is a function of the inputs
  // it waits on: every bit it reads is either watched by its own change
  // waits (an always_comb waits on all it reads but its own outputs,
  // 9.2.2.2.1; a continuous assignment on its operands, 10.3.2) or a
  // variable bit it stored earlier on every path of the same activation (a
  // blocking assignment updates before the next statement, 10.4.1; a
  // nonblocking or net update arrives later, 4.9.1, 4.9.4, so those bits
  // must not be read at all). Woken again with unchanged inputs, it then
  // computes the values its previous activation stored. Function-local, so
  // it carries over with the summary.
  auto evaluatesOnInputs = [&](Summary &summary) {
    if (summary.evaluatesOnInputs)
      return *summary.evaluatesOnInputs;
    bool ok = summary.combinational && !summary.unknown &&
              !summary.otherSuspension && summary.uses.empty() &&
              summary.displays.empty() && summary.displayReferences.empty() &&
              llvm::all_of(summary.waits, [](const Wait &wait) {
                return sim::isChangeWait(wait.edge);
              });
    std::unique_ptr<analysis::MustDefinitionAnalysis> must;
    auto definition = [](const Write &write) {
      return isa<sim::SimRefStoreOp>(write.op) && write.plain &&
             !write.dynamic && !write.root.net;
    };
    for (const Access &read : summary.reads) {
      if (!ok)
        break;
      SmallVector<Interval> own;
      for (const Write &write : summary.writes)
        if (write.root == read.root &&
            overlaps(write.low, write.width, read.low, read.width))
          own.push_back(
              {std::max(write.low, read.low),
               std::min(write.low + write.width, read.low + read.width)});
      SmallVector<Interval> ownCovered = own;
      if (!own.empty()) {
        if (read.root.net) {
          ok = false;
          break;
        }
        if (!must) {
          SmallVector<Operation *> definitions;
          for (const Write &write : summary.writes)
            if (definition(write))
              definitions.push_back(write.op);
          must = std::make_unique<analysis::MustDefinitionAnalysis>(
              summary.function, definitions,
              [](Operation *op) { return sim::isSuspensionOp(op); });
        }
        for (const Write &write : summary.writes)
          if (definition(write) && write.root == read.root &&
              must->containsBefore(write.op, read.op))
            subtract(own, {write.low, write.low + write.width});
        ok = own.empty();
      }
      auto consumed =
          collectConsumedBitRanges(read.op->getResult(0), read.low, read.width);
      for (const ConsumedBitRange &use : consumed) {
        SmallVector<Interval> subRest{{use.low, use.low + use.width}};
        for (Interval interval : ownCovered)
          subtract(subRest, interval);
        for (const Wait &wait : summary.waits)
          if (wait.root == read.root &&
              (wait.edge == int32_t(sim::EdgeKind::Change) || use.twoStateOnly))
            subtract(subRest, {wait.low, wait.low + wait.width});
        ok &= subRest.empty();
      }
    }
    summary.evaluatesOnInputs = ok;
    return ok;
  };
  // A quiet process may run again at any time without a visible effect: it
  // evaluates on its inputs, nothing else writes its bits (always_comb
  // outputs are exclusive, 9.2.2.2; so are a continuous assignment's, 6.5),
  // so it stores the values they already hold, which is no update event
  // (4.3). Storing a bit twice still publishes a transient (`o = 0; if (y)
  // o = 1;` makes o 1 -> 0 -> 1), which its own waiters then must ignore.
  // Least fixed point: a cycle of such processes may never settle once each
  // wakes the next, so it is not quiet.
  enum class Visit : uint8_t { Active, Quiet, Loud };
  DenseMap<Operation *, Visit> quietOf, transparentOf;
  std::function<bool(Summary &)> quiet;
  std::function<bool(Root, uint64_t, uint64_t)> transientsInvisible;
  quiet = [&](Summary &summary) {
    auto [found, inserted] =
        quietOf.try_emplace(summary.function, Visit::Active);
    if (!inserted)
      return found->second == Visit::Quiet;
    bool result = evaluatesOnInputs(summary);
    for (const Write &write : summary.writes)
      for (const Writer &writer : writersOf.lookup(keyOf(write.root)))
        result &= writer.function == summary.function.getOperation() ||
                  !overlaps(writer.low, writer.width, write.low, write.width);
    if (result && !storesOnce(summary))
      for (const Write &write : summary.writes)
        result =
            result && transientsInvisible(write.root, write.low, write.width);
    quietOf[summary.function] = result ? Visit::Quiet : Visit::Loud;
    return result;
  };
  // A transient of these bits wakes their change waiters (4.3, 9.4.2), each
  // of which must be quiet. Activations may run atomically (4.7), so a
  // reader waiting on another signal cannot sample an extra activation's
  // intermediate stores. Nothing else may watch them: an edge, a level
  // wait (9.4.3) or an `iff` condition sees the intermediate value, and so
  // do VPI, toggle coverage and waveform dumps. A copy filters transients
  // only while it exists: once forwarded, its waiters watch these bits, so a
  // copy passes them on to the waiters of its own sink.
  transientsInvisible = [&](Root root, uint64_t low, uint64_t width) {
    // A waveform dump samples each slot's final values (21.7, 4.4.2.9), so
    // it sees no transient within a slot; extended VCD keeps its port view.
    // $dumpall, $dumpon and $dumpoff record current values mid-slot (21.7.1);
    // there a forwarded name may already show its source's new value where
    // its copy would not have run yet, an order 4.7 permits.
    if (state.dumpPorts || state.observed.contains(keyOf(root)))
      return false;
    for (const Watcher &watcher : watchersOf.lookup(keyOf(root))) {
      if (!overlaps(watcher.low, watcher.width, low, width))
        continue;
      if (!watcher.change)
        return false;
      Summary &summary = *summaryOf.lookup(watcher.function);
      if (!summary.copy) {
        if (!quiet(summary))
          return false;
        continue;
      }
      auto [found, inserted] =
          transparentOf.try_emplace(watcher.function, Visit::Active);
      if (inserted) {
        bool passes = transientsInvisible(
            summary.copy->sink, summary.copy->sinkLow, summary.copy->width);
        transparentOf[watcher.function] = passes ? Visit::Quiet : Visit::Loud;
      }
      if (transparentOf[watcher.function] != Visit::Quiet)
        return false;
    }
    return true;
  };
  // Waiters on a sink whose source publishes transients would see them once
  // moved onto the source.
  for (auto &[root, sink] : sinks) {
    if (sink.blocked)
      continue;
    bool free = llvm::all_of(sink.pieces, [&](const Piece &piece) {
      return llvm::all_of(piece.copy->reads, [&](const SourceRead &read) {
        return transientFree(read.root);
      });
    });
    if (!free && !transientsInvisible(root, 0, sink.width))
      sink.block("transient source");
  }
  // A reader moved onto expression operands also wakes when the expression
  // keeps its value; it must be quiet.
  for (auto [summary, root] : expressionWaiters) {
    Sink &sink = sinks[root];
    if (!sink.blocked && !quiet(*summary))
      sink.block("wait on expression");
  }
  // IEEE 1800-2023 4.5: the Reactive region set (program processes, 24.3,
  // and anything they call or spawn) drains before the Active set resumes.
  // A copy made pending by a Reactive writer of its source therefore runs
  // only after every Reactive reader of the net; such a reader must keep
  // the net. Readers in the Active set and writers there are unaffected:
  // Active events may run in any order (4.7) and the Reactive set starts
  // only after every Active copy ran.
  if (!state.nonActive.empty()) {
    auto resumesOutsideActive = [](Operation *wait) {
      std::optional<sim::EventRegion> region;
      if (auto any = dyn_cast<sim::SimSuspendAnyOp>(wait))
        region = any.getResumeRegion();
      else if (auto change = dyn_cast<sim::SimSuspendChangeOp>(wait))
        region = change.getResumeRegion();
      else if (auto edge = dyn_cast<sim::SimSuspendEdgeOp>(wait))
        region = edge.getResumeRegion();
      return region && *region != sim::EventRegion::Active;
    };
    std::set<Root> reactiveReaders;
    auto noteReader = [&](Operation *op, Root sink) {
      if (state.nonActive.contains(op->getParentOfType<sim::SimFuncOp>()))
        reactiveReaders.insert(sink);
    };
    for (const ReadSite &site : readSites)
      noteReader(site.op, site.sink);
    for (const DisplaySite &site : displaySites)
      noteReader(site.op, site.sink);
    for (const WaitSite &site : waitSites) {
      noteReader(site.op, site.sink);
      if (resumesOutsideActive(site.op))
        reactiveReaders.insert(site.sink);
    }
    for (auto &[root, sink] : sinks) {
      // $finish can end a Reactive or Final writer before the Active copy
      // runs. The final waveform sample must retain the previous sink value.
      if (sink.blocked || (!state.waveforms && !reactiveReaders.count(root)))
        continue;
      for (const Piece &piece : sink.pieces)
        for (const SourceRead &read : piece.copy->reads) {
          auto writers = writersOf.find(keyOf(read.root));
          if (writers != writersOf.end() &&
              llvm::any_of(writers->second, [&](const Writer &writer) {
                return state.nonActive.contains(writer.function);
              }))
            sink.block(state.waveforms ? "waveform dump: non-Active writer"
                                       : "reactive reader");
        }
    }
  }
  // Leaves first: a sink whose source is itself an eligible sink waits for
  // the next round, after that source's readers (this copy) were rewritten.
  std::set<Root> eligible;
  for (auto &[root, sink] : sinks)
    if (!sink.blocked)
      eligible.insert(root);
  std::set<Root> ready;
  for (const Root &root : eligible) {
    bool leaf = true;
    for (const Piece &piece : sinks[root].pieces)
      for (const SourceRead &read : piece.copy->reads)
        leaf &= !eligible.count(read.root);
    if (leaf)
      ready.insert(root);
  }
  if (census ||
      (last && !ready.empty() &&
       native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))) {
    std::map<std::string, unsigned> blockers;
    unsigned readySinks = 0, readyCopies = 0;
    for (auto &[root, sink] : sinks) {
      if (sink.blocked)
        ++blockers[sink.blocker];
      if (ready.count(root)) {
        ++readySinks;
        readyCopies += sink.pieces.size();
      }
    }
    llvm::errs() << "talos forward-copies: processes=" << processes
                 << " copies=" << copies.size() << " sinks=" << sinks.size()
                 << " eligible=" << eligible.size() << " ready=" << readySinks
                 << " ready_copies=" << readyCopies << '\n';
    for (auto &[reason, count] : why)
      llvm::errs() << "talos forward-copies match: count=" << count
                   << " reason=" << reason << '\n';
    for (auto &[reason, count] : blockers)
      llvm::errs() << "talos forward-copies blocked: count=" << count
                   << " reason=" << reason << '\n';
  }
  if (census || ready.empty())
    return 0;

  // Functions this round edits; their summaries are solved again next round.
  DenseSet<Operation *> edited;
  // Rewrite. A source root a function now reads becomes one more capture
  // of that function (the analyses that derive activation inputs, effects
  // and certificates work from captures), bound at every spawn of it.
  DenseMap<std::pair<Operation *, uint64_t>, Value> handles[2];
  auto handleFor = [&](OpBuilder &builder, Location loc, Operation *function,
                       Root root) -> Value {
    auto &cache = handles[root.net][{function, root.id}];
    if (cache)
      return cache;
    auto func = cast<sim::SimFuncOp>(function);
    Block &entry = func.getBody().front();
    Type element = types[root];
    Type handleType = root.net ? Type(sim::NetType::get(context, element))
                               : Type(sim::RefType::get(context, element));
    OpBuilder attrs(context);
    DictionaryAttr captureAttrs = attrs.getDictionaryAttr(
        {attrs.getNamedAttr(sim::metadata::CaptureKind::getNameStr(),
                            attrs.getI32IntegerAttr(
                                root.net ? int32_t(sim::CaptureKind::Net)
                                         : int32_t(sim::CaptureKind::Storage))),
         attrs.getNamedAttr(sim::metadata::DescriptorId::getNameStr(),
                            attrs.getI64IntegerAttr(root.id))});
    // A function type always admits one more input.
    LogicalResult inserted = func.insertArgument(entry.getNumArguments(),
                                                 handleType, captureAttrs, loc);
    assert(succeeded(inserted) && "sim.func rejected a new capture");
    (void)inserted;
    // A spawn's parent keeps its summary: summaries record neither spawns
    // nor the views that bind captures.
    edited.insert(function);
    for (Operation *user : usersOf.lookup(func.getSymName())) {
      auto spawn = getSpawnOf(user, func.getSymName());
      assert(spawn && "rewritten reader must be used by its own spawns");
      OpBuilder spawnBuilder(spawn);
      Value ctx = spawn.getOperands().front();
      Value handle = root.net
                         ? Value(sim::SimContextNetOp::create(
                               spawnBuilder, loc, handleType, ctx, root.id))
                         : Value(sim::SimContextStorageOp::create(
                               spawnBuilder, loc, handleType, ctx, root.id));
      spawn.getOperandsMutable().append(handle);
      if (auto argAttrs = spawn.getArgAttrsAttr()) {
        SmallVector<Attribute> expanded(argAttrs.getValue());
        expanded.push_back(captureAttrs);
        spawn.setArgAttrsAttr(spawnBuilder.getArrayAttr(expanded));
      }
    }
    cache = entry.getArguments().back();
    return cache;
  };
  // A view of `width` bits at `low` of `root`, as a vector of its domain.
  auto viewOf = [&](OpBuilder &builder, Location loc, Operation *function,
                    Root root, uint64_t low, uint64_t width) -> Value {
    // Undeclared or non-packed sources and context-less readers were
    // blocked above.
    assert(types.count(root) && contextOf(function) &&
           "forward-copies: view of an unchecked root");
    Value handle = handleFor(builder, loc, function, root);
    Type element = types[root];
    if (!sim::getPackedScalarType(element)) {
      SmallVector<int64_t> path;
      Type leaf = sim::getPackedArrayLeaf(element, low, width, &path);
      assert(leaf && "forwarded slice must stay within its proven leaf");
      if (root.net) {
        for (int64_t ordinal : path) {
          auto field = sim::getAggregateProvenanceSubelement(element, ordinal);
          element = sim::getAggregateElementType(element, ordinal);
          handle = sim::SimNetExtractOp::create(
              builder, loc, sim::NetType::get(context, element), handle,
              field->first);
        }
      } else {
        handle = sim::SimRefSubelementOp::create(
            builder, loc, sim::RefType::get(context, leaf), handle,
            builder.getDenseI64ArrayAttr(path));
      }
      element = leaf;
    }
    Type scalar = sim::getPackedScalarType(element);
    Type vector = vectorTypeLike(context, scalar, unsigned(width));
    if (low == 0 && *sim::getPackedWidth(element) == width && element == vector)
      return handle;
    if (root.net)
      return sim::SimNetExtractOp::create(
          builder, loc, sim::NetType::get(context, vector), handle, low);
    return sim::SimRefExtractOp::create(
        builder, loc, sim::RefType::get(context, vector), handle, low);
  };
  auto readOf = [&](OpBuilder &builder, Location loc, Value view) -> Value {
    if (auto net = dyn_cast<sim::NetType>(view.getType()))
      return sim::SimNetReadOp::create(builder, loc, net.getElementType(),
                                       view);
    return sim::SimRefLoadOp::create(
        builder, loc, cast<sim::RefType>(view.getType()).getElementType(),
        view);
  };
  auto flatten = [&](OpBuilder &builder, Location loc, Value v) -> Value {
    Type scalar = sim::getPackedScalarType(v.getType());
    assert(scalar && "copy values must be packed");
    if (v.getType() == scalar)
      return v;
    return sim::SimPackedFlattenOp::create(builder, loc, scalar, v);
  };
  // The value of the piece's copy, cloned at the builder (expression) or
  // read through a view (relocation), restricted to [low, low + width) of
  // the piece.
  auto pieceValue = [&](OpBuilder &builder, Location loc, Operation *function,
                        const Piece &piece, uint64_t low,
                        uint64_t width) -> Value {
    const Copy &copy = *piece.copy;
    if (copy.relocation)
      return readOf(builder, loc,
                    viewOf(builder, loc, function, copy.reads[0].root,
                           copy.sourceLow + (low - piece.low), width));
    // Clone the copy's own view, read and expression chain against handles
    // of the same roots, so every value keeps its original type.
    IRMapping mapping;
    sim::SimFuncOp source = copy.function;
    Block &entry = source.getBody().front();
    for (unsigned i = 0; i < entry.getNumArguments(); ++i) {
      auto kind = source.getArgAttrOfType<IntegerAttr>(
          i, sim::metadata::CaptureKind::getNameStr());
      auto descriptor = source.getArgAttrOfType<IntegerAttr>(
          i, sim::metadata::DescriptorId::getNameStr());
      if (kind.getInt() == int32_t(sim::CaptureKind::Context)) {
        mapping.map(entry.getArgument(i), contextOf(function));
      } else if (descriptor &&
                 (kind.getInt() == int32_t(sim::CaptureKind::Storage) ||
                  kind.getInt() == int32_t(sim::CaptureKind::Net))) {
        Root root{kind.getInt() == int32_t(sim::CaptureKind::Net),
                  descriptor.getValue().getZExtValue()};
        if (types.count(root))
          mapping.map(entry.getArgument(i),
                      handleFor(builder, loc, function, root));
      }
    }
    auto touchesDriver = [](Operation &op) {
      for (Value v : op.getOperands())
        if (isa<sim::DriverType>(v.getType()))
          return true;
      for (Value v : op.getResults())
        if (isa<sim::DriverType>(v.getType()))
          return true;
      return false;
    };
    // Constants and other pure definitions may sit in the entry block.
    for (Block *block : {&entry, &source.getBody().back()})
      for (Operation &op : block->without_terminator()) {
        if (&op == copy.write || touchesDriver(op))
          continue;
        builder.clone(op, mapping);
      }
    Value value = mapping.lookup(copyValue(copy.write));
    assert(value && "expression value must be cloned");
    if (low == piece.low && width == piece.width)
      return value;
    value = flatten(builder, loc, value);
    if (isa<sim::LogicType>(value.getType()))
      return sim::SimLogicExtractOp::create(
          builder, loc, sim::LogicType::get(context, unsigned(width)), value,
          low - piece.low);
    Type bits = builder.getIntegerType(unsigned(width));
    if (low != piece.low) {
      Value shift = arith::ConstantOp::create(
          builder, loc, value.getType(),
          builder.getIntegerAttr(value.getType(), low - piece.low));
      value = arith::ShRUIOp::create(builder, loc, value, shift);
    }
    if (value.getType() != bits)
      value = arith::TruncIOp::create(builder, loc, bits, value);
    return value;
  };
  auto sinkValue = [&](OpBuilder &builder, Location loc, Operation *function,
                       const Sink &sink, uint64_t low, uint64_t width,
                       Type target) -> Value {
    SmallVector<Value> parts; // most significant first
    for (const Piece &piece : llvm::reverse(sink.pieces)) {
      uint64_t begin = std::max(low, piece.low);
      uint64_t end = std::min(low + width, piece.low + piece.width);
      if (begin >= end)
        continue;
      parts.push_back(
          pieceValue(builder, loc, function, piece, begin, end - begin));
    }
    Value value;
    if (parts.size() == 1) {
      value = parts.front();
    } else {
      Type scalar = sim::getPackedScalarType(sink.type);
      for (Value &part : parts)
        part = sim::adaptPackedValue(
            builder, loc, part,
            vectorTypeLike(context, scalar,
                           *sim::getPackedWidth(part.getType())));
      if (isa<sim::LogicType>(scalar)) {
        value = sim::SimLogicConcatOp::create(
            builder, loc, sim::LogicType::get(context, unsigned(width)), parts);
      } else {
        // IEEE 1800-2023 6.6.1/11.4.12: disjoint strong contributors
        // partition the packed value, including a two-state packed aggregate.
        // Place each clipped part in the requested view's bit coordinates.
        // Coverage and all event/observer proofs above apply unchanged.
        Type bits = builder.getIntegerType(unsigned(width));
        uint64_t remaining = width;
        for (Value part : parts) {
          unsigned partWidth = cast<IntegerType>(part.getType()).getWidth();
          remaining -= partWidth;
          if (part.getType() != bits)
            part = arith::ExtUIOp::create(builder, loc, bits, part);
          if (remaining) {
            Value shift = arith::ConstantOp::create(
                builder, loc, bits, builder.getIntegerAttr(bits, remaining));
            part = arith::ShLIOp::create(builder, loc, part, shift);
          }
          value =
              value ? arith::OrIOp::create(builder, loc, value, part) : part;
        }
        assert(remaining == 0 && "copy pieces cover the requested view");
      }
    }
    return sim::adaptPackedValue(builder, loc, value, target);
  };
  // The source views a wait on [low, low + width) of the sink must watch.
  auto sourceViews = [&](OpBuilder &builder, Location loc, Operation *function,
                         const Sink &sink, uint64_t low, uint64_t width,
                         SmallVectorImpl<Value> &views) {
    for (const Piece &piece : sink.pieces) {
      uint64_t begin = std::max(low, piece.low);
      uint64_t end = std::min(low + width, piece.low + piece.width);
      if (begin >= end)
        continue;
      const Copy &copy = *piece.copy;
      if (copy.relocation) {
        uint64_t sourceLow = copy.sourceLow + (begin - piece.low);
        views.push_back(viewOf(builder, loc, function, copy.reads[0].root,
                               sourceLow, end - begin));
      } else {
        for (const SourceRead &read : copy.reads)
          views.push_back(
              viewOf(builder, loc, function, read.root, read.low, read.width));
      }
    }
  };
  unsigned eliminated = 0, rewrittenReads = 0, rewrittenWaits = 0;
  for (const ReadSite &site : readSites) {
    if (!ready.count(site.sink))
      continue;
    const Sink &sink = sinks[site.sink];
    OpBuilder builder(site.op);
    Value value = sinkValue(
        builder, site.op->getLoc(), site.op->getParentOfType<sim::SimFuncOp>(),
        sink, site.low, site.width, site.op->getResult(0).getType());
    site.op->getResult(0).replaceAllUsesWith(value);
    edited.insert(site.op->getParentOfType<sim::SimFuncOp>());
    site.op->erase();
    ++rewrittenReads;
  }
  // A net item's packed value operand was already substituted as a read;
  // drop the handle and the net flag so the item prints as a plain value.
  // Sites of one display are removed from the highest operand down.
  llvm::sort(displaySites, [](const DisplaySite &a, const DisplaySite &b) {
    return std::make_pair(a.op, a.operand) > std::make_pair(b.op, b.operand);
  });
  for (const DisplaySite &site : displaySites) {
    if (!ready.count(site.sink))
      continue;
    auto display = cast<sim::SimDisplayOp>(site.op);
    OpBuilder builder(display);
    SmallVector<int32_t> flags(display.getItemFlags());
    flags[site.flag] &= ~int32_t(TALOS_RT_OUTPUT_ITEM_NET);
    display.setItemFlagsAttr(builder.getDenseI32ArrayAttr(flags));
    display->eraseOperand(site.operand);
    edited.insert(display->getParentOfType<sim::SimFuncOp>());
    ++rewrittenReads;
  }
  // Rewrite each wait once: every watched operand that is a ready sink
  // becomes the views of its operands (an edge on a vector is detected on
  // its least significant bit, IEEE 1800-2023 9.4.2: the operand bit that
  // drives bit 0).
  llvm::MapVector<Operation *, SmallVector<const WaitSite *>> waitsByOp;
  for (const WaitSite &site : waitSites)
    if (ready.count(site.sink))
      waitsByOp[site.op].push_back(&site);
  for (auto &[op, sites] : waitsByOp) {
    OpBuilder builder(op);
    Location loc = op->getLoc();
    Operation *function = op->getParentOfType<sim::SimFuncOp>();
    edited.insert(function);
    unsigned watchedCount = 1;
    ArrayRef<int32_t> oldEdges;
    SmallVector<int32_t> edgeStorage;
    if (auto wait = dyn_cast<sim::SimSuspendAnyOp>(op)) {
      oldEdges = wait.getEdges();
      watchedCount = oldEdges.size();
    } else if (auto wait = dyn_cast<sim::SimSuspendEdgeOp>(op)) {
      edgeStorage.push_back(int32_t(wait.getEdge()));
      oldEdges = edgeStorage;
    } else {
      edgeStorage.push_back(int32_t(sim::EdgeKind::Change));
      oldEdges = edgeStorage;
    }
    SmallVector<Value> operands;
    SmallVector<int32_t> edges;
    for (unsigned i = 0; i < watchedCount; ++i) {
      const WaitSite *site = nullptr;
      for (const WaitSite *candidate : sites)
        if (candidate->operand == i)
          site = candidate;
      if (!site) {
        operands.push_back(op->getOperand(i));
        edges.push_back(oldEdges[i]);
        continue;
      }
      const Sink &sink = sinks[site->sink];
      SmallVector<Value> views;
      if (sim::isChangeWait(oldEdges[i]))
        sourceViews(builder, loc, function, sink, site->low, site->width,
                    views);
      else
        sourceViews(builder, loc, function, sink, site->low, 1, views);
      for (Value view : views) {
        operands.push_back(view);
        edges.push_back(oldEdges[i]);
      }
    }
    SmallVector<Value> continuation;
    if (auto wait = dyn_cast<sim::SimSuspendAnyOp>(op))
      llvm::append_range(continuation, wait.getContinuationOperands());
    else if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(op))
      llvm::append_range(continuation, wait.getContinuationOperands());
    else
      llvm::append_range(
          continuation,
          cast<sim::SimSuspendEdgeOp>(op).getContinuationOperands());
    if (operands.size() == 1 && !isa<sim::SimSuspendAnyOp>(op)) {
      op->setOperand(0, operands.front());
    } else {
      llvm::append_range(operands, continuation);
      schedule::ContinuationSiteAttr site;
      sim::EventRegionAttr resume;
      if (auto wait = dyn_cast<sim::SimSuspendAnyOp>(op)) {
        site = wait.getSiteAttr();
        resume = wait.getResumeRegionAttr();
      } else if (auto wait = dyn_cast<sim::SimSuspendChangeOp>(op)) {
        site = wait.getSiteAttr();
        resume = wait.getResumeRegionAttr();
      } else {
        auto edge = cast<sim::SimSuspendEdgeOp>(op);
        site = edge.getSiteAttr();
        resume = edge.getResumeRegionAttr();
      }
      auto any = sim::SimSuspendAnyOp::create(
          builder, loc, operands, edges, site, resume, op->getSuccessor(0));
      // Carry the wait's discardable attributes; its inherent ones (edge,
      // site, resume region) were rebuilt above.
      ArrayRef<StringAttr> inherent = op->getName().getAttributeNames();
      for (NamedAttribute attr : op->getAttrs())
        if (!llvm::is_contained(inherent, attr.getName()))
          any->setAttr(attr.getName(), attr.getValue());
      op->erase();
    }
    ++rewrittenWaits;
  }
  // A dumped sink reads its source from now on (see waveform_source).
  if (state.waveforms) {
    DenseMap<uint64_t, Operation *> declarations;
    for (Operation &op : design.getBody().front())
      if (auto net = dyn_cast<sim::SimNetDeclOp>(op))
        declarations[keyOf(Root{true, uint64_t(net.getId())})] = &op;
      else if (auto storage = dyn_cast<sim::SimStorageDeclOp>(op))
        declarations[keyOf(Root{false, uint64_t(storage.getId())})] = &op;
    for (const Root &root : ready) {
      const Copy *copy = sinks.at(root).pieces.front().copy;
      Operation *declaration = declarations.lookup(keyOf(root));
      assert(declaration && copy->relocation && copy->sinkLow == 0 &&
             "a forwarded dumped sink starts at the first source range");
      const SourceRead &read = copy->reads.front();
      sim::set<sim::metadata::WaveformSource>(
          declaration,
          DenseI64ArrayAttr::get(design.getContext(),
                                 {int64_t(read.root.net), int64_t(read.root.id),
                                  int64_t(copy->sourceLow)}));
    }
  }
  // The copies are dead: erase their spawns and bodies.
  SmallVector<sim::SimFuncOp> dead;
  for (const Copy *copy : copies) {
    if (!ready.count(copy->sink))
      continue;
    sim::SimFuncOp function = copy->function;
    for (Operation *user : usersOf.lookup(function.getSymName())) {
      auto spawn = getSpawnOf(user, function.getSymName());
      assert(spawn && "eliminated copy must be used by its own spawns");
      spawn.erase();
    }
    usersOf.erase(function.getSymName());
    state.processOf.erase(function);
    dead.push_back(function);
    ++eliminated;
  }
  // Summaries of edited functions name erased operations; a dead copy's
  // summary owns its Copy record, so it goes last.
  for (Operation *function : edited)
    state.summaries.erase(function);
  for (sim::SimFuncOp function : dead) {
    state.summaries.erase(function);
    function.erase();
  }
  if (native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))
    llvm::errs() << "talos forward-copies round: eliminated=" << eliminated
                 << " sinks=" << ready.size() << " reads=" << rewrittenReads
                 << " waits=" << rewrittenWaits << '\n';
  numEliminated += eliminated;
  return eliminated;
}

/// Source rewrites must precede frozen scheduling. Plans can embed their
/// source graph even after the top-level graph has been removed. Decline the
/// whole pass, including expression normalization, without invalidating a
/// later native stage's cached analysis on this unchanged path.
static bool hasFrozenSchedule(sim::SimDesignOp design) {
  if (design.getComputeGraphAttr())
    return true;
  AttrTypeWalker walker;
  walker.addWalk([](Attribute attribute) {
    return isa<schedule::ComputeGraphAttr, schedule::ComputeEffectAttr,
               schedule::FragmentABIAttr, schedule::ContinuationSiteAttr,
               schedule::TimingSiteAttr, schedule::NBASiteAttr,
               schedule::EventSiteAttr, native::FrameAttr,
               native::FrameInputsAttr, native::FrameCheckpointAttr>(attribute)
               ? WalkResult::interrupt()
               : WalkResult::advance();
  });
  // Replay checkpoints belong to the module; inspecting its attributes does
  // not require visiting sibling designs or their executable bodies.
  for (Operation *parent = design->getParentOp(); parent;
       parent = parent->getParentOp())
    if (isa<ModuleOp>(parent) &&
        walker.walk(parent->getAttrDictionary()).wasInterrupted())
      return true;
  return design
      .walk([&](Operation *op) {
        if (auto function = dyn_cast<sim::SimFuncOp>(op))
          if (function.getEffectSummaryAttr() || function.getFragmentAbiAttr())
            return WalkResult::interrupt();
        if (schedule::has<schedule::Field::ComputeKernels>(op) ||
            schedule::has<schedule::Field::StaticBodyFusion>(op) ||
            schedule::has<schedule::Field::StaticFusion>(op))
          return WalkResult::interrupt();
        return walker.walk(op->getAttrDictionary());
      })
      .wasInterrupted();
}

void TalosSimForwardCopyProcessesPass::runOnOperation() {
  sim::SimDesignOp design = getOperation();
  if (hasFrozenSchedule(design)) {
    markAllAnalysesPreserved();
    return;
  }
  Block &designBlock = design.getBody().front();
  DesignState state;
  state.analysis = std::make_unique<analysis::HandleDataflowAnalysis>(design);
  for (auto decl : designBlock.getOps<sim::SimNetDeclOp>()) {
    Root root{true, uint64_t(decl.getId())};
    state.types[root] = decl.getType();
    state.nets.push_back(decl);
    if (decl.getLifetime() == sim::Lifetime::Design)
      state.permanent.insert(keyOf(root));
    std::optional<schedule::ComputeObservabilityKind> observed =
        decl.getObservability();
    if ((observed &&
         *observed != schedule::ComputeObservabilityKind::Invisible) ||
        sim::hasTransitionObservers(decl))
      state.observed.insert(keyOf(root));
  }
  for (auto decl : designBlock.getOps<sim::SimStorageDeclOp>()) {
    Root root{false, uint64_t(decl.getId())};
    state.types[root] = decl.getType();
    if (decl.getLifetime() == sim::Lifetime::Design)
      state.permanent.insert(keyOf(root));
    std::optional<schedule::ComputeObservabilityKind> observed =
        decl.getObservability();
    if ((observed &&
         *observed != schedule::ComputeObservabilityKind::Invisible) ||
        sim::hasTransitionObservers(decl))
      state.observed.insert(keyOf(root));
  }
  state.topology = analysis::getIsolatedWireDriverTopology(design);
  auto noteDump = [&](Operation *op) {
    if (isa<sim::SimDumpVarsOp, sim::SimDumpAllOp, sim::SimDumpControlOp,
            sim::SimDumpFlushOp, sim::SimDumpPortsOp,
            sim::SimDumpPortsControlOp>(op))
      state.waveforms = true;
    if (isa<sim::SimDumpPortsOp, sim::SimDumpPortsControlOp>(op))
      state.dumpPorts = true;
    state.immediateDump |= sim::dumpCanObservePendingCopy(op);
  };
  // Function bodies are summarized per round; the rest of the design is
  // fixed.
  design.walk<WalkOrder::PreOrder>([&](Operation *op) {
    if (isa<sim::SimFuncOp>(op))
      return WalkResult::skip();
    noteDump(op);
    if (isa<sim::SimNetDeclOp, sim::SimStorageDeclOp, sim::SimPortDeclOp,
            sim::SimVPINetIdentityDeclOp>(op))
      return WalkResult::advance();
    for (NamedAttribute attr : analysis::collectAttributes(op))
      if (attr.getName().getValue().ends_with("net_id"))
        if (auto id = dyn_cast<IntegerAttr>(attr.getValue())) {
          if (isa<sim::SimDriverDeclOp>(op))
            ++state.driverDecls[id.getValue().getZExtValue()];
          else
            state.namedNets.push_back(
                {op->getName().getStringRef(), id.getValue().getZExtValue()});
        }
    return WalkResult::advance();
  });
  for (auto function : designBlock.getOps<sim::SimFuncOp>())
    if (!function.isExternal())
      function.walk(noteDump);
  // Normalize before indexing symbol users: even a branch can carry a
  // discardable symbol reference, and normalization can erase that branch.
  // Census mode uses the same normalized shapes, then restores the bodies so
  // it remains a read-only inventory. Function signatures and attributes
  // remain unchanged; all inventories of body operations are local below.
  SmallVector<std::pair<sim::SimFuncOp, OwningOpRef<Operation *>>> originals;
  for (auto function : designBlock.getOps<sim::SimFuncOp>()) {
    if (function.isExternal() || function.getBody().getBlocks().size() <= 2 ||
        (function.getEntryKind() != sim::EntryKind::Continuous &&
         function.getEntryKind() != sim::EntryKind::PortInput &&
         function.getEntryKind() != sim::EntryKind::PortOutput))
      continue;
    OwningOpRef<Operation *> original;
    if (census)
      original = function->clone();
    if (normalizePureExpression(function, state.analysis->derive(function),
                                state, maximumClones) &&
        census)
      originals.emplace_back(function, std::move(original));
  }
  indexSymbolUsers(design, state);
  // Variables retain their declaration default until their continuous
  // assignment starts. Only a once-only unconditional startup spawn lets a
  // substituted reader choose that assignment's first Active evaluation.
  // Root initialization may contain loops elsewhere: a block outside every
  // cyclic CFG component executes at most once. This structural proof avoids
  // building a dense per-statement counting lattice for all startup spawns.
  for (auto function : designBlock.getOps<sim::SimFuncOp>()) {
    if (function.isExternal() ||
        function.getEntryKind() != sim::EntryKind::RootInitializer ||
        function
            .walk([](Operation *op) {
              return sim::isSuspensionOp(op) ? WalkResult::interrupt()
                                             : WalkResult::advance();
            })
            .wasInterrupted())
      continue;
    SmallVector<Operation *> spawns, exits;
    function.walk([&](sim::SimSpawnOp spawn) {
      if (spawn->getParentRegion() == &function.getBody())
        spawns.push_back(spawn);
    });
    for (Block &block : function.getBody())
      if (block.getNumSuccessors() == 0)
        exits.push_back(block.getTerminator());
    if (spawns.empty() || exits.empty())
      continue;
    if (llvm::any_of(
            state.usersOf.lookup(function.getSymName()), [](Operation *user) {
              return isa<sim::SimCallOp, sim::SimTaskCallOp, sim::SimSpawnOp>(
                  user);
            }))
      continue;
    DominanceInfo dominance(function);
    DenseSet<Block *> cyclic;
    for (auto component = llvm::scc_begin(&function.getBody().front());
         !component.isAtEnd(); ++component)
      if (component.hasCycle())
        cyclic.insert(component->begin(), component->end());
    for (Operation *spawn : spawns)
      if (!cyclic.contains(spawn->getBlock()) &&
          llvm::all_of(exits, [&](Operation *exit) {
            return dominance.dominates(spawn, exit);
          }))
        state.startupSpawns.insert(spawn);
  }
  // IEEE 1800-2023 4.5: the Reactive region set (program processes, 24.3,
  // and anything they call or spawn).
  {
    llvm::StringMap<Operation *> functions;
    for (auto function : designBlock.getOps<sim::SimFuncOp>())
      functions[function.getSymName()] = function;
    DenseMap<Operation *, SmallVector<Operation *>> calleesOf;
    for (const auto &entry : state.usersOf) {
      Operation *callee = functions.lookup(entry.getKey());
      if (!callee)
        continue;
      for (Operation *user : entry.getValue())
        if (auto caller = user->getParentOfType<sim::SimFuncOp>())
          calleesOf[caller].push_back(callee);
    }
    SmallVector<Operation *> work;
    for (auto function : designBlock.getOps<sim::SimFuncOp>())
      if (!function.isExternal() &&
          (function.getHomeRegion() != sim::EventRegion::Active ||
           (state.waveforms &&
            function.getEntryKind() == sim::EntryKind::Final)))
        work.push_back(function);
    while (!work.empty()) {
      Operation *function = work.pop_back_val();
      if (state.nonActive.insert(function).second)
        llvm::append_range(work, calleesOf.lookup(function));
    }
  }
  for (unsigned r = 0; r < maximumRounds; ++r) {
    if (r)
      indexSymbolUsers(design, state);
    if (!round(design, state, r + 1 == maximumRounds))
      break;
  }
  for (auto &[function, original] : originals)
    function.getBody().takeBody(cast<sim::SimFuncOp>(*original).getBody());
  if (!census && closedModel) {
    indexSymbolUsers(design, state);
    SmallVector<Summary *> summaries;
    for (auto function : designBlock.getOps<sim::SimFuncOp>()) {
      if (function.isExternal())
        continue;
      auto &summary = state.summaries[function];
      if (!summary)
        summary =
            summarize(function, *state.analysis, state.waveforms, state.types);
      summaries.push_back(summary.get());
    }
    FinalReportProof proofs(design, state, summaries);
    unsigned reports = proofs.fold();
    numDisjointChecks += proofs.getMatchCountFolds();
    numFinalReports += reports;
    if (reports &&
        native::has<native::DebugTiming>(design->getParentOfType<ModuleOp>()))
      llvm::errs() << "talos unreachable final reports: " << reports << '\n';
  }
}

} // namespace
} // namespace talos
