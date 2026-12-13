//===- PackedValue.h - Adapt a packed value to a same-width view ---------===//

#ifndef TALOS_DIALECT_SIMULATION_TRANSFORMS_PACKEDVALUE_H
#define TALOS_DIALECT_SIMULATION_TRANSFORMS_PACKEDVALUE_H

#include "talos/Dialect/Simulation/SimulationOps.h"

namespace talos::sim {

inline mlir::Value adaptPackedValue(mlir::OpBuilder &builder,
                                    mlir::Location loc, mlir::Value value,
                                    mlir::Type target) {
  if (value.getType() == target)
    return value;
  mlir::Type source = getPackedScalarType(value.getType());
  mlir::Type scalar = getPackedScalarType(target);
  assert(source && scalar && getPackedWidth(source) == getPackedWidth(scalar));
  if (value.getType() != source)
    value = SimPackedFlattenOp::create(builder, loc, source, value);
  if (source != scalar) {
    if (mlir::isa<LogicType>(scalar))
      value = SimLogicFromBitsOp::create(builder, loc, scalar, value);
    else
      value = SimLogicToBitsOp::create(builder, loc, scalar, value);
  }
  if (target != scalar)
    value = SimPackedUnflattenOp::create(builder, loc, target, value);
  return value;
}

} // namespace talos::sim

#endif
