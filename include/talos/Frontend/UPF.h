#ifndef TALOS_FRONTEND_UPF_H
#define TALOS_FRONTEND_UPF_H
#include "mlir/Support/LogicalResult.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/StringRef.h"
#include <memory>
#include <string>
namespace mlir {
class ModuleOp;
class Pass;
} // namespace mlir
namespace talos {
namespace upf {
class UPFDomainOp;
}
/// Preserve a directed output before net topology merges its wire endpoints.
bool mayRequireUPFOutputBoundary(upf::UPFDomainOp domain,
                                 llvm::StringRef instance,
                                 llvm::StringRef port);
/// Execute UPF against an elaborated Slang IR design. Tcl is compiler-only.
/// Import with FrontendOptions::enableUPF to retain declared selection types.
/// Direct HDL switch expressions are an opt-in extension to 1801-2018 6.22.
mlir::LogicalResult
executeUPF(mlir::ModuleOp module, llvm::ArrayRef<std::string> paths,
           llvm::StringRef resourceDir, llvm::StringRef executablePath,
           bool allowHDLExpressions = false, bool assumePoweredInputs = false);
/// Apply resolved power intent after semantic units have become simulation IR.
std::unique_ptr<mlir::Pass>
createElaborateUPFPass(bool preserveVPIStorage = true);
/// Resolve aggregate domain selections into exclusive ownership boundaries.
mlir::LogicalResult resolveUPFDomainExtents(mlir::ModuleOp module);
/// Reject live behavior modes whose compiler consumers are not implemented.
/// Shared by source execution and direct MLIR elaboration/publication passes.
mlir::LogicalResult validateUPFDesignAttributeBehavior(mlir::ModuleOp module);
/// Forward uniform whole-port predefined policies to the shared consumers.
mlir::LogicalResult normalizeUPFPortDesignAttributes(mlir::ModuleOp module);
mlir::LogicalResult validateUPFPortAttributes(mlir::ModuleOp module);
mlir::LogicalResult normalizeUPFSupplyEquivalences(mlir::ModuleOp module);
/// Check composite topology and full primary interchangeability before
/// mutation.
mlir::LogicalResult validateUPFCompositeDomains(mlir::ModuleOp module);
std::unique_ptr<mlir::Pass> createNormalizeUPFSupplyEquivalencesPass();
std::unique_ptr<mlir::Pass> createResolveUPFDomainExtentsPass();
/// Preserve synchronous event-time publications before optimizer cleanup.
/// Run after unit lowering and again after UPF creates executable writers.
std::unique_ptr<mlir::Pass> createPrepareUPFSnapshotPublicationsPass();
} // namespace talos
#endif
