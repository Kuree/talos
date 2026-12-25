//===- SimulationToRuntime.cpp - Lower simulation I/O to runtime calls ---===//

#include "talos/Conversion/SimulationToRuntime.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"

#include "talos/Conversion/SimulationToStandard.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/LiteralFormat.h"
#include "talos/Runtime/OutputItemFlags.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Pass/Pass.h"
#include "mlir/Transforms/DialectConversion.h"

#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringExtras.h"

using namespace mlir;

namespace talos {

#define GEN_PASS_DEF_CONVERTTALOSSIMTORUNTIMEPASS
#include "talos/Conversion/Passes.h.inc"

void addSimulationToRuntimeTypeConversions(TypeConverter &converter) {
  converter.addConversion([&converter](sim::BytesType type,
                                       SmallVectorImpl<Type> &results) {
    Type converted =
        converter.convertType(runtime::ByteSpanType::get(type.getContext()));
    if (!converted)
      return failure();
    results.push_back(converted);
    return success();
  });
}

namespace {

static Value iConstant(OpBuilder &builder, Location location, IntegerType type,
                       int64_t value) {
  return arith::ConstantOp::create(builder, location, type,
                                   builder.getIntegerAttr(type, value));
}

static Value runtimeContext(ConversionPatternRewriter &rewriter, Location loc,
                            Value context) {
  return sim::SimContextRuntimeOp::create(
      rewriter, loc, runtime::ContextType::get(rewriter.getContext()), context);
}

static Value descriptor(ConversionPatternRewriter &rewriter, Location loc,
                        Value bits) {
  return runtime::RTFileDescriptorFromBitsOp::create(
      rewriter, loc, runtime::FileDescriptorType::get(rewriter.getContext()),
      bits);
}

static Value descriptorBits(ConversionPatternRewriter &rewriter, Location loc,
                            Value value) {
  return runtime::RTFileDescriptorToBitsOp::create(
      rewriter, loc, rewriter.getI32Type(), value);
}

static Value statusIs(ConversionPatternRewriter &rewriter, Location loc,
                      Value status, runtime::StatusCode value) {
  return runtime::RTStatusIsOp::create(rewriter, loc, rewriter.getI1Type(),
                                       status, value);
}

static Value sentinel(ConversionPatternRewriter &rewriter, Location loc,
                      Value status, Value success, Value failure) {
  Value ok = statusIs(rewriter, loc, status, runtime::StatusCode::Ok);
  return arith::SelectOp::create(rewriter, loc, ok, success, failure);
}

static std::string displayScope(Operation *operation) {
  if (auto function = operation->getParentOfType<sim::SimFuncOp>()) {
    if (auto hierarchy = sim::get<sim::metadata::HierarchicalName>(function))
      return hierarchy.getValue().str();
    return function.getSymName().str();
  }
  if (auto function = operation->getParentOfType<func::FuncOp>()) {
    if (auto hierarchy = sim::get<sim::metadata::HierarchicalName>(function))
      return hierarchy.getValue().str();
    return function.getSymName().str();
  }
  return {};
}

template <typename Op> class SimIOConversion : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
};

template <typename Op, typename Adaptor>
static FailureOr<std::pair<Value, Value>>
buildOutputList(Op op, Adaptor &adaptor, ConversionPatternRewriter &rewriter) {
  Location loc = op.getLoc();
  SmallVector<Value> arguments;
  unsigned itemIndex = 0;
  for (int32_t flags : op.getItemFlags()) {
    if ((flags & TALOS_RT_OUTPUT_ITEM_OMITTED) != 0) {
      arguments.push_back(runtime::RTArgumentEmptyOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext())));
      continue;
    }
    if ((flags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0 &&
        (flags & (TALOS_RT_OUTPUT_ITEM_NET | TALOS_RT_OUTPUT_ITEM_CONTAINER)) ==
            0) {
      if (itemIndex + 1 >= op.getItems().size())
        return rewriter.notifyMatchFailure(
            op, "enum output item has no packed value and mnemonic");
      ValueRange converted = adaptor.getItems()[itemIndex];
      Type sourceType = op.getItems()[itemIndex++].getType();
      ValueRange convertedName = adaptor.getItems()[itemIndex];
      Type nameType = op.getItems()[itemIndex++].getType();
      if (!isa<IntegerType, sim::LogicType>(sourceType) ||
          converted.size() < 1 || converted.size() > 2 ||
          !isa<sim::StringType>(nameType) || convertedName.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "enum output item did not convert to packed value and string");
      Value unknown = converted.size() == 2 ? converted[1] : Value();
      arguments.push_back(runtime::RTArgumentEnumOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front(), unknown, convertedName.front(),
          (flags & TALOS_RT_OUTPUT_ITEM_SIGNED) != 0));
      continue;
    }
    if ((flags & TALOS_RT_OUTPUT_ITEM_NET) != 0) {
      if (itemIndex + 1 >= op.getItems().size())
        return rewriter.notifyMatchFailure(
            op, "net output item has no packed value and handle");
      ValueRange converted = adaptor.getItems()[itemIndex];
      Type sourceType = op.getItems()[itemIndex++].getType();
      Value name;
      if ((flags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0) {
        ValueRange convertedName = adaptor.getItems()[itemIndex++];
        if (convertedName.size() != 1 || itemIndex >= op.getItems().size())
          return rewriter.notifyMatchFailure(
              op, "net output item has no pattern string and handle");
        name = convertedName.front();
      }
      ValueRange convertedHandle = adaptor.getItems()[itemIndex];
      Type handleType = op.getItems()[itemIndex++].getType();
      if (!isa<IntegerType, sim::LogicType>(sourceType) ||
          converted.size() < 1 || converted.size() > 2 ||
          !isa<sim::NetType>(handleType) || convertedHandle.size() != 1 ||
          !convertedHandle.front().getType().isInteger(64))
        return rewriter.notifyMatchFailure(
            op,
            "net output item did not convert to packed value and i64 handle");
      Value unknown = converted.size() == 2 ? converted[1] : Value();
      if (::talos::schedule::has<::talos::schedule::Field::EvalDirectOutput>(
              op)) {
        arguments.push_back(runtime::RTArgumentPackedOp::create(
            rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
            converted.front(), unknown,
            (flags & TALOS_RT_OUTPUT_ITEM_SIGNED) != 0));
        continue;
      }
      if (!name)
        name = arith::ConstantIntOp::create(rewriter, loc, 0, 64);
      arguments.push_back(runtime::RTArgumentNetOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front(), unknown, name, convertedHandle.front(),
          (flags & TALOS_RT_OUTPUT_ITEM_SIGNED) != 0));
      continue;
    }
    if ((flags & TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE) != 0) {
      if (flags != TALOS_RT_OUTPUT_ITEM_RAW_AGGREGATE ||
          itemIndex + 2 >= op.getItems().size())
        return rewriter.notifyMatchFailure(
            op, "raw aggregate output item has malformed operands");
      SmallVector<Value, 3> strings;
      for (unsigned ordinal = 0; ordinal != 3; ++ordinal) {
        ValueRange converted = adaptor.getItems()[itemIndex];
        Type sourceType = op.getItems()[itemIndex++].getType();
        if (!isa<sim::StringType>(sourceType) || converted.size() != 1)
          return rewriter.notifyMatchFailure(
              op, "raw aggregate output item did not convert to strings");
        strings.push_back(converted.front());
      }
      arguments.push_back(runtime::RTArgumentRawAggregateOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          strings[0], strings[1], strings[2]));
      continue;
    }
    ValueRange converted = adaptor.getItems()[itemIndex];
    Type sourceType = op.getItems()[itemIndex++].getType();
    if (isa<sim::BytesType>(sourceType)) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "literal byte item did not convert 1:1");
      arguments.push_back(runtime::RTArgumentBytesOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front(), true,
          (flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0));
      continue;
    }
    if (isa<sim::StringType>(sourceType)) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "managed string output item did not convert 1:1");
      arguments.push_back(runtime::RTArgumentManagedStringOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front(),
          (flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0,
          (flags & TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT) != 0,
          (flags & TALOS_RT_OUTPUT_ITEM_STRING_LITERAL) != 0,
          (flags & TALOS_RT_OUTPUT_ITEM_PATTERN) != 0));
      continue;
    }
    if (isa<sim::DynamicArrayType, sim::QueueType, sim::AssocArrayType,
            sim::BoxType>(sourceType)) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "managed container output item did not convert 1:1");
      Value name;
      if ((flags & TALOS_RT_OUTPUT_ITEM_ENUM) != 0) {
        if (itemIndex == op.getItems().size() ||
            adaptor.getItems()[itemIndex].size() != 1)
          return rewriter.notifyMatchFailure(
              op, "managed container output item has no pattern string");
        name = adaptor.getItems()[itemIndex++].front();
      }
      arguments.push_back(runtime::RTArgumentManagedContainerOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front(), name, (flags & TALOS_RT_OUTPUT_ITEM_SIGNED) != 0,
          (flags & TALOS_RT_OUTPUT_ITEM_PATTERN) != 0));
      continue;
    }
    if (isa<sim::ClassHandleType>(sourceType)) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "class-handle output item did not convert 1:1");
      arguments.push_back(runtime::RTArgumentManagedObjectOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front()));
      continue;
    }
    if (isa<sim::VirtualInterfaceType>(sourceType)) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "virtual-interface output item did not convert 1:1");
      Value identity = converted.front();
      // The standalone I/O conversion intentionally keeps most simulation
      // value types stable. Project a still-typed handle to its stable scope
      // identity here; the full native pipeline has already converted it to
      // i64 and takes the other path.
      if (isa<sim::VirtualInterfaceType>(identity.getType()))
        identity = sim::SimVirtualInterfaceScopeOp::create(
            rewriter, loc, rewriter.getI64Type(), identity);
      if (!identity.getType().isInteger(64))
        return rewriter.notifyMatchFailure(
            op, "virtual-interface output item did not convert to i64");
      arguments.push_back(runtime::RTArgumentVirtualInterfaceOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          identity));
      continue;
    }
    if (isa<sim::ProcessType>(sourceType)) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "process output item did not convert 1:1");
      Value identity = converted.front();
      if (!identity.getType().isInteger(64))
        return rewriter.notifyMatchFailure(
            op, "process output item did not convert to i64");
      arguments.push_back(runtime::RTArgumentProcessOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          identity));
      continue;
    }
    if (sourceType.isF64()) {
      if (converted.size() != 1)
        return rewriter.notifyMatchFailure(
            op, "real output item did not convert 1:1");
      arguments.push_back(runtime::RTArgumentRealOp::create(
          rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
          converted.front(), (flags & TALOS_RT_OUTPUT_ITEM_REAL_TIME) != 0));
      continue;
    }
    if (converted.size() != 1 && converted.size() != 2)
      return rewriter.notifyMatchFailure(
          op, "packed output item must convert to one or two planes");
    Value unknown = converted.size() == 2 ? converted[1] : Value();
    arguments.push_back(runtime::RTArgumentPackedOp::create(
        rewriter, loc, runtime::ArgumentType::get(rewriter.getContext()),
        converted.front(), unknown,
        (flags & TALOS_RT_OUTPUT_ITEM_SIGNED) != 0));
  }
  Value array = runtime::RTArgumentArrayOp::create(
      rewriter, loc, runtime::ArgumentArrayType::get(rewriter.getContext()),
      arguments);
  std::string scope = op.getScope().value_or("").empty() ? displayScope(op)
                                                         : op.getScope()->str();
  Value environment = runtime::RTFormatEnvironmentOp::create(
      rewriter, loc, runtime::FormatEnvironmentType::get(rewriter.getContext()),
      scope, op.getLibraryCell().value_or(""), 0,
      op.getTimePrecision().value_or(0), "",
      op.getTimeMultiplier().value_or(1));
  return std::make_pair(array, environment);
}

class BytesConstantConversion final
    : public SimIOConversion<sim::SimBytesConstantOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimBytesConstantOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto type = runtime::ByteSpanType::get(rewriter.getContext());
    rewriter.replaceOpWithNewOp<runtime::RTBytesConstantOp>(op, type,
                                                            op.getValueAttr());
    return success();
  }
};

class TimeFormatConversion final
    : public SimIOConversion<sim::SimTimeFormatOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimTimeFormatOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value status = runtime::RTTimeFormatOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        adaptor.getUnits().front(), adaptor.getFractionDigits().front(),
        adaptor.getSuffix().front(), adaptor.getWidth().front());
    sim::SimStatusCheckOp::create(rewriter, loc, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class TimeScanScaleConversion final
    : public SimIOConversion<sim::SimTimeScanScaleOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimTimeScanScaleOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value multiplier =
        iConstant(rewriter, loc, rewriter.getI64Type(), op.getTimeMultiplier());
    Value precision =
        iConstant(rewriter, loc, rewriter.getI32Type(), op.getTimePrecision());
    rewriter.replaceOpWithNewOp<runtime::RTTimeScanScaleOp>(
        op, rewriter.getF64Type(),
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        adaptor.getInput().front(), multiplier, precision);
    return success();
  }
};

class DisplayConversion final : public SimIOConversion<sim::SimDisplayOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimDisplayOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    Value fd = descriptor(rewriter, loc, adaptor.getDescriptor().front());
    FailureOr<std::pair<Value, Value>> output =
        buildOutputList(op, adaptor, rewriter);
    if (failed(output))
      return failure();
    Value newline = iConstant(rewriter, loc, rewriter.getI1Type(),
                              op.getAppendNewline() ? 1 : 0);
    auto radix = static_cast<runtime::Radix>(op.getDefaultRadix());
    auto display = runtime::RTDisplayOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()), context,
        fd, newline, output->first, output->second, radix);
    if (::talos::schedule::has<::talos::schedule::Field::EvalDirectOutput>(op))
      ::talos::schedule::set<::talos::schedule::Field::EvalDirectOutput>(
          display, rewriter.getUnitAttr());
    sim::SimStatusCheckOp::create(rewriter, loc, display.getStatus());
    rewriter.eraseOp(op);
    return success();
  }
};

// IEEE 1800-2023 21.3.3 uses the designated format string for $sformatf.
// Preserve the field widths and X/Z digits specified by 21.2.1.2-3.
// When that literal accounts for the whole list, its field types and padding
// are known at lowering time. Dynamic formats, environment conversions, extra
// arguments and diagnostics continue through the complete output-list service.
static Value lowerLiteralFormat(
    sim::SimStringOutputFormatOp op,
    OpConversionPattern<sim::SimStringOutputFormatOp>::OneToNOpAdaptor &adaptor,
    ConversionPatternRewriter &rewriter) {
  namespace fmt = runtime::literal_format;
  ArrayRef<int32_t> flags = op.getItemFlags();
  // Amortize the separate field program over multiple substitutions. This
  // also keeps a single conversion (e.g. a file name) in its existing
  // native code and constant-data partition.
  if (flags.size() < 3 || flags.size() != op.getItems().size() ||
      flags.front() != TALOS_RT_OUTPUT_ITEM_DESIGNATED_FORMAT)
    return {};
  auto bytesAt = [&](unsigned index) -> std::optional<StringRef> {
    if (auto bytes =
            op.getItems()[index].getDefiningOp<sim::SimBytesConstantOp>())
      return bytes.getValue();
    ValueRange values = adaptor.getItems()[index];
    if (values.size() == 1)
      if (auto bytes =
              values.front().getDefiningOp<runtime::RTBytesConstantOp>())
        return bytes.getValue();
    return std::nullopt;
  };
  auto source = bytesAt(0);
  if (!source)
    return {};
  StringRef remaining = *source;
  SmallVector<Value> words;
  std::string fields, literal;
  auto flush = [&] {
    StringRef bytes(literal);
    while (!bytes.empty()) {
      unsigned size = std::min<size_t>(bytes.size(), fmt::MaxLiteral);
      fields.push_back(size);
      fields.append(bytes.data(), size);
      bytes = bytes.drop_front(size);
    }
    literal.clear();
  };
  unsigned index = 1;
  while (!remaining.empty()) {
    auto [text, conversion] = remaining.split('%');
    literal.append(text.data(), text.size());
    if (text.size() == remaining.size())
      break;
    remaining = conversion;
    if (remaining.consume_front("%")) {
      literal += '%';
      continue;
    }
    if (index >= flags.size() ||
        (flags[index] &
         ~(TALOS_RT_OUTPUT_ITEM_SIGNED | TALOS_RT_OUTPUT_ITEM_STRING)))
      return {};
    bool left = remaining.consume_front("-");
    bool zero = remaining.consume_front("0");
    unsigned width = fmt::DefaultWidth;
    if (!remaining.empty() && llvm::isDigit(remaining.front())) {
      if (remaining.consumeInteger(10, width) || width >= fmt::DefaultWidth)
        return {};
    }
    if (remaining.empty())
      return {};
    unsigned kind;
    switch (llvm::toLower(remaining.front())) {
    case 'b':
      kind = fmt::Binary;
      break;
    case 'o':
      kind = fmt::Octal;
      break;
    case 'd':
      kind = fmt::Decimal;
      break;
    case 'x':
    case 'h':
      kind = fmt::Hex;
      break;
    case 's':
      kind = fmt::String;
      break;
    default:
      return {};
    }
    remaining = remaining.drop_front();
    if (kind == fmt::String) {
      if (auto bytes = bytesAt(index)) {
        StringRef text = zero ? bytes->ltrim(StringRef("\0", 1)) : *bytes;
        size_t padding = width != fmt::DefaultWidth && width > text.size()
                             ? width - text.size()
                             : 0;
        if (!left)
          literal.append(padding, ' ');
        for (char byte : text)
          literal.push_back(byte ? byte : ' ');
        if (left)
          literal.append(padding, ' ');
        ++index;
        continue;
      }
    } else if (zero && width == fmt::DefaultWidth) {
      width = 0;
    }
    Type type = op.getItems()[index].getType();
    ValueRange planes = adaptor.getItems()[index];
    uint8_t tag = fmt::Field | kind;
    if (left)
      tag |= fmt::Left;
    if (zero && kind == fmt::String)
      tag |= fmt::TrimString;
    unsigned bits = 0;
    if (isa<sim::StringType>(type)) {
      if (kind != fmt::String || planes.size() != 1 ||
          !planes[0].getType().isInteger(64))
        return {};
      words.push_back(planes[0]);
    } else {
      if (!isa<sim::LogicType, IntegerType>(type) || planes.empty() ||
          planes.size() > 2)
        return {};
      auto packed = dyn_cast<IntegerType>(planes[0].getType());
      if (!packed || packed.getWidth() > 64 ||
          (planes.size() == 2 && planes[1].getType() != packed))
        return {};
      bits = packed.getWidth();
      if (flags[index] & TALOS_RT_OUTPUT_ITEM_SIGNED)
        tag |= fmt::Signed;
      words.push_back(planes[0]);
      if (planes.size() == 2 && !matchPattern(planes[1], m_Zero())) {
        tag |= fmt::Unknown;
        words.push_back(planes[1]);
      }
    }
    flush();
    fields.push_back(tag);
    fields.push_back(bits);
    fields.push_back(width);
    ++index;
  }
  if (index != flags.size())
    return {};
  flush();
  Location loc = op.getLoc();
  Type i64 = rewriter.getI64Type();
  for (Value &word : words)
    if (word.getType() != i64)
      word = arith::ExtUIOp::create(rewriter, loc, i64, word);
  auto fieldsValue = runtime::RTBytesConstantOp::create(
      rewriter, loc, runtime::ByteSpanType::get(rewriter.getContext()), fields);
  auto call = runtime::RTStringOutputFieldsOp::create(
      rewriter, loc, runtime::StatusType::get(rewriter.getContext()), i64,
      runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()), fieldsValue,
      words);
  sim::SimStatusCheckOp::create(rewriter, loc, call.getStatus());
  return call.getString();
}

class StringOutputFormatConversion final
    : public SimIOConversion<sim::SimStringOutputFormatOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimStringOutputFormatOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Type resultType = getTypeConverter()->convertType(op.getResult().getType());
    if (!resultType)
      return failure();
    if (resultType.isInteger(64))
      if (Value result = lowerLiteralFormat(op, adaptor, rewriter)) {
        rewriter.replaceOp(op, result);
        return success();
      }
    FailureOr<std::pair<Value, Value>> output =
        buildOutputList(op, adaptor, rewriter);
    if (failed(output))
      return failure();
    auto call = runtime::RTStringOutputFormatOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()), resultType},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        output->first, output->second,
        static_cast<runtime::Radix>(op.getDefaultRadix()));
    sim::SimStatusCheckOp::create(rewriter, loc, call.getStatus());
    rewriter.replaceOp(op, call.getString());
    return success();
  }
};

template <typename Op, typename RuntimeOp>
class TerminationConversion final : public SimIOConversion<Op> {
public:
  using SimIOConversion<Op>::SimIOConversion;

  LogicalResult
  matchAndRewrite(Op op, typename SimIOConversion<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    Value status = RuntimeOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()), context,
        adaptor.getVerbosity().front());
    sim::SimStatusCheckOp::create(rewriter, loc, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class TerminationRequestedConversion final
    : public SimIOConversion<sim::SimTerminationRequestedOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimTerminationRequestedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Value context =
        runtimeContext(rewriter, op.getLoc(), adaptor.getExecutionContext().front());
    rewriter.replaceOpWithNewOp<runtime::RTTerminationRequestedOp>(
        op, rewriter.getI1Type(), context);
    return success();
  }
};

class ProgramOwnedConversion final
    : public SimIOConversion<sim::SimProgramOwnedOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimProgramOwnedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Value context =
        runtimeContext(rewriter, op.getLoc(), adaptor.getExecutionContext().front());
    rewriter.replaceOpWithNewOp<runtime::RTProgramOwnedOp>(
        op, rewriter.getI1Type(), context);
    return success();
  }
};

class ProgramExitConversion final
    : public SimIOConversion<sim::SimProgramExitOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimProgramExitOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    Value status = runtime::RTProgramExitOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        context);
    // IEEE 1800-2023 24.7: $exit also kills the thread running it, which
    // then ends without a failure, as after a kill of itself (9.7).
    auto check = sim::SimStatusCheckOp::create(rewriter, loc, status);
    check.setCallerKill(true);
    rewriter.eraseOp(op);
    return success();
  }
};

class ErrorConversion final : public SimIOConversion<sim::SimErrorOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimErrorOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value status = runtime::RTErrorOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()));
    sim::SimStatusCheckOp::create(rewriter, loc, status);
    rewriter.eraseOp(op);
    return success();
  }
};

template <typename SimOp, typename RuntimeOp>
class PublicationBatchConversion final : public SimIOConversion<SimOp> {
public:
  using SimIOConversion<SimOp>::SimIOConversion;

  LogicalResult
  matchAndRewrite(SimOp op,
                  typename SimIOConversion<SimOp>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value status = RuntimeOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()));
    sim::SimStatusCheckOp::create(rewriter, loc, status);
    rewriter.eraseOp(op);
    return success();
  }
};

template <typename Op, typename RuntimeOp>
class SchedulerQueryConversion final : public SimIOConversion<Op> {
public:
  using SimIOConversion<Op>::SimIOConversion;
  using typename SimIOConversion<Op>::OneToNOpAdaptor;

  LogicalResult
  matchAndRewrite(Op op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Value context =
        runtimeContext(rewriter, op.getLoc(), adaptor.getExecutionContext().front());
    rewriter.replaceOpWithNewOp<RuntimeOp>(op, rewriter.getI64Type(), context);
    return success();
  }
};

template <typename Op, typename RuntimeOp>
class OpenConversion final : public SimIOConversion<Op> {
public:
  using SimIOConversion<Op>::SimIOConversion;

  LogicalResult
  matchAndRewrite(Op op, typename SimIOConversion<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    SmallVector<Value> operands{context, adaptor.getPath().front()};
    if constexpr (std::is_same_v<Op, sim::SimFileOpenOp>)
      operands.push_back(adaptor.getMode().front());
    auto call = RuntimeOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  runtime::FileDescriptorType::get(rewriter.getContext())},
        operands);
    Value bits = descriptorBits(rewriter, loc, call.getDescriptor());
    Value zero = iConstant(rewriter, loc, rewriter.getI32Type(), 0);
    rewriter.replaceOp(op,
                       sentinel(rewriter, loc, call.getStatus(), bits, zero));
    return success();
  }
};

template <typename Op, typename RuntimeOp>
class DescriptorStatusConversion final : public SimIOConversion<Op> {
public:
  using SimIOConversion<Op>::SimIOConversion;

  LogicalResult
  matchAndRewrite(Op op, typename SimIOConversion<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    Value fd = descriptor(rewriter, loc, adaptor.getDescriptor().front());
    Value status = RuntimeOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()), context,
        fd);
    Value zero = iConstant(rewriter, loc, rewriter.getI32Type(), 0);
    Value eof = iConstant(rewriter, loc, rewriter.getI32Type(), -1);
    rewriter.replaceOp(op, sentinel(rewriter, loc, status, zero, eof));
    return success();
  }
};

template <typename Op, typename RuntimeOp, bool checkStatus = true>
class DescriptorTaskConversion final : public SimIOConversion<Op> {
public:
  using SimIOConversion<Op>::SimIOConversion;

  LogicalResult
  matchAndRewrite(Op op, typename SimIOConversion<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    Value fd = descriptor(rewriter, loc, adaptor.getDescriptor().front());
    Value status = RuntimeOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()), context,
        fd);
    if constexpr (checkStatus)
      sim::SimStatusCheckOp::create(rewriter, loc, status);
    rewriter.eraseOp(op);
    return success();
  }
};

// The dump family is a set of void tasks whose operands map one to one onto
// the runtime call, so one pattern covers all of them.
template <typename Op, typename RuntimeOp>
class DumpTaskConversion final : public SimIOConversion<Op> {
public:
  using SimIOConversion<Op>::SimIOConversion;

  LogicalResult
  matchAndRewrite(Op op, typename SimIOConversion<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = runtimeContext(rewriter, loc, adaptor.getExecutionContext().front());
    SmallVector<Value> operands{context};
    if constexpr (std::is_same_v<Op, sim::SimDumpOpenOp>)
      operands.push_back(adaptor.getPath().front());
    else if constexpr (std::is_same_v<Op, sim::SimDumpTimescaleOp>)
      operands.push_back(adaptor.getExponent().front());
    else if constexpr (std::is_same_v<Op, sim::SimDumpVarsOp>) {
      operands.push_back(adaptor.getLevels().front());
      operands.push_back(adaptor.getScope().front());
    } else if constexpr (std::is_same_v<Op, sim::SimDumpLimitOp>)
      operands.push_back(adaptor.getBytes().front());
    else if constexpr (std::is_same_v<Op, sim::SimDumpControlOp>)
      operands.push_back(iConstant(rewriter, loc, rewriter.getI32Type(),
                                   op.getEnabled() ? 1 : 0));
    Value status = RuntimeOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        operands);
    sim::SimStatusCheckOp::create(rewriter, loc, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class GetcConversion final : public SimIOConversion<sim::SimFileGetcOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileGetcOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto call = runtime::RTFileGetcOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  rewriter.getI8Type()},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()));
    Value byte = arith::ExtUIOp::create(rewriter, loc, rewriter.getI32Type(),
                                        call.getByte());
    Value eof = iConstant(rewriter, loc, rewriter.getI32Type(), -1);
    rewriter.replaceOp(op,
                       sentinel(rewriter, loc, call.getStatus(), byte, eof));
    return success();
  }
};

class UngetcConversion final : public SimIOConversion<sim::SimFileUngetcOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileUngetcOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value byte = adaptor.getByte().front();
    Value narrowed =
        arith::TruncIOp::create(rewriter, loc, rewriter.getI8Type(), byte);
    Value status = runtime::RTFileUngetcOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()), narrowed);
    Value zero = iConstant(rewriter, loc, rewriter.getI32Type(), 0);
    Value eof = iConstant(rewriter, loc, rewriter.getI32Type(), -1);
    rewriter.replaceOp(op, sentinel(rewriter, loc, status, zero, eof));
    return success();
  }
};

class GetlineConversion final : public SimIOConversion<sim::SimFileGetlineOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileGetlineOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    unsigned width = cast<IntegerType>(op.getData().getType()).getWidth();
    // IEEE 1800 excludes a most-significant partial byte when determining a
    // packed $fgets destination's capacity.
    uint64_t maxBytes = width / 8;
    Value limit = iConstant(rewriter, loc, rewriter.getI64Type(), maxBytes);
    auto call = runtime::RTFileGetlineOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  runtime::BufferType::get(rewriter.getContext())},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()), limit);
    Value count = runtime::RTBytesSizeOp::create(
        rewriter, loc, rewriter.getI64Type(), call.getLine());
    Value packed = runtime::RTPackedFromBytesOp::create(
        rewriter, loc, op.getData().getType(), call.getLine(), count, false,
        false);
    runtime::RTBufferReleaseOp::create(rewriter, loc, call.getLine());
    Value count32 =
        arith::TruncIOp::create(rewriter, loc, rewriter.getI32Type(), count);
    Value zero = iConstant(rewriter, loc, rewriter.getI32Type(), 0);
    Value result = sentinel(rewriter, loc, call.getStatus(), count32, zero);
    rewriter.replaceOp(op, ValueRange{packed, result});
    return success();
  }
};

class ReadPackedConversion final
    : public SimIOConversion<sim::SimFileReadPackedOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileReadPackedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    unsigned width = cast<IntegerType>(op.getData().getType()).getWidth();
    uint64_t maxBytes = (static_cast<uint64_t>(width) + 7) / 8;
    Value scratch = runtime::RTScratchOp::create(
        rewriter, loc, runtime::MutableByteSpanType::get(rewriter.getContext()),
        maxBytes);
    auto call = runtime::RTFileReadOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  rewriter.getI64Type()},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()), scratch);
    Value packed = runtime::RTPackedFromBytesOp::create(
        rewriter, loc, op.getData().getType(), scratch, call.getRead(), true,
        false);
    Value count = arith::TruncIOp::create(rewriter, loc, rewriter.getI32Type(),
                                          call.getRead());
    Value zero = iConstant(rewriter, loc, rewriter.getI32Type(), 0);
    Value result = sentinel(rewriter, loc, call.getStatus(), count, zero);
    rewriter.replaceOp(op, ValueRange{packed, result});
    return success();
  }
};

class ReadMemTokenConversion final
    : public SimIOConversion<sim::SimFileReadMemTokenOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileReadMemTokenOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto logicType = op.getData().getType();
    auto packedType =
        IntegerType::get(rewriter.getContext(), logicType.getWidth());
    uint64_t byteSize = (static_cast<uint64_t>(packedType.getWidth()) + 7) / 8;
    auto mutableBytes =
        runtime::MutableByteSpanType::get(rewriter.getContext());
    Value valueScratch =
        runtime::RTScratchOp::create(rewriter, loc, mutableBytes, byteSize);
    Value unknownScratch =
        runtime::RTScratchOp::create(rewriter, loc, mutableBytes, byteSize);
    Value radix = iConstant(rewriter, loc, rewriter.getI32Type(),
                            static_cast<uint32_t>(op.getRadix()));
    Value bitWidth =
        iConstant(rewriter, loc, rewriter.getI64Type(), packedType.getWidth());
    auto call = runtime::RTFileReadMemTokenOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  rewriter.getI32Type(), rewriter.getI64Type()},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()), radix,
        bitWidth, valueScratch, unknownScratch);
    sim::SimStatusCheckOp::create(rewriter, loc, call.getStatus());
    Value count = iConstant(rewriter, loc, rewriter.getI64Type(), byteSize);
    Value value = runtime::RTPackedFromBytesOp::create(
        rewriter, loc, packedType, valueScratch, count, false, true);
    Value unknown = runtime::RTPackedFromBytesOp::create(
        rewriter, loc, packedType, unknownScratch, count, false, true);
    // The four-state token data occupies two of the replacement values, so the
    // results have to be handed over grouped rather than flattened.
    rewriter.replaceOpWithMultiple(
        op, {{value, unknown}, {call.getKind()}, {call.getAddress()}});
    return success();
  }
};

class EofConversion final : public SimIOConversion<sim::SimFileEofOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileEofOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto call = runtime::RTFileEofOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  rewriter.getI32Type()},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()));
    // IEEE 1800-2017 21.3.6 has $feof return non-zero once end of file has been
    // detected and zero while more input may come. A descriptor that is not
    // open can never deliver a byte, so end of file is the answer for it too.
    Value closed = iConstant(rewriter, loc, rewriter.getI32Type(), 1);
    rewriter.replaceOp(
        op, sentinel(rewriter, loc, call.getStatus(), call.getIsEof(), closed));
    return success();
  }
};

class SeekConversion final : public SimIOConversion<sim::SimFileSeekOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileSeekOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value status = runtime::RTFileSeekOp::create(
        rewriter, loc, runtime::StatusType::get(rewriter.getContext()),
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()),
        adaptor.getOffset().front(), adaptor.getOrigin().front());
    Value zero = iConstant(rewriter, loc, rewriter.getI32Type(), 0);
    Value failure = iConstant(rewriter, loc, rewriter.getI32Type(), -1);
    rewriter.replaceOp(op, sentinel(rewriter, loc, status, zero, failure));
    return success();
  }
};

class TellConversion final : public SimIOConversion<sim::SimFileTellOp> {
public:
  using SimIOConversion::SimIOConversion;

  LogicalResult
  matchAndRewrite(sim::SimFileTellOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    auto call = runtime::RTFileTellOp::create(
        rewriter, loc,
        TypeRange{runtime::StatusType::get(rewriter.getContext()),
                  rewriter.getI64Type()},
        runtimeContext(rewriter, loc, adaptor.getExecutionContext().front()),
        descriptor(rewriter, loc, adaptor.getDescriptor().front()));
    Value failure = iConstant(rewriter, loc, rewriter.getI64Type(), -1);
    rewriter.replaceOp(op, sentinel(rewriter, loc, call.getStatus(),
                                    call.getOffset(), failure));
    return success();
  }
};

class ConvertTalosSimToRuntimePass final
    : public impl::ConvertTalosSimToRuntimePassBase<
          ConvertTalosSimToRuntimePass> {
public:
  void runOnOperation() override {
    MLIRContext &context = getContext();
    SimulationToStandardTypeConverter converter;
    addSimulationPackedAggregateTypeConversions(converter);
    addSimulationToRuntimeTypeConversions(converter);
    RewritePatternSet patterns(&context);
    populateSimulationToStandardPatterns(converter, patterns);
    populateSimulationPackedAggregateViewPatterns(converter, patterns);
    populateSimulationToRuntimePatterns(converter, patterns);

    ConversionTarget target(context);
    target.addIllegalOp<
        sim::SimBytesConstantOp, sim::SimTimeFormatOp, sim::SimTimeScanScaleOp,
        sim::SimFinishOp, sim::SimProgramExitOp, sim::SimStopOp,
        sim::SimFatalOp, sim::SimErrorOp, sim::SimPublicationBatchBeginOp,
        sim::SimPublicationBatchEndOp, sim::SimTerminationRequestedOp,
        sim::SimProgramOwnedOp, sim::SimTimeNowOp, sim::SimSchedulerCohortOp,
        sim::SimDisplayOp, sim::SimStringOutputFormatOp, sim::SimFileOpenMCDOp,
        sim::SimFileOpenOp, sim::SimFileCloseOp, sim::SimFileFlushOp,
        sim::SimFileGetcOp, sim::SimFileUngetcOp, sim::SimFileGetlineOp,
        sim::SimFileReadPackedOp, sim::SimFileReadMemTokenOp, sim::SimFileEofOp,
        sim::SimFileSeekOp, sim::SimFileTellOp, sim::SimFileRewindOp,
        sim::SimDumpOpenOp, sim::SimDumpTimescaleOp, sim::SimDumpVarsOp,
        sim::SimDumpAllOp, sim::SimDumpControlOp, sim::SimDumpLimitOp,
        sim::SimDumpFlushOp>();
    target.addLegalDialect<runtime::TalosRuntimeDialect, arith::ArithDialect>();
    target.addLegalOp<ModuleOp, sim::SimContextRuntimeOp,
                      sim::SimStatusCheckOp>();
    target.addDynamicallyLegalOp<func::FuncOp>([&](func::FuncOp function) {
      return converter.isSignatureLegal(function.getFunctionType()) &&
             converter.isLegal(&function.getBody());
    });
    target.markUnknownOpDynamicallyLegal(
        [&](Operation *operation) { return converter.isLegal(operation); });
    if (failed(applyPartialConversion(getOperation(), target,
                                      std::move(patterns))))
      signalPassFailure();
  }
};

} // namespace

void populateSimulationToRuntimePatterns(const TypeConverter &converter,
                                         RewritePatternSet &patterns) {
  MLIRContext *context = patterns.getContext();
  patterns.add<BytesConstantConversion, TimeFormatConversion,
               TimeScanScaleConversion, DisplayConversion,
               StringOutputFormatConversion, GetcConversion, UngetcConversion,
               GetlineConversion, ReadPackedConversion, ReadMemTokenConversion,
               EofConversion, SeekConversion, TellConversion>(converter,
                                                              context);
  patterns.add<TerminationConversion<sim::SimFinishOp, runtime::RTFinishOp>,
               TerminationConversion<sim::SimStopOp, runtime::RTStopOp>,
               TerminationConversion<sim::SimFatalOp, runtime::RTFatalOp>>(
      converter, context);
  patterns.add<ProgramExitConversion>(converter, context);
  patterns.add<
      ErrorConversion, TerminationRequestedConversion, ProgramOwnedConversion,
      SchedulerQueryConversion<sim::SimTimeNowOp, runtime::RTSchedulerTimeOp>,
      SchedulerQueryConversion<sim::SimSchedulerCohortOp,
                               runtime::RTSchedulerCohortOp>>(converter,
                                                              context);
  patterns.add<PublicationBatchConversion<sim::SimPublicationBatchBeginOp,
                                          runtime::RTPublicationBatchBeginOp>,
               PublicationBatchConversion<sim::SimPublicationBatchEndOp,
                                          runtime::RTPublicationBatchEndOp>>(
      converter, context);
  patterns.add<OpenConversion<sim::SimFileOpenMCDOp, runtime::RTFileOpenMCDOp>,
               OpenConversion<sim::SimFileOpenOp, runtime::RTFileOpenOp>,
               DescriptorTaskConversion<sim::SimFileCloseOp,
                                        runtime::RTFileCloseOp, false>,
               DescriptorTaskConversion<sim::SimFileFlushOp,
                                        runtime::RTFileFlushOp, false>,
               DescriptorStatusConversion<sim::SimFileRewindOp,
                                          runtime::RTFileRewindOp>>(converter,
                                                                    context);
  patterns.add<
      DumpTaskConversion<sim::SimDumpOpenOp, runtime::RTDumpOpenOp>,
      DumpTaskConversion<sim::SimDumpTimescaleOp, runtime::RTDumpTimescaleOp>,
      DumpTaskConversion<sim::SimDumpVarsOp, runtime::RTDumpVarsOp>,
      DumpTaskConversion<sim::SimDumpAllOp, runtime::RTDumpAllOp>,
      DumpTaskConversion<sim::SimDumpControlOp, runtime::RTDumpControlOp>,
      DumpTaskConversion<sim::SimDumpLimitOp, runtime::RTDumpLimitOp>,
      DumpTaskConversion<sim::SimDumpFlushOp, runtime::RTDumpFlushOp>>(
      converter, context);
}

} // namespace talos
