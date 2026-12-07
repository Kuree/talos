#ifndef TALOS_UPF_ELABORATESUPPLY_H
#define TALOS_UPF_ELABORATESUPPLY_H
#include "PowerStateControls.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/STLFunctionalExtras.h"
namespace talos {
struct SupplyTableEntry {
  mlir::StringAttr name;
  upf_detail::Descriptor storage;
  bool writable;
};
mlir::LogicalResult lowerSupplyAccesses(
    sim::SimDesignOp design, llvm::ArrayRef<SupplyTableEntry> entries,
    const upf_detail::PowerStateControls &stateControls,
    llvm::function_ref<uint64_t(mlir::Location, llvm::StringRef, mlir::Type)>
        createStorage);
} // namespace talos
#endif
