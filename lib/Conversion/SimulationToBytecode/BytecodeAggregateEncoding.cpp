//===- BytecodeAggregateEncoding.cpp - Aggregate and logic bytecode ------===//

#include "BytecodeEncoder.h"
#include "BytecodeSerialization.h"
#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Simulation/SimulationArrayCompare.h"
#include "talos/Dialect/Simulation/SimulationSplat.h"

#include "mlir/Dialect/Arith/IR/Arith.h"

#include "llvm/Support/MathExtras.h"

#include <limits>

using namespace mlir;

namespace talos::bytecode {
namespace {

std::optional<uint64_t> unionPayloadSpan(Type type) {
  if (auto packed = dyn_cast<sim::PackedUnionType>(type)) {
    std::optional<unsigned> width = sim::getPackedWidth(type);
    if (!width || packed.getTagBits() > *width)
      return std::nullopt;
    return static_cast<uint64_t>(*width - packed.getTagBits());
  }
  if (isa<sim::UnpackedUnionType>(type))
    return sim::getProvenanceSpan(type);
  return std::nullopt;
}

} // namespace

LogicalResult Encoder::normalizeAggregateRegister(FunctionPlan &plan,
                                                  Value value) {
  Type type = value.getType();
  if (!isa<sim::UnpackedArrayType, sim::UnpackedStructType>(type))
    return success();
  APInt logical = analysis::getLogicalStorageMask(type);
  APInt unknown = analysis::getDefaultUnknownMask(type);
  uint32_t destination = reg(plan, value);
  bool fourState = plan.layouts[destination].kind == Logic;
  if (logical.isAllOnes() && (!fourState || unknown.isAllOnes()))
    return success();
  // A comparison of arrays skips the bits between their elements itself.
  if (!value.use_empty() &&
      llvm::all_of(value.getUsers(), llvm::IsaPred<sim::SimArrayCompareOp>))
    return success();
  // Padding in a two-state value needs only a mask. In particular a
  // monitor can then compare an integral record as one storage image.
  if (!fourState && sim::getDenseAggregateBitsType(type)) {
    Type bits = IntegerType::get(type.getContext(), logical.getBitWidth());
    uint32_t mask = temporary(plan, bits);
    if (mask == kInvalidRegister)
      return failure();
    emit({Constant, 0, mask, 0, 0, 0, 0,
          addConstant(plan.layouts[mask], logical)});
    emit({And, 0, destination, destination, mask});
    return success();
  }
  // The existing aggregate transport preserves X and Z independently and
  // converts two-state leaves without exposing padding to the interpreter.
  auto exportPlan = sim::getAggregateNormalizationPlan(type);
  auto importPlan = sim::getAggregateNormalizationImportPlan(type);
  if (!exportPlan || !importPlan)
    return value.getDefiningOp()->emitOpError(
        "aggregate has no bytecode normalization plan");
  uint32_t packed = temporary(
      plan, fourState
                ? Type(sim::LogicType::get(type.getContext(), (*exportPlan)[3]))
                : Type(IntegerType::get(type.getContext(), (*exportPlan)[3])));
  if (packed == kInvalidRegister)
    return failure();
  auto encodePlan = [&](ArrayRef<uint64_t> words) {
    SmallVector<uint8_t> bytes;
    for (uint64_t word : words)
      append64(bytes, word);
    return emitBytesConstant(plan, bytes);
  };
  requiresContainerBitstreamFeature = true;
  if (failed(emitIntrinsicRegisters(plan, kIntrinsicAggregateExportBitstream,
                                    {destination, encodePlan(*exportPlan)},
                                    {packed})) ||
      failed(emitIntrinsicRegisters(plan, kIntrinsicAggregateImportBitstream,
                                    {packed, encodePlan(*importPlan)},
                                    {destination})))
    return failure();
  return success();
}

LogicalResult Encoder::encodeLogicBinary(FunctionPlan &plan,
                                         sim::SimLogicBinaryOp op) {
  uint16_t opcode = 0;
  bool invert = false;
  switch (op.getKind()) {
  case sim::BinaryKind::Add:
    opcode = Add;
    break;
  case sim::BinaryKind::Sub:
    opcode = Sub;
    break;
  case sim::BinaryKind::Mul:
    opcode = Mul;
    break;
  case sim::BinaryKind::UDiv:
    opcode = UDiv;
    break;
  case sim::BinaryKind::SDiv:
    opcode = SDiv;
    break;
  case sim::BinaryKind::UMod:
    opcode = URem;
    break;
  case sim::BinaryKind::SMod:
    opcode = SRem;
    break;
  case sim::BinaryKind::And:
    opcode = And;
    break;
  case sim::BinaryKind::Or:
    opcode = Or;
    break;
  case sim::BinaryKind::Xor:
    opcode = Xor;
    break;
  case sim::BinaryKind::Xnor:
    opcode = Xor;
    invert = true;
    break;
  }
  emit({opcode, 0, reg(plan, op.getResult()), reg(plan, op.getLhs()),
        reg(plan, op.getRhs())});
  if (invert)
    emit({Not, 0, reg(plan, op.getResult()), reg(plan, op.getResult())});
  return success();
}

LogicalResult Encoder::encodeLogicPower(FunctionPlan &plan,
                                        sim::SimLogicPowerOp op) {
  emit({Power, 0, reg(plan, op.getResult()), reg(plan, op.getBase()),
        reg(plan, op.getExponent())});
  return success();
}

LogicalResult Encoder::encodeLogicCompare(FunctionPlan &plan,
                                          sim::SimLogicCompareOp op) {
  static constexpr uint16_t map[] = {
      TALOS_RT_DB_CMP_EQ,       TALOS_RT_DB_CMP_NE,
      TALOS_RT_DB_CMP_CASE_EQ,  TALOS_RT_DB_CMP_CASE_NE,
      TALOS_RT_DB_CMP_ULT,      TALOS_RT_DB_CMP_ULE,
      TALOS_RT_DB_CMP_UGT,      TALOS_RT_DB_CMP_UGE,
      TALOS_RT_DB_CMP_SLT,      TALOS_RT_DB_CMP_SLE,
      TALOS_RT_DB_CMP_SGT,      TALOS_RT_DB_CMP_SGE,
      TALOS_RT_DB_CMP_WILD_EQ,  TALOS_RT_DB_CMP_WILD_NE,
      TALOS_RT_DB_CMP_CASEZ_EQ, TALOS_RT_DB_CMP_CASEXZ_EQ};
  unsigned kind = static_cast<unsigned>(op.getKind());
  if (kind >= std::size(map))
    return op.emitOpError("invalid comparison kind");
  emit({Compare, map[kind], reg(plan, op.getResult()), reg(plan, op.getLhs()),
        reg(plan, op.getRhs())});
  return success();
}

LogicalResult Encoder::encodeConcat(FunctionPlan &plan,
                                    sim::SimLogicConcatOp op) {
  if (op.getInputs().empty())
    return op.emitOpError("empty concatenation");
  if (op.getInputs().size() == 1) {
    emit({Move, 0, reg(plan, op.getResult()), reg(plan, op.getInputs()[0])});
    return success();
  }
  Value left = op.getInputs()[0];
  uint32_t leftRegister = reg(plan, left);
  unsigned accumulatedWidth = cast<sim::LogicType>(left.getType()).getWidth();
  for (unsigned index = 1; index < op.getInputs().size(); ++index) {
    Value right = op.getInputs()[index];
    accumulatedWidth += cast<sim::LogicType>(right.getType()).getWidth();
    uint32_t destination;
    if (index + 1 == op.getInputs().size()) {
      destination = reg(plan, op.getResult());
    } else {
      destination = temporaryLike(
          plan, sim::LogicType::get(op.getContext(), accumulatedWidth),
          op.getResult());
      if (destination == kInvalidRegister)
        return failure();
    }
    emit({Concat, 0, destination, leftRegister, reg(plan, right)});
    leftRegister = destination;
  }
  return success();
}

LogicalResult Encoder::encodeReplicate(FunctionPlan &plan,
                                       sim::SimLogicReplicateOp op) {
  uint64_t count = op.getCount();
  if (count == 0)
    return op.emitOpError("zero replication count");
  emit({Replicate, 0, reg(plan, op.getResult()), reg(plan, op.getInput()), 0, 0,
        0, count});
  return success();
}

LogicalResult Encoder::encodeAggregateSplat(FunctionPlan &plan,
                                            sim::SimAggregateSplatOp op) {
  auto layout = sim::getSplatLayout(op);
  if (!layout)
    return op.emitOpError("invalid aggregate splat layout");
  uint64_t count = layout->count;
  uint64_t stride = layout->strideBits;
  uint32_t destination = reg(plan, op.getResult());
  uint32_t source = aggregateInputRegister(plan, op.getInput());
  if (destination == kInvalidRegister || source == kInvalidRegister)
    return op.emitOpError("aggregate splat has no bytecode register");
  // A handle word, such as an event, enters an aggregate's bits
  // only through a managed insert, as aggregate.construct puts it there.
  if (isAggregateHandleWord(plan.layouts[source])) {
    uint32_t word = temporary(plan, IntegerType::get(op.getContext(), 64));
    if (word == kInvalidRegister)
      return failure();
    emit({Constant, 0, word, 0, 0, 0, 0, addZeroConstant(plan.layouts[word])});
    emit({Insert, TALOS_RT_DB_AGGREGATE_MANAGED, word, word, source, 0, 0, 0});
    source = word;
  }
  Layout destinationLayout = plan.layouts[destination];
  Layout sourceLayout = plan.layouts[source];
  if ((sourceLayout.kind != Bits && sourceLayout.kind != Logic) ||
      destinationLayout.kind != sourceLayout.kind || sourceLayout.width == 0 ||
      stride < sourceLayout.width || stride > UINT32_MAX ||
      count > UINT32_MAX / stride || stride * count != destinationLayout.width)
    return op.emitOpError("aggregate splat has incompatible bytecode layouts");
  // The interpreter has a fast insert into one word, but no fast replication.
  if (destinationLayout.width <= 64) {
    emit({Constant, 0, destination, 0, 0, 0, 0,
          addZeroConstant(destinationLayout)});
    for (uint64_t index = 0; index != count; ++index)
      emit({Insert, 0, destination, destination, source, 0, 0, index * stride});
    return success();
  }
  if (stride != sourceLayout.width) {
    Type type = sourceLayout.kind == Logic
                    ? Type(sim::LogicType::get(op.getContext(), stride))
                    : Type(IntegerType::get(op.getContext(), stride));
    uint32_t padded = temporary(plan, type);
    if (padded == kInvalidRegister)
      return failure();
    emit({Extract, 0, padded, source, kInvalidRegister});
    source = padded;
  }
  emit({Replicate, 0, destination, source, 0, 0, 0, count});
  return success();
}

LogicalResult Encoder::encodeArrayCompare(FunctionPlan &plan,
                                          sim::SimArrayCompareOp op) {
  auto layout =
      sim::getArrayCompareLayout(op.getLhs().getType(), op.getRhs().getType());
  if (!layout)
    return op.emitOpError("invalid array comparison layout");
  uint32_t lhs = reg(plan, op.getLhs());
  uint32_t rhs = reg(plan, op.getRhs());
  uint32_t destination = reg(plan, op.getResult());
  if (lhs == kInvalidRegister || rhs == kInvalidRegister ||
      destination == kInvalidRegister)
    return op.emitOpError("array comparison has no bytecode register");
  uint16_t flag = op.getKind() == sim::CompareKind::CaseEq
                      ? TALOS_RT_DB_CMP_CASE_EQ
                      : TALOS_RT_DB_CMP_EQ;
  // The bits between the elements are no value and are not compared.
  uint32_t elementBits = 0;
  uint64_t strideBits = 0;
  if (layout->elementBits < layout->strideBits) {
    elementBits = static_cast<uint32_t>(layout->elementBits);
    strideBits = layout->strideBits;
  }
  emit({Compare, flag, destination, lhs, rhs, 0, elementBits, strideBits});
  return success();
}

uint32_t Encoder::aggregateInputRegister(FunctionPlan &plan, Value value) {
  uint32_t source = reg(plan, value);
  if (source == kInvalidRegister)
    return source;
  Layout layout = plan.layouts[source];
  if (layout.kind != Real32 && layout.kind != Real64)
    return source;
  uint32_t bits =
      temporary(plan, IntegerType::get(value.getContext(), layout.width));
  if (bits != kInvalidRegister)
    emit({Bitcast, 0, bits, source});
  return bits;
}

LogicalResult Encoder::encodeAggregateExtractTo(FunctionPlan &plan,
                                                Value result, Value input,
                                                uint32_t dynamicOffset,
                                                uint64_t staticOffset,
                                                Operation *anchor) {
  uint32_t destination = reg(plan, result);
  uint32_t source = reg(plan, input);
  if (destination == kInvalidRegister || source == kInvalidRegister)
    return anchor->emitOpError("aggregate result has no bytecode register");
  Layout layout = plan.layouts[destination];
  uint32_t extracted = destination;
  if (layout.kind == Real32 || layout.kind == Real64) {
    extracted =
        temporary(plan, IntegerType::get(result.getContext(), layout.width));
    if (extracted == kInvalidRegister)
      return anchor->emitOpError("cannot allocate aggregate bitcast register");
  }
  uint16_t flags =
      isAggregateHandleWord(layout) ? TALOS_RT_DB_AGGREGATE_MANAGED : 0;
  emit({Extract, flags, extracted, source, dynamicOffset, 0, 0, staticOffset});
  if (extracted != destination)
    emit({Bitcast, 0, destination, extracted});
  return normalizeAggregateRegister(plan, result);
}

FailureOr<uint32_t> Encoder::encodeArrayOffset(FunctionPlan &plan, Type array,
                                               Value indexValue,
                                               Operation *anchor) {
  int64_t left = 0, right = 0;
  bool packed = false;
  Type element;
  if (auto type = dyn_cast<sim::PackedArrayType>(array)) {
    left = type.getLeft();
    right = type.getRight();
    packed = true;
    element = type.getElementType();
  } else if (auto type = dyn_cast<sim::UnpackedArrayType>(array)) {
    left = type.getLeft();
    right = type.getRight();
    element = type.getElementType();
  } else {
    anchor->emitOpError("dynamic extraction requires a fixed array");
    return failure();
  }
  std::optional<uint64_t> span = sim::getArrayElementStorageStride(array);
  uint64_t count = sim::getAggregateNumElements(array);
  if (!span || count == 0) {
    anchor->emitOpError("array element has no fixed packed span");
    return failure();
  }

  MLIRContext *context = anchor->getContext();
  Type calculationType = containsLogic(indexValue.getType())
                             ? Type(sim::LogicType::get(context, 64))
                             : Type(IntegerType::get(context, 64));
  FailureOr<Layout> sourceLayout = getLayout(indexValue.getType());
  if (failed(sourceLayout)) {
    anchor->emitOpError("array index has no bytecode layout");
    return failure();
  }
  uint32_t index = temporary(plan, calculationType);
  uint32_t roundTrip = kInvalidRegister;
  uint32_t fits = kInvalidRegister;
  if (sourceLayout->width > 64) {
    // The whole-design proof may compact a known four-state index to a
    // one-plane bytecode register. Preserve that representation for the
    // widened round trip: it is compared directly with the original index,
    // and COMPARE requires representation-compatible inputs.
    roundTrip = temporaryLike(plan, indexValue.getType(), indexValue);
    fits = temporary(plan, IntegerType::get(context, 1));
  }
  uint32_t leftReg = temporary(plan, calculationType);
  uint32_t rightReg = temporary(plan, calculationType);
  uint32_t lower = temporary(plan, IntegerType::get(context, 1));
  uint32_t upper = temporary(plan, IntegerType::get(context, 1));
  uint32_t valid = temporary(plan, IntegerType::get(context, 1));
  uint32_t ordinal = temporary(plan, calculationType);
  uint32_t scalar = temporary(plan, calculationType);
  uint32_t offset = temporary(plan, calculationType);
  uint32_t invalid = temporary(plan, calculationType);
  if (index == kInvalidRegister || leftReg == kInvalidRegister ||
      rightReg == kInvalidRegister || lower == kInvalidRegister ||
      upper == kInvalidRegister || valid == kInvalidRegister ||
      ordinal == kInvalidRegister || scalar == kInvalidRegister ||
      offset == kInvalidRegister || invalid == kInvalidRegister ||
      (sourceLayout->width > 64 &&
       (roundTrip == kInvalidRegister || fits == kInvalidRegister)))
    return failure();
  emit({Extract, TALOS_RT_DB_EXTRACT_SIGN_EXTEND, index, reg(plan, indexValue),
        kInvalidRegister});
  if (sourceLayout->width > 64) {
    // Narrowing alone would turn an overflowing or high-plane-X index into
    // an apparently valid low 64-bit value. Require the original index to
    // equal a signed round trip through the runtime's i64 coordinate type.
    emit({Extract, TALOS_RT_DB_EXTRACT_SIGN_EXTEND, roundTrip, index,
          kInvalidRegister});
    emit({Compare, TALOS_RT_DB_CMP_EQ, fits, reg(plan, indexValue), roundTrip});
  }
  auto constant = [&](uint32_t destination, const APInt &value) {
    emit({Constant, 0, destination, 0, 0, 0, 0,
          addConstant(plan.layouts[destination], value)});
  };
  constant(leftReg, APInt(64, static_cast<uint64_t>(left), true));
  constant(rightReg, APInt(64, static_cast<uint64_t>(right), true));
  if (left >= right) {
    emit({Compare, TALOS_RT_DB_CMP_SLE, lower, index, leftReg});
    emit({Compare, TALOS_RT_DB_CMP_SGE, upper, index, rightReg});
    emit({Sub, 0, ordinal, leftReg, index});
  } else {
    emit({Compare, TALOS_RT_DB_CMP_SGE, lower, index, leftReg});
    emit({Compare, TALOS_RT_DB_CMP_SLE, upper, index, rightReg});
    emit({Sub, 0, ordinal, index, leftReg});
  }
  emit({And, 0, valid, lower, upper});
  if (sourceLayout->width > 64)
    emit({And, 0, valid, valid, fits});
  if (packed) {
    constant(scalar, APInt(64, count - 1));
    emit({Sub, 0, ordinal, scalar, ordinal});
  }
  constant(scalar, APInt(64, *span));
  emit({Mul, 0, offset, ordinal, scalar});
  constant(invalid, APInt(64, *simulationWidth(array)));
  emit({Select, TALOS_RT_DB_SELECT_BINARY, offset, offset, invalid, valid});
  return offset;
}

LogicalResult Encoder::encodeArrayExtract(FunctionPlan &plan,
                                          sim::SimArrayDynExtractOp op) {
  FailureOr<uint32_t> offset = encodeArrayOffset(
      plan, op.getInput().getType(), op.getIndex(), op.getOperation());
  if (failed(offset))
    return failure();
  return encodeAggregateExtractTo(plan, op.getResult(), op.getInput(), *offset,
                                  0, op.getOperation());
}

LogicalResult Encoder::encodeArrayInsert(FunctionPlan &plan,
                                         sim::SimArrayDynInsertOp op) {
  FailureOr<uint32_t> offset = encodeArrayOffset(
      plan, op.getInput().getType(), op.getIndex(), op.getOperation());
  if (failed(offset))
    return failure();
  uint32_t replacement = aggregateInputRegister(plan, op.getReplacement());
  if (replacement == kInvalidRegister)
    return op.emitOpError("array element has no bytecode word representation");
  uint8_t kind = plan.layouts[replacement].kind;
  uint16_t flags = TALOS_RT_DB_INSERT_DYNAMIC;
  if (isAggregateHandleWord(plan.layouts[replacement]))
    flags |= TALOS_RT_DB_AGGREGATE_MANAGED;
  else if (kind != Bits && kind != Logic)
    return op.emitOpError("array element has no bytecode word representation");
  // encodeArrayOffset resolves an invalid index to the array's own width, and
  // INSERT drops every bit that falls at or past that width. That is exactly
  // what IEEE 1800-2023 7.4.5 asks of a write through an invalid index: no
  // operation.
  emit({Insert, flags, reg(plan, op.getResult()), reg(plan, op.getInput()),
        replacement, *offset});
  return success();
}

LogicalResult Encoder::encodeUnionConstruct(FunctionPlan &plan,
                                            sim::SimUnionConstructOp op) {
  Type unionType = op.getResult().getType();
  std::optional<uint64_t> payloadSpan = unionPayloadSpan(unionType);
  std::optional<uint32_t> width = simulationWidth(unionType);
  auto selected = sim::getAggregateProvenanceSubelement(
      unionType, static_cast<unsigned>(op.getIndex()));
  if (!payloadSpan || !width || !selected || *payloadSpan > *width ||
      selected->first > *payloadSpan ||
      selected->second > *payloadSpan - selected->first)
    return op.emitOpError("union has no fixed packed representation");
  uint32_t destination = reg(plan, op.getResult());
  uint32_t value = aggregateInputRegister(plan, op.getValue());
  if (value == kInvalidRegister)
    return op.emitOpError("union member has no bytecode word representation");
  uint16_t flags = isAggregateHandleWord(plan.layouts[value])
                       ? TALOS_RT_DB_AGGREGATE_MANAGED
                       : 0;
  emit({Constant, 0, destination, 0, 0, 0, 0,
        addConstant(plan.layouts[destination], APInt(*width, 0))});
  emit({Insert, flags, destination, destination, value, 0, 0, selected->first});
  uint64_t tag = 0;
  unsigned tagBits = 0;
  if (auto packed = dyn_cast<sim::PackedUnionType>(unionType);
      packed && packed.getIsTagged()) {
    tag = op.getIndex();
    tagBits = packed.getTagBits();
  } else if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(unionType);
             unpacked && unpacked.getIsTagged()) {
    tag = static_cast<uint64_t>(op.getIndex()) + 1;
    tagBits = llvm::Log2_64_Ceil(
        static_cast<uint64_t>(sim::getAggregateNumElements(unionType)) + 1);
  }
  // The tag sits above the member bits. Insert it rather than OR it in, so
  // a Z bit of the member value stays Z.
  if (tagBits != 0) {
    if (*payloadSpan + tagBits > *width)
      return op.emitOpError("union has no room for its tag");
    uint32_t tagRegister = temporaryLike(
        plan, sim::LogicType::get(op.getContext(), tagBits), op.getResult());
    if (tagRegister == kInvalidRegister)
      return failure();
    emit({Constant, 0, tagRegister, 0, 0, 0, 0,
          addConstant(plan.layouts[tagRegister], APInt(tagBits, tag))});
    emit({Insert, 0, destination, destination, tagRegister, 0, 0,
          *payloadSpan});
  }
  return success();
}

LogicalResult Encoder::encodeUnionIsActive(FunctionPlan &plan,
                                           sim::SimUnionIsActiveOp op) {
  Type unionType = op.getInput().getType();
  std::optional<uint64_t> payloadSpan = unionPayloadSpan(unionType);
  if (!payloadSpan)
    return op.emitOpError("tagged union has no packed representation");
  unsigned tagBits = 0;
  uint64_t expected = 0;
  if (auto packed = dyn_cast<sim::PackedUnionType>(unionType)) {
    tagBits = packed.getTagBits();
    expected = op.getIndex();
  } else if (auto unpacked = dyn_cast<sim::UnpackedUnionType>(unionType)) {
    tagBits = llvm::Log2_64_Ceil(
        static_cast<uint64_t>(sim::getAggregateNumElements(unionType)) + 1);
    expected = static_cast<uint64_t>(op.getIndex()) + 1;
  }
  if (tagBits == 0) {
    uint32_t destination = reg(plan, op.getResult());
    emit({Constant, 0, destination, 0, 0, 0, 0,
          addConstant(plan.layouts[destination], APInt(1, 1))});
    return success();
  }
  Type tagType = sim::LogicType::get(op.getContext(), tagBits);
  uint32_t tag = temporaryLike(plan, tagType, op.getInput());
  uint32_t expectedTag = temporaryLike(plan, tagType, op.getInput());
  if (tag == kInvalidRegister || expectedTag == kInvalidRegister)
    return failure();
  emit({Extract, TALOS_RT_DB_EXTRACT_ZERO_EXTEND, tag, reg(plan, op.getInput()),
        kInvalidRegister, 0, 0, *payloadSpan});
  emit({Constant, 0, expectedTag, 0, 0, 0, 0,
        addConstant(plan.layouts[expectedTag], APInt(tagBits, expected))});
  emit({Compare, TALOS_RT_DB_CMP_CASE_EQ, reg(plan, op.getResult()), tag,
        expectedTag});
  return success();
}

LogicalResult
Encoder::encodeHandle(FunctionPlan &plan, Value result, uint64_t id,
                      const llvm::DenseMap<uint64_t, uint64_t> &offsets,
                      talos_rt_descriptor_kind kind) {
  auto found = offsets.find(id);
  if (found == offsets.end())
    return result.getDefiningOp()->emitOpError("unknown state descriptor");
  Type element;
  if (auto reference = dyn_cast<sim::RefType>(result.getType()))
    element = reference.getElementType();
  else if (auto net = dyn_cast<sim::NetType>(result.getType()))
    element = net.getElementType();
  else if (auto driver = dyn_cast<sim::DriverType>(result.getType()))
    element = driver.getElementType();
  else
    return result.getDefiningOp()->emitOpError("expected a state handle type");
  uint64_t width = *simulationWidth(element);
  emit({MakeHandle, 0, reg(plan, result), kind, static_cast<uint32_t>(width), 0,
        0, found->second});
  return success();
}

LogicalResult Encoder::encodeHandleOffsetRegister(FunctionPlan &plan,
                                                  Value result, Value input,
                                                  uint64_t offset,
                                                  uint32_t dynamic) {
  Type element;
  if (auto reference = dyn_cast<sim::RefType>(result.getType()))
    element = reference.getElementType();
  else if (auto net = dyn_cast<sim::NetType>(result.getType()))
    element = net.getElementType();
  else if (auto driver = dyn_cast<sim::DriverType>(result.getType()))
    element = driver.getElementType();
  else
    return result.getDefiningOp()->emitOpError(
        "view result is not a reference, net, or driver");
  std::optional<uint32_t> width = simulationWidth(element);
  if (!width)
    return result.getDefiningOp()->emitOpError(
        "view element has no fixed packed width");
  emit({HandleOffset, 0, reg(plan, result), reg(plan, input), dynamic, 0,
        *width, offset});
  return success();
}

LogicalResult Encoder::encodeHandleOffset(FunctionPlan &plan, Value result,
                                          Value input, uint64_t offset,
                                          Value dynamic) {
  return encodeHandleOffsetRegister(plan, result, input, offset,
                                    dynamic ? reg(plan, dynamic)
                                            : kInvalidRegister);
}

LogicalResult Encoder::encodeSubelementView(FunctionPlan &plan, Value result,
                                            Value input,
                                            ArrayRef<int64_t> indices,
                                            Operation *anchor) {
  Type type;
  if (auto reference = dyn_cast<sim::RefType>(input.getType()))
    type = reference.getElementType();
  else if (auto driver = dyn_cast<sim::DriverType>(input.getType()))
    type = driver.getElementType();
  else
    return anchor->emitOpError("subelement input is not a state view");
  uint64_t offset = 0;
  for (int64_t rawIndex : indices) {
    if (rawIndex < 0 ||
        static_cast<uint64_t>(rawIndex) >= sim::getAggregateNumElements(type))
      return anchor->emitOpError("subelement index is out of range");
    unsigned index = static_cast<unsigned>(rawIndex);
    auto subelement = sim::getAggregateProvenanceSubelement(type, index);
    if (!subelement ||
        subelement->first > std::numeric_limits<uint64_t>::max() - offset)
      return anchor->emitOpError("subelement path overflows packed offset");
    offset += subelement->first;
    type = sim::getAggregateElementType(type, index);
  }
  return encodeHandleOffsetRegister(plan, result, input, offset,
                                    kInvalidRegister);
}

LogicalResult Encoder::encodeArrayView(FunctionPlan &plan, Value result,
                                       Value input, Value index,
                                       Operation *anchor) {
  Type array;
  if (auto reference = dyn_cast<sim::RefType>(input.getType()))
    array = reference.getElementType();
  else if (auto driver = dyn_cast<sim::DriverType>(input.getType()))
    array = driver.getElementType();
  else
    return anchor->emitOpError("array view input is not a state view");
  FailureOr<uint32_t> offset = encodeArrayOffset(plan, array, index, anchor);
  if (failed(offset))
    return failure();
  return encodeHandleOffsetRegister(plan, result, input, 0, *offset);
}

void Encoder::emitFrameTransfer(FunctionPlan &plan, uint16_t opcode,
                                Value value, uint64_t offset,
                                uint32_t transferSize,
                                uint64_t secondaryOffset) {
  uint16_t kind = 0;
  uint32_t width = 0;
  Type type = value.getType();
  if (auto reference = dyn_cast<sim::RefType>(type)) {
    kind = 2;
    width = *simulationWidth(reference.getElementType());
  } else if (auto net = dyn_cast<sim::NetType>(type)) {
    kind = 3;
    width = *simulationWidth(net.getElementType());
  } else if (auto driver = dyn_cast<sim::DriverType>(type)) {
    kind = 4;
    width = *simulationWidth(driver.getElementType());
  } else if (isa<sim::EventType>(type)) {
    kind = 5;
  }
  uint32_t secondaryDisplacement =
      kind == 0 && secondaryOffset != UINT64_MAX
          ? static_cast<uint32_t>(secondaryOffset - offset)
          : 0;
  if (opcode == LoadFrame)
    emit({LoadFrame, kind, reg(plan, value), 0, secondaryDisplacement, 0,
          kind == 0 ? transferSize : width, offset});
  else
    emit({StoreFrame, kind, 0, reg(plan, value), secondaryDisplacement, 0,
          kind == 0 ? transferSize : width, offset});
}

} // namespace talos::bytecode
