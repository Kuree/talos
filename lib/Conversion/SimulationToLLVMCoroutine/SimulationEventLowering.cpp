//===- SimulationEventLowering.cpp - Event rewrite patterns --------------===//

#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Analysis/NativeStorageLayout.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/Transforms/DialectConversion.h"

#include "talos/Dialect/Simulation/ElementWatchTable.h"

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

/// One runtime call stores every new event into the value plane, whose bit
/// layout is the aggregate's packed provenance layout.
class AggregateCreateEventsConversion final
    : public OpConversionPattern<sim::SimAggregateCreateEventsOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimAggregateCreateEventsOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Type type = operation.getResult().getType();
    std::optional<unsigned> width = nativeStateWidth(type);
    ValueRange planes = adaptor.getInput();
    if (!width || planes.empty())
      return failure();
    auto planeType = dyn_cast<IntegerType>(planes.front().getType());
    if (!planeType || planeType.getWidth() != *width)
      return failure();
    SmallVector<Value> results(planes.begin(), planes.end());
    results.front() =
        createAggregateMembers(rewriter, operation, results.front());
    SmallVector<ValueRange> replacements{ValueRange(results)};
    rewriter.replaceOpWithMultiple(operation, replacements);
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

class TimeStepNotifyConversion final
    : public OpConversionPattern<sim::SimTimeStepNotifyOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimTimeStepNotifyOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getStep().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::TimeStepNotify),
            ValueRange{context, adaptor.getStep().front(),
                       llvmConstant(rewriter, location, rewriter.getI32Type(),
                                    operation.getOnce())})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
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

class ClockingBlockEventOccurredConversion final
    : public OpConversionPattern<sim::SimClockingBlockEventOccurredOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimClockingBlockEventOccurredOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getClock().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value occurred =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(
                rewriter.getContext(),
                NativeRuntimeEntry::ClockingBlockEventOccurred),
            ValueRange{
                loadCurrentRuntimeContext(rewriter, location),
                adaptor.getClock().front(),
                llvmConstant(rewriter, location, rewriter.getI64Type(),
                             operation.getWidth()),
                llvmConstant(rewriter, location, rewriter.getI32Type(),
                             static_cast<uint32_t>(operation.getEdge()))})
            .getResult();
    rewriter.replaceOpWithNewOp<LLVM::TruncOp>(operation, rewriter.getI1Type(),
                                               occurred);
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

class ObserverManagedReadConversion final
    : public OpConversionPattern<sim::SimObserverManagedReadOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimObserverManagedReadOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    ValueRange watch = adaptor.getWatch();
    if (watch.size() != 1)
      return rewriter.notifyMatchFailure(op, "managed watch is not one token");
    LLVM::CallOp::create(
        rewriter, op.getLoc(), TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::ObserverManagedRead),
        ValueRange{loadCurrentRuntimeContext(rewriter, op.getLoc()),
                   watch.front()});
    rewriter.eraseOp(op);
    return success();
  }
};

/// An event, process or element watch: the runtime token of its i64 identity.
/// Or the one coverage watch.
class IdentityWatchConversion final
    : public OpConversionPattern<sim::SimManagedWatchOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimManagedWatchOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    ValueRange input = adaptor.getInput();
    NativeRuntimeEntry entry;
    if (op.getKind() == sim::ManagedWatchKind::Event)
      entry = NativeRuntimeEntry::EventWatch;
    else if (op.getKind() == sim::ManagedWatchKind::ProcessState)
      entry = NativeRuntimeEntry::ProcessWatch;
    else if (op.getKind() == sim::ManagedWatchKind::Coverage)
      entry = NativeRuntimeEntry::CoverageWatch;
    else if (op.getKind() == sim::ManagedWatchKind::Element)
      entry = NativeRuntimeEntry::ElementWatch;
    else
      return failure();
    if (input.size() != 1)
      return failure();
    SmallVector<Value> arguments{
        loadCurrentRuntimeContext(rewriter, op.getLoc())};
    if (entry != NativeRuntimeEntry::CoverageWatch)
      arguments.push_back(input.front());
    if (entry == NativeRuntimeEntry::ElementWatch) {
      sim::ElementWatchTable table(op);
      auto constant = [&](int64_t value) {
        return LLVM::ConstantOp::create(rewriter, op.getLoc(),
                                        rewriter.getI64Type(),
                                        rewriter.getI64IntegerAttr(value));
      };
      if (table.bytes.empty()) {
        ArrayRef<int64_t> words = *op.getElement();
        for (int64_t value : words)
          arguments.push_back(constant(value));
      } else {
        entry = NativeRuntimeEntry::ElementWatchGroup;
        Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
        arguments.push_back(LLVM::AddressOfOp::create(rewriter, op.getLoc(),
                                                      pointer, table.symbol()));
        arguments.push_back(constant(table.bytes.size()));
      }
      arguments.push_back(
          LLVM::ConstantOp::create(rewriter, op.getLoc(), rewriter.getI32Type(),
                                   rewriter.getI32IntegerAttr(table.flags)));
    }
    rewriter.replaceOp(
        op, LLVM::CallOp::create(
                rewriter, op.getLoc(), TypeRange{rewriter.getI64Type()},
                getNativeRuntimeCallee(rewriter.getContext(), entry), arguments)
                .getResults());
    return success();
  }
};

template <typename Op>
class ObserverReadsConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op op, typename OpConversionPattern<Op>::OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    uint64_t token = TALOS_RT_OBSERVER_READS_DISCARD;
    if constexpr (std::is_same_v<Op, sim::SimObserverReadsBeginOp>)
      token = TALOS_RT_OBSERVER_READS_BEGIN;
    Value marker = LLVM::ConstantOp::create(
        rewriter, op.getLoc(), rewriter.getI64Type(),
        rewriter.getI64IntegerAttr(static_cast<int64_t>(token)));
    LLVM::CallOp::create(
        rewriter, op.getLoc(), TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::ObserverManagedRead),
        ValueRange{loadCurrentRuntimeContext(rewriter, op.getLoc()), marker});
    rewriter.eraseOp(op);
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
  patterns
      .add<EventCreateConversion, AggregateCreateEventsConversion,
           EventTriggerConversion, EventTriggeredConversion,
           TimeStepNotifyConversion, ClockingOutputTrackConversion,
           ClockingOutputCurrentConversion, ClockingBlockEventPendingConversion,
           ClockingBlockEventOccurredConversion, WaitOrderFailedConversion,
           ClockOccurrenceConsumeConversion, IdentityWatchConversion,
           ObserverManagedReadConversion,
           ObserverReadsConversion<sim::SimObserverReadsBeginOp>,
           ObserverReadsConversion<sim::SimObserverReadsDiscardOp>,
           NoChangeUpdateConversion, EventEqualConversion>(
          converter, patterns.getContext());
}

} // namespace talos::detail
