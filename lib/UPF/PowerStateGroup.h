#ifndef TALOS_UPF_POWERSTATEGROUP_H
#define TALOS_UPF_POWERSTATEGROUP_H

#include "ControlValue.h"
#include "PowerStateControls.h"
#include "mlir/IR/Builders.h"
#include "llvm/ADT/STLFunctionalExtras.h"

namespace talos::upf_detail {

struct PowerStateGroupLowering {
  OpBuilder &builder;
  const llvm::StringMap<Descriptor> &descriptors;
  const PowerStateControls &stateControls;
  llvm::function_ref<Value(Location, Value, FlatSymbolRefAttr)> readSupply;
  llvm::function_ref<SmallVector<Descriptor>(FlatSymbolRefAttr)>
      supplyDependencies;
  llvm::function_ref<sim::SimFuncOp(Location, StringRef)> createMonitor;
  llvm::function_ref<Descriptor(Location, StringRef, Type)> storage;
};

LogicalResult lowerPowerStateGroups(ArrayRef<upf::UPFStateGroupOp> groups,
                                    const PowerStateGroupLowering &lowering,
                                    ArrayRef<upf::UPFStateTransitionsOp> catalogs);

} // namespace talos::upf_detail
#endif
