#ifndef TALOS_UPF_STATETRANSITIONS_H
#define TALOS_UPF_STATETRANSITIONS_H

#include "PowerState.h"

namespace talos::upf_detail {
void monitorPowerStateTransitions(
    mlir::OpBuilder &builder, upf::UPFStateTransitionsOp catalog,
    mlir::Value context, llvm::ArrayRef<PowerStateActivity> states,
    bool allowUndefined,
    llvm::function_ref<Descriptor(mlir::Location, llvm::StringRef, mlir::Type)>
        storage,
    llvm::function_ref<void(mlir::Value, llvm::StringRef, llvm::StringRef)>
        report);
} // namespace talos::upf_detail

#endif
