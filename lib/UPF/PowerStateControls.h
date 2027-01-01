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
  llvm::SmallVector<unsigned, 2> related, refinements;
};

struct PowerStateCommandPlan {
  mlir::StringAttr name;
  unsigned selection;
  llvm::SmallVector<PowerStateSupplyWrite> supplies;
  std::string error;
  llvm::SmallVector<PowerStateSelectionWrite, 2> markers;
};

struct PowerStateControl {
  mlir::StringAttr name;
  Descriptor selection, time;
  llvm::SmallVector<PowerStateCommandPlan, 2> states;
  llvm::StringRef unsupported;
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
inline mlir::Value
readPowerStateSelection(mlir::OpBuilder &builder, mlir::Location loc,
                        mlir::Value context, const PowerStateControls &controls,
                        Catalog catalog) {
  if (auto cell = findPowerStateSelection(controls, catalog)) {
    mlir::Value ref = handle(builder, loc, context, *cell);
    return load(builder, loc, ref);
  }
  return {};
}

PowerStateControls planPowerStateControls(
    mlir::ModuleOp module, llvm::ArrayRef<upf::UPFSupplySetOp> sets,
    llvm::ArrayRef<upf::UPFStateGroupOp> groups,
    const llvm::StringMap<Descriptor> &supplies,
    llvm::function_ref<Descriptor(mlir::Location, llvm::StringRef, mlir::Type)>
        createStorage);

} // namespace talos::upf_detail
#endif
