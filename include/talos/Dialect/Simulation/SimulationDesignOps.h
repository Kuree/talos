//===- SimulationDesignOps.h - Operations a design owns ---------*- C++ -*-===//
//
// Designs, and the functions and declarations they own, sit directly in a
// module or a design (the DesignLevel trait). Finding one of them therefore
// needs only the operations of module and design blocks, where a walk also
// steps through every operation of every function body.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONDESIGNOPS_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONDESIGNOPS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/IR/Visitors.h"
#include "llvm/ADT/STLExtras.h"

#include <optional>
#include <string>
#include <type_traits>

namespace talos::sim {

/// Calls `callback` on exactly the operations `root->walk(callback)` would,
/// in the same order, for a callback whose parameter is a design-level
/// operation. Below a module or a design it visits the operations of their
/// blocks, entering only nested modules and designs; any other root keeps the
/// walk. As in a walk, the callback may erase the operation it receives, and
/// when it returns a WalkResult, an interrupt ends the visit and is returned.
template <typename FnT, typename OpT = mlir::detail::first_argument<FnT>,
          typename ResultT = std::invoke_result_t<FnT &, OpT>>
ResultT forEachDesignOp(mlir::Operation *root, FnT &&callback) {
  static_assert(OpT::template hasTrait<talos::sim::OpTrait::DesignLevel>(),
                "only design-level operations sit directly in module and "
                "design blocks");
  if (!llvm::isa<mlir::ModuleOp, SimDesignOp>(root))
    return root->walk(callback);
  constexpr bool interruptible = std::is_same_v<ResultT, mlir::WalkResult>;
  // As the walk does, visit an operation after the operations nested in it,
  // and step past it before the callback runs.
  auto visit = [&](auto &self, mlir::Operation *operation) -> bool {
    if (llvm::isa<mlir::ModuleOp, SimDesignOp>(operation))
      for (mlir::Region &region : operation->getRegions())
        for (mlir::Block &block : llvm::make_early_inc_range(region))
          for (mlir::Operation &nested : llvm::make_early_inc_range(block))
            if (self(self, &nested))
              return true;
    if (auto typed = llvm::dyn_cast<OpT>(operation)) {
      if constexpr (interruptible)
        return callback(typed).wasInterrupted();
      else
        callback(typed);
    }
    return false;
  };
  if constexpr (interruptible)
    return visit(visit, root) ? mlir::WalkResult::interrupt()
                              : mlir::WalkResult::advance();
  else
    visit(visit, root);
}

/// A process as the user knows it: its kind and the scope it is declared in,
/// e.g. "initial process in top.u".
std::string describeProcess(SimFuncOp process);

/// Emits a native::FallbackRecord about `process` (which may be null) when
/// `module` asks for them.
void reportProcessFallback(mlir::ModuleOp module, llvm::StringRef kind,
                           llvm::StringRef reason, SimFuncOp process,
                           std::optional<mlir::Location> location,
                           std::string detail);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONDESIGNOPS_H
