#ifndef TALOS_UPF_POWERSTATECONTROLS_H
#define TALOS_UPF_POWERSTATECONTROLS_H

#include "ControlValue.h"
#include "mlir/IR/BuiltinOps.h"

namespace talos::upf_detail {

struct PowerStateSupplyWrite {
  Descriptor storage;
  int32_t state;
};

struct PowerStateCommandPlan {
  StringAttr name;
  unsigned selection;
  SmallVector<PowerStateSupplyWrite> supplies;
  std::string error;
};

struct PowerStateControl {
  StringAttr name;
  Descriptor selection, time;
  SmallVector<PowerStateCommandPlan> states;
};

// The selector is independent of the physical supplies. It records deferred
// requests while ordinary supply and logic expressions keep their own inputs.
using PowerStateControls = llvm::StringMap<PowerStateControl>;

inline const Descriptor *
findPowerStateSelection(const PowerStateControls &controls,
                        upf::UPFSupplySetOp set) {
  auto found = controls.find(set.getSymName());
  return found == controls.end() ? nullptr : &found->second.selection;
}
inline Value readPowerStateSelection(OpBuilder &builder, Location loc,
                                     Value context,
                                     const PowerStateControls &controls,
                                     upf::UPFSupplySetOp set) {
  if (auto cell = findPowerStateSelection(controls, set))
    return load(builder, loc, handle(builder, loc, context, *cell));
  return {};
}

PowerStateControls planPowerStateControls(
    ModuleOp module, ArrayRef<upf::UPFSupplySetOp> sets,
    const llvm::StringMap<Descriptor> &supplies,
    llvm::function_ref<Descriptor(Location, StringRef, Type)> createStorage);

} // namespace talos::upf_detail
#endif
