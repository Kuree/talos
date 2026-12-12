//===- SimulationProcessCoroutineLowering.h - Native process lowering -===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSCOROUTINELOWERING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSCOROUTINELOWERING_H

#include "SimulationProcessWrapperLowering.h"
#include "SimulationTableProcess.h"
#include "SimulationToLLVMCoroutinePrivate.h"

namespace talos::detail {

struct PreparedSuspendableProcess {
  mlir::ModuleOp module;
  mlir::LLVM::LLVMFuncOp ramp;
  mlir::Location location;
  std::string baseName;
  uint64_t stableID;
  const SimulationProcessFrameAnalysis *analysis;
  bool unmanagedNative;
  bool directActivation;
  std::optional<NativeTableProcess> tableProcess;
  // native.virtual_owner: the descriptor offers only the bytecode body.
  bool virtualOwner = false;
  // Only interface dispatch needs operands beyond the call's own slot.
  struct InterfaceTask {
    uint64_t ownerID, ordinal;
  };
  llvm::DenseMap<mlir::Operation *, InterfaceTask> interfaceTasks;
};

mlir::FailureOr<PreparedSuspendableProcess>
prepareSuspendableProcess(sim::SimFuncOp function,
                          const SimulationProcessFrameAnalysis &analysis,
                          bool copyActivation = false,
                          std::optional<NativeTableProcess> tableProcess = {});
mlir::LogicalResult
lowerPreparedSuspendableProcess(PreparedSuspendableProcess &process);
mlir::LogicalResult
finishPreparedSuspendableProcess(PreparedSuspendableProcess &process,
                                 mlir::SymbolTable &embeddedSymbols);
mlir::LogicalResult
lowerSuspendableProcess(sim::SimFuncOp function,
                        const SimulationProcessFrameAnalysis &analysis);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSCOROUTINELOWERING_H
