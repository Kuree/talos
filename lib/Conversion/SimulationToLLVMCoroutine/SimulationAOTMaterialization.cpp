//===- SimulationAOTMaterialization.cpp - Native AOT LLVM plan --------===//

#include "../SimulationToSchedule/NativeRankTrial.h"
#include "NativeHandleChain.h"
#include "NativeRuntimeCalls.h"
#include "NativeStateAccess.h"
#include "SimulationAOTPlanning.h"
#include "SimulationEvalNBAQueue.h"
#include "SimulationEvalReadySet.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Analysis/ParallelWalk.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleAttrs.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Conversion/RuntimeToLLVM.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/SymbolTable.h"
#include "mlir/Interfaces/CallInterfaces.h"
#include "mlir/Interfaces/LoopLikeInterface.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SetVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"
#include "llvm/ADT/TypeSwitch.h"
#include "llvm/IR/DataLayout.h"
#include <functional>
#include <map>
#include <numeric>

using namespace mlir;

namespace talos::detail {

// The runtime calls the coordinator itself on its own routes: a transient
// handoff while VPI or a procedural force holds the calendar, or a slot the
// runtime runs. An owner that needs a runtime checkpoint returns
// TALOS_RT_AOT_GENERATED_CHECKPOINT with its activation in the checkpoint
// globals, which only generated code reads. Queue it there as the run loop
// does, so the runtime runs the activation (IEEE 1800-2023 4.5, 9.4.2); a
// generated caller the status reaches queues the same activation again. The
// run loop keeps calling the coordinator.
static FailureOr<StringRef> makeRuntimeCoordinatorEntry(ModuleOp module) {
  constexpr StringLiteral name = "__talos_eval_dispatch_entry_v1";
  if (module.lookupSymbol<LLVM::LLVMFuncOp>(name))
    return StringRef(name);
  if (failed(materializeEvalCheckpointHandoffGlobals(module)))
    return failure();
  MLIRContext *context = module.getContext();
  OpBuilder builder = OpBuilder::atBlockEnd(module.getBody());
  Location location = module.getLoc();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  auto entry = LLVM::LLVMFuncOp::create(
      builder, location, name,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false));
  entry->setAttr("passthrough",
                 builder.getArrayAttr({builder.getStringAttr("noinline"),
                                       builder.getStringAttr("cold")}));
  Block *body = entry.addEntryBlock(builder);
  Block *queue = new Block, *done = new Block;
  entry.getBody().push_back(queue);
  entry.getBody().push_back(done);
  done->addArgument(i32, location);
  builder.setInsertionPointToStart(body);
  Value state = body->getArgument(0), runtime = body->getArgument(1);
  Value status =
      LLVM::CallOp::create(builder, location, TypeRange{i32},
                           SymbolRefAttr::get(context, evalDispatchName),
                           ValueRange{state, runtime})
          .getResult();
  Value checkpoint = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::eq, status,
      llvmConstant(builder, location, i32, TALOS_RT_AOT_GENERATED_CHECKPOINT));
  cf::CondBranchOp::create(builder, location, checkpoint, queue, ValueRange{},
                           done, ValueRange{status});
  builder.setInsertionPointToStart(queue);
  auto load = [&](StringRef global, Type type, unsigned alignment) -> Value {
    return LLVM::LoadOp::create(
        builder, location, type,
        LLVM::AddressOfOp::create(builder, location, pointer, global),
        alignment);
  };
  Value actor = load(evalCheckpointActorName, i32, 4);
  Value continuation = load(evalCheckpointContinuationName, i32, 4);
  Value callback = load(evalCheckpointCallbackName, pointer, 8);
  Value queued =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(
              context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
          ValueRange{runtime, actor, continuation, callback})
          .getResult();
  Value ok =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq, queued,
                            llvmConstant(builder, location, i32, TALOS_RT_OK));
  Value result = arith::SelectOp::create(builder, location, ok, status, queued);
  cf::BranchOp::create(builder, location, done, ValueRange{result});
  builder.setInsertionPointToStart(done);
  LLVM::ReturnOp::create(builder, location, done->getArgument(0));
  return StringRef(name);
}

static uint32_t fanoutRoute(const talos_rt_static_fanout_entry &entry) {
  return entry.reserved & TALOS_RT_FANOUT_ROUTE_MASK;
}

// Adjacent logical samples can occupy native byte or word containers while
// still having their own Preponed bounds. Project all lanes in one load,
// masking the private tail of each field in both the value and X/Z planes.
static size_t emitSampledRun(OpBuilder &builder, Location loc, Value source,
                             Value destination,
                             ArrayRef<SampledRangeInfo> ranges) {
  const auto &first = ranges.front();
  unsigned bytes = (first.bitWidth + 7) / 8;
  if (first.sourceBitOffset % 8 || first.bitWidth >= 64 ||
      !llvm::isPowerOf2_32(bytes) || first.bitWidth == bytes * 8)
    return 0;
  size_t count = 1;
  while (count < ranges.size()) {
    const auto &next = ranges[count];
    if (next.bitWidth != first.bitWidth ||
        next.sourceBitOffset != first.sourceBitOffset + count * bytes * 8 ||
        next.snapshotByteOffset != first.snapshotByteOffset + count * bytes)
      break;
    ++count;
  }
  if (count < 2)
    return 0;
  auto element = builder.getIntegerType(bytes * 8);
  auto low = builder.getIntegerAttr(
      element, APInt::getLowBitsSet(bytes * 8, first.bitWidth));
  for (size_t i = 0; i != count;) {
    unsigned lanes = llvm::bit_floor(std::min<size_t>(16 / bytes, count - i));
    Type type = element;
    Attribute mask = low;
    if (lanes > 1) {
      auto vector = VectorType::get({int64_t(lanes)}, element);
      type = vector;
      mask = DenseElementsAttr::get(vector, low);
    }
    Value from =
        byteGEP(builder, loc, source, first.sourceBitOffset / 8 + i * bytes);
    Value to = byteGEP(builder, loc, destination,
                       first.snapshotByteOffset + i * bytes);
    Value value = LLVM::LoadOp::create(builder, loc, type, from, 1);
    Value masked = LLVM::AndOp::create(
        builder, loc, value,
        LLVM::ConstantOp::create(builder, loc, type, cast<TypedAttr>(mask)));
    LLVM::StoreOp::create(builder, loc, masked, to, 1);
    i += lanes;
  }
  return count;
}

// IEEE 1800-2023 4.4.2.1 and 16.5.1. A shared clock enters the same
// Preponed region as the runtime. The execution descriptor fixes every
// source and destination byte, so a bounded plan can compile the gather.
static FailureOr<LLVM::LLVMFuncOp> makePeriodicSampleCopy(ModuleOp module,
                                                          uint64_t stateBits) {
  if (!module.lookupSymbol("__talos_execution_descriptor_v1"))
    return LLVM::LLVMFuncOp{};
  auto ranges = getSampledRangeLayout(module, stateBits);
  if (failed(ranges))
    return failure();
  if (ranges->empty())
    return LLVM::LLVMFuncOp{};
  uint64_t budget = schedule::getMaxInlineOperations(module);
  for (const auto &range : *ranges) {
    uint64_t pieces = range.sourceBitOffset % 8 ? 1 + (range.bitWidth - 1) / 64
                                                : 1 + (range.bitWidth % 8 != 0);
    if (pieces > budget / 8)
      return LLVM::LLVMFuncOp{};
    budget -= pieces * 8;
  }
  OpBuilder builder = OpBuilder::atBlockEnd(module.getBody());
  auto loc = module.getLoc();
  Type ptr = LLVM::LLVMPointerType::get(module.getContext());
  auto copy = LLVM::LLVMFuncOp::create(
      builder, loc, "__talos_sampled_plane_copy_v1",
      LLVM::LLVMFunctionType::get(LLVM::LLVMVoidType::get(module.getContext()),
                                  {ptr, ptr}),
      LLVM::Linkage::Internal);
  Block *entry = copy.addEntryBlock(builder);
  builder.setInsertionPointToStart(entry);
  for (size_t index = 0; index < ranges->size();) {
    size_t copied = emitSampledRun(
        builder, loc, entry->getArgument(0), entry->getArgument(1),
        ArrayRef<SampledRangeInfo>(*ranges).drop_front(index));
    if (copied) {
      index += copied;
      continue;
    }
    const auto &range = (*ranges)[index++];
    uint64_t bit = 0;
    if (range.sourceBitOffset % 8 == 0 && range.bitWidth >= 8) {
      uint64_t bytes = range.bitWidth / 8;
      LLVM::MemcpyOp::create(
          builder, loc,
          byteGEP(builder, loc, entry->getArgument(1),
                  range.snapshotByteOffset),
          byteGEP(builder, loc, entry->getArgument(0),
                  range.sourceBitOffset / 8),
          llvmConstant(builder, loc, builder.getI64Type(), bytes), false);
      bit = bytes * 8;
    }
    while (bit < range.bitWidth) {
      unsigned width = std::min<uint64_t>(64, range.bitWidth - bit);
      unsigned shift = range.sourceBitOffset % 8;
      auto span = builder.getIntegerType(((width + shift + 7) / 8) * 8);
      auto output = builder.getIntegerType(((width + 7) / 8) * 8);
      Value source = byteGEP(builder, loc, entry->getArgument(0),
                             (range.sourceBitOffset + bit) / 8);
      Value value = LLVM::LoadOp::create(builder, loc, span, source, 1);
      if (shift)
        value = arith::ShRUIOp::create(builder, loc, value,
                                       llvmConstant(builder, loc, span, shift));
      value = resizeNativeInteger(builder, loc, value, output);
      if (width % 8)
        value = arith::AndIOp::create(
            builder, loc, value,
            llvmConstant(builder, loc, output, (uint64_t{1} << width) - 1));
      Value target = byteGEP(builder, loc, entry->getArgument(1),
                             range.snapshotByteOffset + bit / 8);
      LLVM::StoreOp::create(builder, loc, value, target, 1);
      bit += width;
    }
  }
  LLVM::ReturnOp::create(builder, loc, ValueRange{});
  return copy;
}

// Publish a run of equal one-bit port values with no intervening observer.
// The caller flushes a run before each runtime transition. All names and the
// physical driver bits remain available to an arbitrary VPI lookup (4.10).
static void emitClockViewRun(OpBuilder &b, ModuleOp module, Location loc,
                             const Twine &name, Value level,
                             const llvm::MapVector<uint64_t, uint8_t> &bytes) {
  if (bytes.empty())
    return;
  Type i8 = b.getI8Type(), i64 = b.getI64Type();
  Type pointer = LLVM::LLVMPointerType::get(b.getContext());
  Value ones = llvmConstant(b, loc, i8, 255);
  Value fill =
      arith::SelectOp::create(b, loc, level, ones, llvmConstant(b, loc, i8, 0));
  auto store = [&](Value offset, uint64_t fixed, Value mask) {
    auto plane = schedule::StatePlane::Value;
    Value old = schedule::NativeStateLoadOp::create(b, loc, i8, plane, offset,
                                                    fixed, 1);
    Value changed = arith::AndIOp::create(
        b, loc, mask, arith::XOrIOp::create(b, loc, old, fill));
    schedule::NativeStateStoreOp::create(
        b, loc, arith::XOrIOp::create(b, loc, old, changed), plane, offset,
        fixed, 1);
  };
  // Small runs fit inline. A long run reuses one loop over byte offsets and
  // bit masks. Very large offsets keep their full, unencoded representation.
  if (bytes.size() < 8 || llvm::any_of(bytes, [](const auto &entry) {
        return entry.first > (UINT64_MAX >> 8);
      })) {
    for (auto [offset, mask] : bytes)
      store(Value{}, offset, llvmConstant(b, loc, i8, mask));
    return;
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos periodic alias byte run: bytes=" << bytes.size()
                 << '\n';
  SmallVector<uint64_t> rows;
  for (auto [offset, mask] : bytes)
    rows.push_back((offset << 8) | mask);
  auto table = makeConstantGlobal(
      module, loc, LLVM::LLVMArrayType::get(i64, rows.size()), name.str(),
      LLVM::Linkage::Internal, 8,
      DenseElementsAttr::get(
          RankedTensorType::get({static_cast<int64_t>(rows.size())}, i64),
          ArrayRef(rows)));
  Value base = LLVM::AddressOfOp::create(b, loc, pointer, table.getSymName());
  Region *region = b.getInsertionBlock()->getParent();
  Block *loop = new Block, *done = new Block;
  region->push_back(loop);
  region->push_back(done);
  Value cursor = loop->addArgument(i64, loc);
  cf::BranchOp::create(b, loc, loop, ValueRange{llvmConstant(b, loc, i64, 0)});
  b.setInsertionPointToStart(loop);
  Value ptr =
      LLVM::GEPOp::create(b, loc, pointer, i64, base, ValueRange{cursor});
  Value row = LLVM::LoadOp::create(b, loc, i64, ptr, 8);
  Value offset =
      arith::ShRUIOp::create(b, loc, row, llvmConstant(b, loc, i64, 8));
  store(offset, 0, LLVM::TruncOp::create(b, loc, i8, row));
  Value next =
      arith::AddIOp::create(b, loc, cursor, llvmConstant(b, loc, i64, 1));
  Value more = arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ult, next,
                                     llvmConstant(b, loc, i64, rows.size()));
  cf::CondBranchOp::create(b, loc, more, loop, ValueRange{next}, done,
                           ValueRange{});
  b.setInsertionPointToStart(done);
}

static constexpr StringLiteral nbaDirtyRootsName =
    "__talos_aot_nba_dirty_roots_v1";
static constexpr StringLiteral nbaDirtySummaryName =
    "__talos_aot_nba_dirty_summary_v1";

// Generated and runtime captures share a summary and leaf bit for each NBA
// root. The coordinator consults these at the Active/Inactive to NBA cut.
static void markPendingNBARoot(OpBuilder &builder, Location loc,
                               uint32_t root) {
  Type i64 = builder.getI64Type();
  auto mark = [&](schedule::NBAIndex index, uint32_t bit) {
    Value prior = loadNBAIndex(builder, loc, index, bit / 64, root,
                               /*canonicalCapture=*/true);
    Value mask = llvmConstant(builder, loc, i64, uint64_t{1} << (bit % 64));
    storeNBAIndex(builder, loc, arith::OrIOp::create(builder, loc, prior, mask),
                  index, bit / 64, root, /*canonicalCapture=*/true);
  };
  mark(schedule::NBAIndex::DirtyRoots, root);
  mark(schedule::NBAIndex::DirtySummary, root / 64);
}

static Value wholeNBAField(OpBuilder &builder, Location loc, StringRef bank,
                           StringRef field) {
  return LLVM::AddressOfOp::create(
      builder, loc, LLVM::LLVMPointerType::get(builder.getContext()),
      (Twine(bank) + "." + field).str());
}

// A two-state bank has no X/Z words: its slot passes no unknown array, which
// the runtime accepts only in a two-state executable and reads as zero.
static std::string makeWholeNBASlot(ModuleOp module, Location loc,
                                    Type slotType, StringRef bank,
                                    uint64_t width, bool twoState) {
  Type storage = LLVM::LLVMArrayType::get(slotType, 1);
  std::string name = (Twine(bank) + ".slot").str();
  makeConstantGlobal(
      module, loc, storage, name, LLVM::Linkage::Internal, 8,
      [&](OpBuilder &init) {
        Value entry = LLVM::ZeroOp::create(init, loc, slotType);
        unsigned index = 0;
        for (StringRef field :
             {"offset", "value", "unknown", "valid", "transient"})
          entry = insertValue(
              init, loc, entry,
              twoState && field == "unknown"
                  ? LLVM::ZeroOp::create(
                        init, loc, LLVM::LLVMPointerType::get(init.getContext()))
                        .getResult()
                  : wholeNBAField(init, loc, bank, field),
              index++);
        entry =
            insertValue(init, loc, entry,
                        llvmConstant(init, loc, init.getI64Type(),
                                     TALOS_RT_NBA_SLOT_WHOLE_CHANGE | width),
                        index);
        return Value(LLVM::InsertValueOp::create(
            init, loc, LLVM::ZeroOp::create(init, loc, storage), entry,
            ArrayRef<int64_t>{0}));
      });
  return name;
}

// Preserve the current image until NBA. On the first write a stable source
// can supply its exact comparison against CURRENT. After a second write the
// stored mask instead describes transitions *between captures*, so both a
// cold interposed writer and the barrier may compare against their own image.
// A two-state bank captures no X/Z bits: a two-state executable simulates
// every variable as a 2-state type, which holds no X or Z (IEEE 1800-2023
// 6.11.2).
static void emitWholeNBACapture(OpBuilder &builder, Operation *nbaStage,
                                StringRef bank, uint32_t root, unsigned width,
                                Value enabled, Value source,
                                Value sourceUnknown,
                                ArrayRef<Value> initialChanges, bool twoState) {
  Location loc = nbaStage->getLoc();
  Type scalar = IntegerType::get(builder.getContext(), width);
  Type i32 = builder.getI32Type();
  Block *before = nbaStage->getBlock();
  Block *after = before->splitBlock(nbaStage->getIterator());
  auto newBlock = [&] {
    Block *next = new Block;
    after->getParent()->getBlocks().insert(after->getIterator(), next);
    return next;
  };
  Block *stage = newBlock(), *rewrite = newBlock(), *save = newBlock();
  builder.setInsertionPointToEnd(before);
  cf::CondBranchOp::create(builder, loc, enabled, stage, after);
  builder.setInsertionPointToStart(stage);
  Value values = wholeNBAField(builder, loc, bank, "value");
  Value unknowns =
      twoState ? Value() : wholeNBAField(builder, loc, bank, "unknown");
  Value value = LLVM::LoadOp::create(builder, loc, scalar, source, 1);
  Value unknown;
  if (unknowns)
    unknown = sourceUnknown ? Value(LLVM::LoadOp::create(builder, loc, scalar,
                                                         sourceUnknown, 1))
                            : Value(LLVM::ZeroOp::create(builder, loc, scalar));
  Value validity = wholeNBAField(builder, loc, bank, "valid");
  Value prior = LLVM::LoadOp::create(builder, loc, i32, validity, 4);
  Value pending =
      arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne, prior,
                            llvmConstant(builder, loc, i32, 0));
  Block *first = initialChanges.empty() ? save : newBlock();
  cf::CondBranchOp::create(builder, loc, pending, rewrite, first);
  if (first != save) {
    builder.setInsertionPointToStart(first);
    Value changes = wholeNBAField(builder, loc, bank, "transient");
    for (auto [i, delta] : llvm::enumerate(initialChanges))
      LLVM::StoreOp::create(builder, loc, delta,
                            byteGEP(builder, loc, changes, 8 * uint64_t(i)), 8);
    cf::BranchOp::create(builder, loc, save);
  }
  builder.setInsertionPointToStart(rewrite);
  auto difference = [&](Value next, Value address) {
    return LLVM::XOrOp::create(
        builder, loc, next,
        LLVM::LoadOp::create(builder, loc, scalar, address, 8));
  };
  Value delta = difference(value, values);
  if (unknowns)
    delta = LLVM::OrOp::create(builder, loc, delta,
                               difference(unknown, unknowns));
  Value transients = wholeNBAField(builder, loc, bank, "transient");
  Value rewritten = arith::CmpIOp::create(
      builder, loc, arith::CmpIPredicate::eq, prior,
      llvmConstant(builder, loc, i32, TALOS_RT_NBA_WHOLE_REWRITTEN));
  Value storedChanges =
      LLVM::LoadOp::create(builder, loc, scalar, transients, 8);
  Value previousChanges =
      LLVM::SelectOp::create(builder, loc, rewritten, storedChanges,
                             LLVM::ZeroOp::create(builder, loc, scalar));
  LLVM::StoreOp::create(
      builder, loc, LLVM::OrOp::create(builder, loc, delta, previousChanges),
      transients, 8);
  cf::BranchOp::create(builder, loc, save);
  builder.setInsertionPointToStart(save);
  LLVM::StoreOp::create(builder, loc, value, values, 8);
  if (unknowns)
    LLVM::StoreOp::create(builder, loc, unknown, unknowns, 8);
  uint32_t firstState = initialChanges.empty() ? TALOS_RT_NBA_WHOLE_PENDING
                                               : TALOS_RT_NBA_WHOLE_COMPARED;
  Value rewrittenState =
      llvmConstant(builder, loc, i32, TALOS_RT_NBA_WHOLE_REWRITTEN);
  LLVM::StoreOp::create(
      builder, loc,
      LLVM::SelectOp::create(builder, loc, pending, rewrittenState,
                             llvmConstant(builder, loc, i32, firstState)),
      validity, 4);
  markPendingNBARoot(builder, loc, root);
  cf::BranchOp::create(builder, loc, after);
}

using GeneratedTransitionRange =
    std::tuple<uint32_t, uint64_t, uint64_t, unsigned>;

static std::optional<uint64_t> constantU64(Value value) {
  IntegerAttr integer;
  if (auto constant = value.getDefiningOp<LLVM::ConstantOp>())
    integer = dyn_cast<IntegerAttr>(constant.getValue());
  else if (auto constant = value.getDefiningOp<arith::ConstantOp>())
    integer = dyn_cast<IntegerAttr>(constant.getValue());
  return integer ? std::optional<uint64_t>{integer.getValue().getZExtValue()}
                 : std::nullopt;
}

static bool
isGeneratedEvalBody(sim::SimFuncOp function,
                    const llvm::StringSet<> *selectedRawBodies = nullptr) {
  if (selectedRawBodies && !selectedRawBodies->contains(function.getSymName()))
    return false;
  return !::talos::schedule::has<evalRuntimeNBARequiredAttr>(function) &&
         (::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
              function) ||
          ::talos::schedule::has<
              ::talos::schedule::Field::EvalPathKnownPredicate>(function) ||
          ::talos::schedule::has<
              ::talos::schedule::Field::EvalSelectedTwoState>(function));
}

static SmallVector<sim::SimFuncOp> collectGeneratedEvalCallClosure(
    ModuleOp module, const llvm::StringSet<> *selectedRawBodies = nullptr) {
  // This walk does not mutate symbols. Index each owning design once instead
  // of scanning all code units for every edge of the generated call graph.
  SymbolTableCollection symbolTables;
  SmallVector<sim::SimFuncOp> closure;
  SmallVector<sim::SimFuncOp> pending;
  llvm::SmallPtrSet<Operation *, 16> visited;
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        if (isGeneratedEvalBody(function, selectedRawBodies))
          pending.push_back(function);
      });
  while (!pending.empty()) {
    sim::SimFuncOp function = pending.pop_back_val();
    if (!visited.insert(function.getOperation()).second)
      continue;
    closure.push_back(function);
    sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
    function.walk([&](Operation *operation) {
      if (!design)
        return;
      StringRef calleeName;
      if (auto call = dyn_cast<sim::SimCallOp>(operation))
        calleeName = call.getCallee();
      else if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
        if (!call.getCallee())
          return;
        calleeName = *call.getCallee();
      } else {
        return;
      }
      if (sim::SimFuncOp callee = symbolTables.lookupSymbolIn<sim::SimFuncOp>(
              design, StringAttr::get(module.getContext(), calleeName)))
        pending.push_back(callee);
    });
  }
  return closure;
}

static FailureOr<SmallVector<GeneratedTransitionRange>>
collectGeneratedTransitionRanges(ModuleOp module,
                                 ArrayRef<NativeDirectFragment> fragments,
                                 const NativeStateLayout &stateLayout,
                                 const llvm::StringSet<> *selectedRawBodies) {
  SmallVector<GeneratedTransitionRange> ranges;
  LogicalResult valid = success();
  for (sim::SimFuncOp function :
       collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
    if (failed(valid))
      break;
    unsigned directFragment = UINT_MAX;
    if (auto identity = ::talos::schedule::get<
            ::talos::schedule::Field::EvalDirectFragment>(function);
        identity && identity.getInt() >= 0 &&
        static_cast<uint64_t>(identity.getInt()) < fragments.size())
      directFragment = static_cast<unsigned>(identity.getUInt());
    function.walk([&](schedule::NativeTransitionOp call) {
      if (failed(valid))
        return;
      uint64_t staticState = call.getStaticState();
      std::optional<uint64_t> lowBit = constantU64(call.getOffset());
      uint64_t bitWidth = call.getWidth();
      if (lowBit)
        ranges.emplace_back(static_cast<uint32_t>(staticState), *lowBit,
                            bitWidth, directFragment);
      else {
        const auto *bound = stateLayout.findBound(staticState);
        if (!bound) {
          valid = call.emitError("eval dynamic transition has no root bounds");
          return;
        }
        ranges.emplace_back(static_cast<uint32_t>(staticState), 0, bound->width,
                            directFragment);
      }
    });
  }
  if (failed(valid))
    return failure();
  return ranges;
}

struct DynamicEvalNBAProofContext {
  const NativeStateLayout &stateLayout;
  const NativeStaticNBAPlan &staticNBAPlan;
  ArrayRef<talos_rt_static_fanout_entry> fanoutEntries;
  ArrayRef<NativeDirectFragment> directFragments;
  ArrayRef<std::string> mergedExecutors;
  ArrayRef<unsigned> periodicEntryRecords;
  ArrayRef<uint32_t> periodicOwnerBits;
  ArrayRef<NativePeriodicClock> periodicClocks;
  ArrayRef<NativePeriodicAlias> periodicAliases;
  ArrayRef<GeneratedTransitionRange> generatedTransitionRanges;
  schedule::ComputeGraphAttr computeGraph;
  ArrayRef<uint8_t> orderedRootClosed;
  const DenseMap<std::pair<Operation *, uint64_t>, uint32_t> &sourceRegions;
};

struct DynamicEvalNBAProof {
  bool eligible = false;
  bool periodicWideLatch = false;
  bool coalescedWholeRoot = false;
  bool orderedWide = false;
  // The queue is an alternative even when a fixed periodic slot was chosen.
  bool canUseOrderedQueue = false;
  uint32_t commitRegion = UINT32_MAX;
  std::optional<unsigned> periodicRecord;
  bool exclusivePeriodicIngress = false;
  unsigned periodicIngressCount = 0;
  unsigned nonPeriodicIngressCount = 0;
  unsigned periodicIngressTransitionConflicts = 0;
  bool uniqueSemanticRootSite = false;
  size_t rootSiteCount = 0;
  size_t semanticRootSiteCount = 0;
  uint64_t firstRootSite = UINT64_MAX;
  uint64_t lastRootSite = UINT64_MAX;
  bool siteExecutesAtMostOnce = false;
};

// The native pipeline owns one immutable proof inventory after fanout and
// generated transitions are frozen. Compute record, root and semantic-site
// summaries once, before any NBA call is rewritten. This preserves the ingress
// checks and source order required by IEEE 1800-2023 4.6 and 10.4.2 without
// rescanning the whole design for each enqueue.
struct DynamicEvalNBAProofAnalysis {
  struct RootSites {
    size_t count = 0, semanticCount = 0;
    uint64_t first = UINT64_MAX, last = UINT64_MAX;
  };
  DynamicEvalNBAProofAnalysis(const DynamicEvalNBAProofContext &proofContext,
                              ArrayRef<sim::SimFuncOp> functions) {
    const auto &stateLayout = proofContext.stateLayout;
    const auto &plan = proofContext.staticNBAPlan;
    auto semanticOrigin = [&](uint64_t site) {
      auto origin = plan.siteSemanticOrigins.find(site);
      return origin == plan.siteSemanticOrigins.end() ? site : origin->second;
    };
    for (auto [record, name] : llvm::enumerate(proofContext.mergedExecutors))
      executorRecords.try_emplace(name, record);
    DenseMap<uint32_t, llvm::SmallDenseSet<uint64_t, 4>> rootOrigins;
    for (const auto &site : plan.sites) {
      auto &summary = rootSites[site.root];
      ++summary.count;
      if (summary.first == UINT64_MAX)
        summary.first = site.site;
      summary.last = site.site;
      rootOrigins[site.root].insert(semanticOrigin(site.site));
    }
    for (const auto &[root, origins] : rootOrigins)
      rootSites[root].semanticCount = origins.size();
    for (auto function : functions)
      function.walk([&](schedule::NativeNBAStageOp stage) {
        ++semanticSiteCalls[{function.getOperation(),
                             semanticOrigin(stage.getSite())}];
      });

    // A route can enter its ordinary merged record and its periodic owner.
    // Keep each bucket in table order, including early rejection diagnostics.
    DenseMap<uint32_t, SmallVector<size_t>> recordFanouts;
    for (auto [index, fanout] : llvm::enumerate(proofContext.fanoutEntries)) {
      uint32_t periodicOwner =
          index < proofContext.periodicOwnerBits.size() &&
                  proofContext.periodicOwnerBits[index] != UINT32_MAX
              ? proofContext.periodicOwnerBits[index]
              : fanout.merged_bit;
      bool generic = fanoutRoute(fanout) != TALOS_RT_FANOUT_RUNTIME;
      if (generic)
        recordFanouts[fanout.merged_bit].push_back(index);
      if (!generic || periodicOwner != fanout.merged_bit)
        recordFanouts[periodicOwner].push_back(index);
    }
    auto periodicLocalBit =
        [&](uint32_t staticState,
            uint64_t physicalBit) -> std::optional<uint64_t> {
      const auto *bound = stateLayout.findBound(staticState);
      if (!bound || physicalBit < bound->offset ||
          physicalBit - bound->offset >= bound->width)
        return std::nullopt;
      return physicalBit - bound->offset;
    };
    auto isExactPeriodicIngress = [&](const auto &fanout) {
      if (fanout.bit_width == 0 ||
          fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
          fanoutRoute(fanout) == TALOS_RT_FANOUT_PERIODIC_ALIAS)
        return false;
      const auto *bound = stateLayout.findBound(fanout.static_state);
      if (bound && fanout.bit_width == 1 &&
          stateLayout.hasClockTickBound(fanout.static_state,
                                        bound->offset + fanout.low_bit))
        return true;
      auto periodicBitTouches = [&](uint64_t bit) {
        if (fanout.low_bit > bit || bit - fanout.low_bit >= fanout.bit_width)
          return false;
        return fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
               fanout.low_bit == bit;
      };
      bool clockIngress = llvm::any_of(
          proofContext.periodicClocks, [&](const NativePeriodicClock &clock) {
            std::optional<uint64_t> bit =
                periodicLocalBit(clock.getStaticState(), clock.getBitOffset());
            return bit && fanout.static_state == clock.getStaticState() &&
                   periodicBitTouches(*bit);
          });
      bool aliasIngress = llvm::any_of(
          proofContext.periodicAliases, [&](const NativePeriodicAlias &alias) {
            std::optional<uint64_t> bit = periodicLocalBit(
                alias.getTargetStaticState(), alias.getTargetBitOffset());
            return bit && fanout.static_state == alias.getTargetStaticState() &&
                   periodicBitTouches(*bit);
          });
      return clockIngress || aliasIngress;
    };
    for (const auto &[record, fanouts] : recordFanouts) {
      auto &proof = periodicIngress[record];
      bool sawIngress = false;
      proof.exclusivePeriodicIngress =
          llvm::all_of(fanouts, [&, &record = record](size_t fanoutIndex) {
            const auto &fanout = proofContext.fanoutEntries[fanoutIndex];
            uint32_t periodicOwner =
                fanoutIndex < proofContext.periodicOwnerBits.size() &&
                        proofContext.periodicOwnerBits[fanoutIndex] !=
                            UINT32_MAX
                    ? proofContext.periodicOwnerBits[fanoutIndex]
                    : fanout.merged_bit;
            bool exactPeriodic = isExactPeriodicIngress(fanout);
            // Runtime routes do not own a merged model bit. Their default bit
            // field can equal this record (especially record zero), but a
            // separate procedural clock waiter is not ingress to this writer.
            bool genericIngress =
                fanoutRoute(fanout) != TALOS_RT_FANOUT_RUNTIME &&
                fanout.merged_bit == record;
            bool periodicIngress = exactPeriodic && periodicOwner == record;
            if (!genericIngress && !periodicIngress)
              return true;
            sawIngress = true;
            if (genericIngress && !exactPeriodic) {
              ++proof.nonPeriodicIngressCount;
              return false;
            }
            ++proof.periodicIngressCount;
            uint64_t end = fanout.low_bit + fanout.bit_width;
            const auto *inferredBound =
                stateLayout.findBound(fanout.static_state);
            bool inferredTickBound =
                inferredBound && fanout.bit_width == 1 &&
                stateLayout.hasClockTickBound(fanout.static_state,
                                              inferredBound->offset +
                                                  fanout.low_bit);
            bool conflict = llvm::any_of(
                proofContext.generatedTransitionRanges, [&](const auto &range) {
                  // The inference result already covers every physical writer,
                  // including generated port forwarding and NBA clock outputs.
                  // Those writers implement the proved cadence; their presence
                  // is not an additional asynchronous disturbance.
                  if (inferredTickBound)
                    return false;
                  auto [state, low, rangeWidth, sourceIndex] = range;
                  bool periodicKernelSource = false;
                  if (sourceIndex < proofContext.directFragments.size()) {
                    const NativeDirectFragment &source =
                        proofContext.directFragments[sourceIndex];
                    periodicKernelSource = llvm::any_of(
                        proofContext.periodicClocks,
                        [&](const NativePeriodicClock &clock) {
                          return source.actorSlot == clock.getActorSlot() &&
                                 source.continuation == clock.getContinuation();
                        });
                    periodicKernelSource |= llvm::any_of(
                        proofContext.periodicAliases,
                        [&](const NativePeriodicAlias &alias) {
                          return source.actorSlot ==
                                     alias.getForwardingActorSlot() &&
                                 source.continuation ==
                                     alias.getForwardingContinuation();
                        });
                  }
                  if (periodicKernelSource)
                    return false;
                  return state == fanout.static_state && low < end &&
                         fanout.low_bit < low + rangeWidth;
                });
            proof.periodicIngressTransitionConflicts += conflict;
            return !conflict;
          });
      proof.exclusivePeriodicIngress &= sawIngress;
    }
  }
  llvm::StringMap<unsigned> executorRecords;
  DenseMap<uint32_t, DynamicEvalNBAProof> periodicIngress;
  DenseMap<uint32_t, RootSites> rootSites;
  DenseMap<std::pair<Operation *, uint64_t>, unsigned> semanticSiteCalls;
};

static uint32_t
getDynamicNBACommitRegion(sim::SimFuncOp function,
                          const DynamicEvalNBAProofContext &proofContext) {
  if (auto identity =
          ::talos::schedule::get<::talos::schedule::Field::EvalDirectFragment>(
              function);
      identity && identity.getInt() >= 0 &&
      static_cast<uint64_t>(identity.getInt()) <
          proofContext.directFragments.size() &&
      proofContext.computeGraph) {
    uint32_t graphRegion = UINT32_MAX;
    const NativeDirectFragment &direct =
        proofContext.directFragments[identity.getUInt()];
    for (uint32_t fragmentID : direct.fragmentIDs) {
      if (fragmentID >= proofContext.computeGraph.getNodes().size())
        return UINT32_MAX;
      auto fragment = dyn_cast<schedule::ComputeFragmentAttr>(
          proofContext.computeGraph.getNodes()[fragmentID]);
      if (!fragment)
        continue;
      uint32_t region = UINT32_MAX;
      if (fragment.getRegion() == schedule::ComputeRegionKind::Active)
        region = TALOS_RT_REGION_ACTIVE;
      else if (fragment.getRegion() == schedule::ComputeRegionKind::Reactive)
        region = TALOS_RT_REGION_REACTIVE;
      if (region == UINT32_MAX)
        return UINT32_MAX;
      if (graphRegion != UINT32_MAX && graphRegion != region)
        return UINT32_MAX;
      graphRegion = region;
    }
    if (graphRegion != UINT32_MAX)
      return graphRegion + 2;
  }

  uint32_t homeRegion = getRuntimeEventRegion(function.getHomeRegion());
  ArrayAttr owners =
      ::talos::schedule::get<::talos::schedule::Field::EvalSourceOwners>(
          function);
  sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
  if (!owners || !design)
    return homeRegion == TALOS_RT_REGION_ACTIVE ||
                   homeRegion == TALOS_RT_REGION_REACTIVE
               ? homeRegion + 2
               : UINT32_MAX;

  uint32_t semanticRegion = UINT32_MAX;
  for (Attribute attribute : owners) {
    auto owner = dyn_cast<schedule::SourceOwnerAttr>(attribute);
    auto codeUnit = owner ? owner.getCodeUnit() : IntegerAttr{};
    if (!codeUnit || codeUnit.getInt() < 0)
      return UINT32_MAX;
    auto source = proofContext.sourceRegions.find({design, codeUnit.getUInt()});
    uint32_t sourceRegion = source == proofContext.sourceRegions.end()
                                ? UINT32_MAX
                                : source->second;
    if (sourceRegion != TALOS_RT_REGION_ACTIVE &&
        sourceRegion != TALOS_RT_REGION_REACTIVE)
      return UINT32_MAX;
    sourceRegion += 2;
    if (semanticRegion != UINT32_MAX && semanticRegion != sourceRegion)
      return UINT32_MAX;
    semanticRegion = sourceRegion;
  }
  return semanticRegion;
}

static FailureOr<DynamicEvalNBAProof>
proveDynamicEvalNBA(schedule::NativeNBAStageOp stage,
                    const DynamicEvalNBAProofContext &proofContext,
                    const DynamicEvalNBAProofAnalysis &proofAnalysis,
                    bool enclosingExecutesAtMostOnce,
                    const analysis::WriteExecutionBounds &execution) {
  const NativeStaticNBAPlan &staticNBAPlan = proofContext.staticNBAPlan;
  std::optional<uint64_t> site = stage.getSite();
  std::optional<uint64_t> width = stage.getWidth();
  auto root = staticNBAPlan.siteRoots.find(*site);
  Value handle = stage.getHandle();
  // The destination is a dynamic offset of its root, possibly guarded.
  std::optional<NativeHandleGuard> guard = matchNativeHandleGuard(handle);
  bool dynamicRoot =
      matchNativeHandleOffset(guard ? guard->handle : handle).has_value();

  DynamicEvalNBAProof proof;
  sim::SimFuncOp enclosing = stage->getParentOfType<sim::SimFuncOp>();
  proof.commitRegion = enclosing
                           ? getDynamicNBACommitRegion(enclosing, proofContext)
                           : UINT32_MAX;
  if (enclosing)
    if (auto identity = ::talos::schedule::get<
            ::talos::schedule::Field::EvalDirectFragment>(enclosing);
        identity && identity.getInt() >= 0 &&
        static_cast<uint64_t>(identity.getInt()) <
            proofContext.directFragments.size()) {
      const NativeDirectFragment &direct =
          proofContext.directFragments[identity.getUInt()];
      // The periodic entry may be the complete instance coordinator, while
      // this body retains an exact owner for disturbance/fallback ingress.
      // Resolve that exact identity too. The fanout proof below still requires
      // every ingress to be an unmodified periodic clock; being nested in a
      // periodic coordinator alone is not an at-most-once certificate.
      auto record = proofAnalysis.executorRecords.find(direct.wrapper);
      if (record != proofAnalysis.executorRecords.end())
        proof.periodicRecord = record->second;
    }

  if (proof.periodicRecord) {
    const auto &ingress =
        proofAnalysis.periodicIngress.lookup(*proof.periodicRecord);
    proof.exclusivePeriodicIngress = ingress.exclusivePeriodicIngress;
    proof.periodicIngressCount = ingress.periodicIngressCount;
    proof.nonPeriodicIngressCount = ingress.nonPeriodicIngressCount;
    proof.periodicIngressTransitionConflicts =
        ingress.periodicIngressTransitionConflicts;
  }

  unsigned matchingSiteCalls = 0;
  if (site && enclosing) {
    auto origin = staticNBAPlan.siteSemanticOrigins.find(*site);
    uint64_t semanticSite = origin == staticNBAPlan.siteSemanticOrigins.end()
                                ? *site
                                : origin->second;
    matchingSiteCalls = proofAnalysis.semanticSiteCalls.lookup(
        {enclosing.getOperation(), semanticSite});
  }
  proof.siteExecutesAtMostOnce =
      matchingSiteCalls == 1 && enclosingExecutesAtMostOnce &&
      execution.executesAtMostOnce(stage.getOperation());

  auto fixedHandle = constantU64(handle);
  if (!fixedHandle)
    fixedHandle = resolveCFGConstantInteger(handle);
  talos_rt_stable_handle_v1 fixedDestination{};
  bool fixedRoot =
      fixedHandle && root != staticNBAPlan.siteRoots.end() &&
      root->second < staticNBAPlan.roots.size() &&
      talos_rt_stable_handle_decode(*fixedHandle, &fixedDestination) &&
      fixedDestination.kind == TALOS_RT_STABLE_HANDLE_STATIC &&
      fixedDestination.id == staticNBAPlan.roots[root->second].static_state &&
      fixedDestination.offset >= 0 && width &&
      static_cast<uint64_t>(fixedDestination.offset) <=
          staticNBAPlan.roots[root->second].bit_width &&
      *width <= staticNBAPlan.roots[root->second].bit_width -
                    static_cast<uint64_t>(fixedDestination.offset);
  bool commonDynamicRoot =
      site && width && *width != 0 && *width <= 64 &&
      root != staticNBAPlan.siteRoots.end() &&
      root->second < staticNBAPlan.roots.size() &&
      *width <= staticNBAPlan.roots[root->second].bit_width &&
      root->second < staticNBAPlan.generatedOffsets.size() &&
      (fixedRoot || dynamicRoot) &&
      (staticNBAPlan.generatedOffsets[root->second] & 7) == 0 &&
      proof.commitRegion != UINT32_MAX;
  // A payload wider than one ordered-queue record is staged as consecutive
  // records of at most 64 bits (evalNBAChunkSite). The drain performs them in
  // bit order before any process runs, and it publishes each bit's change and
  // edges separately (IEEE 1800-2023 9.4.2), so every bit sees the same single
  // old-to-new transition as one update would give it (4.6(b), 10.4.2).
  bool chunkedPayload =
      site && *site < (uint64_t{1} << 48) && width && *width > 64 &&
      (*width + 63) / 64 < (uint64_t{1} << 15) &&
      root != staticNBAPlan.siteRoots.end() &&
      root->second < staticNBAPlan.roots.size() &&
      *width <= staticNBAPlan.roots[root->second].bit_width &&
      root->second < staticNBAPlan.generatedOffsets.size() &&
      (fixedRoot || dynamicRoot) &&
      (staticNBAPlan.generatedOffsets[root->second] & 7) == 0 &&
      proof.commitRegion != UINT32_MAX;
  bool directAccumulatorCandidate =
      commonDynamicRoot &&
      root->second < staticNBAPlan.generatedAccumulators.size() &&
      !staticNBAPlan.generatedAccumulators[root->second].empty() &&
      staticNBAPlan.roots[root->second].bit_width <= 64;
  if (root != staticNBAPlan.siteRoots.end()) {
    const auto &sites = proofAnalysis.rootSites.lookup(root->second);
    proof.rootSiteCount = sites.count;
    proof.firstRootSite = sites.first;
    proof.lastRootSite = sites.last;
    proof.semanticRootSiteCount = sites.semanticCount;
    proof.uniqueSemanticRootSite = site && sites.semanticCount == 1;
  }
  // A root accumulator stores only the final value and publishes one
  // old-to-final transition at the NBA barrier. Each staged write merges into
  // it under its bit mask in execution order, so the final value is the one
  // IEEE 1800-2023 4.6(b) and 10.4.2 require. What the accumulator drops is
  // every intermediate update event, for example 0 -> 1 -> 0. A merge-safe
  // root is one whose intermediate values no process can observe, or whose
  // only observers wait for any change and are served by the accumulator's
  // transient mask (9.4.2). For such a root any number of statements and
  // executions may merge; any other root keeps the ordered queue below.
  bool mergeSafe = root != staticNBAPlan.siteRoots.end() &&
                   root->second < staticNBAPlan.mergeSafeRoots.size() &&
                   staticNBAPlan.mergeSafeRoots[root->second];
  bool directAccumulator = directAccumulatorCandidate && mergeSafe;
  // The periodic fast loop owns the design-side NBA handoff only. Reactive
  // owners require the later Re-NBA phase, which remains runtime scheduled.
  // Disjoint site masks do not make separate update events interchangeable:
  // a change or edge expression can span those lanes (LRM 9.4.2). Only a
  // merge-safe root may give each independent site its own final-value
  // latch; otherwise use the ordered queue below.
  bool independentSites =
      proof.uniqueSemanticRootSite ||
      (root != staticNBAPlan.siteRoots.end() &&
       root->second < staticNBAPlan.independentSiteWrites.size() &&
       staticNBAPlan.independentSiteWrites[root->second]);
  bool latchSafe =
      mergeSafe || (root != staticNBAPlan.siteRoots.end() &&
                    root->second < staticNBAPlan.changeWatchedRoots.size() &&
                    staticNBAPlan.changeWatchedRoots[root->second]);
  proof.periodicWideLatch =
      (commonDynamicRoot || chunkedPayload) && latchSafe && independentSites &&
      proof.exclusivePeriodicIngress && proof.siteExecutesAtMostOnce &&
      proof.commitRegion == TALOS_RT_REGION_NBA &&
      staticNBAPlan.roots[root->second].bit_width > 64;
  // IEEE 1800-2023 4.3, 4.6(b), 4.9.4 and 10.4.2: the same merge certificate
  // used by scalar accumulators also permits repeated whole-root captures.
  // With one semantic writer, the last captured value is the final value of
  // every bit; keep that value in fixed slots instead of queueing each update.
  // Wide slots have no transient mask, so change-sequence observers still
  // require the queue. Partial targets cannot replace an earlier whole value.
  // A shared runtime calendar can have queued cold captures to interleave;
  // retain its existing staging paths rather than introducing another owner.
  proof.coalescedWholeRoot =
      chunkedPayload && fixedRoot && fixedDestination.offset == 0 &&
      *width == staticNBAPlan.roots[root->second].bit_width &&
      proof.uniqueSemanticRootSite && mergeSafe &&
      root->second < staticNBAPlan.privateInfluenceRoots.size() &&
      staticNBAPlan.privateInfluenceRoots[root->second] &&
      root->second < staticNBAPlan.changeWatchedRoots.size() &&
      !staticNBAPlan.changeWatchedRoots[root->second] &&
      root->second < proofContext.orderedRootClosed.size() &&
      proofContext.orderedRootClosed[root->second] &&
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(
          stage->getParentOfType<ModuleOp>()) &&
      proof.commitRegion == TALOS_RT_REGION_NBA;
  // The generated queue records every enqueue and drains in execution order,
  // including overlapping sites and repeated executions of the same site.
  // Those cases cannot use a final-value latch, but do not need the runtime
  // NBA scheduler when the root and commit region are otherwise certified.
  proof.canUseOrderedQueue =
      (commonDynamicRoot || chunkedPayload) &&
      root->second < proofContext.orderedRootClosed.size() &&
      proofContext.orderedRootClosed[root->second] &&
      proof.commitRegion == TALOS_RT_REGION_NBA &&
      (!mergeSafe || staticNBAPlan.roots[root->second].bit_width > 64) &&
      !directAccumulator;
  proof.orderedWide = proof.canUseOrderedQueue && !proof.periodicWideLatch &&
                      !proof.coalescedWholeRoot;
  proof.eligible = directAccumulator || proof.periodicWideLatch ||
                   proof.coalescedWholeRoot || proof.orderedWide;
  return proof;
}

// The ordinary queue's storage is stable through a non-suspending eval
// function. Ask for its authority once. Enqueues can change any membership
// word between two captures, so each equal-value check reloads both words.
static void
materializeGenericNBAQueueWindows(ModuleOp module,
                                  const NativeStaticFanoutPlan &fanout,
                                  const llvm::StringSet<> *selectedRawBodies) {
  if (!schedule::has<schedule::Field::ForceGenericNBA>(module) ||
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    return;
  MLIRContext *context = module.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  for (auto function :
       collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
    if (!isGeneratedEvalBody(function, selectedRawBodies) ||
        function.getEntryKind() != sim::EntryKind::Function ||
        function.isExternal())
      continue;
    SmallVector<std::pair<LLVM::CallOp, uint32_t>> queries;
    uint32_t maximum = 0;
    function.walk([&](LLVM::CallOp call) {
      if (!callsNativeRuntime(call,
                              NativeRuntimeEntry::SchedulerGenericNbaPending) ||
          call.getArgOperands().size() != 2)
        return;
      auto root = constantU64(call.getArgOperands()[1]);
      if (!root || *root > UINT32_MAX)
        return;
      queries.emplace_back(call, uint32_t(*root));
      maximum = std::max(maximum, uint32_t(*root));
    });
    if (queries.empty())
      continue;
    // A foreign call, scheduler handoff or runtime-observed publication can
    // change the binding or introduce another writer between captures.
    // Recheck authority at each original query in such a body.
    WalkResult window = function.walk([&](Operation *op) {
      if (isa<LLVM::CallOp, schedule::NativeNBAStageOp,
              schedule::NativeHandleOffsetOp>(op) ||
          isNativeStateHandleAccess(op) || isNativeHandleTransition(op))
        return hasNativeRuntimeEffect(op, native_runtime::QueueStable)
                   ? WalkResult::advance()
                   : WalkResult::interrupt();
      if (auto transition = dyn_cast<schedule::NativeTransitionOp>(op))
        if (fanout.runtimeTransitionStates.contains(
                transition.getStaticState()))
          return WalkResult::interrupt();
      if (isa<CallOpInterface, LLVM::InlineAsmOp>(op) ||
          sim::isSuspensionOp(op))
        return WalkResult::interrupt();
      if (op->getDialect() == function->getDialect() &&
          !isa<sim::SimFuncOp, sim::SimReturnOp, sim::SimRefLoadOp>(op) &&
          !isMemoryEffectFree(op))
        return WalkResult::interrupt();
      return WalkResult::advance();
    });
    if (window.wasInterrupted())
      continue;
    OpBuilder b = OpBuilder::atBlockBegin(&function.getBody().front());
    Location at = function.getLoc();
    Value current = LLVM::LoadOp::create(
        b, at, pointer,
        LLVM::AddressOfOp::create(b, at, pointer, "__talos_current_context"));
    Value words =
        LLVM::CallOp::create(
            b, at, TypeRange{pointer},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerGenericNbaWords),
            ValueRange{current, llvmConstant(b, at, b.getI32Type(), maximum)})
            .getResult();
    Value valid = LLVM::ICmpOp::create(b, at, LLVM::ICmpPredicate::ne, words,
                                       LLVM::ZeroOp::create(b, at, pointer));
    for (auto [call, root] : queries) {
      Location loc = call.getLoc();
      Block *head = call->getBlock();
      Block *join = head->splitBlock(Block::iterator(call));
      Block *read = b.createBlock(head->getParent(), join->getIterator());
      auto result = join->addArgument(b.getI32Type(), loc);
      b.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(
          b, loc, valid, read, ValueRange{}, join,
          ValueRange{llvmConstant(b, loc, b.getI32Type(), 1)});
      b.setInsertionPointToEnd(read);
      Value all = LLVM::LoadOp::create(b, loc, b.getI64Type(), words, 8);
      Value bits = LLVM::LoadOp::create(
          b, loc, b.getI64Type(),
          byteGEP(b, loc, words, uint64_t{1 + root / 64} * 8), 8);
      Value mask =
          llvmConstant(b, loc, b.getI64Type(), uint64_t{1} << (root % 64));
      Value any = arith::OrIOp::create(
          b, loc, all, arith::AndIOp::create(b, loc, bits, mask));
      Value pending =
          arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ne, any,
                                llvmConstant(b, loc, b.getI64Type(), 0));
      cf::BranchOp::create(
          b, loc, join,
          ValueRange{arith::ExtUIOp::create(b, loc, b.getI32Type(), pending)});
      call.getResult().replaceAllUsesWith(result);
      call.erase();
    }
  }
}

/// The `bits`-bit integer at `address`, a slice of the bytes of a wider value
/// in memory, zero-extended to i64. A load of an integer type that is not a
/// whole number of bytes reads an undefined value unless a store of that type
/// wrote the memory (LLVM LangRef, load), which a slice's bytes never are: the
/// slice loads its whole bytes and truncates them.
static Value loadByteSlice(OpBuilder &builder, Location location, Value address,
                           unsigned bits) {
  unsigned loadBits = llvm::alignTo(bits, 8);
  Value value = LLVM::LoadOp::create(
      builder, location, builder.getIntegerType(loadBits), address, 1);
  if (loadBits != bits)
    value = LLVM::TruncOp::create(builder, location,
                                  builder.getIntegerType(bits), value);
  return bits == 64 ? value
                    : LLVM::ZExtOp::create(builder, location,
                                           builder.getI64Type(), value)
                          .getResult();
}

// Wide port/storage copies publish a handle-addressed transition during state
// lowering. On a clean, fully owned generated route, publish its machine-word
// slices through the same exact fanout logic as narrow stores. All state bytes
// have already been written; no actor executes between these publications.
static void normalizeGeneratedWideTransitions(
    ModuleOp module, const llvm::DataLayout &dataLayout,
    const NativeStateLayout &layout, const NativeStaticFanoutPlan &fanout,
    ArrayRef<NativeDirectFragment> directFragments,
    const llvm::StringSet<> *selectedRawBodies,
    DenseMap<Operation *, Operation *> &wholePublications) {
  llvm::StringSet<> ownedBodies;
  if (schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    for (const auto &direct : directFragments)
      if (!direct.instanceCoordinator && !direct.runtimeCheckpoint) {
        ownedBodies.insert(direct.body);
        if (!direct.twoStateBody.empty())
          ownedBodies.insert(direct.twoStateBody);
      }
  NativeStateLayout clean = makeCleanEvalStateLayout(layout);
  SmallVector<Operation *> transitions;
  for (auto function :
       collectGeneratedEvalCallClosure(module, selectedRawBodies))
    function.walk([&](Operation *op) {
      if (isNativeHandleTransition(op))
        transitions.push_back(op);
    });
  auto normalize = [&](auto wide) {
    uint64_t width = wide.getWidth();
    if (width <= 64 || width > UINT_MAX)
      return;
    auto range = resolveDirectStaticStateRange(wide.getHandle(), width, &clean);
    if (!range)
      return;
    bool whole = fanout.runtimeTransitionStates.contains(range->staticID);
    if (whole && !ownedBodies.contains(
                     wide->template getParentOfType<sim::SimFuncOp>()
                         .getSymName()))
      return;
    OpBuilder builder(wide);
    Location location = wide.getLoc();
    auto i64 = builder.getI64Type();
    Value planes[] = {wide.getOldValue(), wide.getOldUnknown(),
                      wide.getNewValue(), wide.getNewUnknown()};
    // A plane wider than 4096 bits is read word by word through a temporary.
    // LLVM legalizes integers that wide slowly; finalization splits closed
    // bitwise components of them into words (lowerWideNativeBitwiseIntegers),
    // and a shift would leave the plane's component whole.
    SmallVector<Value, 4> temporaries;
    if (width > 4096)
      for (Value &plane : planes)
        if (plane && isa<IntegerType>(plane.getType())) {
          Value storage = beginTemporary(builder, location, plane.getType(), 1);
          LLVM::StoreOp::create(builder, location, plane, storage, 1);
          temporaries.push_back(storage);
          plane = storage;
        }
    for (uint64_t low = 0; low < width; low += 64) {
      unsigned bits = std::min<uint64_t>(64, width - low);
      uint64_t byteOffset = dataLayout.isLittleEndian()
                                ? low / 8
                                : (width + 7) / 8 - low / 8 - (bits + 7) / 8;
      // The word of a plane value is a shift; that of a snapshot (bytes the
      // runtime, a copy or a store of the whole plane wrote), a load.
      auto word = [&](Value plane) -> Value {
        // A missing unknown plane has no X/Z bits.
        if (!plane)
          return llvmConstant(builder, location, i64, 0);
        if (isa<IntegerType>(plane.getType())) {
          if (low)
            plane = LLVM::LShrOp::create(
                builder, location, plane,
                llvmConstant(builder, location, plane.getType(), low));
          return LLVM::TruncOp::create(builder, location, i64, plane);
        }
        return loadByteSlice(builder, location,
                             byteGEP(builder, location, plane, byteOffset),
                             bits);
      };
      Value offset =
          llvmConstant(builder, location, i64, range->localOffset + low);
      SmallVector<Value, 4> words = llvm::map_to_vector(planes, word);
      auto transition = schedule::NativeTransitionOp::create(
          builder, location, wide.getRuntimeContext(), offset, words[0],
          words[1], words[2], words[3],
          builder.getI64IntegerAttr(range->staticID),
          builder.getI64IntegerAttr(bits), wide.getSourceOwnerAttr());
      if (whole)
        wholePublications.try_emplace(transition, wide);
      if (wide.getNbaEquivalent())
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalNbaEquivalentStore>(
            transition, builder.getUnitAttr());
    }
    for (Value storage : temporaries)
      endTemporary(builder, location, storage);
    if (!whole)
      wide.erase();
  };
  for (Operation *transition : transitions)
    llvm::TypeSwitch<Operation *>(transition)
        .Case<schedule::NativeHandleTransitionOp,
              schedule::NativeHandleTransitionBytesOp>(normalize);
}

namespace {
/// A handle-addressed read of a generated eval body: a scalar
/// schedule.state.load_handle, or the `_bytes` form that writes a buffer.
struct DynamicPlaneLoad {
  Operation *access;
  Value handle;
  schedule::StatePlane plane;
  uint64_t stateBits;
  uint64_t width;

  static std::optional<DynamicPlaneLoad> get(Operation *op) {
    if (auto load = dyn_cast<schedule::NativeStateLoadHandleOp>(op))
      return DynamicPlaneLoad{op, load.getHandle(), load.getPlane(),
                              load.getStateBits(), load.getWidth()};
    if (auto load = dyn_cast<schedule::NativeStateLoadHandleBytesOp>(op))
      return DynamicPlaneLoad{op, load.getHandle(), load.getPlane(),
                              load.getStateBits(), load.getWidth()};
    return std::nullopt;
  }

  /// Replace the read by `value`: the scalar read's result, or what
  /// `builder` stores to the buffer. The read is erased. A store of an iN
  /// leaves the buffer's padding bits unspecified (LLVM LangRef, store), which
  /// the `_bytes` form allows: its buffer is a copy-only value whose readers
  /// read its `width` bits only.
  void replace(OpBuilder &builder, Value value) {
    if (auto load = dyn_cast<schedule::NativeStateLoadHandleOp>(access))
      load.getResult().replaceAllUsesWith(value);
    else
      LLVM::StoreOp::create(
          builder, access->getLoc(), value,
          cast<schedule::NativeStateLoadHandleBytesOp>(access).getBuffer(), 1);
    access->erase();
  }
};

/// Makes one module's native eval plan: build() calls the phases in order. The
/// members are makeNativeEvalPlan's parameters (but the unused evalOwnership)
/// and the state the phases share.
class NativeEvalPlanBuilder {
public:
  NativeEvalPlanBuilder(ModuleOp module, const llvm::DataLayout &dataLayout,
                        uint32_t actorCount,
                        ArrayRef<talos_rt_native_schedule_node> executableNodes,
                        const ResolvedNativeEvalPlan &resolvedPlan,
                        const NativeStateLayout &stateLayout,
                        const NativeStaticNBAPlan &staticNBAPlan,
                        const NativeStaticFanoutPlan &staticFanoutPlan,
                        ArrayRef<talos_rt_static_actor_root> actorRoots,
                        ArrayRef<uint32_t> writableVPIUnscopedActors,
                        ArrayRef<NativeDirectFragment> directFragments,
                        schedule::ComputeGraphAttr computeGraph,
                        ArrayRef<NativePeriodicClock> periodicClocks,
                        ArrayRef<NativePeriodicAlias> periodicAliases,
                        bool enableDirectState, bool enableStaticNBA,
                        bool enableStaticControl, bool enableStaticFanout,
                        bool enableCleanSuperstep, bool fullyStatic,
                        bool staticEvalIsland, bool rootSlotZero,
                        bool constantDPIQueryExports,
                        const analysis::SimulationVPIAnalysis &vpi)
      : module(module), dataLayout(dataLayout), actorCount(actorCount),
        executableNodes(executableNodes), resolvedPlan(resolvedPlan),
        stateLayout(stateLayout), staticNBAPlan(staticNBAPlan),
        staticFanoutPlan(staticFanoutPlan), actorRoots(actorRoots),
        writableVPIUnscopedActors(writableVPIUnscopedActors),
        directFragments(directFragments), computeGraph(computeGraph),
        periodicClocks(periodicClocks), periodicAliases(periodicAliases),
        enableDirectState(enableDirectState), enableStaticNBA(enableStaticNBA),
        enableStaticControl(enableStaticControl),
        enableStaticFanout(enableStaticFanout),
        enableCleanSuperstep(enableCleanSuperstep), fullyStatic(fullyStatic),
        staticEvalIsland(staticEvalIsland), rootSlotZero(rootSlotZero),
        constantDPIQueryExports(constantDPIQueryExports), vpi(vpi) {}

  // Members view other members (fanoutEntries, selectedRawBodies): a copy
  // would point into the original.
  NativeEvalPlanBuilder(const NativeEvalPlanBuilder &) = delete;
  NativeEvalPlanBuilder &operator=(const NativeEvalPlanBuilder &) = delete;

  /// True once the plan is made, false when the LLVM-level eligibility proof
  /// declines generated eval, failure() on an error.
  FailureOr<bool> build();

private:
  // The phases of build(), in the order it calls them.

  /// Fails without executable actor nodes. Sets the common LLVM types and
  /// the resolved plan, closes the set of generated eval bodies (the direct
  /// fragments, their call closure and path-probe routes) and materializes
  /// the checkpoint handoff globals.
  LogicalResult selectGeneratedEvalBodies();
  /// Snapshots the executor symbols. With clock kernels: normalizes wide
  /// transitions, collects the generated transition ranges, and proves each
  /// dynamic eval NBA eligible, choosing its slot strategy. Marks the module
  /// eval-generated. False when generated eval is rejected (an unowned
  /// active-self transition, or a dynamic NBA that needs the runtime
  /// fallback): build() then returns false. failure() on an error.
  FailureOr<bool> normalizeClockKernelEvalBodies();
  /// Takes the NBA roots and sites and the resolved plan's fanout, clock
  /// kernel, merged fragment, owner mask and NBA taint tables; indexes the
  /// fanout by state; reads the assertion plan flags and the priority signal
  /// handoff; and keeps a root's dynamic NBA captures whole only if no site
  /// of the root is captured separately.
  void adoptResolvedPlan();
  /// Decides which NBA roots keep the ordered queue, creates their change-bank
  /// globals, collects the FIFO, wide-site and startup roots, creates the
  /// queue and FIFO pending globals with their runtime entries, and marks
  /// the tier-2 convergence and handoff-owner wrappers.
  void planOrderedNBARootsAndBanks();
  /// Decides the static control, fanout, guarded fanout, guarded
  /// specialization and clean superstep modes; without a clean superstep,
  /// drops the clock kernels, merged fragments and their fanout links.
  /// Reads the graph layout checksum; fails on a truncated bytecode image.
  LogicalResult decideScheduleModes();
  /// Sizes the owners and the ready set; emits the schedule state, periodic
  /// termination, termination context, step evidence, fast NBA roots and
  /// promotion globals; records the kernel proof dependencies.
  void emitScheduleStateGlobals();
  /// Materializes kernel promotion readiness and emits the promotion ready,
  /// invalidate and query functions (the invalidate body is built later).
  LogicalResult emitPromotionReadinessFunctions();
  /// Emits the node table, the NBA dirty-word and summary globals, the NBA site
  /// and fanout tables, and the model and kernel ingress globals.
  LogicalResult emitNodeTablesAndIngressGlobals();
  /// With clock kernels: rewrites the private eval bodies' runtime transition
  /// calls into direct ingress publications and their NBA staging into ordered
  /// records, whole-root banks and dynamic slots.
  LogicalResult rewriteClockKernelTransitions();
  /// With ordered NBA roots and the runtime calendar, queues a record entry
  /// for each chunk of a site on an ordered root; with the runtime calendar,
  /// emits each root's slot table (its fixed slots, or its whole-value bank).
  LogicalResult emitRootSlotTables();
  /// Emits the NBA root, clock kernel, merged fragment, actor root and periodic
  /// alias tables.
  void emitStaticScheduleTables();
  /// Emits the bind function, materializes clocked kernel readiness, and emits
  /// the run function (failing without a generated eval plan): the clockless
  /// run loop, or the periodic-clock loop that collects edges, publishes
  /// clocks and dispatches owners directly.
  LogicalResult emitBindAndRunFunctions();
  /// Decides whether the NBA commit has fixed dynamic slots, records the
  /// transaction roots, plans the eval coordinator and its ranked groups, and
  /// emits the promotion invalidate body, the eval dispatch, the four-state
  /// NBA handoff and the snapshot function.
  LogicalResult planCoordinatorAndEmitDispatch();
  /// Creates the NBA commit function, decides scalar and grouped commits,
  /// creates the activation words, and opens the ordered queue drain.
  void beginNBACommitFunction();
  /// Emits the ordered queue drain: each record, in staging order, branches to
  /// its site's commit case; the drain then continues at the publication entry.
  void emitOrderedNBAQueueDrain();
  /// Emits the commit of each dynamic eval NBA (a fixed slot, or a queued
  /// record's commit case) and clears the dynamic NBA pending word.
  LogicalResult emitDynamicNBASlotCommits();
  /// Counts the scalar roots, records the blocks before the scalar commit,
  /// creates the block of each dirty word and branches to the first.
  void prepareScalarNBACommit();
  /// Emits the scalar root commits of each dirty word: compare, store, fanout
  /// activation and accumulator clears.
  void emitScalarNBACommitWords();
  /// Records the scalar commit's blocks, then emits the generic commit: waiter
  /// wakes routed to the runtime and the direct activation words.
  void emitGenericNBAEpilogue();
  /// Materializes the static publication plan, links the ordered commits, and
  /// turns the scalar commit into a table loop where that costs less.
  void emitStaticPublicationAndScalarLoop();
  /// Emits the runtime NBA commit function: the ordered commit and the private
  /// and barrier root batches.
  void emitRuntimeNBACommit();
  /// Emits the NBA known probe, declares the promotion range functions and
  /// creates the runtime NBA bridge global.
  void emitNBAKnownProbe();
  /// Emits the runtime coordinator entry and the schedule plan global, declares
  /// the native runtime entries and exports the NBA metadata.
  LogicalResult emitSchedulePlan();

  ModuleOp module;
  const llvm::DataLayout &dataLayout;
  uint32_t actorCount;
  ArrayRef<talos_rt_native_schedule_node> executableNodes;
  const ResolvedNativeEvalPlan &resolvedPlan;
  const NativeStateLayout &stateLayout;
  const NativeStaticNBAPlan &staticNBAPlan;
  const NativeStaticFanoutPlan &staticFanoutPlan;
  ArrayRef<talos_rt_static_actor_root> actorRoots;
  ArrayRef<uint32_t> writableVPIUnscopedActors;
  ArrayRef<NativeDirectFragment> directFragments;
  schedule::ComputeGraphAttr computeGraph;
  ArrayRef<NativePeriodicClock> periodicClocks;
  ArrayRef<NativePeriodicAlias> periodicAliases;
  bool enableDirectState;
  bool enableStaticNBA;
  bool enableStaticControl;
  bool enableStaticFanout;
  bool enableCleanSuperstep;
  bool fullyStatic;
  bool staticEvalIsland;
  bool rootSlotZero;
  bool constantDPIQueryExports;
  const analysis::SimulationVPIAnalysis &vpi;

  // The module's context, the builder, location and common types, the selected
  // eval bodies and the resolved plan.
  MLIRContext *context = module.getContext();
  OpBuilder builder{context};
  Location location = module.getLoc();
  Type pointer;
  Type i32;
  Type i64;
  llvm::StringSet<> selectedEvalBodies;
  const llvm::StringSet<> *selectedRawBodies;
  const ResolvedNativeEvalPlan *resolved;

  // The executors' symbol table, and the dynamic NBA proofs and whole
  // publications of the eval bodies.
  std::optional<SymbolTable> executorSymbols;
  llvm::DenseMap<Operation *, DynamicEvalNBAProof> dynamicNBAProofs;
  DenseMap<Operation *, Operation *> wholePublications;

  // The static NBA roots and sites, the fanout index, the clock kernels and
  // merged fragments, the owner masks, the NBA taint records, the priority
  // signal handoff and assertion plan flags, and the dynamic eval NBAs.
  ArrayRef<talos_rt_static_nba_root> nbaRoots;
  ArrayRef<talos_rt_static_nba_site> nbaSites;
  SmallVector<talos_rt_static_fanout_entry> indexedFanoutEntries;
  ArrayRef<talos_rt_static_fanout_entry> fanoutEntries;
  DenseMap<uint32_t, SmallVector<uint32_t, 2>> fanoutIndicesByState;
  SmallVector<NativeEvalClockKernel> clockKernels;
  SmallVector<talos_rt_native_merged_fragment> mergedFragments;
  SmallVector<std::string> mergedExecutors;
  SmallVector<std::string> mergedTwoStateExecutors;
  SmallVector<SmallVector<NativePromotionRange>> mergedPromotionRanges;
  SmallVector<uint32_t> periodicOwnerBits;
  SmallVector<APInt> ownerSubsumptionMasks;
  SmallVector<APInt> handoffPredecessorMasks;
  uint32_t firstDeferredBit;
  uint32_t nbaTaintWordCount;
  SmallVector<SmallVector<uint64_t>> recordNBATaintMasks;
  llvm::BitVector nbaTaintedRecords;
  bool prioritySignalHandoff = false;
  uint32_t assertionPlanFlags = 0;
  struct DynamicEvalNBA {
    uint32_t rootIndex;
    uint64_t site;
    uint64_t width;
    std::string offsetName{};
    std::string valueName{};
    std::string unknownName{};
    std::string validName{};
    bool queued = false;
    std::optional<uint64_t> constantOffset{};
    // Multiword assignments with publication-time observers are replayed as
    // one update. Their FIFO records remain consecutive source-order chunks.
    uint64_t atomicWidth = 0;
  };
  SmallVector<DynamicEvalNBA> dynamicEvalNBAs;
  DenseMap<uint64_t, size_t> dynamicNBAIndices;

  // The fanout entries of a static state, and the width an ordered root replays
  // as one update.
  ArrayRef<uint32_t> fanoutIndicesOf(uint64_t state);
  uint64_t atomicOrderedWidth(uint32_t root, uint64_t width);

  // The ordered NBA roots with their change banks and FIFO words, and the
  // startup roots.
  llvm::SmallDenseSet<uint32_t, 8> orderedNBARoots;
  SmallVector<std::string> changeBanks;
  bool twoStateBanks;
  bool hasOrderedNBA;
  // A bit per ordered root that has a generated record in the queue during
  // this NBA window. With the shared calendar a queued record marks its root
  // dirty instead. Without it, an exclusive read-only FIFO root keeps its own
  // bit, and so does an ordered root whose wide captures may be dropped when
  // unchanged or recorded only in their changed lanes: such a capture then
  // tests its own root's earlier records rather than whether the queue holds
  // any record (IEEE 1800-2023 4.6(b), 10.4.2).
  static constexpr StringLiteral fifoPendingName =
      "__talos_eval_fifo_pending_roots_v1";
  bool sharedCalendar;
  llvm::DenseSet<uint32_t> wideSiteRoots;
  bool trackFIFO;
  llvm::DenseSet<uint32_t> startupRoots;
  size_t fifoWords;

  // Whether an ordered root holds its records in the FIFO or tracks them
  // pending, its FIFO word, and NBA taint by owner record.
  bool holdsInFIFO(uint32_t root);
  bool tracksPending(uint32_t root);
  Value fifoWord(OpBuilder &b, Location loc, uint32_t root);
  bool ownerMayTaintNBA(unsigned recordIndex);
  void markOwnerNBATaint(unsigned recordIndex);

  // The schedule modes and the graph layout checksum.
  bool closedEvalSchedule;
  bool staticControlEnabled;
  bool staticFanoutEnabled;
  bool guardedFanoutEnabled;
  bool guardedSpecializationEnabled;
  bool cleanSuperstepEnabled;
  uint64_t graphLayoutChecksum = 0;

  // The names of the plan's globals and functions, the owners and ready-set
  // layout, and the promotion globals.
  static constexpr StringLiteral stateName = "__talos_aot_schedule_state_v1";
  static constexpr StringLiteral nodesName = "__talos_aot_schedule_nodes_v1";
  static constexpr StringLiteral nbaRootsName = aotNBARootsName;
  static constexpr StringLiteral nbaSitesName = "__talos_aot_nba_sites_v1";
  static constexpr StringLiteral fanoutName = "__talos_aot_static_fanout_v1";
  static constexpr StringLiteral actorRootsName = aotStaticActorRootsName;
  static constexpr StringLiteral clockKernelsName =
      "__talos_aot_clock_kernels_v1";
  static constexpr StringLiteral mergedFragmentsName =
      "__talos_aot_merged_fragments_v1";
  static constexpr StringLiteral bindName = "__talos_aot_schedule_bind_v1";
  static constexpr StringLiteral runName = "__talos_aot_schedule_run_v1";
  static constexpr StringLiteral snapshotName =
      "__talos_aot_schedule_snapshot_v1";
  static constexpr StringLiteral nbaCommitName = staticNBACommitName;
  static constexpr StringLiteral runtimeNBACommitName =
      "__talos_aot_runtime_nba_commit_v1";
  static constexpr StringLiteral nbaKnownName = "__talos_eval_nba_known_v1";
  StringRef evalFastNBARootsName;
  static constexpr StringLiteral periodicTerminationName =
      "__talos_periodic_termination_v1";
  // The context whose termination word periodicTerminationName holds; the
  // eval coordinator publishes the word itself for another context.
  static constexpr StringLiteral terminationContextName =
      "__talos_eval_termination_context_v1";
  static constexpr StringLiteral promotionReadyName =
      "__talos_eval_promotion_ready_v1";
  static constexpr StringLiteral promotionInvalidateName =
      "__talos_eval_promotion_invalidate_v1";
  static constexpr StringLiteral promotionQueryName =
      "__talos_eval_promotion_query_v1";
  static constexpr StringLiteral planName = aotSchedulePlanName;
  unsigned ownerCount;
  APInt allOwners;
  EvalReadySetLayout readyLayout;
  APInt pathGuardedOwnerMask;
  LLVM::GlobalOp promotionLatched;
  LLVM::GlobalOp promotionKernelLatched;
  APInt initialPromotionPendingMask;

  // The promotion invalidation function.
  LLVM::LLVMFuncOp promotionInvalidate;

  // The promotion invalidation body.
  void emitPromotionReset(uint64_t groupCount);

  // The NBA dirty-word counts.
  uint32_t nbaDirtyWordCount;
  uint32_t nbaDirtySummaryWordCount;

  // The ingress words of a clock kernel.
  uint32_t ingressWordCount(const NativeEvalClockKernel &kernel);

  // The ordered record slots of each NBA root.
  SmallVector<SmallVector<const DynamicEvalNBA *>> rootSlots;
  SmallVector<std::string> rootSlotNames;

  // The periodic alias plan's name.
  static constexpr StringLiteral periodicAliasesName =
      "__talos_periodic_alias_plan_v1";

  // The run function, whether the eval plan is generated, and whether periodic
  // clocks share the runtime calendar.
  LLVM::LLVMFuncOp run;
  bool generatedEvalPlan;
  bool sharedPeriodic;

  // Whether the NBA commit has fixed dynamic slots.
  bool hasDynamicNBASlots;

  // The NBA commit function: its blocks, activation words, state planes,
  // publication actions and the ordered queue's commit cases.
  LLVM::LLVMFuncOp nbaCommit;
  Block *nbaCommitEntry;
  Block *genericNBACommit;
  bool generateScalarCommits;
  SmallVector<SmallVector<uint32_t>> scalarRootsByWord;
  uint32_t activationWordCount;
  uint32_t directActivationWordCount;
  Value activatedNodes;
  Value activatedDirect;
  static constexpr auto stateValue = schedule::StatePlane::Value;
  static constexpr auto stateUnknown = schedule::StatePlane::Unknown;
  // Build the source barrier with the complete four-state semantics.  The
  // canonical and value-only two-state variants are derived from this body
  // later, after every dynamic and fixed-root unknown-plane access exists.
  // Dropping dynamic unknown stores here leaves the canonical handover unable
  // to clear a register element that became known during promoted execution.
  static constexpr bool forcedTwoStateEval = false;
  SmallVector<NativeNBAPublicationAction> publicationActions;
  Block *publicationEntry;
  Block *queueAdvance = nullptr;
  Value queueOffset, queueValue, queueUnknown;
  Value orderedDirectGuard;
  llvm::DenseMap<uint64_t, Block *> queueCases;
  // Keyed by root, captured width and certified fixed offset (or
  // `dynamicQueueOffset` when a site has none).
  llvm::DenseMap<std::tuple<uint32_t, uint64_t, uint64_t>, Block *> commitCases;
  static constexpr uint64_t dynamicQueueOffset = UINT64_MAX;
  DenseMap<Block *, std::optional<uint64_t>> fixedQueueOffsets;

  // The scalar commit's count, entry and word blocks.
  size_t scalarCount = 0;
  Block *scalarEntry;
  llvm::SmallPtrSet<Block *, 32> beforeScalar;
  SmallVector<Block *> wordBlocks;

  // The scalar commit's next word, value masks, and root loads and stores.
  Block *nextWordAfter(uint32_t current);
  static uint64_t scalarMask(uint64_t width);
  Value loadRoot(schedule::StatePlane plane, uint64_t offset, uint64_t width);
  void storeRoot(schedule::StatePlane plane, uint64_t offset, uint64_t width,
                 Value value);

  // The scalar commit blocks.
  SmallVector<Block *> scalarBlocks;

  // The ordered commit function's name.
  static constexpr StringLiteral orderedCommitName =
      "__talos_eval_ordered_nba_commit_v1";

  // The names of the promotion range functions.
  static constexpr StringLiteral invalidateRangeName =
      "__talos_eval_promotion_invalidate_range_v1";
  static constexpr StringLiteral recheckRangeName =
      "__talos_eval_promotion_recheck_range_v1";
};
} // namespace

ArrayRef<uint32_t> NativeEvalPlanBuilder::fanoutIndicesOf(uint64_t state) {
  auto found = state <= UINT32_MAX
                   ? fanoutIndicesByState.find(static_cast<uint32_t>(state))
                   : fanoutIndicesByState.end();
  return found == fanoutIndicesByState.end() ? ArrayRef<uint32_t>{}
                                             : ArrayRef(found->second);
}

LogicalResult NativeEvalPlanBuilder::selectGeneratedEvalBodies() {
  if (actorCount == 0 || executableNodes.empty())
    return module.emitError("AOT schedule has no executable actor nodes"),
           failure();
  pointer = LLVM::LLVMPointerType::get(context);
  i32 = builder.getI32Type();
  i64 = builder.getI64Type();
  for (const NativeDirectFragment &direct : directFragments) {
    if (!direct.body.empty())
      selectedEvalBodies.insert(direct.body);
    if (!direct.twoStateBody.empty())
      selectedEvalBodies.insert(direct.twoStateBody);
  }
  {
    SymbolTableCollection symbols;
    SmallVector<sim::SimFuncOp> pending;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (isGeneratedEvalBody(function, &selectedEvalBodies))
            pending.push_back(function);
        });
    llvm::SmallPtrSet<Operation *, 16> visited;
    auto select = [&](sim::SimDesignOp design, StringRef name) {
      auto function = symbols.lookupSymbolIn<sim::SimFuncOp>(
          design, StringAttr::get(context, name));
      if (function && selectedEvalBodies.insert(name).second)
        pending.push_back(function);
    };
    ArrayAttr probeRoutes =
        ::talos::schedule::get<::talos::schedule::Field::EvalPathProbeRoutes>(
            module);
    while (!pending.empty()) {
      sim::SimFuncOp function = pending.pop_back_val();
      if (!visited.insert(function.getOperation()).second)
        continue;
      sim::SimDesignOp design = function->getParentOfType<sim::SimDesignOp>();
      function.walk(
          [&](sim::SimCallOp call) { select(design, call.getCallee()); });
      if (probeRoutes)
        for (Attribute attribute : probeRoutes) {
          auto route = cast<schedule::PathProbeRouteAttr>(attribute);
          if (route.getTwoState().getValue() != function.getSymName())
            continue;
          select(design, route.getProbe().getValue());
          select(design, route.getCheckpointProbe().getValue());
        }
    }
  }
  selectedRawBodies = &selectedEvalBodies;

  // Route shells and runtime checkpoint wrappers can both reference this
  // tuple, including across a conservative late Eval handoff.
  if (failed(materializeEvalCheckpointHandoffGlobals(module)))
    return failure();

  resolved = &resolvedPlan;
  return success();
}

FailureOr<bool> NativeEvalPlanBuilder::normalizeClockKernelEvalBodies() {
  // All input executors exist before plan materialization. Only their bodies
  // and attributes change below; newly emitted plan helpers are not executors.
  // Keep this snapshot in the builder rather than retaining a table across IR
  // phases.
  executorSymbols.emplace(module);
  SmallVector<GeneratedTransitionRange> generatedTransitionRanges;
  if (!resolved->clockKernels.empty()) {
    // Normalize before the ingress/NBA proof so wide clock disturbances are
    // visible to the same range analysis as ordinary narrow publications.
    materializeGenericNBAQueueWindows(module, staticFanoutPlan,
                                      selectedRawBodies);
    normalizeGeneratedWideTransitions(module, dataLayout, stateLayout,
                                      staticFanoutPlan, directFragments,
                                      selectedRawBodies, wholePublications);
    FailureOr<SmallVector<GeneratedTransitionRange>> transitionRanges =
        collectGeneratedTransitionRanges(module, directFragments, stateLayout,
                                         selectedRawBodies);
    if (failed(transitionRanges))
      return failure();
    generatedTransitionRanges = std::move(*transitionRanges);
    // An ordinary helper has no single logical-process identity. Most of its
    // fixed transitions can still publish directly into generated ingress,
    // but an active-self-suppressed route needs the runtime's exact current
    // actor check. Reject only that overlap; all other helper transitions are
    // rewritten with the rest of the generated call closure below.
    bool unownedTransitionNeedsActiveSelfCheck =
        llvm::any_of(generatedTransitionRanges, [&](const auto &range) {
          auto [state, low, width, sourceIndex] = range;
          if (sourceIndex != UINT_MAX)
            return false;
          uint64_t end = low + width;
          return llvm::any_of(resolved->fanoutEntries, [&, &state = state,
                                                        &low = low](
                                                           const auto &entry) {
            return entry.static_state == state && entry.low_bit < end &&
                   low < entry.low_bit + entry.bit_width &&
                   (entry.reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) != 0;
          });
        });
    if (unownedTransitionNeedsActiveSelfCheck) {
      if (native::has<native::DebugTiming>(module))
        llvm::errs() << "eval LLVM rejection: unowned active-self transition\n";
      return false;
    }
    SmallVector<sim::SimFuncOp> evalClosure =
        collectGeneratedEvalCallClosure(module, selectedRawBodies);
    // The generated queue can order every execution of its own sites, but it
    // cannot interleave a runtime-owned NBA to the same overlapping root.
    // Original coroutine bodies and generated clones share semantic origins;
    // require each origin on an ordered root to have a generated owner.
    SmallVector<llvm::SmallDenseSet<uint64_t, 4>> generatedOrigins(
        staticNBAPlan.roots.size());
    auto semanticOrigin = [&](uint64_t site) {
      auto origin = staticNBAPlan.siteSemanticOrigins.find(site);
      return origin == staticNBAPlan.siteSemanticOrigins.end() ? site
                                                               : origin->second;
    };
    for (sim::SimFuncOp function : evalClosure) {
      if (!::talos::schedule::has<::talos::schedule::Field::EvalDirectFragment>(
              function))
        continue;
      function.walk([&](schedule::NativeNBAStageOp stage) {
        auto root = staticNBAPlan.siteRoots.find(stage.getSite());
        if (root != staticNBAPlan.siteRoots.end() &&
            root->second < generatedOrigins.size())
          generatedOrigins[root->second].insert(
              semanticOrigin(stage.getSite()));
      });
    }
    // A startup origin commits through the runtime barrier before the
    // coordinator's queue, in execution order, unless the shared calendar
    // queues it (LRM 4.6(b), 10.4.2; NativeStaticNBAPlan::startupOrigins).
    bool sharedCalendar =
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
    SmallVector<uint8_t> orderedRootClosed(staticNBAPlan.roots.size(), 1);
    for (const talos_rt_static_nba_site &site : staticNBAPlan.sites)
      if (site.root >= orderedRootClosed.size() ||
          (!generatedOrigins[site.root].contains(semanticOrigin(site.site)) &&
           (sharedCalendar || !staticNBAPlan.startupOrigins.contains(
                                  semanticOrigin(site.site))))) {
        if (site.root < orderedRootClosed.size())
          orderedRootClosed[site.root] = 0;
      }
    // The shared queue also captures the original runtime implementations,
    // including initializers and VPI fallback (LRM 4.6(b), 10.4.2, 38.34).
    for (uint32_t root = 0; root != orderedRootClosed.size(); ++root)
      if (root < staticNBAPlan.runtimeQueueRoots.size() &&
          staticNBAPlan.runtimeQueueRoots[root])
        orderedRootClosed[root] = 1;
    DenseMap<std::pair<Operation *, uint64_t>, uint32_t> sourceRegions;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          auto design = function->getParentOfType<sim::SimDesignOp>();
          if (design && function.getCodeUnitIdAttr())
            sourceRegions.try_emplace(
                {design, function.getCodeUnitIdAttr().getUInt()},
                getRuntimeEventRegion(function.getHomeRegion()));
        });
    DynamicEvalNBAProofContext proofContext{
        stateLayout,
        staticNBAPlan,
        resolved->fanoutEntries,
        directFragments,
        resolved->mergedExecutors,
        resolved->periodicEntryRecords,
        resolved->periodicOwnerBits,
        periodicClocks,
        vpi.requiresPublicationGuards() && !vpi.allowsWrite()
            ? ArrayRef<NativePeriodicAlias>{}
            : periodicAliases,
        generatedTransitionRanges,
        computeGraph,
        orderedRootClosed,
        sourceRegions};
    const DynamicEvalNBAProofAnalysis proofAnalysis(proofContext, evalClosure);
    llvm::SmallPtrSet<Operation *, 16> evalClosureSet;
    for (sim::SimFuncOp function : evalClosure)
      evalClosureSet.insert(function.getOperation());
    DenseMap<Operation *, SmallVector<Operation *, 2>> incomingEvalCalls;
    SymbolTableCollection callSymbols;
    for (sim::SimFuncOp caller : evalClosure) {
      sim::SimDesignOp design = caller->getParentOfType<sim::SimDesignOp>();
      if (!design)
        continue;
      caller.walk([&](Operation *operation) {
        StringRef calleeName;
        if (auto call = dyn_cast<sim::SimCallOp>(operation))
          calleeName = call.getCallee();
        else if (auto call = dyn_cast<LLVM::CallOp>(operation)) {
          if (!call.getCallee())
            return;
          calleeName = *call.getCallee();
        } else {
          return;
        }
        sim::SimFuncOp callee = callSymbols.lookupSymbolIn<sim::SimFuncOp>(
            design, StringAttr::get(context, calleeName));
        if (callee && evalClosureSet.contains(callee.getOperation()))
          incomingEvalCalls[callee.getOperation()].push_back(operation);
      });
    }
    DenseMap<Operation *, std::unique_ptr<analysis::WriteExecutionBounds>>
        executionBounds;
    auto solveBounds = [&](sim::SimFuncOp function,
                           SymbolTableCollection &symbols) {
      auto design = function->getParentOfType<sim::SimDesignOp>();
      SmallVector<Operation *> calls;
      function.walk([&](Operation *op) {
        if (isa<schedule::NativeNBAStageOp>(op)) {
          calls.push_back(op);
          return;
        }
        StringRef calleeName;
        if (auto call = dyn_cast<sim::SimCallOp>(op))
          calleeName = call.getCallee();
        else if (auto call = dyn_cast<LLVM::CallOp>(op)) {
          if (!call.getCallee())
            return;
          calleeName = *call.getCallee();
        } else
          return;
        auto callee = design
                          ? symbols.lookupSymbolIn<sim::SimFuncOp>(
                                design, StringAttr::get(context, calleeName))
                          : sim::SimFuncOp{};
        if (callee && evalClosureSet.contains(callee))
          calls.push_back(op);
      });
      // The call closure below checks re-entry and multiplicity. This local
      // lattice counts the explicit call instructions after conversion.
      return std::make_unique<analysis::WriteExecutionBounds>(function, calls,
                                                              false);
    };
    auto boundsFor =
        [&](sim::SimFuncOp function) -> analysis::WriteExecutionBounds & {
      auto &bounds = executionBounds[function.getOperation()];
      if (!bounds)
        bounds = solveBounds(function, callSymbols);
      return *bounds;
    };
    // The proofs below ask for the bounds of every direct body with a dynamic
    // NBA. A worker's constant propagation folds only within its own function.
    if (analysis::walksConcurrently(module, evalClosure.size())) {
      std::vector<std::unique_ptr<analysis::WriteExecutionBounds>> solved(
          evalClosure.size());
      LockedSymbolTableCollection symbols(callSymbols);
      analysis::parallelForChunked(context, evalClosure.size(), [&](size_t i) {
        sim::SimFuncOp function = evalClosure[i];
        if (!::talos::schedule::has<
                ::talos::schedule::Field::EvalDirectFragment>(function))
          return;
        bool hasDynamicNBA = function
                                 .walk([](schedule::NativeNBAStageOp) {
                                   return WalkResult::interrupt();
                                 })
                                 .wasInterrupted();
        if (hasDynamicNBA)
          solved[i] = solveBounds(function, symbols);
      });
      for (auto [function, bounds] : llvm::zip_equal(evalClosure, solved))
        if (bounds)
          executionBounds[function.getOperation()] = std::move(bounds);
    }
    DenseMap<Operation *, bool> closureOnceMemo;
    llvm::SmallPtrSet<Operation *, 16> closureOnceVisiting;
    std::function<bool(sim::SimFuncOp)> closureExecutesAtMostOnce =
        [&](sim::SimFuncOp function) {
          auto memo = closureOnceMemo.find(function.getOperation());
          if (memo != closureOnceMemo.end())
            return memo->second;
          if (!closureOnceVisiting.insert(function.getOperation()).second)
            return false;
          ArrayRef<Operation *> incoming =
              incomingEvalCalls[function.getOperation()];
          bool once = incoming.empty();
          if (incoming.size() == 1) {
            Operation *call = incoming.front();
            sim::SimFuncOp caller = call->getParentOfType<sim::SimFuncOp>();
            once = caller && boundsFor(caller).executesAtMostOnce(call) &&
                   closureExecutesAtMostOnce(caller);
          }
          closureOnceVisiting.erase(function.getOperation());
          closureOnceMemo[function.getOperation()] = once;
          return once;
        };
    LogicalResult valid = success();
    bool needsRuntimeFallback = false;
    // A shared four-state barrier may already need the sparse ordered FIFO.
    // Count the additional per-site lanes a separate unrolled commit would
    // have to visit. A four-field slot needs an address and access for each
    // field at staging and at commit, in addition to its two-plane update.
    const bool sharedFourState =
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
        !native::has<native::TwoState>(module);
    llvm::DenseSet<uint64_t> fixedSites;
    uint64_t fixedLanes = 0;
    bool needsOrderedWide = false;
    for (sim::SimFuncOp function : evalClosure) {
      if (failed(valid))
        break;
      bool directBody =
          ::talos::schedule::has<::talos::schedule::Field::EvalDirectFragment>(
              function);
      function.walk([&](schedule::NativeNBAStageOp stage) {
        if (failed(valid))
          return;
        if (!directBody) {
          // Shared helpers may execute through multiple call sites or the
          // ordinary coroutine fallback. Keep their ordered NBA staging in
          // the runtime scheduler until an interprocedural path/count proof
          // and a private Eval clone both exist.
          needsRuntimeFallback = true;
          if (native::has<native::DebugTiming>(module))
            llvm::errs() << "eval LLVM rejection: NBA helper "
                         << function.getSymName() << '\n';
          return;
        }
        FailureOr<DynamicEvalNBAProof> proof = proveDynamicEvalNBA(
            stage, proofContext, proofAnalysis,
            closureExecutesAtMostOnce(function), boundsFor(function));
        if (failed(proof)) {
          valid = failure();
          return;
        }
        if (!proof->eligible) {
          stage.emitRemark("dynamic NBA is ineligible for generated eval")
              << " (commit-region=" << proof->commitRegion
              << ", periodic-entry=" << static_cast<bool>(proof->periodicRecord)
              << ", exclusive-periodic-ingress="
              << proof->exclusivePeriodicIngress
              << ", periodic-ingress-count=" << proof->periodicIngressCount
              << ", non-periodic-ingress-count="
              << proof->nonPeriodicIngressCount
              << ", periodic-ingress-transition-conflicts="
              << proof->periodicIngressTransitionConflicts
              << ", unique-semantic-root-site=" << proof->uniqueSemanticRootSite
              << ", site-once=" << proof->siteExecutesAtMostOnce << ")";
          if (native::has<native::DebugTiming>(module)) {
            auto root = staticNBAPlan.siteRoots.find(stage.getSite());
            llvm::errs() << "eval LLVM rejection: NBA function="
                         << function.getSymName() << " site=" << stage.getSite()
                         << " root="
                         << (root == staticNBAPlan.siteRoots.end()
                                 ? UINT32_MAX
                                 : root->second)
                         << " periodic=" << bool(proof->periodicRecord)
                         << " exclusive=" << proof->exclusivePeriodicIngress
                         << " once=" << proof->siteExecutesAtMostOnce << "\n";
          }
        }
        needsRuntimeFallback |= !proof->eligible;
        needsOrderedWide |= proof->orderedWide;
        if (sharedFourState && proof->periodicWideLatch &&
            proof->canUseOrderedQueue &&
            fixedSites.insert(stage.getSite()).second)
          fixedLanes += llvm::divideCeil(stage.getWidth(), 64);
        dynamicNBAProofs.try_emplace(stage.getOperation(), std::move(*proof));
      });
    }
    if (failed(valid))
      return failure();
    if (needsRuntimeFallback)
      return false;
    constexpr unsigned fourStateSlotCost = 32;
    if (needsOrderedWide && sharedFourState &&
        fixedLanes >
            schedule::getMaxInlineOperations(module) / fourStateSlotCost) {
      unsigned selected = 0;
      for (auto &entry : dynamicNBAProofs) {
        auto &proof = entry.second;
        if (proof.periodicWideLatch && proof.canUseOrderedQueue) {
          // Same target and RHS sampling. The queue is closed over every
          // writer and retains execution order, including intermediate X/Z
          // transitions (IEEE 1800-2023 4.6(b), 4.9.4, 10.4.2).
          proof.periodicWideLatch = false;
          proof.orderedWide = true;
          ++selected;
        }
      }
      if (selected && native::has<native::DebugTiming>(module))
        llvm::errs() << "talos four-state NBA slots: ordered-sites=" << selected
                     << " candidate-lanes=" << fixedLanes << '\n';
    }
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalGenerated>(
      module, UnitAttr::get(module.getContext()));
  return true;
}

uint64_t NativeEvalPlanBuilder::atomicOrderedWidth(uint32_t root,
                                                   uint64_t width) {
  if (width <= 64 ||
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    return 0;
  bool observed = staticFanoutPlan.runtimeTransitionStates.contains(
                      staticNBAPlan.roots[root].static_state) ||
                  vpi.getMode() != schedule::ComputeVPIMode::Off ||
                  !native::has<native::ClosedExecutable>(module);
  return observed ? width : 0;
}

void NativeEvalPlanBuilder::adoptResolvedPlan() {
  nbaRoots = staticNBAPlan.roots;
  nbaSites = staticNBAPlan.sites;
  indexedFanoutEntries = std::move(resolved->fanoutEntries);
  fanoutEntries = indexedFanoutEntries;
  // Publications, clocks and NBA roots each select fanout entries by static
  // state. Index the table once, in table order, rather than scanning every
  // entry per publisher.
  for (auto [index, entry] : llvm::enumerate(fanoutEntries))
    fanoutIndicesByState[entry.static_state].push_back(index);
  clockKernels = std::move(resolved->clockKernels);
  mergedFragments = std::move(resolved->mergedFragments);
  mergedExecutors = std::move(resolved->mergedExecutors);
  mergedTwoStateExecutors = std::move(resolved->mergedTwoStateExecutors);
  mergedPromotionRanges = std::move(resolved->mergedPromotionRanges);
  periodicOwnerBits = std::move(resolved->periodicOwnerBits);
  ownerSubsumptionMasks = std::move(resolved->ownerSubsumptionMasks);
  handoffPredecessorMasks = std::move(resolved->handoffPredecessorMasks);
  // Planning gives deferred owners the highest bits.
  firstDeferredBit =
      static_cast<uint32_t>(llvm::find(resolved->deferredOwners, true) -
                            resolved->deferredOwners.begin());
  nbaTaintWordCount = resolved->nbaTaintWordCount;
  recordNBATaintMasks = std::move(resolved->recordNBATaintMasks);
  nbaTaintedRecords = std::move(resolved->nbaTaintedRecords);
  if (auto inputs =
          schedule::get<schedule::Field::EvalAssertionObservers>(module)) {
    assertionPlanFlags = TALOS_RT_NATIVE_SCHEDULE_ASSERTION_OBSERVERS;
    if (inputs.getValue())
      assertionPlanFlags |= TALOS_RT_NATIVE_SCHEDULE_FORWARDED_ASSERTION_INPUTS;
  }
  ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
      module, [&](sim::SimFuncOp function) {
        prioritySignalHandoff |= ::talos::schedule::has<
            ::talos::schedule::Field::PrioritySignalResume>(function);
      });
  // All implementations of one source site must share a capture: a process
  // can change between its two-state and four-state bodies within a barrier.
  // If any implementation needs the queue/periodic protocol, keep the whole
  // root on that protocol rather than mixing independently committed slots.
  llvm::SmallDenseSet<uint32_t, 8> separateCaptureRoots;
  for (auto &[operation, proof] : dynamicNBAProofs)
    if (!proof.coalescedWholeRoot) {
      separateCaptureRoots.insert(staticNBAPlan.siteRoots.lookup(
          cast<schedule::NativeNBAStageOp>(operation).getSite()));
    }
  llvm::SmallDenseSet<uint32_t, 8> coalescedRoots;
  for (auto &[operation, proof] : dynamicNBAProofs)
    if (proof.coalescedWholeRoot) {
      uint32_t root = staticNBAPlan.siteRoots.lookup(
          cast<schedule::NativeNBAStageOp>(operation).getSite());
      if (separateCaptureRoots.contains(root)) {
        proof.coalescedWholeRoot = false;
        proof.orderedWide = !proof.periodicWideLatch;
      } else {
        coalescedRoots.insert(root);
      }
    }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos eval coalesced whole-root NBA: roots="
                 << coalescedRoots.size() << '\n';
}

bool NativeEvalPlanBuilder::holdsInFIFO(uint32_t root) {
  return root < staticNBAPlan.readOrderedHoldRoots.size() &&
         staticNBAPlan.readOrderedHoldRoots.test(root) &&
         orderedNBARoots.contains(root);
}

bool NativeEvalPlanBuilder::tracksPending(uint32_t root) {
  return holdsInFIFO(root) ||
         (!sharedCalendar && orderedNBARoots.contains(root) &&
          wideSiteRoots.contains(root) &&
          root < staticNBAPlan.unchangedSafeRoots.size() &&
          staticNBAPlan.unchangedSafeRoots[root]);
}

Value NativeEvalPlanBuilder::fifoWord(OpBuilder &b, Location loc,
                                      uint32_t root) {
  Value base = LLVM::AddressOfOp::create(b, loc, pointer, fifoPendingName);
  return byteGEP(b, loc, base, uint64_t{root / 64} * 8);
}

bool NativeEvalPlanBuilder::ownerMayTaintNBA(unsigned recordIndex) {
  return recordIndex < nbaTaintedRecords.size() &&
         nbaTaintedRecords.test(recordIndex);
}

void NativeEvalPlanBuilder::markOwnerNBATaint(unsigned recordIndex) {
  if (!ownerMayTaintNBA(recordIndex) || nbaTaintWordCount == 0)
    return;
  for (uint32_t word = 0; word != nbaTaintWordCount; ++word) {
    uint64_t mask = recordNBATaintMasks[recordIndex][word];
    if (mask == 0)
      continue;
    Value old = loadMaskWord(builder, location,
                             schedule::EvalMask::StepFourStateNBARoots, word);
    storeMaskWord(
        builder, location,
        arith::OrIOp::create(builder, location, old,
                             llvmConstant(builder, location, i64, mask)),
        schedule::EvalMask::StepFourStateNBARoots, word);
  }
}

void NativeEvalPlanBuilder::planOrderedNBARootsAndBanks() {
  for (auto &[operation, proof] : dynamicNBAProofs)
    if (proof.orderedWide) {
      orderedNBARoots.insert(staticNBAPlan.siteRoots.lookup(
          cast<schedule::NativeNBAStageOp>(operation).getSite()));
    }
  // Every implementation and cold source site of a whole-value bank
  // captures the same complete root. A dynamic selection or a different
  // destination retains the ordered queue for that entire root.
  changeBanks = SmallVector<std::string>(nbaRoots.size());
  llvm::SmallDenseSet<uint32_t, 8> bankCandidates;
  for (uint32_t root : orderedNBARoots)
    if (dataLayout.isLittleEndian() &&
        root < staticNBAPlan.wholeChangeBanks.size() &&
        staticNBAPlan.wholeChangeBanks[root] &&
        staticNBAPlan.generatedAccumulators[root].empty())
      bankCandidates.insert(root);
  for (auto &[operation, proof] : dynamicNBAProofs) {
    auto stage = cast<schedule::NativeNBAStageOp>(operation);
    auto root = staticNBAPlan.siteRoots.find(stage.getSite());
    if (root == staticNBAPlan.siteRoots.end() ||
        !bankCandidates.contains(root->second))
      continue;
    const auto &target = nbaRoots[root->second];
    auto handle = constantU64(stage.getHandle());
    if (!proof.eligible || stage.getWidth() != target.bit_width ||
        handle != talos_rt_stable_handle_encode(TALOS_RT_STABLE_HANDLE_STATIC,
                                                target.static_state, 0))
      bankCandidates.erase(root->second);
  }
  OpBuilder bankBuilder = OpBuilder::atBlockBegin(module.getBody());
  // A two-state bank has no X/Z words (makeWholeNBASlot).
  twoStateBanks = native::has<native::TwoState>(module);
  for (unsigned root = 0; root < changeBanks.size(); ++root) {
    if (!bankCandidates.contains(root))
      continue;
    orderedNBARoots.erase(root);
    changeBanks[root] =
        (Twine("__talos_eval_nba_change_bank_") + Twine(root)).str();
    uint64_t words = (nbaRoots[root].bit_width + 63) / 64;
    auto word = bankBuilder.getI64Type();
    auto array = LLVM::LLVMArrayType::get(word, words);
    for (StringRef suffix :
         {"value", "unknown", "transient", "valid", "offset"}) {
      if (twoStateBanks && suffix == "unknown")
        continue;
      Type type = suffix == "valid"    ? Type(bankBuilder.getI32Type())
                  : suffix == "offset" ? Type(word)
                                       : Type(array);
      auto global = LLVM::GlobalOp::create(
          bankBuilder, location, type, false, LLVM::Linkage::Internal,
          (Twine(changeBanks[root]) + "." + suffix).str(), Attribute{}, 8);
      Block *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder b = OpBuilder::atBlockBegin(init);
      LLVM::ReturnOp::create(b, location,
                             LLVM::ZeroOp::create(b, location, type));
    }
  }
  if (native::has<native::DebugTiming>(module))
    llvm::errs() << "talos whole-value change banks: roots="
                 << bankCandidates.size() << '\n';
  hasOrderedNBA = !orderedNBARoots.empty();
  sharedCalendar = schedule::has<schedule::Field::EvalRuntimeCalendar>(module);
  for (const talos_rt_static_nba_site &site : staticNBAPlan.sites)
    if (auto width = staticNBAPlan.siteWidths.find(site.site);
        width != staticNBAPlan.siteWidths.end() && width->second > 64)
      wideSiteRoots.insert(site.root);
  trackFIFO = llvm::any_of(
      orderedNBARoots, [this](uint32_t root) { return tracksPending(root); });
  // Outside the shared calendar a startup NBA commits through the runtime
  // barrier (NativeStaticNBAPlan::startupOrigins). On the runtime's slow path
  // it sets no dirty bit, so only the runtime query sees it pending: drop an
  // unchanged capture of its root only where that query runs (LRM 4.6(b)).
  if (!sharedCalendar)
    for (const talos_rt_static_nba_site &site : staticNBAPlan.sites) {
      auto origin = staticNBAPlan.siteSemanticOrigins.find(site.site);
      if (staticNBAPlan.startupOrigins.contains(
              origin == staticNBAPlan.siteSemanticOrigins.end()
                  ? site.site
                  : origin->second))
        startupRoots.insert(site.root);
    }
  fifoWords = (nbaRoots.size() + 63) / 64;
  if (hasOrderedNBA) {
    OpBuilder globals = OpBuilder::atBlockBegin(module.getBody());
    auto makeZero = [&](StringRef name, Type type) {
      auto global =
          LLVM::GlobalOp::create(globals, location, type, false,
                                 LLVM::Linkage::Internal, name, Attribute{}, 8);
      Block *init = new Block;
      global.getInitializerRegion().push_back(init);
      OpBuilder initBuilder = OpBuilder::atBlockBegin(init);
      LLVM::ReturnOp::create(initBuilder, location,
                             LLVM::ZeroOp::create(initBuilder, location, type));
    };
    makeZero(evalNBAQueueName, LLVM::LLVMStructType::getLiteral(
                                   context, {pointer, i32, i32, i32}));
    if (trackFIFO) {
      makeZero(fifoPendingName, LLVM::LLVMArrayType::get(i64, fifoWords));
      declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaRuntimePending);
    }
    if (native::has<native::ReadableEvalState>(module))
      declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaCaptureWord);
    declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaReserve);
    declareNativeRuntime(module, NativeRuntimeEntry::EvalNbaReserveRecords);
  }
  for (const NativeDirectFragment &direct : directFragments)
    if (direct.tier2Convergence || direct.handoffContinuation)
      for (StringRef name :
           {StringRef(direct.wrapper), StringRef(direct.twoStateWrapper)})
        if (!name.empty())
          if (auto function = executorSymbols->lookup<LLVM::LLVMFuncOp>(name)) {
            if (direct.tier2Convergence)
              ::talos::schedule::set<schedule::metadata::evalTier2Convergence>(
                  function, UnitAttr::get(context));
            if (direct.handoffContinuation)
              ::talos::schedule::set<schedule::Field::EvalHandoffOwner>(
                  function, UnitAttr::get(context));
          }
}

LogicalResult NativeEvalPlanBuilder::decideScheduleModes() {
  // Static time/region control and exact actor fanout are independent of VPI
  // reads. Writable VPI hands dirty roots and the affected event slot to the
  // existing guarded state/control paths; the exact dependency table remains
  // valid and can continue to wake native actors without subscriptions.
  closedEvalSchedule = fullyStatic || staticEvalIsland;
  staticControlEnabled =
      enableStaticControl && closedEvalSchedule && vpi.hasComputeGraph();
  staticFanoutEnabled = enableStaticFanout && staticFanoutPlan.exact &&
                        closedEvalSchedule && vpi.hasComputeGraph();
  guardedFanoutEnabled = !staticFanoutEnabled && staticFanoutPlan.exact &&
                         closedEvalSchedule && vpi.hasComputeGraph();
  guardedSpecializationEnabled =
      vpi.requiresPublicationGuards() && (enableDirectState || enableStaticNBA);
  cleanSuperstepEnabled = enableCleanSuperstep && staticControlEnabled &&
                          staticFanoutPlan.exact && closedEvalSchedule;
  // Retain direct kernels only for a certified complete schedule or a closed
  // eval island. Other hybrid/guarded schedules keep the same fanout metadata
  // but use its exact compute-node fallback identities transactionally.
  if (!cleanSuperstepEnabled) {
    clockKernels.clear();
    mergedFragments.clear();
    mergedExecutors.clear();
    mergedTwoStateExecutors.clear();
    mergedPromotionRanges.clear();
    handoffPredecessorMasks.clear();
    for (talos_rt_static_fanout_entry &entry : indexedFanoutEntries) {
      entry.kernel = 0;
      entry.merged_bit = 0;
    }
  }
  if (auto image = runtime::get<runtime::BytecodeImage>(module)) {
    ArrayRef<int8_t> bytes = image.asArrayRef();
    if (bytes.size() < 40)
      return module.emitError("embedded bytecode checksum is truncated");
    for (unsigned byte = 0; byte != 8; ++byte)
      graphLayoutChecksum |= uint64_t{static_cast<uint8_t>(bytes[32 + byte])}
                             << (byte * 8);
  }
  return success();
}

void NativeEvalPlanBuilder::emitScheduleStateGlobals() {
  Type stateType = LLVM::LLVMArrayType::get(pointer, actorCount);
  evalFastNBARootsName =
      schedule::getEvalMaskGlobalName(schedule::EvalMask::FastNBARoots);
  constexpr StringLiteral promotionLatchedName =
      "__talos_eval_promotion_latched_v1";
  constexpr StringLiteral promotionKernelLatchedName =
      "__talos_eval_kernel_promotion_latched_v1";
  const StringRef promotionPendingMaskName =
      schedule::getEvalMaskGlobalName(schedule::EvalMask::PromotionPending);
  ownerCount = std::max<size_t>(64, mergedFragments.size());
  allOwners = APInt::getAllOnes(ownerCount);
  readyLayout = EvalReadySetLayout(ownerCount);
  pathGuardedOwnerMask = APInt(ownerCount, 0);

  builder.setInsertionPointToStart(module.getBody());
  auto state = LLVM::GlobalOp::create(builder, location, stateType, false,
                                      LLVM::Linkage::Internal, stateName,
                                      Attribute{}, 8);
  Block *initializer = new Block;
  state.getInitializerRegion().push_back(initializer);
  builder.setInsertionPointToStart(initializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, stateType));

  builder.setInsertionPointToStart(module.getBody());
  auto periodicTermination = LLVM::GlobalOp::create(
      builder, location, pointer, false, LLVM::Linkage::Internal,
      periodicTerminationName, Attribute{}, 8);
  Block *periodicTerminationInitializer = new Block;
  periodicTermination.getInitializerRegion().push_back(
      periodicTerminationInitializer);
  builder.setInsertionPointToStart(periodicTerminationInitializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, pointer));

  builder.setInsertionPointToStart(module.getBody());
  auto terminationContext = LLVM::GlobalOp::create(
      builder, location, pointer, false, LLVM::Linkage::Internal,
      terminationContextName, Attribute{}, 8);
  Block *terminationContextInitializer = new Block;
  terminationContext.getInitializerRegion().push_back(
      terminationContextInitializer);
  builder.setInsertionPointToStart(terminationContextInitializer);
  LLVM::ReturnOp::create(builder, location,
                         LLVM::ZeroOp::create(builder, location, pointer));

  // Packed NBA staging may already have created the step evidence globals.
  materializeEvalStepFourStateGlobals(module, nbaTaintWordCount);
  if (nbaTaintWordCount != 0) {
    Type taintType = LLVM::LLVMArrayType::get(i64, nbaTaintWordCount);
    builder.setInsertionPointToStart(module.getBody());
    auto fastRoots = LLVM::GlobalOp::create(
        builder, location, taintType, false, LLVM::Linkage::Internal,
        evalFastNBARootsName, Attribute{}, 8);
    Block *fastRootsInitializer = new Block;
    fastRoots.getInitializerRegion().push_back(fastRootsInitializer);
    builder.setInsertionPointToStart(fastRootsInitializer);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, taintType));
  }
  builder.setInsertionPointToStart(module.getBody());
  promotionLatched = LLVM::GlobalOp::create(
      builder, location, builder.getI8Type(), false, LLVM::Linkage::Internal,
      promotionLatchedName, builder.getI8IntegerAttr(0), 1);

  Type kernelLatchType =
      LLVM::LLVMArrayType::get(builder.getI8Type(), mergedFragments.size());
  builder.setInsertionPointToStart(module.getBody());
  promotionKernelLatched = LLVM::GlobalOp::create(
      builder, location, kernelLatchType, false, LLVM::Linkage::Internal,
      promotionKernelLatchedName, Attribute{}, 1);
  Block *kernelLatchInitializer = new Block;
  promotionKernelLatched.getInitializerRegion().push_back(
      kernelLatchInitializer);
  builder.setInsertionPointToStart(kernelLatchInitializer);
  LLVM::ReturnOp::create(
      builder, location,
      LLVM::ZeroOp::create(builder, location, kernelLatchType));

  initialPromotionPendingMask = APInt(ownerCount, 0);
  for (auto [index, executor] : llvm::enumerate(mergedTwoStateExecutors))
    if (!executor.empty())
      initialPromotionPendingMask.setBit(mergedFragments[index].bit);
  builder.setInsertionPointToStart(module.getBody());
  Type pendingMaskType =
      LLVM::LLVMArrayType::get(i64, initialPromotionPendingMask.getNumWords());
  auto promotionPendingMask = LLVM::GlobalOp::create(
      builder, location, pendingMaskType, false, LLVM::Linkage::Internal,
      promotionPendingMaskName, Attribute{}, 8);
  Block *pendingInitializer = new Block;
  promotionPendingMask.getInitializerRegion().push_back(pendingInitializer);
  builder.setInsertionPointToStart(pendingInitializer);
  Value pendingInitial =
      LLVM::ZeroOp::create(builder, location, pendingMaskType);
  for (unsigned word = 0; word != initialPromotionPendingMask.getNumWords();
       ++word)
    pendingInitial = LLVM::InsertValueOp::create(
        builder, location, pendingInitial,
        llvmConstant(builder, location, i64,
                     ownerMaskWord(initialPromotionPendingMask, word)),
        ArrayRef<int64_t>{word});
  LLVM::ReturnOp::create(builder, location, pendingInitial);

  // Preserve the revision-verified physical proof ranges for the final LLVM
  // reverse index. These describe value-domain certificates, not new owners.
  SmallVector<Attribute> promotionDependencies;
  for (auto [index, executor] : llvm::enumerate(mergedTwoStateExecutors)) {
    if (executor.empty() || mergedPromotionRanges[index].empty())
      continue;
    SmallVector<int64_t> encoded;
    for (const auto &range : mergedPromotionRanges[index]) {
      encoded.push_back(range.bitOffset);
      encoded.push_back(range.bitWidth);
    }
    promotionDependencies.push_back(schedule::KernelProofDependencyAttr::get(
        builder.getContext(), builder.getI64IntegerAttr(index),
        builder.getI64IntegerAttr(mergedFragments[index].bit),
        builder.getDenseI64ArrayAttr(encoded)));
  }
  ::talos::schedule::set<::talos::schedule::Field::EvalKernelProofDependencies>(
      promotionKernelLatched, builder.getArrayAttr(promotionDependencies));
}

// Declare in the original symbol order, but build the reset body only
// once the immutable ranked chunk plan has sized its independent domains.
// Context installation and external intervention must clear every positive
// group proof even if no member certificate matched (LRM 4.6, 38.34).
void NativeEvalPlanBuilder::emitPromotionReset(uint64_t groupCount) {
  Block *invalidateEntry = promotionInvalidate.addEntryBlock(builder);
  builder.setInsertionPointToStart(invalidateEntry);
  // Zero `bytes` bytes at global `name`.
  auto clearBytes = [&](StringRef name, uint64_t bytes) {
    Value address = LLVM::AddressOfOp::create(builder, location, pointer, name);
    Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
    LLVM::MemsetOp::create(builder, location, address, zero,
                           llvmConstant(builder, location, i64, bytes),
                           /*isVolatile=*/false);
  };
  Value notLatched = llvmConstant(builder, location, builder.getI8Type(), 0);
  LLVM::StoreOp::create(
      builder, location, notLatched,
      LLVM::AddressOfOp::create(builder, location, pointer,
                                promotionLatched.getSymName()),
      1);
  clearBytes(promotionKernelLatched.getSymName(), mergedFragments.size());
  if (groupCount)
    clearBytes(groupPromotionLatchName, groupCount);
  storeMaskWords(builder, location, schedule::EvalMask::PromotionPending,
                 initialPromotionPendingMask);
  if (nbaTaintWordCount != 0)
    clearBytes(evalFastNBARootsName,
               uint64_t{nbaTaintWordCount} * sizeof(uint64_t));
  LLVM::ReturnOp::create(builder, location, ValueRange{});
}

LogicalResult NativeEvalPlanBuilder::emitPromotionReadinessFunctions() {
  if (failed(materializeNativeKernelPromotionReadiness(
          module, stateLayout.bitCount, mergedPromotionRanges,
          mergedTwoStateExecutors, mergedFragments, resolved->rankedNodes)))
    return failure();

  // Path-dependent entry bodies keep activation-local probes. They do not
  // participate in a model-wide controller promotion certificate.
  for (auto [index, name] : llvm::enumerate(mergedTwoStateExecutors))
    if (auto function = executorSymbols->lookup<LLVM::LLVMFuncOp>(name))
      if (::talos::schedule::has<schedule::metadata::evalPathGuardedTwoState>(
              function))
        pathGuardedOwnerMask.setBit(mergedFragments[index].bit);

  builder.setInsertionPointToEnd(module.getBody());
  auto promotionReady = LLVM::LLVMFuncOp::create(
      builder, location, promotionReadyName,
      LLVM::LLVMFunctionType::get(builder.getI1Type(), {}, false));
  promotionReady->setAttr(
      "passthrough",
      builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
  Block *entry = promotionReady.addEntryBlock(builder);
  Block *scan = new Block;
  Block *alreadyKnown = new Block;
  promotionReady.getBody().push_back(scan);
  promotionReady.getBody().push_back(alreadyKnown);
  builder.setInsertionPointToStart(entry);
  Value latchedAddress = LLVM::AddressOfOp::create(
      builder, location, pointer, promotionLatched.getSymName());
  Value latched = LLVM::LoadOp::create(builder, location, builder.getI8Type(),
                                       latchedAddress, 1);
  Value isLatched = arith::CmpIOp::create(
      builder, location, arith::CmpIPredicate::ne, latched,
      llvmConstant(builder, location, builder.getI8Type(), 0));
  cf::CondBranchOp::create(builder, location, isLatched, alreadyKnown,
                           ValueRange{}, scan, ValueRange{});

  builder.setInsertionPointToStart(alreadyKnown);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, builder.getI1Type(), 1));

  builder.setInsertionPointToStart(scan);
  Value pending = maskedMaskWords(
      builder, location, schedule::EvalMask::PromotionPending, allOwners);
  Value known =
      arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                            pending, llvmConstant(builder, location, i64, 0));
  LLVM::StoreOp::create(
      builder, location,
      arith::SelectOp::create(
          builder, location, known,
          llvmConstant(builder, location, builder.getI8Type(), 1), latched),
      latchedAddress, 1);
  LLVM::ReturnOp::create(builder, location, known);

  // Runtime intervention invalidates the selected two-state closure without
  // scanning it. The next quiescent generated dispatch performs the single
  // masked unknown-plane scan and selects the appropriate variant again.
  builder.setInsertionPointToEnd(module.getBody());
  promotionInvalidate = LLVM::LLVMFuncOp::create(
      builder, location, promotionInvalidateName,
      LLVM::LLVMFunctionType::get(LLVM::LLVMVoidType::get(context), {}, false));
  promotionInvalidate->setAttr(
      "passthrough", builder.getArrayAttr({builder.getStringAttr("noinline"),
                                           builder.getStringAttr("cold")}));

  // The runtime calls this only while its transient fine scheduler is
  // quiescent. Keep the internal i1 promotion predicate convenient for the
  // generated coordinator and expose an ABI-sized result in the plan.
  builder.setInsertionPointToEnd(module.getBody());
  auto promotionQuery =
      LLVM::LLVMFuncOp::create(builder, location, promotionQueryName,
                               LLVM::LLVMFunctionType::get(i32, {}, false));
  Block *queryEntry = promotionQuery.addEntryBlock(builder);
  builder.setInsertionPointToStart(queryEntry);
  Value queryReady =
      LLVM::CallOp::create(builder, location, TypeRange{builder.getI1Type()},
                           SymbolRefAttr::get(context, promotionReadyName),
                           ValueRange{})
          .getResult();
  LLVM::ReturnOp::create(
      builder, location,
      arith::ExtUIOp::create(builder, location, i32, queryReady));
  return success();
}

uint32_t
NativeEvalPlanBuilder::ingressWordCount(const NativeEvalClockKernel &kernel) {
  (void)kernel;
  size_t bits = mergedFragments.size();
  return static_cast<uint32_t>((bits + 63) / 64);
}

LogicalResult NativeEvalPlanBuilder::emitNodeTablesAndIngressGlobals() {
  Type nodeType = LLVM::LLVMStructType::getLiteral(context, {i32, i32, i32});
  Type nodesType = LLVM::LLVMArrayType::get(nodeType, executableNodes.size());
  SmallVector<Attribute> nodeRows;
  nodeRows.reserve(executableNodes.size());
  for (const auto &node : executableNodes)
    nodeRows.push_back(integerStructAttr(
        cast<LLVM::LLVMStructType>(nodeType),
        {node.actor_slot, node.continuation, node.fusion_group}));
  makeConstantGlobal(module, location, nodesType, nodesName,
                     LLVM::Linkage::Internal, 4,
                     ArrayAttr::get(context, nodeRows));

  nbaDirtyWordCount = static_cast<uint32_t>((nbaRoots.size() + 63) / 64);
  nbaDirtySummaryWordCount = (nbaDirtyWordCount + 63) / 64;
  if (nbaDirtyWordCount != 0) {
    Type dirtyType = LLVM::LLVMArrayType::get(i64, nbaDirtyWordCount);
    if (auto declaration =
            module.lookupSymbol<LLVM::GlobalOp>(nbaDirtyRootsName)) {
      if (!declaration.getInitializerRegion().empty() ||
          declaration.getValue() || declaration.getGlobalType() != dirtyType)
        return declaration.emitError(
                   "incompatible native NBA state declaration"),
               failure();
      declaration.erase();
    }
    builder.setInsertionPointToStart(module.getBody());
    auto dirty = LLVM::GlobalOp::create(builder, location, dirtyType, false,
                                        LLVM::Linkage::Internal,
                                        nbaDirtyRootsName, Attribute{}, 8);
    Block *dirtyInitializer = new Block;
    dirty.getInitializerRegion().push_back(dirtyInitializer);
    builder.setInsertionPointToStart(dirtyInitializer);
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, dirtyType));
  }
  if (nbaDirtySummaryWordCount != 0) {
    Type summaryType = LLVM::LLVMArrayType::get(i64, nbaDirtySummaryWordCount);
    if (auto declaration =
            module.lookupSymbol<LLVM::GlobalOp>(nbaDirtySummaryName)) {
      if (!declaration.getInitializerRegion().empty() ||
          declaration.getValue() || declaration.getGlobalType() != summaryType)
        return declaration.emitError(
                   "incompatible native NBA state declaration"),
               failure();
      declaration.erase();
    }
    builder.setInsertionPointToStart(module.getBody());
    auto summary = LLVM::GlobalOp::create(builder, location, summaryType, false,
                                          LLVM::Linkage::Internal,
                                          nbaDirtySummaryName, Attribute{}, 8);
    Block *summaryInitializer = new Block;
    summary.getInitializerRegion().push_back(summaryInitializer);
    builder.setInsertionPointToStart(summaryInitializer);
    LLVM::ReturnOp::create(
        builder, location,
        LLVM::ZeroOp::create(builder, location, summaryType));
  }
  Type nbaSiteType = LLVM::LLVMStructType::getLiteral(context, {i64, i32, i32});
  if (!nbaSites.empty()) {
    Type sitesType = LLVM::LLVMArrayType::get(nbaSiteType, nbaSites.size());
    SmallVector<Attribute> rows;
    rows.reserve(nbaSites.size());
    for (const auto &site : nbaSites)
      rows.push_back(integerStructAttr(cast<LLVM::LLVMStructType>(nbaSiteType),
                                       {site.site, site.root, site.storage}));
    makeConstantGlobal(module, location, sitesType, nbaSitesName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
  Type fanoutType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i32, i32, i64, i64, i32, i32});
  if (!fanoutEntries.empty()) {
    Type entriesType =
        LLVM::LLVMArrayType::get(fanoutType, fanoutEntries.size());
    SmallVector<Attribute> rows;
    rows.reserve(fanoutEntries.size());
    for (const auto &entry : fanoutEntries)
      rows.push_back(integerStructAttr(
          cast<LLVM::LLVMStructType>(fanoutType),
          {entry.static_state, entry.actor_slot, entry.continuation, entry.edge,
           entry.compute_node, entry.reserved, entry.low_bit, entry.bit_width,
           entry.kernel, entry.merged_bit}));
    makeConstantGlobal(module, location, entriesType, fanoutName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
  builder.setInsertionPointToStart(module.getBody());
  if (!clockKernels.empty()) {
    Type ingressType = LLVM::LLVMArrayType::get(i64, readyLayout.storageWords);
    auto ingress = LLVM::GlobalOp::create(builder, location, ingressType, false,
                                          LLVM::Linkage::Internal,
                                          evalModelIngressName, Attribute{}, 8);
    Block *initializer = new Block;
    ingress.getInitializerRegion().push_back(initializer);
    OpBuilder initializerBuilder = OpBuilder::atBlockBegin(initializer);
    LLVM::ReturnOp::create(
        initializerBuilder, location,
        LLVM::ZeroOp::create(initializerBuilder, location, ingressType));
  }
  for (const NativeEvalClockKernel &kernel : clockKernels) {
    uint32_t words = ingressWordCount(kernel);
    Type activeType = LLVM::LLVMArrayType::get(i64, words);
    auto active = LLVM::GlobalOp::create(builder, location, activeType, false,
                                         LLVM::Linkage::Internal,
                                         kernel.activeName, Attribute{}, 8);
    Block *activeInitializer = new Block;
    active.getInitializerRegion().push_back(activeInitializer);
    OpBuilder activeBuilder = OpBuilder::atBlockBegin(activeInitializer);
    LLVM::ReturnOp::create(
        activeBuilder, location,
        LLVM::ZeroOp::create(activeBuilder, location, activeType));
  }
  return success();
}

LogicalResult NativeEvalPlanBuilder::rewriteClockKernelTransitions() {
  // The eval scheduler is a closed generated call graph. Replace scalar
  // transition publication in private eval bodies with direct ingress-bit
  // updates. No actor lookup, continuation validation, subscription scan, or
  // runtime callback remains on this path; records without a generated body
  // are intentionally outside this generated boundary.
  // Fixed generated state transitions are the only way a closed Tier-1 body
  // can reactivate a sensitivity owner before the NBA barrier.  Retain their
  // ranges after replacing the runtime calls so later one-entry NBA staging
  // can prove that its periodic ingress is not written by another eval body.
  if (!clockKernels.empty()) {
    // Resolve the generated body that executes under each compact ready bit.
    // Fusion helpers inherit the identity of their instance coordinator: the
    // coordinator executes the complete group before its ready bit is
    // consumed, so intra-group publications are already represented by its
    // statically ordered body.
    llvm::StringMap<unsigned> directByWrapper;
    llvm::DenseMap<uint32_t, SmallVector<unsigned>> fusionMembers;
    for (auto [index, direct] : llvm::enumerate(directFragments)) {
      directByWrapper.try_emplace(direct.wrapper, index);
      if (direct.fusionGroup != UINT32_MAX)
        fusionMembers[direct.fusionGroup].push_back(index);
    }
    llvm::StringMap<APInt> activeOwnerBits;
    // The bits the coordinator consumes after running a body: its records'
    // bits and the members their coordinators subsume. A wake to one of them
    // is dropped by that consume, so it must not be held past it.
    llvm::StringMap<APInt> consumedOwnerBits;
    DenseMap<std::pair<uint64_t, uint32_t>, std::pair<uint32_t, uint32_t>>
        physicalSourceOwners;
    DenseMap<uint64_t, std::pair<uint32_t, uint32_t>> uniqueCodeUnitOwners;
    DenseSet<uint64_t> ambiguousCodeUnitOwners;
    auto mapActiveBody = [&](StringRef name, uint32_t bit) -> LogicalResult {
      if (name.empty())
        return success();
      activeOwnerBits.try_emplace(name, ownerCount, 0)
          .first->second.setBit(bit);
      return success();
    };
    for (auto [recordIndex, executor] : llvm::enumerate(mergedExecutors)) {
      auto selected = directByWrapper.find(executor);
      if (selected == directByWrapper.end())
        continue;
      const NativeDirectFragment &direct = directFragments[selected->second];
      SmallVector<unsigned, 1> members{selected->second};
      if (direct.instanceCoordinator && direct.fusionGroup != UINT32_MAX)
        members = fusionMembers.lookup(direct.fusionGroup);
      for (unsigned member : members) {
        if (failed(mapActiveBody(directFragments[member].body,
                                 mergedFragments[recordIndex].bit)) ||
            failed(mapActiveBody(directFragments[member].twoStateBody,
                                 mergedFragments[recordIndex].bit)))
          return failure();
        for (StringRef body : {StringRef(directFragments[member].body),
                               StringRef(directFragments[member].twoStateBody)}) {
          if (body.empty())
            continue;
          APInt &consumed =
              consumedOwnerBits.try_emplace(body, ownerCount, 0).first->second;
          consumed.setBit(mergedFragments[recordIndex].bit);
          if (recordIndex < ownerSubsumptionMasks.size() &&
              ownerSubsumptionMasks[recordIndex].getBitWidth() == ownerCount)
            consumed |= ownerSubsumptionMasks[recordIndex];
        }
      }
    }
    // An Active handoff readies the owner of its continuation's body, which
    // runs later in the same Active region (IEEE 1800-2023 4.7). When that
    // activation ends at the actor's wait, the wakes its first body's owner
    // received meanwhile are discarded: a suspended process is not waiting on
    // its event control (4.5, 9.4.2).
    unsigned handoffWakes = 0, handoffDiscards = 0;
    for (sim::SimFuncOp function :
         collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
      WalkResult handoffs = function.walk([&](sim::SimReturnOp exit) {
        FlatSymbolRefAttr body =
            ::talos::schedule::get<
                ::talos::schedule::Field::EvalHandoffContinuation>(exit);
        bool discard = !body;
        if (discard)
          body = ::talos::schedule::get<::talos::schedule::Field::EvalHandoffEnd>(
              exit);
        if (!body)
          return WalkResult::advance();
        auto owners = activeOwnerBits.find(body.getValue());
        if (owners == activeOwnerBits.end() || owners->second.isZero()) {
          exit.emitError("Active handoff body has no generated eval owner");
          return WalkResult::interrupt();
        }
        OpBuilder handoffBuilder(exit);
        updateReadyMask(handoffBuilder, exit.getLoc(),
                        schedule::ReadySet::Ingress, readyLayout,
                        owners->second, discard);
        ++(discard ? handoffDiscards : handoffWakes);
        return WalkResult::advance();
      });
      if (handoffs.wasInterrupted())
        return failure();
    }
    if ((handoffWakes || handoffDiscards) &&
        native::has<native::DebugTiming>(module))
      llvm::errs() << "talos eval handoff exits: wakes=" << handoffWakes
                   << " discards=" << handoffDiscards << '\n';
    // The first unfused direct fragment whose body or two-state body has a
    // given name, in table order.
    llvm::StringMap<std::pair<uint32_t, uint32_t>> bodySourceOwners;
    for (const NativeDirectFragment &direct : directFragments) {
      if (direct.instanceCoordinator)
        continue;
      std::pair<uint32_t, uint32_t> physical{direct.actorSlot,
                                             direct.continuation};
      for (StringRef body :
           {StringRef(direct.body), StringRef(direct.twoStateBody)})
        if (!body.empty())
          bodySourceOwners.try_emplace(body, physical);
      for (uint64_t codeUnit : direct.sourceCodeUnits) {
        physicalSourceOwners.try_emplace(
            std::pair{codeUnit, direct.continuation}, physical);
        auto [found, inserted] =
            uniqueCodeUnitOwners.try_emplace(codeUnit, physical);
        if (!inserted && found->second != physical)
          ambiguousCodeUnitOwners.insert(codeUnit);
      }
    }
    struct GeneratedTransition {
      schedule::NativeTransitionOp call;
      // Shared per body; null when no active owner maps to the body.
      const APInt *activeOwnerMask;
      std::optional<std::pair<uint32_t, uint32_t>> physicalSourceOwner;
      // Shared per body; null when no owner maps to the body.
      const APInt *consumedOwnerMask = nullptr;
    };
    SmallVector<GeneratedTransition> transitions;
    for (sim::SimFuncOp function :
         collectGeneratedEvalCallClosure(module, selectedRawBodies)) {
      auto activeOwner = activeOwnerBits.find(function.getSymName());
      const APInt *activeOwnerMask =
          activeOwner == activeOwnerBits.end() || activeOwner->second.isZero()
              ? nullptr
              : &activeOwner->second;
      auto consumedOwner = consumedOwnerBits.find(function.getSymName());
      const APInt *consumedOwnerMask = consumedOwner == consumedOwnerBits.end()
                                           ? nullptr
                                           : &consumedOwner->second;
      std::optional<std::pair<uint32_t, uint32_t>> bodySourceOwner;
      if (auto found = bodySourceOwners.find(function.getSymName());
          found != bodySourceOwners.end())
        bodySourceOwner = found->second;
      function.walk([&](schedule::NativeTransitionOp call) {
        std::optional<std::pair<uint32_t, uint32_t>> physicalSourceOwner;
        if (auto owner = call.getSourceOwnerAttr()) {
          auto codeUnit = owner.getCodeUnit();
          auto continuation = owner.getContinuation();
          if (codeUnit && continuation && continuation.getInt() > 0 &&
              static_cast<uint64_t>(continuation.getInt()) <= UINT32_MAX) {
            auto exact = physicalSourceOwners.find(
                {codeUnit.getUInt(),
                 static_cast<uint32_t>(continuation.getInt())});
            if (exact != physicalSourceOwners.end())
              physicalSourceOwner = exact->second;
            else if (!ambiguousCodeUnitOwners.contains(codeUnit.getUInt()))
              if (auto unique = uniqueCodeUnitOwners.find(codeUnit.getUInt());
                  unique != uniqueCodeUnitOwners.end())
                physicalSourceOwner = unique->second;
          }
        }
        // LRM 4.6(a), 9.4.2: an unfused generated body has one source
        // process even when its store originated in the entry activation
        // and carries continuation zero. Preserve that process's event-wait
        // identity; do not infer one for shared helpers or coordinators.
        if (!physicalSourceOwner)
          physicalSourceOwner = bodySourceOwner;
        transitions.push_back(
            {call, activeOwnerMask, physicalSourceOwner, consumedOwnerMask});
      });
    }
    DenseSet<Operation *> projectedSources;
    DenseMap<Operation *, unsigned> wholeChunks, projectedChunks;
    for (auto &entry : wholePublications)
      ++wholeChunks[entry.second];
    DenseSet<uint32_t> mixedRoutes;
    if (native::has<native::ClosedExecutable>(module) &&
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module) &&
        vpi.getMode() == schedule::ComputeVPIMode::Off) {
      for (uint32_t state : staticFanoutPlan.runtimeTransitionStates) {
        bool direct = false, alias = false;
        for (unsigned index : fanoutIndicesOf(state)) {
          uint32_t route = fanoutRoute(fanoutEntries[index]);
          direct |= route == TALOS_RT_FANOUT_DIRECT;
          alias |= route == TALOS_RT_FANOUT_PERIODIC_ALIAS;
        }
        if (direct && !alias)
          mixedRoutes.insert(state);
      }
    }
    llvm::MapVector<Operation *, uint32_t> wholeOwners;
    SmallVector<std::pair<schedule::NativeTransitionOp, uint32_t>>
        ownedPublications;
    // A clocked kernel's direct store performs an NBA update early. The
    // evaluations it causes belong to the NBA region that would perform the
    // update: they may run after every update of that region (IEEE 1800-2023
    // 4.5, 4.6(b), 4.7). Its wakes therefore wait in the held set, which the
    // coordinator merges when the region's updates are complete. Edges are
    // still decided here, at the store (9.4.2).
    llvm::SmallSetVector<int32_t, 16> heldWords;
    // The set a wake goes to: the ingress set, or the held set (created on
    // first use) for an NBA-equivalent store. The held set has the ingress
    // layout, so a held publication is the same ready update and coalesces
    // the same way; its dirty bits tell the coordinator what to merge.
    auto wakeSet = [&](bool held) {
      if (held && !module.lookupSymbol(evalNBAHeldWakesName)) {
        OpBuilder globalBuilder = OpBuilder::atBlockBegin(module.getBody());
        Type type = LLVM::LLVMArrayType::get(i64, readyLayout.storageWords);
        auto global = LLVM::GlobalOp::create(
            globalBuilder, location, type, false, LLVM::Linkage::Internal,
            evalNBAHeldWakesName, Attribute{}, 8);
        Block *initializer = new Block;
        global.getInitializerRegion().push_back(initializer);
        OpBuilder initializerBuilder = OpBuilder::atBlockBegin(initializer);
        LLVM::ReturnOp::create(
            initializerBuilder, location,
            LLVM::ZeroOp::create(initializerBuilder, location, type));
      }
      return held ? schedule::ReadySet::HeldWakes : schedule::ReadySet::Ingress;
    };
    auto publishWake = [&](OpBuilder &wakeBuilder, Location wakeLocation,
                           bool held, unsigned word, Value selected) {
      if (held)
        heldWords.insert(static_cast<int32_t>(word));
      updateEvalReadyWord(wakeBuilder, wakeLocation, wakeSet(held), readyLayout,
                          word, selected);
    };
    auto packedMask = [](uint64_t width) {
      return width >= 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
    };
    for (const GeneratedTransition &transition : transitions) {
      schedule::NativeTransitionOp call = transition.call;
      const APInt *activeOwnerMask = transition.activeOwnerMask;
      std::optional<std::pair<uint32_t, uint32_t>> physicalSourceOwner =
          transition.physicalSourceOwner;
      bool held = ::talos::schedule::has<
          ::talos::schedule::Field::EvalNbaEquivalentStore>(call);
      // A wake back to the executing owner, or to a member its coordinator
      // subsumes, stays in the ingress set: the coordinator's consume after
      // execution is what drops it.
      const APInt *consumedOwnerMask = transition.consumedOwnerMask;
      auto targetsSource = [&](uint32_t actorSlot, uint32_t continuation,
                               uint32_t bit) {
        return (physicalSourceOwner &&
                *physicalSourceOwner == std::pair{actorSlot, continuation}) ||
               (activeOwnerMask && (*activeOwnerMask)[bit]) ||
               (consumedOwnerMask && (*consumedOwnerMask)[bit]);
      };
      std::optional<uint64_t> staticState = call.getStaticState();
      std::optional<uint64_t> lowBit = constantU64(call.getOffset());
      std::optional<uint64_t> bitWidth = call.getWidth();
      bool hasRuntimeOwnedObserver =
          staticFanoutPlan.runtimeTransitionStates.contains(*staticState);
      if (staticFanoutPlan.runtimeRoutedTransitionStates.contains(*staticState))
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalRuntimeRoutedPublication>(
            call, UnitAttr::get(context));
      if (auto whole = wholePublications.lookup(call)) {
        // Word-level flags feed generated consumers. Computed predicates and
        // runtime waits observe one complete packed assignment, including bits
        // in different words (1800-2023 4.6, 9.4.2).
        if (!physicalSourceOwner)
          return whole->emitError("wide publication has no source actor"),
                 failure();
        wholeOwners.try_emplace(whole, physicalSourceOwner->first);
        hasRuntimeOwnedObserver = false;
      } else if (hasRuntimeOwnedObserver && physicalSourceOwner) {
        ownedPublications.emplace_back(call, physicalSourceOwner->first);
      }
      OpBuilder transitionBuilder(call);
      Value oldValue = call.getOldValue();
      Value oldUnknown = call.getOldUnknown();
      Value newValue = call.getNewValue();
      Value newUnknown = call.getNewUnknown();
      Value valueChanged = arith::XOrIOp::create(
          transitionBuilder, call.getLoc(), oldValue, newValue);
      Value changed = arith::OrIOp::create(
          transitionBuilder, call.getLoc(), valueChanged,
          arith::XOrIOp::create(transitionBuilder, call.getLoc(), oldUnknown,
                                newUnknown));
      if (!lowBit) {
        // An indexed store has a fixed root and a bounded variable lane.
        // Match each observer's physical range without a runtime handle or
        // ready-node lookup. Keep the source owner inactive during its store.
        auto constant = [&](uint64_t value) {
          return llvmConstant(transitionBuilder, call.getLoc(), i64, value);
        };
        auto invert = [&](Value value) {
          return arith::XOrIOp::create(transitionBuilder, call.getLoc(), value,
                                       constant(UINT64_MAX))
              .getResult();
        };
        Value start = call.getOffset();
        Value end = arith::AddIOp::create(transitionBuilder, call.getLoc(),
                                          start, constant(*bitWidth));
        Value oldZero =
            arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                  invert(oldUnknown), invert(oldValue));
        Value oldOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             invert(oldUnknown), oldValue);
        Value newZero =
            arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                  invert(newUnknown), invert(newValue));
        Value newOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             invert(newUnknown), newValue);
        Value posedge = arith::OrIOp::create(
            transitionBuilder, call.getLoc(),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldZero,
                                  invert(newZero)),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldUnknown,
                                  newOne));
        Value negedge = arith::OrIOp::create(
            transitionBuilder, call.getLoc(),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldOne,
                                  invert(newOne)),
            arith::AndIOp::create(transitionBuilder, call.getLoc(), oldUnknown,
                                  newZero));
        // Decide held or ingress per owner bit, as the static branch does.
        llvm::SmallDenseSet<uint32_t, 4> sourceBits;
        if (held)
          for (uint32_t fanoutIndex : fanoutIndicesOf(*staticState)) {
            const talos_rt_static_fanout_entry &entry =
                fanoutEntries[fanoutIndex];
            if (targetsSource(entry.actor_slot, entry.continuation,
                              entry.merged_bit))
              sourceBits.insert(entry.merged_bit);
          }
        for (uint32_t fanoutIndex : fanoutIndicesOf(*staticState)) {
          const talos_rt_static_fanout_entry &entry =
              fanoutEntries[fanoutIndex];
          if (entry.bit_width == 0 ||
              fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
              entry.kernel >= clockKernels.size())
            continue;
          if ((entry.reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) != 0) {
            if (physicalSourceOwner &&
                *physicalSourceOwner ==
                    std::pair{entry.actor_slot, entry.continuation})
              continue;
            if (!physicalSourceOwner && activeOwnerMask &&
                (*activeOwnerMask)[entry.merged_bit])
              continue;
            if (!physicalSourceOwner && !activeOwnerMask)
              return call.emitError("dynamic publication has no source owner"),
                     failure();
          }
          Value low = arith::SelectOp::create(
              transitionBuilder, call.getLoc(),
              arith::CmpIOp::create(transitionBuilder, call.getLoc(),
                                    arith::CmpIPredicate::ugt, start,
                                    constant(entry.low_bit)),
              start, constant(entry.low_bit));
          Value high = arith::SelectOp::create(
              transitionBuilder, call.getLoc(),
              arith::CmpIOp::create(transitionBuilder, call.getLoc(),
                                    arith::CmpIPredicate::ult, end,
                                    constant(entry.low_bit + entry.bit_width)),
              end, constant(entry.low_bit + entry.bit_width));
          Value overlaps =
              arith::CmpIOp::create(transitionBuilder, call.getLoc(),
                                    arith::CmpIPredicate::ult, low, high);
          Value shift = arith::SelectOp::create(
              transitionBuilder, call.getLoc(), overlaps,
              arith::SubIOp::create(transitionBuilder, call.getLoc(), low,
                                    start),
              constant(0));
          Value width = arith::SelectOp::create(
              transitionBuilder, call.getLoc(), overlaps,
              arith::SubIOp::create(transitionBuilder, call.getLoc(), high,
                                    low),
              constant(1));
          Value mask = arith::ShRUIOp::create(
              transitionBuilder, call.getLoc(), constant(UINT64_MAX),
              arith::SubIOp::create(transitionBuilder, call.getLoc(),
                                    constant(64), width));
          Value observed = changed;
          if (entry.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
            observed = posedge;
          else if (entry.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
            observed = negedge;
          else if (entry.edge == TALOS_RT_WAIT_EDGE_BOTH)
            observed = arith::OrIOp::create(transitionBuilder, call.getLoc(),
                                            posedge, negedge);
          Value triggered = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), overlaps,
              arith::CmpIOp::create(
                  transitionBuilder, call.getLoc(), arith::CmpIPredicate::ne,
                  arith::AndIOp::create(
                      transitionBuilder, call.getLoc(), mask,
                      arith::ShRUIOp::create(transitionBuilder, call.getLoc(),
                                             observed, shift)),
                  constant(0)));
          Value selected = arith::SelectOp::create(
              transitionBuilder, call.getLoc(), triggered,
              constant(uint64_t{1} << (entry.merged_bit % 64)), constant(0));
          bool entryHeld = held && !sourceBits.contains(entry.merged_bit);
          publishWake(transitionBuilder, call.getLoc(), entryHeld,
                      entry.merged_bit / 64, selected);
        }
        if (!hasRuntimeOwnedObserver)
          call.erase();
        continue;
      }
      struct MergedPublication {
        uint32_t bit;
        uint64_t changeMask = 0;
        uint64_t posedgeMask = 0;
        uint64_t negedgeMask = 0;
        bool toSource = false;
      };
      SmallVector<MergedPublication, 4> publications;
      uint64_t rangeEnd = *lowBit + *bitWidth;
      // A source event control is inactive while its controlled statement is
      // executing. Suppress only the publication back to the current compact
      // owner. Other owners watching the same range must still be activated.
      // The generated coordinator consumes this owner bit on the appropriate
      // side of execution, matching the source logical-process identity
      // without adding a runtime token lookup to the hot path.
      bool needsActiveSelfCheck = false;
      for (uint32_t fanoutIndex : fanoutIndicesOf(*staticState)) {
        const talos_rt_static_fanout_entry &entry = fanoutEntries[fanoutIndex];
        uint64_t overlapLow = std::max(*lowBit, entry.low_bit);
        uint64_t overlapHigh =
            std::min(rangeEnd, entry.low_bit + entry.bit_width);
        if (overlapLow >= overlapHigh)
          continue;
        // Two-state bodies also execute during bootstrap and checkpoint
        // ingress. Their publications must reach owners outside the periodic
        // clock closure, including reset and port-forwarding logic.
        if (fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
            entry.kernel >= clockKernels.size())
          continue;
        if ((entry.reserved & TALOS_RT_FANOUT_SUPPRESS_ACTIVE_SELF) != 0) {
          if (physicalSourceOwner) {
            if (*physicalSourceOwner ==
                std::pair{entry.actor_slot, entry.continuation})
              continue;
          } else if (!activeOwnerMask) {
            needsActiveSelfCheck = true;
            continue;
          } else if ((*activeOwnerMask)[entry.merged_bit]) {
            continue;
          }
        }
        uint64_t overlapMask = packedMask(overlapHigh - overlapLow)
                               << (overlapLow - *lowBit);
        auto publication = llvm::find_if(
            publications, [&](const MergedPublication &candidate) {
              return candidate.bit == entry.merged_bit;
            });
        if (publication == publications.end()) {
          publications.push_back({entry.merged_bit});
          publication = std::prev(publications.end());
        }
        publication->toSource |= targetsSource(
            entry.actor_slot, entry.continuation, entry.merged_bit);
        if (entry.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          publication->posedgeMask |= overlapMask;
        else if (entry.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          publication->negedgeMask |= overlapMask;
        else if (entry.edge == TALOS_RT_WAIT_EDGE_BOTH) {
          publication->posedgeMask |= overlapMask;
          publication->negedgeMask |= overlapMask;
        } else {
          publication->changeMask |= overlapMask;
        }
      }
      if (needsActiveSelfCheck)
        continue;
      if (!held && physicalSourceOwner && mixedRoutes.contains(*staticState)) {
        if (auto whole = wholePublications.lookup(call))
          ++projectedChunks[whole];
        else
          projectedSources.insert(call);
      }
      if (publications.empty()) {
        if (!hasRuntimeOwnedObserver)
          call.erase();
        continue;
      }
      Value widthMask = llvmConstant(transitionBuilder, call.getLoc(), i64,
                                     packedMask(*bitWidth));
      auto invert = [&](Value value) {
        return arith::XOrIOp::create(transitionBuilder, call.getLoc(), value,
                                     llvmConstant(transitionBuilder,
                                                  call.getLoc(), i64,
                                                  UINT64_MAX))
            .getResult();
      };
      bool needsPosedge = llvm::any_of(publications, [](const auto &entry) {
        return entry.posedgeMask != 0;
      });
      bool needsNegedge = llvm::any_of(publications, [](const auto &entry) {
        return entry.negedgeMask != 0;
      });
      Value posedge;
      Value negedge;
      if (needsPosedge || needsNegedge) {
        Value oldKnown = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                               invert(oldUnknown), widthMask);
        Value newKnown = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                               invert(newUnknown), widthMask);
        Value oldZero = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                              oldKnown, invert(oldValue));
        Value oldOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             oldKnown, oldValue);
        Value newZero = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                              newKnown, invert(newValue));
        Value newOne = arith::AndIOp::create(transitionBuilder, call.getLoc(),
                                             newKnown, newValue);
        if (needsPosedge) {
          Value fromZero = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), oldZero, invert(newZero));
          posedge = arith::AndIOp::create(
              transitionBuilder, call.getLoc(),
              arith::OrIOp::create(transitionBuilder, call.getLoc(), fromZero,
                                   arith::AndIOp::create(transitionBuilder,
                                                         call.getLoc(),
                                                         oldUnknown, newOne)),
              widthMask);
        }
        if (needsNegedge) {
          Value fromOne = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), oldOne, invert(newOne));
          negedge = arith::AndIOp::create(
              transitionBuilder, call.getLoc(),
              arith::OrIOp::create(transitionBuilder, call.getLoc(), fromOne,
                                   arith::AndIOp::create(transitionBuilder,
                                                         call.getLoc(),
                                                         oldUnknown, newZero)),
              widthMask);
        }
      }
      for (const MergedPublication &publication : publications) {
        Value observed = llvmConstant(transitionBuilder, call.getLoc(), i64, 0);
        auto addObserved = [&](Value edges, uint64_t mask) {
          if (mask == 0)
            return;
          Value masked = arith::AndIOp::create(
              transitionBuilder, call.getLoc(), edges,
              llvmConstant(transitionBuilder, call.getLoc(), i64, mask));
          observed = arith::OrIOp::create(transitionBuilder, call.getLoc(),
                                          observed, masked);
        };
        addObserved(changed, publication.changeMask);
        addObserved(posedge, publication.posedgeMask);
        addObserved(negedge, publication.negedgeMask);
        Value triggered = arith::CmpIOp::create(
            transitionBuilder, call.getLoc(), arith::CmpIPredicate::ne,
            observed, llvmConstant(transitionBuilder, call.getLoc(), i64, 0));
        bool publicationHeld = held && !publication.toSource;
        Value publicationBit =
            llvmConstant(transitionBuilder, call.getLoc(), i64,
                         uint64_t{1} << (publication.bit % 64));
        Value selected = arith::SelectOp::create(
            transitionBuilder, call.getLoc(), triggered, publicationBit,
            llvmConstant(transitionBuilder, call.getLoc(), i64, 0));
        publishWake(transitionBuilder, call.getLoc(), publicationHeld,
                    publication.bit / 64, selected);
      }
      if (!hasRuntimeOwnedObserver)
        call.erase();
    }
    if (!heldWords.empty()) {
      SmallVector<int32_t> words(heldWords.begin(), heldWords.end());
      llvm::sort(words);
      ::talos::schedule::set<::talos::schedule::Field::EvalNbaHeldWords>(
          module.lookupSymbol<LLVM::GlobalOp>(evalNBAHeldWakesName),
          DenseI32ArrayAttr::get(context, words));
    }

    // LRM 4.6(a), 9.4.2: retain runtime waiter delivery at the exact source
    // store, but resolve its inactive source process from the generated plan.
    // This publishes an event without executing the actor at a checkpoint.
    for (auto [call, actorSlot] : ownedPublications) {
      OpBuilder publication(call);
      SmallVector<Value> arguments{
          call.getExecutionContext(),
          llvmConstant(publication, call.getLoc(), i32, actorSlot),
          llvmConstant(publication, call.getLoc(), i32, call.getStaticState()),
          call.getOffset(),
          llvmConstant(publication, call.getLoc(), i64, call.getWidth()),
          call.getOldValue(),
          call.getOldUnknown(),
          call.getNewValue(),
          call.getNewUnknown()};
      auto owned = LLVM::CallOp::create(
          publication, call.getLoc(), TypeRange{},
          SymbolRefAttr::get(
              context,
              projectedSources.contains(call)
                  ? getNativeRuntimeSymbol(
                        NativeRuntimeEntry::SchedulerStaticTransitionProjected)
                  : getNativeRuntimeSymbol(
                        NativeRuntimeEntry::SchedulerStaticTransitionOwned)),
          arguments);
      if (auto routed = ::talos::schedule::get<
              ::talos::schedule::Field::EvalRuntimeRoutedPublication>(call))
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalRuntimeRoutedPublication>(owned,
                                                                    routed);
      call.erase();
    }

    for (auto [op, actor] : wholeOwners)
      lowerNativeHandleTransition(
          op,
          wholeChunks.lookup(op) &&
                  projectedChunks.lookup(op) == wholeChunks.lookup(op)
              ? NativeRuntimeEntry::SchedulerWideTransitionProjected
              : NativeRuntimeEntry::SchedulerWideTransitionOwned,
          actor);
    // Every handle-addressed transition of a generated body is read above.
    // The ones left are runtime calls to the rest of the plan, e.g. a ranked
    // group's closed-body test.
    lowerRankedHandleTransitions(module, stateLayout);

    if (native::has<native::DebugTiming>(module))
      llvm::errs() << "talos projected static publications: scalar="
                   << projectedSources.size()
                   << " wide=" << projectedChunks.size() << '\n';

    // Dynamic writes into a fixed packed root use a generated one-entry NBA
    // latch. This is the common register-file shape: the clock body records
    // offset/value locally and the generated NBA epilogue publishes it after
    // the activation returns, without constructing a runtime NBA object.
    SmallVector<std::pair<schedule::NativeNBAStageOp, bool>> runtimeEscapes;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (!isGeneratedEvalBody(function, selectedRawBodies))
            return;
          bool twoState = ::talos::schedule::has<
              ::talos::schedule::Field::EvalSelectedTwoState>(function);
          function.walk([&](schedule::NativeNBAStageOp stage) {
            runtimeEscapes.push_back({stage, twoState});
          });
        });
    for (auto [nbaStage, twoState] : runtimeEscapes) {
      Operation *handleOffsetToErase = nullptr;
      Operation *handleSelectToErase = nullptr;
      {
        uint64_t site = nbaStage.getSite();
        uint64_t width = nbaStage.getWidth();
        auto root = staticNBAPlan.siteRoots.find(site);
        Value handle = nbaStage.getHandle();
        // The proof admits a fixed handle, or an offset of the root under at
        // most one validity guard.
        std::optional<NativeHandleGuard> destinationGuard =
            matchNativeHandleGuard(handle);
        std::optional<NativeHandleOffset> destinationOffset =
            matchNativeHandleOffset(destinationGuard ? destinationGuard->handle
                                                     : handle);
        Value dynamicValid =
            destinationGuard ? destinationGuard->valid : Value{};
        auto proof = dynamicNBAProofs.find(nbaStage.getOperation());
        // Planning proved every stage of the generated eval closure eligible,
        // or kept the runtime fallback and generated no eval body. A stage
        // without an eligible proof here is a planning bug: fail closed.
        if (proof == dynamicNBAProofs.end() || !proof->second.eligible) {
          const DynamicEvalNBAProof emptyProof;
          const DynamicEvalNBAProof &details =
              proof == dynamicNBAProofs.end() ? emptyProof : proof->second;
          auto diagnostic = nbaStage.emitError(
              "runtime-free eval cannot lower dynamic NBA site");
          diagnostic
              << " (site=" << site << ", width=" << width << ", root="
              << (root != staticNBAPlan.siteRoots.end()
                      ? static_cast<uint64_t>(root->second)
                      : UINT64_MAX)
              << ", accumulator="
              << (root != staticNBAPlan.siteRoots.end() &&
                  root->second < staticNBAPlan.generatedAccumulators.size() &&
                  !staticNBAPlan.generatedAccumulators[root->second].empty())
              << ", handle-offset=" << destinationOffset.has_value()
              << ", root-width="
              << (root != staticNBAPlan.siteRoots.end() &&
                          root->second < staticNBAPlan.roots.size()
                      ? staticNBAPlan.roots[root->second].bit_width
                      : 0)
              << ", commit-region=" << details.commitRegion
              << ", periodic-entry="
              << static_cast<bool>(details.periodicRecord)
              << ", exclusive-periodic-ingress="
              << details.exclusivePeriodicIngress
              << ", periodic-ingress-count=" << details.periodicIngressCount
              << ", non-periodic-ingress-count="
              << details.nonPeriodicIngressCount
              << ", periodic-ingress-transition-conflicts="
              << details.periodicIngressTransitionConflicts
              << ", unique-semantic-root-site="
              << details.uniqueSemanticRootSite
              << ", root-site-count=" << details.rootSiteCount
              << ", semantic-root-site-count=" << details.semanticRootSiteCount
              << ", first-root-site=" << details.firstRootSite
              << ", last-root-site=" << details.lastRootSite
              << ", site-once=" << details.siteExecutesAtMostOnce << ")";
          return failure();
        }
        bool orderedWide = orderedNBARoots.contains(root->second);
        bool wideSlots =
            proof->second.periodicWideLatch || proof->second.coalescedWholeRoot;
        uint64_t slotSourceSite = proof->second.coalescedWholeRoot
                                      ? proof->second.firstRootSite
                                      : site;
        handleSelectToErase = destinationGuard ? destinationGuard->op : nullptr;
        handleOffsetToErase =
            destinationOffset ? destinationOffset->op : nullptr;
        OpBuilder nbaBuilder(nbaStage);
        Value dynamicBit =
            destinationOffset
                ? destinationOffset->amount
                : llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 0);
        // Load record chunk `index` (bits [64 * index, 64 * index + 64)) of
        // the staged payload. A payload of at most 64 bits is one chunk.
        auto loadChunk = [&, &nbaStage = nbaStage](Value payload,
                                                   uint64_t index) -> Value {
          uint64_t chunkWidth = std::min<uint64_t>(64, width - index * 64);
          Value address = index == 0
                              ? payload
                              : byteGEP(nbaBuilder, nbaStage.getLoc(), payload,
                                        index * sizeof(uint64_t));
          // The payload is one store of the staged value: a payload of at
          // most 64 bits loads as the stored type, and a chunk of a wider one
          // is a slice of its bytes.
          if (width > 64)
            return loadByteSlice(nbaBuilder, nbaStage.getLoc(), address,
                                 chunkWidth);
          Value chunk = LLVM::LoadOp::create(
              nbaBuilder, nbaStage.getLoc(),
              IntegerType::get(context, chunkWidth), address, 1);
          return chunkWidth == 64
                     ? chunk
                     : LLVM::ZExtOp::create(nbaBuilder, nbaStage.getLoc(), i64,
                                            chunk)
                           .getResult();
        };
        // A locally promoted executor can still contain four-state literals
        // or values unrelated to its promoted inputs. The NBA ABI, not the
        // enclosing function's domain, determines whether this value carries
        // an unknown plane. ImmediateNBAConversion omits the stage's unknown
        // operand only for a genuinely two-state value.
        bool stagedHasUnknown = static_cast<bool>(nbaStage.getUnknown());
        auto loadUnknownChunk = [&, &nbaStage =
                                        nbaStage](uint64_t index) -> Value {
          return stagedHasUnknown
                     ? loadChunk(nbaStage.getUnknown(), index)
                     : llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 0);
        };
        // Wide payloads use consecutive fixed slots when the activation
        // count and independent-write proofs hold, otherwise ordered records.
        Value staged64, stagedUnknown64;
        if (width <= 64) {
          staged64 = loadChunk(nbaStage.getValue(), 0);
          stagedUnknown64 = loadUnknownChunk(0);
        }

        // Keep the source value and destination offset from this execution.
        // The ordered wide path records every activation; a one-entry latch
        // would lose intermediate updates from overlapping or repeated sites,
        // contrary to IEEE 1800-2023 4.6 and 10.4.2.
        uint64_t rootWidth = staticNBAPlan.roots[root->second].bit_width;
        Value encodedBase =
            destinationOffset ? destinationOffset->handle : handle;
        uint64_t expectedPrefix =
            TALOS_RT_STABLE_HANDLE_STATIC_TAG |
            (uint64_t{staticNBAPlan.roots[root->second].static_state} << 32);
        Value basePrefix = arith::AndIOp::create(
            nbaBuilder, nbaStage.getLoc(), encodedBase,
            llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                         UINT64_C(0xffffffff00000000)));
        Value baseValid = arith::CmpIOp::create(
            nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::eq, basePrefix,
            llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, expectedPrefix));
        Value baseOffset = LLVM::SExtOp::create(
            nbaBuilder, nbaStage.getLoc(), i64,
            LLVM::TruncOp::create(nbaBuilder, nbaStage.getLoc(), i32,
                                  encodedBase));
        // Compare the dynamic amount against base-adjusted bounds instead of
        // first adding it to the signed 32-bit base.  Thus even an extreme
        // representable source index cannot overflow before being rejected.
        Value lower = arith::SubIOp::create(
            nbaBuilder, nbaStage.getLoc(),
            llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                         -static_cast<int64_t>(width)),
            baseOffset);
        Value upper = arith::SubIOp::create(
            nbaBuilder, nbaStage.getLoc(),
            llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, rootWidth),
            baseOffset);
        Value aboveLower =
            arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                  arith::CmpIPredicate::sgt, dynamicBit, lower);
        Value overlaps = arith::AndIOp::create(
            nbaBuilder, nbaStage.getLoc(), aboveLower,
            arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                  arith::CmpIPredicate::slt, dynamicBit,
                                  upper));
        overlaps = arith::AndIOp::create(nbaBuilder, nbaStage.getLoc(),
                                         baseValid, overlaps);
        if (dynamicValid)
          overlaps = arith::AndIOp::create(nbaBuilder, nbaStage.getLoc(),
                                           dynamicValid, overlaps);
        Value zero64 = llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 0);
        Value safeDynamic = arith::SelectOp::create(
            nbaBuilder, nbaStage.getLoc(), overlaps, dynamicBit,
            arith::SubIOp::create(nbaBuilder, nbaStage.getLoc(), zero64,
                                  baseOffset));
        Value requestedStart = arith::AddIOp::create(
            nbaBuilder, nbaStage.getLoc(), safeDynamic, baseOffset);
        // Compare the entire captured RHS (both planes) before staging its
        // first chunk. In the shared calendar even a one-word ordered record
        // marks its root dirty, so an equal second write still restores the
        // value after an earlier pulse (1800-2023 4.6(b), 9.4.2, 10.4.2).
        auto fixedTarget = staticNBAPlan.siteFixedOffsets.find(site);
        bool readHold = holdsInFIFO(root->second);
        bool ownPending = tracksPending(root->second);
        bool inertCandidate =
            (readHold || width > 64 || sharedCalendar) &&
            (ownPending || !startupRoots.contains(root->second)) &&
            fixedTarget != staticNBAPlan.siteFixedOffsets.end() &&
            (readHold || staticNBAPlan.canDiscardUnchanged(
                             root->second, site, fixedTarget->second, width)) &&
            fixedTarget->second <= rootWidth &&
            width <= rootWidth - fixedTarget->second;
        SmallVector<Value> orderedChunkDifferences;
        Value pendingBeforeCapture;
        if (inertCandidate) {
          Value difference = zero64;
          uint64_t offset = staticNBAPlan.generatedOffsets[root->second] +
                            fixedTarget->second;
          for (uint64_t chunk = 0; chunk < (width + 63) / 64; ++chunk) {
            unsigned bits = std::min<uint64_t>(64, width - chunk * 64);
            Value valueChunk = loadChunk(nbaStage.getValue(), chunk);
            Value delta = buildNativeNBAChange(
                nbaBuilder, nbaStage.getLoc(), offset + chunk * 64, bits,
                valueChunk, loadUnknownChunk(chunk), readHold);
            difference = arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                              difference, delta);
            if ((!changeBanks[root->second].empty() &&
                 staticNBAPlan.unchangedSafeRoots[root->second]) ||
                (orderedWide && width > 64 &&
                 !atomicOrderedWidth(root->second, width) &&
                 (sharedCalendar || ownPending)))
              orderedChunkDifferences.push_back(delta);
          }
          Value dirty = loadNBAIndex(
              nbaBuilder, nbaStage.getLoc(), schedule::NBAIndex::DirtyRoots,
              root->second / 64, root->second, /*canonicalCapture=*/true);
          Value pending = arith::AndIOp::create(
              nbaBuilder, nbaStage.getLoc(), dirty,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           uint64_t{1} << (root->second % 64)));
          if (ownPending) {
            // 4.6(b), 10.4.2: an earlier capture for this root can still
            // produce a pulse. A different FIFO root cannot change its bits.
            // Nor can the generated records of another root; the runtime
            // reports its own pending writes.
            auto loc = nbaStage.getLoc();
            Value word = LLVM::LoadOp::create(
                nbaBuilder, loc, i64, fifoWord(nbaBuilder, loc, root->second),
                8);
            Value mask = llvmConstant(nbaBuilder, loc, i64,
                                      uint64_t{1} << (root->second % 64));
            Value fifo = arith::AndIOp::create(nbaBuilder, loc, word, mask);
            pending = arith::OrIOp::create(nbaBuilder, loc, pending, fifo);
            // Ask the runtime only when its answer can matter: nothing of
            // this root is pending here, and the capture leaves its value
            // unchanged or records only its changed lanes. Otherwise the
            // capture is recorded whole anyway.
            Value ask = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::eq, pending, zero64);
            if (orderedChunkDifferences.empty())
              ask = arith::AndIOp::create(
                  nbaBuilder, loc, ask,
                  arith::CmpIOp::create(nbaBuilder, loc,
                                        arith::CmpIPredicate::eq, difference,
                                        zero64));
            Block *before = nbaStage->getBlock();
            Block *join = before->splitBlock(nbaStage->getIterator());
            join->addArgument(i64, loc);
            auto *query = new Block;
            before->getParent()->getBlocks().insert(Region::iterator(join),
                                                    query);
            nbaBuilder.setInsertionPointToEnd(before);
            cf::CondBranchOp::create(nbaBuilder, loc, ask, query, ValueRange{},
                                     join, ValueRange{zero64});
            nbaBuilder.setInsertionPointToStart(query);
            Value runtimePending =
                LLVM::CallOp::create(
                    nbaBuilder, loc, TypeRange{i32},
                    getNativeRuntimeSymbol(
                        NativeRuntimeEntry::EvalNbaRuntimePending),
                    ValueRange{
                        nbaStage.getRuntimeContext(),
                        llvmConstant(
                            nbaBuilder, loc, i32,
                            staticNBAPlan.roots[root->second].static_state)})
                    .getResult();
            cf::BranchOp::create(
                nbaBuilder, loc, join,
                ValueRange{
                    arith::ExtUIOp::create(nbaBuilder, loc, i64,
                                           runtimePending)});
            nbaBuilder.setInsertionPoint(nbaStage);
            pending = arith::OrIOp::create(nbaBuilder, loc, pending,
                                           join->getArgument(0));
          } else if (orderedWide && !sharedCalendar) {
            // A root without its own bit: any queued record may be one of
            // its own.
            pending = arith::OrIOp::create(
                nbaBuilder, nbaStage.getLoc(), pending,
                arith::ExtUIOp::create(
                    nbaBuilder, nbaStage.getLoc(), i64,
                    evalNBAQueueSize(nbaBuilder, nbaStage.getLoc())));
          }
          if (!orderedWide && proof->second.coalescedWholeRoot) {
            // Unlike a once-per-barrier slot, this slot may already contain a
            // different value. An equal-to-current capture must overwrite it.
            // All chunks of a whole-root capture have the same pending state.
            uint64_t firstSite = evalNBAChunkSite(slotSourceSite, 0);
            std::string validName =
                (Twine("__talos_eval_nba_valid_") + Twine(firstSite)).str();
            Value valid = LLVM::LoadOp::create(
                nbaBuilder, nbaStage.getLoc(), i32,
                LLVM::AddressOfOp::create(nbaBuilder, nbaStage.getLoc(),
                                          pointer, validName),
                4);
            pending = arith::OrIOp::create(
                nbaBuilder, nbaStage.getLoc(), pending,
                arith::ExtUIOp::create(nbaBuilder, nbaStage.getLoc(), i64,
                                       valid));
          }
          pendingBeforeCapture = pending;
          Value needed = arith::CmpIOp::create(
              nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::ne,
              arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(), difference,
                                   pending),
              zero64);
          overlaps = arith::AndIOp::create(nbaBuilder, nbaStage.getLoc(),
                                           overlaps, needed);
        }
        auto registerOrderedRecord = [&](uint64_t key, uint64_t bits,
                                         uint64_t atomicWidth) {
          if (!dynamicNBAIndices.try_emplace(key, dynamicEvalNBAs.size())
                   .second)
            return;
          DynamicEvalNBA entry{root->second, key, bits};
          entry.queued = true;
          entry.atomicWidth = atomicWidth;
          entry.offsetName = "offset";
          entry.valueName = "value";
          entry.unknownName = "unknown";
          dynamicEvalNBAs.push_back(std::move(entry));
        };
        if (!changeBanks[root->second].empty()) {
          emitWholeNBACapture(nbaBuilder, nbaStage, changeBanks[root->second],
                              root->second, width, overlaps,
                              nbaStage.getValue(), nbaStage.getUnknown(),
                              orderedChunkDifferences, twoStateBanks);
        } else if (orderedWide && width <= 64 &&
                   native::has<native::ReadableEvalState>(module)) {
          // Keep the scalar capture as one operation in every specialized
          // executor. Its FIFO record has exactly the same layout and replay
          // site as a record appended by a source frame (4.6(b), 10.4.2).
          registerOrderedRecord(site, width, 0);
          Location loc = nbaStage.getLoc();
          Block *before = nbaStage->getBlock();
          Block *continuation = before->splitBlock(nbaStage->getIterator());
          auto *capture = new Block;
          before->getParent()->getBlocks().insert(
              Region::iterator(continuation), capture);
          nbaBuilder.setInsertionPointToEnd(before);
          cf::CondBranchOp::create(nbaBuilder, loc, overlaps, capture,
                                   continuation);
          nbaBuilder.setInsertionPointToStart(capture);
          Value queued =
              LLVM::CallOp::create(
                  nbaBuilder, loc, TypeRange{i32},
                  getNativeRuntimeSymbol(
                      NativeRuntimeEntry::EvalNbaCaptureWord),
                  ValueRange{nbaStage.getRuntimeContext(),
                             LLVM::AddressOfOp::create(nbaBuilder, loc, pointer,
                                                       evalNBAQueueName),
                             llvmConstant(nbaBuilder, loc, i64, site),
                             requestedStart, staged64, stagedUnknown64})
                  .getResult();
          if (sharedCalendar || ownPending) {
            auto *mark = new Block;
            before->getParent()->getBlocks().insert(
                Region::iterator(continuation), mark);
            Value ok = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::eq, queued,
                llvmConstant(nbaBuilder, loc, i32, TALOS_RT_OK));
            cf::CondBranchOp::create(nbaBuilder, loc, ok, mark, continuation);
            nbaBuilder.setInsertionPointToStart(mark);
            if (sharedCalendar) {
              // The canonical capture and its proof use the same typed indices.
              markPendingNBARoot(nbaBuilder, loc, root->second);
            } else {
              Value at = fifoWord(nbaBuilder, loc, root->second);
              Value prior = LLVM::LoadOp::create(nbaBuilder, loc, i64, at, 8);
              Value mask = llvmConstant(nbaBuilder, loc, i64,
                                        uint64_t{1} << (root->second % 64));
              LLVM::StoreOp::create(
                  nbaBuilder, loc,
                  arith::OrIOp::create(nbaBuilder, loc, prior, mask), at, 8);
            }
          }
          cf::BranchOp::create(nbaBuilder, loc, continuation);
        } else if (orderedWide) {
          uint64_t chunks = (width + 63) / 64;
          auto chunkSite = [&](uint64_t index) {
            return chunks == 1 ? site : evalNBAChunkSite(site, index);
          };
          uint64_t atomicWidth = atomicOrderedWidth(root->second, width);
          bool packed = atomicWidth != 0;
          uint64_t fullRecords =
              packed ? runtime::packedWideNBARecords(chunks) : chunks;
          // Runtime initializers and cold actors can append legacy chunks
          // to the same FIFO. Each layout has its own first-record key.
          for (uint64_t index = 0; index != chunks; ++index)
            registerOrderedRecord(chunkSite(index),
                                  std::min<uint64_t>(64, width - index * 64),
                                  atomicWidth);
          if (packed)
            registerOrderedRecord(runtime::packedWideNBATag | site, width,
                                  atomicWidth);
          // Preserve each activation, including repeated writes to one lane.
          // The hot path is only direct record stores. Storage growth is cold
          // and cannot execute actors or re-enter the scheduler.
          Block *before = nbaStage->getBlock();
          Block *continuation = before->splitBlock(nbaStage->getIterator());
          Region *region = before->getParent();
          auto block = [&]() {
            auto *result = new Block;
            region->getBlocks().insert(Region::iterator(continuation), result);
            return result;
          };
          // Capture one assignment as an ordered group. The earlier root
          // membership decides every sparse lane before this group changes
          // it. Reserve enough space before writing its first record, then
          // publish the new tail and dirty bit once (1800-2023 4.6(b),
          // 4.9.4, 10.4.2). An equal later assignment can still restore
          // lanes overwritten by earlier records of this same root.
          Location loc = nbaStage.getLoc();
          Block *check = block(), *grow = block(), *stage = block();
          Block *failed = block();
          nbaBuilder.setInsertionPointToEnd(before);
          cf::CondBranchOp::create(nbaBuilder, loc, overlaps, check,
                                   ValueRange{}, continuation, ValueRange{});
          nbaBuilder.setInsertionPointToStart(check);
          Value size = evalNBAQueueSize(nbaBuilder, loc);
          Value capacity = LLVM::LoadOp::create(
              nbaBuilder, loc, i32, evalNBAQueueField(nbaBuilder, loc, 2), 4);
          SmallVector<Value> selected;
          for (Value difference : orderedChunkDifferences)
            selected.push_back(arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::ne,
                arith::OrIOp::create(nbaBuilder, loc, difference,
                                     pendingBeforeCapture),
                zero64));
          Value full;
          if (chunks == 1) {
            full = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::uge, size, capacity);
          } else {
            Value required = arith::AddIOp::create(
                nbaBuilder, loc,
                arith::ExtUIOp::create(nbaBuilder, loc, i64, size),
                llvmConstant(nbaBuilder, loc, i64, fullRecords));
            full = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::ugt, required,
                arith::ExtUIOp::create(nbaBuilder, loc, i64, capacity));
          }
          cf::CondBranchOp::create(nbaBuilder, loc, full, grow, ValueRange{},
                                   stage, ValueRange{});
          nbaBuilder.setInsertionPointToStart(grow);
          SmallVector<Value> growArgs{
              nbaStage.getRuntimeContext(),
              LLVM::AddressOfOp::create(nbaBuilder, loc, pointer,
                                        evalNBAQueueName)};
          StringRef growName =
              getNativeRuntimeSymbol(NativeRuntimeEntry::EvalNbaReserve);
          if (fullRecords > 1) {
            // A sparse capture need not allocate its worst-case size; in
            // particular one live lane can fit at the capacity limit.
            Value count = llvmConstant(nbaBuilder, loc, i32,
                                       selected.empty() ? fullRecords : 0);
            for (Value lane : selected)
              count = arith::AddIOp::create(
                  nbaBuilder, loc, count,
                  arith::ExtUIOp::create(nbaBuilder, loc, i32, lane));
            growArgs.push_back(count);
            growName = getNativeRuntimeSymbol(
                NativeRuntimeEntry::EvalNbaReserveRecords);
          }
          Value status = LLVM::CallOp::create(nbaBuilder, loc, TypeRange{i32},
                                              growName, growArgs)
                             .getResult();
          Value ok = arith::CmpIOp::create(
              nbaBuilder, loc, arith::CmpIPredicate::eq, status,
              llvmConstant(nbaBuilder, loc, i32, TALOS_RT_OK));
          cf::CondBranchOp::create(nbaBuilder, loc, ok, stage, ValueRange{},
                                   failed, ValueRange{});
          nbaBuilder.setInsertionPointToStart(failed);
          LLVM::StoreOp::create(nbaBuilder, loc, status,
                                evalNBAQueueField(nbaBuilder, loc, 3), 4);
          // The queue descriptor is only a cleanup owner. Report allocation
          // failure through the scheduler so a truncated activation cannot
          // appear to complete successfully.
          LLVM::CallOp::create(
              nbaBuilder, loc, TypeRange{},
              getNativeRuntimeCallee(context,
                                     NativeRuntimeEntry::SchedulerFail),
              ValueRange{nbaStage.getRuntimeContext(), status});
          cf::BranchOp::create(nbaBuilder, loc, continuation);
          nbaBuilder.setInsertionPointToStart(stage);
          Value data = LLVM::LoadOp::create(
              nbaBuilder, loc, pointer, evalNBAQueueField(nbaBuilder, loc, 0));
          auto recordType = LLVM::LLVMArrayType::get(i64, 4);
          Value cursor = size;
          if (packed) {
            Value first = LLVM::GEPOp::create(
                nbaBuilder, loc, pointer, recordType, data,
                ValueRange{arith::ExtUIOp::create(nbaBuilder, loc, i64, size)});
            auto field = [&](uint64_t word, Value value) {
              LLVM::StoreOp::create(nbaBuilder, loc, value,
                                    byteGEP(nbaBuilder, loc, first, word * 8),
                                    8);
            };
            field(0, llvmConstant(nbaBuilder, loc, i64,
                                  runtime::packedWideNBATag | site));
            field(1, requestedStart);
            for (uint64_t lane = 0; lane != chunks; ++lane) {
              field(2 + lane, loadChunk(nbaStage.getValue(), lane));
              field(2 + chunks + lane, loadUnknownChunk(lane));
            }
          } else {
            for (uint64_t lane = 0; lane < chunks; ++lane) {
              Block *next = nullptr;
              Value recordIndex;
              if (!selected.empty()) {
                Block *store = block();
                next = block();
                next->addArgument(i32, loc);
                cf::CondBranchOp::create(nbaBuilder, loc, selected[lane], store,
                                         ValueRange{}, next,
                                         ValueRange{cursor});
                nbaBuilder.setInsertionPointToStart(store);
                recordIndex =
                    arith::ExtUIOp::create(nbaBuilder, loc, i64, cursor);
              } else {
                recordIndex = arith::AddIOp::create(
                    nbaBuilder, loc,
                    arith::ExtUIOp::create(nbaBuilder, loc, i64, size),
                    llvmConstant(nbaBuilder, loc, i64, lane));
              }
              Value record =
                  LLVM::GEPOp::create(nbaBuilder, loc, pointer, recordType,
                                      data, ValueRange{recordIndex});
              Value value =
                  chunks == 1 ? staged64 : loadChunk(nbaStage.getValue(), lane);
              Value unknown =
                  chunks == 1 ? stagedUnknown64 : loadUnknownChunk(lane);
              Value start = arith::AddIOp::create(
                  nbaBuilder, loc, requestedStart,
                  llvmConstant(nbaBuilder, loc, i64, lane * 64));
              for (auto [field, operand] : llvm::enumerate(SmallVector<Value>{
                       llvmConstant(nbaBuilder, loc, i64, chunkSite(lane)),
                       start, value, unknown}))
                LLVM::StoreOp::create(
                    nbaBuilder, loc, operand,
                    byteGEP(nbaBuilder, loc, record, field * 8), 8);
              if (next) {
                Value incremented = arith::AddIOp::create(
                    nbaBuilder, loc, cursor,
                    llvmConstant(nbaBuilder, loc, i32, 1));
                cf::BranchOp::create(nbaBuilder, loc, next,
                                     ValueRange{incremented});
                nbaBuilder.setInsertionPointToStart(next);
                cursor = next->getArgument(0);
              }
            }
          }
          if (selected.empty())
            cursor = arith::AddIOp::create(
                nbaBuilder, loc, size,
                llvmConstant(nbaBuilder, loc, i32, fullRecords));
          LLVM::StoreOp::create(nbaBuilder, loc, cursor,
                                evalNBAQueueField(nbaBuilder, loc, 1), 4);
          // The common calendar drains all pending roots in NBA (4.4.2.4).
          if (sharedCalendar)
            markPendingNBARoot(nbaBuilder, loc, root->second);
          else if (ownPending) {
            Value at = fifoWord(nbaBuilder, loc, root->second);
            Value prior = LLVM::LoadOp::create(nbaBuilder, loc, i64, at, 8);
            Value mask = llvmConstant(nbaBuilder, loc, i64,
                                      uint64_t{1} << (root->second % 64));
            LLVM::StoreOp::create(
                nbaBuilder, loc,
                arith::OrIOp::create(nbaBuilder, loc, prior, mask), at, 8);
          }
          cf::BranchOp::create(nbaBuilder, loc, continuation);
        } else if (wideSlots) {
          Block *inertContinuation = nullptr;
          if (inertCandidate) {
            Block *before = nbaStage->getBlock();
            inertContinuation = before->splitBlock(nbaStage->getIterator());
            auto *stage = new Block;
            before->getParent()->getBlocks().insert(
                Region::iterator(inertContinuation), stage);
            nbaBuilder.setInsertionPointToEnd(before);
            cf::CondBranchOp::create(nbaBuilder, nbaStage.getLoc(), overlaps,
                                     stage, ValueRange{}, inertContinuation,
                                     ValueRange{});
            nbaBuilder.setInsertionPointToStart(stage);
          }
          uint64_t chunks = (width + 63) / 64;
          bool runtimeCalendar = ::talos::schedule::has<
              ::talos::schedule::Field::EvalRuntimeCalendar>(module);
          Value validBit = LLVM::ZExtOp::create(nbaBuilder, nbaStage.getLoc(),
                                                i32, overlaps);
          for (uint64_t index = 0; index != chunks; ++index) {
            uint64_t slotSite = chunks == 1
                                    ? slotSourceSite
                                    : evalNBAChunkSite(slotSourceSite, index);
            auto [position, insert] =
                dynamicNBAIndices.try_emplace(slotSite, dynamicEvalNBAs.size());
            if (insert) {
              DynamicEvalNBA entry{root->second, slotSite,
                                   std::min<uint64_t>(64, width - index * 64)};
              // The fixed target of every staging into this slot. A
              // coalesced whole-root slot is shared by the root's sites, each
              // proven to write the whole root from offset 0.
              if (proof->second.coalescedWholeRoot)
                entry.constantOffset = index * 64;
              else if (auto target = staticNBAPlan.siteFixedOffsets.find(site);
                       target != staticNBAPlan.siteFixedOffsets.end())
                entry.constantOffset = target->second + index * 64;
              entry.offsetName =
                  (Twine("__talos_eval_nba_offset_") + Twine(slotSite)).str();
              entry.valueName =
                  (Twine("__talos_eval_nba_value_") + Twine(slotSite)).str();
              entry.unknownName =
                  (Twine("__talos_eval_nba_unknown_") + Twine(slotSite)).str();
              entry.validName =
                  (Twine("__talos_eval_nba_valid_") + Twine(slotSite)).str();
              // Each field's global names its slot and field, so later
              // passes do not recover them from the global's name.
              auto makeZero = [&, &nbaStage = nbaStage](
                                  StringRef name, Type type, unsigned alignment,
                                  schedule::NBASlotField field) {
                OpBuilder globalBuilder =
                    OpBuilder::atBlockBegin(module.getBody());
                auto global = LLVM::GlobalOp::create(
                    globalBuilder, nbaStage.getLoc(), type, false,
                    LLVM::Linkage::Internal, name, Attribute{}, alignment);
                schedule::set<schedule::Field::NbaSlot>(
                    global,
                    schedule::NBASlotAttr::get(context, slotSite, field));
                Block *initializer = new Block;
                global.getInitializerRegion().push_back(initializer);
                OpBuilder initBuilder = OpBuilder::atBlockBegin(initializer);
                LLVM::ReturnOp::create(
                    initBuilder, nbaStage.getLoc(),
                    LLVM::ZeroOp::create(initBuilder, nbaStage.getLoc(), type));
              };
              makeZero(entry.offsetName, i64, 8,
                       schedule::NBASlotField::Offset);
              makeZero(entry.valueName, i64, 8, schedule::NBASlotField::Value);
              makeZero(entry.unknownName, i64, 8,
                       schedule::NBASlotField::Unknown);
              makeZero(entry.validName, i32, 4, schedule::NBASlotField::Valid);
              makeZero(entry.validName + ".transition",
                       LLVM::LLVMArrayType::get(
                           i64, native::get<native::TwoState>(module) ? 2 : 4),
                       8, schedule::NBASlotField::Transition);
              dynamicEvalNBAs.push_back(std::move(entry));
            }
            const auto *existing = &dynamicEvalNBAs[position->second];
            auto storeGlobal = [&, &nbaStage = nbaStage](StringRef name,
                                                         Value value,
                                                         unsigned alignment) {
              LLVM::StoreOp::create(nbaBuilder, nbaStage.getLoc(), value,
                                    LLVM::AddressOfOp::create(nbaBuilder,
                                                              nbaStage.getLoc(),
                                                              pointer, name),
                                    alignment);
            };
            Value chunkStart =
                index == 0 ? requestedStart
                           : arith::AddIOp::create(
                                 nbaBuilder, nbaStage.getLoc(), requestedStart,
                                 llvmConstant(nbaBuilder, nbaStage.getLoc(),
                                              i64, index * 64))
                                 .getResult();
            storeGlobal(existing->offsetName, chunkStart, 8);
            storeGlobal(existing->valueName,
                        chunks == 1 ? staged64
                                    : loadChunk(nbaStage.getValue(), index),
                        8);
            storeGlobal(existing->unknownName,
                        chunks == 1 ? stagedUnknown64 : loadUnknownChunk(index),
                        8);
            storeGlobal(existing->validName, validBit, 4);
          }
          if (!runtimeCalendar) {
            // The coordinator asks whether any slot is valid with one load
            // (evalDynamicNBAPendingName, created with the coordinator plan).
            // A later store of a clear valid word leaves the summary set;
            // that only costs an empty commit.
            Value summary =
                LLVM::AddressOfOp::create(nbaBuilder, nbaStage.getLoc(),
                                          pointer, evalDynamicNBAPendingName);
            Value prior = LLVM::LoadOp::create(nbaBuilder, nbaStage.getLoc(),
                                               i32, summary, 4);
            LLVM::StoreOp::create(nbaBuilder, nbaStage.getLoc(),
                                  arith::OrIOp::create(nbaBuilder,
                                                       nbaStage.getLoc(), prior,
                                                       validBit),
                                  summary, 4);
          } else {
            // Fixed slots share the canonical barrier's sparse root index.
            // No runtime staging call or event allocation is needed.
            uint32_t word = root->second / 64;
            // The fixed-slot ABI retains canonical ownership. Its producer
            // RMW does not query private captures elsewhere in this page
            // (LRM 4.9.4/10.4.2).
            auto setBit = [&, &nbaStage = nbaStage](schedule::NBAIndex index,
                                                    uint32_t word,
                                                    uint64_t mask) {
              Value previous =
                  loadNBAIndex(nbaBuilder, nbaStage.getLoc(), index, word,
                               root->second, /*canonicalCapture=*/true);
              Value selected = arith::SelectOp::create(
                  nbaBuilder, nbaStage.getLoc(), overlaps,
                  llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, mask),
                  zero64);
              storeNBAIndex(nbaBuilder, nbaStage.getLoc(),
                            arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                                 previous, selected),
                            index, word, root->second,
                            /*canonicalCapture=*/true);
            };
            setBit(schedule::NBAIndex::DirtyRoots, word,
                   uint64_t{1} << (root->second % 64));
            setBit(schedule::NBAIndex::DirtySummary, word / 64,
                   uint64_t{1} << (word % 64));
          }
          if (inertContinuation) {
            cf::BranchOp::create(nbaBuilder, nbaStage.getLoc(),
                                 inertContinuation);
            nbaBuilder.setInsertionPointToStart(inertContinuation);
          }
        } else {
          Value below = arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                              arith::CmpIPredicate::slt,
                                              requestedStart, zero64);
          Value start = arith::SelectOp::create(nbaBuilder, nbaStage.getLoc(),
                                                below, zero64, requestedStart);
          Value requestedEnd = arith::AddIOp::create(
              nbaBuilder, nbaStage.getLoc(), requestedStart,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, width));
          Value rootWidthValue =
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, rootWidth);
          Value above = arith::CmpIOp::create(nbaBuilder, nbaStage.getLoc(),
                                              arith::CmpIPredicate::sgt,
                                              requestedEnd, rootWidthValue);
          Value end =
              arith::SelectOp::create(nbaBuilder, nbaStage.getLoc(), above,
                                      rootWidthValue, requestedEnd);
          Value overlapWidth =
              arith::SubIOp::create(nbaBuilder, nbaStage.getLoc(), end, start);
          Value sourceStart = arith::SubIOp::create(
              nbaBuilder, nbaStage.getLoc(), start, requestedStart);
          Value safeWidth = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, overlapWidth, zero64);
          Value safeSource = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, sourceStart, zero64);
          Value safeDestination = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps, start, zero64);
          Value widthIs64 = arith::CmpIOp::create(
              nbaBuilder, nbaStage.getLoc(), arith::CmpIPredicate::eq,
              safeWidth, llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 64));
          Value maskShift = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), widthIs64,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 63), safeWidth);
          Value lowMask = arith::SubIOp::create(
              nbaBuilder, nbaStage.getLoc(),
              arith::ShLIOp::create(
                  nbaBuilder, nbaStage.getLoc(),
                  llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 1),
                  maskShift),
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, 1));
          lowMask = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), widthIs64,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64, UINT64_MAX),
              lowMask);
          Value mask = arith::ShLIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             lowMask, safeDestination);
          auto position = [&, &nbaStage = nbaStage](Value source) {
            return arith::AndIOp::create(
                nbaBuilder, nbaStage.getLoc(),
                arith::ShLIOp::create(
                    nbaBuilder, nbaStage.getLoc(),
                    arith::ShRUIOp::create(nbaBuilder, nbaStage.getLoc(),
                                           source, safeSource),
                    safeDestination),
                mask);
          };
          Value positionedValue = position(staged64);
          Value positionedUnknown = position(stagedUnknown64);
          // A dynamic part select can have a fixed scalar root even when its
          // bit offset is unknown until this activation. Compare the clipped
          // mask at the root's fixed address, including the canonical unknown
          // plane. Only skip if no earlier capture can still overwrite it
          // (IEEE 1800-2023 4.6(b), 10.4.2, 11.5.1).
          Block *afterCapture = nullptr;
          if (!inertCandidate &&
              staticNBAPlan.unchangedSafeRoots[root->second] &&
              schedule::has<schedule::Field::EvalRuntimeCalendar>(module)) {
            Location loc = nbaStage.getLoc();
            Value delta = buildNativeNBAChange(
                nbaBuilder, loc, staticNBAPlan.generatedOffsets[root->second],
                rootWidth, positionedValue, positionedUnknown,
                /*preserveCurrentUnknown=*/true);
            Value changed = arith::AndIOp::create(nbaBuilder, loc, delta, mask);
            Value dirty =
                loadNBAIndex(nbaBuilder, loc, schedule::NBAIndex::DirtyRoots,
                             root->second / 64, root->second,
                             /*canonicalCapture=*/true);
            Value pending = arith::AndIOp::create(
                nbaBuilder, loc, dirty,
                llvmConstant(nbaBuilder, loc, i64,
                             uint64_t{1} << (root->second % 64)));
            Value needed = arith::CmpIOp::create(
                nbaBuilder, loc, arith::CmpIPredicate::ne,
                arith::OrIOp::create(nbaBuilder, loc, changed, pending),
                zero64);
            Block *before = nbaBuilder.getInsertionBlock();
            afterCapture = before->splitBlock(nbaStage->getIterator());
            Block *capture = new Block;
            before->getParent()->getBlocks().insert(
                Region::iterator(afterCapture), capture);
            nbaBuilder.setInsertionPointToEnd(before);
            cf::CondBranchOp::create(
                nbaBuilder, loc,
                arith::AndIOp::create(nbaBuilder, loc, overlaps, needed),
                capture, afterCapture);
            nbaBuilder.setInsertionPointToStart(capture);
          }
          if (twoState && stagedHasUnknown) {
            // This runtime ABI capture is becoming generated scalar staging.
            // Preserve the same X/Z handoff as direct packed lowering; a
            // selected two-state body need not have a two-state payload
            // (IEEE 1800-2023 4.9.4, 10.4.2).
            Block *before = nbaBuilder.getInsertionBlock();
            Block *continuation =
                before->splitBlock(nbaBuilder.getInsertionPoint());
            nbaBuilder.setInsertionPointToEnd(before);
            emitGeneratedNBAUnknownHandoff(nbaBuilder, nbaStage.getLoc(),
                                           root->second, positionedUnknown,
                                           continuation);
          }
          Value accumulator = schedule::NativeNBAAccumulatorAddressOp::create(
              nbaBuilder, nbaStage.getLoc(),
              staticNBAPlan.generatedAccumulators[root->second]);
          if (root->second < staticNBAPlan.trackTransients.size() &&
              staticNBAPlan.trackTransients[root->second])
            emitGeneratedNBATransient(nbaBuilder, nbaStage.getLoc(),
                                      accumulator, 0, mask, positionedValue,
                                      positionedUnknown);
          auto mergeField = [&, &nbaStage = nbaStage](NBAField field,
                                                      Value positioned) {
            Value previous = schedule::NativeNBAAccumulatorLoadOp::create(
                nbaBuilder, nbaStage.getLoc(), i64, accumulator, field, 0, 8);
            Value merged = arith::OrIOp::create(
                nbaBuilder, nbaStage.getLoc(),
                arith::AndIOp::create(
                    nbaBuilder, nbaStage.getLoc(), previous,
                    arith::XOrIOp::create(nbaBuilder, nbaStage.getLoc(), mask,
                                          llvmConstant(nbaBuilder,
                                                       nbaStage.getLoc(), i64,
                                                       UINT64_MAX))),
                positioned);
            schedule::NativeNBAAccumulatorStoreOp::create(
                nbaBuilder, nbaStage.getLoc(), merged, accumulator, field, 0,
                8);
          };
          mergeField(NBAField::Value, positionedValue);
          mergeField(NBAField::Unknown, positionedUnknown);
          Value previousMask = schedule::NativeNBAAccumulatorLoadOp::create(
              nbaBuilder, nbaStage.getLoc(), i64, accumulator,
              NBAField::WriteMask, 0, 8);
          schedule::NativeNBAAccumulatorStoreOp::create(
              nbaBuilder, nbaStage.getLoc(),
              arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(), previousMask,
                                   mask),
              accumulator, NBAField::WriteMask, 0, 8);
          Value previousValid = schedule::NativeNBAAccumulatorLoadOp::create(
              nbaBuilder, nbaStage.getLoc(), i32, accumulator, NBAField::Valid,
              0, 4);
          schedule::NativeNBAAccumulatorStoreOp::create(
              nbaBuilder, nbaStage.getLoc(),
              arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(), previousValid,
                                   LLVM::ZExtOp::create(nbaBuilder,
                                                        nbaStage.getLoc(), i32,
                                                        overlaps)),
              accumulator, NBAField::Valid, 0, 4);
          schedule::NativeNBAAccumulatorStoreOp::create(
              nbaBuilder, nbaStage.getLoc(),
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i32,
                           proof->second.commitRegion),
              accumulator, NBAField::ExecRegion, 0, 4);
          uint32_t dirtyWord = root->second / 64;
          Value previousDirty = loadNBAIndex(
              nbaBuilder, nbaStage.getLoc(), schedule::NBAIndex::DirtyRoots,
              dirtyWord, root->second, /*canonicalCapture=*/true);
          Value dirtyBit = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           uint64_t{1} << (root->second % 64)),
              zero64);
          storeNBAIndex(nbaBuilder, nbaStage.getLoc(),
                        arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             previousDirty, dirtyBit),
                        schedule::NBAIndex::DirtyRoots, dirtyWord, root->second,
                        /*canonicalCapture=*/true);
          Value previousSummary = loadNBAIndex(
              nbaBuilder, nbaStage.getLoc(), schedule::NBAIndex::DirtySummary,
              dirtyWord / 64, root->second, /*canonicalCapture=*/true);
          Value summaryBit = arith::SelectOp::create(
              nbaBuilder, nbaStage.getLoc(), overlaps,
              llvmConstant(nbaBuilder, nbaStage.getLoc(), i64,
                           uint64_t{1} << (dirtyWord % 64)),
              zero64);
          storeNBAIndex(nbaBuilder, nbaStage.getLoc(),
                        arith::OrIOp::create(nbaBuilder, nbaStage.getLoc(),
                                             previousSummary, summaryBit),
                        schedule::NBAIndex::DirtySummary, dirtyWord / 64,
                        root->second, /*canonicalCapture=*/true);
          if (afterCapture) {
            cf::BranchOp::create(nbaBuilder, nbaStage.getLoc(), afterCapture);
            nbaBuilder.setInsertionPointToStart(afterCapture);
          }
        }
      }
      nbaStage.erase();
      if (handleSelectToErase && handleSelectToErase->use_empty())
        handleSelectToErase->erase();
      if (handleOffsetToErase && handleOffsetToErase->use_empty())
        handleOffsetToErase->erase();
    }
    // Every stage of a generated body is lowered above. A stage the runtime
    // keeps is a runtime call to the rest of the plan, e.g. a ranked group's
    // closed-body test.
    lowerNativeNBAStages(module);
    // Lower a dynamic selection within one proven packed root directly into
    // the canonical state plane. The generic state ABI must decode arbitrary
    // stable handles and consult runtime overlays; a generated eval body has
    // already crossed the clean-state handover and carries a statically known
    // root. Keep the dynamic subscript, its source-language validity guard,
    // and the root bounds check, but do not re-enter the runtime for each
    // register-file read.
    SmallVector<std::pair<Operation *, bool>> dynamicPlaneLoads;
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (!isGeneratedEvalBody(function, selectedRawBodies))
            return;
          bool twoState = ::talos::schedule::has<
              ::talos::schedule::Field::EvalSelectedTwoState>(function);
          function.walk([&](Operation *op) {
            if (DynamicPlaneLoad::get(op))
              dynamicPlaneLoads.push_back({op, twoState});
          });
        });
    for (const auto &entry : dynamicPlaneLoads) {
      // Read the access when it is rewritten: replacing an earlier read's
      // value may have replaced its handle.
      DynamicPlaneLoad load = *DynamicPlaneLoad::get(entry.first);
      const bool twoState = entry.second;
      Operation *access = load.access;
      // The selection below is integer arithmetic of the field's own width, so
      // a field wider than a machine word lowers the same way. Producers size
      // every access by this layout, so a read of another state size comes
      // only from IR they did not produce; it fails closed, as do a select of
      // handles without a guard, a handle without a fixed root and a root out
      // of bounds below. The decoder runs only inside AOT planning, on the
      // native preparation pipeline's analysis, which no test pass rebuilds
      // around edited IR, so no test reaches these errors.
      if (load.stateBits != stateLayout.bitCount)
        return access->emitError(
                   "runtime-free eval cannot lower dynamic state load"),
               failure();
      const uint64_t width = load.width;
      const schedule::StatePlane plane = load.plane;
      // A bit the handle does not name reads as X: 0 in the value plane and 1
      // in the unknown plane (IEEE 1800-2023 7.4.5, 11.5.1).
      const bool unknownPlane = plane == schedule::StatePlane::Unknown;

      Value handle = load.handle;
      // Incoming handles in a CFG join may only become constants after the
      // state-access conversion has completed. Retry the same finite-handle
      // proof here, under the generated evaluator's clean-state handover.
      OpBuilder selectedBuilder(access);
      if (Value selected = tryLoadSelectedStaticStatePlane(
              selectedBuilder, access->getLoc(), handle,
              selectedBuilder.getIntegerType(width), plane, &stateLayout, true,
              twoState && unknownPlane)) {
        load.replace(selectedBuilder, selected);
        continue;
      }
      Value sourceValid;
      Operation *handleSelect = handle.getDefiningOp();
      if (std::optional<NativeHandleGuard> guard =
              matchNativeHandleGuard(handleSelect)) {
        sourceValid = guard->valid;
        handle = guard->handle;
      } else if (isa_and_nonnull<arith::SelectOp, LLVM::SelectOp>(
                     handleSelect)) {
        // Producers state every invalid-index guard as a typed
        // schedule.handle.guard, so a select here merges distinct handles,
        // e.g. after a rewrite of their CFG join. One that the finite-handle
        // proof above did not resolve hides which handle is valid: fail
        // closed.
        return access->emitError(
                   "dynamic state handle has no invalid-handle guard"),
               failure();
      }
      auto owner = access->getParentOfType<sim::SimFuncOp>();
      // Local references, including slices with a handle-offset operation,
      // may survive here only in the retained cold callback copy. Route
      // materialization fractures checkpoint paths afterwards, and the closed
      // call-graph verifier rejects any runtime load still reachable hot.
      // Helper selection also precedes that fracture: a selected ordinary
      // helper may be reachable only from a cold successor of its caller.
      // Predicates themselves never get this deferral.
      const bool deferColdReference =
          owner &&
          !::talos::schedule::has<
              ::talos::schedule::Field::EvalPathKnownPredicate>(owner) &&
          ((!::talos::schedule::has<::talos::schedule::Field::EvalRawCaptures>(
                owner) &&
            ::talos::schedule::has<
                ::talos::schedule::Field::EvalSelectedTwoState>(owner)) ||
           ::talos::schedule::has<schedule::metadata::evalPathGuardedTwoState>(
               owner) ||
           (::talos::schedule::has<
                ::talos::schedule::Field::EvalInheritedTwoStateCheckpoint>(
                owner) &&
            ::talos::schedule::has<schedule::metadata::evalTwoStateVariant>(
                owner)));
      std::optional<NativeHandleOffset> handleOffset =
          matchNativeHandleOffset(handle);
      bool hasOffset = handleOffset.has_value();
      if (!hasOffset && !constantU64(handle)) {
        if (deferColdReference)
          continue;
        if (native::has<native::DebugTiming>(module)) {
          llvm::errs() << "eval load rejection: function="
                       << (owner ? owner.getSymName() : StringRef("?"))
                       << " width=" << width << '\n';
        }
        return access->emitError(
                   "dynamic state load has no fixed-root handle offset"),
               failure();
      }
      // A fixed selection within a dynamically indexed element offsets the
      // element's handle again: offset(offset(root, index), field). Fold the
      // chain down to its constant root, summing the offsets and keeping every
      // level's invalid-index guard; each guard selects the invalid-handle
      // sentinel whose read yields the IEEE 1800-2023 11.5.1 out-of-range
      // value.
      OpBuilder chainBuilder(access);
      // SSA forwarding can expose a fixed handle after state-access lowering
      // has already emitted the general ABI. It is the zero-offset case of
      // the same certified root, independent of its original CFG position.
      Value chainBase = hasOffset ? handleOffset->handle : handle;
      Value dynamicOffset =
          hasOffset ? handleOffset->amount
                    : llvmConstant(chainBuilder, access->getLoc(), i64, 0);
      bool chainedOffsets = false;
      auto requireValid = [&](Value guard) {
        sourceValid =
            sourceValid ? arith::AndIOp::create(chainBuilder, access->getLoc(),
                                                sourceValid, guard)
                              .getResult()
                        : guard;
      };
      NativeHandleChain chain = getNativeHandleChain(chainBase);
      for (const NativeHandleLink &link : chain.links) {
        if (const auto *inner = std::get_if<NativeHandleOffset>(&link)) {
          chainedOffsets = true;
          dynamicOffset = arith::AddIOp::create(chainBuilder, access->getLoc(),
                                                inner->amount, dynamicOffset);
          continue;
        }
        requireValid(std::get<NativeHandleGuard>(link).valid);
      }
      chainBase = chain.root;
      // A common packed view can leave offset(selected-root, constant) after
      // branch canonicalization. Retry the finite-handle proof on the base
      // with that projection, checking each leaf's read and handle bounds.
      // Guards, chained offsets (whose intermediate bounds also matter), and
      // nonconstant offsets keep the path below.
      std::optional<uint64_t> projectedOffset = constantU64(dynamicOffset);
      if (hasOffset && !chainedOffsets && !sourceValid && projectedOffset &&
          *projectedOffset <= uint64_t{INT32_MAX}) {
        if (Value selected = tryLoadSelectedStaticStatePlane(
                chainBuilder, access->getLoc(), chainBase,
                chainBuilder.getIntegerType(width), plane, &stateLayout, true,
                twoState && unknownPlane, {}, *projectedOffset)) {
          load.replace(chainBuilder, selected);
          if (handleOffset->op->use_empty())
            handleOffset->op->erase();
          continue;
        }
      }
      std::optional<uint64_t> encodedRoot = constantU64(chainBase);
      talos_rt_stable_handle_v1 decoded{};
      if (!encodedRoot ||
          !talos_rt_stable_handle_decode(*encodedRoot, &decoded) ||
          decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC ||
          (!stateLayout.directHandles.contains(decoded.id) &&
           !stateLayout.guardedHandles.contains(decoded.id))) {
        if (deferColdReference)
          continue;
        auto diagnostic = access->emitError(
            "dynamic state load root is not direct-state certified");
        if (native::has<native::DebugTiming>(module)) {
          diagnostic.attachNote(access->getLoc())
              << "evaluator " << (owner ? owner.getSymName() : StringRef("?"))
              << ", width " << width << ", root " << chainBase;
          if (auto argument = dyn_cast<BlockArgument>(chainBase)) {
            unsigned shown = 0;
            for (BlockOperand &use : argument.getOwner()->getUses()) {
              auto branch = dyn_cast<BranchOpInterface>(use.getOwner());
              if (!branch || ++shown > 4)
                continue;
              auto operands =
                  branch.getSuccessorOperands(use.getOperandNumber());
              if (!operands.isOperandProduced(argument.getArgNumber()))
                diagnostic.attachNote(branch->getLoc())
                    << "incoming root " << operands[argument.getArgNumber()];
            }
          }
        }
        return failure();
      }
      const auto *bound = stateLayout.findBound(decoded.id);
      if (!bound || width > bound->width || decoded.offset < 0 ||
          static_cast<uint64_t>(decoded.offset) > bound->width - width)
        return access->emitError("dynamic state load root is out of bounds"),
               failure();

      OpBuilder loadBuilder(access);
      Location loc = access->getLoc();
      // IEEE 1800-2023 11.5.1 preserves every in-range bit of a partially
      // overhanging packed select and supplies the ordinary invalid-index
      // value only for the remainder.  Accept any overlap here, clamp the
      // physical load into the root, then align and mask it back into the
      // source-language result coordinates.
      int64_t lowerOverlap = -decoded.offset - static_cast<int64_t>(width - 1);
      int64_t upperOverlap =
          static_cast<int64_t>(bound->width - 1) - decoded.offset;
      Value lower = llvmConstant(loadBuilder, loc, i64, lowerOverlap);
      Value upper = llvmConstant(loadBuilder, loc, i64, upperOverlap);
      Value inLower = arith::CmpIOp::create(
          loadBuilder, loc, arith::CmpIPredicate::sge, dynamicOffset, lower);
      Value inUpper = arith::CmpIOp::create(
          loadBuilder, loc, arith::CmpIPredicate::sle, dynamicOffset, upper);
      Value overlaps =
          arith::AndIOp::create(loadBuilder, loc, inLower, inUpper);
      if (sourceValid)
        overlaps =
            arith::AndIOp::create(loadBuilder, loc, sourceValid, overlaps);
      // Select a safe coordinate before the load itself: LLVM select is not a
      // control dependency and an invalid source index must never form an
      // out-of-plane speculative address.
      Value safeDynamic = arith::SelectOp::create(
          loadBuilder, loc, overlaps, dynamicOffset,
          llvmConstant(loadBuilder, loc, i64, -decoded.offset));
      Value requestedStart = arith::AddIOp::create(
          loadBuilder, loc, safeDynamic,
          llvmConstant(loadBuilder, loc, i64, decoded.offset));
      Value zero64 = llvmConstant(loadBuilder, loc, i64, 0);
      Value maximumStart =
          llvmConstant(loadBuilder, loc, i64, bound->width - width);
      Value below = arith::CmpIOp::create(
          loadBuilder, loc, arith::CmpIPredicate::slt, requestedStart, zero64);
      Value above =
          arith::CmpIOp::create(loadBuilder, loc, arith::CmpIPredicate::sgt,
                                requestedStart, maximumStart);
      Value clampedLow = arith::SelectOp::create(loadBuilder, loc, below,
                                                 zero64, requestedStart);
      Value clampedStart = arith::SelectOp::create(loadBuilder, loc, above,
                                                   maximumStart, clampedLow);
      Value sourceBit = arith::AddIOp::create(
          loadBuilder, loc, clampedStart,
          llvmConstant(loadBuilder, loc, i64, bound->offset));
      IntegerType resultType = IntegerType::get(context, width);
      Value loaded;
      if (twoState && unknownPlane) {
        // The two-state handover certifies that every live canonical unknown
        // bit is zero.  Its generated body therefore omits unknown-plane
        // traffic, but an invalid source-language index must still select the
        // ABI fallback below (all ones for a four-state integral result).
        loaded = arith::ConstantOp::create(
            loadBuilder, loc, resultType,
            loadBuilder.getIntegerAttr(resultType, 0));
      } else {
        Value byteOffset =
            arith::ShRUIOp::create(loadBuilder, loc, sourceBit,
                                   llvmConstant(loadBuilder, loc, i64, 3));
        Value bitOffset =
            arith::AndIOp::create(loadBuilder, loc, sourceBit,
                                  llvmConstant(loadBuilder, loc, i64, 7));
        unsigned spanWidth = static_cast<unsigned>(((width + 14) / 8) * 8);
        IntegerType spanType = IntegerType::get(context, spanWidth);
        Value span = schedule::NativeStateLoadOp::create(
            loadBuilder, loc, spanType, plane, byteOffset, 0, 1);
        Value shift =
            spanWidth < 64
                ? LLVM::TruncOp::create(loadBuilder, loc, spanType, bitOffset)
                      .getResult()
            : spanWidth == 64
                ? bitOffset
                : LLVM::ZExtOp::create(loadBuilder, loc, spanType, bitOffset)
                      .getResult();
        Value shifted = arith::ShRUIOp::create(loadBuilder, loc, span, shift);
        loaded = spanWidth == width ? shifted
                                    : LLVM::TruncOp::create(loadBuilder, loc,
                                                            resultType, shifted)
                                          .getResult();
      }
      APInt fallbackBits =
          unknownPlane ? APInt::getAllOnes(width) : APInt::getZero(width);
      Value lowClip = arith::SelectOp::create(
          loadBuilder, loc, below,
          arith::SubIOp::create(loadBuilder, loc, zero64, requestedStart),
          zero64);
      Value highClip = arith::SelectOp::create(
          loadBuilder, loc, above,
          arith::SubIOp::create(loadBuilder, loc, requestedStart, maximumStart),
          zero64);
      auto resultShift = [&](Value shift) -> Value {
        if (width == 64)
          return shift;
        if (width < 64)
          return LLVM::TruncOp::create(loadBuilder, loc, resultType, shift)
              .getResult();
        return LLVM::ZExtOp::create(loadBuilder, loc, resultType, shift)
            .getResult();
      };
      Value lowShift = resultShift(lowClip);
      Value highShift = resultShift(highClip);
      loaded = arith::ShLIOp::create(loadBuilder, loc, loaded, lowShift);
      loaded = arith::ShRUIOp::create(loadBuilder, loc, loaded, highShift);
      Value widthMask = arith::ConstantOp::create(
          loadBuilder, loc, resultType,
          loadBuilder.getIntegerAttr(resultType, APInt::getAllOnes(width)));
      Value overlapMask =
          arith::ShLIOp::create(loadBuilder, loc, widthMask, lowShift);
      overlapMask =
          arith::ShRUIOp::create(loadBuilder, loc, overlapMask, highShift);
      overlapMask = arith::SelectOp::create(
          loadBuilder, loc, overlaps, overlapMask,
          arith::ConstantOp::create(
              loadBuilder, loc, resultType,
              loadBuilder.getIntegerAttr(resultType, APInt::getZero(width))));
      Value fallbackValue = arith::ConstantOp::create(
          loadBuilder, loc, resultType,
          loadBuilder.getIntegerAttr(resultType, fallbackBits));
      Value kept = arith::AndIOp::create(loadBuilder, loc, loaded, overlapMask);
      Value selected = arith::OrIOp::create(
          loadBuilder, loc, kept,
          arith::AndIOp::create(
              loadBuilder, loc, fallbackValue,
              arith::XOrIOp::create(loadBuilder, loc, overlapMask, widthMask)));
      load.replace(loadBuilder, selected);
      if (handleSelect && handleSelect->use_empty())
        handleSelect->erase();
    }
    // Every handle-addressed access of a generated body is read above. The
    // ones left are runtime calls to the rest of the plan, e.g. a ranked
    // group's closed-body test.
    lowerNativeStateHandleAccesses(module);
    // A fixed lane of a dynamic array element retains the inner encoded
    // handle as the outer slice's base. Inline that pure constant-root offset
    // calculation, including the signed 32-bit handle bounds. The outer NBA
    // guard still rejects invalid array indices and a mismatched root tag.
    ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
        module, [&](sim::SimFuncOp function) {
          if (!isGeneratedEvalBody(function, selectedRawBodies))
            return;
          SmallVector<Operation *> offsets;
          function.walk([&](Operation *op) {
            if (!op->use_empty() && matchNativeHandleOffset(op))
              offsets.push_back(op);
          });
          for (Operation *op : llvm::reverse(offsets)) {
            // Read the operands now: an inner offset may already have been
            // replaced.
            NativeHandleOffset handleOffset = *matchNativeHandleOffset(op);
            Value base = handleOffset.handle;
            auto root = constantU64(getNativeHandleChain(base).root);
            talos_rt_stable_handle_v1 decoded{};
            if (!root || !talos_rt_stable_handle_decode(*root, &decoded) ||
                decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC)
              continue;
            OpBuilder offsetBuilder(op);
            Location loc = op->getLoc();
            auto constant = [&](int64_t value) {
              return llvmConstant(offsetBuilder, loc, i64, value);
            };
            Value amount = handleOffset.amount;
            if (handleOffset.inBounds) {
              Value result =
                  arith::AddIOp::create(offsetBuilder, loc, base, amount);
              op->getResult(0).replaceAllUsesWith(result);
              op->erase();
              continue;
            }
            Value baseOffset = LLVM::SExtOp::create(
                offsetBuilder, loc, i64,
                LLVM::TruncOp::create(offsetBuilder, loc, i32, base));
            Value aboveMin = arith::CmpIOp::create(
                offsetBuilder, loc, arith::CmpIPredicate::sge, amount,
                arith::SubIOp::create(offsetBuilder, loc, constant(INT32_MIN),
                                      baseOffset));
            Value valid = arith::AndIOp::create(
                offsetBuilder, loc, aboveMin,
                arith::CmpIOp::create(
                    offsetBuilder, loc, arith::CmpIPredicate::sle, amount,
                    arith::SubIOp::create(offsetBuilder, loc,
                                          constant(INT32_MAX), baseOffset)));
            valid = arith::AndIOp::create(
                offsetBuilder, loc, valid,
                arith::CmpIOp::create(offsetBuilder, loc,
                                      arith::CmpIPredicate::ne, base,
                                      constant(-1)));
            Value offset =
                arith::AddIOp::create(offsetBuilder, loc, amount, baseOffset);
            offset = arith::AndIOp::create(offsetBuilder, loc, offset,
                                           constant(UINT32_MAX));
            Value encoded = arith::OrIOp::create(
                offsetBuilder, loc, offset,
                constant(*root & UINT64_C(0xffffffff00000000)));
            Value result = arith::SelectOp::create(offsetBuilder, loc, valid,
                                                   encoded, constant(-1));
            op->getResult(0).replaceAllUsesWith(result);
            op->erase();
          }
        });
    // Reference lowering can leave a short chain of now-dead validity selects
    // or guards above a handle offset.  Peel it to a fixed point so the
    // hot-closure verifier sees neither the obsolete runtime call nor its
    // guard plumbing.
    while (true) {
      SmallVector<Operation *> deadHandleOperations;
      ::talos::detail::walkNativeFunctions<sim::SimFuncOp>(
          module, [&](sim::SimFuncOp function) {
            if (!isGeneratedEvalBody(function, selectedRawBodies))
              return;
            function.walk([&](Operation *operation) {
              if (!operation->use_empty())
                return;
              if (matchNativeHandleOffset(operation)) {
                deadHandleOperations.push_back(operation);
                return;
              }
              if (!isa<arith::SelectOp, LLVM::SelectOp,
                       schedule::NativeHandleGuardOp>(operation))
                return;
              bool selectsHandleOffset = llvm::any_of(
                  operation->getOperands().drop_front(), [](Value operand) {
                    return matchNativeHandleOffset(operand).has_value();
                  });
              if (selectsHandleOffset)
                deadHandleOperations.push_back(operation);
            });
          });
      if (deadHandleOperations.empty())
        break;
      for (Operation *operation : deadHandleOperations)
        operation->erase();
    }
    // The plan has read every handle chain. The ones left are runtime calls
    // and selects to the rest of the plan, e.g. a ranked group's closed-body
    // test.
    lowerNativeHandleOps(module);
    llvm::SmallDenseSet<uint32_t, 8> dynamicRoots;
    SmallVector<llvm::SmallDenseSet<uint64_t, 4>> dynamicOrigins(
        staticNBAPlan.roots.size());
    for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
      if (!entry.queued &&
          (!(entry.site & (uint64_t{1} << 63)) ||
           ((entry.site >> 48) & 0x7fff) == 0) &&
          ((!dynamicRoots.insert(entry.rootIndex).second &&
            !staticNBAPlan.independentSiteWrites[entry.rootIndex]) ||
           !dynamicOrigins[entry.rootIndex]
                .insert(staticNBAPlan.siteSemanticOrigins.lookup(
                    entry.site & ((uint64_t{1} << 48) - 1)))
                .second))
        return module.emitError("runtime-free eval has multiple ordered "
                                "dynamic NBA sites for "
                                "one root"),
               failure();
  }
  return success();
}

LogicalResult NativeEvalPlanBuilder::emitRootSlotTables() {
  rootSlots = SmallVector<SmallVector<const DynamicEvalNBA *>>(nbaRoots.size());
  // Every runtime site on a generated ordered root uses this same record
  // decoder, so initializer/cold writes retain their exact captured payload
  // and relative order with hot writes (LRM 4.6(b), 10.4.2).
  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    for (const auto &site : staticNBAPlan.sites) {
      if (!orderedNBARoots.contains(site.root))
        continue;
      auto width = staticNBAPlan.siteWidths.find(site.site);
      // The graph may retain IDs for eliminated clones. No enqueue remains
      // to capture a payload for those sites (LRM 10.4.2).
      if (width == staticNBAPlan.siteWidths.end())
        continue;
      uint64_t chunks = (width->second + 63) / 64;
      for (uint64_t index = 0; index != chunks; ++index) {
        uint64_t recordSite =
            chunks == 1 ? site.site : evalNBAChunkSite(site.site, index);
        if (!dynamicNBAIndices.try_emplace(recordSite, dynamicEvalNBAs.size())
                 .second)
          continue;
        DynamicEvalNBA entry{
            site.root, recordSite,
            std::min<uint64_t>(64, width->second - index * 64)};
        entry.queued = true;
        entry.atomicWidth = atomicOrderedWidth(site.root, width->second);
        entry.offsetName = "offset";
        entry.valueName = "value";
        entry.unknownName = "unknown";
        dynamicEvalNBAs.push_back(std::move(entry));
      }
    }
  }
  rootSlotNames = SmallVector<std::string>(nbaRoots.size());
  if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
      if (!entry.queued)
        rootSlots[entry.rootIndex].push_back(&entry);
    Type slotType = LLVM::LLVMStructType::getLiteral(
        context, {pointer, pointer, pointer, pointer, pointer, i64});
    for (auto [root, entries] : llvm::enumerate(rootSlots)) {
      if (!changeBanks[root].empty()) {
        if (!entries.empty())
          return module.emitError(
              "whole-value NBA bank overlaps a fixed capture slot");
        rootSlotNames[root] =
            makeWholeNBASlot(module, location, slotType, changeBanks[root],
                             nbaRoots[root].bit_width, twoStateBanks);
        continue;
      }
      if (entries.empty())
        continue;
      rootSlotNames[root] =
          (Twine("__talos_eval_nba_slots_") + Twine(root)).str();
      Type slotsType = LLVM::LLVMArrayType::get(slotType, entries.size());
      makeConstantGlobal(
          module, location, slotsType, rootSlotNames[root],
          LLVM::Linkage::Internal, 8, [&, &entries = entries](OpBuilder &init) {
            Value slots = LLVM::ZeroOp::create(init, location, slotsType);
            for (auto [index, entry] : llvm::enumerate(entries)) {
              Value slot = LLVM::ZeroOp::create(init, location, slotType);
              SmallVector<StringRef> names{entry->offsetName, entry->valueName,
                                           entry->unknownName,
                                           entry->validName};
              for (auto [field, name] : llvm::enumerate(names))
                slot = insertValue(
                    init, location, slot,
                    LLVM::AddressOfOp::create(init, location, pointer, name),
                    field);
              slot = insertValue(
                  init, location, slot,
                  LLVM::AddressOfOp::create(init, location, pointer,
                                            entry->validName + ".transition"),
                  4);
              slot = insertValue(
                  init, location, slot,
                  llvmConstant(init, location, i64, entry->width), 5);
              slots = LLVM::InsertValueOp::create(
                  init, location, slots, slot,
                  ArrayRef<int64_t>{static_cast<int64_t>(index)});
            }
            return slots;
          });
    }
  }
  return success();
}

void NativeEvalPlanBuilder::emitStaticScheduleTables() {
  Type nbaRootType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i64, pointer, pointer, i64});
  if (!nbaRoots.empty()) {
    Type rootsType = LLVM::LLVMArrayType::get(nbaRootType, nbaRoots.size());
    makeConstantGlobal(
        module, location, rootsType, nbaRootsName, LLVM::Linkage::Internal, 8,
        [&](OpBuilder &initializerBuilder) {
          Value roots =
              LLVM::ZeroOp::create(initializerBuilder, location, rootsType);
          for (auto [index, root] : llvm::enumerate(nbaRoots)) {
            Value value =
                LLVM::ZeroOp::create(initializerBuilder, location, nbaRootType);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             root.commit_node),
                                0);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             root.static_state),
                                1);
            value = insertValue(
                initializerBuilder, location, value,
                llvmConstant(initializerBuilder, location, i64, root.bit_width),
                2);
            Value accumulator =
                index < staticNBAPlan.generatedAccumulators.size() &&
                        !staticNBAPlan.generatedAccumulators[index].empty()
                    ? LLVM::AddressOfOp::create(
                          initializerBuilder, location, pointer,
                          staticNBAPlan.generatedAccumulators[index])
                          .getResult()
                    : LLVM::ZeroOp::create(initializerBuilder, location,
                                           pointer)
                          .getResult();
            value = insertValue(initializerBuilder, location, value,
                                accumulator, 3);
            Value slots =
                rootSlotNames[index].empty()
                    ? LLVM::ZeroOp::create(initializerBuilder, location,
                                           pointer)
                          .getResult()
                    : LLVM::AddressOfOp::create(initializerBuilder, location,
                                                pointer, rootSlotNames[index])
                          .getResult();
            value = insertValue(initializerBuilder, location, value, slots, 4);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i64,
                                             changeBanks[index].empty()
                                                 ? rootSlots[index].size()
                                                 : 1),
                                5);
            roots = LLVM::InsertValueOp::create(
                initializerBuilder, location, roots, value,
                ArrayRef<int64_t>{static_cast<int64_t>(index)});
          }
          return roots;
        });
  }
  Type clockKernelType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i64, i64, pointer, i32, i32, pointer});
  if (!clockKernels.empty()) {
    Type clocksType =
        LLVM::LLVMArrayType::get(clockKernelType, clockKernels.size());
    makeConstantGlobal(
        module, location, clocksType, clockKernelsName, LLVM::Linkage::Internal,
        8, [&](OpBuilder &initializerBuilder) {
          Value clocks =
              LLVM::ZeroOp::create(initializerBuilder, location, clocksType);
          for (auto [index, kernel] : llvm::enumerate(clockKernels)) {
            Value value = LLVM::ZeroOp::create(initializerBuilder, location,
                                               clockKernelType);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             kernel.staticState),
                                0);
            value = insertValue(
                initializerBuilder, location, value,
                llvmConstant(initializerBuilder, location, i32, kernel.edge),
                1);
            value = insertValue(
                initializerBuilder, location, value,
                llvmConstant(initializerBuilder, location, i64, kernel.lowBit),
                2);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i64,
                                             kernel.bitWidth),
                                3);
            value = insertValue(initializerBuilder, location, value,
                                LLVM::AddressOfOp::create(initializerBuilder,
                                                          location, pointer,
                                                          evalModelIngressName),
                                4);
            value = insertValue(initializerBuilder, location, value,
                                llvmConstant(initializerBuilder, location, i32,
                                             ingressWordCount(kernel)),
                                5);
            value =
                insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         readyLayout.hasSummaries()
                                             ? runtime::dirtyClockKernelReadySet
                                             : 0),
                            6);
            value = insertValue(initializerBuilder, location, value,
                                LLVM::AddressOfOp::create(initializerBuilder,
                                                          location, pointer,
                                                          kernel.activeName),
                                7);
            clocks = LLVM::InsertValueOp::create(
                initializerBuilder, location, clocks, value,
                ArrayRef<int64_t>{static_cast<int64_t>(index)});
          }
          return clocks;
        });
  }
  Type mergedFragmentType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i32, i32, pointer});
  if (!mergedFragments.empty()) {
    Type mergedType =
        LLVM::LLVMArrayType::get(mergedFragmentType, mergedFragments.size());
    makeConstantGlobal(
        module, location, mergedType, mergedFragmentsName,
        LLVM::Linkage::Internal, 8, [&](OpBuilder &initializerBuilder) {
          Value merged =
              LLVM::ZeroOp::create(initializerBuilder, location, mergedType);
          for (auto [index, record] : llvm::enumerate(mergedFragments)) {
            Value value = LLVM::ZeroOp::create(initializerBuilder, location,
                                               mergedFragmentType);
            const uint32_t fields[] = {record.actor_slot,   record.continuation,
                                       record.kernel,       record.bit,
                                       record.compute_node, record.flags};
            for (unsigned field = 0; field != std::size(fields); ++field)
              value = insertValue(initializerBuilder, location, value,
                                  llvmConstant(initializerBuilder, location,
                                               i32, fields[field]),
                                  field);
            Value execute =
                mergedExecutors[index].empty()
                    ? LLVM::ZeroOp::create(initializerBuilder, location,
                                           pointer)
                          .getResult()
                    : LLVM::AddressOfOp::create(initializerBuilder, location,
                                                pointer, mergedExecutors[index])
                          .getResult();
            value =
                insertValue(initializerBuilder, location, value, execute, 6);
            merged = LLVM::InsertValueOp::create(
                initializerBuilder, location, merged, value,
                ArrayRef<int64_t>{static_cast<int64_t>(index)});
          }
          return merged;
        });
  }
  Type actorRootType =
      LLVM::LLVMStructType::getLiteral(context, {i32, i32, i32, i32});
  if (!actorRoots.empty()) {
    Type entriesType =
        LLVM::LLVMArrayType::get(actorRootType, actorRoots.size());
    SmallVector<Attribute> rows;
    rows.reserve(actorRoots.size());
    for (const auto &entry : actorRoots)
      rows.push_back(integerStructAttr(
          cast<LLVM::LLVMStructType>(actorRootType),
          {entry.actor_slot, entry.static_state, entry.flags, 0}));
    makeConstantGlobal(module, location, entriesType, actorRootsName,
                       LLVM::Linkage::Internal, 4,
                       ArrayAttr::get(context, rows));
  }

  Type periodicAliasType = LLVM::LLVMStructType::getLiteral(
      context, {i32, i32, i32, i32, i64, i64, i64});
  if (!periodicAliases.empty()) {
    Type aliasesType =
        LLVM::LLVMArrayType::get(periodicAliasType, periodicAliases.size());
    SmallVector<Attribute> rows;
    rows.reserve(periodicAliases.size());
    for (const auto &alias : periodicAliases)
      rows.push_back(integerStructAttr(
          cast<LLVM::LLVMStructType>(periodicAliasType),
          {alias.getSourceStaticState(), alias.getForwardingActorSlot(),
           alias.getForwardingContinuation(), alias.getTargetStaticState(),
           alias.getSourceBitOffset(), alias.getTargetBitOffset(),
           alias.getDriverBitOffset()}));
    makeConstantGlobal(module, location, aliasesType, periodicAliasesName,
                       LLVM::Linkage::Internal, 8,
                       ArrayAttr::get(context, rows));
  }
}

LogicalResult NativeEvalPlanBuilder::emitBindAndRunFunctions() {
  builder.setInsertionPointToEnd(module.getBody());
  auto bind = LLVM::LLVMFuncOp::create(
      builder, location, bindName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, i32, pointer},
                                  false));
  Block *bindEntry = bind.addEntryBlock(builder);
  builder.setInsertionPointToStart(bindEntry);
  Value slot =
      LLVM::ZExtOp::create(builder, location, i64, bindEntry->getArgument(2));
  Value actorAddress =
      LLVM::GEPOp::create(builder, location, pointer, pointer,
                          bindEntry->getArgument(0), ValueRange{slot});
  LLVM::StoreOp::create(builder, location, bindEntry->getArgument(3),
                        actorAddress, 8);
  LLVM::ReturnOp::create(builder, location,
                         llvmConstant(builder, location, i32, TALOS_RT_OK));

  materializeClockedKernelReadiness(module, resolved->rankedNodes);
  const SymbolTable promotionSymbols(module);
  DenseSet<uint32_t> clockedKernelOwners =
      collectClockedKernelOwners(resolved->rankedNodes);

  builder.setInsertionPointToEnd(module.getBody());
  run = LLVM::LLVMFuncOp::create(
      builder, location, runName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer}, false));
  Block *runEntry = run.addEntryBlock(builder);
  builder.setInsertionPointToStart(runEntry);
  generatedEvalPlan =
      !clockKernels.empty() && !mergedFragments.empty() &&
      mergedExecutors.size() == mergedFragments.size() &&
      mergedTwoStateExecutors.size() == mergedFragments.size() &&
      llvm::none_of(mergedExecutors,
                    [](const std::string &name) { return name.empty(); });
  if (!generatedEvalPlan) {
    auto firstEmpty = llvm::find_if(
        mergedExecutors, [](const std::string &name) { return name.empty(); });
    auto diagnostic = module.emitError();
    diagnostic << "cannot materialize generated eval loop: clocks="
               << periodicClocks.size() << " kernels=" << clockKernels.size()
               << " fragments=" << mergedFragments.size()
               << " executors=" << mergedTwoStateExecutors.size()
               << " empty-executors="
               << llvm::count_if(mergedExecutors, [](const std::string &name) {
                    return name.empty();
                  });
    if (firstEmpty != mergedExecutors.end()) {
      size_t index = static_cast<size_t>(firstEmpty - mergedExecutors.begin());
      diagnostic << " first-empty-actor=" << mergedFragments[index].actor_slot
                 << " continuation=" << mergedFragments[index].continuation;
      if (auto planned = staticFanoutPlan.fragments.find(
              {mergedFragments[index].actor_slot,
               mergedFragments[index].continuation});
          planned != staticFanoutPlan.fragments.end()) {
        diagnostic << " planned-fragments=";
        for (uint32_t fragment : planned->second)
          diagnostic << fragment << ",";
        diagnostic << " intersecting-direct=";
        for (const NativeDirectFragment &candidate : directFragments)
          if (llvm::any_of(planned->second, [&](uint32_t fragment) {
                return llvm::is_contained(candidate.fragmentIDs, fragment);
              })) {
            diagnostic << "[" << candidate.actorSlot << ":"
                       << candidate.continuation << ":";
            for (uint32_t fragment : candidate.fragmentIDs)
              diagnostic << fragment << ",";
            diagnostic << "]";
          }
      }
      for (const NativeDirectFragment &direct : directFragments)
        if (direct.actorSlot == mergedFragments[index].actor_slot) {
          diagnostic << " direct-continuation=" << direct.continuation
                     << " direct-fragments=" << direct.fragmentIDs.size()
                     << " direct-ranges=" << direct.promotionRanges.size()
                     << " direct-two-state=" << !direct.twoStateWrapper.empty();
          for (uint32_t fragment : direct.fragmentIDs)
            diagnostic << " fragment=" << fragment;
        }
      diagnostic << " available-direct=";
      for (const NativeDirectFragment &direct : directFragments)
        diagnostic << "[" << direct.actorSlot << ":" << direct.continuation
                   << ":" << direct.fusionGroup << ":"
                   << !direct.twoStateWrapper.empty() << "]";
    }
    return failure();
  }
  sharedPeriodic =
      !periodicClocks.empty() &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module);
  if (periodicClocks.empty()) {
    // A clockless design retains ordinary calendar/control ownership in the
    // trusted AOT node loop. Static fanout queues generated ingress there, so
    // the same coordinator below drains event-driven model work without the
    // legacy metadata-only schedule wrapper.
    LLVM::StoreOp::create(
        builder, location, runEntry->getArgument(0),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointMutableStateName),
        8);
    Value nodes =
        LLVM::AddressOfOp::create(builder, location, pointer, nodesName);
    Value status = LLVM::CallOp::create(
                       builder, location, TypeRange{i32},
                       getNativeRuntimeCallee(
                           context, NativeRuntimeEntry::SchedulerRunAotNodes),
                       ValueRange{runEntry->getArgument(1), nodes,
                                  llvmConstant(builder, location, i32,
                                               executableNodes.size())})
                       .getResult();
    Block *checkpoint = new Block;
    Block *finished = new Block;
    run.getBody().push_back(checkpoint);
    run.getBody().push_back(finished);
    finished->addArgument(i32, location);
    Value needsCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    cf::CondBranchOp::create(builder, location, needsCheckpoint, checkpoint,
                             ValueRange{}, finished, ValueRange{status});
    builder.setInsertionPointToStart(checkpoint);
    // IEEE 1800-2023 4.6, 10.4.2: resume the exact suspended actor before
    // downstream generated work, also when the runtime owns the calendar.
    Value actor = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointActorName),
        4);
    Value continuation = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointContinuationName),
        4);
    Value callback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointCallbackName),
        8);
    Value queued =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{runEntry->getArgument(1), actor, continuation, callback})
            .getResult();
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, queued,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value result = arith::SelectOp::create(
        builder, location, ok,
        llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT), queued);
    LLVM::ReturnOp::create(builder, location, result);
    builder.setInsertionPointToStart(finished);
    LLVM::ReturnOp::create(builder, location, finished->getArgument(0));
  } else {
    // One model-wide ready bit owns each direct fragment. Physical trigger
    // groups remain distinct and merely OR into that shared model mask, so a
    // fragment reached by coincident clocks executes once before the common
    // NBA barrier. Every kernel publishes into the same ingress under the
    // same clock condition, so each clock keeps one (rising, falling) owner
    // pair; per-kernel masks would only replicate the same ingress updates.
    DenseMap<uint32_t, uint32_t> projectedWaits;
    for (const auto &alias : periodicAliases)
      projectedWaits.try_emplace(alias.getForwardingActorSlot(),
                                 alias.getForwardingContinuation());
    auto projectsActivation = [&](const talos_rt_static_fanout_entry &entry) {
      auto found = projectedWaits.find(entry.actor_slot);
      return found != projectedWaits.end() &&
             found->second == entry.continuation;
    };
    SmallVector<std::pair<APInt, APInt>> clockMasks(
        periodicClocks.size(), {APInt(ownerCount, 0), APInt(ownerCount, 0)});
    const bool conditionalViews = sharedPeriodic &&
                                  stateLayout.directSubscriberReads &&
                                  !stateLayout.retainContinuousHistory;
    SmallVector<std::pair<APInt, APInt>> sourceClockMasks;
    if (conditionalViews)
      sourceClockMasks.assign(periodicClocks.size(),
                              {APInt(ownerCount, 0), APInt(ownerCount, 0)});
    SmallVector<std::pair<APInt, APInt>> clockDirectMasks(
        periodicClocks.size(), {APInt(ownerCount, 0), APInt(ownerCount, 0)});
    // The first merged record of each owner bit.
    DenseMap<uint32_t, size_t> mergedIndexByBit;
    for (auto [index, record] : llvm::enumerate(mergedFragments))
      mergedIndexByBit.try_emplace(record.bit, index);
    llvm::StringSet<> readCaptureWrappers;
    if (conditionalViews)
      for (const auto &fragment : directFragments)
        if (fragment.readClockCaptureOnly)
          readCaptureWrappers.insert(fragment.wrapper);
    auto canDispatchClockOwnerDirectly = [&](uint32_t bit) {
      auto record = mergedIndexByBit.find(bit);
      if (record == mergedIndexByBit.end())
        return false;
      size_t index = record->second;
      // A deferred owner runs only after every Active owner of its pass; the
      // dispatcher selects it once nothing else is pending. A member of an
      // Active handoff's selection waits for its lower-ranked members there.
      if (mergedExecutors[index].empty() || bit >= firstDeferredBit ||
          (index < handoffPredecessorMasks.size() &&
           !handoffPredecessorMasks[index].isZero()))
        return false;
      if (vpi.requiresPublicationGuards() && !vpi.allowsWrite())
        return conditionalViews && ownerSubsumptionMasks[index].isZero() &&
               readCaptureWrappers.contains(mergedExecutors[index]);
      LLVM::LLVMFuncOp executor =
          executorSymbols->lookup<LLVM::LLVMFuncOp>(mergedExecutors[index]);
      // A fractured checkpoint owner can share the direct prefix with an
      // infallible owner because the prefix checks its status before any
      // downstream owner executes. Convergence owners must consume their ready
      // bit before execution
      // so self-publication survives and drives the next fixpoint iteration;
      // the straight-line clock bypass deliberately clears after execution.
      // Coincident clocks OR into the shared direct-ready mask and the owner
      // table is traversed once, so one outlined module-instance body still
      // executes exactly once in a multi-clock slot.
      bool directStatus =
          executor &&
          (::talos::schedule::has<schedule::metadata::evalInfallible>(
               executor) ||
           ::talos::schedule::has<schedule::metadata::evalCheckpointSafe>(
               executor));
      return directStatus &&
             !::talos::schedule::has<schedule::metadata::evalTier2Convergence>(
                 executor);
    };
    auto periodicBitTouchesFanout =
        [](uint64_t bit, const talos_rt_static_fanout_entry &fanout) {
          if (fanout.bit_width == 0 || fanout.low_bit > bit ||
              bit - fanout.low_bit >= fanout.bit_width)
            return false;
          return fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
                 fanout.low_bit == bit;
        };
    for (auto [clockIndex, clock] : llvm::enumerate(periodicClocks)) {
      auto clockState = clock.getStaticState();
      const auto *bound = stateLayout.findBound(clockState);
      if (!bound || clock.getBitOffset() < bound->offset ||
          clock.getBitOffset() - bound->offset >= bound->width)
        continue;
      uint64_t localBit = clock.getBitOffset() - bound->offset;
      for (uint32_t fanoutIndex : fanoutIndicesOf(clock.getStaticState())) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
            !periodicBitTouchesFanout(localBit, fanout) ||
            fanout.kernel >= clockKernels.size())
          continue;
        uint32_t owner = periodicOwnerBits[fanoutIndex] == UINT32_MAX
                             ? fanout.merged_bit
                             : periodicOwnerBits[fanoutIndex];
        if (conditionalViews) {
          auto &[rising, falling] = sourceClockMasks[clockIndex];
          if (fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
              fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
              fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
            rising.setBit(owner);
          if (fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
              fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
              fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
            falling.setBit(owner);
        }
        if (projectsActivation(fanout))
          continue;
        auto &masks = canDispatchClockOwnerDirectly(owner)
                          ? clockDirectMasks[clockIndex]
                          : clockMasks[clockIndex];
        auto &[rising, falling] = masks;
        if (fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          rising.setBit(owner);
        if (fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          falling.setBit(owner);
      }
    }
    for (const NativePeriodicAlias &alias : periodicAliases) {
      auto clock = llvm::find_if(periodicClocks, [&](const auto &candidate) {
        return candidate.getStaticState() == alias.getSourceStaticState() &&
               candidate.getBitOffset() == alias.getSourceBitOffset();
      });
      if (clock == periodicClocks.end())
        continue;
      size_t clockIndex = static_cast<size_t>(clock - periodicClocks.begin());
      const auto *targetBound =
          stateLayout.findBound(alias.getTargetStaticState());
      if (!targetBound || alias.getTargetBitOffset() < targetBound->offset ||
          alias.getTargetBitOffset() - targetBound->offset >=
              targetBound->width)
        continue;
      uint64_t targetLocalBit =
          alias.getTargetBitOffset() - targetBound->offset;
      for (uint32_t fanoutIndex :
           fanoutIndicesOf(alias.getTargetStaticState())) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanoutRoute(fanout) == TALOS_RT_FANOUT_RUNTIME ||
            fanoutRoute(fanout) == TALOS_RT_FANOUT_PERIODIC_ALIAS ||
            projectsActivation(fanout) ||
            !periodicBitTouchesFanout(targetLocalBit, fanout) ||
            fanout.kernel >= clockKernels.size())
          continue;
        uint32_t owner = periodicOwnerBits[fanoutIndex] == UINT32_MAX
                             ? fanout.merged_bit
                             : periodicOwnerBits[fanoutIndex];
        auto &masks = canDispatchClockOwnerDirectly(owner)
                          ? clockDirectMasks[clockIndex]
                          : clockMasks[clockIndex];
        auto &[rising, falling] = masks;
        if (fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          rising.setBit(owner);
        if (fanout.edge == TALOS_RT_WAIT_EDGE_CHANGE ||
            fanout.edge == TALOS_RT_WAIT_EDGE_BOTH ||
            fanout.edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          falling.setBit(owner);
      }
    }

    Value nextEdges =
        entryAlloca(builder, location, i64, periodicClocks.size(), 8);
    Type controlType = LLVM::LLVMStructType::getLiteral(
        context, {pointer, pointer, i64, pointer});
    Value control = entryAlloca(builder, location, controlType, 1, 8);
    Value nodes =
        LLVM::AddressOfOp::create(builder, location, pointer, nodesName);
    Value clocks = LLVM::AddressOfOp::create(builder, location, pointer,
                                             "__talos_periodic_clock_plan_v1");
    LLVM::StoreOp::create(
        builder, location, runEntry->getArgument(0),
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointMutableStateName),
        8);
    Value aliases =
        periodicAliases.empty()
            ? LLVM::ZeroOp::create(builder, location, pointer).getResult()
            : LLVM::AddressOfOp::create(builder, location, pointer,
                                        periodicAliasesName)
                  .getResult();
    SmallVector<Value> prepareArgs{
        runEntry->getArgument(1),
        nodes,
        llvmConstant(builder, location, i32, executableNodes.size()),
        clocks,
        llvmConstant(builder, location, i32, periodicClocks.size()),
        aliases,
        llvmConstant(builder, location, i32, periodicAliases.size()),
        nextEdges,
        control};
    Value viewFlag, useViews;
    auto entry = NativeRuntimeEntry::SchedulerPreparePeriodicAot;
    if (conditionalViews) {
      entry = NativeRuntimeEntry::PrepareReadPeriodic;
      declareNativeRuntime(module, entry);
      declareNativeRuntime(module, NativeRuntimeEntry::PublishReadClock);
      viewFlag = entryAlloca(builder, location, i32, 1, 4);
      prepareArgs.push_back(viewFlag);
    }
    Value prepareStatus =
        LLVM::CallOp::create(builder, location, TypeRange{i32},
                             getNativeRuntimeCallee(context, entry),
                             prepareArgs)
            .getResult();
    if (viewFlag) {
      Value selected =
          LLVM::LoadOp::create(builder, location, i32, viewFlag, 4);
      useViews = arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ne, selected,
                                       llvmConstant(builder, location, i32, 0));
    }

    Value prepared = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));

    Block *preparedEntry = new Block;
    Block *promote = new Block;
    Block *loop = new Block;
    Block *step = new Block;
    Block *dispatchStep = new Block;
    Block *executeStep = new Block;
    Block *drainSlot = sharedPeriodic ? new Block : nullptr;
    Block *runtimeSlot = sharedPeriodic ? new Block : nullptr;
    if (sharedPeriodic) {
      run.getBody().push_back(drainSlot);
      run.getBody().push_back(runtimeSlot);
    }
    Block *silentFall = nullptr;
    Block *advanceSilentFall = nullptr;
    Block *afterStep = new Block;
    Block *handoff = new Block;
    Block *executeCheckpoint = new Block;
    Block *prepareFailed = new Block;
    Block *prepareUnavailable = new Block;
    Block *runFallbackNodes = new Block;
    Block *executePrepareCheckpoint = new Block;
    Block *returnFromHandoff = new Block;
    Block *failed = new Block;
    run.getBody().push_back(preparedEntry);
    run.getBody().push_back(promote);
    run.getBody().push_back(loop);
    run.getBody().push_back(step);
    run.getBody().push_back(dispatchStep);
    run.getBody().push_back(executeStep);
    APInt directOwnerMask(ownerCount, 0);
    for (const auto &[rising, falling] : clockDirectMasks)
      directOwnerMask |= rising | falling;
    SmallVector<unsigned> directOwnerRecords;
    for (auto [index, record] : llvm::enumerate(mergedFragments))
      if (directOwnerMask[record.bit])
        directOwnerRecords.push_back(static_cast<unsigned>(index));
    auto directOwnerNeedsStatusCheck = [&](unsigned recordIndex) {
      auto mayTerminate = [&](StringRef symbol) {
        LLVM::LLVMFuncOp executor =
            symbol.empty() ? LLVM::LLVMFuncOp{}
                           : executorSymbols->lookup<LLVM::LLVMFuncOp>(symbol);
        return executor &&
               ::talos::schedule::has<schedule::metadata::evalMayTerminate>(
                   executor);
      };
      return mayTerminate(mergedExecutors[recordIndex]) ||
             mayTerminate(mergedTwoStateExecutors[recordIndex]);
    };
    // With no runtime observer of a source or its aliases, an edge which
    // produces no generated ingress needs only its physical clock update.
    // Keep those updates in calendar order: another domain may sample the
    // clock level even when it has no sensitivity to that edge.
    bool canSkipSilentSlot =
        llvm::none_of(
            periodicClocks,
            [&](const NativePeriodicClock &clock) {
              return staticFanoutPlan.runtimeTransitionStates.contains(
                  clock.getStaticState());
            }) &&
        llvm::none_of(periodicAliases, [&](const NativePeriodicAlias &alias) {
          return staticFanoutPlan.runtimeTransitionStates.contains(
              alias.getTargetStaticState());
        });
    bool postponedHooks = ::talos::schedule::has<
        ::talos::schedule::Field::EvalPostponedObservers>(module);
    bool canCompressSilentFall =
        !sharedPeriodic && periodicClocks.size() == 1 &&
        clockMasks.front().second == 0 &&
        clockDirectMasks.front().second == 0 && canSkipSilentSlot;
    if (canCompressSilentFall) {
      silentFall = new Block;
      advanceSilentFall = new Block;
      run.getBody().push_back(silentFall);
      run.getBody().push_back(advanceSilentFall);
    }
    run.getBody().push_back(afterStep);
    run.getBody().push_back(handoff);
    run.getBody().push_back(executeCheckpoint);
    run.getBody().push_back(prepareFailed);
    run.getBody().push_back(prepareUnavailable);
    run.getBody().push_back(runFallbackNodes);
    run.getBody().push_back(executePrepareCheckpoint);
    run.getBody().push_back(returnFromHandoff);
    run.getBody().push_back(failed);
    afterStep->addArgument(i32, location);
    handoff->addArgument(i32, location);
    returnFromHandoff->addArgument(i32, location);
    cf::CondBranchOp::create(builder, location, prepared, preparedEntry,
                             ValueRange{}, prepareFailed, ValueRange{});

    builder.setInsertionPointToStart(preparedEntry);
    bool forcedTwoState =
        ::talos::schedule::has<::talos::schedule::Field::EvalForceTwoState>(
            module);
    if (forcedTwoState)
      LLVM::MemsetOp::create(
          builder, location,
          detail::createStatePlaneAddress(builder, location,
                                          schedule::StatePlane::Unknown),
          llvmConstant(builder, location, builder.getI8Type(), 0),
          llvmConstant(builder, location, i64, (stateLayout.bitCount + 7) / 8),
          /*isVolatile=*/false);
    // Pointer fields have target-dependent offsets (0/4/8 on wasm32,
    // 0/8/16 on x86_64). Use the same struct type as the out-parameter alloca.
    Value preparedTerminationAddress = LLVM::LoadOp::create(
        builder, location, pointer,
        fieldGEP(builder, location, control, controlType, 1), 0);
    // Continue at `next` after a direct owner that returned `status`. A
    // generated $finish or $fatal only requests termination and returns OK
    // (IEEE 1800-2023 20.2, 20.10), so after an owner that may terminate the
    // loop also polls the termination word: no further owner runs and the
    // slot is not collected. The runtime runs the final procedures (9.2.3).
    auto continueAfterDirectOwner = [&](Value status, Block *next,
                                        bool pollTermination) {
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, status,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      if (!pollTermination) {
        cf::CondBranchOp::create(builder, location, ok, next, ValueRange{},
                                 afterStep, ValueRange{status});
        return;
      }
      Block *poll = new Block;
      run.getBody().push_back(poll);
      cf::CondBranchOp::create(builder, location, ok, poll, ValueRange{},
                               afterStep, ValueRange{status});
      builder.setInsertionPointToStart(poll);
      Value requested = LLVM::LoadOp::create(builder, location, i32,
                                             preparedTerminationAddress, 4);
      Value running = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, requested,
          llvmConstant(builder, location, i32, 0));
      cf::CondBranchOp::create(
          builder, location, running, next, ValueRange{}, afterStep,
          ValueRange{
              llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE)});
    };
    // Control addresses are stable across shared slot drains. The exclusive
    // loop also has an immutable deadline; the shared loop reloads that field
    // after runtime continuations install new timed waits.
    Value preparedTimeAddress = LLVM::LoadOp::create(
        builder, location, pointer,
        fieldGEP(builder, location, control, controlType, 0), 0);
    Value preparedDeadline = LLVM::LoadOp::create(
        builder, location, i64,
        fieldGEP(builder, location, control, controlType, 2), 8);
    // IEEE 1800-2023 4.4.2.9, 21.7: an open value change dump records each
    // slot's changes at the slot's own time. While the runtime's postponed
    // byte is set, every slot this loop owns ends in the runtime's hook; a
    // design without dump tasks never opens a file and carries no hook.
    Value postponedHooksAddress;
    if (postponedHooks)
      postponedHooksAddress = LLVM::LoadOp::create(
          builder, location, pointer,
          fieldGEP(builder, location, control, controlType, 3), 0);
    auto loadPostponedHooks = [&] {
      Value hooks = LLVM::LoadOp::create(builder, location, builder.getI8Type(),
                                         postponedHooksAddress, 1);
      return arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, hooks,
          llvmConstant(builder, location, builder.getI8Type(), 0));
    };
    // Only design dump tasks arm the byte, and the exclusive loop runs no
    // runtime work without returning first (every handoff and checkpoint
    // leaves `run`; dump tasks always run at a runtime checkpoint, see
    // NativeSchedulePasses.cpp admitActor), so it reads the byte once per
    // entry: a loop-invariant test instead of a load at each slot end. Only the
    // hook itself can clear the byte meanwhile (the last file closed); the loop
    // then leaves, and the runtime re-enters it with a transient handoff. The
    // shared loop drains runtime work, which may arm or clear it, every slot.
    Value entryPostponedHooks;
    // A guarded read owner can enqueue a source NBA inside the clock loop.
    // Its same-slot drain can arm and clear the byte without leaving run_until.
    if (postponedHooks && !sharedPeriodic &&
        !(vpi.requiresPublicationGuards() && !vpi.allowsWrite()))
      entryPostponedHooks = loadPostponedHooks();
    // Direct periodic forwarding elides checkpoint-only driver writes in the
    // hot loop. Reconstruct both canonical planes before runtime callbacks,
    // the end-of-slot dump or asynchronous Tier-2 intervention observe them.
    auto reconstructAliasDrivers = [&] {
      // Shared read execution maintains both the physical contribution and
      // resolved value. An unprojected edge may have stopped before its copy.
      if (conditionalViews)
        return;
      constexpr auto stateUnknown = schedule::StatePlane::Unknown;
      constexpr auto handoffState = schedule::StatePlane::Value;
      for (const NativePeriodicAlias &alias : periodicAliases) {
        auto source = llvm::find_if(periodicClocks, [&](const auto &clock) {
          return clock.getStaticState() == alias.getSourceStaticState() &&
                 clock.getBitOffset() == alias.getSourceBitOffset();
        });
        if (source == periodicClocks.end())
          continue;
        Value sourceByte =
            schedule::NativeStateLoadOp::create(
                builder, location, builder.getI8Type(), handoffState, Value{},
                source->getBitOffset() / 8, 1)
                ->getResult(0);
        uint8_t sourceMask = uint8_t{1} << (source->getBitOffset() % 8);
        Value sourceBits = arith::AndIOp::create(
            builder, location, sourceByte,
            llvmConstant(builder, location, builder.getI8Type(), sourceMask));
        Value sourceSet = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, sourceBits,
            llvmConstant(builder, location, builder.getI8Type(), 0));
        Value driverByte =
            schedule::NativeStateLoadOp::create(
                builder, location, builder.getI8Type(), handoffState, Value{},
                alias.getDriverBitOffset() / 8, 1)
                ->getResult(0);
        uint8_t driverMask = uint8_t{1} << (alias.getDriverBitOffset() % 8);
        Value driverSet = arith::OrIOp::create(
            builder, location, driverByte,
            llvmConstant(builder, location, builder.getI8Type(), driverMask));
        Value driverValue = arith::SelectOp::create(
            builder, location, sourceSet, driverSet,
            arith::AndIOp::create(
                builder, location, driverByte,
                llvmConstant(builder, location, builder.getI8Type(),
                             static_cast<uint8_t>(~driverMask))));
        schedule::NativeStateStoreOp::create(builder, location, driverValue,
                                             handoffState, Value{},
                                             alias.getDriverBitOffset() / 8, 1);
        Value driverUnknown =
            schedule::NativeStateLoadOp::create(
                builder, location, builder.getI8Type(), stateUnknown, Value{},
                alias.getDriverBitOffset() / 8, 1)
                ->getResult(0);
        schedule::NativeStateStoreOp::create(
            builder, location,
            arith::AndIOp::create(
                builder, location, driverUnknown,
                llvmConstant(builder, location, builder.getI8Type(),
                             static_cast<uint8_t>(~driverMask))),
            stateUnknown, Value{}, alias.getDriverBitOffset() / 8, 1);
      }
    };
    auto postponedHooksActive = [&]() -> Value {
      return entryPostponedHooks ? entryPostponedHooks : loadPostponedHooks();
    };
    // End the current slot, then continue at `next`. The shared loop keeps
    // its forwarding drivers current; the exclusive one restores them first.
    // `skip`, tested only once the byte is set, defers the slot's end.
    auto emitPostponedSlot = [&](Block *next,
                                 llvm::function_ref<Value()> skip = {}) {
      Block *runHooks = new Block;
      run.getBody().push_back(runHooks);
      cf::CondBranchOp::create(builder, location, postponedHooksActive(),
                               runHooks, ValueRange{}, next, ValueRange{});
      builder.setInsertionPointToStart(runHooks);
      if (skip) {
        Block *endSlot = new Block;
        run.getBody().push_back(endSlot);
        cf::CondBranchOp::create(builder, location, skip(), next, ValueRange{},
                                 endSlot, ValueRange{});
        builder.setInsertionPointToStart(endSlot);
      }
      if (!sharedPeriodic)
        reconstructAliasDrivers();
      Value status =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerPostponedSlotAot),
              ValueRange{runEntry->getArgument(1)})
              .getResult();
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, status,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      if (!entryPostponedHooks) {
        cf::CondBranchOp::create(builder, location, ok, next, ValueRange{},
                                 afterStep, ValueRange{status});
        return;
      }
      // The hook closed the last dump file: stop testing the stale entry
      // value. Leave as a transient handoff; the next entry reads zero.
      Block *stillArmed = new Block;
      run.getBody().push_back(stillArmed);
      cf::CondBranchOp::create(builder, location, ok, stillArmed, ValueRange{},
                               afterStep, ValueRange{status});
      builder.setInsertionPointToStart(stillArmed);
      cf::CondBranchOp::create(
          builder, location, loadPostponedHooks(), next, ValueRange{},
          afterStep,
          ValueRange{
              llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE)});
    };
    Value terminationSlot = LLVM::AddressOfOp::create(
        builder, location, pointer, periodicTerminationName);
    LLVM::StoreOp::create(builder, location, preparedTerminationAddress,
                          terminationSlot, 8);
    LLVM::StoreOp::create(builder, location, runEntry->getArgument(1),
                          LLVM::AddressOfOp::create(builder, location, pointer,
                                                    terminationContextName),
                          8);
    Value preparedTermination = LLVM::LoadOp::create(
        builder, location, i32, preparedTerminationAddress, 4);
    Value alreadyStopping = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, preparedTermination,
        llvmConstant(builder, location, i32, 0));
    Value enterHotLoop = arith::XOrIOp::create(
        builder, location, alreadyStopping,
        llvmConstant(builder, location, builder.getI1Type(), 1));
    // From here on, allocation leaves reclamation to designated collection
    // points: those of this loop and the runtime's own slot boundaries.
    LLVM::CallOp::create(
        builder, location, TypeRange{i32},
        getNativeRuntimeCallee(context, NativeRuntimeEntry::GcDesignate),
        ValueRange{runEntry->getArgument(1)});
    cf::CondBranchOp::create(builder, location, enterHotLoop, promote,
                             ValueRange{}, handoff,
                             ValueRange{llvmConstant(builder, location, i32,
                                                     TALOS_RT_AOT_CHECKPOINT)});

    builder.setInsertionPointToStart(promote);
    // Close the handoff slot before the loop advances time; a shared loop
    // seeding initial owners closes it in its drain instead.
    Block *promoted = loop;
    auto promotedSlotEnd = [&] {
      if (postponedHooks && promoted == loop) {
        promoted = new Block;
        run.getBody().push_back(promoted);
      }
      return promoted;
    };
    // Synthetic region kernels do not have a source coroutine whose initial
    // activation can run during bootstrap. Seed exactly those combinational
    // owners once; clocked and ordinary always-process bodies were already
    // evaluated by the generic time-zero drain and must not be replayed.
    APInt initialMask(ownerCount, 0);
    llvm::StringMap<SmallVector<unsigned, 1>> directsByWrapper;
    for (auto [index, direct] : llvm::enumerate(directFragments))
      directsByWrapper[direct.wrapper].push_back(index);
    for (auto [index, executor] : llvm::enumerate(mergedExecutors)) {
      auto candidates = directsByWrapper.find(executor);
      if (candidates == directsByWrapper.end())
        continue;
      auto direct = llvm::find_if(
          candidates->second, [&, &index = index](unsigned candidate) {
            return directFragments[candidate].actorSlot ==
                       mergedFragments[index].actor_slot &&
                   directFragments[candidate].continuation ==
                       mergedFragments[index].continuation;
          });
      if (direct != candidates->second.end() &&
          directFragments[*direct].initialActivation)
        initialMask.setBit(mergedFragments[index].bit);
    }
    if (initialMask != 0) {
      updateReadyMask(builder, location, schedule::ReadySet::Ingress,
                      readyLayout, initialMask);
      // Re-establish combinational quiescence before the first generated
      // clock edge. The runtime cold prefix may end immediately after a
      // clocked reset continuation; deferring these level-sensitive owners
      // until the first edge lets clocked logic sample stale canonical nets.
      Value initialStatus =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              SymbolRefAttr::get(context, evalDispatchName),
              ValueRange{runEntry->getArgument(0), runEntry->getArgument(1)})
              .getResult();
      Value initialized = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, initialStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, initialized,
                               sharedPeriodic ? drainSlot : promotedSlotEnd(),
                               ValueRange{}, afterStep,
                               ValueRange{initialStatus});
    } else {
      cf::BranchOp::create(builder, location, promotedSlotEnd());
    }
    if (promoted != loop) {
      builder.setInsertionPointToStart(promoted);
      emitPostponedSlot(loop);
    }

    builder.setInsertionPointToStart(loop);
    Value nextTime = LLVM::LoadOp::create(builder, location, i64, nextEdges, 8);
    for (uint32_t index = 1; index != periodicClocks.size(); ++index) {
      Value candidate =
          LLVM::LoadOp::create(builder, location, i64,
                               byteGEP(builder, location, nextEdges,
                                       uint64_t{index} * sizeof(uint64_t)),
                               8);
      Value earlier = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ult, candidate, nextTime);
      nextTime = arith::SelectOp::create(builder, location, earlier, candidate,
                                         nextTime);
    }
    // Runtime continuations can install a new positive delay while the clock
    // bindings stay installed. Reload its exact deadline (LRM 9.4.1).
    Value runtimeDeadline = preparedDeadline;
    if (sharedPeriodic)
      runtimeDeadline = LLVM::LoadOp::create(
          builder, location, i64,
          fieldGEP(builder, location, control, controlType, 2), 8);
    Value runtimeDue = arith::CmpIOp::create(
        builder, location,
        sharedPeriodic ? arith::CmpIPredicate::ult : arith::CmpIPredicate::ule,
        runtimeDeadline, nextTime);
    step->addArgument(i64, location);
    if (sharedPeriodic) {
      cf::CondBranchOp::create(builder, location, runtimeDue, runtimeSlot,
                               ValueRange{}, step, ValueRange{nextTime});
      builder.setInsertionPointToStart(runtimeSlot);
      LLVM::StoreOp::create(builder, location, runtimeDeadline,
                            preparedTimeAddress, 8);
      cf::BranchOp::create(builder, location, drainSlot);
    } else {
      cf::CondBranchOp::create(
          builder, location, runtimeDue, handoff,
          ValueRange{llvmConstant(builder, location, i32,
                                  TALOS_RT_AOT_TIMED_CHECKPOINT)},
          step, ValueRange{nextTime});
    }

    // Designated collection points: between time slots no activation runs, so
    // the heap may reclaim there (IEEE 1800-2023 8.29 leaves the timing of
    // reclamation to the implementation). Every clock edge and every slot end
    // gets one; schedule-thin-gc-collections keeps one per clock cycle.
    auto emitCollection = [&](Block *next, Value edge,
                              std::optional<unsigned> clockIndex,
                              uint64_t period, bool posedge) {
      auto collection = schedule::NativeGCCollectOp::create(
          builder, location, i32, runEntry->getArgument(1), edge,
          clockIndex ? builder.getI32IntegerAttr(*clockIndex) : IntegerAttr(),
          clockIndex ? builder.getI64IntegerAttr(period) : IntegerAttr(),
          posedge ? builder.getUnitAttr() : UnitAttr());
      Value collected = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, collection.getStatus(),
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, collected, next, ValueRange{},
                               afterStep, ValueRange{collection.getStatus()});
    };
    auto emitEdgeCollection = [&](Value edge, unsigned clockIndex,
                                  uint64_t period, bool posedge) {
      // Keep the continuation next to its block, in loop order.
      Block *next = new Block;
      run.getBody().getBlocks().insert(
          std::next(Region::iterator(builder.getInsertionBlock())), next);
      emitCollection(next, edge, clockIndex, period, posedge);
      builder.setInsertionPointToStart(next);
    };

    builder.setInsertionPointToStart(step);
    if (sharedPeriodic) {
      auto capture = makePeriodicSampleCopy(module, stateLayout.bitCount);
      if (mlir::failed(capture))
        return mlir::failure();
      SmallVector<Value> args{runEntry->getArgument(1), step->getArgument(0)};
      StringRef enter =
          getNativeRuntimeSymbol(NativeRuntimeEntry::SchedulerEnterPeriodicAot);
      if (*capture) {
        enter = getNativeRuntimeSymbol(
            NativeRuntimeEntry::SchedulerEnterSampledPeriodicAot);
        args.push_back(LLVM::AddressOfOp::create(
            builder, location, pointer, "__talos_execution_descriptor_v1"));
        args.push_back(LLVM::AddressOfOp::create(builder, location, pointer,
                                                 (*capture).getSymName()));
      }
      Value entered =
          LLVM::CallOp::create(builder, location, TypeRange{i32},
                               SymbolRefAttr::get(context, enter), args)
              .getResult();
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, entered,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      Block *toggle = new Block;
      run.getBody().push_back(toggle);
      cf::CondBranchOp::create(builder, location, ok, toggle, ValueRange{},
                               afterStep, ValueRange{entered});
      builder.setInsertionPointToStart(toggle);
    } else {
      LLVM::StoreOp::create(builder, location, step->getArgument(0),
                            preparedTimeAddress, 8);
    }
    Value hasIngress = llvmConstant(builder, location, builder.getI1Type(), 0);
    SmallVector<Value> directReady(allOwners.getNumWords(),
                                   llvmConstant(builder, location, i64, 0));
    constexpr auto stateValue = schedule::StatePlane::Value;
    auto recordClockCoverage = [&](const NativePeriodicClock &clock,
                                   Value enabled) {
      if (clock.getCoveragePoints().empty())
        return;
      Value flag = arith::ExtUIOp::create(builder, location, i32, enabled);
      for (uint64_t point : clock.getCoveragePoints())
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(context,
                                   NativeRuntimeEntry::CoveragePointHit),
            ValueRange{runEntry->getArgument(1),
                       llvmConstant(builder, location, i64, point), flag});
    };
    auto publishRuntimeClockBit = [&](uint32_t staticState,
                                      uint64_t absoluteBit, Value oldSet,
                                      Value newSet) -> LogicalResult {
      if (!staticFanoutPlan.runtimeTransitionStates.contains(staticState))
        return success();
      const auto *bound = stateLayout.findBound(staticState);
      if (!bound || absoluteBit < bound->offset ||
          absoluteBit - bound->offset >= bound->width)
        return module.emitError(
            "runtime-owned periodic observer has an invalid static root");
      Value oldValue = arith::ExtUIOp::create(builder, location, i64, oldSet);
      Value newValue = arith::ExtUIOp::create(builder, location, i64, newSet);
      if (sharedPeriodic && !periodicAliases.empty()) {
        StringRef publication =
            staticFanoutPlan.runtimeRoutedTransitionStates.contains(staticState)
                ? getNativeRuntimeSymbol(
                      NativeRuntimeEntry::SchedulerPeriodicRoutedTransition)
                : getNativeRuntimeSymbol(
                      NativeRuntimeEntry::SchedulerPeriodicTransition);
        getOrDeclareGeneratedFunction(module, publication,
                                      LLVM::LLVMVoidType::get(context),
                                      {pointer, i32, i64, i64, i64});
        LLVM::CallOp::create(
            builder, location, TypeRange{},
            SymbolRefAttr::get(context, publication),
            ValueRange{runEntry->getArgument(1),
                       llvmConstant(builder, location, i32, staticState),
                       llvmConstant(builder, location, i64,
                                    absoluteBit - bound->offset),
                       oldValue, newValue});
        return success();
      }
      LLVM::CallOp::create(
          builder, location, TypeRange{},
          getNativeRuntimeCallee(context,
                                 NativeRuntimeEntry::SchedulerStaticTransition),
          ValueRange{
              runEntry->getArgument(1),
              llvmConstant(builder, location, i32, staticState),
              llvmConstant(builder, location, i64, absoluteBit - bound->offset),
              llvmConstant(builder, location, i64, 1), oldValue,
              llvmConstant(builder, location, i64, 0), newValue,
              llvmConstant(builder, location, i64, 0)});
      return success();
    };
    for (auto [clockIndex, clock] : llvm::enumerate(periodicClocks)) {
      Value edgeAddress = byteGEP(builder, location, nextEdges,
                                  uint64_t{clockIndex} * sizeof(uint64_t));
      Value edge = LLVM::LoadOp::create(builder, location, i64, edgeAddress, 8);
      // Inactive domains do not touch clock/alias storage or ready words.
      // Carry the accumulated owner masks across this branch so coincident
      // clocks still union their ingress before any Active owner executes.
      Block *afterClock = nullptr;
      if (periodicClocks.size() != 1) {
        Block *toggleClock = new Block;
        afterClock = new Block;
        run.getBody().push_back(toggleClock);
        run.getBody().push_back(afterClock);
        afterClock->addArgument(builder.getI1Type(), location);
        for (unsigned word = 0; word != directReady.size(); ++word)
          afterClock->addArgument(i64, location);
        SmallVector<Value> unchanged{hasIngress};
        llvm::append_range(unchanged, directReady);
        Value due =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  edge, step->getArgument(0));
        cf::CondBranchOp::create(builder, location, due, toggleClock,
                                 ValueRange{}, afterClock, unchanged);
        builder.setInsertionPointToStart(toggleClock);
      }
      Value due = llvmConstant(builder, location, builder.getI1Type(), 1);
      Value noOverflow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, edge,
          llvmConstant(builder, location, i64,
                       UINT64_MAX - clock.getHalfPeriod()));
      Value advancedCandidate = arith::AddIOp::create(
          builder, location, edge,
          llvmConstant(builder, location, i64, clock.getHalfPeriod()));
      Value advanced = arith::SelectOp::create(
          builder, location, noOverflow, advancedCandidate,
          llvmConstant(builder, location, i64, UINT64_MAX));
      LLVM::StoreOp::create(
          builder, location,
          arith::SelectOp::create(builder, location, due, advanced, edge),
          edgeAddress, 8);

      Value oldByte = schedule::NativeStateLoadOp::create(
                          builder, location, builder.getI8Type(), stateValue,
                          Value{}, clock.getBitOffset() / 8, 1)
                          ->getResult(0);
      uint8_t bitMask = uint8_t{1} << (clock.getBitOffset() % 8);
      Value oldBits = arith::AndIOp::create(
          builder, location, oldByte,
          llvmConstant(builder, location, builder.getI8Type(), bitMask));
      Value oldSet = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, oldBits,
          llvmConstant(builder, location, builder.getI8Type(), 0));
      Value toggled = arith::XOrIOp::create(
          builder, location, oldByte,
          llvmConstant(builder, location, builder.getI8Type(), bitMask));
      schedule::NativeStateStoreOp::create(
          builder, location,
          arith::SelectOp::create(builder, location, due, toggled, oldByte),
          stateValue, Value{}, clock.getBitOffset() / 8, 1);
      Value newSet = arith::SelectOp::create(
          builder, location, due,
          arith::XOrIOp::create(
              builder, location, oldSet,
              llvmConstant(builder, location, builder.getI1Type(), 1)),
          oldSet);
      uint64_t period = clock.getHalfPeriod() > UINT64_MAX / 2
                            ? UINT64_MAX
                            : clock.getHalfPeriod() * 2;
      emitEdgeCollection(arith::AndIOp::create(builder, location, due, newSet),
                         clockIndex, period, /*posedge=*/true);
      emitEdgeCollection(arith::AndIOp::create(builder, location, due, oldSet),
                         clockIndex, period, /*posedge=*/false);
      recordClockCoverage(clock, due);
      Block *afterViews = nullptr;
      if (conditionalViews) {
        Block *project = new Block, *original = new Block;
        afterViews = new Block;
        run.getBody().push_back(project);
        run.getBody().push_back(original);
        run.getBody().push_back(afterViews);
        cf::CondBranchOp::create(builder, location, useViews, project,
                                 original);
        builder.setInsertionPointToStart(original);
        const auto *bound = stateLayout.findBound(clock.getStaticState());
        if (!bound || clock.getBitOffset() < bound->offset ||
            clock.getBitOffset() - bound->offset >= bound->width)
          return module.emitError("invalid readable primary clock range");
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeSymbol(NativeRuntimeEntry::PublishReadClock),
                ValueRange{
                    runEntry->getArgument(1),
                    llvmConstant(builder, location, i32, clock.getActorSlot()),
                    llvmConstant(builder, location, i32,
                                 clock.getStaticState()),
                    llvmConstant(builder, location, i64,
                                 clock.getBitOffset() - bound->offset),
                    arith::ExtUIOp::create(builder, location, i64, oldSet),
                    arith::ExtUIOp::create(builder, location, i64, newSet),
                    llvmConstant(builder, location, i32,
                                 staticFanoutPlan.runtimeTransitionStates
                                     .contains(clock.getStaticState()))})
                .getResult();
        Value ok = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, status,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        cf::CondBranchOp::create(builder, location, ok, afterViews,
                                 ValueRange{}, afterStep, ValueRange{status});
        builder.setInsertionPointToStart(project);
      }
      if (mlir::failed(publishRuntimeClockBit(
              clock.getStaticState(), clock.getBitOffset(), oldSet, newSet)))
        return failure();

      bool compactViews = sharedPeriodic && stateLayout.directSubscriberReads &&
                          !stateLayout.retainContinuousHistory &&
                          periodicAliases.size() >= 16;
      llvm::MapVector<uint64_t, uint8_t> viewBytes;
      unsigned viewRun = 0;
      size_t domainIndex = clockIndex;
      auto flushViews = [&] {
        if (!viewBytes.empty()) {
          emitClockViewRun(builder, module, location,
                           Twine("__talos_clock_view_bytes_") +
                               Twine(domainIndex) + "_" + Twine(viewRun++),
                           newSet, viewBytes);
          viewBytes.clear();
        }
      };
      for (const NativePeriodicAlias &alias : periodicAliases) {
        if (alias.getSourceStaticState() != clock.getStaticState() ||
            alias.getSourceBitOffset() != clock.getBitOffset())
          continue;
        // The forwarding driver's canonical plane is not consumed inside the
        // closed generated loop. Keep the resolved net current for model
        // reads, and reconstruct the driver at a runtime/checkpoint handoff.
        // A shared periodic driver enters the runtime every slot, so it also
        // maintains the driver's projection before that slot's drain.
        SmallVector<uint64_t, 2> aliasBits{alias.getTargetBitOffset()};
        if (sharedPeriodic &&
            alias.getDriverBitOffset() != alias.getTargetBitOffset())
          aliasBits.push_back(alias.getDriverBitOffset());
        if (compactViews && !staticFanoutPlan.runtimeTransitionStates.contains(
                                alias.getTargetStaticState())) {
          for (uint64_t bit : aliasBits)
            viewBytes[bit / 8] |= uint8_t{1} << (bit % 8);
          continue;
        }
        flushViews();
        for (uint64_t bitOffset : aliasBits) {
          Value aliasOld = schedule::NativeStateLoadOp::create(
                               builder, location, builder.getI8Type(),
                               stateValue, Value{}, bitOffset / 8, 1)
                               ->getResult(0);
          uint8_t aliasMask = uint8_t{1} << (bitOffset % 8);
          Value aliasCleared = arith::AndIOp::create(
              builder, location, aliasOld,
              llvmConstant(builder, location, builder.getI8Type(),
                           static_cast<uint8_t>(~aliasMask)));
          Value aliasValue = arith::SelectOp::create(
              builder, location, oldSet, aliasCleared,
              arith::OrIOp::create(builder, location, aliasOld,
                                   llvmConstant(builder, location,
                                                builder.getI8Type(),
                                                aliasMask)));
          Value storedAlias = arith::SelectOp::create(builder, location, due,
                                                      aliasValue, aliasOld);
          schedule::NativeStateStoreOp::create(builder, location, storedAlias,
                                               stateValue, Value{},
                                               bitOffset / 8, 1);
          // Whether `byte` has the alias bit set.
          auto aliasBitSet = [&](Value byte) -> Value {
            Value bits = arith::AndIOp::create(builder, location, byte,
                                               llvmConstant(builder, location,
                                                            builder.getI8Type(),
                                                            aliasMask));
            return arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::ne, bits,
                llvmConstant(builder, location, builder.getI8Type(), 0));
          };
          Value aliasOldSet = aliasBitSet(aliasOld);
          Value aliasNewSet = aliasBitSet(storedAlias);
          if (bitOffset == alias.getTargetBitOffset() &&
              mlir::failed(publishRuntimeClockBit(alias.getTargetStaticState(),
                                                  bitOffset, aliasOldSet,
                                                  aliasNewSet)))
            return failure();
        }
      }

      flushViews();
      if (afterViews) {
        cf::BranchOp::create(builder, location, afterViews);
        builder.setInsertionPointToStart(afterViews);
      }
      const auto &[riseOwners, fallOwners] = clockMasks[clockIndex];
      for (unsigned word = 0; word != allOwners.getNumWords(); ++word) {
        uint64_t riseMask = ownerMaskWord(riseOwners, word);
        uint64_t fallMask = ownerMaskWord(fallOwners, word);
        uint64_t sourceRise =
            conditionalViews
                ? ownerMaskWord(sourceClockMasks[clockIndex].first, word)
                : riseMask;
        uint64_t sourceFall =
            conditionalViews
                ? ownerMaskWord(sourceClockMasks[clockIndex].second, word)
                : fallMask;
        if (!(riseMask | fallMask | sourceRise | sourceFall))
          continue;
        auto maskForEdge = [&](uint64_t rise, uint64_t fall) -> Value {
          Value falling = llvmConstant(builder, location, i64, fall);
          return arith::SelectOp::create(
              builder, location, oldSet, falling,
              llvmConstant(builder, location, i64, rise));
        };
        Value edgeMask = maskForEdge(riseMask, fallMask);
        if (riseMask != sourceRise || fallMask != sourceFall)
          edgeMask =
              arith::SelectOp::create(builder, location, useViews, edgeMask,
                                      maskForEdge(sourceRise, sourceFall));
        Value selected =
            arith::SelectOp::create(builder, location, due, edgeMask,
                                    llvmConstant(builder, location, i64, 0));
        hasIngress = arith::OrIOp::create(
            builder, location, hasIngress,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  selected,
                                  llvmConstant(builder, location, i64, 0)));
        updateEvalReadyWord(builder, location, schedule::ReadySet::Ingress,
                            readyLayout, word, selected);
      }
      const auto &[directRiseOwners, directFallOwners] =
          clockDirectMasks[clockIndex];
      for (unsigned word = 0; word != allOwners.getNumWords(); ++word) {
        uint64_t riseMask = ownerMaskWord(directRiseOwners, word);
        uint64_t fallMask = ownerMaskWord(directFallOwners, word);
        if (riseMask == 0 && fallMask == 0)
          continue;
        Value fall = llvmConstant(builder, location, i64, fallMask);
        Value edgeMask = arith::SelectOp::create(
            builder, location, oldSet, fall,
            llvmConstant(builder, location, i64, riseMask));
        Value selected =
            arith::SelectOp::create(builder, location, due, edgeMask,
                                    llvmConstant(builder, location, i64, 0));
        if (conditionalViews)
          selected =
              arith::SelectOp::create(builder, location, useViews, selected,
                                      llvmConstant(builder, location, i64, 0));
        directReady[word] = arith::OrIOp::create(builder, location,
                                                 directReady[word], selected);
        // The straight-line prefix can stop at a cold checkpoint before its
        // last owner. Keep unconsumed direct owners in the same-slot ready
        // set so the callback's coordinator can finish that edge. Each owner
        // clears only its own bit after execution below; an SSA-only mask
        // silently drops the suffix when control leaves run_until.
        updateEvalReadyWord(builder, location, schedule::ReadySet::Ingress,
                            readyLayout, word, selected);
        hasIngress = arith::OrIOp::create(
            builder, location, hasIngress,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  selected,
                                  llvmConstant(builder, location, i64, 0)));
      }
      if (afterClock) {
        SmallVector<Value> updated{hasIngress};
        llvm::append_range(updated, directReady);
        cf::BranchOp::create(builder, location, afterClock, updated);
        builder.setInsertionPointToStart(afterClock);
        hasIngress = afterClock->getArgument(0);
        for (unsigned word = 0; word != directReady.size(); ++word)
          directReady[word] = afterClock->getArgument(word + 1);
      }
    }
    // This also handles silent edges after checkpoint re-entry. All due
    // clocks and aliases have been updated before skipping dispatch, including
    // coincident edges; a later CDC consumer sees the correct physical levels.
    if (canSkipSilentSlot) {
      // A silent edge still changes its clock: it ends a slot of its own.
      Block *silentSlotEnd = loop;
      if (postponedHooks) {
        silentSlotEnd = new Block;
        run.getBody().push_back(silentSlotEnd);
      }
      cf::CondBranchOp::create(builder, location, hasIngress, dispatchStep,
                               ValueRange{}, silentSlotEnd, ValueRange{});
      if (silentSlotEnd != loop) {
        OpBuilder::InsertionGuard guard(builder);
        builder.setInsertionPointToStart(silentSlotEnd);
        // In the shared loop, runtime work due at this edge runs after it,
        // in the runtime slot drain, which then ends the slot; dumping here
        // would record a Postponed state before that slot's Active work
        // (4.4.2.9).
        auto runtimeAtEdge = [&]() -> Value {
          Value deadline = LLVM::LoadOp::create(
              builder, location, i64,
              fieldGEP(builder, location, control, controlType, 2), 8);
          return arith::CmpIOp::create(builder, location,
                                       arith::CmpIPredicate::ule, deadline,
                                       step->getArgument(0));
        };
        if (sharedPeriodic)
          emitPostponedSlot(loop, runtimeAtEdge);
        else
          emitPostponedSlot(loop);
      }
    } else {
      cf::BranchOp::create(builder, location, dispatchStep);
    }

    builder.setInsertionPointToStart(dispatchStep);
    Value stepFourStateFallback = LLVM::AddressOfOp::create(
        builder, location, pointer, evalStepFourStateFallbackName);
    auto resetStepFourStateTracking = [&] {
      LLVM::StoreOp::create(
          builder, location,
          llvmConstant(builder, location, builder.getI8Type(), 0),
          stepFourStateFallback, 1);
      for (uint32_t word = 0; word != nbaTaintWordCount; ++word)
        storeMaskWord(builder, location,
                      llvmConstant(builder, location, i64, 0),
                      schedule::EvalMask::StepFourStateNBARoots, word);
    };
    // The compressed single-clock path below has a structurally separate
    // trusted two-state block. Keep transient four-state accounting out of
    // that block entirely; it is initialized only when routing through the
    // hybrid prefix. General coincident-clock dispatch still shares one
    // coordinator entry, so retain its common initialization here.
    if (!canCompressSilentFall || directOwnerRecords.empty())
      resetStepFourStateTracking();
    if (conditionalViews && !directOwnerRecords.empty()) {
      // A source-only clock capture cannot enter a client before the NBA
      // cut. Only a clean model takes this fixed Active prefix. Otherwise
      // the original ingress bits route each actor through its writer guard.
      if (native::has<native::DebugTiming>(module))
        llvm::errs() << "talos read clock capture prefix: owners="
                     << directOwnerRecords.size() << '\n';
      // A shared calendar can owe the runtime an Active or Postponed event
      // even when none of its generated owners woke. Drain that slot without
      // scanning a capture prefix or entering an empty eval coordinator.
      if (!canSkipSilentSlot) {
        auto *active = new Block;
        run.getBody().push_back(active);
        cf::CondBranchOp::create(builder, location, hasIngress, active,
                                 drainSlot);
        builder.setInsertionPointToStart(active);
      }
      // A different clock can wake other generated work while all of the
      // captures in this prefix remain idle.
      Value directBits = llvmConstant(builder, location, i64, 0);
      for (unsigned word = 0; word != directOwnerMask.getNumWords(); ++word)
        if (ownerMaskWord(directOwnerMask, word))
          directBits = arith::OrIOp::create(builder, location, directBits,
                                            directReady[word]);
      Value directPending = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, directBits,
          llvmConstant(builder, location, i64, 0));
      Value fast = LLVM::LoadOp::create(
          builder, location, i32,
          LLVM::AddressOfOp::create(builder, location, pointer,
                                    "__talos_static_specialization_fast_v1"),
          4);
      Value clean =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                fast, llvmConstant(builder, location, i32, 0));
      Block *prefix = new Block;
      run.getBody().push_back(prefix);
      cf::CondBranchOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, clean, directPending),
          prefix, executeStep);
      builder.setInsertionPointToStart(prefix);
    }

    auto handoffPrioritySignal = [&] {
      if (!prioritySignalHandoff)
        return;
      Block *executeOwner = new Block;
      run.getBody().push_back(executeOwner);
      Value prioritySignalPending =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerPrioritySignalPending),
              ValueRange{runEntry->getArgument(1)})
              .getResult();
      Value mustHandoff = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, prioritySignalPending,
          llvmConstant(builder, location, i32, 0));
      cf::CondBranchOp::create(
          builder, location, mustHandoff, afterStep,
          ValueRange{
              llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT)},
          executeOwner, ValueRange{});
      builder.setInsertionPointToStart(executeOwner);
    };
    // Clock-edge owners are already quiescent with respect to the preceding
    // slot, so invoke them directly and reserve the cttz coordinator for the
    // publications they produce. A bitset keeps coincident-clock dispatch
    // compact while ensuring a shared owner executes exactly once.
    auto directOwnerConsumedMask = [&](unsigned recordIndex) {
      return APInt::getOneBitSet(ownerCount, mergedFragments[recordIndex].bit) |
             ownerSubsumptionMasks[recordIndex];
    };
    auto clearDirectOwner = [&](unsigned recordIndex) {
      // Preserve coordinator fixpoint semantics between owners.  A
      // preceding owner may republish an earlier clock owner; clearing
      // the whole initial mask after the sequence would erase that
      // required retrigger.  Clear only the owner just executed, exactly
      // where the bitset coordinator would consume it. Consume it on a
      // checkpoint return as well: the queued callback owns that activation,
      // so retaining its ingress would replay it after the handoff.
      updateReadyMask(builder, location, schedule::ReadySet::Ingress,
                      readyLayout, directOwnerConsumedMask(recordIndex),
                      /*clear=*/true);
    };
    // A shared proof is valid for coincident domains when every direct owner
    // has an inductive two-state body. Such a body cannot invalidate a later
    // owner's knownness. Mixed/path-guarded owners retain the per-owner check
    // below because a blocking CDC write can invalidate a later consumer.
    bool canShareDirectProof =
        canCompressSilentFall ||
        llvm::all_of(directOwnerRecords, [&](unsigned index) {
          return !mergedTwoStateExecutors[index].empty() &&
                 !pathGuardedOwnerMask[mergedFragments[index].bit];
        });
    if (canShareDirectProof && !directOwnerRecords.empty()) {
      // Single-clock ingress is constant; multiple clocks select a subset of
      // the same ranked instance sequence. Test the participating proofs once
      // and keep all per-owner scanners out of the promoted path.
      Block *prepareDirectHybrid = new Block;
      Block *executeDirectHybrid = new Block;
      Block *executeDirectTwoState = new Block;
      Block *afterDirectSequence = new Block;
      run.getBody().push_back(prepareDirectHybrid);
      run.getBody().push_back(executeDirectHybrid);
      run.getBody().push_back(executeDirectTwoState);
      run.getBody().push_back(afterDirectSequence);
      APInt directPromotionMask(ownerCount, 0);
      for (unsigned recordIndex : directOwnerRecords)
        if (!mergedTwoStateExecutors[recordIndex].empty())
          directPromotionMask.setBit(mergedFragments[recordIndex].bit);
      // This ingress sequence checks only its participating owner proofs.
      cf::BranchOp::create(builder, location, prepareDirectHybrid);
      builder.setInsertionPointToStart(prepareDirectHybrid);
      resetStepFourStateTracking();
      Value pendingOwners;
      if (canCompressSilentFall) {
        pendingOwners = maskedMaskWords(
            builder, location, schedule::EvalMask::PromotionPending,
            directPromotionMask & ~pathGuardedOwnerMask);
      } else {
        pendingOwners = llvmConstant(builder, location, i64, 0);
        for (unsigned word = 0; word != directReady.size(); ++word) {
          uint64_t mask = ownerMaskWord(directPromotionMask, word);
          if (!mask)
            continue;
          Value selected =
              arith::AndIOp::create(builder, location, directReady[word],
                                    llvmConstant(builder, location, i64, mask));
          Value pending = arith::AndIOp::create(
              builder, location, selected,
              loadMaskWord(builder, location,
                           schedule::EvalMask::PromotionPending, word));
          pendingOwners =
              arith::OrIOp::create(builder, location, pendingOwners, pending);
        }
      }
      Value directOwnersPromoted = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, pendingOwners,
          llvmConstant(builder, location, i64, 0));
      cf::CondBranchOp::create(builder, location, directOwnersPromoted,
                               executeDirectTwoState, ValueRange{},
                               executeDirectHybrid, ValueRange{});
      auto selectDirectOwner = [&](unsigned recordIndex) -> Block * {
        if (canCompressSilentFall)
          return nullptr;
        unsigned bit = mergedFragments[recordIndex].bit;
        Value readyBit = arith::AndIOp::create(
            builder, location, directReady[bit / 64],
            llvmConstant(builder, location, i64, uint64_t{1} << (bit % 64)));
        Value selected = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, readyBit,
            llvmConstant(builder, location, i64, 0));
        Block *executeOwner = new Block;
        Block *nextOwner = new Block;
        run.getBody().push_back(executeOwner);
        run.getBody().push_back(nextOwner);
        cf::CondBranchOp::create(builder, location, selected, executeOwner,
                                 ValueRange{}, nextOwner, ValueRange{});
        builder.setInsertionPointToStart(executeOwner);
        return nextOwner;
      };
      builder.setInsertionPointToStart(executeDirectTwoState);
      for (unsigned recordIndex : directOwnerRecords) {
        Block *nextSelectedOwner = selectDirectOwner(recordIndex);
        handoffPrioritySignal();
        if (mergedTwoStateExecutors[recordIndex].empty()) {
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
        }
        StringRef executor =
            mergedTwoStateExecutors[recordIndex].empty()
                ? StringRef(mergedExecutors[recordIndex])
                : StringRef(mergedTwoStateExecutors[recordIndex]);
        Value status =
            LLVM::CallOp::create(builder, location, TypeRange{i32},
                                 SymbolRefAttr::get(context, executor),
                                 ValueRange{runEntry->getArgument(1)})
                .getResult();
        if (!mergedTwoStateExecutors[recordIndex].empty())
          ::talos::schedule::set<
              ::talos::schedule::Field::EvalProvenTwoStateCall>(
              status.getDefiningOp(), builder.getUnitAttr());
        clearDirectOwner(recordIndex);
        if (directOwnerNeedsStatusCheck(recordIndex)) {
          Block *nextOwner = new Block;
          run.getBody().push_back(nextOwner);
          continueAfterDirectOwner(status, nextOwner, /*pollTermination=*/true);
          builder.setInsertionPointToStart(nextOwner);
        }
        if (nextSelectedOwner) {
          cf::BranchOp::create(builder, location, nextSelectedOwner);
          builder.setInsertionPointToStart(nextSelectedOwner);
        }
      }
      cf::BranchOp::create(builder, location, afterDirectSequence);

      Block *hybridCursor = executeDirectHybrid;
      for (unsigned recordIndex : directOwnerRecords) {
        // Consecutive infallible owners share this block. Append each call in
        // source order; restarting at the block front would put the eventual
        // branch before earlier calls and leave an invalid CFG.
        builder.setInsertionPointToEnd(hybridCursor);
        Block *nextSelectedOwner = selectDirectOwner(recordIndex);
        handoffPrioritySignal();
        if (mergedTwoStateExecutors[recordIndex].empty()) {
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
          Value status =
              LLVM::CallOp::create(
                  builder, location, TypeRange{i32},
                  SymbolRefAttr::get(context, mergedExecutors[recordIndex]),
                  ValueRange{runEntry->getArgument(1)})
                  .getResult();
          clearDirectOwner(recordIndex);
          hybridCursor = builder.getInsertionBlock();
          if (directOwnerNeedsStatusCheck(recordIndex)) {
            Block *nextOwner = new Block;
            run.getBody().push_back(nextOwner);
            continueAfterDirectOwner(status, nextOwner,
                                     /*pollTermination=*/true);
            hybridCursor = nextOwner;
          }
          if (nextSelectedOwner) {
            builder.setInsertionPointToEnd(hybridCursor);
            cf::BranchOp::create(builder, location, nextSelectedOwner);
            hybridCursor = nextSelectedOwner;
          }
          continue;
        }
        Block *executeFourState = new Block;
        Block *executeTwoState = new Block;
        Block *nextOwner = new Block;
        run.getBody().push_back(executeFourState);
        run.getBody().push_back(executeTwoState);
        run.getBody().push_back(nextOwner);
        Value kernelReady =
            emitOwnerKernelReady(builder, location, recordIndex,
                                 clockedKernelOwners.contains(recordIndex), promotionSymbols);
        cf::CondBranchOp::create(builder, location, kernelReady,
                                 executeTwoState, ValueRange{},
                                 executeFourState, ValueRange{});
        builder.setInsertionPointToStart(executeFourState);
        LLVM::StoreOp::create(
            builder, location,
            llvmConstant(builder, location, builder.getI8Type(), 1),
            stepFourStateFallback, 1);
        if (ownerMayTaintNBA(recordIndex))
          markOwnerNBATaint(recordIndex);
        Value fourStateStatus =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                SymbolRefAttr::get(context, mergedExecutors[recordIndex]),
                ValueRange{runEntry->getArgument(1)})
                .getResult();
        clearDirectOwner(recordIndex);
        if (directOwnerNeedsStatusCheck(recordIndex)) {
          continueAfterDirectOwner(fourStateStatus, nextOwner,
                                   /*pollTermination=*/true);
        } else {
          cf::BranchOp::create(builder, location, nextOwner);
        }
        builder.setInsertionPointToStart(executeTwoState);
        Value twoStateStatus =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                SymbolRefAttr::get(context,
                                   mergedTwoStateExecutors[recordIndex]),
                ValueRange{runEntry->getArgument(1)})
                .getResult();
        ::talos::schedule::set<
            ::talos::schedule::Field::EvalProvenTwoStateCall>(
            twoStateStatus.getDefiningOp(), builder.getUnitAttr());
        clearDirectOwner(recordIndex);
        if (directOwnerNeedsStatusCheck(recordIndex)) {
          continueAfterDirectOwner(twoStateStatus, nextOwner,
                                   /*pollTermination=*/true);
        } else {
          cf::BranchOp::create(builder, location, nextOwner);
        }
        hybridCursor = nextOwner;
        if (nextSelectedOwner) {
          builder.setInsertionPointToEnd(hybridCursor);
          cf::BranchOp::create(builder, location, nextSelectedOwner);
          hybridCursor = nextSelectedOwner;
        }
      }
      builder.setInsertionPointToEnd(hybridCursor);
      cf::BranchOp::create(builder, location, afterDirectSequence);
      builder.setInsertionPointToStart(afterDirectSequence);
    }
    if (!canShareDirectProof)
      for (unsigned recordIndex : directOwnerRecords) {
        handoffPrioritySignal();
        const auto &record = mergedFragments[recordIndex];
        Value selected = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne,
            arith::AndIOp::create(
                builder, location, directReady[record.bit / 64],
                llvmConstant(builder, location, i64,
                             uint64_t{1} << (record.bit % 64))),
            llvmConstant(builder, location, i64, 0));
        Block *executeDirect = new Block;
        Block *nextDirect = new Block;
        run.getBody().push_back(executeDirect);
        run.getBody().push_back(nextDirect);
        cf::CondBranchOp::create(builder, location, selected, executeDirect,
                                 ValueRange{}, nextDirect, ValueRange{});
        builder.setInsertionPointToStart(executeDirect);
        StringRef fourState = mergedExecutors[recordIndex];
        StringRef twoState = mergedTwoStateExecutors[recordIndex];
        if (!twoState.empty() && twoState != fourState) {
          Block *selectTransientVariant = new Block;
          Block *executeFourState = new Block;
          Block *executeTwoState = new Block;
          Block *afterExecute = new Block;
          run.getBody().push_back(selectTransientVariant);
          run.getBody().push_back(executeFourState);
          run.getBody().push_back(executeTwoState);
          run.getBody().push_back(afterExecute);
          // Check only this active owner's proof. Dormant clock domains may
          // still contain X/Z without slowing down a promoted domain. Reload
          // at each owner, rather than caching a slot-wide certificate: an
          // earlier coincident owner can invalidate a CDC consumer through a
          // blocking publication before that consumer executes. NBA crossings
          // retain the common commit barrier below.
          Value pending = maskedMaskWords(
              builder, location, schedule::EvalMask::PromotionPending,
              APInt::getOneBitSet(ownerCount, record.bit) &
                  ~pathGuardedOwnerMask);
          Value promoted = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::eq, pending,
              llvmConstant(builder, location, i64, 0));
          cf::CondBranchOp::create(builder, location, promoted, executeTwoState,
                                   ValueRange{}, selectTransientVariant,
                                   ValueRange{});
          builder.setInsertionPointToStart(selectTransientVariant);
          Value kernelReady =
              emitOwnerKernelReady(builder, location, recordIndex,
                                   clockedKernelOwners.contains(recordIndex), promotionSymbols);
          cf::CondBranchOp::create(builder, location, kernelReady,
                                   executeTwoState, ValueRange{},
                                   executeFourState, ValueRange{});
          builder.setInsertionPointToStart(executeFourState);
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
          Value fourStateStatus =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, fourState),
                                   ValueRange{runEntry->getArgument(1)})
                  .getResult();
          clearDirectOwner(recordIndex);
          continueAfterDirectOwner(fourStateStatus, afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(executeTwoState);
          Value twoStateStatus =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, twoState),
                                   ValueRange{runEntry->getArgument(1)})
                  .getResult();
          ::talos::schedule::set<
              ::talos::schedule::Field::EvalProvenTwoStateCall>(
              twoStateStatus.getDefiningOp(), builder.getUnitAttr());
          clearDirectOwner(recordIndex);
          continueAfterDirectOwner(twoStateStatus, afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(afterExecute);
        } else {
          LLVM::StoreOp::create(
              builder, location,
              llvmConstant(builder, location, builder.getI8Type(), 1),
              stepFourStateFallback, 1);
          if (ownerMayTaintNBA(recordIndex))
            markOwnerNBATaint(recordIndex);
          Value directStatus =
              LLVM::CallOp::create(builder, location, TypeRange{i32},
                                   SymbolRefAttr::get(context, fourState),
                                   ValueRange{runEntry->getArgument(1)})
                  .getResult();
          clearDirectOwner(recordIndex);
          Block *afterExecute = new Block;
          run.getBody().push_back(afterExecute);
          continueAfterDirectOwner(directStatus, afterExecute,
                                   directOwnerNeedsStatusCheck(recordIndex));
          builder.setInsertionPointToStart(afterExecute);
        }
        cf::BranchOp::create(builder, location, nextDirect);
        builder.setInsertionPointToStart(nextDirect);
      }
    Block *completeStep = new Block;
    completeStep->addArgument(i32, location);
    run.getBody().push_back(completeStep);
    cf::CondBranchOp::create(
        builder, location, hasIngress, executeStep, ValueRange{}, completeStep,
        ValueRange{llvmConstant(builder, location, i32, TALOS_RT_OK)});

    builder.setInsertionPointToStart(executeStep);
    // One dispatcher owns Active/NBA iteration. Value-domain selection is
    // local to the selected executor, never another model-wide controller.
    Value stepStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            SymbolRefAttr::get(context, evalDispatchName),
            ValueRange{runEntry->getArgument(0), runEntry->getArgument(1)})
            .getResult();
    cf::BranchOp::create(builder, location, completeStep,
                         ValueRange{stepStatus});

    builder.setInsertionPointToStart(completeStep);
    Value completedStatus = completeStep->getArgument(0);
    if (sharedPeriodic) {
      Value ok = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, completedStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      cf::CondBranchOp::create(builder, location, ok, drainSlot, ValueRange{},
                               afterStep, ValueRange{completedStatus});
      builder.setInsertionPointToStart(drainSlot);
      Value drained =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerDrainPeriodicAot),
              ValueRange{runEntry->getArgument(1), control})
              .getResult();
      Value drainedOK = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, drained,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      Value terminated = LLVM::LoadOp::create(builder, location, i32,
                                              preparedTerminationAddress, 4);
      Value running = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, terminated,
          llvmConstant(builder, location, i32, 0));
      Block *collectSlot = new Block;
      run.getBody().push_back(collectSlot);
      cf::CondBranchOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, drainedOK, running),
          collectSlot, ValueRange{}, afterStep, ValueRange{drained});
      builder.setInsertionPointToStart(collectSlot);
      emitCollection(loop, Value(), std::nullopt, 0, /*posedge=*/false);
    } else {
      Value stepOK = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, completedStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      Value handoffPending =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::SchedulerHandoffPending),
              ValueRange{runEntry->getArgument(1)})
              .getResult();
      Value noRuntimeHandoff = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, handoffPending,
          llvmConstant(builder, location, i32, 0));
      Value continueGenerated =
          arith::AndIOp::create(builder, location, stepOK, noRuntimeHandoff);
      Value runtimeHandoffStatus = arith::SelectOp::create(
          builder, location, stepOK,
          llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE),
          completedStatus);
      Block *collectSlot = new Block;
      run.getBody().push_back(collectSlot);
      Block *slotEnd = collectSlot;
      if (postponedHooks) {
        slotEnd = new Block;
        run.getBody().push_back(slotEnd);
      }
      cf::CondBranchOp::create(builder, location, continueGenerated, slotEnd,
                               ValueRange{}, afterStep,
                               ValueRange{runtimeHandoffStatus});
      if (slotEnd != collectSlot) {
        builder.setInsertionPointToStart(slotEnd);
        emitPostponedSlot(collectSlot);
      }
      builder.setInsertionPointToStart(collectSlot);
      emitCollection(canCompressSilentFall ? silentFall : loop, Value(),
                     std::nullopt, 0, /*posedge=*/false);
    }

    if (canCompressSilentFall) {
      // A falling phase with no physical fanout is not an event region. It may
      // be compressed into the generated run_until loop provided no runtime
      // deadline occurs at or before that edge.
      builder.setInsertionPointToStart(silentFall);
      if (postponedHooks) {
        // While dumping, the fall is a slot of its own: take it through the
        // loop, which ends it in the postponed hook.
        Block *compressFall = new Block;
        run.getBody().push_back(compressFall);
        cf::CondBranchOp::create(builder, location, postponedHooksActive(),
                                 loop, ValueRange{}, compressFall,
                                 ValueRange{});
        builder.setInsertionPointToStart(compressFall);
      }
      Value fallTime =
          LLVM::LoadOp::create(builder, location, i64, nextEdges, 8);
      Value runtimeAtFall =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                                preparedDeadline, fallTime);
      cf::CondBranchOp::create(
          builder, location, runtimeAtFall, handoff,
          ValueRange{llvmConstant(builder, location, i32,
                                  TALOS_RT_AOT_TIMED_CHECKPOINT)},
          advanceSilentFall, ValueRange{});

      builder.setInsertionPointToStart(advanceSilentFall);
      const NativePeriodicClock &clock = periodicClocks.front();
      recordClockCoverage(
          clock, llvmConstant(builder, location, builder.getI1Type(), 1));
      Value source = schedule::NativeStateLoadOp::create(
                         builder, location, builder.getI8Type(), stateValue,
                         Value{}, clock.getBitOffset() / 8, 1)
                         ->getResult(0);
      uint8_t sourceMask = uint8_t{1} << (clock.getBitOffset() % 8);
      schedule::NativeStateStoreOp::create(
          builder, location,
          arith::AndIOp::create(
              builder, location, source,
              llvmConstant(builder, location, builder.getI8Type(),
                           static_cast<uint8_t>(~sourceMask))),
          stateValue, Value{}, clock.getBitOffset() / 8, 1);
      for (const NativePeriodicAlias &alias : periodicAliases) {
        if (alias.getSourceStaticState() != clock.getStaticState() ||
            alias.getSourceBitOffset() != clock.getBitOffset())
          continue;
        for (uint64_t bitOffset : {alias.getTargetBitOffset()}) {
          Value old = schedule::NativeStateLoadOp::create(
                          builder, location, builder.getI8Type(), stateValue,
                          Value{}, bitOffset / 8, 1)
                          ->getResult(0);
          uint8_t mask = uint8_t{1} << (bitOffset % 8);
          schedule::NativeStateStoreOp::create(
              builder, location,
              arith::AndIOp::create(builder, location, old,
                                    llvmConstant(builder, location,
                                                 builder.getI8Type(),
                                                 static_cast<uint8_t>(~mask))),
              stateValue, Value{}, bitOffset / 8, 1);
        }
      }
      Value noOverflow = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ule, fallTime,
          llvmConstant(builder, location, i64,
                       UINT64_MAX - clock.getHalfPeriod()));
      Value nextRiseCandidate = arith::AddIOp::create(
          builder, location, fallTime,
          llvmConstant(builder, location, i64, clock.getHalfPeriod()));
      Value nextRise = arith::SelectOp::create(
          builder, location, noOverflow, nextRiseCandidate,
          llvmConstant(builder, location, i64, UINT64_MAX));
      LLVM::StoreOp::create(builder, location, nextRise, nextEdges, 8);
      cf::BranchOp::create(builder, location, loop);
    }

    builder.setInsertionPointToStart(afterStep);
    // prepare_periodic_aot detaches the runtime clock deadlines.  Once that
    // succeeds every generated exit, including TierUnavailable and fatal body
    // statuses, must restore them before returning to the runtime. Held NBA
    // wakes return to the ingress set first: the runtime may run the next NBA
    // region itself.
    emitNBAHeldWakeMerge(builder, location, module, handoff,
                         afterStep->getArgument(0), handoff,
                         afterStep->getArgument(0));

    builder.setInsertionPointToStart(handoff);
    reconstructAliasDrivers();
    Value handoffStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerHandoffPeriodicAot),
            ValueRange{
                runEntry->getArgument(1), clocks,
                llvmConstant(builder, location, i32, periodicClocks.size()),
                nextEdges})
            .getResult();
    Value handoffOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, handoffStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value isCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, handoff->getArgument(0),
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    Value runCheckpoint =
        arith::AndIOp::create(builder, location, handoffOK, isCheckpoint);
    Value ordinaryStatus = arith::SelectOp::create(
        builder, location, handoffOK, handoff->getArgument(0), handoffStatus);
    cf::CondBranchOp::create(builder, location, runCheckpoint,
                             executeCheckpoint, ValueRange{}, returnFromHandoff,
                             ValueRange{ordinaryStatus});

    builder.setInsertionPointToStart(executeCheckpoint);
    Value checkpointActor = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointActorName),
        4);
    Value checkpointContinuation = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointContinuationName),
        4);
    Value checkpointCallback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointCallbackName),
        8);
    Value checkpointStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{runEntry->getArgument(1), checkpointActor,
                       checkpointContinuation, checkpointCallback})
            .getResult();
    Value checkpointOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, checkpointStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value checkpointReturn = arith::SelectOp::create(
        builder, location, checkpointOK,
        llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT),
        checkpointStatus);
    cf::BranchOp::create(builder, location, returnFromHandoff,
                         ValueRange{checkpointReturn});

    // A generated evaluator may discover a cold checkpoint while
    // prepare_periodic_aot is draining the finite Tier-3/bootstrap prefix.
    // Periodic deadlines have not been detached in that case, so there is no
    // handoff to restore. Publish the exact actor continuation and let the
    // outer scheduler drain it once through the normal checkpoint path.
    builder.setInsertionPointToStart(prepareFailed);
    Value prepareIsCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    cf::CondBranchOp::create(builder, location, prepareIsCheckpoint,
                             executePrepareCheckpoint, ValueRange{},
                             prepareUnavailable, ValueRange{});

    // An open waveform or persistent runtime clock consumer prevents whole
    // clock-group ownership, not native fragment execution. Preparation has
    // not detached periodic deadlines on failure; retain the installed plan
    // and its canonical state while the Tier-2 node loop owns the calendar.
    builder.setInsertionPointToStart(prepareUnavailable);
    Value unavailable = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareStatus,
        llvmConstant(builder, location, i32, TALOS_RT_TIER_UNAVAILABLE));
    cf::CondBranchOp::create(builder, location, unavailable, runFallbackNodes,
                             ValueRange{}, failed, ValueRange{prepareStatus});
    builder.setInsertionPointToStart(runFallbackNodes);
    Value fallbackStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(context,
                                   NativeRuntimeEntry::SchedulerRunAotNodes),
            ValueRange{
                runEntry->getArgument(1), nodes,
                llvmConstant(builder, location, i32, executableNodes.size())})
            .getResult();
    Value fallbackCheckpoint = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, fallbackStatus,
        llvmConstant(builder, location, i32,
                     TALOS_RT_AOT_GENERATED_CHECKPOINT));
    cf::CondBranchOp::create(builder, location, fallbackCheckpoint,
                             executePrepareCheckpoint, ValueRange{}, failed,
                             ValueRange{fallbackStatus});

    builder.setInsertionPointToStart(executePrepareCheckpoint);
    Value prepareCheckpointActor = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointActorName),
        4);
    Value prepareCheckpointContinuation = LLVM::LoadOp::create(
        builder, location, i32,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointContinuationName),
        4);
    Value prepareCheckpointCallback = LLVM::LoadOp::create(
        builder, location, pointer,
        LLVM::AddressOfOp::create(builder, location, pointer,
                                  evalCheckpointCallbackName),
        8);
    Value prepareCheckpointStatus =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(
                context, NativeRuntimeEntry::SchedulerQueueAotCheckpoint),
            ValueRange{runEntry->getArgument(1), prepareCheckpointActor,
                       prepareCheckpointContinuation,
                       prepareCheckpointCallback})
            .getResult();
    Value prepareCheckpointOK = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, prepareCheckpointStatus,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    Value prepareCheckpointReturn = arith::SelectOp::create(
        builder, location, prepareCheckpointOK,
        llvmConstant(builder, location, i32, TALOS_RT_AOT_CHECKPOINT),
        prepareCheckpointStatus);
    LLVM::ReturnOp::create(builder, location, prepareCheckpointReturn);

    builder.setInsertionPointToStart(returnFromHandoff);
    LLVM::ReturnOp::create(builder, location,
                           returnFromHandoff->getArgument(0));

    failed->addArgument(i32, location);
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, failed->getArgument(0));
  }
  return success();
}

LogicalResult NativeEvalPlanBuilder::planCoordinatorAndEmitDispatch() {
  // Keep the exceptional unknown-NBA drain out of coordinators that are
  // intentionally inlined into run_until. Otherwise each promoted variant
  // duplicates the complete four-state coordinator on a cold edge and
  // needlessly expands the instruction working set of the periodic loop.
  constexpr StringLiteral evalFourStateNBAHandoffName =
      "__talos_eval_four_state_nba_handoff_v1";

  // Fixed slots summarize their valid words when the coordinator, not a
  // shared runtime calendar, decides whether an NBA barrier is pending. Their
  // staging sites already OR into this word; the commit loop below clears it
  // under the same rule.
  hasDynamicNBASlots =
      !::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module) &&
      llvm::any_of(dynamicEvalNBAs,
                   [](const DynamicEvalNBA &entry) { return !entry.queued; });
  if (hasDynamicNBASlots) {
    OpBuilder::InsertionGuard guard(builder);
    builder.setInsertionPointToStart(module.getBody());
    LLVM::GlobalOp::create(builder, location, i32, /*isConstant=*/false,
                           LLVM::Linkage::Internal, evalDynamicNBAPendingName,
                           builder.getI32IntegerAttr(0), alignof(uint32_t));
  }
  SmallVector<Attribute> transactionRoots;
  for (const auto &root : resolved->transaction.roots) {
    SmallVector<int64_t> entry{static_cast<int64_t>(root.descriptor),
                               root.root,
                               root.staticState,
                               static_cast<int64_t>(root.bitOffset),
                               static_cast<int64_t>(root.bitWidth),
                               static_cast<int64_t>(root.writeMask),
                               root.region,
                               root.trackTransients};
    SmallVector<int64_t> writers(root.writerFragments.begin(),
                                 root.writerFragments.end());
    SmallVector<int64_t> owners(root.owners.begin(), root.owners.end());
    SmallVector<int64_t> sites(root.sites.begin(), root.sites.end());
    SmallVector<NamedAttribute> fields{
        builder.getNamedAttr("root", DenseI64ArrayAttr::get(context, entry)),
        builder.getNamedAttr(
            "accumulator",
            FlatSymbolRefAttr::get(
                context, staticNBAPlan.generatedAccumulators[root.root])),
        builder.getNamedAttr("writers",
                             DenseI64ArrayAttr::get(context, writers)),
        builder.getNamedAttr("owners", DenseI64ArrayAttr::get(context, owners)),
        builder.getNamedAttr("sites", DenseI64ArrayAttr::get(context, sites))};
    if (root.preArming)
      fields.push_back(
          builder.getNamedAttr("pre_arming", builder.getUnitAttr()));
    transactionRoots.push_back(DictionaryAttr::get(context, fields));
  }
  if (!transactionRoots.empty())
    schedule::set<schedule::Field::EvalTransactionRoots>(
        module, ArrayAttr::get(context, transactionRoots));
  NativeEvalCoordinatorPlan coordinatorPlan{
      clockKernels,          mergedFragments,
      mergedExecutors,       mergedTwoStateExecutors,
      ownerSubsumptionMasks, resolved->rankedNodes,
      recordNBATaintMasks,   nbaTaintedRecords,
      nbaTaintWordCount,     prioritySignalHandoff,
      hasDynamicNBASlots,    hasOrderedNBA};
  coordinatorPlan.firstDeferredBit = firstDeferredBit;
  coordinatorPlan.handoffPredecessorMasks = handoffPredecessorMasks;
  coordinatorPlan.publishingNBACommit = vpi.allowsRead();
  SmallVector<SmallVector<uint32_t>> ownerGuardInputs;
  SmallVector<APInt> ownerFineIngress;
  SmallVector<talos_rt_native_owner_root> ownerRoots;
  if (vpi.requiresPublicationGuards()) {
    coordinatorPlan.guardSubscriberActors = !vpi.allowsWrite();
    coordinatorPlan.cacheReadOwnerGuard =
        coordinatorPlan.guardSubscriberActors &&
        !stateLayout.retainContinuousHistory;
    ownerGuardInputs.resize(mergedFragments.size());
    ownerFineIngress.assign(mergedFragments.size(), APInt(ownerCount, 0));
    // Index certificates once. Full VPI needs the exact root dependencies of
    // each owner, but scanning the entire design for every owner makes
    // preparation quadratic even when no foreign write ever occurs.
    llvm::DenseMap<uint32_t, SmallVector<std::pair<uint32_t, uint32_t>, 1>>
        rootsByActor;
    if (!coordinatorPlan.guardSubscriberActors)
      for (const auto &dependency : actorRoots)
        if (dependency.static_state)
          rootsByActor[dependency.actor_slot].emplace_back(
              dependency.static_state,
              dependency.flags &
                  (TALOS_RT_STATIC_ROOT_READ | TALOS_RT_STATIC_ROOT_WRITE));
    SmallVector<SmallVector<uint32_t, 1>> actorsByBit(ownerCount);
    SmallVector<SmallVector<unsigned, 1>> ownersByBit(ownerCount);
    for (auto [owner, record] : llvm::enumerate(mergedFragments)) {
      actorsByBit[record.bit].push_back(record.actor_slot);
      ownersByBit[record.bit].push_back(owner);
    }
    llvm::DenseSet<uint32_t> unscopedActors(writableVPIUnscopedActors.begin(),
                                            writableVPIUnscopedActors.end());
    for (auto [index, entry] : llvm::enumerate(indexedFanoutEntries))
      if (index < periodicOwnerBits.size() && entry.merged_bit < ownerCount) {
        uint32_t bit = periodicOwnerBits[index];
        if (bit < ownersByBit.size())
          for (unsigned owner : ownersByBit[bit])
            ownerFineIngress[owner].setBit(entry.merged_bit);
      }
    for (auto [owner, record] : llvm::enumerate(mergedFragments)) {
      // An owner executes its own actor and every member it subsumes.
      llvm::SmallDenseSet<uint32_t, 8> actors;
      actors.insert(record.actor_slot);
      const APInt &members = ownerSubsumptionMasks[owner];
      for (unsigned word = 0; word != members.getNumWords(); ++word)
        for (uint64_t bits = members.getRawData()[word]; bits; bits &= bits - 1)
          for (uint32_t actor :
               actorsByBit[word * 64 + llvm::countr_zero(bits)])
            actors.insert(actor);
      if (coordinatorPlan.guardSubscriberActors) {
        // A read plan guards each owner by the writers a client watches.
        ownerGuardInputs[owner].assign(actors.begin(), actors.end());
        llvm::sort(ownerGuardInputs[owner]);
        continue;
      }
      // A write-capable plan revokes the owner when one of its roots is
      // disturbed. An incomplete source summary may touch any root: one
      // UNSCOPED row stands for all of them, and every disturbance revokes
      // the owner.
      if (llvm::any_of(actors, [&](uint32_t actor) {
            return unscopedActors.contains(actor);
          })) {
        ownerRoots.push_back({static_cast<uint32_t>(owner), 0,
                              TALOS_RT_STATIC_ROOT_UNSCOPED, 0});
        continue;
      }
      std::map<uint32_t, uint32_t> access;
      for (uint32_t actor : actors)
        for (auto [root, flags] : rootsByActor.lookup(actor))
          access[root] |= flags;
      // Every certified root row carries its direction (NativePlanning.cpp).
      for (auto [root, flags] : access)
        ownerRoots.push_back({static_cast<uint32_t>(owner), root, flags, 0});
    }
    coordinatorPlan.writableVPI = true;
    coordinatorPlan.ownerGuardInputs = ownerGuardInputs;
    coordinatorPlan.ownerFineIngress = ownerFineIngress;
    coordinatorPlan.ownerRoots = ownerRoots;
    coordinatorPlan.ownerRevocationSize =
        getNativeOwnerRevocationSize(dataLayout);
  }
  // Body rewriting is complete: retain the existing ranked cost decisions,
  // then freeze exact group proof domains before emitting their helpers and
  // before finalization builds the reverse index/unknown-write publications.
  auto rankedPlan = planNativeRankedGroups(
      module, coordinatorPlan, mergedPromotionRanges, stateLayout.bitCount);
  if (failed(rankedPlan))
    return failure();
  if (!rankedPlan->domains.empty()) {
    builder.setInsertionPointToStart(module.getBody());
    auto type = LLVM::LLVMArrayType::get(builder.getI8Type(),
                                         rankedPlan->domains.size());
    auto latches = LLVM::GlobalOp::create(
        builder, location, type, false, LLVM::Linkage::Internal,
        groupPromotionLatchName, Attribute{}, 1);
    SmallVector<Attribute> domains(rankedPlan->domains.begin(),
                                   rankedPlan->domains.end());
    schedule::set<schedule::Field::EvalGroupProofDependencies>(
        latches, builder.getArrayAttr(domains));
    latches.getInitializerRegion().push_back(new Block);
    builder.setInsertionPointToStart(&latches.getInitializerRegion().front());
    LLVM::ReturnOp::create(builder, location,
                           LLVM::ZeroOp::create(builder, location, type));
    if (failed(materializeNativeGroupPromotionReadiness(module)))
      return failure();
  }
  emitPromotionReset(rankedPlan->domains.size());
  auto rankedGroups = materializeNativeRankedGroups(
      module, coordinatorPlan, *rankedPlan,
      resolvedPlan.rankTrial ? &resolvedPlan.rankTrial->layout : nullptr);
  if (failed(rankedGroups))
    return failure();
  coordinatorPlan.rankedGroupExecutors = *rankedGroups;
  getOrDeclareGeneratedFunction(module, staticNBAPublicationName,
                                builder.getI1Type(),
                                {pointer, pointer, i32, pointer});
  if (failed(materializeNativeEvalDispatch(module, coordinatorPlan)))
    return failure();
  releaseNBAHeldWakesBeforeReturns(run);

  // Cold four-state commit returns to the same region dispatcher. It must
  // not recursively drain post-NBA work in another controller activation.
  builder.setInsertionPointToEnd(module.getBody());
  auto evalFourStateNBAHandoff = LLVM::LLVMFuncOp::create(
      builder, location, evalFourStateNBAHandoffName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, pointer}, false));
  evalFourStateNBAHandoff->setAttr(
      "passthrough", builder.getArrayAttr({builder.getStringAttr("noinline"),
                                           builder.getStringAttr("cold")}));
  Block *handoffEntry = evalFourStateNBAHandoff.addEntryBlock(builder);
  builder.setInsertionPointToStart(handoffEntry);
  // IEEE 1800-2023 6.3.1: four-state values also include 0 and 1, so
  // four-state provenance does not imply a destination becomes unknown.
  // The canonical stores publish their actual X/Z changes after value-domain
  // cloning, including dynamic and partial writes. Those publications revoke
  // exactly the affected destination proofs before fanout (4.5, 10.4.2).
  // Retain positive proofs across known-to-known four-state commits.
  auto fourStateCall = LLVM::CallOp::create(
      builder, location, TypeRange{i32},
      SymbolRefAttr::get(context, nbaCommitName),
      ValueRange{handoffEntry->getArgument(0), handoffEntry->getArgument(1),
                 llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA),
                 handoffEntry->getArgument(2)});
  LLVM::ReturnOp::create(builder, location, fourStateCall.getResult());

  builder.setInsertionPointToEnd(module.getBody());
  auto snapshot = LLVM::LLVMFuncOp::create(
      builder, location, snapshotName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, pointer}, false));
  Block *snapshotEntry = snapshot.addEntryBlock(builder);
  builder.setInsertionPointToStart(snapshotEntry);
  Value snapshotStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(context,
                                 NativeRuntimeEntry::SchedulerSnapshotAot),
          ValueRange{snapshotEntry->getArgument(1),
                     snapshotEntry->getArgument(2)})
          .getResult();
  LLVM::ReturnOp::create(builder, location, snapshotStatus);
  return success();
}

void NativeEvalPlanBuilder::beginNBACommitFunction() {
  builder.setInsertionPointToEnd(module.getBody());
  nbaCommit = LLVM::LLVMFuncOp::create(
      builder, location, nbaCommitName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, i32, pointer},
                                  false));
  nbaCommit->setAttr(
      "passthrough",
      builder.getArrayAttr({builder.getStringAttr("alwaysinline")}));
  nbaCommitEntry = nbaCommit.addEntryBlock(builder);
  genericNBACommit = new Block;
  nbaCommit.getBody().push_back(genericNBACommit);
  builder.setInsertionPointToStart(nbaCommitEntry);

  // A generated eval plan enters only at a clean boundary. Its private NBA
  // barrier may commit directly even when canonical actors remain guarded
  // for writable VPI; runtime handoffs use runtimeNBACommit below.
  generateScalarCommits =
      cleanSuperstepEnabled && enableDirectState &&
      (!guardedSpecializationEnabled || generatedEvalPlan) &&
      staticNBAPlan.generatedOffsets.size() == nbaRoots.size();
  scalarRootsByWord = SmallVector<SmallVector<uint32_t>>(nbaDirtyWordCount);
  uint64_t planeBytes = (stateLayout.bitCount + 7) / 8 + sizeof(uint64_t);
  if (generateScalarCommits)
    for (auto [rootIndex, root, accumulator, offset] :
         llvm::enumerate(nbaRoots, staticNBAPlan.generatedAccumulators,
                         staticNBAPlan.generatedOffsets)) {
      uint64_t firstByte = offset / 8;
      uint64_t shift = offset % 8;
      bool crossesWord = root.bit_width > 64 - shift;
      bool addressable = root.bit_width != 0 && root.bit_width <= 64 &&
                         !accumulator.empty() && firstByte + 8 <= planeBytes &&
                         (!crossesWord || firstByte + 9 <= planeBytes);
      if (addressable)
        scalarRootsByWord[rootIndex / 64].push_back(
            static_cast<uint32_t>(rootIndex));
    }
  if (nbaTaintWordCount != 0) {
    // Only fixed roots consumed by the value-only barrier have a persistent
    // destination certificate. Dynamic destinations retain canonical unknown
    // stores; their selected lanes are not certified by this root bitmap.
    SmallVector<Attribute> rootDependencies;
    for (ArrayRef<uint32_t> roots : scalarRootsByWord)
      for (uint32_t index : roots)
        rootDependencies.push_back(schedule::NBAProofDependencyAttr::get(
            builder.getContext(), builder.getI64IntegerAttr(index),
            builder.getDenseI64ArrayAttr(
                {static_cast<int64_t>(staticNBAPlan.generatedOffsets[index]),
                 static_cast<int64_t>(nbaRoots[index].bit_width)})));
    ::talos::schedule::set<::talos::schedule::Field::EvalNbaProofDependencies>(
        module.lookupSymbol<LLVM::GlobalOp>(evalFastNBARootsName),
        builder.getArrayAttr(rootDependencies));
  }
  // A wide root's waiter without a generated ready bit also needs the node
  // bitmap: the dynamic commit records its wake there (IEEE 1800-2023 9.4.2).
  uint64_t directFanoutBits = uint64_t{(mergedFragments.size() + 63) / 64} * 64;
  bool generateGroupedFanout =
      llvm::any_of(scalarRootsByWord,
                   [&](ArrayRef<uint32_t> roots) {
                     return llvm::any_of(roots, [&](uint32_t rootIndex) {
                       return !fanoutIndicesOf(nbaRoots[rootIndex].static_state)
                                   .empty();
                     });
                   }) ||
      llvm::any_of(nbaRoots, [&](const talos_rt_static_nba_root &root) {
        return root.bit_width > 64 &&
               llvm::any_of(fanoutIndicesOf(root.static_state),
                            [&](uint32_t fanoutIndex) {
                              const auto &entry = fanoutEntries[fanoutIndex];
                              return fanoutRoute(entry) !=
                                         TALOS_RT_FANOUT_DIRECT ||
                                     entry.merged_bit >= directFanoutBits;
                            });
      });
  activationWordCount =
      generateGroupedFanout
          ? static_cast<uint32_t>((executableNodes.size() + 63) / 64)
          : 0;
  // Eval mode owns NBA fanout as well as active-region fanout.  The generated
  // commit epilogue translates changed roots straight into model-method bits
  // and immediately drains the generated fixpoint; it never reconstructs a
  // runtime ready-node worklist.
  directActivationWordCount =
      static_cast<uint32_t>((mergedFragments.size() + 63) / 64);
  // The two bitmaps have independent sizes. In large readable designs they
  // may cover thousands of retained actors. One bulk fill represents the
  // all-zero starting set before any NBA wakes are accumulated (4.5, 9.4.2).
  auto createActivationWords = [&](uint32_t words) -> Value {
    if (!words)
      return {};
    Value buffer = entryAlloca(builder, location, i64, words, 8);
    if (vpi.allowsRead() && words > runtime::ReadySetLayout::flatWordLimit) {
      Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
      LLVM::MemsetOp::create(builder, location, buffer, zero,
                             llvmConstant(builder, location, i64,
                                          uint64_t{words} * sizeof(uint64_t)),
                             /*isVolatile=*/false);
    } else {
      Value zero = llvmConstant(builder, location, i64, 0);
      for (uint32_t word = 0; word != words; ++word) {
        Value address = byteGEP(builder, location, buffer,
                                uint64_t{word} * sizeof(uint64_t));
        LLVM::StoreOp::create(builder, location, zero, address, 8);
      }
    }
    return buffer;
  };
  activatedNodes = createActivationWords(activationWordCount);
  activatedDirect = createActivationWords(directActivationWordCount);

  publicationEntry = new Block;
  nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                         publicationEntry);
  auto *orderedEntry = new Block;
  nbaCommit.getBody().getBlocks().insert(Region::iterator(publicationEntry),
                                         orderedEntry);
  cf::BranchOp::create(builder, location, orderedEntry);
  builder.setInsertionPointToStart(orderedEntry);
}

void NativeEvalPlanBuilder::emitOrderedNBAQueueDrain() {
  // Drain records in staging order. No actor executes within the NBA barrier,
  // so the allocation and payload stay stable until the drain is complete.
  if (hasOrderedNBA) {
    if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
            module)) {
      Value guard =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(
                  context, NativeRuntimeEntry::StaticNbaDirectCommitGuard),
              ValueRange{nbaCommitEntry->getArgument(1)})
              .getResult();
      orderedDirectGuard =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                guard, llvmConstant(builder, location, i32, 0));
    }
    auto block = [&]() {
      auto *result = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                             result);
      return result;
    };
    Block *head = block(), *select = block(), *done = block(),
          *invalid = block(), *failed = block();
    queueAdvance = block();
    head->addArgument(i32, location);
    // A failed reserve dropped an update. Publishing the rest would expose a
    // sequence the source never executed; report the latched status instead.
    Value error = LLVM::LoadOp::create(
        builder, location, i32, evalNBAQueueField(builder, location, 3), 4);
    Value clean = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, error,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(
        builder, location, clean, head,
        ValueRange{llvmConstant(builder, location, i32, 0)}, failed,
        ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, error);
    builder.setInsertionPointToStart(head);
    Value count = evalNBAQueueSize(builder, location);
    if (vpi.allowsRead())
      ::talos::schedule::set<::talos::schedule::Field::EvalNbaRecordBoundary>(
          count.getDefiningOp(), builder.getUnitAttr());
    Value pending =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                              head->getArgument(0), count);
    cf::CondBranchOp::create(builder, location, pending, select, ValueRange{},
                             done, ValueRange{});
    builder.setInsertionPointToStart(select);
    Value data = LLVM::LoadOp::create(builder, location, pointer,
                                      evalNBAQueueField(builder, location, 0));
    Value index =
        arith::ExtUIOp::create(builder, location, i64, head->getArgument(0));
    Value record = LLVM::GEPOp::create(builder, location, pointer,
                                       LLVM::LLVMArrayType::get(i64, 4), data,
                                       ValueRange{index});
    auto field = [&](unsigned offset) -> Value {
      // A two-state route may still enqueue an explicit X/Z literal. Keep
      // each record's unknown bits in every commit clone; only the compact
      // accumulator's unknown load is proven zero by promotion.
      return LLVM::LoadOp::create(builder, location, i64,
                                  byteGEP(builder, location, record, offset),
                                  8);
    };
    Value site = field(0);
    queueOffset = field(8);
    queueValue = field(16);
    queueUnknown = field(24);
    SmallVector<APInt> values;
    SmallVector<Block *> destinations;
    SmallVector<ValueRange> operands;
    llvm::MapVector<std::tuple<uint32_t, uint64_t, unsigned>, Block *>
        atomicCases;
    bool adjacentChunkCases = false;
    for (const DynamicEvalNBA &entry : dynamicEvalNBAs)
      if (entry.queued) {
        if (entry.atomicWidth) {
          // Only the first chunk starts an assignment. Its executor
          // consumes every consecutive chunk before any observer can run.
          bool packed = runtime::isPackedWideNBASite(entry.site);
          if (!packed && ((entry.site >> 48) & 0x7fff) != 0)
            continue;
          auto [it, added] = atomicCases.try_emplace(
              std::tuple{entry.rootIndex, entry.atomicWidth, unsigned(packed)},
              nullptr);
          if (added)
            it->second = block();
          values.emplace_back(64, entry.site);
          destinations.push_back(it->second);
          operands.push_back(ValueRange{});
          continue;
        }
        // A record retains its site and position in the ordered queue. The
        // commit action depends only on the exact root, captured width and,
        // for a fixed-target site, the offset every staging of that site
        // captures (siteFixedOffsets, IEEE 1800-2023 4.9.4, 10.4.2). This
        // includes wide chunks and the retained runtime implementations of
        // the same site. Other sites load the offset from their record. Both
        // RHS planes always come from the individual record. Share executable
        // preparation, never records or event history.
        constexpr uint64_t sourceMask = (uint64_t{1} << 48) - 1;
        std::optional<uint64_t> offset;
        if (auto target =
                staticNBAPlan.siteFixedOffsets.find(entry.site & sourceMask);
            target != staticNBAPlan.siteFixedOffsets.end())
          offset = target->second + ((entry.site >> 48) & 0x7fff) * 64;
        auto [commit, inserted] = commitCases.try_emplace(
            std::tuple{entry.rootIndex, entry.width,
                       offset.value_or(dynamicQueueOffset)},
            nullptr);
        if (inserted)
          commit->second = block();
        Block *destination = commit->second;
        fixedQueueOffsets.try_emplace(destination, offset);
        constexpr uint64_t nextChunk = uint64_t{1} << 48;
        if ((entry.site >> 63) && ((entry.site >> 48) & 0x7fff) &&
            queueCases.lookup(entry.site - nextChunk) == destination)
          adjacentChunkCases = true;
        queueCases[entry.site] = destination;
        values.emplace_back(64, entry.site);
        destinations.push_back(destination);
        operands.push_back(ValueRange{});
      }
    Value dispatchKey = site;
    if (adjacentChunkCases &&
        schedule::has<schedule::Field::EvalRuntimeCalendar>(module)) {
      // Put the chunk number next to the least significant bit so adjacent
      // records of one source going to the same commit become one switch
      // range. Rotation preserves all 64 bits and every invalid record.
      dispatchKey = arith::OrIOp::create(
          builder, location,
          arith::ShLIOp::create(builder, location, site,
                                llvmConstant(builder, location, i64, 16)),
          arith::ShRUIOp::create(builder, location, site,
                                 llvmConstant(builder, location, i64, 48)));
      for (auto &key : values)
        key = key.rotl(16);
    }
    LLVM::SwitchOp::create(builder, location, dispatchKey, invalid,
                           ValueRange{}, values, destinations, operands);
    if (native::has<native::DebugTiming>(module)) {
      unsigned fixed = llvm::count_if(fixedQueueOffsets, [](const auto &entry) {
        return entry.second.has_value();
      });
      llvm::errs() << "talos eval ordered NBA commit cases: fixed-offset="
                   << fixed
                   << " dynamic-offset=" << fixedQueueOffsets.size() - fixed
                   << " atomic=" << atomicCases.size() << '\n';
    }
    if (!atomicCases.empty()) {
      Block *failedPublication = block();
      failedPublication->addArgument(i32, location);
      for (auto [key, target] : atomicCases) {
        auto [root, width, packed] = key;
        uint64_t words = (width + 63) / 64;
        uint64_t records =
            packed ? runtime::packedWideNBARecords(words) : words;
        builder.setInsertionPointToStart(target);
        Value available = arith::SubIOp::create(builder, location, count,
                                                head->getArgument(0));
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeSymbol(
                    NativeRuntimeEntry::StaticNbaCommitWideOrdered),
                ValueRange{nbaCommitEntry->getArgument(1),
                           llvmConstant(builder, location, i32, root),
                           llvmConstant(builder, location, i64, width), record,
                           available})
                .getResult();
        Value next = arith::AddIOp::create(
            builder, location, head->getArgument(0),
            llvmConstant(builder, location, i32, records));
        cf::CondBranchOp::create(
            builder, location,
            arith::CmpIOp::create(
                builder, location, arith::CmpIPredicate::eq, status,
                llvmConstant(builder, location, i32, TALOS_RT_OK)),
            head, ValueRange{next}, failedPublication, ValueRange{status});
      }
      builder.setInsertionPointToStart(failedPublication);
      LLVM::ReturnOp::create(builder, location,
                             failedPublication->getArgument(0));
    }
    builder.setInsertionPointToStart(invalid);
    LLVM::ReturnOp::create(
        builder, location,
        llvmConstant(builder, location, i32, TALOS_RT_INVALID_ARGUMENT));
    builder.setInsertionPointToStart(queueAdvance);
    Value next = arith::AddIOp::create(builder, location, head->getArgument(0),
                                       llvmConstant(builder, location, i32, 1));
    cf::BranchOp::create(builder, location, head, ValueRange{next});
    builder.setInsertionPointToStart(done);
    LLVM::StoreOp::create(builder, location,
                          llvmConstant(builder, location, i32, 0),
                          evalNBAQueueField(builder, location, 1), 4);
    if (trackFIFO) {
      Value pending = LLVM::AddressOfOp::create(builder, location, pointer,
                                                fifoPendingName);
      Value zero = llvmConstant(builder, location, builder.getI8Type(), 0);
      LLVM::MemsetOp::create(
          builder, location, pending, zero,
          llvmConstant(builder, location, i64, fifoWords * 8), false);
    }
  }
  cf::BranchOp::create(builder, location, publicationEntry);
  builder.setInsertionPointToStart(publicationEntry);
}

LogicalResult NativeEvalPlanBuilder::emitDynamicNBASlotCommits() {
  llvm::SmallPtrSet<Block *, 32> emittedCommitCases;
  for (const DynamicEvalNBA &entry : dynamicEvalNBAs) {
    if (entry.atomicWidth)
      continue;
    // Fixed latches belong to the canonical barrier in a shared calendar.
    // Only the ordered queue is drained by this generated callback.
    if (!entry.queued &&
        ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
            module))
      continue;
    auto legacyIP = builder.saveInsertionPoint();
    Value validAddress, active;
    Block *nextDynamic;
    if (entry.queued) {
      Block *commit = queueCases.lookup(entry.site);
      if (!emittedCommitCases.insert(commit).second)
        continue;
      builder.setInsertionPointToStart(commit);
      if (orderedDirectGuard) {
        Block *direct = new Block, *canonical = new Block, *failed = new Block;
        nbaCommit.getBody().getBlocks().insert(
            Region::iterator(genericNBACommit), direct);
        nbaCommit.getBody().getBlocks().insert(
            Region::iterator(genericNBACommit), canonical);
        nbaCommit.getBody().getBlocks().insert(
            Region::iterator(genericNBACommit), failed);
        // LRM 4.5, 9.4.2, 10.4.2: ordered commits to a runtime-watched root
        // must notify its live waits at this barrier. Generated ingress alone
        // does not deliver a testbench task's clock event.
        Value directCommit =
            staticFanoutPlan.runtimeTransitionStates.contains(
                staticNBAPlan.roots[entry.rootIndex].static_state)
                ? llvmConstant(builder, location, builder.getI1Type(), 0)
                : orderedDirectGuard;
        cf::CondBranchOp::create(builder, location, directCommit, direct,
                                 ValueRange{}, canonical, ValueRange{});
        builder.setInsertionPointToStart(canonical);
        Value status =
            LLVM::CallOp::create(
                builder, location, TypeRange{i32},
                getNativeRuntimeCallee(
                    context, NativeRuntimeEntry::StaticNbaCommitOrdered),
                ValueRange{
                    nbaCommitEntry->getArgument(1),
                    llvmConstant(builder, location, i32, entry.rootIndex),
                    queueOffset,
                    llvmConstant(builder, location, i64, entry.width),
                    queueValue, queueUnknown})
                .getResult();
        Value ok = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, status,
            llvmConstant(builder, location, i32, TALOS_RT_OK));
        cf::CondBranchOp::create(builder, location, ok, queueAdvance,
                                 ValueRange{}, failed, ValueRange{});
        builder.setInsertionPointToStart(failed);
        LLVM::ReturnOp::create(builder, location, status);
        builder.setInsertionPointToStart(direct);
      }
      active = llvmConstant(builder, location, builder.getI1Type(), 1);
      nextDynamic = queueAdvance;
    } else {
      validAddress = LLVM::AddressOfOp::create(builder, location, pointer,
                                               entry.validName);
      auto valid =
          LLVM::LoadOp::create(builder, location, i32, validAddress, 4);
      // Each latch holds one site's update (siteExecutesAtMostOnce): a
      // publishing barrier captures the change of each one.
      if (vpi.allowsRead())
        ::talos::schedule::set<::talos::schedule::Field::EvalNbaRecordBoundary>(
            valid, builder.getUnitAttr());
      active =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                valid, llvmConstant(builder, location, i32, 0));
      // An empty latch must not read its stale payload.
      Block *commitDynamic = new Block;
      nextDynamic = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                             commitDynamic);
      nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                             nextDynamic);
      auto dispatch =
          cf::CondBranchOp::create(builder, location, active, commitDynamic,
                                   ValueRange{}, nextDynamic, ValueRange{});
      publicationActions.push_back(
          {entry.rootIndex, dispatch, nextDynamic, false});
      builder.setInsertionPointToStart(commitDynamic);
    }
    auto loadStaged = [&](StringRef name) -> Value {
      if (entry.queued)
        return name == entry.offsetName  ? queueOffset
               : name == entry.valueName ? queueValue
                                         : queueUnknown;
      return LLVM::LoadOp::create(
          builder, location, i64,
          LLVM::AddressOfOp::create(builder, location, pointer, name), 8);
    };
    // A fixed-target slot stages the offset its site is certified with
    // (siteFixedOffsets: the target captured at the enqueue, IEEE 1800-2023
    // 4.9.4 and 10.4.2). Use that constant, so that the range clipping and
    // window arithmetic below fold to a fixed-offset merge.
    auto offset = entry.queued
                      ? fixedQueueOffsets.lookup(queueCases.lookup(entry.site))
                      : entry.constantOffset;
    Value dynamicBit = offset ? llvmConstant(builder, location, i64, *offset)
                              : loadStaged(entry.offsetName);
    uint64_t rootWidth = staticNBAPlan.roots[entry.rootIndex].bit_width;
    auto publicationRange = builder.getDenseI64ArrayAttr(
        {static_cast<int64_t>(staticNBAPlan.generatedOffsets[entry.rootIndex]),
         static_cast<int64_t>(rootWidth)});
    Value zero64 = llvmConstant(builder, location, i64, 0);
    Value rootWidthValue = llvmConstant(builder, location, i64, rootWidth);
    Value lowerBound = llvmConstant(builder, location, i64,
                                    -static_cast<int64_t>(entry.width));
    Value belowEnd =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::slt,
                              dynamicBit, rootWidthValue);
    Value aboveBegin = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::sgt, dynamicBit, lowerBound);
    Value overlaps =
        arith::AndIOp::create(builder, location, belowEnd, aboveBegin);
    Value safeRequestedStart = arith::SelectOp::create(
        builder, location, overlaps, dynamicBit, zero64);
    Value maximumOffset =
        llvmConstant(builder, location, i64, rootWidth - entry.width);
    Value below =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::slt,
                              safeRequestedStart, zero64);
    Value above =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::sgt,
                              safeRequestedStart, maximumOffset);
    Value clampedLow = arith::SelectOp::create(builder, location, below, zero64,
                                               safeRequestedStart);
    Value safeDynamicBit = arith::SelectOp::create(builder, location, above,
                                                   maximumOffset, clampedLow);
    Value lowClip = arith::SelectOp::create(
        builder, location, below,
        arith::SubIOp::create(builder, location, zero64, safeRequestedStart),
        zero64);
    Value highClip = arith::SelectOp::create(
        builder, location, above,
        arith::SubIOp::create(builder, location, safeRequestedStart,
                              maximumOffset),
        zero64);
    Value lowContained = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, lowClip, zero64);
    Value fullyContained = arith::AndIOp::create(
        builder, location, lowContained,
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              highClip, zero64));
    Value dynamicByte =
        arith::ShRUIOp::create(builder, location, safeDynamicBit,
                               llvmConstant(builder, location, i64, 3));
    Value byteOffset = arith::AddIOp::create(
        builder, location, dynamicByte,
        llvmConstant(builder, location, i64,
                     staticNBAPlan.generatedOffsets[entry.rootIndex] / 8));
    // The selected window of a plane at the dynamic byte offset.
    auto loadWindow = [&](schedule::StatePlane plane, Type type) {
      return schedule::NativeStateLoadOp::create(builder, location, type, plane,
                                                 byteOffset, 0, 1);
    };
    // The clipped mask preserves every bit outside this canonical root,
    // including neighbors in the byte-rounded load/store window.
    auto storeWindow = [&](schedule::StatePlane plane, Value value) {
      auto store = schedule::NativeStateStoreOp::create(
          builder, location, value, plane, byteOffset, 0, 1);
      detail::setNativeAccessWrittenBits(store, publicationRange);
      return store;
    };
    active = arith::AndIOp::create(builder, location, active, overlaps);
    Value oldFieldValue = entryAlloca(builder, location, i64, 1, 8);
    Value oldFieldUnknown = entryAlloca(builder, location, i64, 1, 8);
    Value bitInByte = arith::AndIOp::create(
        builder, location, safeDynamicBit,
        llvmConstant(builder, location, i64, uint64_t{7}));
    Block *dynamicJoin = nullptr;
    if ((entry.width & 7) == 0) {
      Block *aligned = new Block;
      Block *unaligned = new Block;
      dynamicJoin = new Block;
      auto beforeGeneric = Region::iterator(genericNBACommit);
      nbaCommit.getBody().getBlocks().insert(beforeGeneric, aligned);
      beforeGeneric = Region::iterator(genericNBACommit);
      nbaCommit.getBody().getBlocks().insert(beforeGeneric, unaligned);
      beforeGeneric = Region::iterator(genericNBACommit);
      nbaCommit.getBody().getBlocks().insert(beforeGeneric, dynamicJoin);
      Value byteAligned =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                bitInByte,
                                llvmConstant(builder, location, i64, 0))
              .getResult();
      byteAligned =
          arith::AndIOp::create(builder, location, byteAligned, fullyContained);
      cf::CondBranchOp::create(builder, location, byteAligned, aligned,
                               ValueRange{}, unaligned, ValueRange{});

      builder.setInsertionPointToStart(aligned);
      IntegerType alignedType = IntegerType::get(context, entry.width);
      auto commitAlignedPlane = [&](schedule::StatePlane plane,
                                    StringRef stagedName, Value oldField) {
        Operation *oldLoad = loadWindow(plane, alignedType);
        Value old = oldLoad->getResult(0);
        if (plane == stateUnknown)
          detail::setNativeLatchDestination(oldLoad);
        LLVM::StoreOp::create(
            builder, location,
            resizeNativeInteger(builder, location, old, cast<IntegerType>(i64)),
            oldField, 8);
        Value staged64 = loadStaged(stagedName);
        Value staged =
            resizeNativeInteger(builder, location, staged64, alignedType);
        Operation *store =
            storeWindow(plane, arith::SelectOp::create(builder, location,
                                                       active, staged, old));
        if (plane == stateUnknown)
          detail::setNativeLatchDestination(store);
      };
      commitAlignedPlane(stateValue, entry.valueName, oldFieldValue);
      if (!forcedTwoStateEval)
        commitAlignedPlane(stateUnknown, entry.unknownName, oldFieldUnknown);
      else
        LLVM::StoreOp::create(builder, location,
                              llvmConstant(builder, location, i64, 0),
                              oldFieldUnknown, 8);
      cf::BranchOp::create(builder, location, dynamicJoin);
      builder.setInsertionPointToStart(unaligned);
    }
    // Load the exact byte window touched by an unaligned field. The state
    // planes carry an eight-byte guard, so a <=64-bit field can safely use its
    // width+7-bit window at the final root while the dynamic mask preserves
    // adjacent roots sharing those bytes.
    // LLVM stores an odd-width integer using its byte-rounded storage size.
    // The padding bits are not represented by the SSA value and therefore
    // cannot participate in the merge below.  Use an explicitly byte-sized
    // window so an unaligned dynamic field cannot clear the first bit of the
    // adjacent packed element (for example an i39 store for a 32-bit field
    // at bit offset 32 would otherwise overwrite bit 39).
    uint64_t windowWidth = llvm::alignTo(entry.width + 7, uint64_t{8});
    IntegerType windowType = IntegerType::get(context, windowWidth);
    Value windowShift =
        resizeNativeInteger(builder, location, bitInByte, windowType);
    uint64_t fieldMask =
        entry.width == 64 ? UINT64_MAX : (uint64_t{1} << entry.width) - 1;
    Value unshiftedMask =
        llvmConstant(builder, location, windowType, fieldMask);
    Value windowLowClip =
        resizeNativeInteger(builder, location, lowClip, windowType);
    Value windowHighClip =
        resizeNativeInteger(builder, location, highClip, windowType);
    Value destinationMask =
        arith::ShRUIOp::create(builder, location, unshiftedMask, windowLowClip);
    destinationMask = arith::ShLIOp::create(builder, location, destinationMask,
                                            windowHighClip);
    Value shiftedMask =
        arith::ShLIOp::create(builder, location, destinationMask, windowShift);
    Value oldValue = loadWindow(stateValue, windowType)->getResult(0);
    Value oldSelectedValue = arith::AndIOp::create(
        builder, location,
        arith::ShRUIOp::create(builder, location, oldValue, windowShift),
        unshiftedMask);
    oldSelectedValue = arith::ShRUIOp::create(builder, location,
                                              oldSelectedValue, windowHighClip);
    oldSelectedValue = arith::ShLIOp::create(builder, location,
                                             oldSelectedValue, windowLowClip);
    LLVM::StoreOp::create(builder, location,
                          resizeNativeInteger(builder, location,
                                              oldSelectedValue,
                                              cast<IntegerType>(i64)),
                          oldFieldValue, 8);
    Value staged64 = loadStaged(entry.valueName);
    Value stagedValue =
        resizeNativeInteger(builder, location, staged64, windowType);
    stagedValue =
        arith::ShRUIOp::create(builder, location, stagedValue, windowLowClip);
    stagedValue =
        arith::ShLIOp::create(builder, location, stagedValue, windowHighClip);
    stagedValue = arith::ShLIOp::create(
        builder, location,
        arith::AndIOp::create(builder, location, stagedValue, destinationMask),
        windowShift);
    Value mergedValue = arith::XOrIOp::create(
        builder, location, oldValue,
        arith::AndIOp::create(
            builder, location,
            arith::XOrIOp::create(builder, location, oldValue, stagedValue),
            shiftedMask));
    storeWindow(stateValue, arith::SelectOp::create(builder, location, active,
                                                    mergedValue, oldValue));
    if (!forcedTwoStateEval) {
      Operation *oldUnknownLoad = loadWindow(stateUnknown, windowType);
      Value oldUnknown = oldUnknownLoad->getResult(0);
      detail::setNativeLatchDestination(oldUnknownLoad);
      Value oldSelectedUnknown = arith::AndIOp::create(
          builder, location,
          arith::ShRUIOp::create(builder, location, oldUnknown, windowShift),
          unshiftedMask);
      oldSelectedUnknown = arith::ShRUIOp::create(
          builder, location, oldSelectedUnknown, windowHighClip);
      oldSelectedUnknown = arith::ShLIOp::create(
          builder, location, oldSelectedUnknown, windowLowClip);
      LLVM::StoreOp::create(builder, location,
                            resizeNativeInteger(builder, location,
                                                oldSelectedUnknown,
                                                cast<IntegerType>(i64)),
                            oldFieldUnknown, 8);
      Value stagedUnknown64 = loadStaged(entry.unknownName);
      Value stagedUnknown =
          resizeNativeInteger(builder, location, stagedUnknown64, windowType);
      stagedUnknown = arith::ShRUIOp::create(builder, location, stagedUnknown,
                                             windowLowClip);
      stagedUnknown = arith::ShLIOp::create(builder, location, stagedUnknown,
                                            windowHighClip);
      stagedUnknown = arith::ShLIOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, stagedUnknown,
                                destinationMask),
          windowShift);
      Value mergedUnknown = arith::XOrIOp::create(
          builder, location, oldUnknown,
          arith::AndIOp::create(builder, location,
                                arith::XOrIOp::create(builder, location,
                                                      oldUnknown,
                                                      stagedUnknown),
                                shiftedMask));
      Operation *store = storeWindow(
          stateUnknown, arith::SelectOp::create(builder, location, active,
                                                mergedUnknown, oldUnknown));
      detail::setNativeLatchDestination(store);
    } else
      LLVM::StoreOp::create(builder, location,
                            llvmConstant(builder, location, i64, 0),
                            oldFieldUnknown, 8);
    if (dynamicJoin) {
      cf::BranchOp::create(builder, location, dynamicJoin);
      builder.setInsertionPointToStart(dynamicJoin);
    }
    if (!entry.queued)
      LLVM::StoreOp::create(builder, location,
                            llvmConstant(builder, location, i32, 0),
                            validAddress, 4);
    Value oldPublishedValue =
        LLVM::LoadOp::create(builder, location, i64, oldFieldValue, 8);
    Value oldPublishedUnknown =
        LLVM::LoadOp::create(builder, location, i64, oldFieldUnknown, 8);
    Value stagedPublishedValue = loadStaged(entry.valueName);
    Value stagedPublishedUnknown = loadStaged(entry.unknownName);
    Value publishedMask = llvmConstant(
        builder, location, i64,
        entry.width == 64 ? UINT64_MAX : (uint64_t{1} << entry.width) - 1);
    Value requestedMask =
        arith::ShRUIOp::create(builder, location, publishedMask, highClip);
    requestedMask =
        arith::ShLIOp::create(builder, location, requestedMask, lowClip);
    requestedMask = arith::SelectOp::create(builder, location, active,
                                            requestedMask, zero64);
    auto mergePublished = [&](Value oldValue, Value stagedValue) {
      Value requested =
          arith::AndIOp::create(builder, location, stagedValue, requestedMask);
      return arith::OrIOp::create(
          builder, location, requested,
          arith::AndIOp::create(
              builder, location, oldValue,
              arith::XOrIOp::create(
                  builder, location, requestedMask,
                  llvmConstant(builder, location, i64, UINT64_MAX))));
    };
    Value newPublishedValue = arith::SelectOp::create(
        builder, location, active,
        mergePublished(oldPublishedValue, stagedPublishedValue),
        oldPublishedValue);
    Value newPublishedUnknown = arith::SelectOp::create(
        builder, location, active,
        mergePublished(oldPublishedUnknown, stagedPublishedUnknown),
        oldPublishedUnknown);
    uint64_t publishedMaskBits =
        entry.width == 64 ? UINT64_MAX : (uint64_t{1} << entry.width) - 1;
    auto invertPublished = [&](Value value) {
      return arith::XOrIOp::create(
          builder, location, value,
          llvmConstant(builder, location, i64, UINT64_MAX));
    };
    Value widthMask = llvmConstant(builder, location, i64, publishedMaskBits);
    Value oldKnown = arith::AndIOp::create(
        builder, location, invertPublished(oldPublishedUnknown), widthMask);
    Value newKnown = arith::AndIOp::create(
        builder, location, invertPublished(newPublishedUnknown), widthMask);
    Value oldZero = arith::AndIOp::create(builder, location, oldKnown,
                                          invertPublished(oldPublishedValue));
    Value oldOne =
        arith::AndIOp::create(builder, location, oldKnown, oldPublishedValue);
    Value newZero = arith::AndIOp::create(builder, location, newKnown,
                                          invertPublished(newPublishedValue));
    Value newOne =
        arith::AndIOp::create(builder, location, newKnown, newPublishedValue);
    Value valueChanged = arith::XOrIOp::create(
        builder, location, oldPublishedValue, newPublishedValue);
    Value changed = arith::AndIOp::create(
        builder, location,
        arith::OrIOp::create(builder, location, valueChanged,
                             arith::XOrIOp::create(builder, location,
                                                   oldPublishedUnknown,
                                                   newPublishedUnknown)),
        widthMask);
    const talos_rt_static_nba_root &dynamicRoot = nbaRoots[entry.rootIndex];
    auto dynamicFanout = fanoutIndicesOf(dynamicRoot.static_state);
    if (entry.queued && !dynamicFanout.empty() &&
        (native::has<native::ReadableEvalState>(module) ||
         schedule::has<schedule::Field::EvalRuntimeCalendar>(module))) {
      // The record is committed. An unchanged four-state field cannot wake
      // a reader (9.4.2), even when the record's target is dynamic. Preserve
      // every wake collected by earlier records in the same NBA barrier.
      Block *publish = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(nextDynamic),
                                             publish);
      cf::CondBranchOp::create(
          builder, location,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                changed, zero64),
          publish, ValueRange{}, nextDynamic, ValueRange{});
      builder.setInsertionPointToStart(publish);
    }
    Value fromZero = arith::AndIOp::create(builder, location, oldZero,
                                           invertPublished(newZero));
    Value posedge = arith::AndIOp::create(
        builder, location,
        arith::OrIOp::create(builder, location, fromZero,
                             arith::AndIOp::create(builder, location,
                                                   oldPublishedUnknown,
                                                   newOne)),
        widthMask);
    Value fromOne = arith::AndIOp::create(builder, location, oldOne,
                                          invertPublished(newOne));
    Value negedge = arith::AndIOp::create(
        builder, location,
        arith::OrIOp::create(builder, location, fromOne,
                             arith::AndIOp::create(builder, location,
                                                   oldPublishedUnknown,
                                                   newZero)),
        widthMask);
    // A fixed NBA record and its wait ranges have compile-time coordinates.
    // Combine all destinations with the same predicate and bitmap word. This
    // keeps FIFO replay and the per-record old/new edge, without generating
    // dynamic overlap arithmetic or a separate update per subscriber.
    bool fixedFanout = entry.queued && offset && *offset <= rootWidth &&
                       entry.width <= rootWidth - *offset;
    if (fixedFanout) {
      using WakeKey = std::tuple<uint32_t, uint64_t, unsigned, uint32_t>;
      llvm::MapVector<WakeKey, uint64_t> wakes;
      for (unsigned fanoutIndex : dynamicFanout) {
        const auto &fanout = fanoutEntries[fanoutIndex];
        uint64_t low = std::max<uint64_t>(*offset, fanout.low_bit);
        uint64_t end = std::min<uint64_t>(
            *offset + entry.width, uint64_t{fanout.low_bit} + fanout.bit_width);
        if (low >= end)
          continue;
        uint64_t mask = (UINT64_MAX >> (64 - (end - low))) << (low - *offset);
        bool direct = fanoutRoute(fanout) == TALOS_RT_FANOUT_DIRECT &&
                      fanout.merged_bit < directActivationWordCount * 64;
        uint32_t bit = direct ? fanout.merged_bit : fanout.compute_node;
        if (bit / 64 >=
                (direct ? directActivationWordCount : activationWordCount) ||
            !(direct ? activatedDirect : activatedNodes))
          return module.emitError(
              "fixed NBA fanout has no generated activation target");
        wakes[{fanout.edge, mask, direct, bit / 64}] |= uint64_t{1}
                                                        << (bit % 64);
      }
      llvm::MapVector<std::pair<unsigned, uint32_t>, Value> additions;
      for (const auto &wake : wakes) {
        auto [edge, mask, direct, word] = wake.first;
        Value bits = changed;
        if (edge == TALOS_RT_WAIT_EDGE_POSEDGE)
          bits = posedge;
        else if (edge == TALOS_RT_WAIT_EDGE_NEGEDGE)
          bits = negedge;
        else if (edge == TALOS_RT_WAIT_EDGE_BOTH)
          bits = arith::OrIOp::create(builder, location, posedge, negedge);
        Value tested =
            arith::AndIOp::create(builder, location, bits,
                                  llvmConstant(builder, location, i64, mask));
        Value triggered = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, tested, zero64);
        Value add = arith::SelectOp::create(
            builder, location, triggered,
            llvmConstant(builder, location, i64, wake.second), zero64);
        auto &pending = additions[{direct, word}];
        pending =
            pending
                ? Value(arith::OrIOp::create(builder, location, pending, add))
                : add;
      }
      for (auto &addition : additions) {
        auto [direct, word] = addition.first;
        Value address = byteGEP(builder, location,
                                direct ? activatedDirect : activatedNodes,
                                uint64_t{word} * sizeof(uint64_t));
        Value prior = LLVM::LoadOp::create(builder, location, i64, address, 8);
        LLVM::StoreOp::create(
            builder, location,
            arith::OrIOp::create(builder, location, prior, addition.second),
            address, 8);
      }
    } else {
      Value publishedStart =
          arith::AddIOp::create(builder, location, safeDynamicBit, highClip);
      Value publishedWidth = arith::SubIOp::create(
          builder, location,
          arith::SubIOp::create(
              builder, location,
              llvmConstant(builder, location, i64, entry.width), lowClip),
          highClip);
      for (uint32_t fanoutIndex : dynamicFanout) {
        const talos_rt_static_fanout_entry &fanout = fanoutEntries[fanoutIndex];
        if (fanout.bit_width == 0)
          continue;
        Value writeHigh = arith::AddIOp::create(builder, location,
                                                publishedStart, publishedWidth);
        Value fanoutLow = llvmConstant(builder, location, i64, fanout.low_bit);
        Value fanoutHigh = llvmConstant(builder, location, i64,
                                        fanout.low_bit + fanout.bit_width);
        Value dynamicAbove =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::uge,
                                  publishedStart, fanoutLow);
        Value overlapLow = arith::SelectOp::create(
            builder, location, dynamicAbove, publishedStart, fanoutLow);
        Value dynamicBelow =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ule,
                                  writeHigh, fanoutHigh);
        Value overlapHigh = arith::SelectOp::create(
            builder, location, dynamicBelow, writeHigh, fanoutHigh);
        Value overlaps =
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ult,
                                  overlapLow, overlapHigh);
        Value localLow = arith::SubIOp::create(builder, location, overlapLow,
                                               publishedStart);
        Value overlapWidth =
            arith::SubIOp::create(builder, location, overlapHigh, overlapLow);
        Value safeLocalLow =
            arith::SelectOp::create(builder, location, overlaps, localLow,
                                    llvmConstant(builder, location, i64, 0));
        Value safeOverlapWidth =
            arith::SelectOp::create(builder, location, overlaps, overlapWidth,
                                    llvmConstant(builder, location, i64, 1));
        Value observed = changed;
        switch (fanout.edge) {
        case TALOS_RT_WAIT_EDGE_POSEDGE:
          observed = posedge;
          break;
        case TALOS_RT_WAIT_EDGE_NEGEDGE:
          observed = negedge;
          break;
        case TALOS_RT_WAIT_EDGE_BOTH:
          observed = arith::OrIOp::create(builder, location, posedge, negedge);
          break;
        default:
          break;
        }
        // Edge masks above use the source-language field coordinates.  Remove
        // the invalid low prefix so bit zero now names `publishedStart`, which
        // is the coordinate used by the fanout overlap below.
        observed = arith::ShRUIOp::create(builder, location, observed, lowClip);
        Value selectedObserved =
            arith::ShRUIOp::create(builder, location, observed, safeLocalLow);
        Value maskShift = arith::SubIOp::create(
            builder, location, llvmConstant(builder, location, i64, 64),
            safeOverlapWidth);
        Value overlapMask = arith::ShRUIOp::create(
            builder, location, llvmConstant(builder, location, i64, UINT64_MAX),
            maskShift);
        Value observedOverlap = arith::AndIOp::create(
            builder, location, selectedObserved, overlapMask);
        Value anyObserved = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::ne, observedOverlap,
            llvmConstant(builder, location, i64, 0));
        Value triggered =
            arith::AndIOp::create(builder, location, overlaps, anyObserved);
        bool direct = fanoutRoute(fanout) == TALOS_RT_FANOUT_DIRECT &&
                      fanout.merged_bit < directActivationWordCount * 64 &&
                      directActivationWordCount != 0;
        Value activation = direct ? activatedDirect : activatedNodes;
        uint32_t activationBit =
            direct ? fanout.merged_bit : fanout.compute_node;
        uint32_t activationWords =
            direct ? directActivationWordCount : activationWordCount;
        if (!activation || activationBit >= activationWords * 64)
          return module.emitError(
              "dynamic NBA fanout has no generated activation target");
        Value activationAddress =
            byteGEP(builder, location, activation,
                    uint64_t{activationBit / 64} * sizeof(uint64_t));
        Value priorActivation =
            LLVM::LoadOp::create(builder, location, i64, activationAddress, 8);
        Value activationMask = llvmConstant(
            builder, location, i64, uint64_t{1} << (activationBit % 64));
        Value selectedActivation = arith::SelectOp::create(
            builder, location, triggered, activationMask,
            llvmConstant(builder, location, i64, 0));
        LLVM::StoreOp::create(builder, location,
                              arith::OrIOp::create(builder, location,
                                                   priorActivation,
                                                   selectedActivation),
                              activationAddress, 8);
      }
    }
    cf::BranchOp::create(builder, location, nextDynamic);
    if (entry.queued)
      builder.restoreInsertionPoint(legacyIP);
    else
      builder.setInsertionPointToStart(nextDynamic);
  }
  // Every fixed slot was consumed above, and the commit runs no actor before
  // this store, so no slot is restaged before the coordinator's next
  // quiescence test (applying the whole batch first is an order IEEE
  // 1800-2023 4.4.2.2 and 4.5 permit). An early error return keeps the
  // summary set, which is conservative.
  if (hasDynamicNBASlots) {
    Value notPending = llvmConstant(builder, location, i32, 0);
    LLVM::StoreOp::create(builder, location, notPending,
                          LLVM::AddressOfOp::create(builder, location, pointer,
                                                    evalDynamicNBAPendingName),
                          4);
  }
  return success();
}

Block *NativeEvalPlanBuilder::nextWordAfter(uint32_t current) {
  for (uint32_t word = current + 1; word != nbaDirtyWordCount; ++word)
    if (wordBlocks[word])
      return wordBlocks[word];
  return genericNBACommit;
}

uint64_t NativeEvalPlanBuilder::scalarMask(uint64_t width) {
  return width == 64 ? UINT64_MAX : (uint64_t{1} << width) - 1;
}

Value NativeEvalPlanBuilder::loadRoot(schedule::StatePlane plane,
                                      uint64_t offset, uint64_t width) {
  uint64_t firstByte = offset / 8;
  uint64_t shift = offset % 8;
  if (shift == 0 && width < 8) {
    Value exact = schedule::NativeStateLoadOp::create(
                      builder, location, builder.getI8Type(), plane, Value{},
                      firstByte, 1)
                      ->getResult(0);
    exact = arith::AndIOp::create(builder, location, exact,
                                  llvmConstant(builder, location,
                                               builder.getI8Type(),
                                               scalarMask(width)));
    return LLVM::ZExtOp::create(builder, location, i64, exact).getResult();
  }
  if (shift == 0 && (width == 8 || width == 16 || width == 32 || width == 64)) {
    IntegerType rootType = IntegerType::get(context, width);
    Value exact = schedule::NativeStateLoadOp::create(
                      builder, location, rootType, plane, Value{}, firstByte, 1)
                      ->getResult(0);
    return width == 64 ? exact
                       : LLVM::ZExtOp::create(builder, location, i64, exact)
                             .getResult();
  }
  Value low = schedule::NativeStateLoadOp::create(builder, location, i64, plane,
                                                  Value{}, firstByte, 1)
                  ->getResult(0);
  Value value = low;
  if (shift != 0)
    value = arith::ShRUIOp::create(builder, location, value,
                                   llvmConstant(builder, location, i64, shift));
  if (width > 64 - shift) {
    Value high = schedule::NativeStateLoadOp::create(builder, location,
                                                     builder.getI8Type(), plane,
                                                     Value{}, firstByte + 8, 1)
                     ->getResult(0);
    high = LLVM::ZExtOp::create(builder, location, i64, high);
    high =
        arith::ShLIOp::create(builder, location, high,
                              llvmConstant(builder, location, i64, 64 - shift));
    value = arith::OrIOp::create(builder, location, value, high);
  }
  return arith::AndIOp::create(
             builder, location, value,
             llvmConstant(builder, location, i64, scalarMask(width)))
      .getResult();
}

void NativeEvalPlanBuilder::storeRoot(schedule::StatePlane plane,
                                      uint64_t offset, uint64_t width,
                                      Value value) {
  uint64_t firstByte = offset / 8;
  uint64_t shift = offset % 8;
  if (shift == 0 && width < 8) {
    Value exact =
        LLVM::TruncOp::create(builder, location, builder.getI8Type(), value);
    schedule::NativeStateStoreOp::create(builder, location, exact, plane,
                                         Value{}, firstByte, 1);
    return;
  }
  if (shift == 0 && (width == 8 || width == 16 || width == 32 || width == 64)) {
    IntegerType rootType = IntegerType::get(context, width);
    Value exact =
        width == 64 ? value
                    : LLVM::TruncOp::create(builder, location, rootType, value)
                          .getResult();
    schedule::NativeStateStoreOp::create(builder, location, exact, plane,
                                         Value{}, firstByte, 1);
    return;
  }
  Value oldLow = schedule::NativeStateLoadOp::create(
                     builder, location, i64, plane, Value{}, firstByte, 1)
                     ->getResult(0);
  uint64_t lowMask = scalarMask(width) << shift;
  Value cleared =
      arith::AndIOp::create(builder, location, oldLow,
                            llvmConstant(builder, location, i64, ~lowMask));
  Value positioned = value;
  if (shift != 0)
    positioned =
        arith::ShLIOp::create(builder, location, positioned,
                              llvmConstant(builder, location, i64, shift));
  positioned =
      arith::AndIOp::create(builder, location, positioned,
                            llvmConstant(builder, location, i64, lowMask));
  schedule::NativeStateStoreOp::create(
      builder, location,
      arith::OrIOp::create(builder, location, cleared, positioned), plane,
      Value{}, firstByte, 1);
  if (width <= 64 - shift)
    return;
  uint64_t highWidth = width - (64 - shift);
  uint8_t highMask = static_cast<uint8_t>((uint16_t{1} << highWidth) - 1);
  Value oldHigh = schedule::NativeStateLoadOp::create(
                      builder, location, builder.getI8Type(), plane, Value{},
                      firstByte + 8, 1)
                      ->getResult(0);
  Value highValue =
      arith::ShRUIOp::create(builder, location, value,
                             llvmConstant(builder, location, i64, 64 - shift));
  highValue =
      LLVM::TruncOp::create(builder, location, builder.getI8Type(), highValue);
  Value newHigh = arith::OrIOp::create(
      builder, location,
      arith::AndIOp::create(builder, location, oldHigh,
                            llvmConstant(builder, location, builder.getI8Type(),
                                         static_cast<uint8_t>(~highMask))),
      arith::AndIOp::create(
          builder, location, highValue,
          llvmConstant(builder, location, builder.getI8Type(), highMask)));
  schedule::NativeStateStoreOp::create(builder, location, newHigh, plane,
                                       Value{}, firstByte + 8, 1);
}

void NativeEvalPlanBuilder::prepareScalarNBACommit() {
  for (const auto &roots : scalarRootsByWord)
    scalarCount += roots.size();
  scalarEntry = builder.getInsertionBlock();
  for (Block &block : nbaCommit.getBody())
    beforeScalar.insert(&block);

  wordBlocks = SmallVector<Block *>(nbaDirtyWordCount);
  for (uint32_t word = 0; word != nbaDirtyWordCount; ++word)
    if (!scalarRootsByWord[word].empty()) {
      wordBlocks[word] = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(genericNBACommit),
                                             wordBlocks[word]);
    }
  Block *firstWord = genericNBACommit;
  for (Block *block : wordBlocks)
    if (block) {
      firstWord = block;
      break;
    }
  cf::BranchOp::create(builder, location, firstWord);
}

void NativeEvalPlanBuilder::emitScalarNBACommitWords() {
  for (uint32_t word = 0; word != nbaDirtyWordCount; ++word) {
    if (!wordBlocks[word])
      continue;
    builder.setInsertionPointToStart(wordBlocks[word]);
    Value dirty =
        loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
    Value wordEmpty =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              dirty, llvmConstant(builder, location, i64, 0));
    Block *next = nextWordAfter(word);
    Block *firstRoot = new Block;
    nbaCommit.getBody().getBlocks().insert(Region::iterator(next), firstRoot);
    cf::CondBranchOp::create(builder, location, wordEmpty, next, ValueRange{},
                             firstRoot, ValueRange{});

    Block *rootBlock = firstRoot;
    Block *afterGroup = next;
    // Keep dense roots in source order, but skip clean clusters with one
    // mask test instead of visiting every root in a nonempty 64-bit word.
    constexpr unsigned rootsPerGroup = 8;

    for (auto [position, rootIndex] :
         llvm::enumerate(scalarRootsByWord[word])) {
      if (scalarRootsByWord[word].size() > rootsPerGroup &&
          position % rootsPerGroup == 0) {
        size_t groupEnd =
            std::min(position + rootsPerGroup, scalarRootsByWord[word].size());
        afterGroup =
            groupEnd == scalarRootsByWord[word].size() ? next : new Block;
        if (afterGroup != next)
          nbaCommit.getBody().getBlocks().insert(Region::iterator(next),
                                                 afterGroup);
        Block *firstInGroup = new Block;
        nbaCommit.getBody().getBlocks().insert(Region::iterator(afterGroup),
                                               firstInGroup);
        uint64_t groupMask = 0;
        for (size_t index = position; index != groupEnd; ++index)
          groupMask |= uint64_t{1} << (scalarRootsByWord[word][index] % 64);
        builder.setInsertionPointToStart(rootBlock);
        Value groupEmpty = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            arith::AndIOp::create(
                builder, location, dirty,
                llvmConstant(builder, location, i64, groupMask)),
            llvmConstant(builder, location, i64, 0));
        cf::CondBranchOp::create(builder, location, groupEmpty, afterGroup,
                                 ValueRange{}, firstInGroup, ValueRange{});
        rootBlock = firstInGroup;
      }
      const talos_rt_static_nba_root &root = nbaRoots[rootIndex];
      uint64_t offset = staticNBAPlan.generatedOffsets[rootIndex];
      uint32_t fixedCommitRegion =
          staticNBAPlan.generatedCommitRegions[rootIndex];
      bool fixedRegionStage = fixedCommitRegion != UINT32_MAX;
      bool fullRootStage =
          rootIndex < staticNBAPlan.generatedFullRootStages.size() &&
          staticNBAPlan.generatedFullRootStages[rootIndex];
      uint64_t fixedWriteMask =
          rootIndex < staticNBAPlan.generatedFixedWriteMasks.size()
              ? staticNBAPlan.generatedFixedWriteMasks[rootIndex]
              : 0;
      StringRef accumulator = staticNBAPlan.generatedAccumulators[rootIndex];
      Block *afterRoot = position + 1 == scalarRootsByWord[word].size() ||
                                 (position + 1) % rootsPerGroup == 0
                             ? afterGroup
                             : new Block;
      if (afterRoot != afterGroup)
        nbaCommit.getBody().getBlocks().insert(Region::iterator(afterGroup),
                                               afterRoot);
      Block *commitRoot = new Block;
      nbaCommit.getBody().getBlocks().insert(Region::iterator(afterRoot),
                                             commitRoot);
      builder.setInsertionPointToStart(rootBlock);
      // Extract the one-bit predicate directly. On x86 this gives instruction
      // selection a `bt`/shift-immediate shape for upper-half roots instead of
      // materializing a 64-bit mask in a register at every barrier.
      Value selected = arith::TruncIOp::create(
          builder, location, builder.getI1Type(),
          arith::ShRUIOp::create(
              builder, location, dirty,
              llvmConstant(builder, location, i64, rootIndex % 64)));
      Value accumulatorBase = schedule::NativeNBAAccumulatorAddressOp::create(
          builder, location, accumulator);
      Value regionMatches;
      if (fixedRegionStage) {
        regionMatches = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            nbaCommitEntry->getArgument(2),
            llvmConstant(builder, location, i32, fixedCommitRegion));
      } else {
        Value valid = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::Valid, 0, 4);
        Value region = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::ExecRegion, 0,
            4);
        regionMatches = arith::AndIOp::create(
            builder, location,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  valid,
                                  llvmConstant(builder, location, i32, 0)),
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  region, nbaCommitEntry->getArgument(2)));
      }
      Value validRoot =
          arith::AndIOp::create(builder, location, selected, regionMatches);
      auto dispatch =
          cf::CondBranchOp::create(builder, location, validRoot, commitRoot,
                                   ValueRange{}, afterRoot, ValueRange{});
      publicationActions.push_back({rootIndex, dispatch, afterRoot, true});

      builder.setInsertionPointToStart(commitRoot);
      // Consume only the roots this barrier commits. A runtime-executed actor
      // stages its NBA in the canonical accumulator (IEEE 1800-2023 4.9.4,
      // 10.4.2); that root, or any other root sharing the word, keeps its bit
      // for the canonical index owner instead of losing its update.
      {
        Value current = loadNBAIndex(builder, location,
                                     schedule::NBAIndex::DirtyRoots, word);
        storeNBAIndex(builder, location,
                      arith::AndIOp::create(
                          builder, location, current,
                          llvmConstant(builder, location, i64,
                                       ~(uint64_t{1} << (rootIndex % 64)))),
                      schedule::NBAIndex::DirtyRoots, word);
      }
      Value stagedValue = schedule::NativeNBAAccumulatorLoadOp::create(
          builder, location, i64, accumulatorBase, NBAField::Value, 0, 8);
      Value stagedUnknown;
      if (forcedTwoStateEval) {
        stagedUnknown = llvmConstant(builder, location, i64, 0);
      } else {
        // The two-state commit variants read this staged X/Z data, which an
        // earlier four-state slot may have left, as zero.
        stagedUnknown = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i64, accumulatorBase, NBAField::Unknown, 0, 8);
      }
      Value writeMask;
      if (fixedWriteMask != 0) {
        writeMask = llvmConstant(builder, location, i64, fixedWriteMask);
      } else {
        // The NBA prefix consumes the captured mask even after claiming its
        // dirty word (LRM 4.9.4/10.4.2); it is not a test for a new stage.
        auto capturedMask = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i64, accumulatorBase, NBAField::WriteMask, 0, 8);
        capturedMask.setAtCommit(true);
        writeMask = arith::AndIOp::create(
            builder, location, capturedMask,
            llvmConstant(builder, location, i64, scalarMask(root.bit_width)));
      }
      Value oldValue = loadRoot(stateValue, offset, root.bit_width);
      Value oldUnknown = forcedTwoStateEval
                             ? llvmConstant(builder, location, i64, 0)
                             : loadRoot(stateUnknown, offset, root.bit_width);
      Value inverseMask = arith::XOrIOp::create(
          builder, location, writeMask,
          llvmConstant(builder, location, i64, UINT64_MAX));
      Value newValue = arith::OrIOp::create(
          builder, location,
          arith::AndIOp::create(builder, location, oldValue, inverseMask),
          arith::AndIOp::create(builder, location, stagedValue, writeMask));
      Value newUnknown =
          forcedTwoStateEval
              ? llvmConstant(builder, location, i64, 0)
              : arith::OrIOp::create(
                    builder, location,
                    arith::AndIOp::create(builder, location, oldUnknown,
                                          inverseMask),
                    arith::AndIOp::create(builder, location, stagedUnknown,
                                          writeMask))
                    .getResult();
      storeRoot(stateValue, offset, root.bit_width, newValue);
      if (!forcedTwoStateEval)
        storeRoot(stateUnknown, offset, root.bit_width, newUnknown);
      if (!staticNBAPlan.generatedCompactStages[rootIndex] ||
          (fixedWriteMask == 0 && !fullRootStage)) {
        schedule::NativeNBAAccumulatorStoreOp::create(
            builder, location, llvmConstant(builder, location, i64, 0),
            accumulatorBase, NBAField::WriteMask, 0, 8);
        schedule::NativeNBAAccumulatorStoreOp::create(
            builder, location, llvmConstant(builder, location, i32, 0),
            accumulatorBase, NBAField::Valid, 0, 4);
      }
      Value changed = arith::OrIOp::create(
          builder, location,
          arith::XOrIOp::create(builder, location, oldValue, newValue),
          arith::XOrIOp::create(builder, location, oldUnknown, newUnknown));
      // A change watcher also wakes on a bit that changed and changed back
      // within this barrier. Only change triggers read `changed`; a tracked
      // root has no edge watcher.
      if (rootIndex < staticNBAPlan.trackTransients.size() &&
          staticNBAPlan.trackTransients[rootIndex]) {
        changed = arith::OrIOp::create(
            builder, location, changed,
            arith::AndIOp::create(builder, location,
                                  schedule::NativeNBAAccumulatorLoadOp::create(
                                      builder, location, i64, accumulatorBase,
                                      NBAField::Transient, 0, 8),
                                  llvmConstant(builder, location, i64,
                                               scalarMask(root.bit_width))));
        schedule::NativeNBAAccumulatorStoreOp::create(
            builder, location, llvmConstant(builder, location, i64, 0),
            accumulatorBase, NBAField::Transient, 0, 8);
      }
      struct TriggerGroup {
        uint32_t edge;
        uint64_t mask;
        SmallVector<uint64_t> nodes;
        SmallVector<uint64_t> direct;
      };
      SmallVector<TriggerGroup> groups;
      for (uint32_t fanoutIndex : fanoutIndicesOf(root.static_state)) {
        const talos_rt_static_fanout_entry &entry = fanoutEntries[fanoutIndex];
        if (entry.low_bit >= root.bit_width)
          continue;
        uint64_t high =
            std::min<uint64_t>(root.bit_width, entry.low_bit + entry.bit_width);
        if (entry.low_bit >= high)
          continue;
        uint64_t mask = scalarMask(high - entry.low_bit) << entry.low_bit;
        auto group = llvm::find_if(groups, [&](const TriggerGroup &candidate) {
          return candidate.edge == entry.edge && candidate.mask == mask;
        });
        if (group == groups.end()) {
          groups.push_back(
              {entry.edge, mask, SmallVector<uint64_t>(activationWordCount, 0),
               SmallVector<uint64_t>(directActivationWordCount, 0)});
          group = std::prev(groups.end());
        }
        if (fanoutRoute(entry) == TALOS_RT_FANOUT_DIRECT &&
            entry.merged_bit < directActivationWordCount * 64 &&
            directActivationWordCount != 0)
          group->direct[entry.merged_bit / 64] |= uint64_t{1}
                                                  << (entry.merged_bit % 64);
        else
          group->nodes[entry.compute_node / 64] |= uint64_t{1}
                                                   << (entry.compute_node % 64);
      }
      if (!groups.empty()) {
        Value widthMask =
            llvmConstant(builder, location, i64, scalarMask(root.bit_width));
        auto invert = [&](Value value) {
          return arith::XOrIOp::create(
                     builder, location, value,
                     llvmConstant(builder, location, i64, UINT64_MAX))
              .getResult();
        };
        Value oldKnown = arith::AndIOp::create(builder, location,
                                               invert(oldUnknown), widthMask);
        Value newKnown = arith::AndIOp::create(builder, location,
                                               invert(newUnknown), widthMask);
        Value oldZero = arith::AndIOp::create(builder, location, oldKnown,
                                              invert(oldValue));
        Value oldOne =
            arith::AndIOp::create(builder, location, oldKnown, oldValue);
        Value newZero = arith::AndIOp::create(builder, location, newKnown,
                                              invert(newValue));
        Value newOne =
            arith::AndIOp::create(builder, location, newKnown, newValue);
        Value posedge = arith::AndIOp::create(
            builder, location,
            arith::OrIOp::create(
                builder, location,
                arith::AndIOp::create(builder, location, oldZero,
                                      invert(newZero)),
                arith::AndIOp::create(builder, location, oldUnknown, newOne)),
            widthMask);
        Value negedge = arith::AndIOp::create(
            builder, location,
            arith::OrIOp::create(
                builder, location,
                arith::AndIOp::create(builder, location, oldOne,
                                      invert(newOne)),
                arith::AndIOp::create(builder, location, oldUnknown, newZero)),
            widthMask);
        for (const TriggerGroup &group : groups) {
          Value observed = changed;
          switch (group.edge) {
          case TALOS_RT_WAIT_EDGE_POSEDGE:
            observed = posedge;
            break;
          case TALOS_RT_WAIT_EDGE_NEGEDGE:
            observed = negedge;
            break;
          case TALOS_RT_WAIT_EDGE_BOTH:
            observed =
                arith::OrIOp::create(builder, location, posedge, negedge);
            break;
          default:
            break;
          }
          Value triggered = arith::CmpIOp::create(
              builder, location, arith::CmpIPredicate::ne,
              arith::AndIOp::create(
                  builder, location, observed,
                  llvmConstant(builder, location, i64, group.mask)),
              llvmConstant(builder, location, i64, 0));
          for (auto [activationWord, nodeMask] : llvm::enumerate(group.nodes)) {
            if (nodeMask == 0)
              continue;
            Value address =
                byteGEP(builder, location, activatedNodes,
                        uint64_t{activationWord} * sizeof(uint64_t));
            Value active =
                LLVM::LoadOp::create(builder, location, i64, address, 8);
            Value selected = arith::SelectOp::create(
                builder, location, triggered,
                llvmConstant(builder, location, i64, nodeMask),
                llvmConstant(builder, location, i64, 0));
            LLVM::StoreOp::create(
                builder, location,
                arith::OrIOp::create(builder, location, active, selected),
                address, 8);
          }
          for (auto [activationWord, directMask] :
               llvm::enumerate(group.direct)) {
            if (directMask == 0)
              continue;
            Value address =
                byteGEP(builder, location, activatedDirect,
                        uint64_t{activationWord} * sizeof(uint64_t));
            Value active =
                LLVM::LoadOp::create(builder, location, i64, address, 8);
            Value selected = arith::SelectOp::create(
                builder, location, triggered,
                llvmConstant(builder, location, i64, directMask),
                llvmConstant(builder, location, i64, 0));
            LLVM::StoreOp::create(
                builder, location,
                arith::OrIOp::create(builder, location, active, selected),
                address, 8);
          }
        }
      }
      cf::BranchOp::create(builder, location, afterRoot);
      rootBlock = afterRoot;
    }
  }
}

void NativeEvalPlanBuilder::emitGenericNBAEpilogue() {
  for (Block &block : nbaCommit.getBody())
    if (!beforeScalar.contains(&block))
      scalarBlocks.push_back(&block);

  builder.setInsertionPointToStart(genericNBACommit);
  // IEEE 1800-2023 4.5, 10.4.2: an NBA update is an update event for every
  // process sensitive to the root (9.4.2). A static fanout waiter without a
  // generated ready bit (Runtime route: a finite initial bootstrap, a
  // Reactive or another runtime-owned actor) is recorded in activatedNodes by
  // the commits above, whose edge tests are exact. Hand those wakes to the
  // runtime, which marks a node ready only while its actor still waits at that
  // continuation. Periodic handoff declines while such a waiter is live, so a
  // woken actor runs in this time slot.
  // Only words holding such a waiter's node can be set; test them inline so
  // a barrier without a runtime-routed wake makes no runtime call.
  SmallVector<uint64_t> runtimeNodeWords(activationWordCount, 0);
  for (const talos_rt_static_nba_root &root : staticNBAPlan.roots)
    for (uint32_t fanoutIndex : fanoutIndicesOf(root.static_state)) {
      const auto &entry = fanoutEntries[fanoutIndex];
      bool direct = fanoutRoute(entry) == TALOS_RT_FANOUT_DIRECT &&
                    entry.merged_bit < directActivationWordCount * 64 &&
                    directActivationWordCount != 0;
      if (!direct && entry.compute_node < activationWordCount * 64)
        runtimeNodeWords[entry.compute_node / 64] |=
            uint64_t{1} << (entry.compute_node % 64);
    }
  if (activatedNodes && llvm::any_of(runtimeNodeWords, [](uint64_t word) {
        return word != 0;
      })) {
    Value any = llvmConstant(builder, location, builder.getI1Type(), 0);
    for (auto [word, mask] : llvm::enumerate(runtimeNodeWords)) {
      if (mask == 0)
        continue;
      Value activated =
          LLVM::LoadOp::create(builder, location, i64,
                               byteGEP(builder, location, activatedNodes,
                                       uint64_t{word} * sizeof(uint64_t)),
                               8);
      any = arith::OrIOp::create(
          builder, location, any,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                activated,
                                llvmConstant(builder, location, i64, 0)));
    }
    Block *activate = new Block;
    Block *activated = new Block;
    auto &blocks = nbaCommit.getBody().getBlocks();
    blocks.insertAfter(Region::iterator(genericNBACommit), activate);
    blocks.insertAfter(Region::iterator(activate), activated);
    cf::CondBranchOp::create(builder, location, any, activate, ValueRange{},
                             activated, ValueRange{});
    builder.setInsertionPointToStart(activate);
    auto call = LLVM::CallOp::create(
        builder, location, TypeRange{},
        getNativeRuntimeCallee(
            context, NativeRuntimeEntry::SchedulerActivateStaticNodes),
        ValueRange{nbaCommitEntry->getArgument(1), activatedNodes,
                   llvmConstant(builder, location, i32, activationWordCount)});
    ::talos::schedule::set<
        ::talos::schedule::Field::EvalRuntimeRoutedPublication>(
        call, UnitAttr::get(context));
    cf::BranchOp::create(builder, location, activated);
    builder.setInsertionPointToStart(activated);
  }
  if (directActivationWordCount != 0 && !clockKernels.empty()) {
    if (directActivationWordCount > runtime::ReadySetLayout::flatWordLimit) {
      // Publish at the same NBA barrier (IEEE 1800-2023 4.5, 4.6, 10.4.2),
      // without expanding a large pending set into a dense SSA index graph.
      schedule::NativeReadyMergeOp::create(
          builder, location, schedule::ReadySet::Ingress, activatedDirect,
          readyLayout.capacity);
    } else {
      Value any = llvmConstant(builder, location, builder.getI1Type(), 0);
      for (uint32_t word = 0; word != directActivationWordCount; ++word) {
        Value activated =
            LLVM::LoadOp::create(builder, location, i64,
                                 byteGEP(builder, location, activatedDirect,
                                         uint64_t{word} * sizeof(uint64_t)),
                                 8);
        Value selected = activated;
        updateEvalReadyWord(builder, location, schedule::ReadySet::Ingress,
                            readyLayout, word, selected);
        any = arith::OrIOp::create(
            builder, location, any,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  selected,
                                  llvmConstant(builder, location, i64, 0)));
      }
      (void)any;
    }
  }
  Block *directDone = new Block;
  nbaCommit.getBody().push_back(directDone);
  cf::BranchOp::create(builder, location, directDone);

  builder.setInsertionPointToStart(directDone);
  LLVM::ReturnOp::create(builder, location,
                         llvmConstant(builder, location, i32, TALOS_RT_OK));
}

void NativeEvalPlanBuilder::emitStaticPublicationAndScalarLoop() {
  NativeNBAStaticPublicationPlan publicationPlan;
  publicationPlan.scalarRoots.assign(nbaDirtyWordCount, 0);
  publicationPlan.hasOrdered = hasOrderedNBA;
  llvm::DenseSet<uint32_t> publicationOwners;
  if (generateScalarCommits && staticNBAPlan.completeSourceWriters &&
      resolved->transaction.sourceGraph == computeGraph &&
      !vpi.requiresPublicationGuards() &&
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(module))
    publicationOwners.insert(resolved->transaction.publicationRoots.begin(),
                             resolved->transaction.publicationRoots.end());
  llvm::DenseSet<uint32_t> observedPublicationStates;
  for (const auto &entry : fanoutEntries)
    if (fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
        entry.edge != TALOS_RT_WAIT_EDGE_CHANGE)
      observedPublicationStates.insert(entry.static_state);
  auto privatePublication = [&](uint32_t root) {
    uint32_t state = nbaRoots[root].static_state;
    return publicationOwners.contains(root) &&
           !observedPublicationStates.contains(state) &&
           !staticFanoutPlan.runtimeTransitionStates.contains(state);
  };
  for (auto roots : scalarRootsByWord)
    for (uint32_t root : roots)
      if (privatePublication(root) &&
          staticNBAPlan.generatedCommitRegions[root] == TALOS_RT_REGION_NBA)
        publicationPlan.scalarRoots[root / 64] |= uint64_t{1} << (root % 64);
  for (const auto &entry : dynamicEvalNBAs) {
    if (entry.queued)
      continue;
    // Nonqueued entries exist only after every implementation passed the
    // periodic/disjoint-site or whole-root coalescing protocol. Keep that
    // exact order. A canonical accumulator may exist for cold execution of a
    // wide root; its dirty bit is deliberately absent from the scalar mask,
    // so the entry guard rejects that capture form independently of slots.
    if (privatePublication(entry.rootIndex) &&
        !orderedNBARoots.contains(entry.rootIndex) &&
        nbaRoots[entry.rootIndex].bit_width > 64)
      publicationPlan.slotRoots.insert(entry.rootIndex);
    else
      publicationPlan.rejectedSlots.push_back(entry.validName);
  }
  if (native::has<native::DebugTiming>(module)) {
    uint64_t scalar = 0;
    for (uint64_t mask : publicationPlan.scalarRoots)
      scalar += llvm::popcount(mask);
    llvm::errs() << "talos eval static NBA publication: scalar=" << scalar
                 << " slot-roots=" << publicationPlan.slotRoots.size()
                 << " rejected-slots=" << publicationPlan.rejectedSlots.size()
                 << " ordered-fallback=" << hasOrderedNBA << '\n';
  }
  materializeNativeNBAStaticPublication(module, nbaCommit, publicationEntry,
                                        publicationActions, publicationPlan);

  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    // The shared calendar commits scalar accumulators and fixed slots through
    // the canonical barrier. Give it only the generated ordered drain, while
    // retaining scalar publication/proof metadata for the private eval path.
    IRMapping mapping;
    builder.setInsertionPointAfter(nbaCommit);
    auto ordered = cast<LLVM::LLVMFuncOp>(builder.clone(*nbaCommit, mapping));
    ordered.setSymName(orderedCommitName);
    ordered.setLinkage(LLVM::Linkage::Internal);
    Block *entry = mapping.lookup(scalarEntry);
    entry->getTerminator()->erase();
    for (Block *block : scalarBlocks)
      mapping.lookup(block)->dropAllReferences();
    for (Block *block : scalarBlocks)
      mapping.lookup(block)->erase();
    builder.setInsertionPointToEnd(entry);
    cf::BranchOp::create(builder, location, mapping.lookup(genericNBACommit));
  }

  // The unrolled commit's size in its LLVM form: each accumulator field
  // access has its own field address, except that a transient field read and
  // its clear share one, and each index word read or written has an index
  // base and a word address.
  uint64_t directScalarCost = 0;
  llvm::SmallDenseSet<std::pair<StringRef, uint64_t>, 8> indexWords;
  for (Block *block : scalarBlocks) {
    llvm::SmallPtrSet<Value, 4> transientReads;
    for (Operation &operation : *block) {
      ++directScalarCost;
      if (auto load =
              dyn_cast<schedule::NativeNBAAccumulatorLoadOp>(operation)) {
        ++directScalarCost;
        if (load.getField() == NBAField::Transient)
          transientReads.insert(load.getRecord());
      } else if (auto store = dyn_cast<schedule::NativeNBAAccumulatorStoreOp>(
                     operation)) {
        if (store.getField() != NBAField::Transient ||
            !transientReads.contains(store.getRecord()))
          ++directScalarCost;
      } else if (auto load =
                     dyn_cast<schedule::NativeNBAIndexLoadOp>(operation)) {
        if (!load.getDynamicWord())
          indexWords.insert({load.getGlobal(), load.getStaticWord()});
      } else if (auto store =
                     dyn_cast<schedule::NativeNBAIndexStoreOp>(operation)) {
        if (!store.getDynamicWord())
          indexWords.insert({store.getGlobal(), store.getStaticWord()});
      }
    }
  }
  directScalarCost += 2 * indexWords.size();
  // Compare the actual generated direct footprint with the bounded loop
  // footprint. A handful of heavily observed roots can be larger than many
  // sparse simple roots; root count alone does not capture that tradeoff.
  // The loop spends more instructions on each dirty root to save footprint.
  // A fully static schedule commits every NBA root through these barriers at
  // each NBA region, where that cost dominated (the assertion-free CVA6
  // commits about 128 dirty roots per cycle), so it keeps the direct commits.
  // An eval island keeps the footprint choice.
  uint64_t tableScalarCost = 512 + 16 * scalarRootsByWord.size();
  bool scalarCommitLoop =
      scalarCount >= 8 && directScalarCost > tableScalarCost && !fullyStatic;
  if (native::has<native::DebugTiming>(module) && scalarCount != 0)
    llvm::errs() << "talos static NBA scalar commits: roots=" << scalarCount
                 << " direct-cost=" << directScalarCost
                 << " loop-cost=" << tableScalarCost
                 << " fully-static=" << fullyStatic
                 << " form=" << (scalarCommitLoop ? "loop" : "direct") << '\n';
  if (scalarCommitLoop) {
    // IEEE 1800-2023 6.3.1, 10.4.2: retain separate canonicalizing and
    // value-only commits. The latter already has a destination proof.
    scalarEntry->getTerminator()->erase();
    for (Block *block : scalarBlocks)
      block->dropAllReferences();
    for (Block *block : scalarBlocks)
      block->erase();
    builder.setInsertionPointToEnd(scalarEntry);
    emitScalarNBACommitLoop(builder, module, nbaCommit, genericNBACommit,
                            nbaCommitEntry->getArgument(2), staticNBAPlan,
                            scalarRootsByWord, fanoutEntries, activatedNodes,
                            activatedDirect, directActivationWordCount);
    // The destination-known variant uses the same chosen representation.
    // Keeping an unrolled clone here would duplicate the footprint we just
    // bounded. Its domain specialization still happens after construction.
    defineNBABarrierVariant(module, nbaCommit, staticNBACommitFastName);
  }
}

void NativeEvalPlanBuilder::emitRuntimeNBACommit() {
  // The generated coordinator consumes eval latches and publishes model
  // ingress itself. Runtime-owned actors instead stage canonical accumulators
  // (including wide roots with no generated accumulator). Their barrier must
  // publish through the runtime, both during bootstrap and Tier-2 fallback.
  // Reusing the pure eval barrier here can leave a pending runtime write
  // unconsumed forever.
  builder.setInsertionPointToEnd(module.getBody());
  auto runtimeNBACommit = LLVM::LLVMFuncOp::create(
      builder, location, runtimeNBACommitName,
      LLVM::LLVMFunctionType::get(i32, {pointer, pointer, i32, pointer},
                                  false));
  Block *runtimeCommitEntry = runtimeNBACommit.addEntryBlock(builder);
  builder.setInsertionPointToStart(runtimeCommitEntry);
  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    Block *ordered = new Block, *canonical = new Block, *failed = new Block;
    runtimeNBACommit.getBody().push_back(ordered);
    runtimeNBACommit.getBody().push_back(canonical);
    runtimeNBACommit.getBody().push_back(failed);
    Value isNBA = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq,
        runtimeCommitEntry->getArgument(2),
        llvmConstant(builder, location, i32, TALOS_RT_REGION_NBA));
    cf::CondBranchOp::create(builder, location, isNBA, ordered, ValueRange{},
                             canonical, ValueRange{});
    builder.setInsertionPointToStart(ordered);
    Value count = evalNBAQueueSize(builder, location);
    Value changedAddress = runtimeCommitEntry->getArgument(3);
    Value prior =
        LLVM::LoadOp::create(builder, location, i32, changedAddress, 4);
    Value pending =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                              count, llvmConstant(builder, location, i32, 0));
    LLVM::StoreOp::create(
        builder, location,
        arith::OrIOp::create(
            builder, location, prior,
            LLVM::ZExtOp::create(builder, location, i32, pending)),
        changedAddress, 4);
    Value status =
        LLVM::CallOp::create(builder, location, TypeRange{i32},
                             SymbolRefAttr::get(context, orderedCommitName),
                             runtimeCommitEntry->getArguments())
            .getResult();
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, ok, canonical, ValueRange{},
                             failed, ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, status);
    builder.setInsertionPointToStart(canonical);
  }
  // The typed NBA and fanout plans, not LLVM store shapes, certify admission.
  // Runtime/edge observers keep ordered publication. Change-only generated
  // consumers retain per-bit transient masks and receive one pending
  // activation.
  SmallVector<uint32_t> privateRoots;
  SmallVector<uint32_t> barrierRoots;
  bool closedBarrier = staticFanoutPlan.exact &&
                       staticNBAPlan.completeSourceWriters && computeGraph &&
                       computeGraph.getVpi() == schedule::ComputeVPIMode::Off &&
                       native::has<native::ClosedExecutable>(module) &&
                       !sim::has<sim::metadata::SnapshotPublications>(module);
  llvm::DenseSet<uint32_t> nonPrivateFanout;
  for (const auto &entry : fanoutEntries)
    if (fanoutRoute(entry) != TALOS_RT_FANOUT_DIRECT ||
        entry.edge != TALOS_RT_WAIT_EDGE_CHANGE)
      nonPrivateFanout.insert(entry.static_state);
  if (::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module))
    for (auto [index, root] : llvm::enumerate(nbaRoots)) {
      bool accumulator = !staticNBAPlan.generatedAccumulators[index].empty();
      if (root.bit_width == 0 || (!accumulator && rootSlots[index].empty()) ||
          (accumulator && !staticNBAPlan.mergeSafeRoots[index]) ||
          staticFanoutPlan.runtimeTransitionStates.contains(
              root.static_state) ||
          nonPrivateFanout.contains(root.static_state))
        continue;
      if (!staticNBAPlan.privateInfluenceRoots[index]) {
        // The change wait awakens Active work only after this NBA drain
        // (4.5, 9.4.2). Keep its exact pending bit even when later Active
        // logic drives an edge-sensitive output. No ordered record, runtime
        // waiter, edge consumer, or uncaptured intermediate pulse is folded.
        if (!closedBarrier || !accumulator ||
            !staticNBAPlan.barrierChangeRoots[index] ||
            staticNBAPlan.generatedCommitRegions[index] != TALOS_RT_REGION_NBA)
          continue;
        barrierRoots.push_back(index);
      } else {
        privateRoots.push_back(index);
      }
    }
  if (native::has<native::DebugTiming>(module))
    llvm::errs()
        << "talos native NBA batch: candidates="
        << privateRoots.size() + barrierRoots.size()
        << " roots=" << nbaRoots.size() << " private-cone="
        << llvm::count(staticNBAPlan.privateInfluenceRoots, true)
        << " unread=" << llvm::count(staticNBAPlan.unreadRoots, true)
        << " wide="
        << llvm::count_if(
               llvm::concat<const uint32_t>(privateRoots, barrierRoots),
               [&](uint32_t root) { return nbaRoots[root].bit_width > 64; })
        << " slots="
        << llvm::count_if(
               llvm::concat<const uint32_t>(privateRoots, barrierRoots),
               [&](uint32_t root) { return !rootSlots[root].empty(); })
        << " barrier-local=" << barrierRoots.size() << '\n';
  auto emitBatch = [&](ArrayRef<uint32_t> roots, bool barrierLocal) {
    if (roots.empty())
      return;
    auto batch = schedule::NativeNBABatchOp::create(
        builder, location, i32, runtimeCommitEntry->getArgument(1),
        runtimeCommitEntry->getArgument(2), runtimeCommitEntry->getArgument(3),
        schedule::NBABatchLayoutAttr::get(
            context, FlatSymbolRefAttr::get(context, planName),
            FlatSymbolRefAttr::get(context, schedule::getStatePlaneGlobalName(
                                                schedule::StatePlane::Value)),
            FlatSymbolRefAttr::get(context, schedule::getStatePlaneGlobalName(
                                                schedule::StatePlane::Unknown)),
            FlatSymbolRefAttr::get(context, nbaDirtyRootsName),
            FlatSymbolRefAttr::get(context, nbaDirtySummaryName),
            FlatSymbolRefAttr::get(context, evalModelIngressName),
            stateLayout.bitCount, nbaRoots.size(), mergedFragments.size()),
        barrierLocal ? builder.getUnitAttr() : UnitAttr{});
    {
      OpBuilder::InsertionGuard guard(builder);
      builder.createBlock(&batch.getBody());
      for (uint32_t root : roots) {
        SmallVector<Attribute> slots, consumers;
        for (const auto *slot : rootSlots[root])
          slots.push_back(schedule::NBASlotLayoutAttr::get(
              context, FlatSymbolRefAttr::get(context, slot->offsetName),
              FlatSymbolRefAttr::get(context, slot->valueName),
              FlatSymbolRefAttr::get(context, slot->unknownName),
              FlatSymbolRefAttr::get(context, slot->validName), slot->width,
              slot->constantOffset
                  ? builder.getI64IntegerAttr(*slot->constantOffset)
                  : IntegerAttr{}));
        for (uint32_t fanoutIndex :
             fanoutIndicesOf(nbaRoots[root].static_state))
          if (const auto &entry = fanoutEntries[fanoutIndex];
              entry.low_bit < nbaRoots[root].bit_width && entry.bit_width)
            consumers.push_back(schedule::NBAConsumerAttr::get(
                context, entry.low_bit,
                std::min(entry.bit_width,
                         nbaRoots[root].bit_width - entry.low_bit),
                entry.merged_bit));
        auto name = staticNBAPlan.generatedAccumulators[root];
        schedule::NativeNBACommitOp::create(
            builder, location, root,
            schedule::NBACommitLayoutAttr::get(
                context, staticNBAPlan.generatedOffsets[root],
                nbaRoots[root].bit_width,
                name.empty() ? FlatSymbolRefAttr{}
                             : FlatSymbolRefAttr::get(context, name),
                builder.getArrayAttr(slots), builder.getArrayAttr(consumers)));
      }
      schedule::NativeNBAYieldOp::create(builder, location);
    }
    auto *canonical = new Block, *failed = new Block;
    runtimeNBACommit.getBody().push_back(canonical);
    runtimeNBACommit.getBody().push_back(failed);
    Value ok = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, batch.getStatus(),
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    cf::CondBranchOp::create(builder, location, ok, canonical, ValueRange{},
                             failed, ValueRange{});
    builder.setInsertionPointToStart(failed);
    LLVM::ReturnOp::create(builder, location, batch.getStatus());
    builder.setInsertionPointToStart(canonical);
  };
  emitBatch(privateRoots, false);
  emitBatch(barrierRoots, true);
  Value runtimeCommitStatus =
      LLVM::CallOp::create(
          builder, location, TypeRange{i32},
          getNativeRuntimeCallee(context,
                                 NativeRuntimeEntry::StaticNbaCommitRoots),
          ValueRange{runtimeCommitEntry->getArgument(1),
                     llvmConstant(builder, location, i32, nbaRoots.size()),
                     runtimeCommitEntry->getArgument(2),
                     runtimeCommitEntry->getArgument(3)})
          .getResult();
  LLVM::ReturnOp::create(builder, location, runtimeCommitStatus);
}

void NativeEvalPlanBuilder::emitNBAKnownProbe() {
  // A four-state owner does not necessarily stage an unknown NBA value.  A
  // common example is a checkpoint-capable monitor incrementing a known
  // cycle counter.  Before selecting the expensive four-state barrier, scan
  // only dirty fixed roots and prove that the overwritten canonical and
  // staged unknown bits are zero.  This is a quiescent handoff test, not a
  // persistent shadow state: the canonical planes remain authoritative.
  builder.setInsertionPointToEnd(module.getBody());
  auto nbaKnown = LLVM::LLVMFuncOp::create(
      builder, location, nbaKnownName,
      LLVM::LLVMFunctionType::get(
          builder.getI1Type(), {i32, builder.getI1Type(), builder.getI1Type()},
          false));
  nbaKnown.setLinkage(LLVM::Linkage::Internal);
  Block *knownEntry = nbaKnown.addEntryBlock(builder);
  Block *knownTrue = new Block;
  Block *knownFalse = new Block;
  nbaKnown.getBody().push_back(knownTrue);
  nbaKnown.getBody().push_back(knownFalse);
  builder.setInsertionPointToStart(knownTrue);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, builder.getI1Type(), 1));
  builder.setInsertionPointToStart(knownFalse);
  LLVM::ReturnOp::create(
      builder, location,
      llvmConstant(builder, location, builder.getI1Type(), 0));

  builder.setInsertionPointToStart(knownEntry);
  Block *wordCursor = knownEntry;
  if (!dynamicEvalNBAs.empty()) {
    Value dynamicActive =
        llvmConstant(builder, location, builder.getI1Type(), 0);
    if (hasOrderedNBA)
      dynamicActive =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                evalNBAQueueSize(builder, location),
                                llvmConstant(builder, location, i32, 0));
    if (hasDynamicNBASlots) {
      // Staging and draining already maintain this summary for quiescence.
      // Use it for the known-value guard too, rather than scanning every
      // fixed slot on each barrier. A stale set bit only selects the exact
      // four-state commit; it cannot authorize a two-state commit (LRM 6.3.1).
      Value valid =
          LLVM::LoadOp::create(builder, location, i32,
                               LLVM::AddressOfOp::create(
                                   builder, location, pointer,
                                   evalDynamicNBAPendingName),
                               4);
      dynamicActive = arith::OrIOp::create(
          builder, location, dynamicActive,
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                valid,
                                llvmConstant(builder, location, i32, 0)));
    } else
      for (const DynamicEvalNBA &entry : dynamicEvalNBAs) {
        if (entry.queued)
          continue;
        Value valid = LLVM::LoadOp::create(
            builder, location, i32,
            LLVM::AddressOfOp::create(builder, location, pointer,
                                      entry.validName),
            4);
        dynamicActive = arith::OrIOp::create(
            builder, location, dynamicActive,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  valid,
                                  llvmConstant(builder, location, i32, 0)));
      }
    wordCursor = new Block;
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          wordCursor);
    cf::CondBranchOp::create(builder, location, dynamicActive, knownFalse,
                             ValueRange{}, wordCursor, ValueRange{});
  }

  for (uint32_t word = 0; word != nbaDirtyWordCount; ++word) {
    if (scalarRootsByWord[word].empty())
      continue;
    builder.setInsertionPointToStart(wordCursor);
    Value dirty =
        loadNBAIndex(builder, location, schedule::NBAIndex::DirtyRoots, word);
    Value taintedRoots = loadMaskWord(
        builder, location, schedule::EvalMask::StepFourStateNBARoots, word);
    taintedRoots = arith::SelectOp::create(
        builder, location, knownEntry->getArgument(1),
        llvmConstant(builder, location, i64, UINT64_MAX), taintedRoots);
    dirty = arith::AndIOp::create(builder, location, dirty, taintedRoots);
    // Post-NBA combinational settling often reaches this predicate without
    // staging another NBA. Skip an empty bitmap word before examining any of
    // its roots; otherwise even an empty barrier tests up to 64 accumulators.
    // Dynamic accumulators were checked above and retain their cold route.
    Block *inspectWord = new Block;
    Block *nextWord = new Block;
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          inspectWord);
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          nextWord);
    Value emptyWord =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              dirty, llvmConstant(builder, location, i64, 0));
    cf::CondBranchOp::create(builder, location, emptyWord, nextWord,
                             ValueRange{}, inspectWord, ValueRange{});
    builder.setInsertionPointToStart(inspectWord);
    uint64_t supportedMask = 0;
    for (uint32_t rootIndex : scalarRootsByWord[word])
      supportedMask |= uint64_t{1} << (rootIndex % 64);
    Value unsupported = arith::AndIOp::create(
        builder, location, dirty,
        llvmConstant(builder, location, i64, ~supportedMask));
    Value hasUnsupported = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, unsupported,
        llvmConstant(builder, location, i64, 0));
    Block *rootCursor = new Block;
    nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                          rootCursor);
    cf::CondBranchOp::create(builder, location, hasUnsupported, knownFalse,
                             ValueRange{}, rootCursor, ValueRange{});

    for (uint32_t rootIndex : scalarRootsByWord[word]) {
      const talos_rt_static_nba_root &root = nbaRoots[rootIndex];
      StringRef accumulator = staticNBAPlan.generatedAccumulators[rootIndex];
      uint32_t fixedCommitRegion =
          staticNBAPlan.generatedCommitRegions[rootIndex];
      uint64_t fixedWriteMask =
          rootIndex < staticNBAPlan.generatedFixedWriteMasks.size()
              ? staticNBAPlan.generatedFixedWriteMasks[rootIndex]
              : 0;
      builder.setInsertionPointToStart(rootCursor);
      Value selected = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne,
          arith::AndIOp::create(builder, location, dirty,
                                llvmConstant(builder, location, i64,
                                             uint64_t{1} << (rootIndex % 64))),
          llvmConstant(builder, location, i64, 0));
      Value accumulatorBase = schedule::NativeNBAAccumulatorAddressOp::create(
          builder, location, accumulator);
      Value regionMatches;
      if (fixedCommitRegion != UINT32_MAX) {
        regionMatches = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq,
            knownEntry->getArgument(0),
            llvmConstant(builder, location, i32, fixedCommitRegion));
      } else {
        Value valid = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::Valid, 0, 4);
        Value region = schedule::NativeNBAAccumulatorLoadOp::create(
            builder, location, i32, accumulatorBase, NBAField::ExecRegion, 0,
            4);
        regionMatches = arith::AndIOp::create(
            builder, location,
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                  valid,
                                  llvmConstant(builder, location, i32, 0)),
            arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                  region, knownEntry->getArgument(0)));
      }
      Value inspectRoot =
          arith::AndIOp::create(builder, location, selected, regionMatches);
      Block *inspect = new Block;
      Block *nextRoot = new Block;
      nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                            inspect);
      nbaKnown.getBody().getBlocks().insert(Region::iterator(knownTrue),
                                            nextRoot);
      cf::CondBranchOp::create(builder, location, inspectRoot, inspect,
                               ValueRange{}, nextRoot, ValueRange{});

      builder.setInsertionPointToStart(inspect);
      Value writeMask =
          fixedWriteMask != 0
              ? llvmConstant(builder, location, i64, fixedWriteMask)
              : arith::AndIOp::create(
                    builder, location,
                    schedule::NativeNBAAccumulatorLoadOp::create(
                        builder, location, i64, accumulatorBase,
                        NBAField::WriteMask, 0, 8),
                    llvmConstant(builder, location, i64,
                                 scalarMask(root.bit_width)))
                    .getResult();
      Value stagedUnknown = schedule::NativeNBAAccumulatorLoadOp::create(
          builder, location, i64, accumulatorBase, NBAField::Unknown, 0, 8);
      stagedUnknown = arith::SelectOp::create(
          builder, location, knownEntry->getArgument(2), stagedUnknown,
          llvmConstant(builder, location, i64, 0));
      Value oldUnknown =
          loadRoot(schedule::StatePlane::Unknown,
                   staticNBAPlan.generatedOffsets[rootIndex], root.bit_width);
      // The destination certificate survives this barrier and later writes
      // can use a different mask. Prove the entire canonical root known
      // when latching it; a per-update four-state check needs only its mask
      // (IEEE 1800-2023 6.3.1, 10.4.2, 11.5.1).
      Value knownMask = arith::SelectOp::create(
          builder, location, knownEntry->getArgument(2), writeMask,
          llvmConstant(builder, location, i64, scalarMask(root.bit_width)));
      Value relevantUnknown = arith::AndIOp::create(
          builder, location,
          arith::OrIOp::create(builder, location, stagedUnknown, oldUnknown),
          knownMask);
      Value hasUnknown = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::ne, relevantUnknown,
          llvmConstant(builder, location, i64, 0));
      cf::CondBranchOp::create(builder, location, hasUnknown, knownFalse,
                               ValueRange{}, nextRoot, ValueRange{});
      rootCursor = nextRoot;
    }
    builder.setInsertionPointToStart(rootCursor);
    cf::BranchOp::create(builder, location, nextWord);
    wordCursor = nextWord;
  }
  builder.setInsertionPointToStart(wordCursor);
  cf::BranchOp::create(builder, location, knownTrue);

  getOrDeclareGeneratedFunction(module, invalidateRangeName,
                                LLVM::LLVMVoidType::get(context), {i64, i64});
  getOrDeclareGeneratedFunction(module, recheckRangeName,
                                LLVM::LLVMVoidType::get(context), {i64, i64});
  if (hasOrderedNBA &&
      ::talos::schedule::has<::talos::schedule::Field::EvalRuntimeCalendar>(
          module)) {
    Type i8 = builder.getI8Type();
    Type rootsType = LLVM::LLVMArrayType::get(i8, nbaRoots.size());
    makeConstantGlobal(
        module, location, rootsType, "__talos_eval_nba_runtime_roots_v1",
        LLVM::Linkage::Internal, 1, [&](OpBuilder &init) {
          Value flags = LLVM::ZeroOp::create(init, location, rootsType);
          for (uint32_t root : orderedNBARoots)
            flags = LLVM::InsertValueOp::create(
                init, location, flags, llvmConstant(init, location, i8, 1),
                ArrayRef<int64_t>{root});
          return flags;
        });
    Type bridgeType =
        LLVM::LLVMStructType::getLiteral(context, {pointer, pointer});
    makeConstantGlobal(
        module, location, bridgeType, "__talos_eval_nba_runtime_bridge_v1",
        LLVM::Linkage::Internal, dataLayout.getPointerSize(),
        [&](OpBuilder &init) {
          Value bridge = LLVM::ZeroOp::create(init, location, bridgeType);
          bridge = insertValue(init, location, bridge,
                               LLVM::AddressOfOp::create(
                                   init, location, pointer, evalNBAQueueName),
                               0);
          return insertValue(
              init, location, bridge,
              LLVM::AddressOfOp::create(init, location, pointer,
                                        "__talos_eval_nba_runtime_roots_v1"),
              1);
        });
  }
}

LogicalResult NativeEvalPlanBuilder::emitSchedulePlan() {
  FailureOr<StringRef> runtimeCoordinator =
      clockKernels.empty() ? FailureOr<StringRef>(StringRef())
                           : makeRuntimeCoordinatorEntry(module);
  if (failed(runtimeCoordinator))
    return failure();
  auto planType = getNativeSchedulePlanLLVMType(context);
  makeConstantGlobal(
      module, location, planType, planName, LLVM::Linkage::Internal, 8,
      [&](OpBuilder &initializerBuilder) {
        Value value =
            LLVM::ZeroOp::create(initializerBuilder, location, planType);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         getNativeSchedulePlanSize(dataLayout)),
                            NativeSchedulePlanField::Size);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         graphLayoutChecksum),
                            NativeSchedulePlanField::GraphLayoutChecksum);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, stateName),
                        NativeSchedulePlanField::MutableState);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i64,
                         uint64_t{actorCount} * dataLayout.getPointerSize()),
            NativeSchedulePlanField::MutableStateSize);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i32, actorCount),
            NativeSchedulePlanField::ActorCapacity);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(
                initializerBuilder, location, i32,
                (fullyStatic ? TALOS_RT_NATIVE_SCHEDULE_FULLY_STATIC : 0) |
                    (rootSlotZero ? TALOS_RT_NATIVE_SCHEDULE_ROOT_SLOT_ZERO
                                  : 0) |
                    (staticControlEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_STATIC_CONTROL
                         : 0) |
                    (staticFanoutEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_STATIC_FANOUT
                         : 0) |
                    (enableDirectState ? TALOS_RT_NATIVE_SCHEDULE_DIRECT_STATE
                                       : 0) |
                    (enableStaticNBA ? TALOS_RT_NATIVE_SCHEDULE_STATIC_NBA
                                     : 0) |
                    (closedEvalSchedule
                         ? TALOS_RT_NATIVE_SCHEDULE_GENERATED_ACTIONS
                         : 0) |
                    (guardedFanoutEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_GUARDED_FANOUT
                         : 0) |
                    (guardedSpecializationEnabled
                         ? TALOS_RT_NATIVE_SCHEDULE_GUARDED_SPECIALIZATION
                         : 0) |
                    (cleanSuperstepEnabled && fullyStatic
                         ? TALOS_RT_NATIVE_SCHEDULE_CLEAN_SUPERSTEP
                         : 0) |
                    (cleanSuperstepEnabled && staticEvalIsland
                         ? TALOS_RT_NATIVE_SCHEDULE_STATIC_EVAL_ISLAND
                         : 0) |
                    (cleanSuperstepEnabled && staticEvalIsland &&
                             ::talos::schedule::has<
                                 ::talos::schedule::Field::EvalRuntimeCalendar>(
                                 module)
                         ? TALOS_RT_NATIVE_SCHEDULE_RUNTIME_CALENDAR_EVAL
                         : 0) |
                    (sharedPeriodic ? TALOS_RT_NATIVE_SCHEDULE_SHARED_PERIODIC
                                    : 0) |
                    (cleanSuperstepEnabled && staticEvalIsland
                         ? assertionPlanFlags
                         : 0) |
                    (constantDPIQueryExports && cleanSuperstepEnabled &&
                             staticEvalIsland &&
                             ::talos::schedule::has<
                                 ::talos::schedule::Field::EvalRuntimeCalendar>(
                                 module)
                         ? TALOS_RT_NATIVE_SCHEDULE_CONSTANT_QUERY_EXPORTS
                         : 0) |
                    (::talos::schedule::has<
                         ::talos::schedule::Field::EvalPostponedObservers>(
                         module)
                         ? TALOS_RT_NATIVE_SCHEDULE_POSTPONED_HOOKS
                         : 0) |
                    TALOS_RT_NATIVE_SCHEDULE_EVAL),
            NativeSchedulePlanField::Flags);
        value = insertValue(
            initializerBuilder, location, value,
            detail::createStatePlaneAddress(initializerBuilder, location,
                                            schedule::StatePlane::Value),
            NativeSchedulePlanField::StateValue);
        value = insertValue(
            initializerBuilder, location, value,
            detail::createStatePlaneAddress(initializerBuilder, location,
                                            schedule::StatePlane::Unknown),
            NativeSchedulePlanField::StateUnknown);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         stateLayout.bitCount),
                            NativeSchedulePlanField::StateBitCount);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, bindName),
                        NativeSchedulePlanField::Bind);
        value = insertValue(initializerBuilder, location, value,
                            LLVM::AddressOfOp::create(
                                initializerBuilder, location, pointer, runName),
                            NativeSchedulePlanField::Run);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, snapshotName),
                        NativeSchedulePlanField::FallbackSnapshot);
        Value rootsAddress =
            nbaRoots.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaRootsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, rootsAddress,
                            NativeSchedulePlanField::NBARoots);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i32, nbaRoots.size()),
            NativeSchedulePlanField::NBARootCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved0);
        Value sitesAddress =
            nbaSites.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaSitesName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, sitesAddress,
                            NativeSchedulePlanField::NBASites);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i64, nbaSites.size()),
            NativeSchedulePlanField::NBASiteCount);
        Value fanoutAddress =
            fanoutEntries.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, fanoutName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, fanoutAddress,
                            NativeSchedulePlanField::FanoutEntries);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         fanoutEntries.size()),
                            NativeSchedulePlanField::FanoutEntryCount);
        Value actorRootsAddress =
            actorRoots.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, actorRootsName)
                      .getResult();
        value =
            insertValue(initializerBuilder, location, value, actorRootsAddress,
                        NativeSchedulePlanField::ActorRoots);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i64, actorRoots.size()),
            NativeSchedulePlanField::ActorRootCount);
        Value commitAddress =
            enableStaticNBA
                ? LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, runtimeNBACommitName)
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, commitAddress,
                            NativeSchedulePlanField::NBACommit);
        Value specializationFast =
            guardedSpecializationEnabled
                ? LLVM::AddressOfOp::create(
                      initializerBuilder, location, pointer,
                      "__talos_static_specialization_fast_v1")
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value =
            insertValue(initializerBuilder, location, value, specializationFast,
                        NativeSchedulePlanField::SpecializationFast);
        Value dirtyRoots =
            nbaDirtyWordCount == 0
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaDirtyRootsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, dirtyRoots,
                            NativeSchedulePlanField::NBADirtyRoots);
        value = insertValue(
            initializerBuilder, location, value,
            llvmConstant(initializerBuilder, location, i32, nbaDirtyWordCount),
            NativeSchedulePlanField::NBADirtyWordCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved1);
        Value dirtySummary =
            nbaDirtySummaryWordCount == 0
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, nbaDirtySummaryName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, dirtySummary,
                            NativeSchedulePlanField::NBADirtySummary);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         nbaDirtySummaryWordCount),
                            NativeSchedulePlanField::NBADirtySummaryWordCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved2);
        Value clocksAddress =
            clockKernels.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, clockKernelsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, clocksAddress,
                            NativeSchedulePlanField::ClockKernels);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32,
                                         clockKernels.size()),
                            NativeSchedulePlanField::ClockKernelCount);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i32, 0),
                            NativeSchedulePlanField::Reserved3);
        Value mergedAddress =
            mergedFragments.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, mergedFragmentsName)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, mergedAddress,
                            NativeSchedulePlanField::MergedFragments);
        value = insertValue(initializerBuilder, location, value,
                            llvmConstant(initializerBuilder, location, i64,
                                         mergedFragments.size()),
                            NativeSchedulePlanField::MergedFragmentCount);
        Value coordinatorAddress =
            clockKernels.empty()
                ? LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult()
                : LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, *runtimeCoordinator)
                      .getResult();
        value =
            insertValue(initializerBuilder, location, value, coordinatorAddress,
                        NativeSchedulePlanField::TimeslotCoordinator);
        Value promotionInvalidateAddress = LLVM::AddressOfOp::create(
            initializerBuilder, location, pointer, promotionInvalidateName);
        value = insertValue(initializerBuilder, location, value,
                            promotionInvalidateAddress,
                            NativeSchedulePlanField::PromotionInvalidate);
        Value promotionQueryAddress = LLVM::AddressOfOp::create(
            initializerBuilder, location, pointer, promotionQueryName);
        value = insertValue(initializerBuilder, location, value,
                            promotionQueryAddress,
                            NativeSchedulePlanField::PromotionReady);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, invalidateRangeName),
                        NativeSchedulePlanField::PromotionInvalidateRange);
        value =
            insertValue(initializerBuilder, location, value,
                        LLVM::AddressOfOp::create(initializerBuilder, location,
                                                  pointer, recheckRangeName),
                        NativeSchedulePlanField::PromotionRecheckRange);
        Value orderedCount =
            hasOrderedNBA &&
                    ::talos::schedule::has<
                        ::talos::schedule::Field::EvalRuntimeCalendar>(module)
                ? evalNBAQueueField(initializerBuilder, location, 1)
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        value = insertValue(initializerBuilder, location, value, orderedCount,
                            NativeSchedulePlanField::NBAOrderedCount);
        Value bridge =
            LLVM::ZeroOp::create(initializerBuilder, location, pointer);
        if (hasOrderedNBA &&
            ::talos::schedule::has<
                ::talos::schedule::Field::EvalRuntimeCalendar>(module))
          bridge =
              LLVM::AddressOfOp::create(initializerBuilder, location, pointer,
                                        "__talos_eval_nba_runtime_bridge_v1");
        value = insertValue(initializerBuilder, location, value, bridge,
                            NativeSchedulePlanField::NBAOrderedBridge);
        // Only a coordinator that checks the word at its NBA cut defines it
        // (materializeNativeEvalDispatch, which has run by now: the plan
        // names its coordinator); runtime-calendar coordinators already drain
        // runtime work there through prepare_eval_nba.
        assert(
            (clockKernels.empty() || module.lookupSymbol(evalDispatchName)) &&
            "plan built before its coordinator");
        Value yield =
            module.lookupSymbol(evalRuntimeYieldName)
                ? LLVM::AddressOfOp::create(initializerBuilder, location,
                                            pointer, evalRuntimeYieldName)
                      .getResult()
                : LLVM::ZeroOp::create(initializerBuilder, location, pointer)
                      .getResult();
        return insertValue(initializerBuilder, location, value, yield,
                           NativeSchedulePlanField::RuntimeYield);
      });
  declareNativeRuntimes(module,
                        {NativeRuntimeEntry::SchedulerSnapshotAot,
                         NativeRuntimeEntry::SchedulerRunAotNodes,
                         NativeRuntimeEntry::SchedulerPreparePeriodicAot,
                         NativeRuntimeEntry::SchedulerHandoffPeriodicAot,
                         NativeRuntimeEntry::GcDesignate,
                         NativeRuntimeEntry::SchedulerDrainPeriodicAot,
                         NativeRuntimeEntry::SchedulerEnterPeriodicAot,
                         NativeRuntimeEntry::SchedulerEnterSampledPeriodicAot,
                         NativeRuntimeEntry::SchedulerPostponedSlotAot,
                         NativeRuntimeEntry::StaticNbaCommitRoot,
                         NativeRuntimeEntry::StaticNbaCommitRoots,
                         NativeRuntimeEntry::StaticNbaCommitOrdered,
                         NativeRuntimeEntry::StaticNbaCommitWideOrdered,
                         NativeRuntimeEntry::StaticNbaDirectCommitGuard,
                         NativeRuntimeEntry::StaticNbaAccountGeneratedCommits,
                         NativeRuntimeEntry::SchedulerActivateStaticNodes,
                         NativeRuntimeEntry::SchedulerDirectFragmentEnter,
                         NativeRuntimeEntry::SchedulerDirectFragmentLeave,
                         NativeRuntimeEntry::SchedulerExecuteAotActor,
                         NativeRuntimeEntry::SchedulerPrioritySignalPending,
                         NativeRuntimeEntry::SchedulerQueueAotCheckpoint});
  materializeNativeNBAMetadataExport(module, staticNBAPlan, scalarRootsByWord);
  return success();
}

FailureOr<bool> NativeEvalPlanBuilder::build() {
  if (failed(selectGeneratedEvalBodies()))
    return failure();
  FailureOr<bool> normalized = normalizeClockKernelEvalBodies();
  if (failed(normalized) || !*normalized)
    return normalized;
  adoptResolvedPlan();
  planOrderedNBARootsAndBanks();
  if (failed(decideScheduleModes()))
    return failure();
  emitScheduleStateGlobals();
  if (failed(emitPromotionReadinessFunctions()))
    return failure();
  if (failed(emitNodeTablesAndIngressGlobals()))
    return failure();
  if (failed(rewriteClockKernelTransitions()))
    return failure();
  if (failed(emitRootSlotTables()))
    return failure();
  emitStaticScheduleTables();
  if (failed(emitBindAndRunFunctions()))
    return failure();
  if (failed(planCoordinatorAndEmitDispatch()))
    return failure();
  beginNBACommitFunction();
  emitOrderedNBAQueueDrain();
  if (failed(emitDynamicNBASlotCommits()))
    return failure();
  prepareScalarNBACommit();
  emitScalarNBACommitWords();
  emitGenericNBAEpilogue();
  emitStaticPublicationAndScalarLoop();
  emitRuntimeNBACommit();
  emitNBAKnownProbe();
  if (failed(emitSchedulePlan()))
    return failure();
  return true;
}

FailureOr<bool> makeNativeEvalPlan(
    ModuleOp module, const llvm::DataLayout &dataLayout, uint32_t actorCount,
    ArrayRef<talos_rt_native_schedule_node> executableNodes,
    const ResolvedNativeEvalPlan &resolvedPlan,
    const NativeStateLayout &stateLayout,
    const NativeStaticNBAPlan &staticNBAPlan,
    const NativeStaticFanoutPlan &staticFanoutPlan,
    ArrayRef<talos_rt_static_actor_root> actorRoots,
    ArrayRef<uint32_t> writableVPIUnscopedActors,
    ArrayRef<NativeDirectFragment> directFragments,
    const NativeEvalOwnershipPlan &evalOwnership,
    schedule::ComputeGraphAttr computeGraph,
    ArrayRef<NativePeriodicClock> periodicClocks,
    ArrayRef<NativePeriodicAlias> periodicAliases, bool enableDirectState,
    bool enableStaticNBA, bool enableStaticControl, bool enableStaticFanout,
    bool enableCleanSuperstep, bool fullyStatic, bool staticEvalIsland,
    bool rootSlotZero, bool constantDPIQueryExports,
    const analysis::SimulationVPIAnalysis &vpi) {
  return NativeEvalPlanBuilder(
             module, dataLayout, actorCount, executableNodes, resolvedPlan,
             stateLayout, staticNBAPlan, staticFanoutPlan, actorRoots,
             writableVPIUnscopedActors, directFragments, computeGraph,
             periodicClocks, periodicAliases, enableDirectState,
             enableStaticNBA, enableStaticControl, enableStaticFanout,
             enableCleanSuperstep, fullyStatic, staticEvalIsland, rootSlotZero,
             constantDPIQueryExports, vpi)
      .build();
}

} // namespace talos::detail
