#ifndef TALOS_UPF_POWERSTATECONTROLS_H
#define TALOS_UPF_POWERSTATECONTROLS_H

#include "ControlValue.h"
#include "mlir/IR/BuiltinOps.h"

namespace talos::upf_detail {

struct PowerStateSupplyWrite {
  Descriptor storage;
  int32_t state;
};

struct PowerStateSelectionWrite {
  Descriptor selection, time;
  unsigned id;
  SmallVector<unsigned, 2> related, refinements;
};

struct PowerStateCommandPlan {
  StringAttr name;
  unsigned selection;
  SmallVector<PowerStateSupplyWrite> supplies;
  std::string error;
  SmallVector<PowerStateSelectionWrite, 2> markers;
};

struct PowerStateControl {
  StringAttr name;
  Descriptor selection, time;
  SmallVector<PowerStateCommandPlan, 2> states;
  StringRef unsupported;
};

// The selector is independent of the physical supplies. It records deferred
// requests while ordinary supply and logic expressions keep their own inputs.
using PowerStateControls = llvm::StringMap<PowerStateControl>;

template <typename Catalog>
inline const Descriptor *
findPowerStateSelection(const PowerStateControls &controls, Catalog catalog) {
  auto found = controls.find(catalog.getSymName());
  return found == controls.end() ? nullptr : &found->second.selection;
}
template <typename Catalog>
inline Value readPowerStateSelection(OpBuilder &builder, Location loc,
                                     Value context,
                                     const PowerStateControls &controls,
                                     Catalog catalog) {
  if (auto cell = findPowerStateSelection(controls, catalog)) {
    Value ref = handle(builder, loc, context, *cell);
    return load(builder, loc, ref);
  }
  return {};
}

PowerStateControls planPowerStateControls(
    ModuleOp module, ArrayRef<upf::UPFSupplySetOp> sets,
    ArrayRef<upf::UPFStateGroupOp> groups,
    const llvm::StringMap<Descriptor> &supplies,
    llvm::function_ref<Descriptor(Location, StringRef, Type)> createStorage);

} // namespace talos::upf_detail
#endif
