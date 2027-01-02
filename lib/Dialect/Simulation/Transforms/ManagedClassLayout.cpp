//===- ManagedClassLayout.cpp - Materialize class field offsets -----------===//

#include "talos/Dialect/Simulation/Transforms/ManagedClassLayout.h"
#include "talos/Analysis/ManagedClassLayoutAnalysis.h"

using namespace mlir;

namespace talos::sim {

LogicalResult materializeManagedClassFieldOffsets(
    const analysis::ManagedClassLayoutAnalysis &analysis) {
  for (const analysis::ManagedClassLayoutAnalysis::Class &layout :
       analysis.classes) {
    for (const analysis::ManagedClassLayoutAnalysis::Field &field :
         layout.fields) {
      SimClassFieldDeclOp declaration = field.declaration;
      if (auto existing = declaration->getAttrOfType<IntegerAttr>("offset");
          existing && existing.getValue().getZExtValue() != field.offset)
        return declaration.emitOpError(
            "field offset disagrees with the shared managed class layout");
      declaration->setAttr(
          "offset",
          IntegerAttr::get(IntegerType::get(declaration.getContext(), 64),
                           field.offset));
    }
  }
  return success();
}

} // namespace talos::sim
