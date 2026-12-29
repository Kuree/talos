//===- SSAValueAnalysis.h - Shared forwarding facts -------------*- C++ -*-===//
#ifndef TALOS_ANALYSIS_SSAVALUEANALYSIS_H
#define TALOS_ANALYSIS_SSAVALUEANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"

namespace talos::analysis {

/// Sparse SSA dependence through structured region interfaces. Each result and
/// region argument follows its corresponding successor operands (including
/// scf.yield and scf.condition), rather than all values used inside the region.
/// Predicate/bound dependencies are retained independently of value forwarding.
/// The finite union lattice solves loop-carried recurrences without unrolling.
///
/// Dependencies are relative to the supplied SSA input values. Memory reads
/// must be supplied as inputs; this does not infer reaching memory definitions
/// or authorize reordering effects. Unknown region control flow invalidates the
/// query. Rebuild after changing the IR.
class RegionValueDependencyAnalysis {
public:
  RegionValueDependencyAnalysis(mlir::Operation *root,
                                llvm::ArrayRef<mlir::Value> inputs);
  bool isValid() const { return valid; }
  llvm::ArrayRef<mlir::Value> getInputs(mlir::Value value) const;
  /// Inputs of the operands and enclosing control decisions of an operation.
  llvm::SmallVector<mlir::Value> getInputs(mlir::Operation *operation) const;

private:
  bool valid = false;
  llvm::DenseMap<mlir::Value, llvm::SmallVector<mlir::Value>> dependencies;
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<mlir::Value>> controls;
};

/// Immutable function snapshots. Rebuild after changing CFG operands.
class SemanticValueRootAnalysis {
public:
  explicit SemanticValueRootAnalysis(sim::SimFuncOp function);
  mlir::Value lookup(mlir::Value value) const {
    auto found = roots.find(value);
    return found == roots.end() ? value : found->second;
  }

private:
  llvm::DenseMap<mlir::Value, mlir::Value> roots;
};

/// Propagate exact forwarded SSA identities in a closed activation. Suspension
/// functions retain their explicit continuation lanes and are left unchanged.
/// CFG arguments remain intact; only dominated uses are replaced.
bool propagateActivationValueRoots(sim::SimFuncOp function);

/// Live-in blocks of individual SSA values, each computed from the value's
/// uses on first query. isLiveIn(value, block) answers exactly what
/// mlir::Liveness(op).getLiveIn(block).contains(value) does for blocks nested
/// in `op`, without building every block's live set. Rebuild after changing
/// the IR.
class ValueLiveness {
public:
  bool isLiveIn(mlir::Value value, mlir::Block *block) {
    const Spans &live = getLiveIn(value);
    unsigned number = getNumber(block);
    auto next = llvm::upper_bound(live, number, [](unsigned each, auto &span) {
      return each < span.first;
    });
    return next != live.begin() && number < std::prev(next)->second;
  }
  /// Matches mlir::Liveness's live-out set: the value is live into a
  /// successor, or defined in `block` and used in another block of its region.
  bool isLiveOut(mlir::Value value, mlir::Block *block);
  /// The blocks that `value` is live into, in the order of their numbers.
  llvm::SmallVector<mlir::Block *> getLiveInBlocks(mlir::Value value);

private:
  /// Ascending spans [first, second) of block numbers.
  using Spans = llvm::SmallVector<std::pair<unsigned, unsigned>, 2>;
  const Spans &getLiveIn(mlir::Value value);
  unsigned getNumber(mlir::Block *block);
  /// A fused body can hold thousands of values that live across thousands of
  /// blocks. The blocks of a region have successive numbers, so one span
  /// covers a value that lives across all of them.
  llvm::DenseMap<mlir::Block *, unsigned> numbers;
  llvm::SmallVector<mlir::Block *> blocks;
  llvm::DenseMap<mlir::Value, Spans> liveIns;
  /// By block number; clear between two queries.
  llvm::BitVector visited;
};

class ConstantTimeAnalysis {
public:
  explicit ConstantTimeAnalysis(sim::SimFuncOp function);
  bool isConstant(mlir::Value value) const { return constants.contains(value); }

private:
  llvm::DenseSet<mlir::Value> constants;
};

} // namespace talos::analysis
#endif
