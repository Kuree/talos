//===- SimulationManagedStringLowering.cpp - Managed string patterns -===//

#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

#include <string>
#include <type_traits>

using namespace mlir;

namespace talos::detail {

namespace {

static Value finishStringAllocation(ConversionPatternRewriter &rewriter,
                                    Location location, Value context,
                                    Value status, Value output) {
  reportManagedStatus(rewriter, location, context, status);
  return LLVM::LoadOp::create(rewriter, location, rewriter.getI64Type(), output,
                              8);
}

class StringLiteralConversion final
    : public OpConversionPattern<sim::SimStringLiteralOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringLiteralOp op, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    StringRef bytes = op.getValue();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value data = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!bytes.empty()) {
      auto name = native::get<native::StringGlobal>(op);
      if (!name)
        return op.emitOpError("has no prepared native string global"),
               failure();
      data = LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                       name.getValue());
    }
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), rewriter.getI64Type()),
        output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StringCreate),
            ValueRange{lane, data,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), bytes.size()),
                       output})
            .getResult();
    rewriter.replaceOp(op, finishStringAllocation(rewriter, op.getLoc(),
                                                  context, status, output));
    return success();
  }
};

/// One runtime call stores every string member default into the value plane,
/// whose bit layout is the aggregate's packed provenance layout.
class AggregateCreateStringsConversion final
    : public OpConversionPattern<sim::SimAggregateCreateStringsOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimAggregateCreateStringsOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = op.getLoc();
    Type type = op.getResult().getType();
    std::optional<unsigned> width = nativeStateWidth(type);
    ValueRange planes = adaptor.getInput();
    if (!width || planes.empty())
      return failure();
    auto planeType = dyn_cast<IntegerType>(planes.front().getType());
    if (!planeType || planeType.getWidth() != *width)
      return failure();
    SmallVector<analysis::StringDefault> defaults;
    analysis::appendStringDefaults(type, 0, defaults);
    SmallVector<Value> results(planes.begin(), planes.end());
    if (!defaults.empty()) {
      SmallVector<uint64_t> words = analysis::encodeStringDefaults(defaults);
      SmallVector<int64_t> entries(words.begin(), words.end());
      Type i64 = rewriter.getI64Type();
      auto tableType = LLVM::LLVMArrayType::get(i64, entries.size());
      Value table = beginTemporary(rewriter, location, tableType, 8);
      LLVM::StoreOp::create(
          rewriter, location,
          LLVM::ConstantOp::create(rewriter, location, tableType,
                                   rewriter.getI64TensorAttr(entries)),
          table, 8);
      Value value = beginTemporary(rewriter, location, planeType, 8);
      LLVM::StoreOp::create(rewriter, location, planes.front(), value, 8);
      auto [context, lane] = managedContextAndLane(rewriter, location);
      uint64_t valueSize = (uint64_t{*width} + 7) / 8;
      Value status =
          LLVM::CallOp::create(
              rewriter, location, TypeRange{rewriter.getI32Type()},
              getNativeRuntimeCallee(rewriter.getContext(),
                                     NativeRuntimeEntry::StringsCreateAt),
              ValueRange{
                  lane, value, llvmConstant(rewriter, location, i64, valueSize),
                  table, llvmConstant(rewriter, location, i64, entries.size())})
              .getResult();
      reportManagedStatus(rewriter, location, context, status);
      results.front() =
          LLVM::LoadOp::create(rewriter, location, planeType, value, 8);
      endTemporary(rewriter, location, value);
      endTemporary(rewriter, location, table);
    }
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(op, replacements);
    return success();
  }
};

template <typename OpType>
class StringFromPackedConversion final : public OpConversionPattern<OpType> {
public:
  using OpConversionPattern<OpType>::OpConversionPattern;
  using Adaptor = typename OpConversionPattern<OpType>::OneToNOpAdaptor;
  LogicalResult
  matchAndRewrite(OpType op, Adaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    constexpr bool scanSource =
        std::is_same_v<OpType, sim::SimStringScanSourceOp>;
    Location loc = op.getLoc();
    Type input = op.getInput().getType();
    if constexpr (scanSource) {
      if (isa<sim::DynamicArrayType, sim::QueueType>(input)) {
        if (adaptor.getInput().size() != 1)
          return failure();
        auto [context, lane] = managedContextAndLane(rewriter, loc);
        Value container =
            managedObjectPointer(rewriter, loc, adaptor.getInput().front());
        Value output = entryAlloca(rewriter, loc, rewriter.getI64Type(), 1, 8);
        Value empty =
            LLVM::ZeroOp::create(rewriter, loc, rewriter.getI64Type());
        LLVM::StoreOp::create(rewriter, loc, empty, output, 8);
        auto callee = getNativeRuntimeCallee(
            rewriter.getContext(),
            NativeRuntimeEntry::StringScanSourceContainer);
        Value status = LLVM::CallOp::create(
                           rewriter, loc, TypeRange{rewriter.getI32Type()},
                           callee, ValueRange{lane, container, output})
                           .getResult();
        rewriter.replaceOp(
            op, finishStringAllocation(rewriter, loc, context, status, output));
        return success();
      }
    }
    constexpr auto entry = scanSource
                               ? NativeRuntimeEntry::StringScanSourcePacked
                               : NativeRuntimeEntry::StringFromPacked;
    std::optional<unsigned> width = sim::getPackedWidth(input);
    if (!width ||
        (adaptor.getInput().size() != 1 && adaptor.getInput().size() != 2))
      return failure();
    Type planeType = adaptor.getInput().front().getType();
    Value value = entryAlloca(rewriter, op.getLoc(), planeType, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getInput().front(),
                          value, 8);
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value unknown = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (adaptor.getInput().size() == 2) {
      unknown = entryAlloca(rewriter, op.getLoc(), planeType, 1, 8);
      LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getInput()[1],
                            unknown, 8);
    }
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), rewriter.getI64Type()),
        output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(), entry),
            ValueRange{lane, value, unknown,
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(), *width),
                       output})
            .getResult();
    rewriter.replaceOp(op, finishStringAllocation(rewriter, op.getLoc(),
                                                  context, status, output));
    return success();
  }
};

class StringToPackedConversion final
    : public OpConversionPattern<sim::SimStringToPackedOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringToPackedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto resultType = dyn_cast<IntegerType>(
        getTypeConverter()->convertType(op.getResult().getType()));
    if (!resultType || adaptor.getInput().size() != 1)
      return failure();
    Value output = entryAlloca(rewriter, op.getLoc(), resultType, 1, 8);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), resultType), output, 8);
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StringToPacked),
            ValueRange{adaptor.getInput().front(), output,
                       LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(),
                                    resultType.getWidth())})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), resultType, output, 8));
    return success();
  }
};

class StringToPackedExactConversion final
    : public OpConversionPattern<sim::SimStringToPackedExactOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringToPackedExactOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto resultType = dyn_cast<IntegerType>(
        getTypeConverter()->convertType(op.getResult().getType()));
    if (!resultType || resultType.getWidth() == 0 ||
        (resultType.getWidth() % 8) != 0 || adaptor.getInput().size() != 1)
      return failure();
    Value output = entryAlloca(rewriter, op.getLoc(), resultType, 1, 8);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), resultType), output, 8);
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StringToPacked),
            ValueRange{adaptor.getInput().front(), output,
                       LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer),
                       llvmConstant(rewriter, op.getLoc(),
                                    rewriter.getI64Type(),
                                    resultType.getWidth())})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value length = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{rewriter.getI64Type()},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::StringLength),
                       adaptor.getInput())
                       .getResult();
    Value expected = llvmConstant(rewriter, op.getLoc(), rewriter.getI64Type(),
                                  resultType.getWidth() / 8);
    Value matched = LLVM::ICmpOp::create(
        rewriter, op.getLoc(), LLVM::ICmpPredicate::eq, length, expected);
    Value packed =
        LLVM::LoadOp::create(rewriter, op.getLoc(), resultType, output, 8);
    rewriter.replaceOp(op, ValueRange{packed, matched});
    return success();
  }
};

class StringConcatConversion final
    : public OpConversionPattern<sim::SimStringConcatOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringConcatOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value spans = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!adaptor.getInputs().empty()) {
      spans = entryAlloca(rewriter, op.getLoc(), i64,
                          adaptor.getInputs().size(), 8);
      for (auto [index, input] : llvm::enumerate(adaptor.getInputs())) {
        if (input.size() != 1)
          return failure();
        LLVM::StoreOp::create(
            rewriter, op.getLoc(), input.front(),
            byteGEP(rewriter, op.getLoc(), spans, index * sizeof(uint64_t)), 8);
      }
    }
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value output = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StringConcatMany),
            ValueRange{lane, spans,
                       llvmConstant(rewriter, op.getLoc(), i64,
                                    adaptor.getInputs().size()),
                       output})
            .getResult();
    rewriter.replaceOp(op, finishStringAllocation(rewriter, op.getLoc(),
                                                  context, status, output));
    return success();
  }
};

template <typename Op>
class StringAllocatingCallConversion final : public OpConversionPattern<Op> {
public:
  StringAllocatingCallConversion(const TypeConverter &converter,
                                 MLIRContext *context, StringRef symbol)
      : OpConversionPattern<Op>(converter, context), symbol(symbol) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    SmallVector<Value> operands;
    for (ValueRange range : adaptor.getOperands()) {
      if (range.size() != 1)
        return failure();
      operands.push_back(range.front());
    }
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    operands.insert(operands.begin(), lane);
    if constexpr (std::is_same_v<Op, sim::SimStringPutcOp>)
      operands.back() = arith::ExtUIOp::create(
          rewriter, op.getLoc(), rewriter.getI32Type(), operands.back());
    if constexpr (std::is_same_v<Op, sim::SimStringCaseConvertOp>)
      operands.push_back(llvmConstant(rewriter, op.getLoc(),
                                      rewriter.getI32Type(),
                                      op.getToUpper() ? 1 : 0));
    if constexpr (std::is_same_v<Op, sim::SimStringFormatIntegerOp>) {
      operands.push_back(llvmConstant(rewriter, op.getLoc(),
                                      rewriter.getI32Type(),
                                      static_cast<uint32_t>(op.getRadix())));
      operands.push_back(llvmConstant(rewriter, op.getLoc(),
                                      rewriter.getI32Type(),
                                      op.getIsSigned() ? 1 : 0));
    }
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI64Type(), 1, 8);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), rewriter.getI64Type()),
        output, 8);
    operands.push_back(output);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), symbol), operands)
            .getResult();
    rewriter.replaceOp(op, finishStringAllocation(rewriter, op.getLoc(),
                                                  context, status, output));
    return success();
  }

private:
  std::string symbol;
};

class StringLengthConversion final
    : public OpConversionPattern<sim::SimStringLengthOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringLengthOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOp(
        op, LLVM::CallOp::create(
                rewriter, op.getLoc(), TypeRange{rewriter.getI64Type()},
                getNativeRuntimeCallee(rewriter.getContext(),
                                       NativeRuntimeEntry::StringLength),
                adaptor.getInput().front())
                .getResult());
    return success();
  }
};

class StringGetcConversion final
    : public OpConversionPattern<sim::SimStringGetcOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringGetcOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Value result =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StringGetc),
            ValueRange{adaptor.getInput().front(), adaptor.getIndex().front()})
            .getResult();
    rewriter.replaceOp(op,
                       arith::TruncIOp::create(rewriter, op.getLoc(),
                                               rewriter.getI8Type(), result));
    return success();
  }
};

class StringCompareConversion final
    : public OpConversionPattern<sim::SimStringCompareOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringCompareOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    StringRef symbol =
        op.getCaseInsensitive()
            ? getNativeRuntimeSymbol(
                  NativeRuntimeEntry::StringCompareInsensitive)
            : getNativeRuntimeSymbol(NativeRuntimeEntry::StringCompare);
    rewriter.replaceOp(
        op, LLVM::CallOp::create(
                rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
                SymbolRefAttr::get(rewriter.getContext(), symbol),
                ValueRange{adaptor.getLhs().front(), adaptor.getRhs().front()})
                .getResult());
    return success();
  }
};

template <typename Op>
class StringFileOpenConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value output =
        entryAlloca(rewriter, op.getLoc(), rewriter.getI32Type(), 1, 4);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), rewriter.getI32Type()),
        output, 4);
    SmallVector<Value> operands{context, adaptor.getPath().front()};
    StringRef symbol =
        getNativeRuntimeSymbol(NativeRuntimeEntry::FileOpenStringMcd);
    if constexpr (std::is_same_v<Op, sim::SimFileOpenStringOp>) {
      operands.push_back(adaptor.getMode().front());
      symbol = getNativeRuntimeSymbol(NativeRuntimeEntry::FileOpenString);
    }
    operands.push_back(output);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), symbol), operands)
            .getResult();
    Value descriptor = LLVM::LoadOp::create(rewriter, op.getLoc(),
                                            rewriter.getI32Type(), output, 4);
    Value ok = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(), 0));
    rewriter.replaceOp(op, arith::SelectOp::create(
                               rewriter, op.getLoc(), ok, descriptor,
                               LLVM::ZeroOp::create(rewriter, op.getLoc(),
                                                    rewriter.getI32Type())));
    return success();
  }
};

class SDFAnnotateConversion final
    : public OpConversionPattern<sim::SimSDFAnnotateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSDFAnnotateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto table = native::get<native::SdfTableGlobal>(op);
    auto size = native::get<native::SdfTableBytes>(op);
    if (!table || !size || adaptor.getPath().size() != 1 ||
        adaptor.getLogPath().size() != 1)
      return failure();
    Location loc = op.getLoc();
    auto [context, lane] = managedContextAndLane(rewriter, loc);
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value data =
        LLVM::AddressOfOp::create(rewriter, loc, pointer, table.getValue());
    Value bytes =
        llvmConstant(rewriter, loc, rewriter.getI64Type(), size.getInt());
    auto callee = getNativeRuntimeCallee(rewriter.getContext(),
                                         NativeRuntimeEntry::SDFAnnotate);
    Value status = LLVM::CallOp::create(
                       rewriter, loc, TypeRange{rewriter.getI32Type()}, callee,
                       ValueRange{context, lane, adaptor.getPath().front(),
                                  adaptor.getLogPath().front(), data, bytes})
                       .getResult();
    reportManagedStatus(rewriter, loc, context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class SDFAnnotationLogConversion final
    : public OpConversionPattern<sim::SimSDFAnnotationLogOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSDFAnnotationLogOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getPath().size() != 1 || adaptor.getEntries().size() != 1)
      return failure();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SDFAnnotationLog),
            ValueRange{context, adaptor.getPath().front(),
                       adaptor.getEntries().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class StringDumpOpenConversion final
    : public OpConversionPattern<sim::SimDumpOpenStringOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimDumpOpenStringOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::DumpOpenString),
            ValueRange{context, adaptor.getPath().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class StringDumpPortsConversion final
    : public OpConversionPattern<sim::SimDumpPortsOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimDumpPortsOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    // The call's scopes reach the runtime as one array of string words.
    Type i64 = rewriter.getI64Type();
    Value scopes =
        entryAlloca(rewriter, op.getLoc(), i64, adaptor.getScopes().size(), 8);
    for (auto [index, scope] : llvm::enumerate(adaptor.getScopes())) {
      if (scope.size() != 1)
        return failure();
      Value slot =
          byteGEP(rewriter, op.getLoc(), scopes, index * sizeof(uint64_t));
      LLVM::StoreOp::create(rewriter, op.getLoc(), scope.front(), slot, 8);
    }
    Value count =
        llvmConstant(rewriter, op.getLoc(), i64, adaptor.getScopes().size());
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::DumpPorts),
            ValueRange{context, adaptor.getPath().front(), scopes, count,
                       adaptor.getTimescaleExponent().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class StringDumpPortsControlConversion final
    : public OpConversionPattern<sim::SimDumpPortsControlOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimDumpPortsControlOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value action = llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(),
                                static_cast<uint32_t>(op.getAction()));
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::DumpPortsControl),
            ValueRange{context, adaptor.getPath().front(), action,
                       adaptor.getValue().front()})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.eraseOp(op);
    return success();
  }
};

class StringScanFieldConversion final
    : public OpConversionPattern<sim::SimStringScanFieldOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimStringScanFieldOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    StringRef prefix = op.getPrefix();
    Value prefixData = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!prefix.empty()) {
      auto name = native::get<native::ScanPrefixGlobal>(op);
      if (!name)
        return op.emitOpError("has no prepared native scan-prefix global"),
               failure();
      prefixData = LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                             name.getValue());
    }
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value fieldOutput = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value cursorOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value okOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          fieldOutput, 8);
    for (Value output : {cursorOutput, okOutput})
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                            output, 4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::StringScanField),
            ValueRange{
                lane, adaptor.getInput().front(), adaptor.getCursor().front(),
                prefixData,
                llvmConstant(rewriter, op.getLoc(), i64, prefix.size()),
                llvmConstant(rewriter, op.getLoc(), i32, op.getSpecifier()),
                llvmConstant(rewriter, op.getLoc(), i64, op.getWidth()),
                fieldOutput, cursorOutput, okOutput})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op,
        ValueRange{
            LLVM::LoadOp::create(rewriter, op.getLoc(), i64, fieldOutput, 8),
            LLVM::LoadOp::create(rewriter, op.getLoc(), i32, cursorOutput, 4),
            LLVM::LoadOp::create(rewriter, op.getLoc(), i32, okOutput, 4)});
    return success();
  }
};

template <typename Op, bool IsFile, bool IsSkip>
class RawScanConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    StringRef prefix = op.getPrefix();
    Value prefixData = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!prefix.empty()) {
      StringAttr name = IsFile ? native::get<native::FileScanPrefixGlobal>(op)
                               : native::get<native::ScanPrefixGlobal>(op);
      if (!name)
        return op.emitOpError("has no prepared native raw-scan prefix global"),
               failure();
      prefixData = LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                             name.getValue());
    }

    uint64_t bitWidth = 0;
    uint64_t rawSize = 0;
    uint64_t fourState = 0;
    uint64_t maxWidth = 0;
    if constexpr (IsSkip) {
      rawSize = op.getByteCount();
      maxWidth = rawSize;
    }
    Value valueOutput = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    Value unknownOutput = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    uint64_t packedSize = 0;
    Type packedType;
    if constexpr (!IsSkip) {
      auto logic = cast<sim::LogicType>(op.getData().getType());
      bitWidth = logic.getWidth();
      packedSize = (bitWidth + 7) / 8;
      fourState = op.getFourState() ? 1 : 0;
      maxWidth = op.getMaxWidth();
      rawSize = ((bitWidth + 31) / 32) * (fourState ? 8 : 4);
      packedType = IntegerType::get(rewriter.getContext(), bitWidth);
      valueOutput = entryAlloca(rewriter, op.getLoc(), packedType, 1, 8);
      unknownOutput = entryAlloca(rewriter, op.getLoc(), packedType, 1, 8);
      Value zero = LLVM::ZeroOp::create(rewriter, op.getLoc(), packedType);
      LLVM::StoreOp::create(rewriter, op.getLoc(), zero, valueOutput, 8);
      LLVM::StoreOp::create(rewriter, op.getLoc(), zero, unknownOutput, 8);
    }

    Value okOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                          okOutput, 4);
    SmallVector<Value> arguments;
    Value secondaryOutput;
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    if constexpr (IsFile) {
      Value eofOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                            eofOutput, 4);
      secondaryOutput = eofOutput;
      arguments = {context, adaptor.getDescriptor().front(),
                   adaptor.getEnabled().front(), prefixData};
    } else {
      Value cursorOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
      LLVM::StoreOp::create(rewriter, op.getLoc(), adaptor.getCursor().front(),
                            cursorOutput, 4);
      secondaryOutput = cursorOutput;
      arguments = {adaptor.getInput().front(), adaptor.getCursor().front(),
                   prefixData};
    }
    auto constant = [&](Type type, uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), type, value);
    };
    arguments.append({constant(i64, prefix.size()), constant(i64, rawSize),
                      constant(i64, bitWidth), constant(i32, fourState),
                      constant(i64, maxWidth), valueOutput,
                      constant(i64, packedSize), unknownOutput,
                      constant(i64, packedSize)});
    if constexpr (IsFile)
      arguments.append({okOutput, secondaryOutput});
    else
      arguments.append({secondaryOutput, okOutput});
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            SymbolRefAttr::get(
                rewriter.getContext(),
                IsFile ? getNativeRuntimeSymbol(NativeRuntimeEntry::FileScanRaw)
                       : getNativeRuntimeSymbol(
                             NativeRuntimeEntry::StringScanRaw)),
            arguments)
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    Value ok = LLVM::LoadOp::create(rewriter, op.getLoc(), i32, okOutput, 4);
    Value secondary =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, secondaryOutput, 4);
    if constexpr (IsSkip) {
      rewriter.replaceOp(op, IsFile ? ValueRange{ok, secondary}
                                    : ValueRange{secondary, ok});
    } else {
      SmallVector<Value> logic{LLVM::LoadOp::create(rewriter, op.getLoc(),
                                                    packedType, valueOutput, 8),
                               LLVM::LoadOp::create(rewriter, op.getLoc(),
                                                    packedType, unknownOutput,
                                                    8)};
      if constexpr (IsFile)
        rewriter.replaceOpWithMultiple(op, {logic, {ok}, {secondary}});
      else
        rewriter.replaceOpWithMultiple(op, {logic, {secondary}, {ok}});
    }
    return success();
  }
};

class FileScanFieldConversion final
    : public OpConversionPattern<sim::SimFileScanFieldOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimFileScanFieldOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getExecutionContext().size() != 1 ||
        adaptor.getDescriptor().size() != 1 || adaptor.getEnabled().size() != 1)
      return failure();
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    StringRef prefix = op.getPrefix();
    Value prefixData = LLVM::ZeroOp::create(rewriter, op.getLoc(), pointer);
    if (!prefix.empty()) {
      auto name = native::get<native::FileScanPrefixGlobal>(op);
      if (!name)
        return op.emitOpError("has no prepared native file-scan-prefix global"),
               failure();
      prefixData = LLVM::AddressOfOp::create(rewriter, op.getLoc(), pointer,
                                             name.getValue());
    }
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value fieldOutput = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value okOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value eofOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          fieldOutput, 8);
    for (Value output : {okOutput, eofOutput})
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                            output, 4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::FileScanField),
            ValueRange{
                context, lane, adaptor.getDescriptor().front(),
                adaptor.getEnabled().front(), prefixData,
                llvmConstant(rewriter, op.getLoc(), i64, prefix.size()),
                llvmConstant(rewriter, op.getLoc(), i32, op.getSpecifier()),
                llvmConstant(rewriter, op.getLoc(), i64, op.getWidth()),
                fieldOutput, okOutput, eofOutput})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op,
        ValueRange{
            LLVM::LoadOp::create(rewriter, op.getLoc(), i64, fieldOutput, 8),
            LLVM::LoadOp::create(rewriter, op.getLoc(), i32, okOutput, 4),
            LLVM::LoadOp::create(rewriter, op.getLoc(), i32, eofOutput, 4)});
    return success();
  }
};

class DynamicScanValidateConversion final
    : public OpConversionPattern<sim::SimScanDynamicValidateOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimScanDynamicValidateOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          adaptor.getPlanCursor().front(), output, 4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ScanDynamicValidate),
            ValueRange{
                context, adaptor.getFormat().front(),
                adaptor.getPlanCursor().front(),
                llvmConstant(rewriter, op.getLoc(), i32, op.getFile() ? 1 : 0),
                llvmConstant(rewriter, op.getLoc(), i32,
                             op.getFinalize() ? 1 : 0),
                llvmConstant(rewriter, op.getLoc(), i64,
                             op.getAllowedSpecifiers()),
                output})
            .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4));
    return success();
  }
};

template <typename Op, bool IsFile>
class DynamicScanConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Value fieldOutput = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          fieldOutput, 8);
    SmallVector<Value> scalarOutputs;
    for (unsigned index = 0; index != 4; ++index) {
      Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                            output, 4);
      scalarOutputs.push_back(output);
    }
    auto constant = [&](Type type, uint64_t value) {
      return llvmConstant(rewriter, op.getLoc(), type, value);
    };
    SmallVector<Value> arguments{context, lane};
    if constexpr (IsFile) {
      arguments.append(
          {adaptor.getDescriptor().front(), adaptor.getFormat().front(),
           adaptor.getPlanCursor().front(), adaptor.getEnabled().front()});
    } else {
      arguments.append({adaptor.getInput().front(), adaptor.getCursor().front(),
                        adaptor.getFormat().front(),
                        adaptor.getPlanCursor().front(),
                        adaptor.getEnabled().front()});
    }
    arguments.append({constant(i32, op.getFinalize() ? 1 : 0),
                      constant(i64, op.getAllowedSpecifiers()),
                      constant(i64, op.getRawTwoStateBytes()),
                      constant(i64, op.getRawFourStateBytes()), fieldOutput});
    if constexpr (!IsFile)
      arguments.push_back(scalarOutputs[0]);
    arguments.append({scalarOutputs[IsFile ? 0 : 1],
                      scalarOutputs[IsFile ? 1 : 2],
                      scalarOutputs[IsFile ? 2 : 3]});
    if constexpr (IsFile)
      arguments.push_back(scalarOutputs[3]);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{i32},
                       SymbolRefAttr::get(
                           rewriter.getContext(),
                           IsFile ? getNativeRuntimeSymbol(
                                        NativeRuntimeEntry::FileScanDynamic)
                                  : getNativeRuntimeSymbol(
                                        NativeRuntimeEntry::StringScanDynamic)),
                       arguments)
                       .getResult();
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    SmallVector<Value> results{
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, fieldOutput, 8)};
    for (Value output : scalarOutputs)
      results.push_back(
          LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4));
    rewriter.replaceOp(op, results);
    return success();
  }
};

class PlusargTestConversion final
    : public OpConversionPattern<sim::SimPlusargTestOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimPlusargTestOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                          output, 4);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{i32},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::PlusargTest),
                       ValueRange{context, adaptor.getName().front(), output})
                       .getResult();
    Value found = LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4);
    Value ok = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, 0));
    rewriter.replaceOp(op,
                       arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, found,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i32)));
    return success();
  }
};

class SystemConversion final : public OpConversionPattern<sim::SimSystemOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimSystemOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          llvmConstant(rewriter, op.getLoc(), i32, -1), output,
                          4);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::System),
            ValueRange{context, adaptor.getCommand().front(), output})
            .getResult();
    Value result = LLVM::LoadOp::create(rewriter, op.getLoc(), i32, output, 4);
    Value ok = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, 0));
    rewriter.replaceOp(op, arith::SelectOp::create(
                               rewriter, op.getLoc(), ok, result,
                               llvmConstant(rewriter, op.getLoc(), i32, -1)));
    return success();
  }
};

class PlusargValueConversion final
    : public OpConversionPattern<sim::SimPlusargValueOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimPlusargValueOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    Value tailOutput = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value foundOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          tailOutput, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                          foundOutput, 4);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{i32},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::PlusargValue),
                       ValueRange{context, lane, adaptor.getPrefix().front(),
                                  tailOutput, foundOutput})
                       .getResult();
    Value ok = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, 0));
    Value tail =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, tailOutput, 8);
    Value found =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, foundOutput, 4);
    rewriter.replaceOp(
        op, ValueRange{arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, tail,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i64)),
                       arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, found,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i32))});
    return success();
  }
};

class PlusargScanConversion final
    : public OpConversionPattern<sim::SimPlusargScanOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimPlusargScanOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    Value tailOutput = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value conversionOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    Value foundOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          tailOutput, 8);
    for (Value output : {conversionOutput, foundOutput})
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                            output, 4);
    Value status = LLVM::CallOp::create(
                       rewriter, op.getLoc(), TypeRange{i32},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::PlusargScan),
                       ValueRange{context, lane, adaptor.getFormat().front(),
                                  tailOutput, conversionOutput, foundOutput})
                       .getResult();
    Value ok = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, 0));
    Value tail =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, tailOutput, 8);
    Value conversion =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, conversionOutput, 4);
    Value found =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, foundOutput, 4);
    rewriter.replaceOp(
        op, ValueRange{arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, tail,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i64)),
                       arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, conversion,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i32)),
                       arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, found,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i32))});
    return success();
  }
};

// File queries that yield a managed string plus an i32 companion: the runtime
// entry point takes the descriptor and two output pointers, and both results
// fall back to zero when the call reports failure.
template <typename Op>
class StringFileQueryConversion final : public OpConversionPattern<Op> {
public:
  StringFileQueryConversion(const TypeConverter &converter,
                            MLIRContext *context, StringRef symbol)
      : OpConversionPattern<Op>(converter, context), symbol(symbol) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    Type i64 = rewriter.getI64Type();
    Type i32 = rewriter.getI32Type();
    Value stringOutput = entryAlloca(rewriter, op.getLoc(), i64, 1, 8);
    Value countOutput = entryAlloca(rewriter, op.getLoc(), i32, 1, 4);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i64),
                          stringOutput, 8);
    LLVM::StoreOp::create(rewriter, op.getLoc(),
                          LLVM::ZeroOp::create(rewriter, op.getLoc(), i32),
                          countOutput, 4);
    Value status =
        LLVM::CallOp::create(rewriter, op.getLoc(), TypeRange{i32},
                             SymbolRefAttr::get(rewriter.getContext(), symbol),
                             ValueRange{context, lane,
                                        adaptor.getDescriptor().front(),
                                        stringOutput, countOutput})
            .getResult();
    Value ok = arith::CmpIOp::create(
        rewriter, op.getLoc(), arith::CmpIPredicate::eq, status,
        llvmConstant(rewriter, op.getLoc(), i32, 0));
    Value string =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i64, stringOutput, 8);
    Value count =
        LLVM::LoadOp::create(rewriter, op.getLoc(), i32, countOutput, 4);
    rewriter.replaceOp(
        op, ValueRange{arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, string,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i64)),
                       arith::SelectOp::create(
                           rewriter, op.getLoc(), ok, count,
                           LLVM::ZeroOp::create(rewriter, op.getLoc(), i32))});
    return success();
  }

private:
  std::string symbol;
};

template <typename Op>
class StringParseConversion final : public OpConversionPattern<Op> {
public:
  StringParseConversion(const TypeConverter &converter, MLIRContext *context,
                        StringRef symbol)
      : OpConversionPattern<Op>(converter, context), symbol(symbol) {}

  LogicalResult
  matchAndRewrite(Op op,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Type resultType = std::is_same_v<Op, sim::SimStringParseIntegerOp>
                          ? Type(rewriter.getI64Type())
                          : Type(rewriter.getF64Type());
    Value output = entryAlloca(rewriter, op.getLoc(), resultType, 1, 8);
    LLVM::StoreOp::create(
        rewriter, op.getLoc(),
        LLVM::ZeroOp::create(rewriter, op.getLoc(), resultType), output, 8);
    SmallVector<Value> operands{adaptor.getInput().front()};
    if constexpr (std::is_same_v<Op, sim::SimStringParseIntegerOp>)
      operands.push_back(llvmConstant(rewriter, op.getLoc(),
                                      rewriter.getI32Type(),
                                      static_cast<uint32_t>(op.getRadix())));
    operands.push_back(output);
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), symbol), operands)
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    rewriter.replaceOp(
        op, LLVM::LoadOp::create(rewriter, op.getLoc(), resultType, output, 8));
    return success();
  }

private:
  std::string symbol;
};

class StringParseLogicConversion final
    : public OpConversionPattern<sim::SimStringParseLogicOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimStringParseLogicOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    SmallVector<Type> types;
    if (failed(
            getTypeConverter()->convertType(op.getResult().getType(), types)) ||
        types.size() != 2 || types[0] != types[1] ||
        adaptor.getInput().size() != 1)
      return failure();
    auto plane = dyn_cast<IntegerType>(types.front());
    if (!plane)
      return failure();
    uint64_t byteCount = (static_cast<uint64_t>(plane.getWidth()) + 7) / 8;
    Value valueOutput = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    Value unknownOutput = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    for (Value output : {valueOutput, unknownOutput})
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), plane),
                            output, 1);
    Type i64 = rewriter.getI64Type();
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::PlusargParseLogic),
            ValueRange{
                adaptor.getInput().front(),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(),
                             static_cast<uint32_t>(op.getRadix())),
                llvmConstant(rewriter, op.getLoc(), i64, plane.getWidth()),
                valueOutput,
                llvmConstant(rewriter, op.getLoc(), i64, byteCount),
                unknownOutput,
                llvmConstant(rewriter, op.getLoc(), i64, byteCount)})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    SmallVector<Value> result{
        LLVM::LoadOp::create(rewriter, op.getLoc(), plane, valueOutput, 1),
        LLVM::LoadOp::create(rewriter, op.getLoc(), plane, unknownOutput, 1)};
    rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{result});
    return success();
  }
};

class PlusargParseLogicConversion final
    : public OpConversionPattern<sim::SimPlusargParseLogicOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimPlusargParseLogicOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    SmallVector<Type> types;
    if (failed(
            getTypeConverter()->convertType(op.getResult().getType(), types)) ||
        types.size() != 2 || types[0] != types[1] ||
        adaptor.getInput().size() != 1)
      return failure();
    auto plane = dyn_cast<IntegerType>(types.front());
    if (!plane)
      return failure();
    uint64_t byteCount = (static_cast<uint64_t>(plane.getWidth()) + 7) / 8;
    Value valueOutput = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    Value unknownOutput = entryAlloca(rewriter, op.getLoc(), plane, 1, 1);
    for (Value output : {valueOutput, unknownOutput})
      LLVM::StoreOp::create(rewriter, op.getLoc(),
                            LLVM::ZeroOp::create(rewriter, op.getLoc(), plane),
                            output, 1);
    Type i64 = rewriter.getI64Type();
    Value status =
        LLVM::CallOp::create(
            rewriter, op.getLoc(), TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::PlusargParseLogic),
            ValueRange{
                adaptor.getInput().front(),
                llvmConstant(rewriter, op.getLoc(), rewriter.getI32Type(),
                             static_cast<uint32_t>(op.getRadix())),
                llvmConstant(rewriter, op.getLoc(), i64, plane.getWidth()),
                valueOutput,
                llvmConstant(rewriter, op.getLoc(), i64, byteCount),
                unknownOutput,
                llvmConstant(rewriter, op.getLoc(), i64, byteCount)})
            .getResult();
    auto [context, lane] = managedContextAndLane(rewriter, op.getLoc());
    (void)lane;
    reportManagedStatus(rewriter, op.getLoc(), context, status);
    SmallVector<Value> result{
        LLVM::LoadOp::create(rewriter, op.getLoc(), plane, valueOutput, 1),
        LLVM::LoadOp::create(rewriter, op.getLoc(), plane, unknownOutput, 1)};
    rewriter.replaceOpWithMultiple(op, ArrayRef<SmallVector<Value>>{result});
    return success();
  }
};

} // namespace

void populateManagedStringToLLVMConversionPatterns(RewritePatternSet &patterns,
                                                   TypeConverter &converter) {
  MLIRContext *context = patterns.getContext();
  patterns
      .add<StringLiteralConversion, AggregateCreateStringsConversion,
           StringFromPackedConversion<sim::SimStringFromPackedOp>,
           StringFromPackedConversion<sim::SimStringScanSourceOp>,
           StringToPackedConversion, StringToPackedExactConversion,
           StringConcatConversion, StringLengthConversion, StringGetcConversion,
           StringCompareConversion, StringScanFieldConversion,
           DynamicScanValidateConversion,
           DynamicScanConversion<sim::SimStringScanDynamicOp, false>,
           RawScanConversion<sim::SimStringScanRawOp, false, false>,
           RawScanConversion<sim::SimStringSkipRawOp, false, true>,
           FileScanFieldConversion,
           DynamicScanConversion<sim::SimFileScanDynamicOp, true>,
           RawScanConversion<sim::SimFileScanRawOp, true, false>,
           RawScanConversion<sim::SimFileSkipRawOp, true, true>,
           StringParseLogicConversion, PlusargParseLogicConversion,
           PlusargTestConversion, PlusargValueConversion, PlusargScanConversion,
           SystemConversion, StringDumpOpenConversion, SDFAnnotateConversion,
           SDFAnnotationLogConversion, StringDumpPortsConversion,
           StringDumpPortsControlConversion>(converter, context);
  patterns.add<StringFileOpenConversion<sim::SimFileOpenStringMCDOp>,
               StringFileOpenConversion<sim::SimFileOpenStringOp>>(converter,
                                                                   context);
  patterns.add<StringFileQueryConversion<sim::SimFileGetlineStringOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::FileGetlineString));
  patterns.add<StringFileQueryConversion<sim::SimFileErrorStringOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::FileErrorString));
  patterns.add<StringAllocatingCallConversion<sim::SimStringRepeatOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringRepeat));
  patterns.add<StringAllocatingCallConversion<sim::SimStringPutcOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringPutc));
  patterns.add<StringAllocatingCallConversion<sim::SimStringSubstrOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringSubstr));
  patterns.add<StringAllocatingCallConversion<sim::SimStringCaseConvertOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringCaseConvert));
  patterns.add<StringAllocatingCallConversion<sim::SimStringFormatIntegerOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringFormatInteger));
  patterns.add<StringAllocatingCallConversion<sim::SimStringFormatRealOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringFormatReal));
  patterns.add<StringParseConversion<sim::SimStringParseIntegerOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringParseInteger));
  patterns.add<StringParseConversion<sim::SimStringParseRealOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringParseReal));
  patterns.add<StringParseConversion<sim::SimStringParseRealConstantOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StringParseRealConstant));
  patterns.add<StringParseConversion<sim::SimPlusargParseRealOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::PlusargParseReal));
}

} // namespace talos::detail
