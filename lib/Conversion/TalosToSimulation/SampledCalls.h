//===- SampledCalls.h - Functions that read sampled values ------*- C++ -*-===//

#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_SAMPLEDCALLS_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_SAMPLEDCALLS_H

#include "talos/Dialect/Simulation/SimulationDesignOps.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/Builders.h"

namespace talos::simlowering {

/// Creates the declaration of a function for a call that reads sampled values.
/// The caller or talos-sim-materialize-sampled-calls fills it.
sim::SimFuncOp createSampledFunction(
    mlir::OpBuilder &builder, mlir::Location location, mlir::StringRef name,
    uint64_t scopeID, mlir::FunctionType type,
    mlir::ArrayRef<mlir::DictionaryAttr> argAttrs, bool isVoid);

/// Reads the sampled value of a net for a sampled value function.
mlir::Value createSampledNetRead(mlir::OpBuilder &builder,
                                 mlir::Location location, mlir::Value context,
                                 mlir::Value source, mlir::Type type);

/// Reads the sampled value of a property through `reference`, or its default.
/// The result is null for a property that cannot be sampled.
mlir::Value createSampledPropertyRead(mlir::OpBuilder &builder,
                                      mlir::Location location,
                                      mlir::Value context,
                                      mlir::Value reference, bool isDefault);

/// Appends the handles that the predecessors of its block pass for `argument`.
/// Returns false if one of them is not known.
bool getIncomingHandles(mlir::BlockArgument argument,
                        mlir::SmallVectorImpl<mlir::Value> &handles);

} // namespace talos::simlowering

#endif // TALOS_CONVERSION_TALOSTOSIMULATION_SAMPLEDCALLS_H
