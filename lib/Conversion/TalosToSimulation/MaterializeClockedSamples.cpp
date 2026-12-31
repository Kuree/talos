//===- MaterializeClockedSamples.cpp - Deferred clock samplers ------------===//

#include "LowerUnit.h"
#include "UnitLoweringInputs.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/ClockedSample.h"

#include "talos/Conversion/TalosToSimulation.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlow.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/SideEffectInterfaces.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/SmallBitVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <optional>

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_TALOSSIMMATERIALIZECLOCKEDSAMPLESPASS
#include "talos/Conversion/Passes.h.inc"

namespace {

/// A process that publishes the sample of one clocking input: it waits for the
/// clocking event and then stores the sample.
struct SamplePublisher {
  sim::SimFuncOp function;
  Block *publish;
  /// The clocking block, and the clock edge that samples the input.
  std::string event;
};

std::optional<SamplePublisher>
matchSamplePublisher(sim::SimFuncOp function,
                     const llvm::DenseMap<int64_t, StringAttr> &sampleBlocks) {
  if (function.getBody().empty() || function.getNumArguments() == 0)
    return std::nullopt;
  Operation *suspend = nullptr;
  for (Block &block : function.getBody())
    if (isa<sim::SimSuspendEdgeOp, sim::SimSuspendEventOp,
            sim::SimSuspendObserveOp>(block.getTerminator())) {
      if (suspend)
        return std::nullopt;
      suspend = block.getTerminator();
    }
  auto region =
      suspend ? suspend->getAttrOfType<sim::EventRegionAttr>("resume_region")
              : sim::EventRegionAttr{};
  if (!region || region.getValue() != sim::EventRegion::ObservedEnd ||
      suspend->getNumSuccessors() != 1)
    return std::nullopt;
  Block *publish = suspend->getSuccessor(0);
  auto loop = dyn_cast<cf::BranchOp>(publish->getTerminator());
  if (!loop || loop.getDest() != suspend->getBlock() ||
      publish->getNumArguments() != 0)
    return std::nullopt;
  // A sampler that waits for the end of the region stores no sample.
  Value published = function.getArguments().back();
  if (llvm::none_of(publish->getOps<sim::SimRefStoreOp>(),
                    [&](sim::SimRefStoreOp store) {
                      return store.getReference() == published;
                    }))
    return std::nullopt;
  // The block can run in another process only if it computes all it uses.
  Block *entry = &function.getBody().front();
  for (Operation &operation : *publish)
    for (Value operand : operation.getOperands())
      if (operand.getParentBlock() != publish &&
          !(isa<BlockArgument>(operand) && operand.getParentBlock() == entry))
        return std::nullopt;
  DictionaryAttr attrs =
      function.getArgAttrDict(function.getNumArguments() - 1);
  auto descriptor =
      attrs
          ? attrs.getAs<IntegerAttr>(sim::metadata::DescriptorId::getNameStr())
          : IntegerAttr{};
  auto block =
      descriptor ? sampleBlocks.lookup(descriptor.getInt()) : StringAttr{};
  if (!block)
    return std::nullopt;
  std::string event;
  llvm::raw_string_ostream stream(event);
  stream << block.getValue() << '\n';
  if (auto edge = dyn_cast<sim::SimSuspendEdgeOp>(suspend))
    stream << static_cast<uint32_t>(edge.getEdge());
  else
    stream << suspend->getName();
  return SamplePublisher{function, publish, std::move(event)};
}

/// Orders the processes that resume at the end of the Observed region, which
/// run in the order of their creation, after those that update what they read:
/// a #0 sample of an input of another clocking block or the publication of a
/// sample takes the value of this clocking event (IEEE 1800-2023 14.13).
void orderEndSamplers(SmallVectorImpl<sim::SimFuncOp> &samplers,
                      SymbolTable &symbols) {
  auto resumesAtEnd = [](sim::SimFuncOp sampler) {
    return llvm::any_of(sampler.getBody(), [](Block &block) {
      auto region = block.getTerminator()->getAttrOfType<sim::EventRegionAttr>(
          "resume_region");
      return region && region.getValue() == sim::EventRegion::ObservedEnd;
    });
  };
  llvm::DenseMap<int64_t, SmallVector<unsigned, 1>> writers;
  SmallVector<llvm::SetVector<int64_t>> reads(samplers.size());
  for (unsigned index = 0, end = samplers.size(); index != end; ++index) {
    sim::SimFuncOp sampler = samplers[index];
    llvm::SetVector<Operation *> functions;
    functions.insert(sampler);
    for (unsigned next = 0; next != functions.size(); ++next)
      functions[next]->walk([&](Operation *nested) {
        if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(nested))
          writers[update.getId()].push_back(index);
        else if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(nested))
          reads[index].insert(read.getId());
        else if (auto call = dyn_cast<sim::SimCallOp>(nested))
          if (Operation *callee = symbols.lookup(call.getCallee()))
            functions.insert(callee);
      });
  }
  SmallVector<sim::SimFuncOp> ordered;
  llvm::SmallBitVector visited(samplers.size());
  for (auto [index, sampler] : llvm::enumerate(samplers))
    if (!resumesAtEnd(sampler)) {
      visited.set(index);
      ordered.push_back(sampler);
    }
  auto visit = [&](auto &self, unsigned index) -> void {
    if (visited.test(index))
      return;
    visited.set(index);
    for (int64_t site : reads[index])
      for (unsigned writer : writers.lookup(site))
        self(self, writer);
    ordered.push_back(samplers[index]);
  };
  for (unsigned index = 0; index != samplers.size(); ++index)
    visit(visit, index);
  samplers.assign(ordered.begin(), ordered.end());
}

/// The clocking event samples all inputs of a clocking block (IEEE 1800-2023
/// 14.13). Publishes the samples of inputs with the same event in one
/// activation of `leader`: what the change of one of them wakes may cause the
/// next clocking event, which must not replace a sample that another has yet to
/// publish.
void mergeSamplePublisher(SamplePublisher &leader, SamplePublisher &publisher) {
  IRMapping mapping;
  mapping.map(publisher.function.getArgument(0),
              leader.function.getArgument(0));
  for (BlockArgument argument :
       publisher.function.getArguments().drop_front()) {
    if (llvm::none_of(argument.getUsers(), [&](Operation *user) {
          return publisher.publish->findAncestorOpInBlock(*user);
        }))
      continue;
    unsigned index = leader.function.getNumArguments();
    (void)leader.function.insertArgument(
        index, argument.getType(),
        publisher.function.getArgAttrDict(argument.getArgNumber()),
        argument.getLoc());
    mapping.map(argument, leader.function.getArgument(index));
  }
  OpBuilder builder(leader.publish->getTerminator());
  for (Operation &operation : publisher.publish->without_terminator())
    builder.clone(operation, mapping);
  publisher.function.erase();
}

struct ProjectionStep {
  enum class Kind : uint8_t { RefSubelement, RefExtract, NetExtract };
  Kind kind;
  SmallVector<int64_t, 4> indices;
  int64_t lowBit = 0;
  Type resultType;

  bool operator==(const ProjectionStep &other) const {
    return kind == other.kind && indices == other.indices &&
           lowBit == other.lowBit && resultType == other.resultType;
  }
};

struct SampledWakeSource {
  sim::CaptureKind kind;
  uint64_t descriptor;
  Type rootType;
  DictionaryAttr rootAttrs;
  SmallVector<ProjectionStep, 4> projections;
  Type leafType;
  bool dynamicProjection = false;
};

static bool isCombinationalSampleReader(sim::EntryKind kind) {
  return kind == sim::EntryKind::Continuous ||
         kind == sim::EntryKind::PortInput ||
         kind == sim::EntryKind::PortOutput ||
         kind == sim::EntryKind::AlwaysComb ||
         kind == sim::EntryKind::AlwaysLatch;
}

static std::optional<SampledWakeSource>
resolveSampledReadSource(Value source, OpBuilder &attrBuilder) {
  SmallVector<ProjectionStep, 4> reversed;
  bool dynamicProjection = false;
  while (Operation *def = source.getDefiningOp()) {
    if (auto op = dyn_cast<sim::SimRefSubelementOp>(def)) {
      if (!dynamicProjection)
        reversed.push_back({ProjectionStep::Kind::RefSubelement,
                            SmallVector<int64_t, 4>(op.getIndices()), 0,
                            op.getType()});
      source = op.getInput();
    } else if (auto op = dyn_cast<sim::SimRefExtractOp>(def)) {
      if (!dynamicProjection)
        reversed.push_back({ProjectionStep::Kind::RefExtract,
                            {},
                            static_cast<int64_t>(op.getLowBit()),
                            op.getType()});
      source = op.getInput();
    } else if (auto op = dyn_cast<sim::SimNetExtractOp>(def)) {
      if (!dynamicProjection)
        reversed.push_back({ProjectionStep::Kind::NetExtract,
                            {},
                            static_cast<int64_t>(op.getLowBit()),
                            op.getType()});
      source = op.getInput();
    } else if (auto op = dyn_cast<sim::SimRefDynExtractOp>(def)) {
      dynamicProjection = true;
      reversed.clear();
      source = op.getInput();
    } else if (auto op = dyn_cast<sim::SimRefArrayElementOp>(def)) {
      dynamicProjection = true;
      reversed.clear();
      source = op.getInput();
    } else {
      break;
    }
  }
  auto elementOf = [](Type handleType) -> Type {
    if (auto ref = dyn_cast<sim::RefType>(handleType))
      return ref.getElementType();
    if (auto net = dyn_cast<sim::NetType>(handleType))
      return net.getElementType();
    return {};
  };
  SmallVector<ProjectionStep, 4> projections(reversed.rbegin(),
                                             reversed.rend());
  auto finish = [&](sim::CaptureKind kind, uint64_t descriptor, Type rootType,
                    DictionaryAttr attrs) -> std::optional<SampledWakeSource> {
    Type handleType =
        projections.empty() ? rootType : projections.back().resultType;
    Type leafType = elementOf(handleType);
    if (!leafType)
      return std::nullopt;
    return SampledWakeSource{
        kind,     descriptor,       rootType, attrs, std::move(projections),
        leafType, dynamicProjection};
  };
  if (auto arg = dyn_cast<BlockArgument>(source)) {
    auto owner =
        dyn_cast_or_null<sim::SimFuncOp>(arg.getOwner()->getParentOp());
    if (!owner || arg.getOwner() != &owner.getBody().front())
      return std::nullopt;
    DictionaryAttr attrs = owner.getArgAttrDict(arg.getArgNumber());
    auto kind = attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(
                            attrs.get(sim::metadata::CaptureKind::getNameStr()))
                      : sim::CaptureKindAttr{};
    auto descriptor = attrs ? attrs.getAs<IntegerAttr>(
                                  sim::metadata::DescriptorId::getNameStr())
                            : IntegerAttr{};
    if (!kind || !descriptor ||
        (kind.getValue() != sim::CaptureKind::Storage &&
         kind.getValue() != sim::CaptureKind::Net))
      return std::nullopt;
    return finish(kind.getValue(), descriptor.getValue().getZExtValue(),
                  arg.getType(), attrs);
  }
  if (auto storage = source.getDefiningOp<sim::SimContextStorageOp>()) {
    uint64_t id = storage.getId();
    return finish(sim::CaptureKind::Storage, id, storage.getType(),
                  simlowering::captureMetadata(attrBuilder,
                                               sim::CaptureKind::Storage, id));
  }
  if (auto net = source.getDefiningOp<sim::SimContextNetOp>()) {
    uint64_t id = net.getId();
    return finish(
        sim::CaptureKind::Net, id, net.getType(),
        simlowering::captureMetadata(attrBuilder, sim::CaptureKind::Net, id));
  }
  return std::nullopt;
}

static std::string sampledWakeSourceKey(const SampledWakeSource &src) {
  std::string key;
  llvm::raw_string_ostream os(key);
  os << static_cast<uint32_t>(src.kind) << ":" << src.descriptor;
  if (src.dynamicProjection) {
    os << "|dyn";
    return key;
  }
  for (const ProjectionStep &step : src.projections) {
    os << "|";
    if (step.kind == ProjectionStep::Kind::RefSubelement) {
      os << "s:";
      for (auto [idx, ord] : llvm::enumerate(step.indices)) {
        if (idx)
          os << ",";
        os << ord;
      }
    } else if (step.kind == ProjectionStep::Kind::RefExtract) {
      os << "re:" << step.lowBit << ":" << step.resultType;
    } else {
      os << "ne:" << step.lowBit << ":" << step.resultType;
    }
  }
  return key;
}

static Value replayProjection(OpBuilder &builder, Location loc, Value root,
                              ArrayRef<ProjectionStep> projections) {
  Value current = root;
  for (const ProjectionStep &step : projections) {
    if (step.kind == ProjectionStep::Kind::RefSubelement)
      current = sim::SimRefSubelementOp::create(
          builder, loc, step.resultType, current,
          builder.getDenseI64ArrayAttr(step.indices));
    else if (step.kind == ProjectionStep::Kind::RefExtract)
      current = sim::SimRefExtractOp::create(builder, loc, step.resultType,
                                             current, step.lowBit);
    else
      current = sim::SimNetExtractOp::create(builder, loc, step.resultType,
                                             current, step.lowBit);
  }
  return current;
}

static Type getPublishedStorageType(Type leafType) {
  if (auto real = dyn_cast<FloatType>(leafType))
    return IntegerType::get(leafType.getContext(), real.getWidth());
  if (sim::getPackedWidth(leafType) || isa<sim::StringType>(leafType))
    return leafType;
  return {};
}

static Value toPublishedValue(OpBuilder &builder, Location loc, Value val) {
  if (auto real = dyn_cast<FloatType>(val.getType()))
    return arith::BitcastOp::create(
               builder, loc,
               IntegerType::get(builder.getContext(), real.getWidth()), val)
        .getResult();
  return val;
}

static Value fromPublishedValue(OpBuilder &builder, Location loc, Value val,
                                Type readType) {
  if (val.getType() != readType && isa<FloatType>(readType))
    return arith::BitcastOp::create(builder, loc, readType, val).getResult();
  return val;
}

static Value rerootDynamicSampleHandle(OpBuilder &builder, Location loc,
                                       Value handle, Value newRoot) {
  SmallVector<Operation *, 4> chain;
  Value cur = handle;
  while (Operation *def = cur.getDefiningOp()) {
    if (isa<sim::SimRefSubelementOp, sim::SimRefExtractOp, sim::SimNetExtractOp,
            sim::SimRefDynExtractOp, sim::SimRefArrayElementOp>(def)) {
      chain.push_back(def);
      cur = def->getOperand(0);
    } else {
      break;
    }
  }
  Value result = newRoot;
  for (Operation *step : llvm::reverse(chain)) {
    if (auto op = dyn_cast<sim::SimRefSubelementOp>(step)) {
      result = sim::SimRefSubelementOp::create(builder, loc, op.getType(),
                                               result, op.getIndicesAttr());
    } else if (auto op = dyn_cast<sim::SimRefExtractOp>(step)) {
      result = sim::SimRefExtractOp::create(builder, loc, op.getType(), result,
                                            op.getLowBit());
    } else if (auto op = dyn_cast<sim::SimNetExtractOp>(step)) {
      auto netType = cast<sim::NetType>(op.getType());
      result = sim::SimRefExtractOp::create(
          builder, loc,
          sim::RefType::get(builder.getContext(), netType.getElementType()),
          result, op.getLowBit());
    } else if (auto op = dyn_cast<sim::SimRefDynExtractOp>(step)) {
      result = sim::SimRefDynExtractOp::create(builder, loc, op.getType(),
                                               result, op.getLowBit());
    } else if (auto op = dyn_cast<sim::SimRefArrayElementOp>(step)) {
      result = sim::SimRefArrayElementOp::create(builder, loc, op.getType(),
                                                 result, op.getIndex());
    }
  }
  return result;
}

static void copyDiscardableAttrs(Operation *from, Operation *to) {
  for (NamedAttribute attr : from->getDiscardableAttrs())
    to->setAttr(attr.getName(), attr.getValue());
}

/// Returns the wait that also watches `watchedRef`, which replaces `waitOp`.
static Operation *addWatchToSuspension(Operation *waitOp, Value watchedRef) {
  OpBuilder builder(waitOp);
  Location loc = waitOp->getLoc();
  if (auto change = dyn_cast<sim::SimSuspendChangeOp>(waitOp)) {
    if (change.getWatched() == watchedRef)
      return waitOp;
    SmallVector<Value> values{change.getWatched(), watchedRef};
    llvm::append_range(values, change.getContinuationOperands());
    SmallVector<int32_t> edges{static_cast<int32_t>(sim::EdgeKind::Change),
                               static_cast<int32_t>(sim::EdgeKind::Change)};
    auto replacement = sim::SimSuspendAnyOp::create(
        builder, loc, values, builder.getDenseI32ArrayAttr(edges),
        change.getSiteAttr(), change.getResumeRegionAttr(),
        change.getContinuation());
    copyDiscardableAttrs(change, replacement);
    change.erase();
    return replacement;
  }
  if (auto any = dyn_cast<sim::SimSuspendAnyOp>(waitOp)) {
    if (llvm::is_contained(any.getWatched(), watchedRef))
      return waitOp;
    SmallVector<Value> values(any.getWatched());
    values.push_back(watchedRef);
    llvm::append_range(values, any.getContinuationOperands());
    SmallVector<int32_t> edges(any.getEdges());
    edges.push_back(static_cast<int32_t>(sim::EdgeKind::Change));
    auto replacement = sim::SimSuspendAnyOp::create(
        builder, loc, values, builder.getDenseI32ArrayAttr(edges),
        any.getSiteAttr(), any.getResumeRegionAttr(), any.getContinuation());
    copyDiscardableAttrs(any, replacement);
    any.erase();
    return replacement;
  }
  if (auto forever = dyn_cast<sim::SimSuspendForeverOp>(waitOp)) {
    auto replacement = sim::SimSuspendChangeOp::create(
        builder, loc, watchedRef, forever.getContinuationOperands(),
        forever.getSiteAttr(), forever.getResumeRegionAttr(),
        forever.getContinuation());
    copyDiscardableAttrs(forever, replacement);
    forever.erase();
    return replacement;
  }
  return waitOp;
}

struct ClockedPubKey {
  uint64_t id;
  uint64_t depth;
  uint64_t age;

  bool operator==(const ClockedPubKey &other) const {
    return id == other.id && depth == other.depth && age == other.age;
  }
};

} // namespace
} // namespace talos

namespace llvm {
template <> struct DenseMapInfo<talos::ClockedPubKey> {
  static talos::ClockedPubKey getEmptyKey() {
    return {~uint64_t{0}, ~uint64_t{0}, ~uint64_t{0}};
  }
  static talos::ClockedPubKey getTombstoneKey() {
    return {~uint64_t{0} - 1, ~uint64_t{0} - 1, ~uint64_t{0} - 1};
  }
  static unsigned getHashValue(const talos::ClockedPubKey &k) {
    return llvm::hash_combine(k.id, k.depth, k.age);
  }
  static bool isEqual(const talos::ClockedPubKey &a,
                      const talos::ClockedPubKey &b) {
    return a == b;
  }
};
} // namespace llvm

namespace talos {
namespace {

/// A managed history must keep its handles reachable by the collector.
/// Use ordinary managed storage for each stage. Initialize from the
/// declaration and shift from Preponed values, so even repeated edges in
/// one step advance only once. Readers take the Preponed value of the
/// selected stage (16.5.1, 16.9.3).
static LogicalResult materializeManagedHistories(sim::SimDesignOp design,
                                                 sim::SimFuncOp root) {
  SmallVector<sim::SimClockedSampleUpdateOp> updates;
  SmallVector<sim::SimClockedSampleReadOp> reads;
  design.walk([&](Operation *op) {
    if (auto update = dyn_cast<sim::SimClockedSampleUpdateOp>(op)) {
      if (sim::isManagedHistoryType(update.getCurrent().getType()))
        updates.push_back(update);
    } else if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(op)) {
      if (sim::isManagedHistoryType(read.getResult().getType()))
        reads.push_back(read);
    }
  });
  if (updates.empty() && reads.empty())
    return success();
  if (!root || root.getBody().empty())
    return design.emitError("sample history requires a root initializer");
  OpBuilder decl(&design.getBody().front(), design.getBody().front().begin());
  OpBuilder init(root.getBody().front().getTerminator());
  auto spawns = root.getBody().front().getOps<sim::SimSpawnOp>();
  if (!spawns.empty())
    init.setInsertionPoint(*spawns.begin());
  uint64_t nextID = 0;
  for (auto storage : design.getOps<sim::SimStorageDeclOp>())
    nextID = std::max(nextID, storage.getId() + 1);
  // A chain of gated histories has the declaration default of its
  // innermost input (16.5.1). Resolve it independently of function order.
  llvm::DenseMap<uint64_t, Value> inputs;
  for (auto update : updates)
    inputs[update.getId()] = update.getCurrent();
  llvm::DenseMap<uint64_t, SmallVector<uint64_t>> stages;
  for (auto update : updates) {
    Type type = update.getCurrent().getType();
    auto refType = sim::RefType::get(design.getContext(), type);
    Location loc = update.getLoc();
    Value origin = update.getCurrent();
    for (size_t left = inputs.size(); origin && left; --left) {
      auto previous = origin.getDefiningOp<sim::SimClockedSampleReadOp>();
      if (!previous)
        break;
      origin = inputs.lookup(previous.getId());
    }
    SmallVector<int64_t> indices;
    while (origin) {
      auto part = origin.getDefiningOp<sim::SimAggregateExtractOp>();
      if (!part)
        break;
      indices.push_back(part.getIndex());
      origin = part.getInput();
    }
    auto input = origin ? origin.getDefiningOp<sim::SimSampledReadOp>()
                        : sim::SimSampledReadOp{};
    auto src = input ? resolveSampledReadSource(input.getSource(), init)
                     : std::nullopt;
    if (!src || src->dynamicProjection)
      return emitError(loc) << "$past needs a static string or array";
    Value ctx = root.getArgument(0);
    FailureOr<Value> base = simlowering::bindSignalCapture(
        init, loc, src->rootType, src->rootAttrs, ctx);
    if (failed(base))
      return failure();
    Value source = replayProjection(init, loc, *base, src->projections);
    if (!indices.empty()) {
      std::reverse(indices.begin(), indices.end());
      source = sim::SimRefSubelementOp::create(
          init, loc, refType, source, init.getDenseI64ArrayAttr(indices));
    }
    Value initial = sim::SimRefLoadOp::create(init, loc, type, source);
    // The original container can change in place before the first tick.
    if (!isa<sim::StringType>(type))
      initial = sim::SimContainerCloneOp::create(init, loc, type, initial);
    OpBuilder b(update);
    Value sample = update.getCurrent();
    for (uint64_t age = 0; age < update.getDepth(); ++age) {
      uint64_t id = nextID++;
      stages[update.getId()].push_back(id);
      auto storage = sim::SimStorageDeclOp::create(
          decl, loc, id, uint64_t{0}, type, sim::Lifetime::Design, StringAttr{},
          StringAttr{}, schedule::ComputeObservabilityKindAttr{},
          sim::VPITypeSemanticsAttr{});
      sim::mark<sim::metadata::InternalState>(storage);
      auto slot = decl.getI64IntegerAttr(id);
      Value target =
          sim::SimContextStorageOp::create(init, loc, refType, ctx, slot);
      sim::SimRefStoreOp::create(init, loc, initial, target);
      Value local = sim::SimContextStorageOp::create(
          b, loc, refType, update.getExecutionContext(), slot);
      Value old = sim::SimSampledReadOp::create(
          b, loc, type, update.getExecutionContext(), local);
      Value next =
          arith::SelectOp::create(b, loc, update.getGate(), sample, old);
      sim::SimRefStoreOp::create(b, loc, next, local);
      sample = old;
    }
    update.erase();
  }
  for (auto read : reads) {
    auto found = stages.find(read.getId());
    if (found == stages.end() || read.getAge() >= found->second.size() ||
        !read.getStrictlyPrior())
      return read.emitError("invalid sample history read");
    Type type = read.getResult().getType();
    auto refType = sim::RefType::get(design.getContext(), type);
    OpBuilder b(read);
    Value ctx = read.getExecutionContext();
    Value ref = sim::SimContextStorageOp::create(
        b, read.getLoc(), refType, ctx,
        b.getI64IntegerAttr(found->second[read.getAge()]));
    Value saved =
        sim::SimSampledReadOp::create(b, read.getLoc(), type, ctx, ref);
    if (sim::has<sim::metadata::NoImplicitSensitivity>(read))
      sim::mark<sim::metadata::NoImplicitSensitivity>(saved.getDefiningOp());
    read.replaceAllUsesWith(saved);
    read.erase();
  }
  return success();
}

/// An observer already remembers the previous result of its expression
/// (9.4.2). If it only reads sampled values, the only possible change is at
/// step entry (16.5.1). It can compare directly there without another copy
/// of every operand. Extra evaluations at unchanged steps must be unobservable.
/// This holds for the functions that the expression calls too.
static bool
observesOnlySamples(sim::SimFuncOp evaluator,
                    const llvm::StringMap<sim::SimFuncOp> &functionsByName) {
  bool sampled = false;
  llvm::SetVector<Operation *> functions;
  functions.insert(evaluator);
  for (unsigned next = 0; next != functions.size(); ++next)
    for (Block &block : cast<sim::SimFuncOp>(functions[next]).getBody())
      for (Operation &op : block) {
        if (isa<sim::SimSampledReadOp>(op)) {
          sampled = true;
          continue;
        }
        if (auto call = dyn_cast<sim::SimCallOp>(op)) {
          auto callee = functionsByName.lookup(call.getCallee());
          if (!callee || callee.getBody().empty())
            return false;
          functions.insert(callee);
          continue;
        }
        if (!isa<sim::SimReturnOp, cf::BranchOp, cf::CondBranchOp,
                 sim::SimTerminationRequestedOp>(op) &&
            !isPure(&op))
          return false;
      }
  return sampled;
}

/// The variables and nets whose sampled values `evaluator` and the functions
/// that it calls read, or nothing if one of them is not a fixed part of at most
/// 128 bits.
static std::optional<SmallVector<SampledWakeSource, 0>>
collectSampledSources(sim::SimFuncOp evaluator,
                      const llvm::StringMap<sim::SimFuncOp> &functionsByName) {
  constexpr size_t maxSources = 8;
  OpBuilder attributes(evaluator.getContext());
  SmallVector<SampledWakeSource, 0> sources;
  llvm::StringSet<> seen;
  llvm::SetVector<Operation *> functions;
  functions.insert(evaluator);
  bool complete = true;
  for (unsigned next = 0; complete && next != functions.size(); ++next)
    functions[next]->walk([&](Operation *op) {
      if (auto call = dyn_cast<sim::SimCallOp>(op))
        functions.insert(functionsByName.lookup(call.getCallee()));
      auto read = dyn_cast<sim::SimSampledReadOp>(op);
      if (!read)
        return;
      auto source = resolveSampledReadSource(read.getSource(), attributes);
      auto width =
          source ? sim::getPackedWidth(source->leafType) : std::nullopt;
      if (!width || *width > 128 || source->dynamicProjection) {
        complete = false;
        return;
      }
      if (seen.insert(sampledWakeSourceKey(*source)).second)
        sources.push_back(std::move(*source));
    });
  if (!complete || sources.empty() || sources.size() > maxSources)
    return std::nullopt;
  return sources;
}

/// Replaces an event control on any change of an expression that only reads
/// sampled values (9.4.2) by a comparison at the beginning of a time step. A
/// sampled value differs in the next step only if its expression evaluates to a
/// different value on the current state (16.5.1), so the process sleeps until a
/// source changes, re-evaluates the expression on live values, and only asks
/// for the next step when the result actually differs.
static bool testAtStep(
    sim::SimObserverBindOp bind, Value step,
    const llvm::StringMap<sim::SimFuncOp> &functionsByName,
    function_ref<Value(sim::SimFuncOp, const SampledWakeSource &)> bindSource,
    function_ref<Value(OpBuilder &, Location, sim::SimFuncOp,
                       sim::SimObserverBindOp)>
        evaluatePresent) {
  if (!bind->hasOneUse())
    return false;
  auto wait = dyn_cast<sim::SimSuspendObserveOp>(*bind->user_begin());
  if (!wait || !wait.getContinuationOperands().empty() ||
      wait.getConditionCount() != 0 || wait.getEdges().size() != 1 ||
      wait.getEdges()[0] != static_cast<int32_t>(sim::EdgeKind::Change))
    return false;
  auto sources = collectSampledSources(
      functionsByName.lookup(bind.getEvaluator()), functionsByName);
  if (!sources)
    return false;

  auto owner = wait->getParentOfType<sim::SimFuncOp>();
  Location loc = wait.getLoc();
  Value old = wait.getInitialValues().front();
  auto addBlock = [&]() {
    auto *block = new Block();
    owner.getBody().push_back(block);
    block->addArgument(old.getType(), loc);
    return block;
  };
  Block *sleep = addBlock(), *untilChange = addBlock(), *untilStep = addBlock(),
        *test = addBlock();

  OpBuilder b(wait);
  cf::BranchOp::create(b, loc, sleep, old);
  b.setInsertionPointToEnd(sleep);
  SmallVector<Value> watched;
  for (const SampledWakeSource &source : *sources)
    watched.push_back(bindSource(owner, source));
  Value present = evaluatePresent(b, loc, owner, bind);
  Value changed =
      sim::createValuesDiffer(b, loc, present, sleep->getArgument(0));
  cf::CondBranchOp::create(b, loc, changed, untilStep, sleep->getArguments(),
                           untilChange, sleep->getArguments());

  b.setInsertionPointToEnd(untilChange);
  if (watched.size() == 1) {
    sim::SimSuspendChangeOp::create(b, loc, watched.front(),
                                    untilChange->getArguments(),
                                    schedule::ContinuationSiteAttr{},
                                    wait.getResumeRegionAttr(), sleep);
  } else {
    SmallVector<int32_t> edges(watched.size(),
                               static_cast<int32_t>(sim::EdgeKind::Change));
    llvm::append_range(watched, untilChange->getArguments());
    sim::SimSuspendAnyOp::create(b, loc, watched, b.getDenseI32ArrayAttr(edges),
                                 schedule::ContinuationSiteAttr{},
                                 wait.getResumeRegionAttr(), sleep);
  }

  b.setInsertionPointToEnd(untilStep);
  sim::SimTimeStepNotifyOp::create(b, loc, step, /*once=*/true);
  sim::SimSuspendChangeOp::create(b, loc, step, untilStep->getArguments(),
                                  wait.getSiteAttr(),
                                  wait.getResumeRegionAttr(), test);

  b.setInsertionPointToEnd(test);
  SmallVector<Value> args{owner.getArgument(0)};
  llvm::append_range(args, bind.getCaptures());
  Value value = sim::SimCallOp::create(b, loc, bind.getType().getResultType(),
                                       bind.getEvaluatorAttr(), args,
                                       ArrayAttr{}, ArrayAttr{})
                    .getResult(0);
  Value differs = sim::createValuesDiffer(b, loc, value, test->getArgument(0));
  cf::CondBranchOp::create(b, loc, differs, wait.getContinuation(),
                           ValueRange{}, sleep, test->getArguments());
  wait.erase();
  bind.erase();
  return true;
}

/// IEEE 1800-2023 9.2.2.2.1, 9.4.2, 10.3.2, 16.5.1, 16.9.3: continuous
/// assignments, always_comb, always_latch, and @* blocks that read
/// strictly-prior clocked samples or Preponed sampled values wake only when a
/// sample value they actually read changes. Each distinct observed sample gets
/// its own published storage initialized to the default sampled value.
/// always_comb is sensitive to the variables of its expressions (9.2.2.2.1),
/// and the LRM does not say what that means for a sampled value, which changes
/// without a write. Here the block runs again when the sampled value changes.
static void
materializeSampledWakeups(sim::SimDesignOp design, sim::SimFuncOp root,
                          llvm::DenseMap<uint64_t, Operation *> &codeUnitIDs,
                          bool &invalid) {
  llvm::StringMap<sim::SimFuncOp> functionsByName;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>())
    functionsByName[function.getSymName()] = function;

  OpBuilder attrBuilder(design.getContext());

  // Index all clocked-sample updates across sampler functions and identify each
  // sampler's optional validity-bit site so it is not published independently
  // of its value (which starts at the default sampled value).
  struct SamplerLeafInfo {
    sim::SimClockedSampleUpdateOp initial;
    // The sample of another sampler that this one keeps.
    sim::SimClockedSampleReadOp input;
    // The evaluation of the sampled expression.
    sim::SimCallOp evaluation;
    std::optional<uint64_t> validID;
    std::optional<SampledWakeSource> source;
    // The variables of the samples, or none if they are not all known.
    analysis::Ranges reads;
  };
  constexpr uint64_t wholeVariable = uint64_t{1} << 62;
  auto readOf = [&](Value reference) -> std::optional<analysis::Range> {
    auto prefix = simlowering::UnitLowering::getReferenceWindow(reference);
    auto root = resolveSampledReadSource(prefix.root, attrBuilder);
    if (!root || root->kind != sim::CaptureKind::Storage)
      return std::nullopt;
    return analysis::Range{root->descriptor, prefix.offset,
                           std::min(prefix.width, wholeVariable)};
  };
  // What the evaluator of a sampled expression reads, or nothing if it reads
  // something else than Preponed values of variables.
  auto evaluatorReads = [&](sim::SimCallOp call) {
    analysis::Ranges reads;
    bool known = true;
    llvm::SetVector<Operation *> functions;
    if (auto callee = functionsByName.lookup(call.getCallee()))
      functions.insert(callee);
    for (unsigned next = 0; next != functions.size(); ++next)
      functions[next]->walk([&](Operation *op) {
        if (auto sampled = dyn_cast<sim::SimSampledReadOp>(op)) {
          if (auto read = readOf(sampled.getSource()))
            reads.push_back(*read);
          else
            known = false;
        } else if (isa<sim::SimClockedSampleReadOp>(op)) {
          known = false;
        } else if (auto nested = dyn_cast<sim::SimCallOp>(op)) {
          if (auto callee = functionsByName.lookup(nested.getCallee()))
            functions.insert(callee);
        }
      });
    if (!known)
      reads.clear();
    analysis::normalize(reads);
    return reads;
  };
  llvm::DenseSet<uint64_t> validitySiteIDs;
  llvm::DenseMap<uint64_t, SamplerLeafInfo> samplerLeavesByID;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.getBody().empty())
      continue;
    SmallVector<sim::SimClockedSampleUpdateOp> updates;
    function.walk([&](sim::SimClockedSampleUpdateOp update) {
      updates.push_back(update);
    });
    if (updates.empty())
      continue;
    std::optional<uint64_t> validID;
    if (auto idAttr = function.getCodeUnitIdAttr()) {
      uint64_t candidateValid = simlowering::stableCodeUnitID(
          (Twine(idAttr.getValue().getZExtValue()) + ".$history_valid").str());
      if (llvm::any_of(updates, [&](sim::SimClockedSampleUpdateOp u) {
            return u.getId() == candidateValid;
          })) {
        validID = candidateValid;
        validitySiteIDs.insert(candidateValid);
      }
    }
    for (sim::SimClockedSampleUpdateOp update : updates) {
      if (validID && update.getId() == *validID)
        continue;
      std::optional<SampledWakeSource> src;
      Value cur = update.getCurrent();
      if (auto cast = cur.getDefiningOp<arith::BitcastOp>())
        cur = cast.getIn();
      if (auto sampled = cur.getDefiningOp<sim::SimSampledReadOp>())
        src = resolveSampledReadSource(sampled.getSource(), attrBuilder);
      // Dynamic samplers provide their declaration value in the entry
      // block before any process can write the container (16.5.1).
      auto initial = update->getBlock() == &function.getBody().front()
                         ? update
                         : sim::SimClockedSampleUpdateOp{};
      analysis::Ranges reads;
      if (auto sampled = cur.getDefiningOp<sim::SimSampledReadOp>()) {
        if (auto read = readOf(sampled.getSource()))
          reads.push_back(*read);
      } else if (auto call = cur.getDefiningOp<sim::SimCallOp>()) {
        reads = evaluatorReads(call);
      }
      samplerLeavesByID.try_emplace(
          update.getId(),
          SamplerLeafInfo{
              initial, cur.getDefiningOp<sim::SimClockedSampleReadOp>(),
              cur.getDefiningOp<sim::SimCallOp>(), validID, src, reads});
    }
  }

  struct ReaderDeps {
    llvm::SetVector<ClockedPubKey> clockedReads;
    llvm::SetVector<unsigned> sampledReads;
    // The static prefixes that an always_comb or always_latch block writes. It
    // is not sensitive to them (9.2.2.2.1 b).
    analysis::Ranges written;
    // Whether only what adds to an implicit sensitivity counts.
    bool implicit = false;
    // Ranges relative to the published copy, for partial reads.
    llvm::DenseMap<unsigned, analysis::Ranges> windows;
    llvm::DenseMap<ClockedPubKey, analysis::Ranges> clockedWindows;
  };
  llvm::MapVector<ClockedPubKey, Type> allClockedReads;
  llvm::StringMap<unsigned> sampledReadIndex;
  SmallVector<SampledWakeSource, 0> allSampledReads;
  SmallVector<std::pair<sim::SimFuncOp, ReaderDeps>> sensitiveUnits;
  SmallVector<std::pair<Operation *, ReaderDeps>> sensitiveWaits;
  // Waits of processes for the value of an expression with sampled values.
  SmallVector<std::pair<Operation *, ReaderDeps>> conditionWaits;
  SmallVector<std::pair<sim::SimObserverBindOp, ReaderDeps>> eventObservers;
  SmallVector<sim::SimObserverBindOp> stepObservers;

  auto collectFromOp = [&](Operation *op, ReaderDeps &deps,
                           bool followFunctions,
                           llvm::DenseSet<Operation *> &visitedFuncs) {
    auto visitOp = [&](auto &self, Operation *nested) -> void {
      if (deps.implicit &&
          sim::has<sim::metadata::NoImplicitSensitivity>(nested))
        return;
      if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(nested)) {
        if (read.getStrictlyPrior() &&
            !validitySiteIDs.contains(read.getId())) {
          ClockedPubKey key{read.getId(), read.getDepth(), read.getAge()};
          auto leaf = samplerLeavesByID.find(read.getId());
          if (!deps.written.empty() && leaf != samplerLeavesByID.end() &&
              !leaf->second.reads.empty()) {
            // The block writes what the history is of (9.2.2.2.1 b).
            const analysis::Ranges &reads = leaf->second.reads;
            analysis::Ranges rest = analysis::subtract(reads, deps.written);
            if (rest.empty())
              return;
            // A history of one variable part is copied from its own low bit.
            if (reads.size() == 1 && reads.front().width != wholeVariable &&
                leaf->second.source &&
                !leaf->second.source->dynamicProjection && rest != reads) {
              for (auto &part : rest)
                part.low -= reads.front().low;
              analysis::unite(deps.clockedWindows[key], rest);
            }
          }
          deps.clockedReads.insert(key);
          allClockedReads.try_emplace(key, read.getResult().getType());
        }
        return;
      }
      if (auto sampled = dyn_cast<sim::SimSampledReadOp>(nested)) {
        if (auto src =
                resolveSampledReadSource(sampled.getSource(), attrBuilder)) {
          analysis::Ranges windows;
          if (!deps.written.empty() && src->kind == sim::CaptureKind::Storage) {
            analysis::Range read = *readOf(sampled.getSource());
            windows = analysis::subtract({read}, deps.written);
            if (windows.empty())
              return;
            if (read.width == wholeVariable)
              windows.clear();
            // A static projection is copied from its own low bit. A
            // dynamically indexed read shares a copy of the whole variable.
            if (!src->dynamicProjection)
              for (auto &part : windows)
                part.low -= read.low;
          }
          std::string key = sampledWakeSourceKey(*src);
          auto [it, inserted] =
              sampledReadIndex.try_emplace(key, allSampledReads.size());
          if (inserted)
            allSampledReads.push_back(*src);
          deps.sampledReads.insert(it->second);
          if (!windows.empty())
            analysis::unite(deps.windows[it->second], windows);
        }
        return;
      }
      if (followFunctions) {
        if (auto call = dyn_cast<sim::SimCallOp>(nested)) {
          auto callee = functionsByName.lookup(call.getCallee());
          if (callee &&
              (callee.getEntryKind() == sim::EntryKind::Function ||
               callee.getEntryKind() == sim::EntryKind::Observer) &&
              visitedFuncs.insert(callee.getOperation()).second)
            callee.walk([&](Operation *inner) { self(self, inner); });
        }
      }
    };
    visitOp(visitOp, op);
  };

  // A subroutine may write what a process passes to it by ref (13.5.2).
  SymbolTable symbols(design);
  analysis::ReferenceWriteAnalysis referenceWrites(symbols);
  auto collectReferenceWrites = [&](sim::SimFuncOp process,
                                    analysis::Ranges &written) {
    llvm::SetVector<Operation *> functions;
    functions.insert(process);
    for (unsigned next = 0; next != functions.size(); ++next)
      functions[next]->walk([&](sim::SimCallOp call) {
        auto callee = functionsByName.lookup(call.getCallee());
        if (!callee || callee.getBody().empty())
          return;
        functions.insert(callee);
        for (auto [actual, formal] :
             llvm::zip(call.getOperands(), callee.getArguments())) {
          Value variable = actual;
          while (auto retype =
                     variable.getDefiningOp<sim::SimArgumentRefRetypeOp>())
            variable = retype.getInput();
          if (auto source =
                  variable.getDefiningOp<sim::SimArgumentRefFromRefOp>())
            variable = source.getInput();
          if (isa<sim::RefType>(variable.getType()) &&
              !analysis::ReferenceWriteAnalysis::isBoundFormal(formal) &&
              referenceWrites.mayWrite(formal))
            if (auto part = readOf(variable))
              written.push_back(*part);
        }
      });
  };

  llvm::DenseSet<Operation *> seenObservers;
  for (sim::SimFuncOp function :
       design.getBody().front().getOps<sim::SimFuncOp>()) {
    if (function.getBody().empty())
      continue;
    if (isCombinationalSampleReader(function.getEntryKind())) {
      ReaderDeps deps;
      if (function.getEntryKind() == sim::EntryKind::AlwaysComb ||
          function.getEntryKind() == sim::EntryKind::AlwaysLatch) {
        deps.implicit = true;
        if (auto writes = sim::get<sim::metadata::ImplicitWrites>(function)) {
          ArrayRef<int64_t> parts = writes;
          for (size_t part = 0; part < parts.size(); part += 3)
            deps.written.push_back(
                {static_cast<uint64_t>(parts[part]),
                 static_cast<uint64_t>(parts[part + 1]),
                 parts[part + 2] < 0 ? wholeVariable
                                     : static_cast<uint64_t>(parts[part + 2])});
          sim::remove<sim::metadata::ImplicitWrites>(function);
        }
        collectReferenceWrites(function, deps.written);
        analysis::normalize(deps.written);
      }
      llvm::DenseSet<Operation *> visitedFuncs{function.getOperation()};
      function.walk([&](Operation *op) {
        collectFromOp(op, deps, /*followFunctions=*/true, visitedFuncs);
      });
      if (!deps.clockedReads.empty() || !deps.sampledReads.empty())
        sensitiveUnits.emplace_back(function, std::move(deps));
      continue;
    }
    if (function.getEntryKind() == sim::EntryKind::Function ||
        function.getEntryKind() == sim::EntryKind::Observer ||
        function.getEntryKind() == sim::EntryKind::RootInitializer ||
        // An event wakes these in every time step (16.12.14).
        schedule::has<schedule::Field::ConcurrentAbort>(function))
      continue;
    // The process that updates a force or a procedural continuous assignment
    // (IEEE 1800-2023 10.6) evaluates its expression again after each wait.
    const bool updatesOverride =
        function
            .walk([](sim::SimDynamicOverrideOp update) {
              return update.getClaim() ? WalkResult::advance()
                                       : WalkResult::interrupt();
            })
            .wasInterrupted();
    function.walk([&](Operation *waitOp) {
      if (auto observe = dyn_cast<sim::SimSuspendObserveOp>(waitOp)) {
        for (Value primary : observe.getPrimaries()) {
          auto bind = primary.getDefiningOp<sim::SimObserverBindOp>();
          auto evaluator = bind ? functionsByName.lookup(bind.getEvaluator())
                                : sim::SimFuncOp{};
          if (!evaluator || !seenObservers.insert(bind).second)
            continue;
          if (observesOnlySamples(evaluator, functionsByName)) {
            // The variables of a `disable iff` condition wake its wait. If the
            // sampled condition is true in a step, either a variable changes
            // in that step, or the condition is still true when the attempt
            // tests it at its next tick (16.12, 16.5.1).
            if (!schedule::has<schedule::Field::ConcurrentCancelLevelTrue>(
                    observe))
              stepObservers.push_back(bind);
            continue;
          }
          ReaderDeps deps;
          llvm::DenseSet<Operation *> visitedFuncs{evaluator.getOperation()};
          evaluator.walk([&](Operation *op) {
            collectFromOp(op, deps, /*followFunctions=*/true, visitedFuncs);
          });
          if (!deps.sampledReads.empty() || !deps.clockedReads.empty()) {
            eventObservers.emplace_back(bind, std::move(deps));
          } else if (bind.getDependencies().empty() &&
                     schedule::has<schedule::Field::ConditionWait>(observe)) {
            observe.emitError("wait condition reads no variable");
            invalid = true;
          }
        }
        return;
      }
      const bool condition =
          schedule::has<schedule::Field::ConditionWait>(waitOp) ||
          (sim::isTypedSuspensionOp(waitOp) && updatesOverride);
      if ((!condition && !sim::has<sim::metadata::ImplicitEventWait>(waitOp)) ||
          waitOp->getNumSuccessors() != 1)
        return;
      ReaderDeps deps;
      llvm::DenseSet<Operation *> visitedFuncs{function.getOperation()};
      llvm::DenseSet<Block *> visitedBlocks;
      SmallVector<Block *> worklist{waitOp->getSuccessor(0)};
      if (condition) {
        // The test of the condition lies between the resumption and the wait.
        llvm::DenseSet<Block *> test;
        SmallVector<Block *> before{waitOp->getBlock()};
        while (!before.empty()) {
          Block *block = before.pop_back_val();
          if (!test.insert(block).second)
            continue;
          for (Block *predecessor : block->getPredecessors())
            if (!sim::isSuspensionOp(predecessor->getTerminator()))
              before.push_back(predecessor);
        }
        while (!worklist.empty()) {
          Block *block = worklist.pop_back_val();
          if (!test.contains(block) || !visitedBlocks.insert(block).second)
            continue;
          for (Operation &op : *block)
            collectFromOp(&op, deps, /*followFunctions=*/true, visitedFuncs);
          if (block != waitOp->getBlock())
            llvm::append_range(worklist, block->getSuccessors());
        }
        if (!deps.sampledReads.empty() || !deps.clockedReads.empty())
          conditionWaits.emplace_back(waitOp, std::move(deps));
        return;
      }
      while (!worklist.empty()) {
        Block *block = worklist.pop_back_val();
        if (!visitedBlocks.insert(block).second)
          continue;
        for (Operation &op : *block)
          collectFromOp(&op, deps, /*followFunctions=*/false, visitedFuncs);
        Operation *term = block->getTerminator();
        if (term && !sim::isSuspensionOp(term))
          for (Block *succ : term->getSuccessors())
            worklist.push_back(succ);
      }
      if (!deps.clockedReads.empty() || !deps.sampledReads.empty())
        sensitiveWaits.emplace_back(waitOp, std::move(deps));
    });
  }

  if (sensitiveUnits.empty() && sensitiveWaits.empty() &&
      conditionWaits.empty() && eventObservers.empty() && stepObservers.empty())
    return;
  if (!root || root.getBody().empty() ||
      !root.getBody().front().getTerminator()) {
    design.emitError(
        "sampled wakeup materialization requires root initializer");
    invalid = true;
    return;
  }

  MLIRContext *context = design.getContext();
  Location loc = design.getLoc();
  uint64_t nextStorageID = 0;
  for (sim::SimStorageDeclOp decl :
       design.getBody().front().getOps<sim::SimStorageDeclOp>())
    nextStorageID = std::max(nextStorageID, decl.getId() + 1);

  OpBuilder declarationBuilder(&design.getBody().front(),
                               design.getBody().front().begin());
  OpBuilder funcBuilder(design.getBody().front().getTerminator());
  OpBuilder rootBuilder(root.getBody().front().getTerminator());
  auto spawns = root.getBody().front().getOps<sim::SimSpawnOp>();
  if (!spawns.empty())
    rootBuilder.setInsertionPoint(*spawns.begin());
  Value rootCtx = root.getBody().front().getArgument(0);
  Type ctxType = sim::ContextType::get(context);
  Type i64Type = IntegerType::get(context, 64);

  auto allocPubStorage = [&](Type storageType, StringRef name,
                             bool internal = false) -> uint64_t {
    uint64_t id = nextStorageID++;
    auto declaration = sim::SimStorageDeclOp::create(
        declarationBuilder, loc, id, uint64_t{0}, storageType,
        sim::Lifetime::Design, declarationBuilder.getStringAttr(name),
        declarationBuilder.getStringAttr(name),
        schedule::ComputeObservabilityKindAttr{}, sim::VPITypeSemanticsAttr{});
    if (internal) {
      declaration.setObservabilityAttr(
          schedule::ComputeObservabilityKindAttr::get(
              context, schedule::ComputeObservabilityKind::Invisible));
      sim::mark<sim::metadata::InternalState>(declaration);
    }
    return id;
  };

  auto initStorageFromSource = [&](uint64_t storageID, Type storageType,
                                   const SampledWakeSource &src, bool useRoot) {
    // A net's sample starts at the type default, not its resolved value.
    if (src.kind != sim::CaptureKind::Storage)
      return;
    if (!useRoot && src.dynamicProjection)
      return;
    FailureOr<Value> boundRoot = simlowering::bindSignalCapture(
        rootBuilder, loc, src.rootType, src.rootAttrs, rootCtx);
    if (failed(boundRoot)) {
      invalid = true;
      return;
    }
    Value handle = useRoot ? *boundRoot
                           : replayProjection(rootBuilder, loc, *boundRoot,
                                              src.projections);
    Type loadType = cast<sim::RefType>(handle.getType()).getElementType();
    Value initVal =
        sim::SimRefLoadOp::create(rootBuilder, loc, loadType, handle);
    initVal = toPublishedValue(rootBuilder, loc, initVal);
    if (initVal.getType() != storageType)
      return;
    Value pubRef = sim::SimContextStorageOp::create(
        rootBuilder, loc, sim::RefType::get(context, storageType), rootCtx,
        rootBuilder.getI64IntegerAttr(storageID));
    sim::SimRefStoreOp::create(rootBuilder, loc, initVal, pubRef);
  };

  // Gives the process `function`, which `spawn` creates, a formal argument for
  // `reference`. The native schedule knows such a reference from the start of
  // the process, so the process can be a part of the clock loop.
  auto addSpawnCapture = [&](sim::SimFuncOp function, sim::SimSpawnOp spawn,
                             Value reference, DictionaryAttr attrs) -> Value {
    (void)function.insertArgument(function.getNumArguments(),
                                  reference.getType(), attrs,
                                  function.getLoc());
    spawn.getOperandsMutable().append(reference);
    if (auto argAttrs = spawn.getArgAttrsAttr()) {
      SmallVector<Attribute> expanded(argAttrs.getValue());
      expanded.push_back(attrs);
      spawn.setArgAttrsAttr(rootBuilder.getArrayAttr(expanded));
    }
    return function.getArguments().back();
  };

  auto makeUniqueUnit =
      [&](std::string baseName, sim::EntryKind kind, StringRef debugName,
          SmallVector<Type> argTypes,
          SmallVector<DictionaryAttr> argAttrs) -> sim::SimFuncOp {
    std::string name = std::move(baseName);
    uint64_t unitID = simlowering::stableCodeUnitID(name);
    while (codeUnitIDs.contains(unitID))
      unitID = simlowering::stableCodeUnitID(
          (Twine(name) + "." + Twine(unitID)).str());
    while (functionsByName.contains(name))
      name += "_";
    sim::SimCodeUnitDeclOp::create(declarationBuilder, loc, unitID, uint64_t{0},
                                   kind, declarationBuilder.getStringAttr(name),
                                   declarationBuilder.getStringAttr(debugName),
                                   declarationBuilder.getUnitAttr());
    SmallVector<NamedAttribute> attrs{
        declarationBuilder.getNamedAttr(
            "code_unit_id", declarationBuilder.getI64IntegerAttr(unitID)),
        declarationBuilder.getNamedAttr("internal",
                                        declarationBuilder.getUnitAttr()),
        ::talos::schedule::named<::talos::schedule::Field::DetachedRandom>(
            declarationBuilder.getUnitAttr()),
        declarationBuilder.getNamedAttr(
            "home_region",
            sim::EventRegionAttr::get(context, sim::EventRegion::Active)),
        declarationBuilder.getNamedAttr(
            "domain", sim::ExecutionDomainAttr::get(
                          context, sim::ExecutionDomain::Design)),
        sim::named<sim::metadata::HierarchicalName>(
            declarationBuilder.getStringAttr(name)),
    };
    sim::SimFuncOp fn = sim::SimFuncOp::create(
        funcBuilder, loc, name,
        FunctionType::get(context, argTypes, TypeRange{}), kind, attrs,
        argAttrs);
    SymbolTable::setSymbolVisibility(fn, SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(fn);
    codeUnitIDs.try_emplace(unitID, fn.getOperation());
    functionsByName[name] = fn;
    return fn;
  };

  // 1. Initialize the visible history with the default sampled value.
  struct ClockedPubEntry {
    uint64_t storageID;
    Type storageType;
    std::optional<ClockedPubKey> validity;
    bool defaultInitialized;
  };
  llvm::DenseMap<ClockedPubKey, ClockedPubEntry> clockedPubs;
  llvm::DenseMap<ClockedPubKey, uint64_t> validPubs;
  Type i1Type = IntegerType::get(context, 1);
  for (const auto &[key, readType] : allClockedReads) {
    Type storageType = getPublishedStorageType(readType);
    if (!storageType)
      storageType = i64Type;
    std::string storageName = (Twine("__talos_sampled_past.") + Twine(key.id) +
                               "." + Twine(key.depth) + "." + Twine(key.age))
                                  .str();
    uint64_t storageID =
        allocPubStorage(storageType, storageName, /*internal=*/true);

    auto leafIt = samplerLeavesByID.find(key.id);
    std::optional<ClockedPubKey> validity;
    bool defaultInitialized = false;
    if (leafIt != samplerLeavesByID.end()) {
      // The history of a container keeps the samples of another sampler. It
      // starts at the declaration value of that one, so the first tick alone
      // is no change (9.4.2, 16.9.3).
      auto initial = leafIt->second.initial;
      if (auto input = leafIt->second.input;
          !initial && input && input.getStrictlyPrior())
        if (auto source = samplerLeavesByID.find(input.getId());
            source != samplerLeavesByID.end())
          initial = source->second.initial;
      if (initial) {
        OpBuilder b(initial);
        Value ref = sim::SimContextStorageOp::create(
            b, loc, sim::RefType::get(context, storageType),
            initial.getExecutionContext(), b.getI64IntegerAttr(storageID));
        Value value = toPublishedValue(b, loc, initial.getCurrent());
        sim::SimRefStoreOp::create(b, loc, value, ref);
        defaultInitialized = true;
      } else if (leafIt->second.source &&
                 !leafIt->second.source->dynamicProjection) {
        if (leafIt->second.source->kind == sim::CaptureKind::Storage)
          initStorageFromSource(storageID, storageType, *leafIt->second.source,
                                /*useRoot=*/false);
        if (leafIt->second.source->kind == sim::CaptureKind::Storage ||
            leafIt->second.source->kind == sim::CaptureKind::Net)
          defaultInitialized = true;
      }
      if (leafIt->second.validID) {
        ClockedPubKey validKey{*leafIt->second.validID, key.depth, key.age};
        validity = validKey;
        if (!validPubs.contains(validKey)) {
          std::string validName =
              (Twine("__talos_sampled_valid.") + Twine(validKey.id) + "." +
               Twine(validKey.depth) + "." + Twine(validKey.age))
                  .str();
          uint64_t id = allocPubStorage(i1Type, validName, /*internal=*/true);
          validPubs.try_emplace(validKey, id);
        }
      }
    }
    clockedPubs.try_emplace(key, ClockedPubEntry{storageID, storageType,
                                                 validity, defaultInitialized});
  }

  // 2. Give each `$sampled` source a published copy. A sampled value belongs to
  // a whole time step (IEEE 1800-2023 16.5.1), so one process updates all
  // copies as the first event of the step, from the values before it.
  enum class SampledPubMode : uint8_t { LeafValue, RootValue, FallbackEpoch };
  struct SampledPubEntry {
    uint64_t storageID;
    Type storageType;
    SampledPubMode mode;
  };
  llvm::DenseMap<unsigned, SampledPubEntry> sampledPubs;
  const uint64_t stepID =
      allocPubStorage(i1Type, "__talos_time_step", /*internal=*/true);
  Value rootStep = sim::SimContextStorageOp::create(
      rootBuilder, loc, sim::RefType::get(context, i1Type), rootCtx,
      rootBuilder.getI64IntegerAttr(stepID));
  // The publisher and the observers of the step need each step. A process that
  // sleeps in between asks for the steps that it needs.
  auto everyStep = sim::SimTimeStepNotifyOp::create(rootBuilder, loc, rootStep);
  bool needsEveryStep = !allSampledReads.empty() || !allClockedReads.empty();
  if (!allSampledReads.empty() || !allClockedReads.empty()) {
    auto contextStorage = [&](OpBuilder &b, Value ctx, uint64_t id,
                              Type type) -> Value {
      return sim::SimContextStorageOp::create(b, loc,
                                              sim::RefType::get(context, type),
                                              ctx, b.getI64IntegerAttr(id));
    };
    sim::SimFuncOp publisher =
        makeUniqueUnit("__talos_sampled_publish", sim::EntryKind::Always,
                       "sampled value publisher", {ctxType},
                       {simlowering::captureMetadata(
                           declarationBuilder, sim::CaptureKind::Context)});
    sim::mark<sim::metadata::ClockingEdgeSampler>(publisher);
    Block *entry = &publisher.getBody().front();
    auto addBlock = [&] {
      auto *block = new Block();
      publisher.getBody().push_back(block);
      return block;
    };
    Block *waitBlock = addBlock();
    Block *current = addBlock();
    OpBuilder entryBuilder = OpBuilder::atBlockEnd(entry);
    Value publisherCtx = entry->getArgument(0);
    auto publisherSpawn =
        sim::SimSpawnOp::create(rootBuilder, loc, publisher.getSymNameAttr(),
                                ValueRange{rootCtx}, ArrayAttr{}, ArrayAttr{});
    rootBuilder.setInsertionPoint(publisherSpawn);
    auto captureStorage = [&](uint64_t id, Type type) -> Value {
      Value reference = contextStorage(rootBuilder, rootCtx, id, type);
      return addSpawnCapture(
          publisher, publisherSpawn, reference,
          simlowering::captureMetadata(declarationBuilder,
                                       sim::CaptureKind::Storage, id));
    };
    Value stepRef = captureStorage(stepID, i1Type);
    {
      OpBuilder b = OpBuilder::atBlockEnd(waitBlock);
      sim::SimSuspendChangeOp::create(b, loc, stepRef, ValueRange{},
                                      schedule::ContinuationSiteAttr{},
                                      sim::EventRegionAttr{}, current);
    }

    auto publish = [&](OpBuilder &b, Value newValue, Value pubRef) {
      Value oldValue =
          sim::SimRefLoadOp::create(b, loc, newValue.getType(), pubRef);
      Value changed = sim::createValuesDiffer(b, loc, newValue, oldValue);
      Block *storeBlock = addBlock();
      Block *nextBlock = addBlock();
      cf::CondBranchOp::create(b, loc, changed, storeBlock, ValueRange{},
                               nextBlock, ValueRange{});
      b.setInsertionPointToEnd(storeBlock);
      sim::SimRefStoreOp::create(b, loc, newValue, pubRef);
      cf::BranchOp::create(b, loc, nextBlock);
      current = nextBlock;
    };

    // The history of an evaluated expression starts at the default sampled
    // value of the expression (16.9.3). At time 0 the sampled values are the
    // default sampled values of the variables (16.5.1).
    for (const auto &read : allClockedReads) {
      ClockedPubEntry &pub = clockedPubs.find(read.first)->second;
      auto leaf = samplerLeavesByID.find(read.first.id);
      if (pub.defaultInitialized || leaf == samplerLeavesByID.end() ||
          !leaf->second.evaluation)
        continue;
      sim::SimCallOp evaluation = leaf->second.evaluation;
      auto sampler = evaluation->getParentOfType<sim::SimFuncOp>();
      SmallVector<Value> operands{publisherCtx};
      for (Value operand : evaluation.getOperands().drop_front()) {
        auto argument = dyn_cast<BlockArgument>(operand);
        if (!argument || !argument.getOwner()->isEntryBlock())
          break;
        DictionaryAttr attrs = sampler.getArgAttrDict(argument.getArgNumber());
        auto kind = attrs.getAs<sim::CaptureKindAttr>(
            sim::metadata::CaptureKind::getNameStr());
        FailureOr<Value> bound = failure();
        if (kind.getValue() == sim::CaptureKind::Event)
          bound = sim::SimContextEventOp::create(
                      rootBuilder, loc, operand.getType(), rootCtx,
                      attrs.getAs<IntegerAttr>(
                          sim::metadata::DescriptorId::getNameStr()))
                      .getResult();
        else
          bound = simlowering::bindSignalCapture(
              rootBuilder, loc, operand.getType(), attrs, rootCtx);
        if (failed(bound))
          break;
        operands.push_back(
            addSpawnCapture(publisher, publisherSpawn, *bound, attrs));
      }
      if (operands.size() != evaluation.getNumOperands())
        continue;
      auto initial = cast<sim::SimCallOp>(entryBuilder.clone(*evaluation));
      initial.getOperandsMutable().assign(operands);
      Value value = toPublishedValue(entryBuilder, loc, initial.getResult(0));
      Value ref = captureStorage(pub.storageID, pub.storageType);
      sim::SimRefStoreOp::create(entryBuilder, loc, value, ref);
      pub.defaultInitialized = true;
    }

    // The sampler records the tick in Postponed. It first belongs to the
    // history at the beginning of the next actual time step (16.9.3).
    // Updating all copies together also keeps simultaneous clocks coherent.
    llvm::DenseMap<ClockedPubKey, Value> readyByKey;
    for (const auto &read : allClockedReads) {
      const auto &key = read.first;
      const auto &pub = clockedPubs.at(key);
      OpBuilder b = OpBuilder::atBlockEnd(current);
      auto readHistory = [&](uint64_t id, Type type) -> Value {
        return sim::SimClockedSampleReadOp::create(
            b, loc, type, publisherCtx, b.getI64IntegerAttr(id),
            b.getI64IntegerAttr(key.depth), b.getI64IntegerAttr(key.age),
            b.getUnitAttr());
      };
      Block *skip = nullptr;
      if (auto valid = pub.validity) {
        Value &ready = readyByKey[*valid];
        if (!ready) {
          ready = readHistory(valid->id, i1Type);
          Value validRef = captureStorage(validPubs.at(*valid), i1Type);
          sim::SimRefStoreOp::create(b, loc, ready, validRef);
        }
        skip = addBlock();
        current = addBlock();
        cf::CondBranchOp::create(b, loc, ready, current, ValueRange{}, skip,
                                 ValueRange{});
        b.setInsertionPointToEnd(current);
      }
      Value value = readHistory(key.id, read.second);
      value = toPublishedValue(b, loc, value);
      Value ref = captureStorage(pub.storageID, pub.storageType);
      publish(b, value, ref);
      if (skip) {
        b.setInsertionPointToEnd(current);
        cf::BranchOp::create(b, loc, skip);
        current = skip;
      }
    }

    for (auto [idx, src] : llvm::enumerate(allSampledReads)) {
      Type leafPubType = src.dynamicProjection
                             ? Type{}
                             : getPublishedStorageType(src.leafType);
      Type rootElemType =
          isa<sim::NetType>(src.rootType)
              ? cast<sim::NetType>(src.rootType).getElementType()
              : cast<sim::RefType>(src.rootType).getElementType();
      Type rootPubType = src.dynamicProjection
                             ? getPublishedStorageType(rootElemType)
                             : Type{};
      SampledPubMode mode = leafPubType   ? SampledPubMode::LeafValue
                            : rootPubType ? SampledPubMode::RootValue
                                          : SampledPubMode::FallbackEpoch;
      Type storageType = mode == SampledPubMode::LeafValue   ? leafPubType
                         : mode == SampledPubMode::RootValue ? rootPubType
                                                             : i64Type;
      const uint64_t storageID = allocPubStorage(
          storageType, (Twine("__talos_sampled_val.") + Twine(idx)).str(),
          /*internal=*/true);
      Value newValue;
      OpBuilder b = OpBuilder::atBlockEnd(current);
      if (mode == SampledPubMode::FallbackEpoch) {
        // The readers of this source keep reading the Preponed value itself.
        // The copy only wakes them: it follows a count of the changes of the
        // source.
        const uint64_t countID = allocPubStorage(
            i64Type, (Twine("__talos_sampled_changes.") + Twine(idx)).str(),
            /*internal=*/true);
        Type countRefType = sim::RefType::get(context, i64Type);
        sim::SimFuncOp watcher = makeUniqueUnit(
            (Twine("__talos_sampled_watch.") + Twine(idx)).str(),
            sim::EntryKind::Always, "sampled value watcher",
            {ctxType, src.rootType, countRefType},
            {simlowering::captureMetadata(declarationBuilder,
                                          sim::CaptureKind::Context),
             src.rootAttrs,
             simlowering::captureMetadata(declarationBuilder,
                                          sim::CaptureKind::Storage, countID)});
        Block &watchEntry = watcher.getBody().front();
        Block *watchBlock = new Block();
        Block *countBlock = new Block();
        watcher.getBody().push_back(watchBlock);
        watcher.getBody().push_back(countBlock);
        OpBuilder watch = OpBuilder::atBlockEnd(&watchEntry);
        cf::BranchOp::create(watch, loc, watchBlock);
        watch.setInsertionPointToEnd(watchBlock);
        sim::SimSuspendChangeOp::create(watch, loc, watchEntry.getArgument(1),
                                        ValueRange{},
                                        schedule::ContinuationSiteAttr{},
                                        sim::EventRegionAttr{}, countBlock);
        watch.setInsertionPointToEnd(countBlock);
        Value count = sim::SimRefLoadOp::create(watch, loc, i64Type,
                                                watchEntry.getArgument(2));
        Value one = arith::ConstantOp::create(watch, loc, i64Type,
                                              watch.getI64IntegerAttr(1));
        Value next = arith::AddIOp::create(watch, loc, count, one);
        sim::SimRefStoreOp::create(watch, loc, next, watchEntry.getArgument(2));
        cf::BranchOp::create(watch, loc, watchBlock);

        FailureOr<Value> boundRoot = simlowering::bindSignalCapture(
            rootBuilder, loc, src.rootType, src.rootAttrs, rootCtx);
        if (failed(boundRoot)) {
          invalid = true;
          return;
        }
        Value rootCount =
            contextStorage(rootBuilder, rootCtx, countID, i64Type);
        sim::SimSpawnOp::create(rootBuilder, loc, watcher.getSymNameAttr(),
                                ValueRange{rootCtx, *boundRoot, rootCount},
                                ArrayAttr{}, ArrayAttr{});
        // The publisher runs before any other process of the step, so this is
        // the count at the end of the step before.
        Value countRef = captureStorage(countID, i64Type);
        newValue = sim::SimRefLoadOp::create(b, loc, i64Type, countRef);
      } else {
        const bool leaf = mode == SampledPubMode::LeafValue;
        initStorageFromSource(storageID, storageType, src,
                              /*useRoot=*/!leaf);
        FailureOr<Value> bound = simlowering::bindSignalCapture(
            rootBuilder, loc, src.rootType, src.rootAttrs, rootCtx);
        if (failed(bound)) {
          invalid = true;
          return;
        }
        Value handle =
            addSpawnCapture(publisher, publisherSpawn, *bound, src.rootAttrs);
        if (leaf)
          handle = replayProjection(b, loc, handle, src.projections);
        newValue = sim::SimSampledReadOp::create(
            b, loc, leaf ? src.leafType : rootElemType, publisherCtx, handle);
        newValue = toPublishedValue(b, loc, newValue);
      }
      Value pubRef = captureStorage(storageID, storageType);
      publish(b, newValue, pubRef);
      sampledPubs.try_emplace(idx,
                              SampledPubEntry{storageID, storageType, mode});
    }
    cf::BranchOp::create(entryBuilder, loc, waitBlock);
    OpBuilder last = OpBuilder::atBlockEnd(current);
    cf::BranchOp::create(last, loc, waitBlock);
  }

  // 3. Wait on the published copies and read them instead of the samples.
  llvm::DenseMap<std::pair<Operation *, uint64_t>, Value> pubRefByFunction;
  // Processes that the root initializer creates once, and nobody else.
  llvm::DenseMap<StringAttr, sim::SimSpawnOp> soleRootSpawns;
  llvm::DenseMap<StringAttr, unsigned> symbolUses;
  if (std::optional<SymbolTable::UseRange> uses =
          SymbolTable::getSymbolUses(&design.getBody()))
    for (SymbolTable::SymbolUse use : *uses)
      ++symbolUses[use.getSymbolRef().getRootReference()];
  root.walk([&](sim::SimSpawnOp spawn) {
    StringAttr callee = spawn.getCalleeAttr().getAttr();
    if (symbolUses.lookup(callee) == 1)
      soleRootSpawns[callee] = spawn;
  });
  auto getPubRef = [&](sim::SimFuncOp function, uint64_t storageID,
                       Type storageType) -> Value {
    auto [it, inserted] =
        pubRefByFunction.try_emplace({function.getOperation(), storageID});
    if (inserted) {
      if (auto spawn = soleRootSpawns.lookup(function.getSymNameAttr())) {
        OpBuilder b(spawn);
        Value reference = sim::SimContextStorageOp::create(
            b, function.getLoc(), sim::RefType::get(context, storageType),
            rootCtx, b.getI64IntegerAttr(storageID));
        return it->second =
                   addSpawnCapture(function, spawn, reference,
                                   simlowering::captureMetadata(
                                       declarationBuilder,
                                       sim::CaptureKind::Storage, storageID));
      }
      OpBuilder b = OpBuilder::atBlockBegin(&function.getBody().front());
      it->second = sim::SimContextStorageOp::create(
          b, function.getLoc(), sim::RefType::get(context, storageType),
          function.getArgument(0), b.getI64IntegerAttr(storageID));
    }
    return it->second;
  };
  auto gatherReaderPubRefs = [&](sim::SimFuncOp owner,
                                 const ReaderDeps &deps) -> SmallVector<Value> {
    SmallVector<Value> refs;
    llvm::DenseSet<uint64_t> seen;
    // Only changes to the unwritten bits can wake this reader. Its expression
    // still loads the entire sample (9.2.2.2.1 b).
    auto addParts = [&](Value ref, Type storageType,
                        const analysis::Ranges &parts) {
      OpBuilder b = OpBuilder::atBlockBegin(&owner.getBody().front());
      if (Operation *def = ref.getDefiningOp())
        b.setInsertionPointAfter(def);
      for (const analysis::Range &part : parts) {
        sim::StorageView view{{}, storageType, part.low, part.width};
        refs.push_back(sim::createStorageView(b, owner.getLoc(), ref, view));
      }
    };
    for (const ClockedPubKey &key : deps.clockedReads) {
      const auto &pub = clockedPubs.at(key);
      if (seen.insert(pub.storageID).second) {
        Value ref = getPubRef(owner, pub.storageID, pub.storageType);
        if (auto parts = deps.clockedWindows.find(key);
            parts != deps.clockedWindows.end())
          addParts(ref, pub.storageType, parts->second);
        else
          refs.push_back(ref);
      }
      if (!pub.defaultInitialized && pub.validity) {
        uint64_t id = validPubs.at(*pub.validity);
        if (seen.insert(id).second)
          refs.push_back(getPubRef(owner, id, i1Type));
      }
    }
    for (unsigned idx : deps.sampledReads) {
      const auto &pub = sampledPubs.at(idx);
      Value ref = getPubRef(owner, pub.storageID, pub.storageType);
      auto windows = deps.windows.find(idx);
      if (windows == deps.windows.end() ||
          pub.mode == SampledPubMode::FallbackEpoch) {
        refs.push_back(ref);
        continue;
      }
      addParts(ref, pub.storageType, windows->second);
    }
    return refs;
  };

  auto rewriteBlocks = [&](sim::SimFuncOp owner,
                           ArrayRef<Block *> blocks) -> void {
    SmallVector<Operation *> opsToRewrite;
    for (Block *block : blocks)
      for (Operation &op : *block)
        if (isa<sim::SimClockedSampleReadOp, sim::SimSampledReadOp>(&op))
          opsToRewrite.push_back(&op);

    for (Operation *op : opsToRewrite) {
      if (auto read = dyn_cast<sim::SimClockedSampleReadOp>(op)) {
        if (!read.getStrictlyPrior())
          continue;
        ClockedPubKey key{read.getId(), read.getDepth(), read.getAge()};
        if (auto pubIt = clockedPubs.find(key); pubIt != clockedPubs.end()) {
          OpBuilder b(read);
          Value pubRef = getPubRef(owner, pubIt->second.storageID,
                                   pubIt->second.storageType);
          Value loaded = sim::SimRefLoadOp::create(
              b, read.getLoc(), pubIt->second.storageType, pubRef);
          loaded = fromPublishedValue(b, read.getLoc(), loaded,
                                      read.getResult().getType());
          read.replaceAllUsesWith(loaded);
          read.erase();
          continue;
        }
        if (auto validIt = validPubs.find(key); validIt != validPubs.end()) {
          OpBuilder b(read);
          Value validRef = getPubRef(owner, validIt->second, i1Type);
          Value loaded =
              sim::SimRefLoadOp::create(b, read.getLoc(), i1Type, validRef);
          read.replaceAllUsesWith(loaded);
          read.erase();
        }
        continue;
      }
      if (auto sampled = dyn_cast<sim::SimSampledReadOp>(op)) {
        auto src = resolveSampledReadSource(sampled.getSource(), attrBuilder);
        if (!src)
          continue;
        auto idxIt = sampledReadIndex.find(sampledWakeSourceKey(*src));
        if (idxIt == sampledReadIndex.end())
          continue;
        auto pubIt = sampledPubs.find(idxIt->second);
        if (pubIt == sampledPubs.end() ||
            pubIt->second.mode == SampledPubMode::FallbackEpoch)
          continue;
        OpBuilder b(sampled);
        Value pubRef = getPubRef(owner, pubIt->second.storageID,
                                 pubIt->second.storageType);
        Value loaded;
        if (pubIt->second.mode == SampledPubMode::LeafValue) {
          loaded = sim::SimRefLoadOp::create(b, sampled.getLoc(),
                                             pubIt->second.storageType, pubRef);
          loaded = fromPublishedValue(b, sampled.getLoc(), loaded,
                                      sampled.getResult().getType());
        } else {
          Value handle = rerootDynamicSampleHandle(b, sampled.getLoc(),
                                                   sampled.getSource(), pubRef);
          Type loadType = cast<sim::RefType>(handle.getType()).getElementType();
          loaded =
              sim::SimRefLoadOp::create(b, sampled.getLoc(), loadType, handle);
          loaded = fromPublishedValue(b, sampled.getLoc(), loaded,
                                      sampled.getResult().getType());
        }
        sampled.replaceAllUsesWith(loaded);
        sampled.erase();
        continue;
      }
    }
  };

  for (auto &[unit, deps] : sensitiveUnits) {
    SmallVector<Value> pubRefs = gatherReaderPubRefs(unit, deps);
    if (pubRefs.empty())
      continue;
    SmallVector<Operation *> waits;
    unit.walk([&](Operation *op) {
      if (isa<sim::SimSuspendChangeOp, sim::SimSuspendAnyOp,
              sim::SimSuspendObserveOp>(op))
        waits.push_back(op);
    });
    if (!waits.empty()) {
      for (Operation *waitOp : waits) {
        auto observe = dyn_cast<sim::SimSuspendObserveOp>(waitOp);
        if (!observe) {
          for (Value pubRef : pubRefs)
            waitOp = addWatchToSuspension(waitOp, pubRef);
          continue;
        }
        // The first observer of a wait for reported reads resumes the process
        // whatever it watches changes (emitReportedReadsWait).
        auto common = observe.getPrimaries()
                          .front()
                          .getDefiningOp<sim::SimObserverBindOp>();
        if (!common) {
          observe.emitError("implicit wait has no common observer");
          invalid = true;
          return;
        }
        common.getValuesMutable().append(pubRefs);
      }
    } else {
      // A combinational unit whose reads were all sampled or excluded ends in
      // simulation.return. Split right after its entry bindings to form a loop
      // waiting on its published sample storages.
      Block *loopHeader = nullptr;
      if (!unit.getBody().empty()) {
        Block &entry = unit.getBody().front();
        auto splitIt = entry.begin();
        while (splitIt != entry.end() &&
               isa<sim::SimContextStorageOp, sim::SimContextNetOp,
                   sim::SimContextDriverOp, sim::SimContextEventOp,
                   sim::SimRefAllocOp>(&*splitIt))
          ++splitIt;
        if (splitIt != entry.end()) {
          loopHeader = entry.splitBlock(splitIt);
          OpBuilder b = OpBuilder::atBlockEnd(&entry);
          cf::BranchOp::create(b, unit.getLoc(), loopHeader);
        }
      }
      if (loopHeader) {
        SmallVector<sim::SimReturnOp> returns;
        unit.walk([&](sim::SimReturnOp ret) { returns.push_back(ret); });
        for (sim::SimReturnOp ret : returns) {
          OpBuilder b(ret);
          if (pubRefs.size() == 1) {
            sim::SimSuspendChangeOp::create(b, ret.getLoc(), pubRefs.front(),
                                            ValueRange{},
                                            schedule::ContinuationSiteAttr{},
                                            sim::EventRegionAttr{}, loopHeader);
          } else {
            SmallVector<int32_t> edges(
                pubRefs.size(), static_cast<int32_t>(sim::EdgeKind::Change));
            sim::SimSuspendAnyOp::create(b, ret.getLoc(), pubRefs,
                                         b.getDenseI32ArrayAttr(edges),
                                         schedule::ContinuationSiteAttr{},
                                         sim::EventRegionAttr{}, loopHeader);
          }
          ret.erase();
        }
      }
    }
    SmallVector<Block *> unitBlocks;
    for (Block &block : unit.getBody())
      unitBlocks.push_back(&block);
    rewriteBlocks(unit, unitBlocks);
  }
  for (auto &[waitOp, deps] : sensitiveWaits) {
    auto owner = waitOp->getParentOfType<sim::SimFuncOp>();
    if (!owner)
      continue;
    for (Value pubRef : gatherReaderPubRefs(owner, deps))
      waitOp = addWatchToSuspension(waitOp, pubRef);
    SmallVector<Block *> waitBlocks;
    llvm::DenseSet<Block *> visitedBlocks;
    SmallVector<Block *> worklist{waitOp->getSuccessor(0)};
    while (!worklist.empty()) {
      Block *block = worklist.pop_back_val();
      if (!visitedBlocks.insert(block).second)
        continue;
      waitBlocks.push_back(block);
      Operation *term = block->getTerminator();
      if (term && !sim::isSuspensionOp(term))
        for (Block *succ : term->getSuccessors())
          worklist.push_back(succ);
    }
    rewriteBlocks(owner, waitBlocks);
  }

  // The functions that these processes call read the copies too. The copies
  // hold the values of the time step from its first event on (16.5.1), but not
  // yet while the root initializer runs.
  auto collectCallees = [&](sim::SimFuncOp caller,
                            llvm::SetVector<Operation *> &callees) {
    unsigned next = callees.size();
    auto collect = [&](sim::SimFuncOp function) {
      function.walk([&](sim::SimCallOp call) {
        auto callee = functionsByName.lookup(call.getCallee());
        if (callee && !callee.getBody().empty())
          callees.insert(callee);
      });
    };
    collect(caller);
    for (; next != callees.size(); ++next)
      collect(cast<sim::SimFuncOp>(callees[next]));
  };
  llvm::SetVector<Operation *> initializers, readers;
  collectCallees(root, initializers);
  for (auto &[unit, deps] : sensitiveUnits)
    collectCallees(unit, readers);
  for (auto &[bind, deps] : eventObservers)
    if (auto evaluator = functionsByName.lookup(bind.getEvaluator()))
      collectCallees(evaluator, readers);
  for (Operation *reader : readers) {
    if (initializers.contains(reader))
      continue;
    auto function = cast<sim::SimFuncOp>(reader);
    SmallVector<Block *> blocks;
    for (Block &block : function.getBody())
      blocks.push_back(&block);
    rewriteBlocks(function, blocks);
  }

  // 4. An event control or a wait statement tests its expression again when a
  // sampled value in it changes (IEEE 1800-2023 9.4.2, 9.4.3, 16.5.1). The test
  // reads the Preponed value itself: the copy only starts it.
  auto bindSampledSource = [&](sim::SimFuncOp owner,
                               const SampledWakeSource &source) {
    OpBuilder b = OpBuilder::atBlockBegin(&owner.getBody().front());
    Value handle;
    if (source.kind == sim::CaptureKind::Net) {
      handle = sim::SimContextNetOp::create(
          b, owner.getLoc(), source.rootType, owner.getArgument(0),
          b.getI64IntegerAttr(source.descriptor));
    } else {
      handle = getPubRef(owner, source.descriptor,
                         cast<sim::RefType>(source.rootType).getElementType());
      if (Operation *def = handle.getDefiningOp())
        b.setInsertionPointAfter(def);
    }
    return replayProjection(b, owner.getLoc(), handle, source.projections);
  };
  llvm::DenseMap<Operation *, FlatSymbolRefAttr> presentEvaluators;
  std::function<FlatSymbolRefAttr(sim::SimFuncOp)> getPresentFunction =
      [&](sim::SimFuncOp fn) -> FlatSymbolRefAttr {
    if (auto found = presentEvaluators.find(fn.getOperation());
        found != presentEvaluators.end())
      return found->second;
    std::string name = (Twine(fn.getSymName()) + ".$present").str();
    uint64_t unitID = simlowering::stableCodeUnitID(name);
    while (codeUnitIDs.contains(unitID))
      unitID = simlowering::stableCodeUnitID(
          (Twine(name) + "." + Twine(unitID)).str());
    while (functionsByName.contains(name))
      name += "_";
    sim::SimCodeUnitDeclOp::create(declarationBuilder, fn.getLoc(), unitID,
                                   uint64_t{0}, fn.getEntryKind(),
                                   declarationBuilder.getStringAttr(name),
                                   declarationBuilder.getStringAttr(""),
                                   declarationBuilder.getUnitAttr());
    OpBuilder cloneBuilder(design.getContext());
    cloneBuilder.setInsertionPointAfter(fn);
    auto cloned = cast<sim::SimFuncOp>(cloneBuilder.clone(*fn.getOperation()));
    cloned.setSymName(name);
    cloned->setAttr("code_unit_id", cloneBuilder.getI64IntegerAttr(unitID));
    cloned->setAttr("internal", cloneBuilder.getUnitAttr());
    sim::set<sim::metadata::HierarchicalName>(
        cloned, cloneBuilder.getStringAttr(name));
    cloned.removeEffectSummaryAttr();
    cloned.removeFragmentAbiAttr();
    SymbolTable::setSymbolVisibility(cloned, SymbolTable::Visibility::Private);
    sim::mark<sim::metadata::Lowered>(cloned);
    codeUnitIDs.try_emplace(unitID, cloned.getOperation());
    functionsByName[name] = cloned;
    FlatSymbolRefAttr symRef = FlatSymbolRefAttr::get(context, name);
    presentEvaluators.try_emplace(fn.getOperation(), symRef);

    SmallVector<sim::SimSampledReadOp> sampledReads;
    SmallVector<sim::SimCallOp> calls;
    cloned.walk([&](Operation *op) {
      if (auto read = dyn_cast<sim::SimSampledReadOp>(op))
        sampledReads.push_back(read);
      else if (auto call = dyn_cast<sim::SimCallOp>(op))
        calls.push_back(call);
    });
    for (sim::SimSampledReadOp read : sampledReads) {
      OpBuilder rb(read);
      Value src = read.getSource();
      Value live = isa<sim::NetType>(src.getType())
                       ? sim::SimNetReadOp::create(rb, read.getLoc(),
                                                   read.getType(), src)
                             .getResult()
                       : sim::SimRefLoadOp::create(rb, read.getLoc(),
                                                   read.getType(), src)
                             .getResult();
      read.replaceAllUsesWith(live);
      read.erase();
    }
    for (sim::SimCallOp call : calls) {
      sim::SimFuncOp callee = functionsByName.lookup(call.getCallee());
      if (callee && observesOnlySamples(callee, functionsByName))
        call.setCalleeAttr(getPresentFunction(callee));
    }
    return symRef;
  };
  auto evaluatePresent = [&](OpBuilder &b, Location loc, sim::SimFuncOp owner,
                             sim::SimObserverBindOp bind) -> Value {
    sim::SimFuncOp evaluator = functionsByName.lookup(bind.getEvaluator());
    bool canInline =
        evaluator.getBody().hasOneBlock() &&
        evaluator.getNumArguments() == 1 + bind.getCaptures().size() &&
        llvm::none_of(evaluator.getBody().front(),
                      [](Operation &op) { return isa<sim::SimCallOp>(op); });
    if (canInline) {
      IRMapping mapping;
      mapping.map(evaluator.getArgument(0), owner.getArgument(0));
      for (auto [arg, capture] :
           llvm::zip(evaluator.getArguments().drop_front(), bind.getCaptures()))
        mapping.map(arg, capture);
      Value result;
      for (Operation &op : evaluator.getBody().front()) {
        if (auto read = dyn_cast<sim::SimSampledReadOp>(op)) {
          Value src = mapping.lookupOrDefault(read.getSource());
          Value live = isa<sim::NetType>(src.getType())
                           ? sim::SimNetReadOp::create(b, loc, read.getType(),
                                                       src)
                                 .getResult()
                           : sim::SimRefLoadOp::create(b, loc, read.getType(),
                                                       src)
                                 .getResult();
          mapping.map(read.getResult(), live);
          continue;
        }
        if (auto ret = dyn_cast<sim::SimReturnOp>(op)) {
          result = mapping.lookupOrDefault(ret.getOperands().front());
          break;
        }
        b.clone(op, mapping);
      }
      if (result)
        return result;
    }
    FlatSymbolRefAttr presentSym = getPresentFunction(evaluator);
    SmallVector<Value> args{owner.getArgument(0)};
    llvm::append_range(args, bind.getCaptures());
    return sim::SimCallOp::create(b, loc, bind.getType().getResultType(),
                                  presentSym, args, ArrayAttr{}, ArrayAttr{})
        .getResult(0);
  };
  for (sim::SimObserverBindOp bind : stepObservers) {
    auto owner = bind->getParentOfType<sim::SimFuncOp>();
    Value step = getPubRef(owner, stepID, i1Type);
    if (testAtStep(bind, step, functionsByName, bindSampledSource,
                   evaluatePresent))
      continue;
    needsEveryStep = true;
    SmallVector<Value> values(bind.getCaptures());
    values.push_back(step);
    bind.getValuesMutable().assign(values);
  }
  if (!needsEveryStep)
    everyStep.erase();
  for (auto &[bind, deps] : eventObservers) {
    auto owner = bind->getParentOfType<sim::SimFuncOp>();
    for (Value pubRef : gatherReaderPubRefs(owner, deps))
      bind.getValuesMutable().append(pubRef);
  }
  for (auto &[waitOp, deps] : conditionWaits) {
    auto owner = waitOp->getParentOfType<sim::SimFuncOp>();
    for (Value pubRef : gatherReaderPubRefs(owner, deps))
      waitOp = addWatchToSuspension(waitOp, pubRef);
  }
}

class TalosSimMaterializeClockedSamplesPass
    : public impl::TalosSimMaterializeClockedSamplesPassBase<
          TalosSimMaterializeClockedSamplesPass> {
public:
  void runOnOperation() override {
    sim::SimDesignOp design = getOperation();
    auto inputs = getCachedParentAnalysis<simlowering::UnitLoweringInputs>(
        design->getParentOfType<ModuleOp>());
    if (!inputs) {
      design.emitError("clocked sample materialization requires "
                       "talos-sim-prepare-unit-lowering");
      return signalPassFailure();
    }
    if (failed(simlowering::materializeCovergroupClockingSamplers(
            design, inputs->get()))) {
      signalPassFailure();
      return;
    }
    // Functional expressions can call ordinary code units before their
    // constructor/sample helpers exist. Prepare keeps those callees alive
    // through the early SymbolDCE with references on the root. Every semantic
    // call has now become an executable symbol use, so release that temporary
    // inventory before the ordinary post-lowering DCE and inliner.
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>())
      cov::remove<cov::RetainedSymbols>(function);
    bool invalid = false;
    // Requests only set attributes, so the design's symbols, indexed at the
    // first request, stay as indexed.
    std::optional<SymbolTable> symbols;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      auto propagateObserverRequest = [&](schedule::Field requestName,
                                          schedule::Field targetName,
                                          StringRef kind) {
        auto requests = schedule::get<ArrayAttr>(function, requestName);
        if (!requests)
          return;
        bool requestInvalid = false;
        for (Attribute request : requests) {
          auto evaluatorRef = dyn_cast<FlatSymbolRefAttr>(request);
          if (!evaluatorRef) {
            function.emitError()
                << "concurrent " << kind
                << " observer request is not a flat symbol reference";
            requestInvalid = invalid = true;
            continue;
          }
          if (!symbols)
            symbols.emplace(design);
          auto evaluator =
              symbols->lookup<sim::SimFuncOp>(evaluatorRef.getAttr());
          if (!evaluator) {
            function.emitError()
                << "concurrent " << kind << " observer evaluator "
                << evaluatorRef << " is missing";
            requestInvalid = invalid = true;
            continue;
          }
          schedule::set(evaluator, targetName,
                        UnitAttr::get(design.getContext()));
          ::talos::schedule::set<::talos::schedule::Field::DetachedControls>(
              evaluator, UnitAttr::get(design.getContext()));
        }
        if (!requestInvalid)
          schedule::remove(function, requestName);
      };
      propagateObserverRequest(
          simlowering::concurrentCancelObserverRequestAttrName,
          ::talos::schedule::Field::ConcurrentCancelObserver, "cancel");
      propagateObserverRequest(
          simlowering::concurrentAbortObserverRequestAttrName,
          ::talos::schedule::Field::ConcurrentAbortObserver, "abort");
    }
    if (invalid) {
      signalPassFailure();
      return;
    }

    sim::SimFuncOp root;
    struct ClockingOutputTracker {
      Type type;
      DictionaryAttr capture;
      uint64_t width;
      sim::EdgeKind edge;
      Location location;
    };
    SmallVector<ClockingOutputTracker> clockingOutputTrackers;
    llvm::DenseSet<Attribute> clockingOutputTrackerKeys;
    llvm::StringMap<SmallVector<sim::SimFuncOp, 2>> planGroups;
    for (sim::SimFuncOp function :
         design.getBody().front().getOps<sim::SimFuncOp>()) {
      if (function.getEntryKind() == sim::EntryKind::RootInitializer)
        root = function;
      auto trackClock = [&](auto current) {
        Type type = current.getClock().getType();
        if (!isa<sim::RefType, sim::NetType>(type)) {
          current.emitError(
              "static clocking-output tracker requires storage or net clock");
          invalid = true;
          return;
        }
        // A query through a virtual interface may name the clock of any
        // instance; track each one from time zero (IEEE 1800-2023 14.16).
        // Another clock may be a part of a variable that a modport expression
        // names (25.5.4).
        auto argument = dyn_cast<BlockArgument>(current.getClock());
        DictionaryAttr view =
            argument && argument.getOwner() == &function.getBody().front()
                ? function.getArgAttrDict(argument.getArgNumber())
                : DictionaryAttr{};
        if (view &&
            !view.contains(sim::metadata::DescriptorRootType::getNameStr()))
          view = {};
        OpBuilder attrBuilder(design.getContext());
        for (int64_t descriptor : current.getDescriptors()) {
          DictionaryAttr capture =
              view ? view
                   : simlowering::captureMetadata(
                         attrBuilder,
                         isa<sim::NetType>(type) ? sim::CaptureKind::Net
                                                 : sim::CaptureKind::Storage,
                         descriptor);
          Attribute key = ArrayAttr::get(
              design.getContext(),
              {TypeAttr::get(type), capture,
               IntegerAttr::get(IntegerType::get(design.getContext(), 64),
                                current.getWidth()),
               IntegerAttr::get(IntegerType::get(design.getContext(), 32),
                                static_cast<uint32_t>(current.getEdge()))});
          if (!clockingOutputTrackerKeys.insert(key).second)
            continue;
          clockingOutputTrackers.push_back({type, capture, current.getWidth(),
                                            current.getEdge(),
                                            current.getLoc()});
        }
      };
      function.walk(
          [&](sim::SimClockingOutputCurrentOp current) { trackClock(current); });
      function.walk([&](sim::SimClockingBlockEventPendingOp pending) {
        trackClock(pending);
      });
      function.walk([&](sim::SimClockingBlockEventOccurredOp occurred) {
        trackClock(occurred);
      });
      auto plan =
          ::talos::schedule::get<::talos::schedule::Field::ClockedSamplePlan>(
              function);
      auto key = plan ? plan.getKey() : StringAttr{};
      if (key)
        planGroups[key.getValue()].push_back(function);
    }
    if (invalid) {
      signalPassFailure();
      return;
    }
    llvm::DenseMap<uint64_t, Operation *> codeUnitIDs;
    for (sim::SimCodeUnitDeclOp declaration :
         design.getBody().front().getOps<sim::SimCodeUnitDeclOp>())
      codeUnitIDs.try_emplace(declaration.getId(), declaration);
    SmallVector<sim::SimFuncOp> samplers;
    if (!planGroups.empty() || !clockingOutputTrackers.empty()) {
      if (!root || root.getBody().empty() ||
          !root.getBody().front().getTerminator()) {
        design.emitError(
            "alternate-clock samplers require one root initializer");
        signalPassFailure();
        return;
      }

      SmallVector<StringRef> keys;
      keys.reserve(planGroups.size());
      for (const auto &entry : planGroups)
        keys.push_back(entry.getKey());
      llvm::sort(keys);

      OpBuilder rootBuilder(root.getBody().front().getTerminator());
      Value context = root.getBody().front().getArgument(0);
      for (const ClockingOutputTracker &tracker : clockingOutputTrackers) {
        FailureOr<Value> clock = simlowering::bindSignalCapture(
            rootBuilder, tracker.location, tracker.type, tracker.capture,
            context);
        if (failed(clock))
          return signalPassFailure();
        sim::SimClockingOutputTrackOp::create(
            rootBuilder, tracker.location, *clock, tracker.edge, tracker.width);
      }
      if (!planGroups.empty()) {
        // A sampler waits before any other process runs, so that it also
        // samples at a clocking event of time zero (IEEE 1800-2023 14.13).
        auto spawns = root.getBody().front().getOps<sim::SimSpawnOp>();
        if (!spawns.empty())
          rootBuilder.setInsertionPoint(*spawns.begin());
        llvm::DenseMap<int64_t, StringAttr> sampleBlocks;
        for (auto storage :
             design.getBody().front().getOps<sim::SimStorageDeclOp>())
          if (auto block =
                  sim::get<sim::metadata::ClockingSampleBlock>(storage))
            sampleBlocks[storage.getId()] = block;
        llvm::StringMap<SamplePublisher> publishers;
        OpBuilder declarationBuilder(&design.getBody().front(),
                                     design.getBody().front().begin());
        for (StringRef key : keys) {
          SmallVector<sim::SimFuncOp, 2> &group = planGroups[key];
          llvm::sort(group, [](sim::SimFuncOp lhs, sim::SimFuncOp rhs) {
            return lhs.getSymName() < rhs.getSymName();
          });
          sim::SimFuncOp sampler = group.front();
          auto plan = ::talos::schedule::get<
              ::talos::schedule::Field::ClockedSamplePlan>(sampler);
          auto id = plan.getId();
          auto hierarchy = plan.getHierarchy();
          if (!id || !id.getValue().isStrictlyPositive() || !hierarchy) {
            sampler.emitError("malformed alternate-clock sample plan");
            invalid = true;
            continue;
          }
          uint64_t codeUnitID = id.getValue().getZExtValue();
          bool compatible = true;
          ArrayRef<sim::SimFuncOp> duplicates(group);
          for (sim::SimFuncOp duplicate : duplicates.drop_front()) {
            auto duplicatePlan = ::talos::schedule::get<
                ::talos::schedule::Field::ClockedSamplePlan>(duplicate);
            compatible &=
                duplicate.getFunctionType() == sampler.getFunctionType();
            compatible &= duplicatePlan && duplicatePlan.getId() == id;
            if (duplicate.getNumArguments() == sampler.getNumArguments())
              for (unsigned index = 0; index != sampler.getNumArguments();
                   ++index)
                compatible &= duplicate.getArgAttrDict(index) ==
                              sampler.getArgAttrDict(index);
          }
          if (!compatible) {
            sampler.emitError()
                << "incompatible duplicate alternate-clock sampler plan '"
                << key << "'";
            invalid = true;
            continue;
          }
          if (std::optional<SamplePublisher> publisher =
                  matchSamplePublisher(sampler, sampleBlocks)) {
            auto [leader, first] =
                publishers.try_emplace(publisher->event, *publisher);
            if (!first) {
              for (sim::SimFuncOp duplicate : duplicates.drop_front())
                duplicate.erase();
              mergeSamplePublisher(leader->second, *publisher);
              continue;
            }
          }
          auto [collision, inserted] =
              codeUnitIDs.try_emplace(codeUnitID, sampler.getOperation());
          if (!inserted) {
            sampler.emitError()
                << "alternate-clock sampler code-unit ID collision for plan '"
                << key << "'";
            collision->second->emitRemark("colliding code unit is here");
            invalid = true;
            continue;
          }
          for (sim::SimFuncOp duplicate : duplicates.drop_front())
            duplicate.erase();
          sampler->setAttr("code_unit_id", id);
          ::talos::schedule::remove<
              ::talos::schedule::Field::ClockedSamplePlan>(sampler);
          sim::SimCodeUnitDeclOp::create(
              declarationBuilder, sampler.getLoc(), codeUnitID, uint64_t{0},
              sim::EntryKind::Always, hierarchy,
              declarationBuilder.getStringAttr("alternate-clock sampler"),
              declarationBuilder.getUnitAttr());
          samplers.push_back(sampler);
        }
        if (samplers.size() > 1) {
          SymbolTable functions(design);
          orderEndSamplers(samplers, functions);
        }
        for (sim::SimFuncOp sampler : samplers) {
          SmallVector<Value> operands{context};
          for (unsigned index = 1; index < sampler.getNumArguments(); ++index) {
            DictionaryAttr attrs = sampler.getArgAttrDict(index);
            auto kind =
                attrs ? dyn_cast_or_null<sim::CaptureKindAttr>(
                            attrs.get(sim::metadata::CaptureKind::getNameStr()))
                      : sim::CaptureKindAttr{};
            auto descriptor =
                attrs ? attrs.getAs<IntegerAttr>(
                            sim::metadata::DescriptorId::getNameStr())
                      : IntegerAttr{};
            Type type = sampler.getArgumentTypes()[index];
            Value value;
            if (kind && descriptor &&
                (kind.getValue() == sim::CaptureKind::Storage ||
                 kind.getValue() == sim::CaptureKind::Net))
              value = simlowering::bindSignalCapture(
                          rootBuilder, sampler.getLoc(), type, attrs, context)
                          .value_or(Value{});
            else if (kind && descriptor &&
                     kind.getValue() == sim::CaptureKind::Event)
              value = sim::SimContextEventOp::create(
                  rootBuilder, sampler.getLoc(), type, context, descriptor);
            if (!value) {
              sampler.emitError()
                  << "alternate-clock sampler argument #" << index
                  << " is not a direct storage, net, or event descriptor "
                     "capture";
              invalid = true;
              break;
            }
            operands.push_back(value);
          }
          if (operands.size() != sampler.getNumArguments())
            continue;
          sim::SimSpawnOp::create(rootBuilder, sampler.getLoc(),
                                  sampler.getSymNameAttr(), operands,
                                  ArrayAttr{}, ArrayAttr{});
        }
      }
    }
    if (!invalid && failed(materializeManagedHistories(design, root)))
      return signalPassFailure();
    if (!invalid)
      materializeSampledWakeups(design, root, codeUnitIDs, invalid);
    if (invalid)
      signalPassFailure();
  }
};

} // namespace
} // namespace talos
