//===- ReferenceWriteAnalysis.h - Writes behind a reference -----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_REFERENCEWRITEANALYSIS_H
#define TALOS_ANALYSIS_REFERENCEWRITEANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/SymbolTable.h"
#include "mlir/IR/Value.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"

namespace talos::analysis {

/// Whether a value of `type` can name storage, a net or a driver.
bool isReferenceType(mlir::Type type);

/// Whether the operation can write through this operand according to its
/// memory effects. This does not follow aliases or enter callees.
bool mayWriteThrough(mlir::OpOperand &use);

/// Answers whether anything may be written through a reference. It follows
/// the reference into subelements, conversions, block arguments and the
/// formals of the subroutines, processes and observers that receive it. An
/// operation it does not know counts as a write.
class ReferenceWriteAnalysis {
public:
  explicit ReferenceWriteAnalysis(mlir::SymbolTable &symbols)
      : symbols(symbols) {}

  /// Returns true if the operation itself may write through the operand.
  /// Otherwise calls `follow` for each value that names the same storage, or
  /// a part of it, because of this use.
  bool visitUse(mlir::OpOperand &use,
                llvm::function_ref<void(mlir::Value)> follow) const;

  /// Whether a use of `reference`, or of a value it leads to, may write. A
  /// formal that is bound to one fixed descriptor is not followed: the
  /// accesses in its function name that descriptor themselves.
  bool mayWrite(mlir::Value reference);

  /// Whether `value` is an entry argument bound to one fixed descriptor.
  static bool isBoundFormal(mlir::Value value);

private:
  mlir::SymbolTable &symbols;
  llvm::DenseMap<mlir::Value, bool> known;
};

/// Calls `write` for each variable and net that something may write without a
/// reference to it in a body: the attributes and declarations of the design
/// that name a descriptor. These are the switch outputs (28.7-9), and what
/// is bound to a formal of a function whose body is not there. The other
/// attributes with descriptors do not write: the dependencies of clocking
/// events, the bindings of names, the operands of a constraint, and what
/// analyses derived. VPI inventories do not write either; a write by VPI
/// itself is a matter of the access mode, not of the design.
void forEachWriteWithoutReference(
    sim::SimDesignOp design,
    llvm::function_ref<void(mlir::Operation *, schedule::ComputeResourceKind,
                            uint64_t)>
        write);

} // namespace talos::analysis

#endif
