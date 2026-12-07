#ifndef TALOS_UPF_HDLSUPPLYTYPE_H
#define TALOS_UPF_HDLSUPPLYTYPE_H

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/SymbolTable.h"
#include "talos/Dialect/Slang/SlangOps.h"

namespace talos {
inline slangir::TypeAliasTypeOp findUPFSupplyTypedef(mlir::ModuleOp module) {
  slangir::TypeAliasTypeOp result;
  module.walk([&](slangir::PackageSymbolOp package) -> mlir::WalkResult {
    auto name = package->getAttrOfType<mlir::StringAttr>("name");
    if (!name || name.getValue() != "UPF")
      return mlir::WalkResult::advance();
    for (auto alias : package->getRegion(0).getOps<slangir::TypeAliasTypeOp>())
      if (auto member = alias->getAttrOfType<mlir::StringAttr>("name");
          member && member.getValue() == "supply_net_type") {
        result = alias;
        return mlir::WalkResult::interrupt();
      }
    return mlir::WalkResult::advance();
  });
  return result;
}

// Slang's ownership chain identifies a declaration in a procedural block,
// named statement block or subroutine. Stop at the owning instance scope.
inline bool isProceduralHDLDeclaration(mlir::Operation *declaration) {
  for (auto *owner = declaration->getParentOp(); owner;
       owner = owner->getParentOp()) {
    if (mlir::isa<slangir::InstanceSymbolOp>(owner))
      return false;
    if (mlir::isa<slangir::SubroutineSymbolOp, slangir::ProceduralBlockSymbolOp,
                  slangir::StatementBlockSymbolOp>(owner))
      return true;
  }
  return false;
}

inline bool isHDLSupplyObject(mlir::ModuleOp module, mlir::Operation *op,
                              slangir::TypeAliasTypeOp supplyType,
                              mlir::SymbolTableCollection &symbols) {
  using namespace mlir;
  auto layers = op->getAttrOfType<ArrayAttr>("vpi_typedef_layers");
  if (!layers || !supplyType)
    return false;
  // IEEE 1801-2018 4.5.3.1 and 6.24.4 (upf.txt:1850-1851,8149-8153)
  // identify the UPF package typedef by declaration. A structurally
  // identical variable can hold a query result or use another typedef.
  for (auto layer : layers.getAsRange<DictionaryAttr>()) {
    auto path = layer.getAs<DenseI64ArrayAttr>("path");
    if (!path || !path.empty())
      continue;
    auto aliases = layer.getAs<ArrayAttr>("aliases");
    if (!aliases)
      continue;
    for (auto entry : aliases.getAsRange<SymbolRefAttr>())
      if (symbols.lookupSymbolIn(module, entry) == supplyType.getOperation())
        return true;
  }
  return false;
}
} // namespace talos
#endif
