//===- AssocReadSite.h - Associative array read locations -------*- C++ -*-===//

#ifndef TALOS_CONVERSION_ASSOCREADSITE_H
#define TALOS_CONVERSION_ASSOCREADSITE_H

#include "mlir/IR/BuiltinAttributes.h"
#include "mlir/IR/Location.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/Twine.h"
#include <string>

namespace talos {

/// Keep the file:line:column format of bytecode locations. The source
/// number distinguishes reads even when their locations coincide.
inline std::string getAssocReadSite(mlir::Location location) {
  auto source = location->findInstanceOf<mlir::FileLineColLoc>();
  std::string site = source ? (source.getFilename().getValue() + ":" +
                               llvm::Twine(source.getLine()) + ":" +
                               llvm::Twine(source.getColumn()))
                                  .str()
                            : "<unknown>:0:0";
  site.push_back('\0');
  return site;
}

/// Whether an associative array read prints no warning for a missing entry.
inline bool isQuietAssocRead(mlir::Operation *read) {
  if (auto lookup = mlir::dyn_cast<sim::SimAssocTryReadOp>(read))
    return lookup.getQuiet();
  return mlir::cast<sim::SimAssocReadOp>(read).getQuiet();
}

} // namespace talos

#endif // TALOS_CONVERSION_ASSOCREADSITE_H
