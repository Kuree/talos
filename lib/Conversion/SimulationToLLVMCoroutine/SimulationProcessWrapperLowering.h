//===- SimulationProcessWrapperLowering.h - Native process wrappers ---===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSWRAPPERLOWERING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSWRAPPERLOWERING_H

#include "SimulationToLLVMCoroutinePrivate.h"

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/Dialect/Func/IR/FuncOps.h"
#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"

namespace talos::detail {

inline constexpr llvm::StringLiteral nativeCoroutineExecuteName =
    "__talos_native_coro_execute_v1";
inline constexpr llvm::StringLiteral nativeCoroutineDestroyName =
    "__talos_native_coro_destroy_v1";
inline constexpr llvm::StringLiteral nativeNoopDestroyName =
    "__talos_native_noop_destroy_v1";
inline constexpr llvm::StringLiteral nativeZeroRequirementsName =
    "__talos_native_zero_requirements_v1";

mlir::LogicalResult materializeSharedNativeWrappers(mlir::ModuleOp module,
                                                    bool needsCoroutine);

void publishAction(mlir::OpBuilder &builder, mlir::Location location,
                   mlir::Value instance, uint32_t actionKind,
                   uint32_t suspendKind, uint32_t continuation, uint32_t flags,
                   mlir::Value payload, uint64_t auxiliary);
mlir::LogicalResult makeNativeWrappers(mlir::ModuleOp module,
                                       mlir::LLVM::LLVMFuncOp ramp,
                                       llvm::StringRef baseName,
                                       bool directActivation = false);
mlir::LogicalResult
makePlainNativeWrappers(mlir::ModuleOp module, mlir::func::FuncOp body,
                        llvm::StringRef baseName,
                        const SimulationProcessFrameAnalysis &analysis);
struct DeferredDirectFragmentWrapper {
  mlir::LLVM::LLVMFuncOp wrapper;
  sim::SimFuncOp body;
  sim::SimFuncOp actor;
  uint32_t actorSlot;
  uint32_t continuation;
  const SimulationProcessFrameAnalysis *analysis;
};

/// Termination facts shared by the wrappers of one direct-fragment
/// materialization: each function is scanned once and callees resolve through
/// the design's symbol table. Valid while neither the scanned functions nor the
/// design's symbols change.
struct DirectFragmentTerminationCache {
  explicit DirectFragmentTerminationCache(mlir::SymbolTable &designSymbols)
      : designSymbols(designSymbols) {}
  struct Facts {
    bool mayTerminate = false;
    llvm::SmallVector<sim::SimFuncOp> callees;
  };
  mlir::SymbolTable &designSymbols;
  llvm::DenseMap<mlir::Operation *, Facts> facts;
};

mlir::FailureOr<mlir::LLVM::LLVMFuncOp> makeDirectFragmentWrapper(
    mlir::ModuleOp module, sim::SimFuncOp body, sim::SimFuncOp actor,
    llvm::StringRef wrapperName, uint32_t actorSlot, uint32_t continuation,
    const SimulationProcessFrameAnalysis &analysis, bool materializeBody = true,
    DirectFragmentTerminationCache *cache = nullptr);
mlir::LogicalResult
makeDirectFragmentBody(mlir::LLVM::LLVMFuncOp wrapper, sim::SimFuncOp body,
                       sim::SimFuncOp actor, uint32_t actorSlot,
                       uint32_t continuation,
                       const SimulationProcessFrameAnalysis &analysis);
/// Tell the wake-up check (--debug-check-wakeups) that generated code has run
/// the process of `actorSlot`, which now waits at `continuation`, or, if not
/// `asleep`, stands elsewhere. `simulation` is the runtime context.
void createSleepNote(mlir::ModuleOp module, mlir::OpBuilder &builder,
                     mlir::Location location, mlir::Value simulation,
                     uint32_t actorSlot, uint32_t continuation, bool asleep);
mlir::LogicalResult makeRuntimeCheckpointWrapper(
    mlir::ModuleOp module, sim::SimFuncOp actor, sim::SimFuncOp idleCandidate,
    llvm::StringRef wrapperName, uint32_t actorSlot, uint32_t continuation);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSWRAPPERLOWERING_H
