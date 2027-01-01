#ifndef TALOS_UPF_SUPPLYSTORAGE_H
#define TALOS_UPF_SUPPLYSTORAGE_H

#include "ControlValue.h"

namespace talos::upf_detail {

inline bool isHDLSupplyType(mlir::Type type) {
  auto structure = mlir::dyn_cast<sim::PackedStructType>(type);
  if (!structure || structure.getFields().size() != 2)
    return false;
  auto state = mlir::cast<sim::FieldAttr>(structure.getFields()[0]);
  auto voltage = mlir::cast<sim::FieldAttr>(structure.getFields()[1]);
  return state.getName().getValue() == "state" &&
         state.getType().isInteger(32) && state.getPackedOffset() == 32 &&
         voltage.getName().getValue() == "voltage" &&
         voltage.getType().isInteger(32) && voltage.getPackedOffset() == 0;
}

// IEEE 1801-2018 11.2.2.2 and 11.2.4
// expose the enumerated state and signed microvolt fields. Translate the
// actual HDL cell at the UPF access boundary to the internal layout
// (state in bits 1:0 and microvolts in bits 33:2). Neither view owns a copy.
inline mlir::Value loadSupplyStorage(mlir::OpBuilder &b, mlir::Location loc,
                                     mlir::Value reference, Descriptor cell) {
  mlir::Value raw = load(b, loc, reference);
  if (!cell.hdlSupply)
    return raw;
  mlir::Value flat = flatten(b, loc, raw);
  mlir::Value width = mlir::arith::ConstantIntOp::create(b, loc, 32, 64);
  mlir::Value high = mlir::arith::ShRUIOp::create(b, loc, flat, width);
  constexpr int64_t undetermined = 3;
  mlir::Value maximum =
      mlir::arith::ConstantIntOp::create(b, loc, undetermined, 64);
  mlir::Value known = mlir::arith::CmpIOp::create(
      b, loc, mlir::arith::CmpIPredicate::ule, high, maximum);
  mlir::Value state =
      mlir::arith::SelectOp::create(b, loc, known, high, maximum);
  mlir::Value low = mlir::arith::TruncIOp::create(b, loc, b.getI32Type(), flat);
  mlir::Value voltage =
      mlir::arith::ExtUIOp::create(b, loc, b.getI64Type(), low);
  mlir::Value offset = mlir::arith::ConstantIntOp::create(b, loc, 2, 64);
  mlir::Value positioned = mlir::arith::ShLIOp::create(b, loc, voltage, offset);
  return mlir::arith::OrIOp::create(b, loc, positioned, state);
}

inline mlir::Value readSupplyStorage(mlir::OpBuilder &b, mlir::Location loc,
                                     mlir::Value context, Descriptor cell) {
  mlir::Value reference = handle(b, loc, context, cell);
  return loadSupplyStorage(b, loc, reference, cell);
}

inline void storeSupplyStorage(mlir::OpBuilder &b, mlir::Location loc,
                               mlir::Value reference, Descriptor cell,
                               mlir::Value packed) {
  if (cell.hdlSupply) {
    mlir::Value mask = mlir::arith::ConstantIntOp::create(b, loc, 3, 64);
    mlir::Value state = mlir::arith::AndIOp::create(b, loc, packed, mask);
    mlir::Value width = mlir::arith::ConstantIntOp::create(b, loc, 32, 64);
    mlir::Value high = mlir::arith::ShLIOp::create(b, loc, state, width);
    mlir::Value offset = mlir::arith::ConstantIntOp::create(b, loc, 2, 64);
    mlir::Value shifted = mlir::arith::ShRUIOp::create(b, loc, packed, offset);
    mlir::Value low =
        mlir::arith::TruncIOp::create(b, loc, b.getI32Type(), shifted);
    mlir::Value voltage =
        mlir::arith::ExtUIOp::create(b, loc, b.getI64Type(), low);
    mlir::Value flat = mlir::arith::OrIOp::create(b, loc, high, voltage);
    packed = sim::SimPackedUnflattenOp::create(b, loc, cell.type, flat);
  }
  store(b, loc, reference, packed);
}
} // namespace talos::upf_detail
#endif
