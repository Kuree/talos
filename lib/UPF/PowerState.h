#ifndef TALOS_UPF_POWERSTATE_H
#define TALOS_UPF_POWERSTATE_H
#include "ControlValue.h"
#include "mlir/IR/Builders.h"
#include "talos/Dialect/UPF/UPFOps.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include <utility>
namespace talos {
unsigned getSupplyStateSelectionID(upf::UPFSupplySetOp set,
                                   llvm::StringRef name);

struct SupplyStateEvaluation {
  mlir::Value normal, conflict, illegal, supplyMismatch;
};
// IEEE 1801-2018 6.47: interpretation for power-state evaluation only.
// Preserve packed storage/voltage and return the interpreted i32 state field.
mlir::Value
interpretedSupplyState(mlir::OpBuilder &builder, mlir::Location location,
                       mlir::Value packed,
                       std::optional<upf::PartialOnTranslation> translation);
llvm::SmallVector<mlir::FlatSymbolRefAttr>
getSupplySetReferences(upf::UPFSupplySetOp set);
llvm::SmallVector<upf::ExpressionTokenAttr>
getSupplySetControlReferences(upf::UPFSupplySetOp set);
// Strategy-local catalogs and supplying/global catalogs participate in the
// effective policy; another consumer strategy's private catalog does not.
llvm::SmallVector<upf::UPFSupplySetOp>
getRetentionSupplyPolicies(mlir::Operation *from, mlir::FlatSymbolRefAttr root,
                           mlir::SymbolTableCollection *symbols = nullptr,
                           llvm::function_ref<bool()> charge = {});
// The transition monitor samples this set at stable supply publication
// boundaries, so a same-step HI -> LO -> HI excursion contributes no edge.
// IEEE 1801-2018 9.4 (upf.txt:14398-14416) defines transitions using active
// states. Sampling only the stable publication is Talos's scheduling choice.
struct PowerStateActivity {
  llvm::StringRef name;
  mlir::Value active;
  llvm::StringRef abstractState;
  mlir::Value current;
};
using PowerStateActivities = llvm::SmallVector<PowerStateActivity>;

// Mask active abstractions while leaving their active membership available
// to state references and transition detection.
void findCurrentPowerStates(mlir::OpBuilder &builder, mlir::Location location,
                            llvm::MutableArrayRef<PowerStateActivity> states);
SupplyStateEvaluation
evaluateSupplySet(upf::UPFSupplySetOp set, mlir::OpBuilder &builder,
                  mlir::Location location, mlir::Value context,
                  const llvm::StringMap<upf_detail::Descriptor> &descriptors,
                  llvm::function_ref<mlir::Value(mlir::FlatSymbolRefAttr)> read,
                  PowerStateActivities *activeStates = nullptr,
                  mlir::Value selection = {});
} // namespace talos
#endif
