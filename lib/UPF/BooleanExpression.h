#ifndef TALOS_UPF_BOOLEANEXPRESSION_H
#define TALOS_UPF_BOOLEANEXPRESSION_H
#include "talos/Dialect/UPF/UPFAttrs.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/Twine.h"
namespace talos {
using ResolveUPFControl =
    llvm::function_ref<mlir::FailureOr<upf::ExpressionTokenAttr>(
        llvm::StringRef)>;
using ResolveUPFStateObject =
    llvm::function_ref<mlir::FailureOr<mlir::FlatSymbolRefAttr>(
        llvm::StringRef)>;
mlir::FailureOr<upf::ExpressionAttr>
parseUPFBooleanExpression(llvm::StringRef text, mlir::MLIRContext *context,
                          ResolveUPFControl resolve,
                          llvm::function_ref<void(const llvm::Twine &)> report);
mlir::FailureOr<upf::StateLogicAttr>
parseUPFStateLogic(llvm::StringRef text, mlir::MLIRContext *context,
                   ResolveUPFControl resolve,
                   ResolveUPFStateObject resolveObject,
                   llvm::function_ref<void(const llvm::Twine &)> report);
} // namespace talos
#endif
