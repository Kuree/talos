//===- SimulationDPILowering.h - Shared native DPI lowering support ------===//

#ifndef TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONDPILOWERING_H
#define TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONDPILOWERING_H

#include "talos/Dialect/DPI/DPIAttrs.h"
#include "talos/Dialect/Simulation/SimulationAttrs.h"

#include "mlir/IR/Diagnostics.h"
#include "mlir/IR/Operation.h"
#include "mlir/Support/LogicalResult.h"

#include "llvm/ADT/DenseSet.h"

#include <cstdint>

namespace mlir {
class ModuleOp;
} // namespace mlir

namespace talos::sim {
class SimDPICallOp;
} // namespace talos::sim

namespace talos::detail {

mlir::Value makeDPIPlaneStorage(mlir::OpBuilder &builder,
                                mlir::Location location, mlir::Value value,
                                unsigned alignment = 8);

struct DPIOperandABI {
  uint32_t direction = 0;
  uint32_t width = 0;
  uint32_t category = 0;
  bool fourState = false;
  bool isSigned = false;
};

mlir::LogicalResult
materializeDPIWordAdapters(mlir::ModuleOp module,
                           llvm::ArrayRef<sim::SimDPICallOp> sites,
                           const llvm::DenseSet<uint32_t> &generated);

inline mlir::FailureOr<DPIOperandABI>
parseDPIOperandABI(mlir::Attribute attribute, mlir::Operation *operation) {
  auto abi = mlir::dyn_cast<dpi::ABIAttr>(attribute);
  if (!abi)
    return operation->emitError("has malformed DPI ABI metadata"),
           mlir::failure();
  return DPIOperandABI{
      static_cast<uint32_t>(abi.getDirection()),
      abi.getWidth(),
      static_cast<uint32_t>(abi.getKind()),
      abi.getFourState(),
      abi.getIsSigned(),
  };
}

} // namespace talos::detail

#endif // TALOS_LIB_CONVERSION_SIMULATIONTOLLVMCOROUTINE_SIMULATIONDPILOWERING_H
