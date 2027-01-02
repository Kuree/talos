//===- NamedProcess.h - Whole-procedure named body lookup -------*- C++ -*-===//

#ifndef TALOS_DIALECT_NAMEDPROCESS_H
#define TALOS_DIALECT_NAMEDPROCESS_H

#include "mlir/IR/Operation.h"
#include "talos/Dialect/SemanticTraits.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/STLExtras.h"

namespace talos {
// IEEE 1800-2023 9.2/9.3.5: the outer named body (including an implicit
// labeled-statement block) supplies the supported whole-procedure name.
// Peel one leading timing wrapper, not nested conditional/loop/block scopes.
inline ir::SVBlockStatementOp getNamedProcessBody(mlir::Operation *procedure) {
  if (procedure->getNumRegions() != 1 || procedure->getRegion(0).empty() ||
      !llvm::hasSingleElement(procedure->getRegion(0).front()))
    return {};
  mlir::Operation *body = &procedure->getRegion(0).front().front();
  if (auto timed = mlir::dyn_cast<ir::SVTimedStatementOp>(body)) {
    if (timed.getBody().empty())
      return {};
    body = nullptr;
    for (mlir::Operation &child : timed.getBody().front()) {
      if (child.hasTrait<talos::ir::OpTrait::SemanticTimingNode>())
        continue;
      if (body)
        return {};
      body = &child;
    }
  }
  auto block = mlir::dyn_cast_or_null<ir::SVBlockStatementOp>(body);
  return block && block.getBlockSymbolAttr() && block.getBlockPathAttr() &&
                 !block.getBlockPathAttr().getValue().empty()
             ? block
             : ir::SVBlockStatementOp{};
}
} // namespace talos
#endif
