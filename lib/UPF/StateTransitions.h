#ifndef TALOS_UPF_STATETRANSITIONS_H
#define TALOS_UPF_STATETRANSITIONS_H

#include "PowerState.h"

namespace talos::upf_detail {
void monitorPowerStateTransitions(
    OpBuilder &builder, upf::UPFStateTransitionsOp catalog, Value context,
    ArrayRef<PowerStateActivity> states, bool allowUndefined,
    llvm::function_ref<Descriptor(Location, StringRef, Type)> storage,
    llvm::function_ref<void(Value, StringRef, StringRef)> report);
} // namespace talos::upf_detail

#endif
