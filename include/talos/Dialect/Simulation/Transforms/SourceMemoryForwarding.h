//===- SourceMemoryForwarding.h - Forward source memory loads ---*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_SOURCEMEMORYFORWARDING_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_SOURCEMEMORYFORWARDING_H

#include "mlir/IR/Operation.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include <cstdint>

namespace talos::analysis {
class HandleDataflowAnalysis;
class ObserverWriteAnalysis;
} // namespace talos::analysis

namespace talos::sim {
class SimFuncOp;

/// Apply frozen dense must-value facts from SourceMemoryAnalysis, retaining
/// all canonical stores. `canonicalWrites` requires no external mutation or
/// force/release boundary. An optional filter limits rewrites to loads whose
/// mutation contract the caller has proved. Returns the number of forwarded
/// loads.
uint64_t forwardSourceMemoryLoads(
    SimFuncOp function, bool canonicalWrites,
    llvm::function_ref<bool(mlir::Operation *)> canForward = {},
    const analysis::HandleDataflowAnalysis *designHandles = nullptr,
    const analysis::ObserverWriteAnalysis *observers = nullptr);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_TRANSFORMS_SOURCEMEMORYFORWARDING_H
