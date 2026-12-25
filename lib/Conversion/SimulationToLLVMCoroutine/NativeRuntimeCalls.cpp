//===- NativeRuntimeCalls.cpp - Effects of native runtime calls -----------===//

#include "NativeRuntimeCalls.h"

#include "talos/Conversion/SimulationToLLVMCoroutine.h"
#include "talos/Dialect/Schedule/ScheduleOps.h"

#include "mlir/Dialect/LLVMIR/LLVMDialect.h"

namespace talos::detail {
using namespace native_runtime;

bool hasNativeRuntimeEffect(mlir::Operation *op, Effect effect) {
  if (auto call = llvm::dyn_cast<mlir::LLVM::CallOp>(op)) {
    std::optional<llvm::StringRef> callee = call.getCallee();
    return callee && hasNativeRuntimeEffect(*callee, effect);
  }
  // A static NBA stage the runtime keeps lowers to the static NBA entry and
  // the failure check of its status.
  if (llvm::isa<schedule::NativeNBAStageOp>(op))
    return (getNativeRuntimeEffects(NativeRuntimeEntry::SchedulerStaticNba) &
            getNativeRuntimeEffects(NativeRuntimeEntry::SchedulerFail) &
            effect) == effect;
  // A stable-handle offset is the runtime's handle arithmetic.
  if (llvm::isa<schedule::NativeHandleOffsetOp>(op))
    return (getNativeRuntimeEffects(NativeRuntimeEntry::NativeHandleOffset) &
            effect) == effect;
  // A handle-addressed state access is the call of its runtime entry.
  if (isNativeStateHandleAccess(op))
    return (getNativeRuntimeEffects(getNativeStateHandleAccessEntry(op)) &
            effect) == effect;
  // A handle-addressed transition is the runtime's signal transition until
  // the eval plan publishes it itself.
  if (isNativeHandleTransition(op))
    return (getNativeRuntimeEffects(
                NativeRuntimeEntry::SchedulerSignalTransition) &
            effect) == effect;
  return false;
}

bool callsNativeRuntime(mlir::Operation *op, NativeRuntimeEntry entry) {
  auto call = llvm::dyn_cast_if_present<mlir::LLVM::CallOp>(op);
  return call && call.getCallee() == getNativeRuntimeSymbol(entry);
}

bool isPartOfSleepNote(mlir::Operation *op) {
  auto isNote = [](mlir::Operation *op) {
    return callsNativeRuntime(op,
                              NativeRuntimeEntry::ContextNoteGeneratedSleep);
  };
  auto usedOnlyBy = [](mlir::Operation *op, auto &&accept) {
    return !op->use_empty() && llvm::all_of(op->getUsers(), accept);
  };
  if (llvm::isa<mlir::LLVM::ConstantOp, mlir::LLVM::LoadOp>(op))
    return usedOnlyBy(op, isNote);
  // The address of the global that holds the context.
  if (llvm::isa<mlir::LLVM::AddressOfOp>(op))
    return usedOnlyBy(op, [&](mlir::Operation *user) {
      return llvm::isa<mlir::LLVM::LoadOp>(user) && usedOnlyBy(user, isNote);
    });
  return isNote(op);
}

} // namespace talos::detail
