//===- SimulationSDF.h - Encode executable SDF path references -*- C++ -*-===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONSDF_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONSDF_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Runtime/SDFRuntimeLayout.h"

#include "llvm/Support/Endian.h"

#include <cstdint>
#include <string>

namespace talos::sim {

// Each target names one rule in the order in which the root initializer
// registers them. The mutable timing banks belong to the rules themselves.
inline mlir::FailureOr<std::string>
encodeSDFAnnotationTable(SimSDFAnnotateOp op) {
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
    auto registration = path.getAs<mlir::IntegerAttr>("registration");
    if (!quantum || quantum.getInt() <= 0 || !registration ||
        registration.getInt() < 0)
      return op.emitOpError("invalid SDF path registration");
    appendWord(quantum.getInt());
    appendWord(registration.getUInt());
    for (llvm::StringRef name : {"instance", "cell_type", "input", "output"}) {
      auto value = path.getAs<mlir::StringAttr>(name);
      if (!value)
        return op.emitOpError("invalid runtime SDF path identity");
      appendText(value.getValue());
    }
    auto appendOptionalText = [&](llvm::StringRef name) {
      auto text = path.getAs<mlir::StringAttr>(name);
      appendText(text ? text.getValue() : llvm::StringRef());
    };
    auto appendOptionalWord = [&](llvm::StringRef name, uint64_t missing) {
      auto word = path.getAs<mlir::IntegerAttr>(name);
      appendWord(word ? word.getUInt() : missing);
    };
    appendOptionalText("guard");
    appendOptionalWord("reject_percent", 100);
    appendOptionalWord("error_percent", 100);
    appendOptionalWord("annotated_limits", 0);
    appendOptionalWord("unit", 0);
    appendOptionalText("label_delays");
    appendOptionalText("label_pulse");
  }
  auto interconnect = table.getAs<mlir::BoolAttr>("interconnect");
  appendWord(!interconnect || interconnect.getValue());
  auto ports = table.getAs<mlir::StringAttr>("unsupported_ports");
  appendText(ports ? ports.getValue() : llvm::StringRef());
  auto specparams = table.getAs<mlir::ArrayAttr>("specparams");
  appendWord(specparams ? specparams.size() : 0);
  if (specparams)
    for (mlir::Attribute entry : specparams) {
      auto specparam = mlir::dyn_cast<mlir::DictionaryAttr>(entry);
      if (!specparam)
        return op.emitOpError("invalid runtime SDF specparam record");
      for (llvm::StringRef name :
           {"instance", "cell_type", "name", "path", "value", "expression"}) {
        auto value = specparam.getAs<mlir::StringAttr>(name);
        if (!value)
          return op.emitOpError("invalid runtime SDF specparam text");
        appendText(value.getValue());
      }
      for (llvm::StringRef name : {"unit", "precision"}) {
        auto value = specparam.getAs<mlir::IntegerAttr>(name);
        if (!value || value.getInt() <= 0)
          return op.emitOpError("invalid runtime SDF specparam time scale");
        appendWord(value.getInt());
      }
      auto fixed = specparam.getAs<mlir::BoolAttr>("fixed");
      appendWord(fixed && fixed.getValue());
    }
  return bytes;
}

} // namespace talos::sim

#endif
