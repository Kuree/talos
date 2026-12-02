//===- SimulationEventLowering.cpp - Event rewrite patterns --------------===//

#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

using namespace mlir;

namespace talos::detail {
namespace {

Value loadCurrentRuntimeContext(ConversionPatternRewriter &rewriter,
                                Location location) {
  Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
  Value address = LLVM::AddressOfOp::create(rewriter, location, pointer,
                                            "__talos_current_context");
  return LLVM::LoadOp::create(rewriter, location, pointer, address, 8);
}

class EventCreateConversion final
    : public OpConversionPattern<sim::SimEventCreateOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimEventCreateOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value output = entryAlloca(rewriter, location, rewriter.getI64Type(), 1, 8);
    LLVM::StoreOp::create(
        rewriter, location,
        llvmConstant(rewriter, location, rewriter.getI64Type(), UINT64_MAX),
        output, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SchedulerEventCreate),
            ValueRange{context, output})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.replaceOp(operation,
                       LLVM::LoadOp::create(rewriter, location,
                                            rewriter.getI64Type(), output, 8));
    return success();
  }
};

class EventTriggerConversion final
    : public OpConversionPattern<sim::SimEventTriggerOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimEventTriggerOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getEvent().size() != 1 || adaptor.getDelay().size() > 1)
      return failure();
    Location location = operation.getLoc();
    Value delay =
        adaptor.getDelay().empty()
            ? llvmConstant(rewriter, location, rewriter.getI64Type(), 0)
            : adaptor.getDelay().front();
    if (operation.getReplaceable()) {
      LLVM::CallOp::create(
          rewriter, location, TypeRange{},
          getNativeRuntimeCallee(
              rewriter.getContext(),
              NativeRuntimeEntry::SchedulerEventReplaceAfter),
          ValueRange{loadCurrentRuntimeContext(rewriter, location),
                     adaptor.getEvent().front(),
                     llvmConstant(rewriter, location, rewriter.getI32Type(),
                                  adaptor.getDelay().empty() ? 0 : 1),
                     delay});
      rewriter.eraseOp(operation);
      return success();
    }
    LLVM::CallOp::create(
        rewriter, location, TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::SchedulerEventAfter),
        ValueRange{loadCurrentRuntimeContext(rewriter, location),
                   adaptor.getEvent().front(),
                   llvmConstant(rewriter, location, rewriter.getI32Type(),
                                operation.getNonblocking() ? 1 : 0),
                   delay});
    rewriter.eraseOp(operation);
    return success();
  }
};

class EventTriggeredConversion final
    : public OpConversionPattern<sim::SimEventTriggeredOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimEventTriggeredOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getEvent().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value triggered =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::SchedulerEventTriggered),
            ValueRange{loadCurrentRuntimeContext(rewriter, location),
                       adaptor.getEvent().front()})
            .getResult();
    rewriter.replaceOpWithNewOp<LLVM::TruncOp>(operation, rewriter.getI1Type(),
                                               triggered);
    return success();
  }
};

class ClockingOutputTrackConversion final
    : public OpConversionPattern<sim::SimClockingOutputTrackOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimClockingOutputTrackOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getClock().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ClockingOutputTrack),
            ValueRange{
                context, adaptor.getClock().front(),
                llvmConstant(rewriter, location, rewriter.getI64Type(),
                             operation.getWidth()),
                llvmConstant(rewriter, location, rewriter.getI32Type(),
                             static_cast<uint32_t>(operation.getEdge()))})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class ClockingOutputCurrentConversion final
    : public OpConversionPattern<sim::SimClockingOutputCurrentOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimClockingOutputCurrentOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getClock().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value current =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ClockingOutputCurrent),
            ValueRange{
                loadCurrentRuntimeContext(rewriter, location),
                adaptor.getClock().front(),
                llvmConstant(rewriter, location, rewriter.getI64Type(),
                             operation.getWidth()),
                llvmConstant(rewriter, location, rewriter.getI32Type(),
                             static_cast<uint32_t>(operation.getEdge()))})
            .getResult();
    rewriter.replaceOpWithNewOp<LLVM::TruncOp>(operation, rewriter.getI1Type(),
                                               current);
    return success();
  }
};

class ClockingBlockEventPendingConversion final
    : public OpConversionPattern<sim::SimClockingBlockEventPendingOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimClockingBlockEventPendingOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getClock().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value pending =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ClockingBlockEventPending),
            ValueRange{
                loadCurrentRuntimeContext(rewriter, location),
                adaptor.getClock().front(),
                llvmConstant(rewriter, location, rewriter.getI64Type(),
                             operation.getWidth()),
                llvmConstant(rewriter, location, rewriter.getI32Type(),
                             static_cast<uint32_t>(operation.getEdge()))})
            .getResult();
    rewriter.replaceOpWithNewOp<LLVM::TruncOp>(operation, rewriter.getI1Type(),
                                               pending);
    return success();
  }
};

class WaitOrderFailedConversion final
    : public OpConversionPattern<sim::SimWaitOrderFailedOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimWaitOrderFailedOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value failed =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::SchedulerWaitOrderFailed),
            ValueRange{loadCurrentRuntimeContext(rewriter, location)})
            .getResult();
    rewriter.replaceOpWithNewOp<LLVM::TruncOp>(operation, rewriter.getI1Type(),
                                               failed);
    return success();
  }
};

class ClockOccurrenceConsumeConversion final
    : public OpConversionPattern<sim::SimClockOccurrenceConsumeOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimClockOccurrenceConsumeOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value site =
        LLVM::ConstantOp::create(rewriter, location, rewriter.getI64Type(),
                                 operation.getOccurrenceSiteAttr());
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        operation, TypeRange{rewriter.getI64Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::ClockOccurrenceConsume),
        ValueRange{loadCurrentRuntimeContext(rewriter, location), site});
    return success();
  }
};

class TimingCheckLimitsConversion final
    : public OpConversionPattern<sim::SimTimingCheckLimitsOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimTimingCheckLimitsOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getDefaultFirst().size() != 1 ||
        adaptor.getDefaultSecond().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Type i64 = rewriter.getI64Type();
    Value identity =
        llvmConstant(rewriter, location, i64, operation.getIdentity());
    Value pair = entryAlloca(rewriter, location, i64, 2, 8);
    LLVM::CallOp::create(
        rewriter, location, TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::VPITimingLimits),
        ValueRange{loadCurrentRuntimeContext(rewriter, location), identity,
                   adaptor.getDefaultFirst().front(),
                   adaptor.getDefaultSecond().front(), pair});
    Value second = LLVM::GEPOp::create(rewriter, location, pair.getType(), i64,
                                       pair, ArrayRef<LLVM::GEPArg>{1});
    Value firstValue = LLVM::LoadOp::create(rewriter, location, i64, pair);
    Value secondValue = LLVM::LoadOp::create(rewriter, location, i64, second);
    rewriter.replaceOp(operation, ValueRange{firstValue, secondValue});
    return success();
  }
};

class NoChangeUpdateConversion final
    : public OpConversionPattern<sim::SimNoChangeUpdateOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimNoChangeUpdateOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getMask().size() != 1 || adaptor.getStartOffset().size() != 1 ||
        adaptor.getEndOffset().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value site =
        LLVM::ConstantOp::create(rewriter, location, rewriter.getI64Type(),
                                 operation.getOccurrenceSiteAttr());
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        operation, TypeRange{rewriter.getI64Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::NochangeUpdate),
        ValueRange{loadCurrentRuntimeContext(rewriter, location), site,
                   adaptor.getMask().front(), adaptor.getStartOffset().front(),
                   adaptor.getEndOffset().front()});
    return success();
  }
};

class EventEqualConversion final
    : public OpConversionPattern<sim::SimEventEqualOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimEventEqualOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getLhs().size() != 1 || adaptor.getRhs().size() != 1)
      return failure();
    rewriter.replaceOpWithNewOp<arith::CmpIOp>(
        operation, arith::CmpIPredicate::eq, adaptor.getLhs().front(),
        adaptor.getRhs().front());
    return success();
  }
};

} // namespace

void populateEventToLLVMConversionPatterns(RewritePatternSet &patterns,
                                           TypeConverter &converter) {
  patterns.add<EventCreateConversion, EventTriggerConversion,
               EventTriggeredConversion, ClockingOutputTrackConversion,
               ClockingOutputCurrentConversion,
               ClockingBlockEventPendingConversion, WaitOrderFailedConversion,
               ClockOccurrenceConsumeConversion, TimingCheckLimitsConversion,
               NoChangeUpdateConversion, EventEqualConversion>(
      converter, patterns.getContext());
}

} // namespace talos::detail
