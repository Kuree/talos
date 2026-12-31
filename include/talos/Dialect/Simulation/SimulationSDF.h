//===- SimulationSDF.h - Encode executable SDF path references -*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONSDF_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONSDF_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/SDFRuntimeLayout.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/Support/Endian.h"

#include <cstdint>
#include <string>

namespace talos::sim {

// Resolve storage IDs at code generation, when the selected backend has
// assigned state offsets. The static SDF frontend has no runtime table.
inline mlir::FailureOr<std::string>
encodeSDFAnnotationTable(SimSDFAnnotateOp op,
                         const llvm::DenseMap<uint64_t, uint64_t> &offsets) {
  auto table = op.getTable();
  auto paths = table.getAs<mlir::ArrayAttr>("paths");
  auto precision = table.getAs<mlir::IntegerAttr>("precision");
  auto corner = table.getAs<mlir::IntegerAttr>("corner");
  auto sourceCorner = table.getAs<mlir::IntegerAttr>("source_corner");
  auto factor = table.getAs<mlir::StringAttr>("factor");
  auto scope = table.getAs<mlir::StringAttr>("scope");
  if (!paths || paths.size() > talos::sdf::RuntimeAnnotationTable::maxTargets ||
      !precision || precision.getInt() <= 0 || !corner || corner.getInt() < 0 ||
      corner.getInt() > 2 || !sourceCorner || sourceCorner.getInt() < 0 ||
      sourceCorner.getInt() > 2 || !factor || !scope)
    return op.emitOpError("invalid runtime SDF annotation table");
  std::string bytes;
  auto appendWord = [&](uint64_t value) {
    char word[sizeof(value)];
    llvm::support::endian::write64le(word, value);
    bytes.append(word, sizeof(word));
  };
  auto appendText = [&](llvm::StringRef value) {
    appendWord(value.size());
    bytes.append(value.data(), value.size());
  };
  appendWord(talos::sdf::RuntimeAnnotationTable::version);
  appendWord(paths.size());
  appendWord(precision.getInt());
  appendWord(corner.getInt());
  appendWord(sourceCorner.getInt());
  appendText(scope.getValue());
  appendText(factor.getValue());
  for (mlir::Attribute entry : paths) {
    auto path = mlir::dyn_cast<mlir::DictionaryAttr>(entry);
    if (!path)
      return op.emitOpError("invalid runtime SDF path record");
    auto quantum = path.getAs<mlir::IntegerAttr>("precision");
    auto cells = path.getAs<mlir::DenseI64ArrayAttr>("cells");
    if (!quantum || quantum.getInt() <= 0 || !cells ||
        (cells.size() != 3 &&
         cells.size() !=
             talos::sdf::RuntimeAnnotationTable::Path::transitionCount))
      return op.emitOpError("expected three or twelve SDF delays");
    appendWord(quantum.getInt());
    appendWord(cells.size());
    for (int64_t cell : cells.asArrayRef()) {
      auto found = offsets.find(cell);
      if (found == offsets.end())
        return op.emitOpError(
            "runtime SDF path delay cell has no state offset");
      appendWord(found->second);
    }
    for (llvm::StringRef name : {"instance", "cell_type", "input", "output"}) {
      auto value = path.getAs<mlir::StringAttr>(name);
      if (!value)
        return op.emitOpError("invalid runtime SDF path identity");
      appendText(value.getValue());
    }
    if (cells.size() ==
        talos::sdf::RuntimeAnnotationTable::Path::transitionCount) {
      auto guard = path.getAs<mlir::StringAttr>("guard");
      appendText(guard ? guard.getValue() : llvm::StringRef());
      for (auto name : {"reject_percent", "error_percent"}) {
        auto percent = path.getAs<mlir::IntegerAttr>(name);
        appendWord(percent ? percent.getUInt() : 100);
      }
    }
  }
  return bytes;
}

} // namespace talos::sim

#endif
