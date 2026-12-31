//===- SimulationControlLowering.cpp - Process control rewrites ----------===//

#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"
#include <type_traits>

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

void reportRuntimeControlStatus(ConversionPatternRewriter &rewriter,
                                Location location, Value context,
                                Value status) {
  LLVM::CallOp::create(
      rewriter, location, TypeRange{},
      getNativeRuntimeCallee(rewriter.getContext(),
                             NativeRuntimeEntry::SchedulerFail),
      ValueRange{context, status});
}

class ProcessNullConversion final
    : public OpConversionPattern<sim::SimProcessNullOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessNullOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::ConstantOp>(
        operation, rewriter.getI64Type(), rewriter.getI64IntegerAttr(0));
    return success();
  }
};

class VirtualInterfaceNullConversion final
    : public OpConversionPattern<sim::SimVirtualInterfaceNullOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVirtualInterfaceNullOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::ConstantOp>(
        operation, rewriter.getI64Type(), rewriter.getI64IntegerAttr(0));
    return success();
  }
};

class ChandleNullConversion final
    : public OpConversionPattern<sim::SimChandleNullOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimChandleNullOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::ConstantOp>(
        operation, rewriter.getI64Type(), rewriter.getI64IntegerAttr(0));
    return success();
  }
};

class ChandleEqualConversion final
    : public OpConversionPattern<sim::SimChandleEqualOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimChandleEqualOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getLhs().size() != 1 || adaptor.getRhs().size() != 1)
      return failure();
    rewriter.replaceOpWithNewOp<arith::CmpIOp>(
        operation, arith::CmpIPredicate::eq, adaptor.getLhs().front(),
        adaptor.getRhs().front());
    return success();
  }
};

class VirtualInterfaceBindConversion final
    : public OpConversionPattern<sim::SimVirtualInterfaceBindOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVirtualInterfaceBindOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::ConstantOp>(
        operation, rewriter.getI64Type(), operation.getScopeIdAttr());
    return success();
  }
};

class VirtualInterfaceCastConversion final
    : public OpConversionPattern<sim::SimVirtualInterfaceCastOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVirtualInterfaceCastOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 1)
      return failure();
    rewriter.replaceOp(operation, adaptor.getInput());
    return success();
  }
};

class VirtualInterfaceScopeConversion final
    : public OpConversionPattern<sim::SimVirtualInterfaceScopeOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVirtualInterfaceScopeOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getInput().size() != 1)
      return failure();
    rewriter.replaceOp(operation, adaptor.getInput().front());
    return success();
  }
};

class VirtualInterfaceEqualConversion final
    : public OpConversionPattern<sim::SimVirtualInterfaceEqualOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVirtualInterfaceEqualOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getLhs().size() != 1 || adaptor.getRhs().size() != 1)
      return failure();
    rewriter.replaceOpWithNewOp<arith::CmpIOp>(
        operation, arith::CmpIPredicate::eq, adaptor.getLhs().front(),
        adaptor.getRhs().front());
    return success();
  }
};

class ProcessCurrentConversion final
    : public OpConversionPattern<sim::SimProcessCurrentOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessCurrentOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Value context = loadCurrentRuntimeContext(rewriter, operation.getLoc());
    auto call = LLVM::CallOp::create(
        rewriter, operation.getLoc(), TypeRange{rewriter.getI64Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::ProcessCurrent),
        ValueRange{context});
    rewriter.replaceOp(operation, call.getResults());
    return success();
  }
};

class ProcessEqualConversion final
    : public OpConversionPattern<sim::SimProcessEqualOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessEqualOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getLhs().size() != 1 || adaptor.getRhs().size() != 1)
      return failure();
    rewriter.replaceOpWithNewOp<arith::CmpIOp>(
        operation, arith::CmpIPredicate::eq, adaptor.getLhs().front(),
        adaptor.getRhs().front());
    return success();
  }
};

class ProcessStatusConversion final
    : public OpConversionPattern<sim::SimProcessStatusOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessStatusOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getProcess().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Type i32 = rewriter.getI32Type();
    Value outState = entryAlloca(rewriter, location, i32, 1, 4);
    LLVM::StoreOp::create(rewriter, location,
                          llvmConstant(rewriter, location, i32, 0), outState,
                          4);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ProcessStatus),
            ValueRange{context, adaptor.getProcess().front(), outState})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.replaceOpWithNewOp<LLVM::LoadOp>(operation, i32, outState, 4);
    return success();
  }
};

class ProcessEventPendingConversion final
    : public OpConversionPattern<sim::SimProcessEventPendingOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimProcessEventPendingOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getProcess().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Type i32 = rewriter.getI32Type();
    Value output = entryAlloca(rewriter, location, i32, 1, 4);
    LLVM::StoreOp::create(rewriter, location,
                          llvmConstant(rewriter, location, i32, 0), output, 4);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ProcessEventPending),
            ValueRange{context, adaptor.getProcess().front(), output})
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    Value pending = LLVM::LoadOp::create(rewriter, location, i32, output, 4);
    Value failed =
        arith::CmpIOp::create(rewriter, location, arith::CmpIPredicate::ne,
                              status, llvmConstant(rewriter, location, i32, 0));
    Value bit = LLVM::TruncOp::create(rewriter, location, rewriter.getI1Type(),
                                      pending);
    // Fail closed if a malformed hidden handle reaches a retention guard.
    // The shared failure latch is checked when the activation returns.
    rewriter.replaceOpWithNewOp<arith::OrIOp>(operation, bit, failed);
    return success();
  }
};

class ProcessRandomStateConversion final
    : public OpConversionPattern<sim::SimProcessRandomStateOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessRandomStateOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getProcess().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Type i64 = rewriter.getI64Type();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value outState = entryAlloca(rewriter, location, i64, 2, 8);
    Value zero = llvmConstant(rewriter, location, i64, 0);
    LLVM::StoreOp::create(rewriter, location, zero, outState, 8);
    Value incrementAddress = byteGEP(rewriter, location, outState, 8);
    LLVM::StoreOp::create(rewriter, location, zero, incrementAddress, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ProcessRandomGet),
            ValueRange{context, adaptor.getProcess().front(), outState})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    Value state = LLVM::LoadOp::create(rewriter, location, i64, outState, 8);
    Value increment =
        LLVM::LoadOp::create(rewriter, location, i64, incrementAddress, 8);
    rewriter.replaceOp(operation, ValueRange{state, increment});
    return success();
  }
};

class ProcessOwnUpdatesConversion final
    : public OpConversionPattern<sim::SimProcessOwnUpdatesOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessOwnUpdatesOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getOwn().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value own = LLVM::ZExtOp::create(rewriter, location, rewriter.getI32Type(),
                                     adaptor.getOwn().front());
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        operation, TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::ProcessOwnUpdates),
        ValueRange{context, own});
    return success();
  }
};

class ProcessSetRandomStateConversion final
    : public OpConversionPattern<sim::SimProcessSetRandomStateOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimProcessSetRandomStateOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getProcess().size() != 1 || adaptor.getState().size() != 1 ||
        adaptor.getIncrement().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Type i64 = rewriter.getI64Type();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value state = entryAlloca(rewriter, location, i64, 2, 8);
    LLVM::StoreOp::create(rewriter, location, adaptor.getState().front(), state,
                          8);
    Value incrementAddress = byteGEP(rewriter, location, state, 8);
    LLVM::StoreOp::create(rewriter, location, adaptor.getIncrement().front(),
                          incrementAddress, 8);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ProcessRandomSet),
            ValueRange{context, adaptor.getProcess().front(), state})
            .getResult();
    reportManagedStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class DisableChildrenConversion final
    : public OpConversionPattern<sim::SimDisableChildrenOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimDisableChildrenOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value status = LLVM::CallOp::create(
                       rewriter, location, TypeRange{rewriter.getI32Type()},
                       getNativeRuntimeCallee(
                           rewriter.getContext(),
                           NativeRuntimeEntry::SchedulerDisableChildren),
                       ValueRange{context})
                       .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class VPIFrameObservationEndConversion final
    : public OpConversionPattern<sim::SimVPIFrameObservationEndOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimVPIFrameObservationEndOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    // Reference ownership planning has consumed the exact borrow endpoints.
    rewriter.eraseOp(operation);
    return success();
  }
};

template <typename Op>
class VPIFrameConversion final : public OpConversionPattern<Op> {
public:
  using OpConversionPattern<Op>::OpConversionPattern;
  LogicalResult
  matchAndRewrite(Op operation,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getRuntimeContext().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Type i32 = rewriter.getI32Type(), i64 = rewriter.getI64Type();
    Value context = adaptor.getRuntimeContext().front();
    SmallVector<Value> arguments{context};
    StringRef function;
    auto integer = [&](uint64_t value, bool narrow = false) {
      return llvmConstant(rewriter, location, narrow ? i32 : i64, value);
    };
    if constexpr (std::is_same_v<Op, sim::SimVPICallPrepareOp>) {
      auto id = native::get<native::VpiCallId>(operation);
      if (!id)
        return rewriter.notifyMatchFailure(operation,
                                           "missing verified VPI call ID");
      function = getNativeRuntimeSymbol(NativeRuntimeEntry::VpiCallPrepare);
      arguments.push_back(integer(id.getInt()));
    } else if constexpr (std::is_same_v<Op, sim::SimVPIFrameEnterForeignOp>) {
      function =
          getNativeRuntimeSymbol(NativeRuntimeEntry::VpiFrameEnterPrepared);
      arguments.push_back(integer(operation.getCodeUnitId()));
      arguments.push_back(integer(0, true));
    } else if constexpr (std::is_same_v<Op, sim::SimVPIResolutionPrepareOp>) {
      function =
          getNativeRuntimeSymbol(NativeRuntimeEntry::VpiResolutionPrepare);
      arguments.push_back(integer(operation.getNetId()));
    } else if constexpr (std::is_same_v<Op, sim::SimVPIFrameEnterPreparedOp>) {
      function =
          getNativeRuntimeSymbol(NativeRuntimeEntry::VpiFrameEnterPrepared);
      arguments.push_back(integer(operation.getCodeUnitId()));
      arguments.push_back(integer(operation.getIsTask(), true));
    } else if constexpr (std::is_same_v<Op, sim::SimVPIFrameEnterOp>) {
      function = getNativeRuntimeSymbol(NativeRuntimeEntry::VpiFrameEnter);
      arguments.push_back(integer(operation.getCodeUnitId()));
      arguments.push_back(integer(operation.getStatementId() ? 2 : 0, true));
      arguments.push_back(integer(
          operation.getStatementId().value_or(operation.getCodeUnitId())));
    } else if constexpr (std::is_same_v<Op, sim::SimVPIFrameCheckpointOp>) {
      function = getNativeRuntimeSymbol(NativeRuntimeEntry::VpiFrameCheckpoint);
      arguments.push_back(integer(operation.getStatementId()));
    } else if constexpr (std::is_same_v<Op, sim::SimVPIFrameLeaveOp>) {
      if (adaptor.getActivation().size() != 1)
        return failure();
      function = getNativeRuntimeSymbol(NativeRuntimeEntry::VpiFrameLeave);
      arguments.push_back(adaptor.getActivation().front());
      // Ownership planning has already consumed the observation endpoints.
    } else if constexpr (std::is_same_v<Op, sim::SimVPICallFinishOp>) {
      if (adaptor.getTicket().size() != 1)
        return failure();
      function = getNativeRuntimeSymbol(NativeRuntimeEntry::VpiCallFinish);
      arguments.push_back(adaptor.getTicket().front());
    } else if constexpr (std::is_same_v<Op, sim::SimVPIUserSystemTaskOp>) {
      function = getNativeRuntimeSymbol(NativeRuntimeEntry::VpiUserSystemTask);
      arguments.push_back(integer(operation.getSlot(), true));
    }
    Value output;
    if (operation->getNumResults()) {
      output = entryAlloca(rewriter, location, i64, 1, 8);
      LLVM::StoreOp::create(rewriter, location, integer(0), output, 8);
      arguments.push_back(output);
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{i32},
            SymbolRefAttr::get(rewriter.getContext(), function), arguments)
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    if (output)
      rewriter.replaceOpWithNewOp<LLVM::LoadOp>(operation, i64, output, 8);
    else
      rewriter.eraseOp(operation);
    return success();
  }
};

class ControlEnterConversion final
    : public OpConversionPattern<sim::SimControlEnterOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimControlEnterOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    Value out = entryAlloca(rewriter, location, i64, 1, 8);
    LLVM::StoreOp::create(rewriter, location,
                          llvmConstant(rewriter, location, i64, 0), out, 8);
    Value status = LLVM::CallOp::create(
                       rewriter, location, TypeRange{i32},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::ControlEnter),
                       ValueRange{context,
                                  llvmConstant(rewriter, location, i64,
                                               operation.getTargetId()),
                                  out})
                       .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    Value activation = LLVM::LoadOp::create(rewriter, location, i64, out, 8);
    rewriter.replaceOp(operation, activation);
    return success();
  }
};

class ControlLeaveConversion final
    : public OpConversionPattern<sim::SimControlLeaveOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimControlLeaveOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getControl().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value status = LLVM::CallOp::create(
                       rewriter, location, TypeRange{rewriter.getI32Type()},
                       getNativeRuntimeCallee(rewriter.getContext(),
                                              NativeRuntimeEntry::ControlLeave),
                       ValueRange{context, adaptor.getControl().front()})
                       .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

// The runtime's disable flags (TALOS_RT_CONTROL_DISABLE_*).
template <typename Disable> uint32_t controlDisableFlags(Disable operation) {
  return (operation.getHierarchical() ? TALOS_RT_CONTROL_DISABLE_ALL : 0) |
         (operation.getOutermostScope()
              ? TALOS_RT_CONTROL_DISABLE_OUTERMOST_SCOPE
              : 0);
}

class ControlDisableConversion final
    : public OpConversionPattern<sim::SimControlDisableOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimControlDisableOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value activation =
        adaptor.getActivation().empty()
            ? llvmConstant(rewriter, location, rewriter.getI64Type(), 0)
            : adaptor.getActivation().front();
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ControlDisable),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    operation.getTargetId()),
                       activation,
                       llvmConstant(rewriter, location, rewriter.getI32Type(),
                                    controlDisableFlags(operation))})
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class ControlDisableSelectedConversion final
    : public OpConversionPattern<sim::SimControlDisableSelectedOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimControlDisableSelectedOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Type i64 = rewriter.getI64Type();
    Value out = entryAlloca(rewriter, location, i64, 1, 8);
    LLVM::StoreOp::create(rewriter, location,
                          llvmConstant(rewriter, location, i64, 0), out, 8);
    Value activation = adaptor.getActivation().empty()
                           ? llvmConstant(rewriter, location, i64, 0)
                           : adaptor.getActivation().front();
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ControlDisableSelected),
            ValueRange{
                context,
                llvmConstant(rewriter, location, i64, operation.getTargetId()),
                activation,
                llvmConstant(rewriter, location, rewriter.getI32Type(),
                             controlDisableFlags(operation)),
                out})
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.replaceOpWithNewOp<LLVM::LoadOp>(operation, i64, out, 8);
    return success();
  }
};

class ControlMatchConversion final
    : public OpConversionPattern<sim::SimControlMatchOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimControlMatchOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    rewriter.replaceOpWithNewOp<arith::CmpIOp>(
        operation, arith::CmpIPredicate::eq, adaptor.getSelected().front(),
        adaptor.getActivation().front());
    return success();
  }
};

class ControlEscapePendingConversion final
    : public OpConversionPattern<sim::SimControlEscapePendingOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimControlEscapePendingOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value pending =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::ControlEscapePending),
            ValueRange{context})
            .getResult();
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(operation,
                                                 rewriter.getI1Type(), pending);
    return success();
  }
};

template <typename Op>
class OnceConversion final : public OpConversionPattern<Op> {
public:
  OnceConversion(const TypeConverter &converter, MLIRContext *context,
                 StringRef runtimeFunction)
      : OpConversionPattern<Op>(converter, context),
        runtimeFunction(runtimeFunction) {}

  LogicalResult
  matchAndRewrite(Op operation,
                  typename OpConversionPattern<Op>::OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value claimed =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            SymbolRefAttr::get(rewriter.getContext(), runtimeFunction),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    operation.getId())})
            .getResult();
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(operation,
                                                 rewriter.getI1Type(), claimed);
    return success();
  }

private:
  StringRef runtimeFunction;
};

class DeferredEnqueueConversion final
    : public OpConversionPattern<sim::SimDeferredEnqueueOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimDeferredEnqueueOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    SmallVector<Value> arguments{context, llvmConstant(rewriter, location,
                                                       rewriter.getI64Type(),
                                                       operation.getId())};
    StringRef runtimeFunction =
        getNativeRuntimeSymbol(NativeRuntimeEntry::DeferredEnqueue);
    if (auto assertionID =
            sim::get<sim::metadata::AssertionControlTargetId>(operation)) {
      runtimeFunction = getNativeRuntimeSymbol(
          NativeRuntimeEntry::DeferredEnqueueForAssertion);
      arguments.push_back(llvmConstant(rewriter, location,
                                       rewriter.getI64Type(),
                                       assertionID.getValue().getZExtValue()));
    }
    auto call = LLVM::CallOp::create(
        rewriter, location, TypeRange{rewriter.getI64Type()},
        SymbolRefAttr::get(rewriter.getContext(), runtimeFunction), arguments);
    // An epoch-armed report stays inline in a generated activation (see
    // analysis::isDirectOutput, IEEE 1800-2023 16.4.2).
    if (::talos::schedule::has<::talos::schedule::Field::EvalDirectOutput>(
            operation))
      ::talos::schedule::set<::talos::schedule::Field::EvalDirectOutput>(
          call, rewriter.getUnitAttr());
    rewriter.replaceOp(operation, call.getResults());
    return success();
  }
};

class DeferredFlushConversion final
    : public OpConversionPattern<sim::SimDeferredFlushOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimDeferredFlushOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    auto call = LLVM::CallOp::create(
        rewriter, location, TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::DeferredFlush),
        ValueRange{loadCurrentRuntimeContext(rewriter, location)});
    if (::talos::schedule::has<::talos::schedule::Field::EvalDirectOutput>(
            operation))
      ::talos::schedule::set<::talos::schedule::Field::EvalDirectOutput>(
          call, rewriter.getUnitAttr());
    rewriter.eraseOp(operation);
    return success();
  }
};

class DeferredMatureConversion final
    : public OpConversionPattern<sim::SimDeferredMatureOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimDeferredMatureOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value current =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::DeferredMature),
            ValueRange{context, operation.getTicket()})
            .getResult();
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(operation,
                                                 rewriter.getI1Type(), current);
    return success();
  }
};

class AssertionControlConversion final
    : public OpConversionPattern<sim::SimAssertionControlOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimAssertionControlOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    auto entry = operation.getAction() >= sim::AssertionControlAction::UPFResume
                     ? NativeRuntimeEntry::UPFAssertionControl
                     : NativeRuntimeEntry::AssertionControl;
    Value action = llvmConstant(rewriter, location, rewriter.getI32Type(),
                                static_cast<uint32_t>(operation.getAction()));
    Value id = llvmConstant(rewriter, location, rewriter.getI64Type(),
                            operation.getAssertionId());
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(), entry),
            ValueRange{context, action, id})
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class AssertionControlDynamicConversion final
    : public OpConversionPattern<sim::SimAssertionControlDynamicOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimAssertionControlDynamicOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssertionControl),
            ValueRange{context, operation.getAction(),
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    operation.getAssertionId())})
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class AssertionEnabledConversion final
    : public OpConversionPattern<sim::SimAssertionEnabledOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimAssertionEnabledOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value enabled =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssertionEnabled),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    operation.getAssertionId())})
            .getResult();
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(operation,
                                                 rewriter.getI1Type(), enabled);
    return success();
  }
};

class AssertionActionStateConversion final
    : public OpConversionPattern<sim::SimAssertionActionStateOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimAssertionActionStateOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value state =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssertionActionState),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    operation.getAssertionId())})
            .getResult();
    rewriter.replaceOp(operation, state);
    return success();
  }
};

class AssertionKillEpochConversion final
    : public OpConversionPattern<sim::SimAssertionKillEpochOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimAssertionKillEpochOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value epoch =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI64Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::AssertionKillEpoch),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI64Type(),
                                    operation.getAssertionId())})
            .getResult();
    rewriter.replaceOp(operation, epoch);
    return success();
  }
};

class MonitorRegisterConversion final
    : public OpConversionPattern<sim::SimMonitorRegisterOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimMonitorRegisterOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getProcess().size() != 1)
      return failure();
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    SmallVector<Value> arguments{context, adaptor.getProcess().front()};
    NativeRuntimeEntry entry = NativeRuntimeEntry::MonitorRegisterLogical;
    if (operation.getDescriptor()) {
      entry = NativeRuntimeEntry::FileMonitorRegisterLogical;
      llvm::append_range(arguments, adaptor.getDescriptor());
      llvm::append_range(arguments, adaptor.getEpoch());
    }
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(), entry), arguments)
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class MonitorControlConversion final
    : public OpConversionPattern<sim::SimMonitorControlOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimMonitorControlOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value status =
        LLVM::CallOp::create(
            rewriter, location, TypeRange{rewriter.getI32Type()},
            getNativeRuntimeCallee(rewriter.getContext(),
                                   NativeRuntimeEntry::MonitorControl),
            ValueRange{context,
                       llvmConstant(rewriter, location, rewriter.getI32Type(),
                                    operation.getEnabled() ? 1 : 0)})
            .getResult();
    reportRuntimeControlStatus(rewriter, location, context, status);
    rewriter.eraseOp(operation);
    return success();
  }
};

class FileEpochConversion final
    : public OpConversionPattern<sim::SimFileEpochOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimFileEpochOp operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Value context = loadCurrentRuntimeContext(rewriter, operation.getLoc());
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        operation, TypeRange{rewriter.getI64Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::FileEpoch),
        ValueRange{context});
    return success();
  }
};

class FileBoundChannelsConversion final
    : public OpConversionPattern<sim::SimFileBoundChannelsOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimFileBoundChannelsOp operation,
                  OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    if (adaptor.getDescriptor().size() != 1 || adaptor.getEpoch().size() != 1)
      return failure();
    Value context = loadCurrentRuntimeContext(rewriter, operation.getLoc());
    rewriter.replaceOpWithNewOp<LLVM::CallOp>(
        operation, TypeRange{rewriter.getI32Type()},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::FileBoundChannels),
        ValueRange{context, adaptor.getDescriptor().front(),
                   adaptor.getEpoch().front()});
    return success();
  }
};

class MonitorReadConversion final
    : public OpConversionPattern<sim::SimMonitorReadOp> {
public:
  using OpConversionPattern::OpConversionPattern;

  LogicalResult
  matchAndRewrite(sim::SimMonitorReadOp operation, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    ValueRange source = adaptor.getSource();
    std::optional<uint64_t> width = operation.getAge();
    if (Value reported = operation.getSource()) {
      if (reported.getType().isSignlessInteger(64) ||
          isa<sim::ProcessType>(reported.getType())) {
        if (source.size() != 1)
          return rewriter.notifyMatchFailure(operation, "ID must be scalar");
      } else {
        auto reference = dyn_cast<sim::RefType>(reported.getType());
        width = nativeStateWidth(
            reference ? reference.getElementType()
                      : cast<sim::NetType>(reported.getType()).getElementType());
        if (!width || source.size() != 1)
          return rewriter.notifyMatchFailure(operation, "source is no signal");
      }
    }
    Type i64 = rewriter.getI64Type();
    SmallVector<Value> arguments{
        loadCurrentRuntimeContext(rewriter, location),
        llvmConstant(rewriter, location, rewriter.getI32Type(),
                     static_cast<uint32_t>(operation.getKind())),
        source.empty() ? llvmConstant(rewriter, location, i64, UINT64_MAX)
                       : source.front(),
        llvmConstant(rewriter, location, i64, *width)};
    LLVM::CallOp::create(
        rewriter, location, TypeRange{},
        getNativeRuntimeCallee(rewriter.getContext(),
                               NativeRuntimeEntry::MonitorRead),
        arguments);
    rewriter.eraseOp(operation);
    return success();
  }
};

/// A monitor owns one word-aligned slot per argument plane. Use the
/// lowered plane directly, including the storage of a wide packed value.
class MonitorChangedConversion final
    : public OpConversionPattern<sim::SimMonitorChangedOp> {
public:
  using OpConversionPattern::OpConversionPattern;
  LogicalResult
  matchAndRewrite(sim::SimMonitorChangedOp op, OneToNOpAdaptor adaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location loc = op.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, loc);
    Type i32 = rewriter.getI32Type();
    Type i64 = rewriter.getI64Type();
    auto call = [&](NativeRuntimeEntry entry, Type type, ValueRange args) {
      return LLVM::CallOp::create(
                 rewriter, loc, TypeRange{type},
                 getNativeRuntimeCallee(rewriter.getContext(), entry), args)
          .getResult();
    };
    Value flag = call(NativeRuntimeEntry::MonitorChanged, i32, context);
    Value same =
        arith::TruncIOp::create(rewriter, loc, rewriter.getI1Type(), flag);
    if (op.getValues().empty()) {
      rewriter.replaceOp(op, same);
      return success();
    }
    uint64_t words = 0;
    for (auto [arg, planes] :
         llvm::zip_equal(op.getValues(), adaptor.getValues()))
      words += llvm::divideCeil(*sim::getPackedWidth(arg.getType()), 64u) *
               planes.size();
    Value count = llvmConstant(rewriter, loc, i64, words);
    Type pointer = LLVM::LLVMPointerType::get(rewriter.getContext());
    Value base =
        call(NativeRuntimeEntry::MonitorValues, pointer, {context, count});

    // A failed allocation latches the scheduler error. Skip the accesses.
    Block *head = rewriter.getInsertionBlock();
    Block *done = rewriter.splitBlock(head, op->getIterator());
    BlockArgument result = done->addArgument(same.getType(), loc);
    Block *compare = rewriter.createBlock(done);
    rewriter.setInsertionPointToEnd(head);
    Value null = LLVM::ZeroOp::create(rewriter, loc, pointer);
    Value ok = LLVM::ICmpOp::create(rewriter, loc, LLVM::ICmpPredicate::ne,
                                    base, null);
    LLVM::CondBrOp::create(rewriter, loc, ok, compare, ValueRange{}, done,
                           ValueRange{same});
    rewriter.setInsertionPointToEnd(compare);
    uint64_t offset = 0;
    for (auto [arg, planes] :
         llvm::zip_equal(op.getValues(), adaptor.getValues())) {
      unsigned width = *sim::getPackedWidth(arg.getType());
      for (Value plane : planes) {
        Value equal;
        if (isa<IntegerType>(plane.getType()) && width <= 128) {
          Value address = byteGEP(rewriter, loc, base, offset * 8);
          Value old =
              LLVM::LoadOp::create(rewriter, loc, plane.getType(), address, 8);
          equal = LLVM::ICmpOp::create(rewriter, loc, LLVM::ICmpPredicate::eq,
                                       plane, old);
          Block *before = rewriter.getInsertionBlock();
          Block *store = rewriter.createBlock(done);
          Block *next = rewriter.createBlock(done);
          rewriter.setInsertionPointToEnd(before);
          LLVM::CondBrOp::create(rewriter, loc, equal, next, store);
          rewriter.setInsertionPointToEnd(store);
          LLVM::StoreOp::create(rewriter, loc, plane, address, 8);
          LLVM::BrOp::create(rewriter, loc, ValueRange{}, next);
          rewriter.setInsertionPointToEnd(next);
        } else {
          Value address =
              getPlaneAddress(rewriter, loc, arg.getType(), plane, 1);
          Value slot = llvmConstant(rewriter, loc, i64, offset);
          Value bits = llvmConstant(rewriter, loc, i32, width);
          Value match = call(NativeRuntimeEntry::MonitorSame, i32,
                             {base, slot, address, bits});
          equal = arith::TruncIOp::create(rewriter, loc, rewriter.getI1Type(),
                                          match);
        }
        same = arith::AndIOp::create(rewriter, loc, same, equal);
        offset += llvm::divideCeil(width, 64u);
      }
    }
    LLVM::BrOp::create(rewriter, loc, ValueRange{same}, done);
    rewriter.replaceOp(op, result);
    return success();
  }
};

/// Asks the runtime for a flag of the executing monitor.
template <typename OpTy, NativeRuntimeEntry entry>
class MonitorFlagConversion final : public OpConversionPattern<OpTy> {
public:
  using OpConversionPattern<OpTy>::OpConversionPattern;
  using OneToNOpAdaptor = typename OpConversionPattern<OpTy>::OneToNOpAdaptor;

  LogicalResult
  matchAndRewrite(OpTy operation, OneToNOpAdaptor,
                  ConversionPatternRewriter &rewriter) const override {
    Location location = operation.getLoc();
    Value context = loadCurrentRuntimeContext(rewriter, location);
    Value flag = LLVM::CallOp::create(
                     rewriter, location, TypeRange{rewriter.getI32Type()},
                     getNativeRuntimeCallee(rewriter.getContext(), entry),
                     ValueRange{context})
                     .getResult();
    rewriter.replaceOpWithNewOp<arith::TruncIOp>(operation,
                                                 rewriter.getI1Type(), flag);
    return success();
  }
};

} // namespace

void populateControlToLLVMConversionPatterns(RewritePatternSet &patterns,
                                             TypeConverter &converter) {
  MLIRContext *context = patterns.getContext();
  patterns.add<
      VPIFrameObservationEndConversion,
      VPIFrameConversion<sim::SimVPICallPrepareOp>,
      VPIFrameConversion<sim::SimVPIResolutionPrepareOp>,
      VPIFrameConversion<sim::SimVPIFrameEnterPreparedOp>,
      VPIFrameConversion<sim::SimVPIFrameEnterForeignOp>,
      VPIFrameConversion<sim::SimVPIFrameEnterOp>,
      VPIFrameConversion<sim::SimVPIFrameCheckpointOp>,
      VPIFrameConversion<sim::SimVPIFrameLeaveOp>,
      VPIFrameConversion<sim::SimVPICallFinishOp>,
      VPIFrameConversion<sim::SimVPIUserSystemTaskOp>,
      DisableChildrenConversion, ControlEnterConversion, ControlLeaveConversion,
      ControlDisableConversion, ControlDisableSelectedConversion,
      ControlMatchConversion, ControlEscapePendingConversion,
      VirtualInterfaceNullConversion, ChandleNullConversion,
      ChandleEqualConversion, VirtualInterfaceBindConversion,
      VirtualInterfaceCastConversion, VirtualInterfaceScopeConversion,
      VirtualInterfaceEqualConversion, ProcessNullConversion,
      ProcessCurrentConversion, ProcessEqualConversion, ProcessStatusConversion,
      ProcessEventPendingConversion, ProcessRandomStateConversion,
      ProcessSetRandomStateConversion, MonitorRegisterConversion,
      MonitorControlConversion, MonitorReadConversion, MonitorChangedConversion,
      MonitorFlagConversion<sim::SimMonitorCurrentOp,
                            NativeRuntimeEntry::MonitorCurrent>,
      MonitorFlagConversion<sim::SimMonitorEnabledOp,
                            NativeRuntimeEntry::MonitorEnabled>,
      FileEpochConversion, FileBoundChannelsConversion>(converter, context);
  patterns.add<ProcessOwnUpdatesConversion>(converter, context);
  patterns.add<OnceConversion<sim::SimStaticOnceOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::StaticOnce));
  patterns.add<OnceConversion<sim::SimDeferredOnceOp>>(
      converter, context,
      getNativeRuntimeSymbol(NativeRuntimeEntry::DeferredOnce));
  patterns.add<DeferredEnqueueConversion, DeferredFlushConversion,
               DeferredMatureConversion, AssertionControlConversion,
               AssertionControlDynamicConversion, AssertionEnabledConversion,
               AssertionActionStateConversion, AssertionKillEpochConversion>(
      converter, context);
}

} // namespace talos::detail
