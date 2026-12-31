//===- SimulationPrivateQueues.h - Native access to owned queues ---------===//

#ifndef TALOS_CONVERSION_SIMULATIONPRIVATEQUEUES_H
#define TALOS_CONVERSION_SIMULATIONPRIVATEQUEUES_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Value.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"

namespace mlir {
class TypeConverter;
}
namespace talos::sim {
class SimDesignOp;
}

namespace talos::detail {

struct PrivateQueueUses {
  llvm::SmallVector<mlir::Operation *> propertyLoads;
  llvm::SmallVector<mlir::Operation *> accesses;
  llvm::SmallVector<mlir::Operation *> notifications;
  unsigned apply() const;
};

bool hasNativeQueueLayout(mlir::ModuleOp module);
bool isPlainUnboundedQueue(mlir::Type type);
PrivateQueueUses analyzePrivateQueue(llvm::ArrayRef<mlir::Value> references,
                                     bool staticSlot = false);
unsigned specializeSingleProcessQueues(sim::SimDesignOp design);

using PrivateQueueAccesses =
    llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>;
mlir::FailureOr<PrivateQueueAccesses> materializePrivateQueueAccesses(
    mlir::ModuleOp module, const mlir::TypeConverter &converter,
    llvm::ArrayRef<mlir::Operation *> operations);

} // namespace talos::detail

#endif // TALOS_CONVERSION_SIMULATIONPRIVATEQUEUES_H
