//===- SimulationPackedLowering.h - Packed simulation conversion ------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPACKEDLOWERING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPACKEDLOWERING_H

#include "SimulationNBALowering.h"
#include "SimulationToLLVMCoroutinePrivate.h"

namespace mlir {
class Pass;
}

namespace talos::detail {

/// Resolves each constant-offset proof publication to its window's static
/// certificate list, after the per-function publication passes.
mlir::LogicalResult materializeNativePromotionWindows(mlir::ModuleOp module);
mlir::LogicalResult
prepareNativeProofPublicationInputs(mlir::ModuleOp module,
                                    mlir::AnalysisManager manager);

mlir::LogicalResult
prepareNativeFunctionFinalizationInputs(mlir::ModuleOp module,
                                        mlir::AnalysisManager manager);

mlir::LogicalResult lowerPackedSimulationOperations(
    mlir::ModuleOp module, const llvm::DataLayout &dataLayout,
    const NativeStateLayout &stateLayout, bool enableDirectStaticState,
    bool directDriverStores, const NativeStaticNBAPlan *staticNBAPlan,
    bool vpiAllowsWrite, bool experimentalTwoState,
    bool generatedPlanOwnsPlanes,
    llvm::function_ref<mlir::LogicalResult()> threadStatuses);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPACKEDLOWERING_H
