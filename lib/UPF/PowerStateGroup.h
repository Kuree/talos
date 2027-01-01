#ifndef TALOS_UPF_POWERSTATEGROUP_H
#define TALOS_UPF_POWERSTATEGROUP_H

#include "ControlValue.h"
#include "PowerStateControls.h"
#include "mlir/IR/Builders.h"
#include "llvm/ADT/STLFunctionalExtras.h"

namespace talos::upf_detail {

struct PowerStateGroupLowering {
  mlir::OpBuilder &builder;
  const llvm::StringMap<Descriptor> &descriptors;
  const PowerStateControls &stateControls;
  llvm::function_ref<mlir::Value(mlir::Location, mlir::Value,
                                 mlir::FlatSymbolRefAttr)>
      readSupply;
  llvm::function_ref<llvm::SmallVector<Descriptor>(mlir::FlatSymbolRefAttr)>
      supplyDependencies;
  llvm::function_ref<sim::SimFuncOp(mlir::Location, llvm::StringRef)>
      createMonitor;
  llvm::function_ref<Descriptor(mlir::Location, llvm::StringRef, mlir::Type)>
      storage;
};

mlir::LogicalResult
lowerPowerStateGroups(llvm::ArrayRef<upf::UPFStateGroupOp> groups,
                      const PowerStateGroupLowering &lowering,
                      llvm::ArrayRef<upf::UPFStateTransitionsOp> catalogs);

} // namespace talos::upf_detail
#endif
