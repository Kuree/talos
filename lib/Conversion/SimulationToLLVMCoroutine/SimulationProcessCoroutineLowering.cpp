//===- SimulationProcessCoroutineLowering.cpp - Native process lowering ===//

#include "SimulationProcessCoroutineLowering.h"
#include "NativeRuntimeCalls.h"
#include "SimulationProcessRuntimeABI.h"
#include "SimulationProcessWrapperLowering.h"
#include "talos/Dialect/Native/NativeDialect.h"
#include "talos/Dialect/Schedule/EvalRoles.h"
#include "talos/Dialect/Schedule/ScheduleEnums.h"
#include "talos/Dialect/Schedule/ScheduleFields.h"
#include "talos/Dialect/Schedule/ScheduleMetadata.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "talos/Analysis/SimulationAnalysis.h"
#include "talos/Analysis/SimulationProcessFrameAnalysis.h"
#include "talos/Conversion/SimulationRuntime.h"
#include "talos/Conversion/SimulationTimeLowering.h"
#include "talos/Dialect/Runtime/RuntimeOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/Runtime.h"

#include "mlir/Dialect/Arith/IR/Arith.h"
#include "mlir/Dialect/ControlFlow/IR/ControlFlowOps.h"
#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/Dialect/LLVMIR/LLVMDialect.h"
#include "mlir/IR/IRMapping.h"
#include "mlir/IR/Matchers.h"
#include "mlir/Interfaces/ControlFlowInterfaces.h"

#include "llvm/ADT/SetVector.h"

#include <cstddef>
#include <iterator>
#include <limits>

using namespace mlir;

namespace talos::detail {

namespace {

uint32_t suspensionKind(Operation *operation) {
  return TypeSwitch<Operation *, uint32_t>(operation)
      .Case<schedule::NativeSuspendDelayOp>(
          [](auto) { return TALOS_RT_SUSPEND_DELAY; })
      .Case<schedule::NativeSuspendChangeOp>(
          [](auto) { return TALOS_RT_SUSPEND_CHANGE; })
      .Case<schedule::NativeSuspendEdgeOp, schedule::NativeSuspendEdgeIffOp,
            schedule::NativeSuspendAnyOp, schedule::NativeSuspendClockSetOp>(
          [](auto) { return TALOS_RT_SUSPEND_EDGE; })
      .Case<schedule::NativeSuspendEventOp>(
          [](auto) { return TALOS_RT_SUSPEND_EVENT; })
      .Case<schedule::NativeSuspendEventOrderOp>(
          [](auto) { return TALOS_RT_SUSPEND_EVENT_ORDER; })
      .Case<schedule::NativeSuspendMailboxOp>(
          [](auto) { return TALOS_RT_SUSPEND_MAILBOX; })
      .Case<schedule::NativeSuspendSemaphoreOp>(
          [](auto) { return TALOS_RT_SUSPEND_SEMAPHORE; })
      .Case<schedule::NativeSuspendAwaitOp>(
          [](auto) { return TALOS_RT_SUSPEND_AWAIT; })
      .Case<schedule::NativeSuspendJoinOp>(
          [](auto) { return TALOS_RT_SUSPEND_JOIN; })
      .Case<schedule::NativeSuspendForeverOp>(
          [](auto) { return TALOS_RT_SUSPEND_FOREVER; })
      .Case<schedule::NativeSuspendChildrenOp>(
          [](auto) { return TALOS_RT_SUSPEND_CHILDREN; })
      .Case<schedule::NativeSuspendObserveOp>(
          [](auto) { return TALOS_RT_SUSPEND_OBSERVER; })
      .Default([](Operation *) { return TALOS_RT_SUSPEND_NONE; });
}

void addFrameAttributes(LLVM::LLVMFuncOp ramp,
                        const SimulationProcessFrameAnalysis &analysis,
                        OpBuilder &builder) {
  SmallVector<int32_t> continuationIDs;
  for (uint32_t continuation : analysis.getContinuations())
    continuationIDs.push_back(static_cast<int32_t>(continuation));
  SmallVector<Attribute> fields;
  for (const ProcessFrameField &field : analysis.getFields())
    fields.push_back(native::FrameFieldAttr::get(
        builder.getContext(), static_cast<uint32_t>(field.kind),
        static_cast<uint32_t>(field.flags), field.offset, field.size,
        field.alignment, field.reserved));
  native::set<native::Frame>(
      ramp, native::FrameAttr::get(
                builder.getContext(), analysis.getFrameSize(),
                analysis.getFrameAlignment(), analysis.getChecksum(),
                builder.getDenseI32ArrayAttr(continuationIDs),
                builder.getArrayAttr(fields)));
}

struct RampBlocks {
  Block *suspendReturn;
  Block *terminate;
  Block *cleanup;
  DenseMap<Block *, Block *> shims;
  bool directActivation = false;
  bool tableActivation = false;
};

Block *makeCoroutineReturnBlock(Region &region, Location location,
                                Value handle) {
  Block *block = new Block;
  region.push_back(block);
  OpBuilder builder(block, block->begin());
  Value unwind = llvmConstant(builder, location, builder.getI1Type(), 0);
  Value none = LLVM::NoneTokenOp::create(builder, location);
  LLVM::CoroEndOp::create(builder, location, builder.getI1Type(), handle,
                          unwind, none);
  LLVM::ReturnOp::create(builder, location, ValueRange{});
  return block;
}

/// Move the managed-root prologue of `block`, which ends at `end`, to the end
/// of `shim`. Type conversion puts the conversions of the block's arguments
/// before the prologue. They stay, as every edge into the block needs them.
LogicalResult moveManagedRootPrologue(Block *block, Operation *end,
                                      Block *shim) {
  SmallVector<Operation *> prefix;
  for (Operation &operation : *block) {
    prefix.push_back(&operation);
    if (&operation == end)
      break;
  }
  // The prologue is the writes that do not use an argument of the block, and
  // what they compute from.
  DenseSet<Operation *> usesArgument, prologue;
  for (Operation *operation : prefix)
    if (llvm::any_of(operation->getOperands(), [&](Value value) {
          if (auto argument = dyn_cast<BlockArgument>(value))
            return argument.getOwner() == block;
          return usesArgument.contains(value.getDefiningOp());
        }))
      usesArgument.insert(operation);
  for (Operation *operation : llvm::reverse(prefix)) {
    bool writes = operation == end ||
                  (operation->use_empty() && !isMemoryEffectFree(operation) &&
                   !usesArgument.contains(operation));
    if (writes || llvm::any_of(operation->getUsers(), [&](Operation *user) {
          return prologue.contains(user);
        }))
      prologue.insert(operation);
  }
  OpBuilder builder(shim, shim->end());
  IRMapping mapping;
  for (Operation *operation : prefix) {
    if (!prologue.contains(operation))
      continue;
    if (usesArgument.contains(operation))
      return operation->emitError(
          "managed-root prologue depends on a resumed value");
    bool shared = llvm::any_of(operation->getUsers(), [&](Operation *user) {
      return !prologue.contains(user);
    });
    if (shared && !isMemoryEffectFree(operation))
      return operation->emitError(
          "managed-root prologue has a result used after it");
    if (shared) {
      builder.clone(*operation, mapping);
      continue;
    }
    operation->moveBefore(shim, shim->end());
    for (OpOperand &operand : operation->getOpOperands())
      operand.set(mapping.lookupOrDefault(operand.get()));
  }
  return success();
}

LogicalResult storeFrameValue(OpBuilder &builder, Location location,
                              Value frame, Value value, uint64_t offset,
                              uint32_t alignment) {
  if (!isa<IntegerType, Float32Type, Float64Type, LLVM::LLVMPointerType>(
          value.getType()))
    return failure();
  storeAt(builder, location, frame, offset, value, alignment);
  return success();
}

LogicalResult lowerSuspendTerminator(Operation *operation, Value instance,
                                     Value handle,
                                     const PreparedSuspendableProcess &process,
                                     const RampBlocks &blocks) {
  const auto &analysis = *process.analysis;
  IRRewriter builder(operation->getContext());
  builder.setInsertionPoint(operation);
  Location location = operation->getLoc();
  if (blocks.tableActivation) {
    auto index = native::get<native::TableWait>(operation);
    if (!index)
      return operation->emitError("table activation has an uncertified wait");
    LLVM::ReturnOp::create(
        builder, location,
        llvmConstant(builder, location, builder.getI32Type(), index.getInt()));
    builder.eraseOp(operation);
    return success();
  }
  auto branch = cast<BranchOpInterface>(operation);
  auto continuationAttr =
      ::talos::schedule::get<::talos::schedule::Field::NativeContinuation>(
          operation);
  auto waitOffsetAttr =
      ::talos::schedule::get<::talos::schedule::Field::NativeWaitOffset>(
          operation);
  auto waitSizeAttr =
      ::talos::schedule::get<::talos::schedule::Field::NativeWaitSize>(
          operation);
  if (!continuationAttr || !waitOffsetAttr || !waitSizeAttr)
    return operation->emitError("missing coroutine frame analysis metadata");
  uint32_t continuationID = continuationAttr.getInt();
  Block *continuation = operation->getSuccessor(0);
  ArrayRef<ProcessFrameValue> layout =
      analysis.getContinuationLayout(continuationID);
  SmallVector<Value> operands(
      branch.getSuccessorOperands(0).getForwardedOperands().begin(),
      branch.getSuccessorOperands(0).getForwardedOperands().end());
  Value frame = loadAt(builder, location, instance, kInstanceFrameField,
                       LLVM::LLVMPointerType::get(builder.getContext()), 8);
  size_t physical = 0;
  for (const ProcessFrameValue &slot : layout) {
    if (physical >= operands.size() ||
        failed(storeFrameValue(builder, location, frame, operands[physical++],
                               slot.valueOffset, slot.alignment)))
      return operation->emitError("cannot store continuation value in frame");
    if (slot.hasSecondaryStorage()) {
      if (physical >= operands.size() ||
          failed(storeFrameValue(builder, location, frame, operands[physical++],
                                 slot.getSecondaryOffset(), slot.alignment)))
        return operation->emitError(
            "cannot store secondary continuation value in frame");
    }
  }
  if (physical != operands.size())
    return operation->emitError(
        "converted continuation arity disagrees with frame analysis");

  if (native::has<native::SynchronousTaskCall>(operation)) {
    // The ordinary call ran before this canonical transfer boundary. Keep
    // continuation ownership/reloads without creating or scheduling a task.
    storeAt(
        builder, location, instance, kInstanceContinuationField,
        llvmConstant(builder, location, builder.getI32Type(), continuationID),
        4);
    LLVM::BrOp::create(builder, location, blocks.shims.lookup(continuation));
    builder.eraseOp(operation);
    return success();
  }

  if (auto control = dyn_cast<schedule::NativeProcessControlOp>(operation)) {
    Type i32 = builder.getI32Type();
    Type i64 = builder.getI64Type();
    Value disposition = entryAlloca(builder, location, i32, 1, 4);
    LLVM::StoreOp::create(
        builder, location,
        llvmConstant(builder, location, i32, TALOS_RT_PROCESS_CONTROL_CONTINUE),
        disposition, 4);
    auto [context, lane] = managedContextAndLane(builder, location);
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            builder, location, TypeRange{i32},
            getNativeRuntimeCallee(builder.getContext(),
                                   NativeRuntimeEntry::ProcessControl),
            ValueRange{context, control.getProcess(),
                       llvmConstant(builder, location, i32,
                                    static_cast<uint32_t>(control.getKind())),
                       disposition})
            .getResult();

    Region *region = operation->getParentRegion();
    Block *dispatch = new Block;
    Block *continueAction = new Block;
    Block *suspendAction = new Block;
    Block *killAction = new Block;
    Block *yield = new Block;
    Block *failed = new Block;
    failed->addArgument(i32, location);
    region->push_back(dispatch);
    region->push_back(continueAction);
    region->push_back(suspendAction);
    region->push_back(killAction);
    region->push_back(yield);
    region->push_back(failed);

    Value succeeded = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    LLVM::CondBrOp::create(builder, location, succeeded, dispatch, failed,
                           status);

    builder.setInsertionPointToStart(dispatch);
    Value selected =
        LLVM::LoadOp::create(builder, location, i32, disposition, 4);
    SmallVector<APInt> cases{
        APInt(32, TALOS_RT_PROCESS_CONTROL_CONTINUE),
        APInt(32, TALOS_RT_PROCESS_CONTROL_SUSPEND_CURRENT),
        APInt(32, TALOS_RT_PROCESS_CONTROL_KILL_CURRENT)};
    SmallVector<Block *> destinations{continueAction, suspendAction,
                                      killAction};
    SmallVector<ValueRange> destinationOperands(3);
    LLVM::SwitchOp::create(builder, location, selected, failed,
                           ValueRange{llvmConstant(builder, location, i32,
                                                   TALOS_RT_INVALID_ARGUMENT)},
                           cases, destinations, destinationOperands,
                           ArrayRef<int32_t>{});

    builder.setInsertionPointToStart(continueAction);
    LLVM::BrOp::create(builder, location, blocks.shims.lookup(continuation));

    builder.setInsertionPointToStart(suspendAction);
    publishAction(builder, location, instance,
                  TALOS_RT_FRAGMENT_PROCESS_SUSPEND, TALOS_RT_SUSPEND_NONE,
                  continuationID, TALOS_RT_FRAGMENT_FLAGS_NONE,
                  llvmConstant(builder, location, i64, 0), 0);
    LLVM::BrOp::create(builder, location, yield);

    builder.setInsertionPointToStart(killAction);
    publishAction(builder, location, instance, TALOS_RT_FRAGMENT_TERMINATE,
                  TALOS_RT_SUSPEND_NONE, 0, TALOS_RT_FRAGMENT_FLAGS_NONE,
                  llvmConstant(builder, location, i64, 0), 0);
    LLVM::BrOp::create(builder, location, yield);

    builder.setInsertionPointToStart(failed);
    LLVM::CallOp::create(
        builder, location, TypeRange{},
        getNativeRuntimeCallee(builder.getContext(),
                               NativeRuntimeEntry::SchedulerFail),
        ValueRange{context, failed->getArgument(0)});
    LLVM::BrOp::create(builder, location, blocks.terminate);

    builder.setInsertionPointToStart(yield);
    Value final = llvmConstant(builder, location, builder.getI1Type(), 0);
    Value save = LLVM::CoroSaveOp::create(
        builder, location, TokenType::get(builder.getContext()),
        handle);
    Value state = LLVM::CoroSuspendOp::create(builder, location,
                                              builder.getI8Type(), save, final);
    SmallVector<Block *> resumeDestinations{blocks.shims.lookup(continuation),
                                            blocks.cleanup};
    SmallVector<ValueRange> resumeOperands(2);
    SmallVector<APInt> resumeCases{APInt(8, 0), APInt(8, 1)};
    LLVM::SwitchOp::create(builder, location, state, blocks.suspendReturn,
                           ValueRange{}, resumeCases, resumeDestinations,
                           resumeOperands, ArrayRef<int32_t>{});
    builder.eraseOp(operation);
    return success();
  }

  if (auto boundary = dyn_cast<schedule::NativeControlBoundaryOp>(operation)) {
    auto [context, lane] = managedContextAndLane(builder, location);
    (void)lane;
    Value status =
        LLVM::CallOp::create(
            builder, location, TypeRange{builder.getI32Type()},
            getNativeRuntimeCallee(builder.getContext(),
                                   NativeRuntimeEntry::ControlBoundary),
            ValueRange{context, boundary.getActivation(),
                       llvmConstant(builder, location, builder.getI32Type(),
                                    continuationID)})
            .getResult();
    LLVM::CallOp::create(
        builder, location, TypeRange{},
        getNativeRuntimeCallee(builder.getContext(),
                               NativeRuntimeEntry::SchedulerFail),
        ValueRange{context, status});
    cf::BranchOp::create(builder, location, boundary.getBody());
    builder.eraseOp(operation);
    return success();
  }

  if (auto task = dyn_cast<schedule::NativeClassVirtualTaskCallOp>(operation)) {
    Type pointer = LLVM::LLVMPointerType::get(builder.getContext());
    Type i32 = builder.getI32Type();
    Type i64 = builder.getI64Type();
    auto sizesAttr = native::get<native::MethodArgumentSizes>(task);
    auto rootsAttr = native::get<native::MethodArgumentRoots>(task);
    auto referencesAttr = native::get<native::TransferredReferences>(task);
    if (!sizesAttr ||
        static_cast<uint64_t>(sizesAttr.size()) != task.getArguments().size() ||
        !rootsAttr || (rootsAttr.size() % 4) != 0 || !referencesAttr)
      return task.emitOpError("has malformed native argument metadata");
    Type argumentType =
        LLVM::LLVMStructType::getLiteral(builder.getContext(), {pointer, i64});
    Value argumentArray = LLVM::ZeroOp::create(builder, location, pointer);
    SmallVector<Value> argumentStorage;
    if (!task.getArguments().empty()) {
      argumentArray = entryAlloca(builder, location, argumentType,
                                  task.getArguments().size(), 8);
      for (auto [index, argument] : llvm::enumerate(task.getArguments())) {
        if (sizesAttr[index] <= 0)
          return task.emitOpError("has an invalid native argument size");
        Value data = entryAlloca(builder, location, argument.getType(), 1, 8);
        argumentStorage.push_back(data);
        LLVM::StoreOp::create(builder, location, argument, data, 1);
        Value record = LLVM::ZeroOp::create(builder, location, argumentType);
        record = insertValue(builder, location, record, data, 0);
        record = insertValue(
            builder, location, record,
            llvmConstant(builder, location, i64, sizesAttr[index]), 1);
        LLVM::StoreOp::create(
            builder, location, record,
            byteGEP(builder, location, argumentArray, index * 16), 8);
      }
    }
    Value outActivation = entryAlloca(builder, location, i64, 1, 8);
    LLVM::StoreOp::create(builder, location,
                          llvmConstant(builder, location, i64, 0),
                          outActivation, 8);
    storeAt(builder, location, instance, kInstanceContinuationField,
            llvmConstant(builder, location, i32, continuationID), 4);
    auto [context, lane] = managedContextAndLane(builder, location);
    Block *dispatch = new Block;
    Block *activated = new Block;
    Block *failed = new Block;
    failed->addArgument(i32, location);
    operation->getParentRegion()->push_back(dispatch);
    operation->getParentRegion()->push_back(activated);
    operation->getParentRegion()->push_back(failed);

    Value rootRecord;
    if (!rootsAttr.empty()) {
      Type rootType = LLVM::LLVMStructType::getLiteral(
          builder.getContext(), {pointer, i64, pointer, i64});
      uint64_t rootCount = rootsAttr.size() / 4;
      Value count = llvmConstant(builder, location, i64, rootCount);
      Value rootSlots = entryAlloca(builder, location, i64, rootCount, 8);
      rootRecord = entryAlloca(builder, location, rootType, 1, 8);
      LLVM::StoreOp::create(builder, location,
                            LLVM::ZeroOp::create(builder, location, rootType),
                            rootRecord, 8);
      for (uint64_t index = 0; index != rootCount; ++index) {
        int64_t argumentIndex = rootsAttr[index * 4];
        int64_t byteOffset = rootsAttr[index * 4 + 1];
        int64_t kindMask = rootsAttr[index * 4 + 2];
        int64_t conditional = rootsAttr[index * 4 + 3];
        if (argumentIndex < 0 ||
            static_cast<uint64_t>(argumentIndex) >= argumentStorage.size() ||
            byteOffset < 0 || sizesAttr[argumentIndex] < 0 || kindMask <= 0 ||
            static_cast<uint64_t>(kindMask) > TALOS_RT_MANAGED_ROOT_KIND_ALL ||
            (conditional != 0 && conditional != 1) ||
            static_cast<uint64_t>(byteOffset) >
                static_cast<uint64_t>(sizesAttr[argumentIndex]) ||
            sizeof(talos_rt_managed_word_v1) >
                static_cast<uint64_t>(sizesAttr[argumentIndex]) -
                    static_cast<uint64_t>(byteOffset))
          return task.emitOpError("has an invalid native argument root");
        Value root = LLVM::LoadOp::create(
            builder, location, i64,
            byteGEP(builder, location, argumentStorage[argumentIndex],
                    byteOffset),
            1);
        if (conditional)
          root =
              LLVM::CallOp::create(
                  builder, location, TypeRange{i64},
                  getNativeRuntimeCallee(builder.getContext(),
                                         NativeRuntimeEntry::GcCandidateRoot),
                  ValueRange{context, root,
                             llvmConstant(builder, location, i32, kindMask)})
                  .getResult();
        LLVM::StoreOp::create(
            builder, location, root,
            elementGEP(builder, location, rootSlots, i64, index), 8);
      }
      Value pushStatus =
          LLVM::CallOp::create(builder, location, TypeRange{i32},
                               getNativeRuntimeCallee(
                                   builder.getContext(),
                                   NativeRuntimeEntry::GcManagedRootRangePush),
                               ValueRange{lane, rootRecord, rootSlots, count})
              .getResult();
      Value pushed = arith::CmpIOp::create(
          builder, location, arith::CmpIPredicate::eq, pushStatus,
          llvmConstant(builder, location, i32, TALOS_RT_OK));
      LLVM::CondBrOp::create(builder, location, pushed, dispatch, failed,
                             pushStatus);
    } else {
      LLVM::BrOp::create(builder, location, dispatch);
    }

    builder.setInsertionPointToStart(dispatch);
    SmallVector<Value> activationArguments{
        lane, managedObjectPointer(builder, location, task.getReceiver())};
    StringRef activationName =
        getNativeRuntimeSymbol(NativeRuntimeEntry::MethodTaskActivate);
    auto target = process.interfaceTasks.find(operation);
    if (target != process.interfaceTasks.end()) {
      activationName = getNativeRuntimeSymbol(
          NativeRuntimeEntry::InterfaceMethodTaskActivate);
      activationArguments.push_back(
          llvmConstant(builder, location, i64, target->second.ownerID));
      activationArguments.push_back(
          llvmConstant(builder, location, i64, target->second.ordinal));
    } else {
      activationArguments.push_back(
          llvmConstant(builder, location, i64, task.getSlot()));
    }
    activationArguments.push_back(
        llvmConstant(builder, location, i64, task.getSignatureId()));
    activationArguments.push_back(argumentArray);
    activationArguments.push_back(
        llvmConstant(builder, location, i32, task.getArguments().size()));
    activationArguments.push_back(outActivation);
    Value status = LLVM::CallOp::create(
                       builder, location, TypeRange{i32},
                       SymbolRefAttr::get(builder.getContext(), activationName),
                       activationArguments)
                       .getResult();
    if (rootRecord) {
      Value popStatus =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(builder.getContext(),
                                     NativeRuntimeEntry::GcManagedRootRangePop),
              ValueRange{lane, rootRecord})
              .getResult();
      LLVM::CallOp::create(
          builder, location, TypeRange{},
          getNativeRuntimeCallee(builder.getContext(),
                                 NativeRuntimeEntry::SchedulerFail),
          ValueRange{context, popStatus});
    }
    Value succeeded = arith::CmpIOp::create(
        builder, location, arith::CmpIPredicate::eq, status,
        llvmConstant(builder, location, i32, TALOS_RT_OK));
    LLVM::CondBrOp::create(builder, location, succeeded, activated, failed,
                           status);

    builder.setInsertionPointToStart(failed);
    for (int64_t index : referencesAttr.asArrayRef()) {
      if (index < 0 || static_cast<uint64_t>(index) >= task.getValues().size())
        return task.emitOpError("has an invalid transferred-reference index");
      Value releaseStatus =
          LLVM::CallOp::create(
              builder, location, TypeRange{i32},
              getNativeRuntimeCallee(builder.getContext(),
                                     NativeRuntimeEntry::NativeStateRelease),
              ValueRange{context, task.getValues()[index],
                         llvmConstant(builder, location, i32, 0)})
              .getResult();
      LLVM::CallOp::create(
          builder, location, TypeRange{},
          getNativeRuntimeCallee(builder.getContext(),
                                 NativeRuntimeEntry::SchedulerFail),
          ValueRange{context, releaseStatus});
    }
    LLVM::CallOp::create(
        builder, location, TypeRange{},
        getNativeRuntimeCallee(builder.getContext(),
                               NativeRuntimeEntry::SchedulerFail),
        ValueRange{context, failed->getArgument(0)});
    LLVM::BrOp::create(builder, location, blocks.terminate);

    builder.setInsertionPointToStart(activated);
    Value activation =
        LLVM::LoadOp::create(builder, location, i64, outActivation, 8);
    publishAction(builder, location, instance, TALOS_RT_FRAGMENT_TASK_CALL,
                  TALOS_RT_SUSPEND_NONE, continuationID,
                  TALOS_RT_FRAGMENT_FLAGS_NONE, activation, 0);
    Value final = llvmConstant(builder, location, builder.getI1Type(), 0);
    Value save = LLVM::CoroSaveOp::create(
        builder, location, TokenType::get(builder.getContext()),
        handle);
    Value state = LLVM::CoroSuspendOp::create(builder, location,
                                              builder.getI8Type(), save, final);
    SmallVector<Block *> destinations{blocks.shims.lookup(continuation),
                                      blocks.cleanup};
    SmallVector<ValueRange> destinationOperands(2);
    SmallVector<APInt> caseValues{APInt(8, 0), APInt(8, 1)};
    LLVM::SwitchOp::create(builder, location, state, blocks.suspendReturn,
                           ValueRange{}, caseValues, destinations,
                           destinationOperands, ArrayRef<int32_t>{});
    builder.eraseOp(operation);
    return success();
  }

  if (auto task = dyn_cast<schedule::NativeTaskCallOp>(operation)) {
    Type i32 = builder.getI32Type();
    Type i64 = builder.getI64Type();
    storeAt(builder, location, instance, kInstanceContinuationField,
            llvmConstant(builder, location, i32, continuationID), 4);
    std::string helper = (task.getCallee() + ".__talos_activate").str();
    Value activation =
        LLVM::CallOp::create(builder, location, TypeRange{i64},
                             SymbolRefAttr::get(builder.getContext(), helper),
                             task.getArguments())
            .getResult();
    publishAction(builder, location, instance, TALOS_RT_FRAGMENT_TASK_CALL,
                  TALOS_RT_SUSPEND_NONE, continuationID,
                  TALOS_RT_FRAGMENT_FLAGS_NONE, activation, 0);
    // The task owns the next activation, not the caller's native stack.
    // Continuation operands have already been stored in the canonical frame.
    // Returning here lets the common driver execute/suspend the task and later
    // reenter just this caller at its saved continuation (1800-2023 13.3).
    if (blocks.directActivation) {
      cf::BranchOp::create(builder, location, blocks.suspendReturn);
      builder.eraseOp(operation);
      return success();
    }
    Value final = llvmConstant(builder, location, builder.getI1Type(), 0);
    Value save = LLVM::CoroSaveOp::create(
        builder, location, TokenType::get(builder.getContext()),
        handle);
    Value state = LLVM::CoroSuspendOp::create(builder, location,
                                              builder.getI8Type(), save, final);
    SmallVector<Block *> destinations{blocks.shims.lookup(continuation),
                                      blocks.cleanup};
    SmallVector<ValueRange> destinationOperands(2);
    SmallVector<APInt> caseValues{APInt(8, 0), APInt(8, 1)};
    LLVM::SwitchOp::create(builder, location, state, blocks.suspendReturn,
                           ValueRange{}, caseValues, destinations,
                           destinationOperands, ArrayRef<int32_t>{});
    builder.eraseOp(operation);
    return success();
  }

  uint64_t waitOffset = waitOffsetAttr.getInt();
  uint64_t waitSize = waitSizeAttr.getInt();
  uint32_t kind = suspensionKind(operation);
  uint32_t count = schedule::getNativeWaitEntryCount(operation);
  Value wait = byteGEP(builder, location, frame, waitOffset);
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  SmallVector<Operation *> observerBindings;
  if (isa<schedule::NativeSuspendObserveOp>(operation)) {
    if (failed(serializeComputedObserverWait(operation, wait, waitSize, builder,
                                             observerBindings)))
      return failure();
  } else {
    if (failed(serializeRuntimeWait(operation, wait, kind, count, builder,
                                    observerBindings)))
      return failure();
  }

  storeAt(builder, location, instance, kInstanceContinuationField,
          llvmConstant(builder, location, i32, continuationID), 4);
  uint32_t actionFlags = getRuntimeResumeActionFlags(operation);
  if (actionFlags == UINT32_MAX)
    return operation->emitError("has no executable resume region");
  publishAction(builder, location, instance, TALOS_RT_FRAGMENT_SUSPEND, kind,
                continuationID, TALOS_RT_ACTION_FRAME_WAIT_RECORD | actionFlags,
                llvmConstant(builder, location, i64, waitOffset), waitSize);

  // A certified group ends at this semantic boundary. Its live continuation
  // values and wait record are already in the canonical frame; returning the
  // action lets the shared event loop arbitrate tasks and NBA work without a
  // second coroutine frame or a saved native resume address.
  if (blocks.directActivation) {
    LLVM::ReturnOp::create(builder, location, ValueRange{});
    builder.eraseOp(operation);
    return success();
  }

  Value final = llvmConstant(builder, location, builder.getI1Type(), 0);
  Value save = LLVM::CoroSaveOp::create(
      builder, location, TokenType::get(builder.getContext()),
      handle);
  Value state = LLVM::CoroSuspendOp::create(builder, location,
                                            builder.getI8Type(), save, final);
  SmallVector<Block *> destinations{blocks.shims.lookup(continuation),
                                    blocks.cleanup};
  SmallVector<ValueRange> destinationOperands(2);
  SmallVector<APInt> caseValues{APInt(8, 0), APInt(8, 1)};
  LLVM::SwitchOp::create(builder, location, state, blocks.suspendReturn,
                         ValueRange{}, caseValues, destinations,
                         destinationOperands, ArrayRef<int32_t>{});
  builder.eraseOp(operation);
  for (Operation *binding : observerBindings)
    if (binding->use_empty())
      builder.eraseOp(binding);
  return success();
}

LogicalResult lowerFinalReturn(sim::SimReturnOp operation,
                               const RampBlocks &blocks) {
  if (!operation.getOperands().empty())
    return operation.emitError("suspendable process cannot return values");
  IRRewriter builder(operation->getContext());
  builder.setInsertionPoint(operation);
  cf::BranchOp::create(builder, operation.getLoc(), blocks.terminate);
  builder.eraseOp(operation);
  return success();
}

// Read a snapshot plane once in each activation that uses it. A live plane
// has a fixed allocation. An absent plane still takes the checked word load
// at each original use. Reload the current context at every native resume,
// including a handoff from bytecode (IEEE 1800-2023 4.5, 16.5.1).
void shareObservedSampledPlanes(
    sim::SimFuncOp function, const SimulationProcessFrameAnalysis &analysis) {
  if ((function.getHomeRegion() != sim::EventRegion::Observed &&
       function.getHomeRegion() != sim::EventRegion::Active) ||
      analysis.getSuspensions().size() != 1 ||
      analysis.getEntryCaptureLayout().empty() ||
      analysis.getEntryCaptureLayout().front().hasValueStorage())
    return;
  if (function
          .walk([](sim::SimTaskCallOp) { return WalkResult::interrupt(); })
          .wasInterrupted())
    return;
  Block &entry = function.getBody().front();
  if (entry.getNumArguments() == 0)
    return;
  SmallVector<LLVM::CallOp> reads[2];
  for (Operation *user : entry.getArgument(0).getUsers()) {
    auto context = dyn_cast<schedule::NativeContextOp>(user);
    if (!context)
      continue;
    for (Operation *consumer : context.getResult().getUsers()) {
      auto call = dyn_cast<LLVM::CallOp>(consumer);
      APInt selector;
      if (call && callsNativeRuntime(call, NativeRuntimeEntry::SampledPlane) &&
          matchPattern(call.getArgOperands()[1], m_ConstantInt(&selector)) &&
          selector.ule(1))
        reads[selector.getZExtValue()].push_back(call);
    }
  }
  if (reads[0].size() < 2 && reads[1].size() < 2)
    return;
  Block *resume = nullptr;
  for (Block &block : function.getBody()) {
    Operation *end = block.getTerminator();
    if (!sim::isSuspensionOp(end))
      continue;
    if (resume || end->getNumSuccessors() != 1)
      return;
    resume = end->getSuccessor(0);
  }
  if (!resume || resume == &entry)
    return;
  // The frame ABI predates native CFG rewriting. Use the live suspension's
  // successor and follow only nonsuspending paths in each activation.
  auto reachable = [](Block *start) {
    DenseSet<Block *> seen;
    SmallVector<Block *> work{start};
    while (!work.empty()) {
      Block *block = work.pop_back_val();
      if (seen.insert(block).second &&
          !sim::isSuspensionOp(block->getTerminator()))
        llvm::append_range(work, block->getSuccessors());
    }
    return seen;
  };
  auto initial = reachable(&entry), resumed = reachable(resume);
  for (size_t selector = 0; selector < std::size(reads); ++selector) {
    auto &calls = reads[selector];
    if (calls.size() < 2)
      continue;
    OpBuilder builder = OpBuilder::atBlockBegin(&entry);
    Location loc = function.getLoc();
    auto pointer = LLVM::LLVMPointerType::get(function.getContext());
    // A single activation dominates most reads. Carry its plane in SSA so
    // calls and stores in a different assertion cannot clobber its address.
    // Only a read reachable from both startup and resume needs a joined
    // value, since those activations can see different snapshots (16.5.1).
    bool hasSharedReads = llvm::any_of(calls, [&](LLVM::CallOp call) {
      Block *block = call->getBlock();
      return initial.contains(block) && resumed.contains(block);
    });
    Value slot;
    if (hasSharedReads)
      slot = entryAlloca(builder, loc, pointer, 1, 8);
    auto capture = [&](Block *start, const DenseSet<Block *> &blocks) -> Value {
      if (llvm::none_of(calls, [&](LLVM::CallOp call) {
            return blocks.contains(call->getBlock());
          }))
        return {};
      if (start == &entry && slot)
        builder.setInsertionPointAfter(slot.getDefiningOp());
      else
        builder.setInsertionPointToStart(start);
      Value context = schedule::NativeContextOp::create(builder, loc, pointer,
                                                        entry.getArgument(0));
      Value index = llvmConstant(builder, loc, builder.getI32Type(), selector);
      Value base = LLVM::CallOp::create(builder, loc, TypeRange{pointer},
                                        calls.front().getCalleeAttr(),
                                        ValueRange{context, index})
                       .getResult();
      if (slot)
        LLVM::StoreOp::create(builder, loc, base, slot, 8);
      return base;
    };
    Value first = capture(&entry, initial);
    Value next = capture(resume, resumed);
    for (LLVM::CallOp call : calls) {
      Block *block = call->getBlock();
      bool atStart = initial.contains(block), atResume = resumed.contains(block);
      if (!atStart && !atResume)
        continue;
      Value base = atStart ? first : next;
      if (atStart && atResume) {
        builder.setInsertionPoint(call);
        base = LLVM::LoadOp::create(builder, call.getLoc(), pointer, slot, 8);
      }
      call.getResult().replaceAllUsesWith(base);
      call.erase();
    }
  }
}

} // namespace

FailureOr<PreparedSuspendableProcess> prepareSuspendableProcess(
    sim::SimFuncOp function, const SimulationProcessFrameAnalysis &analysis,
    bool copyActivation, std::optional<NativeTableProcess> tableProcess) {
  if (failed(lowerSimulationTimeOperations(function)))
    return failure();
  shareObservedSampledPlanes(function, analysis);
  ModuleOp module = function->getParentOfType<ModuleOp>();
  OpBuilder builder(function);
  Location location = function.getLoc();
  MLIRContext *context = function.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  Type i32 = builder.getI32Type();
  std::string baseName = function.getSymName().str();
  uint64_t stableID = function.getCodeUnitId().value_or(
      stableProcessID(baseName) &
      static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
  bool unmanagedNative = native::has<native::Unmanaged>(function);
  if (tableProcess) {
    bool valid = unmanagedNative;
    SmallVector<bool> seen(tableProcess->waits.size(), false);
    function.walk([&](Operation *op) {
      if (!sim::isSuspensionOp(op))
        return;
      auto index = native::get<native::TableWait>(op);
      auto continuation =
          schedule::get<schedule::Field::NativeContinuation>(op);
      if (!isa<schedule::NativeSuspendChangeOp, schedule::NativeSuspendEdgeOp,
               schedule::NativeSuspendAnyOp>(op) ||
          !index || !continuation || index.getInt() < 0 ||
          uint64_t(index.getInt()) >= tableProcess->waits.size()) {
        valid = false;
        return;
      }
      unsigned row = index.getInt();
      auto &wait = tableProcess->waits[row];
      auto widths = schedule::get<schedule::Field::NativeWaitWidths>(op);
      if (seen[row] || wait.continuation != continuation.getInt() || !widths ||
          static_cast<size_t>(widths.size()) != wait.watches.size()) {
        valid = false;
        return;
      }
      for (auto [width, watch] :
           llvm::zip_equal(widths.asArrayRef(), wait.watches))
        if (uint32_t(width) != watch.width)
          valid = false;
      seen[row] = true;
      wait.actionFlags = getRuntimeResumeActionFlags(op);
      if (wait.actionFlags == UINT32_MAX)
        valid = false;
      wait.flags = 0;
      if (schedule::has<schedule::metadata::topLevelWildcardWait>(op) ||
          schedule::has<schedule::metadata::proceduralEventWait>(op))
        wait.flags = TALOS_RT_WAIT_SUPPRESS_ACTIVE_SELF;
      if (schedule::has<schedule::metadata::ownUpdatesIgnoredWait>(op))
        wait.flags |= TALOS_RT_WAIT_SUPPRESS_OWN_UPDATES;
      if (schedule::has<schedule::Field::ConditionWait>(op))
        wait.flags |= TALOS_RT_WAIT_CONDITION;
    });
    if (!valid || !llvm::all_of(seen, [](bool value) { return value; }))
      tableProcess.reset();
  }

  bool taskCaller = false;
  // Resolve class and method declarations while the module still owns the
  // block. The parallel ramp workers only need the two interface operands.
  DenseMap<Operation *, PreparedSuspendableProcess::InterfaceTask>
      interfaceTasks;
  auto calls = function.walk([&](Operation *op) {
    if (isa<schedule::NativeTaskCallOp>(op))
      taskCaller = true;
    auto task = dyn_cast<schedule::NativeClassVirtualTaskCallOp>(op);
    if (!task)
      return WalkResult::advance();
    auto method =
        SymbolTable::lookupNearestSymbolFrom<schedule::NativeMethodOp>(
            task, task.getMethodAttr());
    auto owner =
        method ? SymbolTable::lookupNearestSymbolFrom<sim::SimClassDeclOp>(
                     method, method.getOwnerAttr())
               : sim::SimClassDeclOp{};
    if (!method || !owner) {
      task.emitOpError("virtual task descriptor is missing");
      return WalkResult::interrupt();
    }
    if (owner.getIsInterface()) {
      if (!method.getInterfaceOrdinalAttr()) {
        task.emitOpError("interface task has no dispatch ordinal");
        return WalkResult::interrupt();
      }
      interfaceTasks[task] = {owner.getId(), *method.getInterfaceOrdinal()};
    }
    return WalkResult::advance();
  });
  if (calls.wasInterrupted())
    return failure();
  // A certified copy has no native state between activations. Its fallback
  // can use the same canonical continuation even when an eval body exists.
  // A generated region body with one suspension reconstructs its
  // continuation arguments from canonical state, so it has the same property.
  // Its fragment fallback runs at startup and under descriptor scheduling;
  // as an ordinary entry it needs no coroutine frame, which would otherwise
  // hold the whole fused body's state across runtime calls. Closed evaluators
  // that call tasks keep their coroutine fallback.
  bool hasEvalBody =
      ::talos::schedule::has<::talos::schedule::Field::EvalBody>(function);
  bool regionActivation =
      !(taskCaller && hasEvalBody) &&
      ::talos::schedule::has<schedule::metadata::nativeRegionBody>(function) &&
      ::talos::schedule::has<
          schedule::metadata::evalReconstructsContinuationArgs>(function) &&
      analysis.getSuspensions().size() == 1;
  bool directActivation =
      unmanagedNative && (tableProcess.has_value() || copyActivation ||
                          regionActivation || (taskCaller && !hasEvalBody));
  if (directActivation)
    function.walk([&](Operation *operation) {
      if (!sim::isSuspensionOp(operation))
        return;
      if (!isa<schedule::NativeSuspendChangeOp, schedule::NativeSuspendEdgeOp,
               schedule::NativeSuspendAnyOp, schedule::NativeSuspendDelayOp,
               schedule::NativeTaskCallOp>(operation)) {
        directActivation = false;
        return;
      }
      // Raw addresses may point into a native activation's stack. Until an
      // escape proof establishes their lifetime, keep the coroutine frame.
      // Canonical design references are stable integer handles, not pointers.
      auto forwarded = cast<BranchOpInterface>(operation)
                           .getSuccessorOperands(0)
                           .getForwardedOperands();
      if (llvm::any_of(forwarded, [](Value value) {
            return isa<LLVM::LLVMPointerType>(value.getType());
          }))
        directActivation = false;
    });
  if (!directActivation)
    tableProcess.reset();
  std::string rampName = baseName + (tableProcess       ? ".__talos_table_body"
                                     : directActivation ? ".__talos_group_body"
                                                        : ".__talos_coro_ramp");
  SmallVector<Type> parameters =
      tableProcess ? SmallVector<Type>{pointer, i32}
                   : SmallVector<Type>{pointer, i32, pointer, pointer};
  auto ramp = LLVM::LLVMFuncOp::create(
      builder, location, rampName,
      LLVM::LLVMFunctionType::get(
          tableProcess ? i32 : Type(LLVM::LLVMVoidType::get(context)),
          parameters, false));
  if (!directActivation)
    ramp->setAttr(
        "passthrough",
        builder.getArrayAttr({builder.getStringAttr("presplitcoroutine")}));
  copyNativePartition(function, ramp);
  schedule::inheritEvalRoles(function, ramp);
  addFrameAttributes(ramp, analysis, builder);
  bool virtualOwner = native::has<native::VirtualOwner>(function);
  ramp.getBody().takeBody(function.getBody());
  function.erase();

  for (Block &block : ramp.getBody())
    for (BlockArgument argument : block.getArguments())
      argument.setType(convertProcessType(argument.getType(), context));
  return PreparedSuspendableProcess{module,
                                    ramp,
                                    location,
                                    std::move(baseName),
                                    stableID,
                                    &analysis,
                                    unmanagedNative,
                                    directActivation,
                                    std::move(tableProcess),
                                    virtualOwner,
                                    std::move(interfaceTasks)};
}

LogicalResult
lowerPreparedSuspendableProcess(PreparedSuspendableProcess &process) {
  LLVM::LLVMFuncOp ramp = process.ramp;
  Location location = process.location;
  const SimulationProcessFrameAnalysis &analysis = *process.analysis;
  MLIRContext *context = ramp.getContext();
  Type pointer = LLVM::LLVMPointerType::get(context);
  OpBuilder builder(context);
  Type i32 = builder.getI32Type();
  Type i64 = builder.getI64Type();
  if (failed(lowerNativeDPICalls(ramp)))
    return failure();

  if (failed(lowerNativeFunctionBody(ramp, NativeReturnLowering::None,
                                     NativeCallResultLowering::Preserve)))
    return failure();

  Block *oldEntry = &ramp.getBody().front();
  Block *entry = new Block;
  for (Type type : ramp.getFunctionType().getParams())
    entry->addArgument(type, location);
  ramp.getBody().getBlocks().insert(ramp.getBody().begin(), entry);
  Block *requirements = new Block;
  Block *execute = new Block;
  if (!process.tableProcess)
    ramp.getBody().push_back(requirements);
  ramp.getBody().push_back(execute);
  builder.setInsertionPointToStart(entry);
  Value zero32 = llvmConstant(builder, location, i32, 0);
  Value null = LLVM::ZeroOp::create(builder, location, pointer);
  Value id;
  if (!process.directActivation)
    id = LLVM::CoroIdOp::create(builder, location,
                                TokenType::get(context), zero32, null,
                                null, null);
  if (process.tableProcess) {
    delete requirements;
    cf::BranchOp::create(builder, location, execute);
  } else {
    Value requirementsMode =
        arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                              entry->getArgument(1), zero32);
    cf::CondBranchOp::create(builder, location, requirementsMode, requirements,
                             ValueRange{}, execute, ValueRange{});

    builder.setInsertionPointToStart(requirements);
    Value size =
        process.directActivation
            ? llvmConstant(builder, location, i64, 0)
            : LLVM::CoroSizeOp::create(builder, location, i64).getResult();
    Value alignment =
        process.directActivation
            ? llvmConstant(builder, location, i64, 1)
            : LLVM::CoroAlignOp::create(builder, location, i64).getResult();
    LLVM::StoreOp::create(builder, location, size, entry->getArgument(2), 8);
    LLVM::StoreOp::create(builder, location, alignment, entry->getArgument(3),
                          8);
    LLVM::ReturnOp::create(builder, location, ValueRange{});
  }

  builder.setInsertionPointToStart(execute);
  Value instance = entry->getArgument(0);
  if (process.tableProcess) {
    Value currentContext = LLVM::AddressOfOp::create(builder, location, pointer,
                                                     "__talos_current_context");
    LLVM::StoreOp::create(
        builder, location,
        loadAt(builder, location, instance, kInstanceContextField, pointer, 0),
        currentContext, 8);
  }
  Value handle;
  if (!process.directActivation) {
    Value allocation = loadAt(builder, location, instance,
                              kInstanceAllocationField, pointer, 0);
    Value scratchOffset =
        loadAt(builder, location, instance, kInstanceScratchField, i64, 8);
    Value scratch =
        LLVM::GEPOp::create(builder, location, pointer, builder.getI8Type(),
                            allocation, ValueRange{scratchOffset});
    handle = LLVM::CoroBeginOp::create(builder, location, pointer, id, scratch);
    storeAt(builder, location, instance, kInstanceNativeHandleField, handle, 0);
  }

  // Fixed ABI temporaries and managed-root records were deliberately hoisted
  // to the source function entry. Late capture specialization can also put
  // constants there after continuation operands were threaded through the CFG.
  // The ramp's new dispatch entry can resume directly at a continuation shim,
  // bypassing the source block. Move allocas to the ramp's execute block so
  // they dominate initial execution and every resume and become stable
  // coroutine frame storage instead of per-iteration stack growth. Hoist
  // operand-free ConstantLike ops too: an NBA's known-zero unknown plane, for
  // example, must dominate a resumed commit even when it bypasses the source
  // entry.
  SmallVector<LLVM::AllocaOp> activationAllocas;
  SmallVector<LLVM::GEPOp> activationAddresses;
  SmallVector<Operation *> activationConstants;
  for (Operation &op : *oldEntry)
    if (op.hasTrait<OpTrait::ConstantLike>())
      activationConstants.push_back(&op);
  for (LLVM::AllocaOp alloca : oldEntry->getOps<LLVM::AllocaOp>())
    activationAllocas.push_back(alloca);
  // Only addresses used beyond the source entry need to dominate resumes. An
  // invocation-local element address there may use a runtime index computed
  // in that block, which must stay in place.
  for (LLVM::GEPOp address : oldEntry->getOps<LLVM::GEPOp>())
    if (auto allocation = address.getBase().getDefiningOp<LLVM::AllocaOp>();
        allocation && llvm::is_contained(activationAllocas, allocation) &&
        llvm::any_of(address->getUsers(), [&](Operation *user) {
          return !oldEntry->findAncestorOpInBlock(*user);
        }))
      activationAddresses.push_back(address);
  for (LLVM::AllocaOp alloca : activationAllocas)
    alloca->moveBefore(execute, execute->begin());
  for (Operation *constant : activationConstants)
    constant->moveBefore(execute, execute->begin());
  for (LLVM::GEPOp address : activationAddresses)
    address->moveBefore(execute, execute->end());

  RampBlocks blocks;
  blocks.directActivation = process.directActivation;
  blocks.tableActivation = process.tableProcess.has_value();
  if (process.directActivation) {
    blocks.suspendReturn = new Block;
    ramp.getBody().push_back(blocks.suspendReturn);
    builder.setInsertionPointToStart(blocks.suspendReturn);
    LLVM::ReturnOp::create(builder, location,
                           process.tableProcess ? ValueRange{llvmConstant(
                                                      builder, location, i32,
                                                      TALOS_RT_TABLE_TERMINATE)}
                                                : ValueRange{});
  } else {
    blocks.suspendReturn =
        makeCoroutineReturnBlock(ramp.getBody(), location, handle);
  }
  blocks.cleanup = new Block;
  blocks.terminate = new Block;
  ramp.getBody().push_back(blocks.cleanup);
  ramp.getBody().push_back(blocks.terminate);

  Block *activation = execute;
  if (!process.directActivation) {
    // Creation only establishes the native frame. The wrapper resumes it in
    // the same invocation, before the event loop can observe an action. Keep
    // capture loads and arbitrary-continuation dispatch behind this suspend
    // so coroutine splitting does not clone the process body into the ramp.
    activation = new Block;
    ramp.getBody().push_back(activation);
    builder.setInsertionPointToEnd(execute);
    Value final = llvmConstant(builder, location, builder.getI1Type(), 0);
    Value save = LLVM::CoroSaveOp::create(
        builder, location, TokenType::get(context), handle);
    Value state = LLVM::CoroSuspendOp::create(builder, location,
                                              builder.getI8Type(), save, final);
    SmallVector<Block *> destinations{activation, blocks.cleanup};
    SmallVector<ValueRange> destinationOperands(2);
    SmallVector<APInt> caseValues{APInt(8, 0), APInt(8, 1)};
    LLVM::SwitchOp::create(builder, location, state, blocks.suspendReturn,
                           ValueRange{}, caseValues, destinations,
                           destinationOperands, ArrayRef<int32_t>{});
  }

  llvm::SetVector<Block *> continuationBlocks;
  for (Block &block : ramp.getBody())
    if (!block.empty() && sim::isSuspensionOp(block.getTerminator()))
      continuationBlocks.insert(block.getTerminator()->getSuccessor(0));
  DenseMap<uint32_t, Block *> continuationTargets;
  for (Block *continuation : continuationBlocks) {
    Block *shim = new Block;
    ramp.getBody().push_back(shim);
    blocks.shims[continuation] = shim;
    builder.setInsertionPointToStart(shim);
    Value frame =
        loadAt(builder, location, instance, kInstanceFrameField, pointer, 0);
    SmallVector<Value> loaded;
    size_t argumentIndex = 0;
    uint32_t continuationID = 0;
    for (Block *predecessor : continuation->getPredecessors())
      if (auto id = ::talos::schedule::get<
              ::talos::schedule::Field::NativeContinuation>(
              predecessor->getTerminator())) {
        uint32_t idValue = id.getInt();
        if (continuationID == 0)
          continuationID = idValue;
        auto [target, inserted] =
            continuationTargets.try_emplace(idValue, shim);
        if (!inserted && target->second != shim)
          return continuation->getParentOp()->emitError(
              "continuation ID resolves to multiple blocks");
      }
    if (continuationID == 0)
      return continuation->getParentOp()->emitError(
          "continuation block is missing its stable continuation ID");
    for (const ProcessFrameValue &slot :
         analysis.getContinuationLayout(continuationID)) {
      Type valueType = continuation->getArgument(argumentIndex++).getType();
      loaded.push_back(loadAt(builder, location, frame, slot.valueOffset,
                              valueType, slot.alignment));
      for (uint64_t rootOffset : slot.managedRootOffsets)
        storeAt(builder, location, frame, slot.valueOffset + rootOffset,
                llvmConstant(builder, location, builder.getI64Type(), 0), 8);
      if (slot.hasSecondaryStorage()) {
        Type secondaryType =
            continuation->getArgument(argumentIndex++).getType();
        loaded.push_back(loadAt(builder, location, frame,
                                slot.getSecondaryOffset(), secondaryType,
                                slot.alignment));
      }
    }

    // Managed-root instrumentation runs before coroutine lowering and places
    // a root-range reacquisition prologue at every semantic resume target.
    // Such a target can also have ordinary CFG predecessors (for example, an
    // always_comb entry can branch directly to the block resumed after its
    // implicit wait).  Leaving the prologue in the semantic block would then
    // push the same activation record once on entry and again without an
    // intervening suspension, or reset a record registered earlier in the
    // activation.  Move the marked prologue into this resume-only shim so it
    // executes for scheduler dispatch but not for ordinary edges.
    Operation *prologueEnd = nullptr;
    for (Operation &operation : *continuation) {
      if (native::has<native::ManagedRootActivationPrologue>(&operation)) {
        prologueEnd = &operation;
        break;
      }
    }
    if (prologueEnd &&
        failed(moveManagedRootPrologue(continuation, prologueEnd, shim)))
      return failure();
    cf::BranchOp::create(builder, location, continuation, loaded);
  }

  builder.setInsertionPointToEnd(activation);
  SmallVector<Value> entryArguments;
  Value frame =
      loadAt(builder, location, instance, kInstanceFrameField, pointer, 0);
  ArrayRef<ProcessFrameValue> captureLayout = analysis.getEntryCaptureLayout();
  size_t physicalArgument = 0;
  auto refreshFrameArgument = [&](BlockArgument argument, Type type,
                                  uint64_t offset, uint32_t alignment) {
    // An ordinary group returns at each boundary and reloads its captures on
    // reentry. Its entry SSA values dominate the complete activation; only a
    // coroutine needs per-use reloads across native resume addresses.
    if (process.directActivation)
      return;
    SmallVector<OpOperand *> uses;
    for (OpOperand &use : argument.getUses())
      uses.push_back(&use);
    OpBuilder refreshBuilder(context);
    for (OpOperand *use : uses) {
      Location useLocation = use->getOwner()->getLoc();
      refreshBuilder.setInsertionPoint(use->getOwner());
      Value currentFrame = loadAt(refreshBuilder, useLocation, instance,
                                  kInstanceFrameField, pointer, 0);
      use->set(loadAt(refreshBuilder, useLocation, currentFrame, offset, type,
                      alignment));
    }
  };
  for (const ProcessFrameValue &slot : captureLayout) {
    if (!slot.hasValueStorage()) {
      entryArguments.push_back(loadAt(builder, location, instance,
                                      kInstanceContextField, pointer, 0));
      if (process.directActivation) {
        ++physicalArgument;
        continue;
      }
      // The scheduler may supply a different transient context on every
      // invocation.  Do not let LLVM preserve the first context in the
      // coroutine frame: reload it through the runtime-owned instance at each
      // actual use, including uses reached after a resume.
      BlockArgument contextArgument = oldEntry->getArgument(physicalArgument);
      SmallVector<OpOperand *> contextUses;
      for (OpOperand &use : contextArgument.getUses())
        contextUses.push_back(&use);
      OpBuilder refreshBuilder(context);
      for (OpOperand *use : contextUses) {
        refreshBuilder.setInsertionPoint(use->getOwner());
        Value currentContext =
            loadAt(refreshBuilder, use->getOwner()->getLoc(), instance,
                   kInstanceContextField, pointer, 0);
        use->set(currentContext);
      }
      ++physicalArgument;
      continue;
    }
    BlockArgument valueArgument = oldEntry->getArgument(physicalArgument++);
    Type valueType = valueArgument.getType();
    entryArguments.push_back(loadAt(builder, location, frame, slot.valueOffset,
                                    valueType, slot.alignment));
    // Captures are canonical-frame state, not coroutine-frame state. Reload
    // them through the instance at every use so LLVM only needs to preserve
    // the instance/control pointer across suspension.
    refreshFrameArgument(valueArgument, valueType, slot.valueOffset,
                         slot.alignment);
    if (slot.hasSecondaryStorage()) {
      BlockArgument secondaryArgument =
          oldEntry->getArgument(physicalArgument++);
      Type secondaryType = secondaryArgument.getType();
      entryArguments.push_back(loadAt(builder, location, frame,
                                      slot.getSecondaryOffset(), secondaryType,
                                      slot.alignment));
      refreshFrameArgument(secondaryArgument, secondaryType,
                           slot.getSecondaryOffset(), slot.alignment);
    }
  }
  if (entryArguments.size() != oldEntry->getNumArguments())
    return ramp.emitError(
        "converted entry arity disagrees with canonical capture layout");
  for (auto [argument, loaded] :
       llvm::zip_equal(oldEntry->getArguments(), entryArguments))
    argument.replaceAllUsesWith(loaded);

  // Dynamic entry dispatch supports bytecode -> native reconstruction at any
  // stable semantic continuation. Ordinary CFG edges remain direct branches.
  Block *dispatch = new Block;
  ramp.getBody().push_back(dispatch);
  cf::BranchOp::create(builder, location, dispatch);
  builder.setInsertionPointToStart(dispatch);
  Value continuationID = process.tableProcess
                             ? entry->getArgument(1)
                             : loadAt(builder, location, instance,
                                      kInstanceContinuationField, i32, 4);
  SmallVector<std::pair<uint32_t, Block *>> targets;
  targets.emplace_back(0, oldEntry);
  for (uint32_t idValue : analysis.getContinuations()) {
    if (idValue == 0)
      continue;
    Block *target = continuationTargets.lookup(idValue);
    if (target)
      targets.emplace_back(idValue, target);
  }
  Block *invalid = new Block;
  ramp.getBody().push_back(invalid);
  builder.setInsertionPointToStart(invalid);
  storeAt(builder, location, instance, kInstanceStatusField,
          llvmConstant(builder, location, i32, TALOS_RT_INVALID_CONTINUATION),
          4);
  cf::BranchOp::create(builder, location, blocks.cleanup);
  if (process.tableProcess) {
    builder.setInsertionPointToEnd(dispatch);
    SmallVector<APInt> cases;
    SmallVector<Block *> destinations;
    SmallVector<ValueRange> operands;
    for (auto [index, target] : llvm::enumerate(targets)) {
      cases.emplace_back(32, index);
      destinations.push_back(target.second);
      operands.push_back(target.first == 0 ? ValueRange(entryArguments)
                                           : ValueRange{});
    }
    LLVM::SwitchOp::create(builder, location, continuationID, invalid,
                           ValueRange{}, cases, destinations, operands,
                           ArrayRef<int32_t>{});
  } else {
    Block *test = dispatch;
    for (auto [index, target] : llvm::enumerate(targets)) {
      builder.setInsertionPointToEnd(test);
      Value expected = llvmConstant(builder, location, i32, target.first);
      Value equal =
          arith::CmpIOp::create(builder, location, arith::CmpIPredicate::eq,
                                continuationID, expected);
      Block *next = index + 1 == targets.size() ? invalid : new Block;
      if (next != invalid)
        ramp.getBody().push_back(next);
      ValueRange arguments =
          target.first == 0 ? ValueRange(entryArguments) : ValueRange{};
      cf::CondBranchOp::create(builder, location, equal, target.second,
                               arguments, next, ValueRange{});
      test = next;
    }
  }

  builder.setInsertionPointToStart(blocks.cleanup);
  storeAt(builder, location, instance, kInstanceNativeHandleField,
          LLVM::ZeroOp::create(builder, location, pointer), 0);
  cf::BranchOp::create(builder, location, blocks.suspendReturn);

  SmallVector<Operation *> terminators;
  ramp.walk([&](Operation *operation) {
    if (sim::isSuspensionOp(operation) || isa<sim::SimReturnOp>(operation))
      terminators.push_back(operation);
  });
  for (Operation *operation : terminators) {
    if (sim::isSuspensionOp(operation)) {
      if (failed(lowerSuspendTerminator(operation, instance, handle, process,
                                        blocks)))
        return failure();
    } else if (failed(lowerFinalReturn(cast<sim::SimReturnOp>(operation),
                                       blocks))) {
      return failure();
    }
  }

  SmallVector<sim::SimStatusCheckOp> checks;
  ramp.walk([&](sim::SimStatusCheckOp check) { checks.push_back(check); });
  // Split from the last check backwards so each operation moves once, and
  // find the managed-root record once rather than at every failure exit.
  DenseMap<Operation *, Block *> continuations;
  for (sim::SimStatusCheckOp check : llvm::reverse(checks))
    continuations[check] =
        check->getBlock()->splitBlock(std::next(check->getIterator()));
  Value rootRecord =
      checks.empty() ? Value() : findManagedRootRangeRecord(ramp);
  for (sim::SimStatusCheckOp check : checks) {
    Block *continuation = continuations.lookup(check);
    Block *failure = new Block;
    ramp.getBody().push_back(failure);
    builder.setInsertionPoint(check);
    Value ok = runtime::RTStatusIsOp::create(
        builder, check.getLoc(), builder.getI1Type(), check.getStatus(),
        runtime::StatusCode::Ok);
    cf::CondBranchOp::create(builder, check.getLoc(), ok, continuation,
                             ValueRange{}, failure, ValueRange{});
    Value status = check.getStatus();
    bool pushFailure = check.getRootRangePush();
    bool callerKill = check.getCallerKill();
    check.erase();
    builder.setInsertionPointToStart(failure);
    Value bits = runtime::RTStatusToBitsOp::create(
        builder, location, builder.getI32Type(), status);
    // A called subroutine that killed this process (IEEE 1800-2023 9.7)
    // ends it like a kill in its own body: terminate without a failure.
    if (callerKill) {
      Value killed = runtime::RTStatusIsOp::create(
          builder, location, builder.getI1Type(), status,
          runtime::StatusCode::ProcessKilledCurrent);
      bits = arith::SelectOp::create(
          builder, location, killed,
          llvmConstant(builder, location, builder.getI32Type(), TALOS_RT_OK),
          bits);
    }
    storeAt(builder, location, instance, kInstanceStatusField, bits, 4);
    if (!pushFailure)
      emitManagedRootRangePop(builder, location, ramp, rootRecord);
    cf::BranchOp::create(builder, location, blocks.terminate);
  }
  if (blocks.terminate->hasNoPredecessors()) {
    blocks.terminate->erase();
  } else {
    // LLVM permits exactly one final suspend per switched-resume coroutine.
    // Funnel returns and exceptional exits through this shared block.
    builder.setInsertionPointToStart(blocks.terminate);
    if (!process.tableProcess)
      publishAction(builder, location, instance, TALOS_RT_FRAGMENT_TERMINATE,
                    TALOS_RT_SUSPEND_NONE, 0, TALOS_RT_FRAGMENT_FLAGS_NONE,
                    llvmConstant(builder, location, i64, 0), 0);
    if (process.directActivation) {
      LLVM::ReturnOp::create(
          builder, location,
          process.tableProcess
              ? ValueRange{llvmConstant(builder, location, i32,
                                        TALOS_RT_TABLE_TERMINATE)}
              : ValueRange{});
    } else {
      Value final = llvmConstant(builder, location, builder.getI1Type(), 1);
      Value save = LLVM::CoroSaveOp::create(
          builder, location, TokenType::get(context), handle);
      Value finalState = LLVM::CoroSuspendOp::create(
          builder, location, builder.getI8Type(), save, final);
      Block *invalidFinalResume = new Block;
      ramp.getBody().push_back(invalidFinalResume);
      builder.setInsertionPointToStart(invalidFinalResume);
      LLVM::UnreachableOp::create(builder, location);
      builder.setInsertionPointToEnd(blocks.terminate);
      SmallVector<Block *> destinations{invalidFinalResume, blocks.cleanup};
      SmallVector<ValueRange> destinationOperands(2);
      SmallVector<APInt> caseValues{APInt(8, 0), APInt(8, 1)};
      LLVM::SwitchOp::create(
          builder, location, finalState, blocks.suspendReturn, ValueRange{},
          caseValues, destinations, destinationOperands, ArrayRef<int32_t>{});
    }
  }

  return success();
}

LogicalResult
finishPreparedSuspendableProcess(PreparedSuspendableProcess &process,
                                 SymbolTable &embeddedSymbols) {
  if (process.tableProcess)
    materializeTableProcess(process);
  else if (failed(makeNativeWrappers(process.module, process.ramp,
                                     process.baseName,
                                     process.directActivation)))
    return failure();
  return makeProcessDescriptor(
      process.module, embeddedSymbols, process.location, process.baseName,
      process.stableID, *process.analysis, process.unmanagedNative,
      !process.directActivation, process.tableProcess.has_value(),
      process.virtualOwner);
}

LogicalResult
lowerSuspendableProcess(sim::SimFuncOp function,
                        const SimulationProcessFrameAnalysis &analysis) {
  FailureOr<PreparedSuspendableProcess> prepared =
      prepareSuspendableProcess(function, analysis);
  if (failed(prepared))
    return failure();
  materializeNativeSpawnBatches(prepared->ramp);
  if (failed(materializeSharedNativeWrappers(prepared->module,
                                             !prepared->directActivation)) ||
      failed(lowerPreparedSuspendableProcess(*prepared)))
    return failure();
  SymbolTable embeddedSymbols(prepared->module);
  return finishPreparedSuspendableProcess(*prepared, embeddedSymbols);
}

} // namespace talos::detail
