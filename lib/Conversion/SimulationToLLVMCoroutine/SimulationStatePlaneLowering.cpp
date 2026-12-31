//===- SimulationStatePlaneLowering.cpp - Native state planes --------===//

#include "NativeHandleChain.h"
#include "NativeStateAccess.h"
#include "SimulationLocalStorageLowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"
#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"
#include "talos/Dialect/Simulation/SimulationMetadata.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "talos/Runtime/Runtime.h"
#include "talos/Runtime/StableHandle.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/TypeSwitch.h"
#include "llvm/Support/ErrorHandling.h"
#include "llvm/Support/MathExtras.h"

using namespace mlir;

namespace talos {

namespace detail {

void notifySignal(ConversionPatternRewriter &builder, Location location,
                  Value handle, uint64_t width, Value oldValue,
                  Value oldUnknown, Value newValue, Value newUnknown,
                  std::optional<DirectStaticStateRange> directRange,
                  schedule::SourceOwnerAttr sourceOwner, bool nbaEquivalent,
                  llvm::function_ref<void()> storeOnChange) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Type i64 = builder.getI64Type();
  Value address = LLVM::AddressOfOp::create(builder, location, pointer,
                                            "__talos_current_context");
  Value context = LLVM::LoadOp::create(builder, location, pointer, address, 8);
  if (directRange && width <= 64) {
    auto scalar = [&](Value value) -> Value {
      if (!value)
        return llvmConstant(builder, location, i64, uint64_t{0});
      if (value.getType() == i64)
        return value;
      return LLVM::ZExtOp::create(builder, location, i64, value);
    };
    Value oldValueScalar = scalar(oldValue);
    Value oldUnknownScalar = scalar(oldUnknown);
    Value newValueScalar = scalar(newValue);
    Value newUnknownScalar = scalar(newUnknown);
    Value valueChanged = arith::XOrIOp::create(builder, location,
                                               oldValueScalar, newValueScalar);
    Value changed = arith::OrIOp::create(
        builder, location, valueChanged,
        arith::XOrIOp::create(builder, location, oldUnknownScalar,
                              newUnknownScalar));
    Value unchanged = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, changed,
        llvmConstant(builder, location, i64, uint64_t{0}));
    Block *head = builder.getInsertionBlock();
    Block *continuation = builder.splitBlock(head, builder.getInsertionPoint());
    Region *region = head->getParent();
    Block *publish = builder.createBlock(region, continuation->getIterator());
    builder.setInsertionPointToEnd(head);
    cf::CondBranchOp::create(builder, location, unchanged, continuation,
                             ValueRange{}, publish, ValueRange{});
    builder.setInsertionPointToEnd(publish);
    // A change-first store writes the planes only on this path. Unchanged,
    // the old planes already hold the result and there is no update event
    // (IEEE 1800-2023 4.3); the test covers both planes (6.3.1).
    if (storeOnChange)
      storeOnChange();
    auto transition = schedule::NativeTransitionOp::create(
        builder, location, context,
        llvmConstant(builder, location, i64, directRange->localOffset),
        oldValueScalar, oldUnknownScalar, newValueScalar, newUnknownScalar,
        builder.getI64IntegerAttr(directRange->staticID),
        builder.getI64IntegerAttr(width), sourceOwner);
    if (nbaEquivalent)
      ::talos::schedule::set<::talos::schedule::Field::EvalNbaEquivalentStore>(
          transition, builder.getUnitAttr());
    cf::BranchOp::create(builder, location, continuation);
    builder.setInsertionPointToStart(continuation);
    return;
  }
  // Without an inline change test the store stays unconditional, in source
  // order before the runtime transition.
  if (storeOnChange)
    storeOnChange();
  // The op takes its width from the planes, whose types its verifier keeps
  // equal; a plane of another width would publish other bits than the store
  // wrote. Fail closed in every build. Every caller sizes the planes by
  // `width`, so no input IR reaches this.
  if (oldValue.getType().getIntOrFloatBitWidth() != width)
    llvm::report_fatal_error(
        "native transition planes are " +
        llvm::Twine(oldValue.getType().getIntOrFloatBitWidth()) +
        " bits wide, but their store writes " + llvm::Twine(width) + " bits");
  schedule::NativeHandleTransitionOp::create(
      builder, location, context, handle, oldValue, oldUnknown, newValue,
      newUnknown, sourceOwner, nbaEquivalent);
}
std::optional<DirectStaticStateRange>
resolveDirectStaticStateRange(Value handle, unsigned width,
                              const NativeStateLayout *layout) {
  if (!layout || width == 0)
    return std::nullopt;
  std::optional<uint64_t> value = resolveCFGConstantInteger(handle);
  if (!value)
    return std::nullopt;
  talos_rt_stable_handle_v1 decoded{};
  if (!talos_rt_stable_handle_decode(*value, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset < 0)
    return std::nullopt;
  if (!layout->canAddress(decoded.id, /*allowGuarded=*/true))
    return std::nullopt;
  bool guarded = layout->guardedHandles.contains(decoded.id);
  const auto *bound = layout->findBound(decoded.id);
  // Direct accesses are authorized either by the specialization policy or by
  // a fully static VPI-off wide-NBA plan, which records its roots in the same
  // direct-handle inventory before conversion.
  if (!bound || static_cast<uint64_t>(decoded.offset) > bound->width ||
      width > bound->width - static_cast<uint64_t>(decoded.offset))
    return std::nullopt;
  return DirectStaticStateRange{
      bound->offset + static_cast<uint64_t>(decoded.offset),
      static_cast<uint64_t>(decoded.offset),
      decoded.id,
      guarded,
      decoded.offset == 0 && width == bound->width ? bound->containerWidth : 0,
      layout->packedStorage
          ? layout->packedStorage->get(bound->type, bound->offset,
                                       decoded.offset, width)
          : std::nullopt};
}

/// A packed span of a state plane: the bytes from `byteOffset` that hold a
/// root's bits from `bitOffset`, read as `span` when it was read.
struct DirectPackedPlane {
  schedule::StatePlane plane;
  uint64_t byteOffset;
  IntegerType spanType;
  Value span;
  unsigned bitOffset;

  /// Write the span.
  void store(OpBuilder &builder, Location location, Value value) const {
    schedule::NativeStateStoreOp::create(builder, location, value, plane,
                                         Value{}, byteOffset, 1);
  }
};

DirectPackedPlane loadDirectPackedPlane(
    OpBuilder &builder, Location location, schedule::StatePlane statePlane,
    uint64_t bitOffset, unsigned width, unsigned containerWidth = 0,
    bool read = true, std::optional<PackedAccessUnit> unit = {});
Value extractDirectPackedPlane(OpBuilder &builder, Location location,
                               const DirectPackedPlane &plane,
                               IntegerType resultType);

struct DirectDynamicStateRange {
  Value valid;
  Value bitOffset;
  uint64_t rootOffset;
  uint64_t localOffset;
  uint64_t rootWidth;
  uint32_t staticID;
  bool guarded;
  bool inBounds;
  bool wholeOrInvalid;
  unsigned containerWidth;
  bool rootFourState;
};

std::optional<DirectDynamicStateRange>
resolveDirectDynamicStateRange(Value handle, unsigned width,
                               const NativeStateLayout *layout,
                               const NativeStateAccessInfo *access) {
  if (!layout || width == 0)
    return std::nullopt;
  Operation *producer = handle.getDefiningOp();
  if (!producer)
    return std::nullopt;
  // IEEE 1800-2023 7.4.5, 11.5.1: any invalid enclosing index denotes no
  // storage. Retain every guard and handle-offset validity check when
  // resolving nested aggregate fields to one fixed physical root.
  SmallVector<Value> guards, amounts;
  NativeHandleChain chain = getNativeHandleChain(handle);
  for (const NativeHandleLink &link : chain.links) {
    if (const auto *offset = std::get_if<NativeHandleOffset>(&link)) {
      amounts.push_back(offset->amount);
      continue;
    }
    guards.push_back(std::get<NativeHandleGuard>(link).valid);
  }
  Value root = chain.root;
  if (amounts.empty() || (guards.empty() && (!access || !access->inBounds)))
    return std::nullopt;
  std::optional<uint64_t> base = resolveCFGConstantInteger(root);
  talos_rt_stable_handle_v1 decoded{};
  if (!base || !talos_rt_stable_handle_decode(*base, &decoded) ||
      decoded.kind != TALOS_RT_STABLE_HANDLE_STATIC || decoded.offset < 0)
    return std::nullopt;
  if (!layout->canAddress(decoded.id, /*allowGuarded=*/true))
    return std::nullopt;
  bool guarded = layout->guardedHandles.contains(decoded.id);
  const auto *bound = layout->findBound(decoded.id);
  uint64_t localOffset = static_cast<uint64_t>(decoded.offset);
  if (!bound || localOffset > bound->width ||
      width > bound->width - localOffset)
    return std::nullopt;
  OpBuilder builder(producer);
  Location location = producer->getLoc();
  // The sparse handle and dense scoped-index analyses proved every enclosing
  // selection valid, including four-state knownness. Recheck the physical root
  // and stable-handle capacity before using that certificate. IEEE 1800-2023
  // 7.4.5 and 11.5.1 fallbacks remain necessary for every unproved selection.
  bool matches =
      access && access->root == decoded.id && bound->width <= INT32_MAX;
  bool inBounds = matches && access->inBounds;
  bool wholeOrInvalid = matches && access->wholeOrInvalid;
  if (inBounds) {
    auto i64 = builder.getI64Type();
    Value amount = llvmConstant(builder, location, i64, localOffset);
    for (Value next : llvm::reverse(amounts))
      amount = arith::AddIOp::create(builder, location, amount, next);
    return DirectDynamicStateRange{
        llvmConstant(builder, location, builder.getI1Type(), 1),
        amount,
        bound->offset,
        0,
        bound->width,
        decoded.id,
        guarded,
        true,
        true,
        bound->containerWidth,
        bound->fourState};
  }
  // A guard-free handle is admitted only with the matching access proof.
  // Losing a certificate on a rewritten access must keep the generic path.
  if (guards.empty())
    return std::nullopt;
  Value valid = guards.front();
  for (Value next : ArrayRef<Value>(guards).drop_front())
    valid = arith::AndIOp::create(builder, location, valid, next);
  auto i64 = builder.getI64Type();
  Value amount = llvmConstant(builder, location, i64, localOffset);
  for (Value next : llvm::reverse(amounts)) {
    if (wholeOrInvalid) {
      // Typed array/field geometry proves containment when the original
      // index guards pass. No extra clipped-slice or handle-overflow checks
      // are needed on that path; invalid indices still use the guards.
      amount = arith::AddIOp::create(builder, location, amount, next);
      continue;
    }
    Value representable = arith::AndIOp::create(
        builder, location,
        arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sge, next,
            arith::SubIOp::create(
                builder, location,
                llvmConstant(builder, location, i64, INT32_MIN), amount)),
        arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::sle, next,
            arith::SubIOp::create(
                builder, location,
                llvmConstant(builder, location, i64, INT32_MAX), amount)));
    valid = arith::AndIOp::create(builder, location, valid, representable);
    next = arith::SelectOp::create(builder, location, representable, next,
                                   llvmConstant(builder, location, i64, 0));
    amount = arith::AddIOp::create(builder, location, amount, next);
  }
  return DirectDynamicStateRange{valid,           amount,
                                 bound->offset,   0,
                                 bound->width,    decoded.id,
                                 guarded,         false,
                                 wholeOrInvalid,  bound->containerWidth,
                                 bound->fourState};
}

// Canonical planes own an eight-byte guard after their logical extent (see
// materializeNativeStatePlanes and talos_rt_v1_native_state_initialize).
// A contained or clamped window may therefore use one native scalar access,
// including at the last byte. At most seven extra bytes are touched, and the
// logical value/mask still excludes every neighboring bit and guard byte.
static unsigned getNativePackedWindowWidth(unsigned valueWidth) {
  return valueWidth <= 57 ? llvm::PowerOf2Ceil(valueWidth + 7) : 0;
}

static void annotateCanonicalAccess(Operation *operation, uint64_t rootOffset,
                                    uint64_t rootWidth, unsigned spanWidth) {
  if (rootOffset > UINT64_MAX - rootWidth ||
      rootOffset + rootWidth > UINT64_MAX - 7)
    return;
  uint64_t begin = rootOffset / 8;
  uint64_t end = (rootOffset + rootWidth + 7) / 8;
  uint64_t padding = llvm::divideCeil(spanWidth, 8u);
  if (end > UINT64_MAX - padding)
    return;
  end += padding;
  // IEEE 1800-2023 11.5.1: the selector is contained or explicitly clamped
  // before this access. Include its complete physical window, not merely
  // the logical write mask, so adjacent packed fields cannot go stale.
  setNativeAccessWindow(operation,
                        DenseI64ArrayAttr::get(operation->getContext(),
                                               {int64_t(begin), int64_t(end)}));
}

Value loadDynamicPackedWindow(ConversionPatternRewriter &rewriter,
                              Location location,
                              schedule::StatePlane statePlane,
                              IntegerType resultType, Value absolute,
                              const DirectDynamicStateRange &range) {
  IntegerType i64 = rewriter.getI64Type();
  unsigned minimumSpanWidth = llvm::alignTo(resultType.getWidth(), 8u);
  unsigned maximumSpanWidth = llvm::alignTo(resultType.getWidth() + 7, 8u);
  Value byteOffset = arith::ShRUIOp::create(
      rewriter, location, absolute,
      llvmConstant(rewriter, location, i64, uint64_t{3}));
  Value firstBit =
      arith::AndIOp::create(rewriter, location, absolute,
                            llvmConstant(rewriter, location, i64, uint64_t{7}));
  auto loadSpan = [&](unsigned spanWidth) {
    IntegerType spanType = rewriter.getIntegerType(spanWidth);
    Value span = schedule::NativeStateLoadOp::create(
        rewriter, location, spanType, statePlane, byteOffset, 0, 1);
    annotateCanonicalAccess(span.getDefiningOp(), range.rootOffset,
                            range.rootWidth, spanWidth);
    Value firstBitShift =
        spanWidth == 64 ? firstBit
        : spanWidth < 64
            ? LLVM::TruncOp::create(rewriter, location, spanType, firstBit)
                  .getResult()
            : LLVM::ZExtOp::create(rewriter, location, spanType, firstBit)
                  .getResult();
    Value shifted =
        arith::ShRUIOp::create(rewriter, location, span, firstBitShift);
    return spanType == resultType
               ? shifted
               : LLVM::TruncOp::create(rewriter, location, resultType, shifted)
                     .getResult();
  };
  // Canonical planes carry padding bytes past their roots for word accesses.
  if (schedule::isCanonicalStatePlane(statePlane))
    if (unsigned nativeWidth =
            getNativePackedWindowWidth(resultType.getWidth()))
      return loadSpan(nativeWidth);
  if (minimumSpanWidth == maximumSpanWidth)
    return loadSpan(minimumSpanWidth);
  {
    Block *load = rewriter.getInsertionBlock();
    Block *continuation =
        rewriter.splitBlock(load, rewriter.getInsertionPoint());
    Region *region = load->getParent();
    Block *narrow = rewriter.createBlock(region, continuation->getIterator());
    Block *wide = rewriter.createBlock(region, continuation->getIterator());
    Block *loadedJoin = continuation;
    BlockArgument joined = loadedJoin->addArgument(resultType, location);
    rewriter.setInsertionPointToEnd(load);
    Value useNarrow = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::ule, firstBit,
        llvmConstant(rewriter, location, i64,
                     minimumSpanWidth - resultType.getWidth()));
    cf::CondBranchOp::create(rewriter, location, useNarrow, narrow,
                             ValueRange{}, wide, ValueRange{});
    rewriter.setInsertionPointToEnd(narrow);
    Value narrowValue = loadSpan(minimumSpanWidth);
    cf::BranchOp::create(rewriter, location, loadedJoin,
                         ValueRange{narrowValue});
    rewriter.setInsertionPointToEnd(wide);
    Value wideValue = loadSpan(maximumSpanWidth);
    cf::BranchOp::create(rewriter, location, loadedJoin, ValueRange{wideValue});
    rewriter.setInsertionPointToStart(loadedJoin);
    return joined;
  }
}

Value loadDirectDynamicPackedPlane(ConversionPatternRewriter &rewriter,
                                   Location location,
                                   schedule::StatePlane statePlane,
                                   IntegerType resultType,
                                   const DirectDynamicStateRange &range,
                                   bool unknownFallback,
                                   std::optional<PackedAccessUnit> unit = {}) {
  IntegerType i64 = rewriter.getI64Type();
  if (range.wholeOrInvalid && !range.inBounds) {
    // Keep the source array check in front of its memory access, like Clang's
    // lowering of an explicitly bounds-checked element. Invalid indices have
    // no partially overlapping bits and must produce the SV fallback value.
    Block *head = rewriter.getInsertionBlock();
    Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
    Value result = join->addArgument(resultType, location);
    Block *load = rewriter.createBlock(head->getParent(), join->getIterator());
    Block *fallback =
        rewriter.createBlock(head->getParent(), join->getIterator());
    rewriter.setInsertionPointToEnd(head);
    cf::CondBranchOp::create(rewriter, location, range.valid, load, fallback);
    rewriter.setInsertionPointToEnd(load);
    DirectDynamicStateRange contained = range;
    contained.inBounds = true;
    Value value =
        loadDirectDynamicPackedPlane(rewriter, location, statePlane, resultType,
                                     contained, unknownFallback, unit);
    cf::BranchOp::create(rewriter, location, join, ValueRange{value});
    rewriter.setInsertionPointToEnd(fallback);
    Value invalid = arith::ConstantOp::create(
        rewriter, location, resultType,
        rewriter.getIntegerAttr(resultType,
                                unknownFallback
                                    ? APInt::getAllOnes(resultType.getWidth())
                                    : APInt(resultType.getWidth(), 0)));
    cf::BranchOp::create(rewriter, location, join, ValueRange{invalid});
    rewriter.setInsertionPointToStart(join);
    return result;
  }
  if (unit) {
    // The typed record field and its byte-address certificate determine
    // a fixed unit before lowering erases the type. Sibling fields share
    // one address, integer width and constant field shift, as in Clang.
    Value offset = arith::SubIOp::create(
        rewriter, location, range.bitOffset,
        llvmConstant(rewriter, location, i64, unit->bitOffset));
    Value absolute = arith::AddIOp::create(
        rewriter, location, offset,
        llvmConstant(rewriter, location, i64,
                     range.rootOffset + range.localOffset));
    auto storageType = rewriter.getIntegerType(unit->width);
    Value byte = arith::ShRUIOp::create(
        rewriter, location, absolute, llvmConstant(rewriter, location, i64, 3));
    Value storage = schedule::NativeStateLoadOp::create(
        rewriter, location, storageType, statePlane, byte, 0, 1);
    if (range.inBounds)
      annotateCanonicalAccess(storage.getDefiningOp(), range.rootOffset,
                              range.rootWidth, storageType.getWidth());
    Value shifted = arith::ShRUIOp::create(
        rewriter, location, storage,
        llvmConstant(rewriter, location, storageType, unit->bitOffset));
    Value result = resizeNativeInteger(rewriter, location, shifted, resultType);
    return result;
  }
  if (range.inBounds) {
    // A proved contained selector in a register-sized root can read the same
    // canonical word used by its updates. Keep a constant physical address so
    // activation-local memory SSA can carry reductions through their CFG.
    // The bounds certificate concerns selectors only; both value/unknown
    // planes independently retain their contents (LRM 7.4.5, 11.5.1).
    if (range.rootWidth <= 64) {
      auto rootType = rewriter.getIntegerType(range.rootWidth);
      Value root = extractDirectPackedPlane(
          rewriter, location,
          loadDirectPackedPlane(rewriter, location, statePlane,
                                range.rootOffset, range.rootWidth,
                                range.containerWidth),
          rootType);
      Value offset = arith::AddIOp::create(
          rewriter, location, range.bitOffset,
          llvmConstant(rewriter, location, i64, range.localOffset));
      if (rootType != i64)
        offset = LLVM::TruncOp::create(rewriter, location, rootType, offset);
      Value selected = arith::ShRUIOp::create(rewriter, location, root, offset);
      return rootType == resultType
                 ? selected
                 : LLVM::TruncOp::create(rewriter, location, resultType,
                                         selected)
                       .getResult();
    }
    Value absolute = arith::AddIOp::create(
        rewriter, location, range.bitOffset,
        llvmConstant(rewriter, location, i64,
                     range.rootOffset + range.localOffset));
    return loadDynamicPackedWindow(rewriter, location, statePlane, resultType,
                                   absolute, range);
  }
  Value zero = llvmConstant(rewriter, location, i64, 0);
  Value minimum = llvmConstant(
      rewriter, location, i64,
      static_cast<uint64_t>(-static_cast<int64_t>(resultType.getWidth() - 1)));
  Value maximum = llvmConstant(rewriter, location, i64, range.rootWidth - 1);
  Value overlapsLow = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sge, range.bitOffset, minimum);
  Value overlapsHigh = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sle, range.bitOffset, maximum);
  Value encodesLow = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sge, range.bitOffset,
      llvmConstant(rewriter, location, i64, static_cast<uint64_t>(INT32_MIN)));
  Value encodesHigh = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sle, range.bitOffset,
      llvmConstant(rewriter, location, i64, INT32_MAX));
  Value valid = arith::AndIOp::create(
      rewriter, location, range.valid,
      arith::AndIOp::create(
          rewriter, location,
          arith::AndIOp::create(rewriter, location, overlapsLow, overlapsHigh),
          arith::AndIOp::create(rewriter, location, encodesLow, encodesHigh)));

  Block *head = rewriter.getInsertionBlock();
  Block *continuation = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  BlockArgument result = continuation->addArgument(resultType, location);
  Region *region = head->getParent();
  Block *load = rewriter.createBlock(region, continuation->getIterator());
  Block *fallback = rewriter.createBlock(region, continuation->getIterator());
  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, location, valid, load, ValueRange{},
                           fallback, ValueRange{});

  rewriter.setInsertionPointToEnd(load);
  Value negative = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::slt, range.bitOffset, zero);
  Value nonnegative = arith::SelectOp::create(rewriter, location, negative,
                                              zero, range.bitOffset);
  Value lastFullStart = llvmConstant(rewriter, location, i64,
                                     range.rootWidth - resultType.getWidth());
  Value aboveLastFullStart =
      arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::ugt,
                            nonnegative, lastFullStart);
  Value clamped = arith::SelectOp::create(
      rewriter, location, aboveLastFullStart, lastFullStart, nonnegative);
  Value delta =
      arith::SubIOp::create(rewriter, location, range.bitOffset, clamped);
  Value deltaNegative = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::slt, delta, zero);
  Value negatedDelta = arith::SubIOp::create(rewriter, location, zero, delta);
  Value absoluteDelta = arith::SelectOp::create(
      rewriter, location, deltaNegative, negatedDelta, delta);
  Value absolute =
      arith::AddIOp::create(rewriter, location, clamped,
                            llvmConstant(rewriter, location, i64,
                                         range.rootOffset + range.localOffset));
  Value loaded = loadDynamicPackedWindow(rewriter, location, statePlane,
                                         resultType, absolute, range);
  Value resultShift =
      resultType.getWidth() == 64 ? absoluteDelta
      : resultType.getWidth() > 64
          ? LLVM::ZExtOp::create(rewriter, location, resultType, absoluteDelta)
                .getResult()
          : LLVM::TruncOp::create(rewriter, location, resultType, absoluteDelta)
                .getResult();
  Value alignedLeft =
      arith::ShLIOp::create(rewriter, location, loaded, resultShift);
  Value alignedRight =
      arith::ShRUIOp::create(rewriter, location, loaded, resultShift);
  Value aligned = arith::SelectOp::create(rewriter, location, deltaNegative,
                                          alignedLeft, alignedRight);

  IntegerType maskType = rewriter.getIntegerType(resultType.getWidth() + 1);
  Value maskWidth =
      maskType.getWidth() == 64 ? absoluteDelta
      : maskType.getWidth() < 64
          ? LLVM::TruncOp::create(rewriter, location, maskType, absoluteDelta)
                .getResult()
          : LLVM::ZExtOp::create(rewriter, location, maskType, absoluteDelta)
                .getResult();
  Value overlapWidth = arith::SubIOp::create(
      rewriter, location,
      llvmConstant(rewriter, location, maskType, resultType.getWidth()),
      maskWidth);
  Value lowMask = arith::SubIOp::create(
      rewriter, location,
      arith::ShLIOp::create(rewriter, location,
                            llvmConstant(rewriter, location, maskType, 1),
                            overlapWidth),
      llvmConstant(rewriter, location, maskType, 1));
  Value outputStart =
      arith::SelectOp::create(rewriter, location, deltaNegative, maskWidth,
                              llvmConstant(rewriter, location, maskType, 0));
  Value mask = LLVM::TruncOp::create(
      rewriter, location, resultType,
      arith::ShLIOp::create(rewriter, location, lowMask, outputStart));
  Value masked = arith::AndIOp::create(rewriter, location, aligned, mask);
  if (unknownFallback)
    masked = arith::OrIOp::create(
        rewriter, location, masked,
        arith::XOrIOp::create(
            rewriter, location, mask,
            arith::ConstantOp::create(
                rewriter, location, resultType,
                rewriter.getIntegerAttr(
                    resultType, APInt::getAllOnes(resultType.getWidth())))));
  cf::BranchOp::create(rewriter, location, continuation, ValueRange{masked});

  rewriter.setInsertionPointToEnd(fallback);
  APInt fallbackValue = unknownFallback
                            ? APInt::getAllOnes(resultType.getWidth())
                            : APInt(resultType.getWidth(), 0);
  Value invalid = arith::ConstantOp::create(
      rewriter, location, resultType,
      rewriter.getIntegerAttr(resultType, fallbackValue));
  cf::BranchOp::create(rewriter, location, continuation, ValueRange{invalid});
  rewriter.setInsertionPointToStart(continuation);
  return result;
}

DirectPackedPlane loadDirectPackedPlane(OpBuilder &builder, Location location,
                                        schedule::StatePlane statePlane,
                                        uint64_t bitOffset, unsigned width,
                                        unsigned containerWidth, bool read,
                                        std::optional<PackedAccessUnit> unit) {
  uint64_t firstByte = bitOffset / 8;
  unsigned firstBit = static_cast<unsigned>(bitOffset % 8);
  assert(!containerWidth ||
         (firstBit == 0 && containerWidth >= width && containerWidth <= 64));
  unsigned byteCount =
      containerWidth ? containerWidth / 8 : (firstBit + width + 7) / 8;
  if (unit && !containerWidth) {
    firstByte = (bitOffset - unit->bitOffset) / 8;
    firstBit = unit->bitOffset;
    byteCount = unit->width / 8;
  }
  IntegerType spanType = builder.getIntegerType(byteCount * 8);
  Value span;
  if (read)
    span = schedule::NativeStateLoadOp::create(
        builder, location, spanType, statePlane, Value{}, firstByte, 1);
  return {statePlane, firstByte, spanType, span, firstBit};
}

Value extractDirectPackedPlane(OpBuilder &builder, Location location,
                               const DirectPackedPlane &plane,
                               IntegerType resultType) {
  Value shifted = plane.span;
  if (plane.bitOffset != 0)
    shifted = arith::ShRUIOp::create(
        builder, location, shifted,
        llvmConstant(builder, location, plane.spanType, plane.bitOffset));
  if (shifted.getType() == resultType)
    return shifted;
  return LLVM::TruncOp::create(builder, location, resultType, shifted);
}

Value storeDirectPackedPlane(OpBuilder &builder, Location location, Value input,
                             schedule::StatePlane statePlane,
                             uint64_t bitOffset, bool trackChange,
                             unsigned containerWidth,
                             std::optional<PackedAccessUnit> unit) {
  IntegerType inputType = cast<IntegerType>(input.getType());
  bool wholeUnit =
      containerWidth ||
      (unit ? unit->bitOffset == 0 &&
                  (unit->width == inputType.getWidth() || unit->ownsPadding)
            : bitOffset % 8 == 0 && inputType.getWidth() % 8 == 0);
  DirectPackedPlane plane = loadDirectPackedPlane(
      builder, location, statePlane, bitOffset, inputType.getWidth(),
      containerWidth, !wholeUnit || trackChange, unit);
  if (wholeUnit) {
    // Like Clang, a value filling its access unit needs no read/modify/write.
    // A complete logical root also owns its allocation padding and may fill
    // it by zero-extension. Partial fields retain masked updates below.
    Value extended =
        inputType == plane.spanType
            ? input
            : LLVM::ZExtOp::create(builder, location, plane.spanType, input);
    plane.store(builder, location, extended);
    if (!trackChange)
      return llvmConstant(builder, location, builder.getI1Type(), 0);
    Value old = extractDirectPackedPlane(builder, location, plane, inputType);
    return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne,
                                 old, input);
  }
  APInt fieldMask =
      APInt::getBitsSet(plane.spanType.getWidth(), plane.bitOffset,
                        plane.bitOffset + inputType.getWidth());
  Value mask = arith::ConstantOp::create(
      builder, location, plane.spanType,
      builder.getIntegerAttr(plane.spanType, fieldMask));
  Value preserved = arith::AndIOp::create(
      builder, location, plane.span,
      arith::XOrIOp::create(
          builder, location, mask,
          arith::ConstantOp::create(
              builder, location, plane.spanType,
              builder.getIntegerAttr(
                  plane.spanType,
                  APInt::getAllOnes(plane.spanType.getWidth())))));
  Value extended =
      inputType == plane.spanType
          ? input
          : LLVM::ZExtOp::create(builder, location, plane.spanType, input);
  if (plane.bitOffset != 0)
    extended = arith::ShLIOp::create(
        builder, location, extended,
        llvmConstant(builder, location, plane.spanType, plane.bitOffset));
  Value updated = arith::OrIOp::create(
      builder, location, preserved,
      arith::AndIOp::create(builder, location, extended, mask));
  plane.store(builder, location, updated);
  if (!trackChange)
    return llvmConstant(builder, location, builder.getI1Type(), 0);
  Value old = extractDirectPackedPlane(builder, location, plane, inputType);
  return arith::CmpIOp::create(builder, location, arith::CmpIPredicate::ne, old,
                               input);
}

} // namespace detail

namespace detail {

Value tryLoadSelectedStaticStatePlane(
    OpBuilder &builder, Location location, Value handle, IntegerType resultType,
    schedule::StatePlane statePlane, const NativeStateLayout *directLayout,
    bool assumeClean, llvm::function_ref<bool(uint64_t, uint64_t)> isKnownZero,
    llvm::function_ref<Value(Value)> remap, uint64_t additionalOffset,
    const TypeConverter *converter) {
  // CFG canonicalization can merge reads into selects or block arguments of
  // distinct handles. Every incoming leaf must be in bounds and free of
  // runtime overlays before its read can be speculated. Keep the loads at the
  // original read, so changes on predecessor paths are observed there.
  auto selected = [](Value value) -> Operation * {
    Operation *op = value.getDefiningOp();
    return isa_and_nonnull<arith::SelectOp, LLVM::SelectOp>(op) ? op : nullptr;
  };
  if (selected(handle) || isa<BlockArgument>(handle)) {
    SmallVector<std::pair<uint64_t, DirectStaticStateRange>, 4> leaves;
    DenseSet<uint64_t> leafHandles;
    DenseSet<Value> visited;
    SmallVector<Value> pending{handle};
    bool direct = true;
    while (!pending.empty() && direct) {
      // Predecessor operands can still reference replaced operations or block
      // arguments until dialect conversion commits its pending rewrites.
      Value current = pending.pop_back_val();
      if (remap)
        current = remap(current);
      if (!current) {
        direct = false;
        break;
      }
      if (!visited.insert(current).second)
        continue;
      // Follow block arguments ourselves, including cycles and joins with
      // distinct incoming constants.
      auto leaf = isa<BlockArgument>(current)
                      ? std::nullopt
                      : resolveDirectStaticStateRange(
                            current, resultType.getWidth(), directLayout);
      if (leaf && (!leaf->guarded || assumeClean)) {
        if (additionalOffset) {
          const auto *bound = directLayout->findBound(leaf->staticID);
          if (!bound || leaf->localOffset > uint64_t{INT32_MAX} ||
              additionalOffset > uint64_t{INT32_MAX} - leaf->localOffset ||
              additionalOffset > bound->width - leaf->localOffset ||
              resultType.getWidth() >
                  bound->width - leaf->localOffset - additionalOffset) {
            direct = false;
            break;
          }
          leaf->offset += additionalOffset;
          leaf->localOffset += additionalOffset;
          leaf->containerWidth = 0;
          leaf->accessUnit =
              directLayout->packedStorage
                  ? directLayout->packedStorage->get(
                        bound->type, bound->offset, leaf->localOffset,
                        resultType.getWidth())
                  : std::nullopt;
        }
        uint64_t encoded = *resolveCFGConstantInteger(current);
        if (leafHandles.insert(encoded).second)
          leaves.emplace_back(encoded, *leaf);
      } else if (Operation *select = selected(current)) {
        pending.push_back(select->getOperand(1));
        pending.push_back(select->getOperand(2));
      } else if (auto argument = dyn_cast<BlockArgument>(current)) {
        Block *block = argument.getOwner();
        if (block->hasNoPredecessors()) {
          direct = false;
          break;
        }
        for (Block *predecessor : block->getPredecessors()) {
          Operation *terminator = predecessor->getTerminator();
          auto branch = dyn_cast<BranchOpInterface>(terminator);
          if (!branch) {
            direct = false;
            break;
          }
          for (unsigned successor = 0;
               successor != terminator->getNumSuccessors(); ++successor) {
            if (terminator->getSuccessor(successor) != block)
              continue;
            auto operands = branch.getSuccessorOperands(successor);
            Value incoming = getIncomingHandleOperand(argument, operands, converter);
            if (!incoming) {
              direct = false;
              break;
            }
            pending.push_back(incoming);
          }
          if (!direct)
            break;
        }
      } else {
        direct = false;
      }
    }
    if (direct && !leaves.empty()) {
      if (isKnownZero && llvm::all_of(leaves, [&](const auto &leaf) {
            return isKnownZero(leaf.second.offset, resultType.getWidth());
          }))
        return llvmConstant(builder, location, resultType, 0);
      Value result;
      for (const auto &[encoded, range] : leaves) {
        Value loaded = extractDirectPackedPlane(
            builder, location,
            loadDirectPackedPlane(builder, location, statePlane, range.offset,
                                  resultType.getWidth(), range.containerWidth,
                                  true, range.accessUnit),
            resultType);
        if (!result) {
          result = loaded;
          continue;
        }
        Value matches = arith::CmpIOp::create(
            builder, location, arith::CmpIPredicate::eq, handle,
            llvmConstant(builder, location, handle.getType(), encoded));
        result =
            arith::SelectOp::create(builder, location, matches, loaded, result);
      }
      return result;
    }
  }
  return {};
}

Value loadStatePlane(ConversionPatternRewriter &rewriter,
                     const TypeConverter &converter, Location location,
                     Value handle, IntegerType resultType,
                     schedule::StatePlane statePlane, bool unknownFallback,
                     uint64_t stateBitCount,
                     const NativeStateLayout *directLayout,
                     Value guardedPermission, bool assumeClean,
                     const NativeStateAccessInfo *access) {
  auto accessUnit = access ? access->accessUnit : std::nullopt;
  std::optional<DirectStaticStateRange> range = resolveDirectStaticStateRange(
      handle, resultType.getWidth(), directLayout);
  if (range && (!range->guarded || assumeClean))
    return extractDirectPackedPlane(
        rewriter, location,
        loadDirectPackedPlane(rewriter, location, statePlane, range->offset,
                              resultType.getWidth(), range->containerWidth,
                              true, range->accessUnit),
        resultType);
  if (Value selected = tryLoadSelectedStaticStatePlane(
          rewriter, location, handle, resultType, statePlane, directLayout,
          assumeClean, /*isKnownZero=*/nullptr,
          [&](Value value) { return rewriter.getRemappedValue(value); }, 0,
          &converter))
    return selected;
  std::optional<DirectDynamicStateRange> dynamicRange =
      resolveDirectDynamicStateRange(handle, resultType.getWidth(),
                                     directLayout, access);
  if (dynamicRange && (!access || access->root != dynamicRange->staticID ||
                       !dynamicRange->wholeOrInvalid))
    accessUnit.reset();
  if (dynamicRange && (!dynamicRange->guarded || assumeClean))
    return loadDirectDynamicPackedPlane(rewriter, location, statePlane,
                                        resultType, *dynamicRange,
                                        unknownFallback, accessUnit);

  auto emitGeneric = [&]() -> Value {
    // The runtime reads through the handle. A bit the handle does not name
    // reads as X (IEEE 1800-2023 7.4.5, 11.5.1), which is the
    // `unknownFallback` every caller passes for the direct paths above.
    return schedule::NativeStateLoadHandleOp::create(
        rewriter, location, resultType, statePlane, handle, stateBitCount);
  };
  if ((!range || !range->guarded) && (!dynamicRange || !dynamicRange->guarded))
    return emitGeneric();

  Block *head = rewriter.getInsertionBlock();
  Block *continuation = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  BlockArgument result = continuation->addArgument(resultType, location);
  Region *region = head->getParent();
  Block *directBlock =
      rewriter.createBlock(region, continuation->getIterator());
  Block *genericBlock =
      rewriter.createBlock(region, continuation->getIterator());

  rewriter.setInsertionPointToEnd(head);
  Value useDirect = guardedPermission
                        ? guardedPermission
                        : staticSpecializationGuard(
                              rewriter, location,
                              range ? range->staticID : dynamicRange->staticID,
                              TALOS_RT_STATIC_ROOT_READ);
  markLikelyTrue(cf::CondBranchOp::create(rewriter, location, useDirect,
                                          directBlock, ValueRange{},
                                          genericBlock, ValueRange{}));

  rewriter.setInsertionPointToEnd(directBlock);
  // The guard certifies storage addressing, not the selected value's
  // knownness. Keep the dynamic range's own bounds and X/Z fallback checks.
  Value direct =
      range ? extractDirectPackedPlane(
                  rewriter, location,
                  loadDirectPackedPlane(rewriter, location, statePlane,
                                        range->offset, resultType.getWidth(),
                                        range->containerWidth, true,
                                        range->accessUnit),
                  resultType)
            : loadDirectDynamicPackedPlane(rewriter, location, statePlane,
                                           resultType, *dynamicRange,
                                           unknownFallback, accessUnit);
  cf::BranchOp::create(rewriter, location, continuation, ValueRange{direct});

  rewriter.setInsertionPointToEnd(genericBlock);
  Value generic = emitGeneric();
  cf::BranchOp::create(rewriter, location, continuation, ValueRange{generic});

  rewriter.setInsertionPointToStart(continuation);
  return result;
}

Value storeStatePlane(ConversionPatternRewriter &rewriter, Location location,
                      Value handle, Value input,
                      schedule::StatePlane statePlane, uint64_t stateBitCount,
                      const NativeStateLayout *directLayout,
                      Value guardedPermission, bool assumeClean,
                      bool trackChange, bool continuous) {
  IntegerType inputType = cast<IntegerType>(input.getType());
  std::optional<DirectStaticStateRange> range =
      resolveDirectStaticStateRange(handle, inputType.getWidth(), directLayout);
  if (range && continuous && (assumeClean || !range->guarded) &&
      directLayout->directContinuous) {
    // Keep the actual contribution even when no writer is attached. These
    // pointers bind the runtime's own retained planes, so a later force,
    // deposit, or release needs neither reconstruction nor a shadow import.
    schedule::StatePlane retained =
        statePlane == schedule::StatePlane::Unknown
            ? schedule::StatePlane::ContributionUnknown
            : schedule::StatePlane::ContributionValue;
    storeDirectPackedPlane(rewriter, location, input, retained, range->offset,
                           false, range->containerWidth, range->accessUnit);
    if (statePlane == schedule::StatePlane::Value) {
      Value mask = arith::ConstantOp::create(
          rewriter, location, inputType,
          rewriter.getIntegerAttr(inputType,
                                  APInt::getAllOnes(inputType.getWidth())));
      storeDirectPackedPlane(
          rewriter, location, mask, schedule::StatePlane::ContributionMask,
          range->offset, false, range->containerWidth, range->accessUnit);
    }
    return storeDirectPackedPlane(rewriter, location, input, statePlane,
                                  range->offset, trackChange,
                                  range->containerWidth, range->accessUnit);
  }
  // Unguarded roots can never be forced or procedurally assigned, so they do
  // not need a retained continuous value for release. Guarded continuous
  // roots still need the runtime path even in an assume-clean specialization:
  // the clean publication may precede a later force.
  if (range && (!range->guarded || (!continuous && assumeClean)))
    return storeDirectPackedPlane(rewriter, location, input, statePlane,
                                  range->offset, trackChange,
                                  range->containerWidth, range->accessUnit);

  auto emitGeneric = [&]() -> Value {
    return schedule::NativeStateStoreHandleOp::create(
        rewriter, location, input, statePlane, handle, stateBitCount,
        continuous);
  };
  if (continuous || !range || !range->guarded)
    return emitGeneric();

  Block *head = rewriter.getInsertionBlock();
  Block *continuation = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  BlockArgument changed =
      continuation->addArgument(rewriter.getI1Type(), location);
  Region *region = head->getParent();
  Block *directBlock =
      rewriter.createBlock(region, continuation->getIterator());
  Block *genericBlock =
      rewriter.createBlock(region, continuation->getIterator());

  rewriter.setInsertionPointToEnd(head);
  Value useDirect =
      guardedPermission
          ? guardedPermission
          : staticSpecializationGuard(rewriter, location, range->staticID,
                                      TALOS_RT_STATIC_ROOT_WRITE);
  markLikelyTrue(cf::CondBranchOp::create(rewriter, location, useDirect,
                                          directBlock, ValueRange{},
                                          genericBlock, ValueRange{}));

  rewriter.setInsertionPointToEnd(directBlock);
  Value directChanged = storeDirectPackedPlane(
      rewriter, location, input, statePlane, range->offset, trackChange,
      range->containerWidth, range->accessUnit);
  cf::BranchOp::create(rewriter, location, continuation,
                       ValueRange{directChanged});

  rewriter.setInsertionPointToEnd(genericBlock);
  Value genericChanged = emitGeneric();
  cf::BranchOp::create(rewriter, location, continuation,
                       ValueRange{genericChanged});

  rewriter.setInsertionPointToStart(continuation);
  return changed;
}

void noteUnreportedStore(Block *block, uint32_t root) {
  Operation *function = block->getParentOp();
  while (function && !isa<FunctionOpInterface>(function))
    function = function->getParentOp();
  if (!function ||
      !native::has<native::CheckWakeups>(function->getParentOfType<ModuleOp>()))
    return;
  SmallVector<int32_t> roots;
  if (auto known = native::get<native::UnreportedStoreRoots>(function))
    llvm::append_range(roots, known.asArrayRef());
  if (llvm::is_contained(roots, static_cast<int32_t>(root)))
    return;
  roots.push_back(static_cast<int32_t>(root));
  native::set<native::UnreportedStoreRoots>(
      function, DenseI32ArrayAttr::get(function->getContext(), roots));
}

// The caller has checked the root, selectors and representation before
// emitting control flow. This helper always materializes the selected store.
static void emitResolvedDynamicPackedStore(
    ConversionPatternRewriter &rewriter, Location location,
    DirectDynamicStateRange range, Value value, Value unknown,
    const NativeStateLayout *layout, bool twoState,
    schedule::SourceOwnerAttr sourceOwner,
    std::optional<PackedAccessUnit> accessUnit, bool nbaEquivalent,
    bool continuous, bool logicValue) {
  auto inputType = cast<IntegerType>(value.getType());
  bool needsNotification = layout->transitionHandles.contains(range.staticID);
  if (!needsNotification && !range.guarded)
    noteUnreportedStore(rewriter.getInsertionBlock(), range.staticID);
  // As in storeStatePlane: a continuous assignment also writes its retained
  // contribution, all of its selected bits, so a later force and release
  // restores it (IEEE 1800-2023 10.6.2). The retained unknown plane exists
  // only for a four-state store of a logic value.
  bool retain = continuous && layout->directContinuous;
  bool storeUnknown = !twoState && range.rootFourState;
  bool retainUnknown = retain && logicValue && storeUnknown;
  auto allOnes = [&]() -> Value {
    return arith::ConstantOp::create(
        rewriter, location, inputType,
        rewriter.getIntegerAttr(inputType,
                                APInt::getAllOnes(inputType.getWidth())));
  };
  if (auto function = rewriter.getInsertionBlock()->getParentOp())
    if (auto roots = native::get<native::NoTransitionRoots>(function))
      needsNotification &= !llvm::is_contained(
          roots.asArrayRef(), static_cast<int32_t>(range.staticID));
  if (range.rootWidth > 64 || accessUnit) {
    Block *guardContinuation = nullptr;
    if (range.wholeOrInvalid && !range.inBounds) {
      // A typed array access denotes a complete element or no storage. Emit
      // the ordinary guarded store shape: if valid, update the element. Invalid
      // indices must not cause a dummy read/modify/write or a notification.
      Block *head = rewriter.getInsertionBlock();
      guardContinuation =
          rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Block *body = rewriter.createBlock(head->getParent(),
                                         guardContinuation->getIterator());
      rewriter.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(rewriter, location, range.valid, body,
                               guardContinuation);
      rewriter.setInsertionPointToEnd(body);
      range.inBounds = true;
      range.valid = llvmConstant(rewriter, location, rewriter.getI1Type(), 1);
    }
    // Update only the selected bits, independently of the aggregate root's
    // size. Clip partial and invalid selects exactly as LRM 11.5.1
    // requires, and publish after both planes have been stored (4.6(a)).
    auto i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value zero = llvmConstant(rewriter, location, i64, 0);
    Value offset = range.bitOffset;
    Value valid = range.valid, clamped = offset, lowClip = zero,
          highClip = zero;
    if (!range.inBounds) {
      valid = arith::AndIOp::create(
          rewriter, location, range.valid,
          arith::AndIOp::create(
              rewriter, location,
              arith::CmpIOp::create(
                  rewriter, location, arith::CmpIPredicate::sgt, offset,
                  llvmConstant(rewriter, location, i64,
                               -int64_t(inputType.getWidth()))),
              arith::CmpIOp::create(
                  rewriter, location, arith::CmpIPredicate::slt, offset,
                  llvmConstant(rewriter, location, i64, range.rootWidth))));
      Value safe =
          arith::SelectOp::create(rewriter, location, valid, offset, zero);
      Value negative = arith::CmpIOp::create(
          rewriter, location, arith::CmpIPredicate::slt, safe, zero);
      Value last = llvmConstant(rewriter, location, i64,
                                range.rootWidth - inputType.getWidth());
      Value above = arith::CmpIOp::create(
          rewriter, location, arith::CmpIPredicate::sgt, safe, last);
      clamped = arith::SelectOp::create(
          rewriter, location, above, last,
          arith::SelectOp::create(rewriter, location, negative, zero, safe));
      lowClip = arith::SelectOp::create(
          rewriter, location, negative,
          arith::SubIOp::create(rewriter, location, zero, safe), zero);
      highClip = arith::SelectOp::create(
          rewriter, location, above,
          arith::SubIOp::create(rewriter, location, safe, last), zero);
    }
    Value absolute = arith::AddIOp::create(
        rewriter, location, clamped,
        llvmConstant(rewriter, location, i64, range.rootOffset));
    if (accessUnit)
      absolute = arith::SubIOp::create(
          rewriter, location, absolute,
          llvmConstant(rewriter, location, i64, accessUnit->bitOffset));
    Value byte = arith::ShRUIOp::create(
        rewriter, location, absolute, llvmConstant(rewriter, location, i64, 3));
    Value bit = arith::AndIOp::create(rewriter, location, absolute,
                                      llvmConstant(rewriter, location, i64, 7));
    Value fieldBit = accessUnit ? llvmConstant(rewriter, location, i64,
                                               accessUnit->bitOffset)
                                : bit;
    unsigned accessWidth =
        accessUnit ? accessUnit->width : inputType.getWidth();
    unsigned nativeWindowWidth = accessUnit
                                     ? accessUnit->width
                                     : getNativePackedWindowWidth(accessWidth);
    auto windowType = rewriter.getIntegerType(
        nativeWindowWidth ? nativeWindowWidth
                          : llvm::alignTo(accessWidth + 7, uint64_t{8}));
    auto resize = [&](Value value, IntegerType type) -> Value {
      if (value.getType() == type)
        return value;
      return cast<IntegerType>(value.getType()).getWidth() < type.getWidth()
                 ? LLVM::ZExtOp::create(rewriter, location, type, value)
                       .getResult()
                 : LLVM::TruncOp::create(rewriter, location, type, value)
                       .getResult();
    };
    Value left = resize(highClip, windowType);
    Value right = resize(lowClip, windowType);
    Value shift = resize(fieldBit, windowType);
    Value payloadMask = arith::ConstantOp::create(
        rewriter, location, windowType,
        rewriter.getIntegerAttr(
            windowType,
            APInt::getLowBitsSet(windowType.getWidth(), inputType.getWidth())));
    Value mask = arith::ShLIOp::create(
        rewriter, location,
        arith::ShRUIOp::create(rewriter, location, payloadMask, right), left);
    // The high-clipped target is shifted back into a complete in-root
    // window. Discard mask bits beyond that window before positioning it in
    // the plane; otherwise a select crossing the root's end writes into the
    // next packed variable (IEEE 1800-2023 11.5.1).
    mask = arith::AndIOp::create(rewriter, location, mask, payloadMask);
    mask = arith::ShLIOp::create(rewriter, location, mask, shift);
    mask = arith::SelectOp::create(
        rewriter, location, valid, mask,
        llvmConstant(rewriter, location, windowType, 0));
    // Typed accesses to a plane's window at the dynamic byte.
    // The retained planes span exactly the state's limbs, without the tail
    // guard of the state planes, so their windows end at the last byte of
    // the selected bits (or of the access unit), and only a partial merge
    // reads their old bytes.
    auto store = [&](schedule::StatePlane statePlane, Value input,
                     bool retained = false) {
      Value positioned = input
                             ? resize(input, windowType)
                             : llvmConstant(rewriter, location, windowType, 0);
      positioned = arith::ShLIOp::create(
          rewriter, location,
          arith::ShLIOp::create(
              rewriter, location,
              arith::ShRUIOp::create(rewriter, location, positioned, right),
              left),
          shift);
      auto writeWindow = [&](unsigned width) {
        auto spanType = rewriter.getIntegerType(width);
        bool wholeUnit = accessUnit && accessUnit->bitOffset == 0 &&
                         (inputType.getWidth() == accessUnit->width ||
                          accessUnit->ownsPadding);
        bool readOld = !wholeUnit || (needsNotification && !retained);
        Value old = llvmConstant(rewriter, location, windowType, 0);
        if (readOld) {
          auto load = schedule::NativeStateLoadOp::create(
              rewriter, location, spanType, statePlane, byte, 0, 1);
          annotateCanonicalAccess(load, range.rootOffset, range.rootWidth,
                                  width);
          old = resize(load, windowType);
        }
        Value updated;
        if (wholeUnit) {
          updated = positioned;
        } else {
          updated = arith::XOrIOp::create(
              rewriter, location, old,
              arith::AndIOp::create(
                  rewriter, location, mask,
                  arith::XOrIOp::create(rewriter, location, old, positioned)));
        }
        auto write = schedule::NativeStateStoreOp::create(
            rewriter, location, resize(updated, spanType), statePlane, byte, 0,
            1);
        annotateCanonicalAccess(write, range.rootOffset, range.rootWidth,
                                width);
        // The clipped mask preserves every bit outside the root, including
        // neighboring bits in the first and last byte. Retain that proof for
        // promotion bookkeeping even though the byte address is dynamic.
        if (statePlane == schedule::StatePlane::Unknown)
          setNativeAccessWrittenBits(write, rewriter.getDenseI64ArrayAttr(
                                                {int64_t(range.rootOffset),
                                                 int64_t(range.rootWidth)}));
        return std::pair<Value, Value>{
            resize(arith::ShRUIOp::create(rewriter, location, old, shift),
                   inputType),
            resize(arith::ShRUIOp::create(rewriter, location, updated, shift),
                   inputType)};
      };
      unsigned minimumWidth = llvm::alignTo(accessWidth, uint64_t{8});
      unsigned exactWidth = llvm::alignTo(accessWidth + 7, uint64_t{8});
      if (nativeWindowWidth && (accessUnit || !retained))
        return writeWindow(nativeWindowWidth);
      if (minimumWidth == exactWidth)
        return writeWindow(minimumWidth);
      // Larger windows retain byte-precise accesses. The native scalar guard
      // proof does not apply to them.
      Block *head = rewriter.getInsertionBlock();
      Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Value old = join->addArgument(inputType, location);
      Value updated = join->addArgument(inputType, location);
      Block *narrow =
          rewriter.createBlock(head->getParent(), join->getIterator());
      Block *wide =
          rewriter.createBlock(head->getParent(), join->getIterator());
      rewriter.setInsertionPointToEnd(head);
      Value needsWide = arith::CmpIOp::create(
          rewriter, location, arith::CmpIPredicate::ugt, bit,
          llvmConstant(rewriter, location, i64, minimumWidth - accessWidth));
      cf::CondBranchOp::create(rewriter, location, needsWide, wide, narrow);
      for (auto [block, width] :
           {std::pair{narrow, minimumWidth}, std::pair{wide, exactWidth}}) {
        rewriter.setInsertionPointToEnd(block);
        auto [previous, next] = writeWindow(width);
        cf::BranchOp::create(rewriter, location, join,
                             ValueRange{previous, next});
      }
      rewriter.setInsertionPointToStart(join);
      return std::pair<Value, Value>{old, updated};
    };
    if (retain) {
      store(schedule::StatePlane::ContributionValue, value, true);
      if (retainUnknown)
        store(schedule::StatePlane::ContributionUnknown, unknown, true);
      store(schedule::StatePlane::ContributionMask, allOnes(), true);
    }
    auto [oldValue, newValue] = store(schedule::StatePlane::Value, value);
    Value oldUnknown = llvmConstant(rewriter, location, inputType, 0);
    Value newUnknown = oldUnknown;
    if (storeUnknown)
      std::tie(oldUnknown, newUnknown) =
          store(schedule::StatePlane::Unknown, unknown);
    if (needsNotification) {
      Value context = LLVM::LoadOp::create(
          rewriter, location, pointer,
          LLVM::AddressOfOp::create(rewriter, location, pointer,
                                    "__talos_current_context"),
          8);
      for (unsigned low = 0; low < inputType.getWidth(); low += 64) {
        unsigned width = std::min(64u, inputType.getWidth() - low);
        auto chunk = [&](Value value) -> Value {
          if (low)
            value = arith::ShRUIOp::create(
                rewriter, location, value,
                llvmConstant(rewriter, location, inputType, low));
          value = resize(value, rewriter.getIntegerType(width));
          return resize(value, i64);
        };
        auto transition = schedule::NativeTransitionOp::create(
            rewriter, location, context,
            arith::AddIOp::create(rewriter, location, clamped,
                                  llvmConstant(rewriter, location, i64, low)),
            chunk(oldValue), chunk(oldUnknown), chunk(newValue),
            chunk(newUnknown), rewriter.getI64IntegerAttr(range.staticID),
            rewriter.getI64IntegerAttr(width), sourceOwner);
        if (nbaEquivalent)
          ::talos::schedule::set<
              ::talos::schedule::Field::EvalNbaEquivalentStore>(
              transition, rewriter.getUnitAttr());
      }
    }
    if (guardContinuation) {
      cf::BranchOp::create(rewriter, location, guardContinuation);
      rewriter.setInsertionPointToStart(guardContinuation);
    }
    return;
  }
  // One machine-word root permits an exact read/modify/write without a
  // runtime handle lookup. Invalid selects are no-ops; overhanging selects
  // update only their in-range bits (LRM 11.5.1).
  auto i64 = rewriter.getI64Type();
  auto rootType = rewriter.getIntegerType(range.rootWidth);
  Value zero = llvmConstant(rewriter, location, i64, 0);
  Value offset = range.bitOffset;
  Value valid = range.valid, right = zero, left = offset;
  if (range.wholeOrInvalid && !range.inBounds) {
    left = arith::SelectOp::create(rewriter, location, valid, offset, zero);
  } else if (!range.inBounds) {
    Value aboveBegin = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::sgt, offset,
        llvmConstant(rewriter, location, i64, -int64_t(inputType.getWidth())));
    Value belowEnd = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::slt, offset,
        llvmConstant(rewriter, location, i64, range.rootWidth));
    valid = arith::AndIOp::create(
        rewriter, location, range.valid,
        arith::AndIOp::create(rewriter, location, aboveBegin, belowEnd));
    // Sanitize before either shift, not merely before the final select.
    Value safe =
        arith::SelectOp::create(rewriter, location, valid, offset, zero);
    Value negative = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::slt, safe, zero);
    right = arith::SelectOp::create(
        rewriter, location, negative,
        arith::SubIOp::create(rewriter, location, zero, safe), zero);
    left = arith::SelectOp::create(rewriter, location, negative, zero, safe);
  }
  Value mask = llvmConstant(rewriter, location, i64,
                            inputType.getWidth() == 64
                                ? UINT64_MAX
                                : (uint64_t{1} << inputType.getWidth()) - 1);
  mask = arith::ShRUIOp::create(rewriter, location, mask, right);
  mask = arith::ShLIOp::create(rewriter, location, mask, left);
  mask = arith::SelectOp::create(rewriter, location, valid, mask, zero);
  auto extend = [&](Value input) -> Value {
    if (!input)
      return zero;
    return input.getType() == i64
               ? input
               : LLVM::ZExtOp::create(rewriter, location, i64, input)
                     .getResult();
  };
  auto load = [&](schedule::StatePlane plane) -> Value {
    return extractDirectPackedPlane(
        rewriter, location,
        loadDirectPackedPlane(rewriter, location, plane, range.rootOffset,
                              range.rootWidth, range.containerWidth),
        rootType);
  };
  auto merge = [&](Value old, Value input) -> Value {
    Value positioned =
        arith::ShRUIOp::create(rewriter, location, extend(input), right);
    positioned = arith::ShLIOp::create(rewriter, location, positioned, left);
    Value previous = extend(old);
    Value difference =
        arith::XOrIOp::create(rewriter, location, previous, positioned);
    Value selected =
        arith::AndIOp::create(rewriter, location, mask, difference);
    Value merged =
        arith::XOrIOp::create(rewriter, location, previous, selected);
    return rootType == i64
               ? merged
               : LLVM::TruncOp::create(rewriter, location, rootType, merged)
                     .getResult();
  };
  if (retain) {
    auto keep = [&](schedule::StatePlane plane, Value input) {
      storeDirectPackedPlane(rewriter, location, merge(load(plane), input),
                             plane, range.rootOffset, false,
                             range.containerWidth);
    };
    keep(schedule::StatePlane::ContributionValue, value);
    if (retainUnknown)
      keep(schedule::StatePlane::ContributionUnknown, unknown);
    keep(schedule::StatePlane::ContributionMask, allOnes());
  }
  Value oldValue = load(schedule::StatePlane::Value);
  Value newValue = merge(oldValue, value);
  Value oldUnknown = storeUnknown
                         ? load(schedule::StatePlane::Unknown)
                         : llvmConstant(rewriter, location, rootType, 0);
  Value newUnknown = storeUnknown ? merge(oldUnknown, unknown) : oldUnknown;
  storeDirectPackedPlane(rewriter, location, newValue,
                         schedule::StatePlane::Value, range.rootOffset, false,
                         range.containerWidth);
  if (storeUnknown)
    storeDirectPackedPlane(rewriter, location, newUnknown,
                           schedule::StatePlane::Unknown, range.rootOffset,
                           false, range.containerWidth);
  if (needsNotification) {
    Value rootHandle =
        llvmConstant(rewriter, location, i64,
                     talos_rt_stable_handle_encode(
                         TALOS_RT_STABLE_HANDLE_STATIC, range.staticID, 0));
    notifySignal(rewriter, location, rootHandle, range.rootWidth, oldValue,
                 oldUnknown, newValue, newUnknown,
                 DirectStaticStateRange{range.rootOffset, 0, range.staticID,
                                        range.guarded},
                 sourceOwner, nbaEquivalent);
  }
}

bool emitDirectDynamicPackedStore(
    ConversionPatternRewriter &rewriter, Location location, Value handle,
    Value value, Value unknown, const NativeStateLayout *layout,
    bool assumeClean, bool continuous, bool logicValue, bool twoState,
    schedule::SourceOwnerAttr sourceOwner, const NativeStateAccessInfo *access,
    bool nbaEquivalent) {
  auto accessUnit = access ? access->accessUnit : std::nullopt;
  auto inputType = dyn_cast<IntegerType>(value.getType());
  if (!inputType || !layout || !layout->transitionHandlesExact)
    return false;
  auto range = resolveDirectDynamicStateRange(handle, inputType.getWidth(),
                                              layout, access);
  if (!range || (range->guarded && (continuous || !assumeClean)))
    return false;
  if (!access || access->root != range->staticID || !range->wholeOrInvalid)
    accessUnit.reset();
  emitResolvedDynamicPackedStore(rewriter, location, *range, value, unknown,
                                 layout, twoState, sourceOwner, accessUnit,
                                 nbaEquivalent, continuous, logicValue);
  return true;
}

namespace {

std::optional<unsigned> constantBitMod8(Value value, unsigned depth = 0) {
  APInt constant;
  if (matchPattern(value, m_ConstantInt(&constant)))
    return static_cast<unsigned>(constant.getZExtValue() & 7);
  if (depth == 16)
    return std::nullopt;
  Operation *op = value.getDefiningOp();
  if (!op)
    return std::nullopt;
  if (isa<arith::AddIOp, LLVM::AddOp>(op)) {
    auto lhs = constantBitMod8(op->getOperand(0), depth + 1);
    auto rhs = constantBitMod8(op->getOperand(1), depth + 1);
    if (lhs && rhs)
      return (*lhs + *rhs) & 7;
    return std::nullopt;
  }
  if (isa<arith::SubIOp, LLVM::SubOp>(op)) {
    auto lhs = constantBitMod8(op->getOperand(0), depth + 1);
    auto rhs = constantBitMod8(op->getOperand(1), depth + 1);
    if (lhs && rhs)
      return (*lhs - *rhs) & 7;
    return std::nullopt;
  }
  if (isa<arith::MulIOp, LLVM::MulOp>(op)) {
    auto lhs = constantBitMod8(op->getOperand(0), depth + 1);
    auto rhs = constantBitMod8(op->getOperand(1), depth + 1);
    if ((lhs && *lhs == 0) || (rhs && *rhs == 0))
      return 0;
    if (lhs && rhs)
      return (*lhs * *rhs) & 7;
    return std::nullopt;
  }
  if (isa<arith::ShLIOp, LLVM::ShlOp>(op)) {
    APInt shift;
    if (matchPattern(op->getOperand(1), m_ConstantInt(&shift))) {
      if (shift.uge(3))
        return 0;
      if (auto lhs = constantBitMod8(op->getOperand(0), depth + 1))
        return (*lhs << shift.getZExtValue()) & 7;
    }
    return std::nullopt;
  }
  if (isa<arith::SelectOp, LLVM::SelectOp>(op)) {
    auto trueMod = constantBitMod8(op->getOperand(1), depth + 1);
    auto falseMod = constantBitMod8(op->getOperand(2), depth + 1);
    if (trueMod && falseMod && *trueMod == *falseMod)
      return *trueMod;
    return std::nullopt;
  }
  if (isa<arith::ExtUIOp, arith::ExtSIOp, arith::TruncIOp, LLVM::ZExtOp,
          LLVM::SExtOp, LLVM::TruncOp>(op)) {
    if (auto inputType = dyn_cast<IntegerType>(op->getOperand(0).getType());
        inputType && inputType.getWidth() >= 3)
      return constantBitMod8(op->getOperand(0), depth + 1);
  }
  return std::nullopt;
}

struct BulkChunk {
  uint64_t offset;
  Type type;
  unsigned bytes;
};

SmallVector<BulkChunk> buildBulkChunks(OpBuilder &builder, uint64_t startOffset,
                                       uint64_t totalBytes) {
  Type i64 = builder.getI64Type();
  SmallVector<BulkChunk> chunks;
  uint64_t emitted = 0;
  auto v8i64 = VectorType::get({8}, i64);
  auto v4i64 = VectorType::get({4}, i64);
  auto v2i64 = VectorType::get({2}, i64);
  while (totalBytes - emitted >= 64) {
    chunks.push_back({startOffset + emitted, v8i64, 64});
    emitted += 64;
  }
  if (totalBytes - emitted >= 32) {
    chunks.push_back({startOffset + emitted, v4i64, 32});
    emitted += 32;
  }
  if (totalBytes - emitted >= 16) {
    chunks.push_back({startOffset + emitted, v2i64, 16});
    emitted += 16;
  }
  if (totalBytes - emitted >= 8) {
    chunks.push_back({startOffset + emitted, i64, 8});
    emitted += 8;
  }
  if (totalBytes - emitted >= 4) {
    chunks.push_back({startOffset + emitted, builder.getI32Type(), 4});
    emitted += 4;
  }
  if (totalBytes - emitted >= 2) {
    chunks.push_back({startOffset + emitted, builder.getI16Type(), 2});
    emitted += 2;
  }
  if (totalBytes - emitted >= 1)
    chunks.push_back({startOffset + emitted, builder.getI8Type(), 1});
  return chunks;
}

void annotateDynamicBulkAccess(Operation *operation, schedule::StatePlane plane,
                               uint64_t rootOffset, uint64_t rootWidth,
                               bool isStore) {
  if (!schedule::isCanonicalStatePlane(plane) ||
      rootOffset > UINT64_MAX - rootWidth ||
      rootOffset + rootWidth > UINT64_MAX - 7)
    return;
  uint64_t begin = rootOffset / 8;
  uint64_t end = (rootOffset + rootWidth + 7) / 8;
  setNativeAccessWindow(operation,
                        DenseI64ArrayAttr::get(operation->getContext(),
                                               {int64_t(begin), int64_t(end)}));
  if (isStore && plane == schedule::StatePlane::Unknown)
    setNativeAccessWrittenBits(
        operation,
        DenseI64ArrayAttr::get(operation->getContext(),
                               {int64_t(rootOffset), int64_t(rootWidth)}));
}

Value createAllOnesValue(OpBuilder &builder, Location location, Type type) {
  if (auto vector = dyn_cast<VectorType>(type)) {
    unsigned elemWidth = vector.getElementTypeBitWidth();
    return LLVM::ConstantOp::create(
        builder, location, vector,
        DenseIntElementsAttr::get(vector, APInt::getAllOnes(elemWidth)));
  }
  auto intType = cast<IntegerType>(type);
  return arith::ConstantOp::create(
      builder, location, intType,
      builder.getIntegerAttr(intType, APInt::getAllOnes(intType.getWidth())));
}

Value loadBulkSourceChunk(OpBuilder &builder, Location location, Type type,
                          Value buffer, Value dynamicBytes,
                          uint64_t staticBytes, bool mask) {
  if (mask)
    return createAllOnesValue(builder, location, type);
  if (!buffer)
    return LLVM::ZeroOp::create(builder, location, type);
  return createLoadAt(builder, location, type, buffer, dynamicBytes,
                      staticBytes, 1);
}

Value loadBulkTail64(OpBuilder &builder, Location location, Value buffer,
                     uint64_t startByte, unsigned remBits) {
  Type i64 = builder.getI64Type();
  if (!buffer || remBits == 0)
    return llvmConstant(builder, location, i64, 0);
  unsigned remBytes = llvm::divideCeil(remBits, 8u);
  Value result;
  unsigned loaded = 0;
  for (unsigned chunk : {4u, 2u, 1u}) {
    if (remBytes - loaded < chunk)
      continue;
    Type chunkType = builder.getIntegerType(chunk * 8);
    Value part = createLoadAt(builder, location, chunkType, buffer, Value{},
                              startByte + loaded, 1);
    Value extended = LLVM::ZExtOp::create(builder, location, i64, part);
    if (loaded != 0) {
      Value shift = llvmConstant(builder, location, i64, loaded * 8);
      extended = arith::ShLIOp::create(builder, location, extended, shift);
    }
    result = result ? arith::OrIOp::create(builder, location, result, extended)
                          .getResult()
                    : extended;
    loaded += chunk;
  }
  if (!result)
    return llvmConstant(builder, location, i64, 0);
  if (remBits < 64) {
    Value mask =
        llvmConstant(builder, location, i64, (uint64_t{1} << remBits) - 1);
    result = arith::AndIOp::create(builder, location, result, mask);
  }
  return result;
}

Value loadTransitionContext(OpBuilder &builder, Location location) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Value address = LLVM::AddressOfOp::create(builder, location, pointer,
                                            "__talos_current_context");
  return LLVM::LoadOp::create(builder, location, pointer, address, 8);
}

void emitBulkTransitionChunk(OpBuilder &builder, Location location,
                             Value context, Value localBitOffset,
                             uint64_t extraBitOffset, unsigned chunkBits,
                             Value oldVal, Value oldUnk, Value newVal,
                             Value newUnk, uint32_t staticID,
                             schedule::SourceOwnerAttr sourceOwner,
                             bool nbaEquivalent) {
  Value offset = localBitOffset;
  if (extraBitOffset != 0) {
    Value delta =
        llvmConstant(builder, location, builder.getI64Type(), extraBitOffset);
    offset = arith::AddIOp::create(builder, location, localBitOffset, delta);
  }
  auto transition = schedule::NativeTransitionOp::create(
      builder, location, context, offset, oldVal, oldUnk, newVal, newUnk,
      builder.getI64IntegerAttr(staticID), builder.getI64IntegerAttr(chunkBits),
      sourceOwner);
  if (nbaEquivalent)
    ::talos::schedule::set<::talos::schedule::Field::EvalNbaEquivalentStore>(
        transition, builder.getUnitAttr());
}

void emitBulkTransitionsFromBuffers(
    ConversionPatternRewriter &rewriter, Location location,
    Value localBitOffset, unsigned width, Value oldValBuf, Value oldUnkBuf,
    Value newValBuf, Value newUnkBuf, bool fourState, uint32_t staticID,
    schedule::SourceOwnerAttr sourceOwner, bool nbaEquivalent) {
  Type i64 = rewriter.getI64Type();
  Value context = loadTransitionContext(rewriter, location);
  Value zero64 = llvmConstant(rewriter, location, i64, 0);
  uint64_t fullWords = width / 64;
  unsigned remBits = width % 64;
  constexpr uint64_t kMaxUnrolledWords = 64;
  if (fullWords <= kMaxUnrolledWords) {
    for (uint64_t word = 0; word != fullWords; ++word) {
      uint64_t byteOff = word * 8;
      Value oldV =
          createLoadAt(rewriter, location, i64, oldValBuf, Value{}, byteOff, 1);
      Value newV = loadBulkSourceChunk(rewriter, location, i64, newValBuf,
                                       Value{}, byteOff, /*mask=*/false);
      Value oldU = fourState ? createLoadAt(rewriter, location, i64, oldUnkBuf,
                                            Value{}, byteOff, 1)
                             : zero64;
      Value newU = fourState ? loadBulkSourceChunk(rewriter, location, i64,
                                                   newUnkBuf, Value{}, byteOff,
                                                   /*mask=*/false)
                             : zero64;
      emitBulkTransitionChunk(rewriter, location, context, localBitOffset,
                              word * 64, 64, oldV, oldU, newV, newU, staticID,
                              sourceOwner, nbaEquivalent);
    }
  } else {
    uint64_t loopBytes = fullWords * 8;
    Value step = llvmConstant(rewriter, location, i64, 8);
    Value limit = llvmConstant(rewriter, location, i64, loopBytes);
    Value three = llvmConstant(rewriter, location, i64, 3);
    Block *head = rewriter.getInsertionBlock();
    Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
    Block *loop = rewriter.createBlock(after, {i64}, {location});
    rewriter.setInsertionPointToEnd(head);
    cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64});
    rewriter.setInsertionPointToStart(loop);
    Value byteOff = loop->getArgument(0);
    Value oldV =
        createLoadAt(rewriter, location, i64, oldValBuf, byteOff, 0, 1);
    Value newV = loadBulkSourceChunk(rewriter, location, i64, newValBuf,
                                     byteOff, 0, /*mask=*/false);
    Value oldU = fourState ? createLoadAt(rewriter, location, i64, oldUnkBuf,
                                          byteOff, 0, 1)
                           : zero64;
    Value newU = fourState ? loadBulkSourceChunk(rewriter, location, i64,
                                                 newUnkBuf, byteOff, 0,
                                                 /*mask=*/false)
                           : zero64;
    Value bitDelta = arith::ShLIOp::create(rewriter, location, byteOff, three);
    Value bitPos =
        arith::AddIOp::create(rewriter, location, localBitOffset, bitDelta);
    emitBulkTransitionChunk(rewriter, location, context, bitPos, 0, 64, oldV,
                            oldU, newV, newU, staticID, sourceOwner,
                            nbaEquivalent);
    Value next = arith::AddIOp::create(rewriter, location, byteOff, step);
    Value more = arith::CmpIOp::create(rewriter, location,
                                       arith::CmpIPredicate::ult, next, limit);
    cf::CondBranchOp::create(rewriter, location, more, loop, ValueRange{next},
                             after, ValueRange{});
    rewriter.setInsertionPointToStart(after);
  }
  if (remBits != 0) {
    uint64_t tailByte = fullWords * 8;
    Value oldV =
        loadBulkTail64(rewriter, location, oldValBuf, tailByte, remBits);
    Value newV =
        loadBulkTail64(rewriter, location, newValBuf, tailByte, remBits);
    Value oldU = fourState ? loadBulkTail64(rewriter, location, oldUnkBuf,
                                            tailByte, remBits)
                           : zero64;
    Value newU = fourState ? loadBulkTail64(rewriter, location, newUnkBuf,
                                            tailByte, remBits)
                           : zero64;
    emitBulkTransitionChunk(rewriter, location, context, localBitOffset,
                            fullWords * 64, remBits, oldV, oldU, newV, newU,
                            staticID, sourceOwner, nbaEquivalent);
  }
}

void emitAlignedDynamicBulkStore(
    ConversionPatternRewriter &rewriter, Location location,
    const DirectDynamicStateRange &range, Value localBitOffset, Value byte,
    unsigned width, Value valueBuffer, Value unknownBuffer, bool fourState,
    bool retain, bool retainUnknown, bool needsNotification,
    schedule::SourceOwnerAttr sourceOwner, bool nbaEquivalent) {
  Type i8 = rewriter.getI8Type();
  Type i32 = rewriter.getI32Type();
  Type i64 = rewriter.getI64Type();
  uint64_t fullBytes = width / 8;
  unsigned tailBits = width % 8;
  constexpr uint64_t kMaxStraightLineBytes = 512;
  constexpr uint64_t kLoopBlockBytes = 256;

  auto stateLoad = [&](Type type, schedule::StatePlane plane, Value dynByte,
                       uint64_t staticByte) -> Value {
    auto load = schedule::NativeStateLoadOp::create(
        rewriter, location, type, plane, dynByte, staticByte, 1);
    annotateDynamicBulkAccess(load, plane, range.rootOffset, range.rootWidth,
                              /*isStore=*/false);
    return load.getResult();
  };
  auto stateStore = [&](Value val, schedule::StatePlane plane, Value dynByte,
                        uint64_t staticByte) {
    auto store = schedule::NativeStateStoreOp::create(
        rewriter, location, val, plane, dynByte, staticByte, 1);
    annotateDynamicBulkAccess(store, plane, range.rootOffset, range.rootWidth,
                              /*isStore=*/true);
  };
  auto storeTailBits = [&](schedule::StatePlane plane, Value newTailByte,
                           Value cachedOldTail) {
    Value oldTail =
        cachedOldTail ? cachedOldTail : stateLoad(i8, plane, byte, fullBytes);
    Value mask = llvmConstant(rewriter, location, i8, (1u << tailBits) - 1);
    Value diff =
        arith::XOrIOp::create(rewriter, location, oldTail, newTailByte);
    Value masked = arith::AndIOp::create(rewriter, location, diff, mask);
    Value merged = arith::XOrIOp::create(rewriter, location, oldTail, masked);
    stateStore(merged, plane, byte, fullBytes);
  };

  if (fullBytes <= kMaxStraightLineBytes) {
    SmallVector<BulkChunk> chunks = buildBulkChunks(rewriter, 0, fullBytes);
    SmallVector<Value> oldValChunks, oldUnkChunks, newValChunks, newUnkChunks;
    Value oldValTail, oldUnkTail, newValTail, newUnkTail;

    if (needsNotification) {
      for (const BulkChunk &chunk : chunks)
        oldValChunks.push_back(stateLoad(
            chunk.type, schedule::StatePlane::Value, byte, chunk.offset));
      if (tailBits != 0)
        oldValTail =
            stateLoad(i8, schedule::StatePlane::Value, byte, fullBytes);
      if (fourState) {
        for (const BulkChunk &chunk : chunks)
          oldUnkChunks.push_back(stateLoad(
              chunk.type, schedule::StatePlane::Unknown, byte, chunk.offset));
        if (tailBits != 0)
          oldUnkTail =
              stateLoad(i8, schedule::StatePlane::Unknown, byte, fullBytes);
      }
    }

    // Load all source chunks before storing any: the input may borrow a state
    // plane window.
    for (const BulkChunk &chunk : chunks)
      newValChunks.push_back(loadBulkSourceChunk(
          rewriter, location, chunk.type, valueBuffer, Value{}, chunk.offset,
          /*mask=*/false));
    if (tailBits != 0)
      newValTail = loadBulkSourceChunk(rewriter, location, i8, valueBuffer,
                                       Value{}, fullBytes, /*mask=*/false);
    if (fourState) {
      for (const BulkChunk &chunk : chunks)
        newUnkChunks.push_back(
            loadBulkSourceChunk(rewriter, location, chunk.type, unknownBuffer,
                                Value{}, chunk.offset, /*mask=*/false));
      if (tailBits != 0)
        newUnkTail = loadBulkSourceChunk(rewriter, location, i8, unknownBuffer,
                                         Value{}, fullBytes, /*mask=*/false);
    }

    auto emitChunks = [&](schedule::StatePlane plane, ArrayRef<Value> values,
                          Value tailVal, Value cachedOldTail) {
      for (auto [chunk, value] : llvm::zip_equal(chunks, values))
        stateStore(value, plane, byte, chunk.offset);
      if (tailBits != 0)
        storeTailBits(plane, tailVal, cachedOldTail);
    };

    if (retain) {
      emitChunks(schedule::StatePlane::ContributionValue, newValChunks,
                 newValTail, Value{});
      if (retainUnknown)
        emitChunks(schedule::StatePlane::ContributionUnknown, newUnkChunks,
                   newUnkTail, Value{});
      SmallVector<Value> maskChunks;
      for (const BulkChunk &chunk : chunks)
        maskChunks.push_back(
            createAllOnesValue(rewriter, location, chunk.type));
      Value maskTail =
          tailBits ? llvmConstant(rewriter, location, i8, 255) : Value{};
      emitChunks(schedule::StatePlane::ContributionMask, maskChunks, maskTail,
                 Value{});
    }
    emitChunks(schedule::StatePlane::Value, newValChunks, newValTail,
               oldValTail);
    if (fourState)
      emitChunks(schedule::StatePlane::Unknown, newUnkChunks, newUnkTail,
                 oldUnkTail);

    if (needsNotification) {
      Value context = loadTransitionContext(rewriter, location);
      Value zero64 = llvmConstant(rewriter, location, i64, 0);
      auto extractWords = [&](ArrayRef<Value> values,
                              Value tailVal) -> SmallVector<Value> {
        SmallVector<Value> words;
        Value partial;
        unsigned partialBytes = 0;
        for (auto [chunk, value] : llvm::zip_equal(chunks, values)) {
          if (auto vector = dyn_cast<VectorType>(chunk.type)) {
            for (int64_t lane = 0; lane != vector.getNumElements(); ++lane) {
              Value idx = llvmConstant(rewriter, location, i32, lane);
              words.push_back(
                  LLVM::ExtractElementOp::create(rewriter, location, value, idx)
                      .getResult());
            }
          } else if (chunk.bytes == 8) {
            words.push_back(value);
          } else {
            Value extended =
                LLVM::ZExtOp::create(rewriter, location, i64, value);
            if (partialBytes != 0) {
              Value shift =
                  llvmConstant(rewriter, location, i64, partialBytes * 8);
              extended =
                  arith::ShLIOp::create(rewriter, location, extended, shift);
            }
            partial = partial ? arith::OrIOp::create(rewriter, location,
                                                     partial, extended)
                                    .getResult()
                              : extended;
            partialBytes += chunk.bytes;
          }
        }
        if (tailBits != 0) {
          Value mask =
              llvmConstant(rewriter, location, i8, (1u << tailBits) - 1);
          Value maskedTail =
              arith::AndIOp::create(rewriter, location, tailVal, mask);
          Value extended =
              LLVM::ZExtOp::create(rewriter, location, i64, maskedTail);
          if (partialBytes != 0) {
            Value shift =
                llvmConstant(rewriter, location, i64, partialBytes * 8);
            extended =
                arith::ShLIOp::create(rewriter, location, extended, shift);
          }
          partial = partial ? arith::OrIOp::create(rewriter, location, partial,
                                                   extended)
                                  .getResult()
                            : extended;
        }
        if (partial)
          words.push_back(partial);
        return words;
      };
      SmallVector<Value> oldValWords = extractWords(oldValChunks, oldValTail);
      SmallVector<Value> newValWords = extractWords(newValChunks, newValTail);
      SmallVector<Value> oldUnkWords, newUnkWords;
      if (fourState) {
        oldUnkWords = extractWords(oldUnkChunks, oldUnkTail);
        newUnkWords = extractWords(newUnkChunks, newUnkTail);
      }
      for (size_t index = 0; index != oldValWords.size(); ++index) {
        uint64_t lowBit = index * 64;
        unsigned chunkBits =
            static_cast<unsigned>(std::min<uint64_t>(64, width - lowBit));
        emitBulkTransitionChunk(
            rewriter, location, context, localBitOffset, lowBit, chunkBits,
            oldValWords[index], fourState ? oldUnkWords[index] : zero64,
            newValWords[index], fourState ? newUnkWords[index] : zero64,
            range.staticID, sourceOwner, nbaEquivalent);
      }
    }
    return;
  }

  // Wide aligned bulk store: 256-byte/iteration loop of 4 x vector<8xi64>
  // stores so IR size stays O(1), followed by straight-line remainder.
  uint64_t totalBytes = llvm::divideCeil<uint64_t>(width, 8u);
  uint64_t loopBytes = (fullBytes / kLoopBlockBytes) * kLoopBlockBytes;
  SmallVector<BulkChunk> remChunks =
      buildBulkChunks(rewriter, loopBytes, fullBytes - loopBytes);
  auto v8i64 = VectorType::get({8}, i64);
  Value zero64 = llvmConstant(rewriter, location, i64, 0);
  Value step64 = llvmConstant(rewriter, location, i64, kLoopBlockBytes);
  Value limit64 = llvmConstant(rewriter, location, i64, loopBytes);

  auto snapshotPlane = [&](schedule::StatePlane plane) -> Value {
    Value buffer = entryAlloca(rewriter, location, i8, totalBytes, 8);
    Block *head = rewriter.getInsertionBlock();
    Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
    Block *loop = rewriter.createBlock(after, {i64}, {location});
    rewriter.setInsertionPointToEnd(head);
    cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64});
    rewriter.setInsertionPointToStart(loop);
    Value off = loop->getArgument(0);
    Value dstOff = arith::AddIOp::create(rewriter, location, byte, off);
    for (uint64_t delta = 0; delta != kLoopBlockBytes; delta += 64) {
      Value vec = stateLoad(v8i64, plane, dstOff, delta);
      createStoreAt(rewriter, location, vec, buffer, off, delta, 8);
    }
    Value next = arith::AddIOp::create(rewriter, location, off, step64);
    Value more = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::ult, next, limit64);
    cf::CondBranchOp::create(rewriter, location, more, loop, ValueRange{next},
                             after, ValueRange{});
    rewriter.setInsertionPointToStart(after);
    for (const BulkChunk &chunk : remChunks) {
      Value part = stateLoad(chunk.type, plane, byte, chunk.offset);
      createStoreAt(rewriter, location, part, buffer, Value{}, chunk.offset, 1);
    }
    if (tailBits != 0) {
      Value tail = stateLoad(i8, plane, byte, fullBytes);
      createStoreAt(rewriter, location, tail, buffer, Value{}, fullBytes, 1);
    }
    return buffer;
  };

  Value oldValBuf, oldUnkBuf;
  if (needsNotification) {
    oldValBuf = snapshotPlane(schedule::StatePlane::Value);
    if (fourState)
      oldUnkBuf = snapshotPlane(schedule::StatePlane::Unknown);
  }

  auto writePlaneLoop = [&](schedule::StatePlane plane, Value srcBuf,
                            bool mask) {
    Block *head = rewriter.getInsertionBlock();
    Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
    Block *loop = rewriter.createBlock(after, {i64}, {location});
    rewriter.setInsertionPointToEnd(head);
    cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64});
    rewriter.setInsertionPointToStart(loop);
    Value off = loop->getArgument(0);
    Value dstOff = arith::AddIOp::create(rewriter, location, byte, off);
    for (uint64_t delta = 0; delta != kLoopBlockBytes; delta += 64) {
      Value vec = loadBulkSourceChunk(rewriter, location, v8i64, srcBuf, off,
                                      delta, mask);
      stateStore(vec, plane, dstOff, delta);
    }
    Value next = arith::AddIOp::create(rewriter, location, off, step64);
    Value more = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::ult, next, limit64);
    cf::CondBranchOp::create(rewriter, location, more, loop, ValueRange{next},
                             after, ValueRange{});
    rewriter.setInsertionPointToStart(after);
    for (const BulkChunk &chunk : remChunks) {
      Value part = loadBulkSourceChunk(rewriter, location, chunk.type, srcBuf,
                                       Value{}, chunk.offset, mask);
      stateStore(part, plane, byte, chunk.offset);
    }
    if (tailBits != 0) {
      Value newTail = loadBulkSourceChunk(rewriter, location, i8, srcBuf,
                                          Value{}, fullBytes, mask);
      storeTailBits(plane, newTail, Value{});
    }
  };

  if (retain) {
    writePlaneLoop(schedule::StatePlane::ContributionValue, valueBuffer, false);
    if (retainUnknown)
      writePlaneLoop(schedule::StatePlane::ContributionUnknown, unknownBuffer,
                     false);
    writePlaneLoop(schedule::StatePlane::ContributionMask, Value{}, true);
  }
  writePlaneLoop(schedule::StatePlane::Value, valueBuffer, false);
  if (fourState)
    writePlaneLoop(schedule::StatePlane::Unknown, unknownBuffer, false);

  if (needsNotification)
    emitBulkTransitionsFromBuffers(rewriter, location, localBitOffset, width,
                                   oldValBuf, oldUnkBuf, valueBuffer,
                                   unknownBuffer, fourState, range.staticID,
                                   sourceOwner, nbaEquivalent);
}

void emitUnalignedDynamicBulkStore(
    ConversionPatternRewriter &rewriter, Location location,
    const DirectDynamicStateRange &range, Value localBitOffset, Value byte,
    Value bit, std::optional<unsigned> staticBit, unsigned width,
    Value valueBuffer, Value unknownBuffer, bool fourState, bool retain,
    bool retainUnknown, bool needsNotification,
    schedule::SourceOwnerAttr sourceOwner, bool nbaEquivalent) {
  // Caller guarantees 1 <= bit <= 7, so 8 - bit and 64 - bit are in [1, 7]
  // and [57, 63] respectively (no shift-by-width UB).
  Type i8 = rewriter.getI8Type();
  Type i16 = rewriter.getI16Type();
  Type i64 = rewriter.getI64Type();
  Value zero64 = llvmConstant(rewriter, location, i64, 0);
  Value bit8 = LLVM::TruncOp::create(rewriter, location, i8, bit);
  Value bit16 = LLVM::TruncOp::create(rewriter, location, i16, bit);
  Value invBit8 = arith::SubIOp::create(
      rewriter, location, llvmConstant(rewriter, location, i8, 8), bit8);
  Value invBit64 = arith::SubIOp::create(
      rewriter, location, llvmConstant(rewriter, location, i64, 64), bit);
  uint64_t totalBytes = llvm::divideCeil<uint64_t>(width, 8u);
  uint64_t fullWords = width / 64;
  unsigned remBits = width % 64;
  unsigned remBytes = remBits / 8;
  unsigned remSubBits = remBits % 8;
  uint64_t lastOffset = fullWords * 8 + remBytes;
  constexpr uint64_t kMaxUnrolledWords = 64;

  auto stateLoad = [&](Type type, schedule::StatePlane plane, Value dynByte,
                       uint64_t staticByte) -> Value {
    auto load = schedule::NativeStateLoadOp::create(
        rewriter, location, type, plane, dynByte, staticByte, 1);
    annotateDynamicBulkAccess(load, plane, range.rootOffset, range.rootWidth,
                              /*isStore=*/false);
    return load.getResult();
  };
  auto stateStore = [&](Value val, schedule::StatePlane plane, Value dynByte,
                        uint64_t staticByte) {
    auto store = schedule::NativeStateStoreOp::create(
        rewriter, location, val, plane, dynByte, staticByte, 1);
    annotateDynamicBulkAccess(store, plane, range.rootOffset, range.rootWidth,
                              /*isStore=*/true);
  };

  auto snapshotUnaligned = [&](schedule::StatePlane plane) -> Value {
    Value buffer = entryAlloca(rewriter, location, i8, totalBytes, 8);
    auto extractWord = [&](Value dynDst, uint64_t staticDst, Value dynBuf,
                           uint64_t staticBuf) {
      Value lo = stateLoad(i64, plane, dynDst, staticDst);
      Value hi = stateLoad(i8, plane, dynDst, staticDst + 8);
      Value shiftedLo = arith::ShRUIOp::create(rewriter, location, lo, bit);
      Value extHi = LLVM::ZExtOp::create(rewriter, location, i64, hi);
      Value shiftedHi =
          arith::ShLIOp::create(rewriter, location, extHi, invBit64);
      Value word =
          arith::OrIOp::create(rewriter, location, shiftedLo, shiftedHi);
      createStoreAt(rewriter, location, word, buffer, dynBuf, staticBuf, 8);
    };
    if (fullWords <= kMaxUnrolledWords) {
      for (uint64_t w = 0; w != fullWords; ++w)
        extractWord(byte, w * 8, Value{}, w * 8);
    } else {
      Value step = llvmConstant(rewriter, location, i64, 8);
      Value limit = llvmConstant(rewriter, location, i64, fullWords * 8);
      Block *head = rewriter.getInsertionBlock();
      Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Block *loop = rewriter.createBlock(after, {i64}, {location});
      rewriter.setInsertionPointToEnd(head);
      cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64});
      rewriter.setInsertionPointToStart(loop);
      Value off = loop->getArgument(0);
      Value dstOff = arith::AddIOp::create(rewriter, location, byte, off);
      extractWord(dstOff, 0, off, 0);
      Value next = arith::AddIOp::create(rewriter, location, off, step);
      Value more = arith::CmpIOp::create(
          rewriter, location, arith::CmpIPredicate::ult, next, limit);
      cf::CondBranchOp::create(rewriter, location, more, loop, ValueRange{next},
                               after, ValueRange{});
      rewriter.setInsertionPointToStart(after);
    }
    for (unsigned b = 0; b != remBytes; ++b) {
      uint64_t off = fullWords * 8 + b;
      Value b0 = stateLoad(i8, plane, byte, off);
      Value b1 = stateLoad(i8, plane, byte, off + 1);
      Value lo = arith::ShRUIOp::create(rewriter, location, b0, bit8);
      Value hi = arith::ShLIOp::create(rewriter, location, b1, invBit8);
      Value val = arith::OrIOp::create(rewriter, location, lo, hi);
      createStoreAt(rewriter, location, val, buffer, Value{}, off, 1);
    }
    if (remSubBits != 0) {
      Value b0 = stateLoad(i8, plane, byte, lastOffset);
      Value lo = arith::ShRUIOp::create(rewriter, location, b0, bit8);
      Value val = lo;
      auto mergeHigh = [&]() -> Value {
        Value b1 = stateLoad(i8, plane, byte, lastOffset + 1);
        Value hi = arith::ShLIOp::create(rewriter, location, b1, invBit8);
        return arith::OrIOp::create(rewriter, location, lo, hi);
      };
      if (staticBit) {
        if (*staticBit + remSubBits > 8)
          val = mergeHigh();
      } else {
        Value endBit = arith::AddIOp::create(
            rewriter, location, bit,
            llvmConstant(rewriter, location, i64, remSubBits));
        Value crosses = arith::CmpIOp::create(
            rewriter, location, arith::CmpIPredicate::ugt, endBit,
            llvmConstant(rewriter, location, i64, 8));
        Block *head = rewriter.getInsertionBlock();
        Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
        Value joined = join->addArgument(i8, location);
        Block *twoBytes =
            rewriter.createBlock(head->getParent(), join->getIterator());
        rewriter.setInsertionPointToEnd(head);
        cf::CondBranchOp::create(rewriter, location, crosses, twoBytes,
                                 ValueRange{}, join, ValueRange{lo});
        rewriter.setInsertionPointToStart(twoBytes);
        Value combined = mergeHigh();
        cf::BranchOp::create(rewriter, location, join, ValueRange{combined});
        rewriter.setInsertionPointToStart(join);
        val = joined;
      }
      Value mask = llvmConstant(rewriter, location, i8, (1u << remSubBits) - 1);
      val = arith::AndIOp::create(rewriter, location, val, mask);
      createStoreAt(rewriter, location, val, buffer, Value{}, lastOffset, 1);
    }
    return buffer;
  };

  Value oldValBuf, oldUnkBuf;
  if (needsNotification) {
    oldValBuf = snapshotUnaligned(schedule::StatePlane::Value);
    if (fourState)
      oldUnkBuf = snapshotUnaligned(schedule::StatePlane::Unknown);
  }

  auto writePlaneUnaligned = [&](schedule::StatePlane plane, Value srcBuf,
                                 bool mask) {
    Value oldHead = stateLoad(i8, plane, byte, 0);
    Value one8 = llvmConstant(rewriter, location, i8, 1);
    Value headShifted = arith::ShLIOp::create(rewriter, location, one8, bit8);
    Value headMask =
        arith::SubIOp::create(rewriter, location, headShifted, one8);
    Value preserved =
        arith::AndIOp::create(rewriter, location, oldHead, headMask);
    Value carry = LLVM::ZExtOp::create(rewriter, location, i64, preserved);

    if (fullWords <= kMaxUnrolledWords) {
      for (uint64_t w = 0; w != fullWords; ++w) {
        Value srcWord = loadBulkSourceChunk(rewriter, location, i64, srcBuf,
                                            Value{}, w * 8, mask);
        Value shifted = arith::ShLIOp::create(rewriter, location, srcWord, bit);
        Value outWord =
            arith::OrIOp::create(rewriter, location, carry, shifted);
        stateStore(outWord, plane, byte, w * 8);
        carry = arith::ShRUIOp::create(rewriter, location, srcWord, invBit64);
      }
    } else {
      Value step = llvmConstant(rewriter, location, i64, 8);
      Value limit = llvmConstant(rewriter, location, i64, fullWords * 8);
      Block *head = rewriter.getInsertionBlock();
      Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Value outCarry = after->addArgument(i64, location);
      Block *loop =
          rewriter.createBlock(after, {i64, i64}, {location, location});
      rewriter.setInsertionPointToEnd(head);
      cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64, carry});
      rewriter.setInsertionPointToStart(loop);
      Value off = loop->getArgument(0);
      Value curCarry = loop->getArgument(1);
      Value dstOff = arith::AddIOp::create(rewriter, location, byte, off);
      Value srcWord =
          loadBulkSourceChunk(rewriter, location, i64, srcBuf, off, 0, mask);
      Value shifted = arith::ShLIOp::create(rewriter, location, srcWord, bit);
      Value outWord =
          arith::OrIOp::create(rewriter, location, curCarry, shifted);
      stateStore(outWord, plane, dstOff, 0);
      Value nextCarry =
          arith::ShRUIOp::create(rewriter, location, srcWord, invBit64);
      Value nextOff = arith::AddIOp::create(rewriter, location, off, step);
      Value more = arith::CmpIOp::create(
          rewriter, location, arith::CmpIPredicate::ult, nextOff, limit);
      cf::CondBranchOp::create(rewriter, location, more, loop,
                               ValueRange{nextOff, nextCarry}, after,
                               ValueRange{nextCarry});
      rewriter.setInsertionPointToStart(after);
      carry = outCarry;
    }

    for (unsigned b = 0; b != remBytes; ++b) {
      uint64_t off = fullWords * 8 + b;
      Value srcByte = loadBulkSourceChunk(rewriter, location, i8, srcBuf,
                                          Value{}, off, mask);
      Value carry8 = LLVM::TruncOp::create(rewriter, location, i8, carry);
      Value shifted = arith::ShLIOp::create(rewriter, location, srcByte, bit8);
      Value outByte = arith::OrIOp::create(rewriter, location, carry8, shifted);
      stateStore(outByte, plane, byte, off);
      Value nextCarry8 =
          arith::ShRUIOp::create(rewriter, location, srcByte, invBit8);
      carry = LLVM::ZExtOp::create(rewriter, location, i64, nextCarry8);
    }

    Value combined = LLVM::TruncOp::create(rewriter, location, i16, carry);
    if (remSubBits != 0) {
      Value srcTail = loadBulkSourceChunk(rewriter, location, i8, srcBuf,
                                          Value{}, lastOffset, mask);
      Value subMask =
          llvmConstant(rewriter, location, i8, (1u << remSubBits) - 1);
      Value maskedSub =
          arith::AndIOp::create(rewriter, location, srcTail, subMask);
      Value sub16 = LLVM::ZExtOp::create(rewriter, location, i16, maskedSub);
      Value shiftedSub =
          arith::ShLIOp::create(rewriter, location, sub16, bit16);
      combined = arith::OrIOp::create(rewriter, location, combined, shiftedSub);
    }
    Value totalTail =
        remSubBits == 0 ? bit
                        : arith::AddIOp::create(
                              rewriter, location, bit,
                              llvmConstant(rewriter, location, i64, remSubBits))
                              .getResult();
    auto storeOneTailByte = [&] {
      Value val8 = LLVM::TruncOp::create(rewriter, location, i8, combined);
      Value one16 = llvmConstant(rewriter, location, i16, 1);
      Value total16 = LLVM::TruncOp::create(rewriter, location, i16, totalTail);
      Value shiftedMask =
          arith::ShLIOp::create(rewriter, location, one16, total16);
      Value mask16 =
          arith::SubIOp::create(rewriter, location, shiftedMask, one16);
      Value mask8 = LLVM::TruncOp::create(rewriter, location, i8, mask16);
      Value old = stateLoad(i8, plane, byte, lastOffset);
      Value diff = arith::XOrIOp::create(rewriter, location, old, val8);
      Value masked = arith::AndIOp::create(rewriter, location, diff, mask8);
      Value merged = arith::XOrIOp::create(rewriter, location, old, masked);
      stateStore(merged, plane, byte, lastOffset);
    };
    auto storeTwoTailBytes = [&] {
      Value low8 = LLVM::TruncOp::create(rewriter, location, i8, combined);
      stateStore(low8, plane, byte, lastOffset);
      Value eight16 = llvmConstant(rewriter, location, i16, 8);
      Value high16 =
          arith::ShRUIOp::create(rewriter, location, combined, eight16);
      Value high8 = LLVM::TruncOp::create(rewriter, location, i8, high16);
      Value rem2 =
          arith::SubIOp::create(rewriter, location, totalTail,
                                llvmConstant(rewriter, location, i64, 8));
      Value rem2_8 = LLVM::TruncOp::create(rewriter, location, i8, rem2);
      Value shiftedMask =
          arith::ShLIOp::create(rewriter, location, one8, rem2_8);
      Value mask8 =
          arith::SubIOp::create(rewriter, location, shiftedMask, one8);
      Value old2 = stateLoad(i8, plane, byte, lastOffset + 1);
      Value diff = arith::XOrIOp::create(rewriter, location, old2, high8);
      Value masked = arith::AndIOp::create(rewriter, location, diff, mask8);
      Value merged = arith::XOrIOp::create(rewriter, location, old2, masked);
      stateStore(merged, plane, byte, lastOffset + 1);
    };
    if (remSubBits == 0) {
      storeOneTailByte();
    } else if (staticBit) {
      if (*staticBit + remSubBits <= 8)
        storeOneTailByte();
      else
        storeTwoTailBytes();
    } else {
      Value crosses = arith::CmpIOp::create(
          rewriter, location, arith::CmpIPredicate::ugt, totalTail,
          llvmConstant(rewriter, location, i64, 8));
      Block *head = rewriter.getInsertionBlock();
      Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
      Block *two = rewriter.createBlock(head->getParent(), join->getIterator());
      Block *one = rewriter.createBlock(head->getParent(), join->getIterator());
      rewriter.setInsertionPointToEnd(head);
      cf::CondBranchOp::create(rewriter, location, crosses, two, one);
      rewriter.setInsertionPointToStart(two);
      storeTwoTailBytes();
      cf::BranchOp::create(rewriter, location, join);
      rewriter.setInsertionPointToStart(one);
      storeOneTailByte();
      cf::BranchOp::create(rewriter, location, join);
      rewriter.setInsertionPointToStart(join);
    }
  };

  if (retain) {
    writePlaneUnaligned(schedule::StatePlane::ContributionValue, valueBuffer,
                        false);
    if (retainUnknown)
      writePlaneUnaligned(schedule::StatePlane::ContributionUnknown,
                          unknownBuffer, false);
    writePlaneUnaligned(schedule::StatePlane::ContributionMask, Value{}, true);
  }
  writePlaneUnaligned(schedule::StatePlane::Value, valueBuffer, false);
  if (fourState)
    writePlaneUnaligned(schedule::StatePlane::Unknown, unknownBuffer, false);

  if (needsNotification)
    emitBulkTransitionsFromBuffers(rewriter, location, localBitOffset, width,
                                   oldValBuf, oldUnkBuf, valueBuffer,
                                   unknownBuffer, fourState, range.staticID,
                                   sourceOwner, nbaEquivalent);
}

void emitFullWidthDynamicBulkStore(
    ConversionPatternRewriter &rewriter, Location location,
    const DirectDynamicStateRange &range, Value localBitOffset, unsigned width,
    Value valueBuffer, Value unknownBuffer, bool fourState, bool retain,
    bool retainUnknown, bool needsNotification,
    schedule::SourceOwnerAttr sourceOwner, bool nbaEquivalent) {
  Type i64 = rewriter.getI64Type();
  Value rootOff = llvmConstant(rewriter, location, i64, range.rootOffset);
  Value absolute =
      arith::AddIOp::create(rewriter, location, localBitOffset, rootOff);
  Value byte = arith::ShRUIOp::create(rewriter, location, absolute,
                                      llvmConstant(rewriter, location, i64, 3));
  std::optional<unsigned> staticMod = constantBitMod8(absolute);
  if (staticMod && *staticMod == 0) {
    emitAlignedDynamicBulkStore(rewriter, location, range, localBitOffset, byte,
                                width, valueBuffer, unknownBuffer, fourState,
                                retain, retainUnknown, needsNotification,
                                sourceOwner, nbaEquivalent);
    return;
  }
  if (staticMod) {
    Value bitConst = llvmConstant(rewriter, location, i64, *staticMod);
    emitUnalignedDynamicBulkStore(
        rewriter, location, range, localBitOffset, byte, bitConst, staticMod,
        width, valueBuffer, unknownBuffer, fourState, retain, retainUnknown,
        needsNotification, sourceOwner, nbaEquivalent);
    return;
  }
  Value bit = arith::AndIOp::create(rewriter, location, absolute,
                                    llvmConstant(rewriter, location, i64, 7));
  Value isAligned =
      arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::eq, bit,
                            llvmConstant(rewriter, location, i64, 0));
  Block *head = rewriter.getInsertionBlock();
  Block *join = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  Block *aligned = rewriter.createBlock(head->getParent(), join->getIterator());
  Block *unaligned =
      rewriter.createBlock(head->getParent(), join->getIterator());
  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, location, isAligned, aligned, unaligned);
  rewriter.setInsertionPointToStart(aligned);
  emitAlignedDynamicBulkStore(rewriter, location, range, localBitOffset, byte,
                              width, valueBuffer, unknownBuffer, fourState,
                              retain, retainUnknown, needsNotification,
                              sourceOwner, nbaEquivalent);
  cf::BranchOp::create(rewriter, location, join);
  rewriter.setInsertionPointToStart(unaligned);
  emitUnalignedDynamicBulkStore(rewriter, location, range, localBitOffset, byte,
                                bit, std::nullopt, width, valueBuffer,
                                unknownBuffer, fourState, retain, retainUnknown,
                                needsNotification, sourceOwner, nbaEquivalent);
  cf::BranchOp::create(rewriter, location, join);
  rewriter.setInsertionPointToStart(join);
}

// Copy `bitCount` (>= 1) bits from `srcBuf` at `srcBitOffset` to `targetPlane`
// at `dstBitOffset`, updating one destination byte per iteration. Used only on
// the overhanging partial-slice cold path (IEEE 1800-2023 11.5.1).
void emitDynamicBitRangeStore(ConversionPatternRewriter &rewriter,
                              Location location,
                              const DirectDynamicStateRange &range,
                              schedule::StatePlane targetPlane, Value srcBuf,
                              Value srcBitOffset, Value dstBitOffset,
                              Value bitCount, bool mask) {
  Type i8 = rewriter.getI8Type();
  Type i16 = rewriter.getI16Type();
  Type i64 = rewriter.getI64Type();
  Value zero64 = llvmConstant(rewriter, location, i64, 0);
  Value three64 = llvmConstant(rewriter, location, i64, 3);
  Value seven64 = llvmConstant(rewriter, location, i64, 7);
  Value eight64 = llvmConstant(rewriter, location, i64, 8);
  Value one16 = llvmConstant(rewriter, location, i16, 1);

  Block *head = rewriter.getInsertionBlock();
  Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  Block *loop = rewriter.createBlock(after, {i64}, {location});
  rewriter.setInsertionPointToEnd(head);
  cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64});
  rewriter.setInsertionPointToStart(loop);
  Value done = loop->getArgument(0);
  Value dstCur = arith::AddIOp::create(rewriter, location, dstBitOffset, done);
  Value dstByte = arith::ShRUIOp::create(rewriter, location, dstCur, three64);
  Value dstBit = arith::AndIOp::create(rewriter, location, dstCur, seven64);
  Value rem = arith::SubIOp::create(rewriter, location, bitCount, done);
  Value room = arith::SubIOp::create(rewriter, location, eight64, dstBit);
  Value fits = arith::CmpIOp::create(rewriter, location,
                                     arith::CmpIPredicate::ule, rem, room);
  Value step = arith::SelectOp::create(rewriter, location, fits, rem, room);

  Value srcBits;
  if (mask) {
    srcBits = llvmConstant(rewriter, location, i8, 255);
  } else if (!srcBuf) {
    srcBits = llvmConstant(rewriter, location, i8, 0);
  } else {
    Value srcCur =
        arith::AddIOp::create(rewriter, location, srcBitOffset, done);
    Value srcByte = arith::ShRUIOp::create(rewriter, location, srcCur, three64);
    Value srcBit = arith::AndIOp::create(rewriter, location, srcCur, seven64);
    Value b0 = createLoadAt(rewriter, location, i8, srcBuf, srcByte, 0, 1);
    Value srcBit8 = LLVM::TruncOp::create(rewriter, location, i8, srcBit);
    Value lo = arith::ShRUIOp::create(rewriter, location, b0, srcBit8);
    Value srcEnd = arith::AddIOp::create(rewriter, location, srcBit, step);
    Value crosses = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::ugt, srcEnd, eight64);
    Block *cur = rewriter.getInsertionBlock();
    Block *srcJoin = rewriter.splitBlock(cur, rewriter.getInsertionPoint());
    Value joined = srcJoin->addArgument(i8, location);
    Block *loadHi =
        rewriter.createBlock(cur->getParent(), srcJoin->getIterator());
    rewriter.setInsertionPointToEnd(cur);
    cf::CondBranchOp::create(rewriter, location, crosses, loadHi, ValueRange{},
                             srcJoin, ValueRange{lo});
    rewriter.setInsertionPointToStart(loadHi);
    Value b1 = createLoadAt(rewriter, location, i8, srcBuf, srcByte, 1, 1);
    Value invSrc8 = arith::SubIOp::create(
        rewriter, location, llvmConstant(rewriter, location, i8, 8), srcBit8);
    Value hi = arith::ShLIOp::create(rewriter, location, b1, invSrc8);
    Value combined = arith::OrIOp::create(rewriter, location, lo, hi);
    cf::BranchOp::create(rewriter, location, srcJoin, ValueRange{combined});
    rewriter.setInsertionPointToStart(srcJoin);
    srcBits = joined;
  }

  Value step16 = LLVM::TruncOp::create(rewriter, location, i16, step);
  Value shiftedOne = arith::ShLIOp::create(rewriter, location, one16, step16);
  Value lowMask16 =
      arith::SubIOp::create(rewriter, location, shiftedOne, one16);
  Value dstBit16 = LLVM::TruncOp::create(rewriter, location, i16, dstBit);
  Value byteMask16 =
      arith::ShLIOp::create(rewriter, location, lowMask16, dstBit16);
  Value byteMask = LLVM::TruncOp::create(rewriter, location, i8, byteMask16);
  Value dstBit8 = LLVM::TruncOp::create(rewriter, location, i8, dstBit);
  Value positioned =
      arith::ShLIOp::create(rewriter, location, srcBits, dstBit8);

  auto oldLoad = schedule::NativeStateLoadOp::create(
      rewriter, location, i8, targetPlane, dstByte, 0, 1);
  annotateDynamicBulkAccess(oldLoad, targetPlane, range.rootOffset,
                            range.rootWidth, /*isStore=*/false);
  Value diff = arith::XOrIOp::create(rewriter, location, oldLoad.getResult(),
                                     positioned);
  Value masked = arith::AndIOp::create(rewriter, location, diff, byteMask);
  Value merged =
      arith::XOrIOp::create(rewriter, location, oldLoad.getResult(), masked);
  auto store = schedule::NativeStateStoreOp::create(rewriter, location, merged,
                                                    targetPlane, dstByte, 0, 1);
  annotateDynamicBulkAccess(store, targetPlane, range.rootOffset,
                            range.rootWidth, /*isStore=*/true);

  Value nextDone = arith::AddIOp::create(rewriter, location, done, step);
  Value more = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::ult, nextDone, bitCount);
  cf::CondBranchOp::create(rewriter, location, more, loop, ValueRange{nextDone},
                           after, ValueRange{});
  rewriter.setInsertionPointToStart(after);
}

// Snapshot `width` bits from `plane` at `srcBitOffset` (already including
// rootOffset) into a canonical byte buffer. Used on the overhanging cold path
// when notifications must be published.
Value snapshotDynamicBitRange(ConversionPatternRewriter &rewriter,
                              Location location,
                              const DirectDynamicStateRange &range,
                              schedule::StatePlane plane, Value srcBitOffset,
                              unsigned width) {
  Type i8 = rewriter.getI8Type();
  Type i64 = rewriter.getI64Type();
  uint64_t totalBytes = llvm::divideCeil<uint64_t>(width, 8u);
  Value buffer = entryAlloca(rewriter, location, i8, totalBytes, 8);
  Value zero64 = llvmConstant(rewriter, location, i64, 0);
  Value three64 = llvmConstant(rewriter, location, i64, 3);
  Value seven64 = llvmConstant(rewriter, location, i64, 7);
  Value eight64 = llvmConstant(rewriter, location, i64, 8);
  Value totalBitsVal = llvmConstant(rewriter, location, i64, width);

  Block *head = rewriter.getInsertionBlock();
  Block *after = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  Block *loop = rewriter.createBlock(after, {i64}, {location});
  rewriter.setInsertionPointToEnd(head);
  cf::BranchOp::create(rewriter, location, loop, ValueRange{zero64});
  rewriter.setInsertionPointToStart(loop);
  Value byteIdx = loop->getArgument(0);
  Value bitIdx = arith::ShLIOp::create(rewriter, location, byteIdx, three64);
  Value rem = arith::SubIOp::create(rewriter, location, totalBitsVal, bitIdx);
  Value fits = arith::CmpIOp::create(rewriter, location,
                                     arith::CmpIPredicate::ule, rem, eight64);
  Value step = arith::SelectOp::create(rewriter, location, fits, rem, eight64);
  Value srcCur =
      arith::AddIOp::create(rewriter, location, srcBitOffset, bitIdx);
  Value srcByte = arith::ShRUIOp::create(rewriter, location, srcCur, three64);
  Value srcBit = arith::AndIOp::create(rewriter, location, srcCur, seven64);
  auto b0Load = schedule::NativeStateLoadOp::create(rewriter, location, i8,
                                                    plane, srcByte, 0, 1);
  annotateDynamicBulkAccess(b0Load, plane, range.rootOffset, range.rootWidth,
                            /*isStore=*/false);
  Value srcBit8 = LLVM::TruncOp::create(rewriter, location, i8, srcBit);
  Value lo =
      arith::ShRUIOp::create(rewriter, location, b0Load.getResult(), srcBit8);
  Value srcEnd = arith::AddIOp::create(rewriter, location, srcBit, step);
  Value crosses = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::ugt, srcEnd, eight64);
  Block *cur = rewriter.getInsertionBlock();
  Block *join = rewriter.splitBlock(cur, rewriter.getInsertionPoint());
  Value joined = join->addArgument(i8, location);
  Block *loadHi = rewriter.createBlock(cur->getParent(), join->getIterator());
  rewriter.setInsertionPointToEnd(cur);
  cf::CondBranchOp::create(rewriter, location, crosses, loadHi, ValueRange{},
                           join, ValueRange{lo});
  rewriter.setInsertionPointToStart(loadHi);
  auto b1Load = schedule::NativeStateLoadOp::create(rewriter, location, i8,
                                                    plane, srcByte, 1, 1);
  annotateDynamicBulkAccess(b1Load, plane, range.rootOffset, range.rootWidth,
                            /*isStore=*/false);
  Value invSrc8 = arith::SubIOp::create(
      rewriter, location, llvmConstant(rewriter, location, i8, 8), srcBit8);
  Value hi =
      arith::ShLIOp::create(rewriter, location, b1Load.getResult(), invSrc8);
  Value combined = arith::OrIOp::create(rewriter, location, lo, hi);
  cf::BranchOp::create(rewriter, location, join, ValueRange{combined});
  rewriter.setInsertionPointToStart(join);
  createStoreAt(rewriter, location, joined, buffer, byteIdx, 0, 1);
  Value one64 = llvmConstant(rewriter, location, i64, 1);
  Value nextByte = arith::AddIOp::create(rewriter, location, byteIdx, one64);
  Value limitBytes = llvmConstant(rewriter, location, i64, totalBytes);
  Value more = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::ult, nextByte, limitBytes);
  cf::CondBranchOp::create(rewriter, location, more, loop, ValueRange{nextByte},
                           after, ValueRange{});
  rewriter.setInsertionPointToStart(after);
  return buffer;
}

} // namespace

bool emitDirectDynamicBulkStore(ConversionPatternRewriter &rewriter,
                                Location location, Value handle,
                                Value valueBuffer, Value unknownBuffer,
                                unsigned width, const NativeStateLayout *layout,
                                bool assumeClean, bool continuous,
                                bool logicValue, bool twoState,
                                schedule::SourceOwnerAttr sourceOwner,
                                const NativeStateAccessInfo *access,
                                bool nbaEquivalent, bool unwatchedPrivate) {
  if (width == 0 || !layout || !layout->transitionHandlesExact)
    return false;
  auto range = resolveDirectDynamicStateRange(handle, width, layout, access);
  if (!range || (range->guarded && (continuous || !assumeClean)))
    return false;

  bool fourState = logicValue && !twoState;
  bool retain = continuous && layout->directContinuous;
  bool retainUnknown = retain && fourState;
  uint64_t totalBytes = llvm::divideCeil<uint64_t>(width, 8u);
  uint64_t fullBytes = width / 8;
  constexpr uint64_t kMaxStraightLineBytes = 512;

  bool needsNotification =
      !unwatchedPrivate && layout->transitionHandles.contains(range->staticID);
  if (!needsNotification && !range->guarded)
    noteUnreportedStore(rewriter.getInsertionBlock(), range->staticID);
  if (auto function = rewriter.getInsertionBlock()->getParentOp())
    if (auto roots = native::get<native::NoTransitionRoots>(function))
      needsNotification &= !llvm::is_contained(
          roots.asArrayRef(), static_cast<int32_t>(range->staticID));

  bool guaranteedFullWidth = range->inBounds || range->wholeOrInvalid;
  std::optional<unsigned> bitMod =
      constantBitMod8(range->bitOffset)
          ? std::optional<unsigned>(
                (*constantBitMod8(range->bitOffset) + range->rootOffset) & 7)
          : std::nullopt;
  bool alwaysAligned = bitMod && *bitMod == 0;

  bool aliasedSource =
      getStateWindow(valueBuffer).has_value() ||
      (fourState && unknownBuffer && getStateWindow(unknownBuffer).has_value());
  bool needsSourceCopy =
      aliasedSource && (fullBytes > kMaxStraightLineBytes || !alwaysAligned ||
                        !guaranteedFullWidth);
  bool needsOldBuffer =
      needsNotification && (fullBytes > kMaxStraightLineBytes ||
                            !alwaysAligned || !guaranteedFullWidth);
  if ((needsSourceCopy || needsOldBuffer) && !fitsStackBuffer(totalBytes))
    return false;

  if (needsSourceCopy) {
    Type i8 = rewriter.getI8Type();
    Value size =
        llvmConstant(rewriter, location, rewriter.getI64Type(), totalBytes);
    auto copyLocal = [&](Value src) -> Value {
      if (!src || !getStateWindow(src))
        return src;
      Value tmp = entryAlloca(rewriter, location, i8, totalBytes, 8);
      LLVM::MemcpyOp::create(rewriter, location, tmp, src, size, false);
      return tmp;
    };
    valueBuffer = copyLocal(valueBuffer);
    if (fourState)
      unknownBuffer = copyLocal(unknownBuffer);
  }

  if (range->inBounds) {
    emitFullWidthDynamicBulkStore(rewriter, location, *range, range->bitOffset,
                                  width, valueBuffer, unknownBuffer, fourState,
                                  retain, retainUnknown, needsNotification,
                                  sourceOwner, nbaEquivalent);
    return true;
  }

  if (range->wholeOrInvalid) {
    Block *head = rewriter.getInsertionBlock();
    Block *done = rewriter.splitBlock(head, rewriter.getInsertionPoint());
    Block *body = rewriter.createBlock(head->getParent(), done->getIterator());
    rewriter.setInsertionPointToEnd(head);
    cf::CondBranchOp::create(rewriter, location, range->valid, body, done);
    rewriter.setInsertionPointToStart(body);
    emitFullWidthDynamicBulkStore(rewriter, location, *range, range->bitOffset,
                                  width, valueBuffer, unknownBuffer, fourState,
                                  retain, retainUnknown, needsNotification,
                                  sourceOwner, nbaEquivalent);
    cf::BranchOp::create(rewriter, location, done);
    rewriter.setInsertionPointToStart(done);
    return true;
  }

  // General dynamic slice: clip overhanging selects to the root's bits
  // (IEEE 1800-2023 11.5.1), taking the fast full-width vector path whenever
  // the slice is in bounds at run time.
  Type i64 = rewriter.getI64Type();
  Value zero64 = llvmConstant(rewriter, location, i64, 0);
  Value offset = range->bitOffset;
  Value negWidth = llvmConstant(rewriter, location, i64, -int64_t(width));
  Value rootWidthVal = llvmConstant(rewriter, location, i64, range->rootWidth);
  Value aboveBegin = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sgt, offset, negWidth);
  Value belowEnd = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::slt, offset, rootWidthVal);
  Value overlapsRange =
      arith::AndIOp::create(rewriter, location, aboveBegin, belowEnd);
  Value valid =
      arith::AndIOp::create(rewriter, location, range->valid, overlapsRange);

  Block *head = rewriter.getInsertionBlock();
  Block *done = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  Block *active = rewriter.createBlock(head->getParent(), done->getIterator());
  Block *full = rewriter.createBlock(head->getParent(), done->getIterator());
  Block *partial = rewriter.createBlock(head->getParent(), done->getIterator());
  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, location, valid, active, done);

  rewriter.setInsertionPointToStart(active);
  Value nonNegative = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sge, offset, zero64);
  Value lastStart =
      llvmConstant(rewriter, location, i64, range->rootWidth - width);
  Value fitsHigh = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sle, offset, lastStart);
  Value inBoundsRuntime =
      arith::AndIOp::create(rewriter, location, nonNegative, fitsHigh);
  cf::CondBranchOp::create(rewriter, location, inBoundsRuntime, full, partial);

  rewriter.setInsertionPointToStart(full);
  emitFullWidthDynamicBulkStore(rewriter, location, *range, offset, width,
                                valueBuffer, unknownBuffer, fourState, retain,
                                retainUnknown, needsNotification, sourceOwner,
                                nbaEquivalent);
  cf::BranchOp::create(rewriter, location, done);

  rewriter.setInsertionPointToStart(partial);
  Value isNeg = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::slt, offset, zero64);
  Value negOff = arith::SubIOp::create(rewriter, location, zero64, offset);
  Value srcLow =
      arith::SelectOp::create(rewriter, location, isNeg, negOff, zero64);
  Value dstLow =
      arith::SelectOp::create(rewriter, location, isNeg, zero64, offset);
  Value widthVal = llvmConstant(rewriter, location, i64, width);
  Value rawEnd = arith::AddIOp::create(rewriter, location, offset, widthVal);
  Value aboveRoot = arith::CmpIOp::create(
      rewriter, location, arith::CmpIPredicate::sgt, rawEnd, rootWidthVal);
  Value dstEnd = arith::SelectOp::create(rewriter, location, aboveRoot,
                                         rootWidthVal, rawEnd);
  Value copyBits = arith::SubIOp::create(rewriter, location, dstEnd, dstLow);
  Value rootOffVal = llvmConstant(rewriter, location, i64, range->rootOffset);
  Value dstAbs = arith::AddIOp::create(rewriter, location, rootOffVal, dstLow);

  Value clamped, clampedAbs, oldValBuf, oldUnkBuf;
  if (needsNotification) {
    Value isAbove = arith::CmpIOp::create(
        rewriter, location, arith::CmpIPredicate::sgt, offset, lastStart);
    Value lowClamped =
        arith::SelectOp::create(rewriter, location, isNeg, zero64, offset);
    clamped = arith::SelectOp::create(rewriter, location, isAbove, lastStart,
                                      lowClamped);
    clampedAbs = arith::AddIOp::create(rewriter, location, rootOffVal, clamped);
    oldValBuf =
        snapshotDynamicBitRange(rewriter, location, *range,
                                schedule::StatePlane::Value, clampedAbs, width);
    if (fourState)
      oldUnkBuf = snapshotDynamicBitRange(rewriter, location, *range,
                                          schedule::StatePlane::Unknown,
                                          clampedAbs, width);
  }

  if (retain) {
    emitDynamicBitRangeStore(rewriter, location, *range,
                             schedule::StatePlane::ContributionValue,
                             valueBuffer, srcLow, dstAbs, copyBits, false);
    if (retainUnknown)
      emitDynamicBitRangeStore(rewriter, location, *range,
                               schedule::StatePlane::ContributionUnknown,
                               unknownBuffer, srcLow, dstAbs, copyBits, false);
    emitDynamicBitRangeStore(rewriter, location, *range,
                             schedule::StatePlane::ContributionMask, Value{},
                             srcLow, dstAbs, copyBits, true);
  }
  emitDynamicBitRangeStore(rewriter, location, *range,
                           schedule::StatePlane::Value, valueBuffer, srcLow,
                           dstAbs, copyBits, false);
  if (fourState)
    emitDynamicBitRangeStore(rewriter, location, *range,
                             schedule::StatePlane::Unknown, unknownBuffer,
                             srcLow, dstAbs, copyBits, false);

  if (needsNotification) {
    Value newValBuf =
        snapshotDynamicBitRange(rewriter, location, *range,
                                schedule::StatePlane::Value, clampedAbs, width);
    Value newUnkBuf;
    if (fourState)
      newUnkBuf = snapshotDynamicBitRange(rewriter, location, *range,
                                          schedule::StatePlane::Unknown,
                                          clampedAbs, width);
    emitBulkTransitionsFromBuffers(
        rewriter, location, clamped, width, oldValBuf, oldUnkBuf, newValBuf,
        newUnkBuf, fourState, range->staticID, sourceOwner, nbaEquivalent);
  }

  cf::BranchOp::create(rewriter, location, done);
  rewriter.setInsertionPointToStart(done);
  return true;
}

// A suspended process can reload a handle from its frame even when the
// source analysis knows the storage root. An unsigned difference from the
// encoded base checks the root tag, ID and complete selection in one test.
// Other handles, including overhanging selects, keep their runtime update
// (IEEE 1800-2023 11.5.1). No waiter or driver override observes the fast
// path, so the only effect is the in-place update of the selected bits.
bool emitUnwatchedFrameStore(ConversionPatternRewriter &rewriter,
                             Location location, Value handle, Value value,
                             const NativeStateLayout *layout,
                             const NativeStateAccessInfo *access,
                             bool continuous) {
  if (!layout || !layout->closedTwoStateFrameStores ||
      !layout->transitionHandlesExact || !access ||
      !layout->directHandles.contains(access->root) ||
      layout->guardedHandles.contains(access->root) ||
      layout->transitionHandles.contains(access->root))
    return false;
  const auto *bound = layout->findBound(access->root);
  unsigned width = cast<IntegerType>(value.getType()).getWidth();
  if (!bound || bound->width <= 64 || bound->width > INT32_MAX ||
      width > bound->width)
    return false;

  auto base = llvmConstant(rewriter, location, rewriter.getI64Type(),
                           talos_rt_stable_handle_encode(
                               TALOS_RT_STABLE_HANDLE_STATIC, access->root, 0));
  Value offset = arith::SubIOp::create(rewriter, location, handle, base);
  Value last = llvmConstant(rewriter, location, rewriter.getI64Type(),
                            bound->width - width);
  Value valid = arith::CmpIOp::create(rewriter, location,
                                      arith::CmpIPredicate::ule, offset, last);

  Block *head = rewriter.getInsertionBlock();
  Block *next = rewriter.splitBlock(head, rewriter.getInsertionPoint());
  Block *direct = rewriter.createBlock(head->getParent(), next->getIterator());
  Block *checked = rewriter.createBlock(head->getParent(), next->getIterator());
  rewriter.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(rewriter, location, valid, direct, checked);
  rewriter.setInsertionPointToEnd(direct);
  // Within this branch, the root tag, ID and entire window are proven.
  DirectDynamicStateRange range{
      llvmConstant(rewriter, location, rewriter.getI1Type(), 1),
      offset,
      bound->offset,
      0,
      bound->width,
      access->root,
      false,
      true,
      true,
      bound->containerWidth,
      bound->fourState};
  emitResolvedDynamicPackedStore(rewriter, location, range, value, {}, layout,
                                 true, {}, std::nullopt, false, continuous,
                                 /*logicValue=*/false);
  cf::BranchOp::create(rewriter, location, next);
  rewriter.setInsertionPointToEnd(checked);
  schedule::NativeStateFrameStoreOp::create(rewriter, location, value, Value{},
                                            handle, layout->bitCount,
                                            /*fourState=*/false, continuous);
  cf::BranchOp::create(rewriter, location, next);
  rewriter.setInsertionPointToStart(next);
  return true;
}

} // namespace detail

bool isNativeStateHandleAccess(Operation *op) {
  return isa<
      schedule::NativeStateLoadHandleOp, schedule::NativeStateLoadHandleBytesOp,
      schedule::NativeStateStoreHandleOp,
      schedule::NativeStateStoreHandleBytesOp,
      schedule::NativeStateFrameStoreOp, schedule::NativeStateLoadAutomaticOp>(
      op);
}

NativeRuntimeEntry getNativeStateHandleAccessEntry(Operation *access) {
  if (isa<schedule::NativeStateLoadHandleOp,
          schedule::NativeStateLoadHandleBytesOp,
          schedule::NativeStateLoadAutomaticOp>(access))
    return NativeRuntimeEntry::NativeStateLoadPlane;
  if (auto store = dyn_cast<schedule::NativeStateFrameStoreOp>(access))
    return store.getValue().getType().getIntOrFloatBitWidth() <= 64
               ? NativeRuntimeEntry::NativeFrameStore
               : NativeRuntimeEntry::NativeFrameStoreWide;
  auto store = dyn_cast<schedule::NativeStateStoreHandleOp>(access);
  bool continuous = store
                        ? store.getContinuous()
                        : cast<schedule::NativeStateStoreHandleBytesOp>(access)
                              .getContinuous();
  return continuous ? NativeRuntimeEntry::NativeStateStoreContinuousPlane
                    : NativeRuntimeEntry::NativeStateStorePlane;
}

namespace {
Value loadNativeRuntimeContext(OpBuilder &builder, Location location) {
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  Value address = LLVM::AddressOfOp::create(builder, location, pointer,
                                            "__talos_current_context");
  return LLVM::LoadOp::create(builder, location, pointer, address, 8);
}

// Scalar stores pass their planes in registers. Wider stores pass packed bytes.
void lowerFrameStore(OpBuilder &builder,
                     schedule::NativeStateFrameStoreOp store) {
  Location location = store.getLoc();
  IntegerType i32 = builder.getI32Type();
  IntegerType i64 = builder.getI64Type();
  auto word = [&](Value bits) -> Value {
    return bits.getType() == i64
               ? bits
               : arith::ExtUIOp::create(builder, location, i64, bits)
                     .getResult();
  };
  bool fourState = store.getFourState();
  Value valuePlane = schedule::NativeStateAddressOp::create(
      builder, location, schedule::StatePlane::Value);
  Value unknownPlane =
      fourState ? schedule::NativeStateAddressOp::create(
                      builder, location, schedule::StatePlane::Unknown)
                      .getResult()
                : LLVM::ZeroOp::create(builder, location, valuePlane.getType())
                      .getResult();
  uint32_t flags =
      (store.getContinuous() ? TALOS_RT_FRAME_STORE_CONTINUOUS : 0) |
      (fourState ? TALOS_RT_FRAME_STORE_UNKNOWN : 0);
  unsigned width = store.getValue().getType().getIntOrFloatBitWidth();
  Value unknownWord;
  if (width <= 64)
    unknownWord = store.getUnknown()
                      ? word(store.getUnknown())
                      : detail::llvmConstant(builder, location, i64, 0);
  SmallVector<Value, 9> arguments{
      loadNativeRuntimeContext(builder, location),
      valuePlane,
      unknownPlane,
      detail::llvmConstant(builder, location, i64, store.getStateBits()),
      store.getHandle(),
      detail::llvmConstant(builder, location, i32, width),
      detail::llvmConstant(builder, location, i32, flags)};
  SmallVector<Value, 2> temporaries;
  if (width <= 64) {
    arguments.push_back(word(store.getValue()));
    arguments.push_back(unknownWord);
  } else {
    for (Value bits : {store.getValue(), store.getUnknown()}) {
      if (!bits) {
        arguments.push_back(
            LLVM::ZeroOp::create(builder, location, valuePlane.getType()));
        continue;
      }
      Value tmp = detail::beginTemporary(builder, location, bits.getType(), 1);
      LLVM::StoreOp::create(builder, location, bits, tmp, 1);
      temporaries.push_back(tmp);
      arguments.push_back(tmp);
    }
  }
  LLVM::CallOp::create(
      builder, location, TypeRange{},
      getNativeRuntimeCallee(builder.getContext(),
                             getNativeStateHandleAccessEntry(store)),
      arguments);
  for (Value tmp : temporaries)
    detail::endTemporary(builder, location, tmp);
}

// A read of an automatic variable passes no design state: its buffer stands
// in for the plane and the state has no bits.
void lowerAutomaticLoad(OpBuilder &builder,
                        schedule::NativeStateLoadAutomaticOp load) {
  Location location = load.getLoc();
  IntegerType i32 = builder.getI32Type();
  IntegerType i64 = builder.getI64Type();
  SmallVector<Value, 8> arguments{
      load.getRuntimeContext(),
      load.getBuffer(),
      detail::llvmConstant(builder, location, i64, 0),
      load.getHandle(),
      detail::llvmConstant(builder, location, i64, load.getWidth()),
      detail::llvmConstant(builder, location, i32, load.getUnknown()),
      detail::llvmConstant(builder, location, i32, 0),
      load.getBuffer()};
  auto call = LLVM::CallOp::create(
      builder, location, TypeRange{i32},
      getNativeRuntimeCallee(builder.getContext(),
                             getNativeStateHandleAccessEntry(load)),
      arguments);
  load.getStatus().replaceAllUsesWith(call.getResult());
}

// The call of a load or store entry on `plane` at `handle`, moving `width`
// bits through `buffer`; a store sets the byte at `changed`.
void createHandleAccessCall(OpBuilder &builder, Location location,
                            NativeRuntimeEntry entry,
                            schedule::StatePlane plane, Value handle,
                            uint64_t stateBits, uint64_t width, Value buffer,
                            Value changed) {
  IntegerType i32 = builder.getI32Type();
  IntegerType i64 = builder.getI64Type();
  bool unknown = plane == schedule::StatePlane::Unknown;
  Value base = schedule::NativeStateAddressOp::create(builder, location, plane);
  SmallVector<Value, 8> arguments{
      loadNativeRuntimeContext(builder, location),
      base,
      detail::llvmConstant(builder, location, i64, stateBits),
      handle,
      detail::llvmConstant(builder, location, i64, width),
      detail::llvmConstant(builder, location, i32, unknown)};
  if (!changed) {
    // A bit the handle does not name reads as X: 0 in the value plane and 1
    // in the unknown plane (IEEE 1800-2023 7.4.5, 11.5.1).
    arguments.push_back(detail::llvmConstant(builder, location, i32, unknown));
    arguments.push_back(buffer);
  } else {
    arguments.push_back(buffer);
    arguments.push_back(changed);
  }
  LLVM::CallOp::create(builder, location, TypeRange{i32},
                       getNativeRuntimeCallee(builder.getContext(), entry),
                       arguments);
}
} // namespace

void lowerNativeStateHandleAccess(Operation *access) {
  OpBuilder builder(access);
  Location location = access->getLoc();
  NativeRuntimeEntry entry = getNativeStateHandleAccessEntry(access);
  if (auto store = dyn_cast<schedule::NativeStateFrameStoreOp>(access)) {
    lowerFrameStore(builder, store);
  } else if (auto automatic =
                 dyn_cast<schedule::NativeStateLoadAutomaticOp>(access)) {
    lowerAutomaticLoad(builder, automatic);
  } else if (auto load = dyn_cast<schedule::NativeStateLoadHandleOp>(access)) {
    // The runtime reads into a temporary.
    Value out = detail::beginTemporary(builder, location, load.getType(), 1);
    createHandleAccessCall(builder, location, entry, load.getPlane(),
                           load.getHandle(), load.getStateBits(),
                           load.getWidth(), out, Value());
    Value loaded =
        LLVM::LoadOp::create(builder, location, load.getType(), out, 1);
    detail::endTemporary(builder, location, out);
    load.getResult().replaceAllUsesWith(loaded);
  } else if (auto store =
                 dyn_cast<schedule::NativeStateStoreHandleOp>(access)) {
    // The runtime writes from a temporary and reports a change through a
    // byte it leaves 0 when nothing changed.
    IntegerType i8 = builder.getI8Type();
    Value in = detail::beginTemporary(builder, location,
                                      store.getValue().getType(), 1);
    LLVM::StoreOp::create(builder, location, store.getValue(), in, 1);
    Value changed = detail::beginTemporary(builder, location, i8, 1);
    LLVM::StoreOp::create(builder, location,
                          detail::llvmConstant(builder, location, i8, 0),
                          changed, 1);
    createHandleAccessCall(builder, location, entry, store.getPlane(),
                           store.getHandle(), store.getStateBits(),
                           store.getWidth(), in, changed);
    Value changedByte = LLVM::LoadOp::create(builder, location, i8, changed, 1);
    detail::endTemporary(builder, location, in);
    detail::endTemporary(builder, location, changed);
    store.getChanged().replaceAllUsesWith(arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::ne, changedByte,
        detail::llvmConstant(builder, location, i8, 0)));
  } else if (auto load =
                 dyn_cast<schedule::NativeStateLoadHandleBytesOp>(access)) {
    createHandleAccessCall(builder, location, entry, load.getPlane(),
                           load.getHandle(), load.getStateBits(),
                           load.getWidth(), load.getBuffer(), Value());
  } else {
    auto bytes = cast<schedule::NativeStateStoreHandleBytesOp>(access);
    createHandleAccessCall(builder, location, entry, bytes.getPlane(),
                           bytes.getHandle(), bytes.getStateBits(),
                           bytes.getWidth(), bytes.getBuffer(),
                           bytes.getChanged());
  }
  access->erase();
}

void lowerNativeStateHandleAccesses(ModuleOp module) {
  SmallVector<Operation *> accesses;
  module.walk([&](Operation *op) {
    if (isNativeStateHandleAccess(op))
      accesses.push_back(op);
  });
  for (Operation *access : accesses)
    lowerNativeStateHandleAccess(access);
}

bool isNativeHandleTransition(Operation *op) {
  return isa<schedule::NativeHandleTransitionOp,
             schedule::NativeHandleTransitionBytesOp>(op);
}

void lowerNativeHandleTransition(Operation *transition,
                                 NativeRuntimeEntry entry,
                                 std::optional<uint32_t> actor) {
  assert(actor.has_value() ==
             (entry != NativeRuntimeEntry::SchedulerSignalTransition) &&
         "only an owned or projected publication names its actor");
  OpBuilder builder(transition);
  Location location = transition->getLoc();
  Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
  SmallVector<Value, 4> temporaries;
  // The runtime reads each plane from memory: a value through a temporary
  // live only around the call. A missing unknown plane is the null pointer:
  // the plane has no X/Z bits.
  auto snapshot = [&](Value plane) -> Value {
    if (!plane)
      return LLVM::ZeroOp::create(builder, location, pointer);
    if (plane.getType() == pointer)
      return plane;
    Value storage =
        detail::beginTemporary(builder, location, plane.getType(), 1);
    LLVM::StoreOp::create(builder, location, plane, storage, 1);
    temporaries.push_back(storage);
    return storage;
  };
  SmallVector<Value, 8> arguments;
  llvm::TypeSwitch<Operation *>(transition)
      .Case<schedule::NativeHandleTransitionOp,
            schedule::NativeHandleTransitionBytesOp>([&](auto transition) {
        arguments.push_back(transition.getRuntimeContext());
        if (actor)
          arguments.push_back(detail::llvmConstant(
              builder, location, builder.getI32Type(), *actor));
        arguments.append({transition.getHandle(),
                          detail::llvmConstant(builder, location,
                                               builder.getI64Type(),
                                               transition.getWidth()),
                          snapshot(transition.getOldValue()),
                          snapshot(transition.getOldUnknown()),
                          snapshot(transition.getNewValue()),
                          snapshot(transition.getNewUnknown())});
      });
  LLVM::CallOp::create(builder, location, TypeRange{},
                       getNativeRuntimeCallee(builder.getContext(), entry),
                       arguments);
  // The runtime consumes the transition before returning.
  for (Value storage : temporaries)
    detail::endTemporary(builder, location, storage);
  transition->erase();
}

// A plain transition.handle is the generic, potentially clipped publication.
// Apply the scalar ABI only to the exact in-bounds root of a certified ranked
// frame. The unchanged check belongs here: introducing CFG before rank
// analysis would itself change the executable preemption sites (4.6, 4.7).
static bool
lowerRankedScalarTransition(schedule::NativeHandleTransitionOp op,
                            const detail::NativeStateLayout &layout) {
  if (!layout.closedTwoStateFrameStores || !layout.transitionHandlesExact ||
      !op || op.getSourceOwnerAttr() || op.getNbaEquivalent() ||
      op.getWidth() > 64)
    return false;
  auto function = op->getParentOfType<sim::SimFuncOp>();
  if (!function || !native::has<native::RankedSignalWriter>(function) ||
      function.getEntryKind() != sim::EntryKind::AlwaysComb ||
      function.getHomeRegion() != sim::EventRegion::Active ||
      !schedule::has<schedule::Field::EvalRuntimeCalendar>(
          op->getParentOfType<ModuleOp>()))
    return false;
  auto range = detail::resolveDirectStaticStateRange(op.getHandle(),
                                                     op.getWidth(), &layout);
  if (!range || range->guarded)
    return false;
  IRRewriter builder(op.getContext());
  builder.setInsertionPoint(op);
  Location loc = op.getLoc();
  auto i64 = builder.getI64Type();
  auto scalar = [&](Value plane) -> Value {
    if (!plane)
      return detail::llvmConstant(builder, loc, i64, 0);
    if (plane.getType() == i64)
      return plane;
    return LLVM::ZExtOp::create(builder, loc, i64, plane);
  };
  Value oldValue = scalar(op.getOldValue()),
        newValue = scalar(op.getNewValue());
  Value oldUnknown = scalar(op.getOldUnknown()),
        newUnknown = scalar(op.getNewUnknown());
  auto differs = [&](Value a, Value b) {
    return arith::CmpIOp::create(builder, loc, arith::CmpIPredicate::ne, a, b);
  };
  Value valueChanged = differs(oldValue, newValue);
  Value unknownChanged = differs(oldUnknown, newUnknown);
  Value changed = arith::OrIOp::create(builder, loc, valueChanged, unknownChanged);
  Block *head = op->getBlock();
  Block *next = builder.splitBlock(head, op->getIterator());
  Block *publish = builder.createBlock(next);
  builder.setInsertionPointToEnd(head);
  cf::CondBranchOp::create(builder, loc, changed, publish, next);
  builder.setInsertionPointToEnd(publish);
  schedule::NativeTransitionOp::create(
      builder, loc, op.getRuntimeContext(),
      detail::llvmConstant(builder, loc, i64, range->localOffset), oldValue,
      oldUnknown, newValue, newUnknown,
      builder.getI64IntegerAttr(range->staticID),
      builder.getI64IntegerAttr(op.getWidth()), schedule::SourceOwnerAttr{});
  cf::BranchOp::create(builder, loc, next);
  builder.eraseOp(op);
  return true;
}

static void lowerHandleTransitions(ModuleOp module,
                                   const detail::NativeStateLayout *layout) {
  SmallVector<Operation *> transitions;
  module.walk([&](Operation *op) {
    if (isNativeHandleTransition(op))
      transitions.push_back(op);
  });
  for (Operation *transition : transitions) {
    if (layout &&
        lowerRankedScalarTransition(
            dyn_cast<schedule::NativeHandleTransitionOp>(transition), *layout))
      continue;
    lowerNativeHandleTransition(transition);
  }
}

void lowerNativeHandleTransitions(ModuleOp module) {
  lowerHandleTransitions(module, nullptr);
}
void detail::lowerRankedHandleTransitions(ModuleOp module,
                                          const NativeStateLayout &layout) {
  lowerHandleTransitions(module, &layout);
}

} // namespace talos
