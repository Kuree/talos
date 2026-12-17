//===- SimulationProcessFunctionLowering.h - Native function lowering -===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSFUNCTIONLOWERING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSFUNCTIONLOWERING_H

#include "SimulationToLLVMCoroutinePrivate.h"

#include "mlir/Dialect/Func/IR/FuncOps.h"

namespace talos::detail {

struct PreparedPlainNativeProcess {
  mlir::ModuleOp module;
  mlir::func::FuncOp body;
  mlir::Location location;
  std::string baseName;
  uint64_t stableID;
  const SimulationProcessFrameAnalysis *analysis;
  bool unmanagedNative;
  // native.virtual_owner: the descriptor offers only the bytecode body.
  bool virtualOwner = false;
};

struct PreparedOrdinaryNativeFunction {
  mlir::func::FuncOp body;
  bool observer;
  mlir::IntegerAttr observerWidth;
  mlir::BoolAttr observerFourState;
  /// The arguments whose references the function releases.
  mlir::DenseI64ArrayAttr transferredReferences;
};

mlir::FailureOr<PreparedPlainNativeProcess>
preparePlainNativeProcess(sim::SimFuncOp function,
                          const SimulationProcessFrameAnalysis &analysis);
mlir::LogicalResult
lowerPreparedPlainNativeProcess(PreparedPlainNativeProcess &process);
mlir::LogicalResult
finishPreparedPlainNativeProcess(PreparedPlainNativeProcess &process,
                                 mlir::SymbolTable &embeddedSymbols);
mlir::LogicalResult
lowerPlainNativeProcess(sim::SimFuncOp function,
                        const SimulationProcessFrameAnalysis &analysis);
mlir::FailureOr<PreparedOrdinaryNativeFunction>
prepareOrdinaryFunction(sim::SimFuncOp function);
mlir::LogicalResult
lowerPreparedOrdinaryFunction(PreparedOrdinaryNativeFunction &function);
mlir::LogicalResult lowerOrdinaryFunction(sim::SimFuncOp function);

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONPROCESSFUNCTIONLOWERING_H
