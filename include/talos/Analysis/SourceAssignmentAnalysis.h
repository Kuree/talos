//===- SourceAssignmentAnalysis.h - Assigned source variables ---*- C++ -*-===//
#ifndef TALOS_ANALYSIS_SOURCEASSIGNMENTANALYSIS_H
#define TALOS_ANALYSIS_SOURCEASSIGNMENTANALYSIS_H
#include "mlir/IR/Operation.h"
#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/BitVector.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include <cstdint>
#include <optional>
#include <utility>

namespace talos::analysis {

/// Finds the variables of a function whose value from before the call can
/// matter: one that some path reads, or needs at the return, before the call
/// has assigned all of the bits in question. It works on the statements of
/// `talos.sv`, before a variable has any storage.
///
/// The facts are those of a must analysis: at a join only what each path
/// assigned stays assigned. A statement or expression that the analysis does
/// not know assigns nothing.
class SourceAssignmentAnalysis {
public:
  /// The bits from `first` up to, but not including, `second`.
  using Range = std::pair<uint64_t, uint64_t>;
  struct Variable {
    /// The number of bits, or UINT64_MAX if accesses are of the whole only.
    uint64_t width = UINT64_MAX;
    /// Whether the call itself gives the variable a value, as for an input.
    bool assignedAtEntry = false;
    /// Whether the return takes the value, as for an output.
    bool neededAtReturn = false;
    /// The bits that hold no data, as those between the members of a struct.
    llvm::SmallVector<Range, 0> padding;
  };
  struct Access {
    /// The expression that reads, or the assignment that writes.
    mlir::Operation *op;
    unsigned variable;
    bool isWrite = false;
    /// The bits. A write that may be of other bits is not listed.
    uint64_t low = 0;
    uint64_t width = UINT64_MAX;
  };
  /// Assignments that select another part of the variable in each iteration.
  /// The loops write all of `ranges` if each iteration performs one of them and
  /// each loop runs to its end. Each loop knows its iterations in advance.
  struct LoopWrite {
    unsigned variable;
    /// The assignments, which write the same bits as each other.
    llvm::SmallVector<mlir::Operation *, 1> ops;
    /// The loops around them, the innermost first.
    llvm::SmallVector<mlir::Operation *, 2> loops;
    llvm::SmallVector<Range, 1> ranges;
  };

  /// `reentries` are the expressions that may call `function` again, after
  /// which its static variables have the values of that other call. `constant`
  /// tells whether a condition is always true or always false. `enters`
  /// proves that the first iteration of a counted loop runs.
  SourceAssignmentAnalysis(
      mlir::Operation *function, llvm::ArrayRef<Variable> variables,
      llvm::ArrayRef<Access> accesses, llvm::ArrayRef<LoopWrite> loopWrites,
      const llvm::DenseSet<mlir::Operation *> &reentries,
      llvm::function_ref<std::optional<bool>(mlir::Operation *)> constant,
      llvm::function_ref<bool(mlir::Operation *)> enters = {});

  /// Whether the function can use a value of the variable from before the call.
  bool usesEarlierValue(unsigned variable) const { return earlier[variable]; }

private:
  llvm::BitVector earlier;
};

} // namespace talos::analysis
#endif // TALOS_ANALYSIS_SOURCEASSIGNMENTANALYSIS_H
