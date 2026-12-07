#ifndef TALOS_UPF_SUPPLYSTORAGE_H
#define TALOS_UPF_SUPPLYSTORAGE_H

#include "ControlValue.h"

namespace talos::upf_detail {

inline bool isHDLSupplyType(Type type) {
  auto structure = dyn_cast<sim::PackedStructType>(type);
  if (!structure || structure.getFields().size() != 2)
    return false;
  auto state = cast<sim::FieldAttr>(structure.getFields()[0]);
  auto voltage = cast<sim::FieldAttr>(structure.getFields()[1]);
  return state.getName().getValue() == "state" &&
         state.getType().isInteger(32) && state.getPackedOffset() == 32 &&
         voltage.getName().getValue() == "voltage" &&
         voltage.getType().isInteger(32) && voltage.getPackedOffset() == 0;
}

// IEEE 1801-2018 11.2.2.2 and 11.2.4 (upf.txt:19661-19668,21915-21932)
// expose the enumerated state and signed microvolt fields. Translate the
// actual HDL cell at the UPF access boundary to the internal layout
// (state in bits 1:0 and microvolts in bits 33:2). Neither view owns a copy.
inline Value loadSupplyStorage(OpBuilder &b, Location loc, Value reference,
                               Descriptor cell) {
  Value raw = load(b, loc, reference);
  if (!cell.hdlSupply)
    return raw;
  Value flat = flatten(b, loc, raw);
  Value width = arith::ConstantIntOp::create(b, loc, 32, 64);
  Value high = arith::ShRUIOp::create(b, loc, flat, width);
  constexpr int64_t undetermined = 3;
  Value maximum = arith::ConstantIntOp::create(b, loc, undetermined, 64);
  Value known =
      arith::CmpIOp::create(b, loc, arith::CmpIPredicate::ule, high, maximum);
  Value state = arith::SelectOp::create(b, loc, known, high, maximum);
  Value low = arith::TruncIOp::create(b, loc, b.getI32Type(), flat);
  Value voltage = arith::ExtUIOp::create(b, loc, b.getI64Type(), low);
  Value offset = arith::ConstantIntOp::create(b, loc, 2, 64);
  Value positioned = arith::ShLIOp::create(b, loc, voltage, offset);
  return arith::OrIOp::create(b, loc, positioned, state);
}

inline Value readSupplyStorage(OpBuilder &b, Location loc, Value context,
                               Descriptor cell) {
  Value reference = handle(b, loc, context, cell);
  return loadSupplyStorage(b, loc, reference, cell);
}

inline void storeSupplyStorage(OpBuilder &b, Location loc, Value reference,
                               Descriptor cell, Value packed) {
  if (cell.hdlSupply) {
    Value mask = arith::ConstantIntOp::create(b, loc, 3, 64);
    Value state = arith::AndIOp::create(b, loc, packed, mask);
    Value width = arith::ConstantIntOp::create(b, loc, 32, 64);
    Value high = arith::ShLIOp::create(b, loc, state, width);
    Value offset = arith::ConstantIntOp::create(b, loc, 2, 64);
    Value shifted = arith::ShRUIOp::create(b, loc, packed, offset);
    Value low = arith::TruncIOp::create(b, loc, b.getI32Type(), shifted);
    Value voltage = arith::ExtUIOp::create(b, loc, b.getI64Type(), low);
    Value flat = arith::OrIOp::create(b, loc, high, voltage);
    packed = sim::SimPackedUnflattenOp::create(b, loc, cell.type, flat);
  }
  store(b, loc, reference, packed);
}
} // namespace talos::upf_detail
#endif
