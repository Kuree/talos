//===- LoopWindows.h - Selects in loops with constant bounds ----*- C++ -*-===//
#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H

#include "Detail.h"
#include "llvm/ADT/DenseMap.h"

namespace talos::simlowering {

/// Finds a contiguous range covered by a select in a nest of counted for-loops.
class LoopWindows {
public:
  using BitWindow = std::pair<uint64_t, uint64_t>;
  struct Coverage {
    // Enclosing counted loops, innermost first.
    llvm::SmallVector<::mlir::Operation *, 2> loops;
    // Execution-order offset at the first iteration and signed bit stride per
    // step of each loop in `loops`. Branches can count as the same write only
    // if they select the same bits on each iteration tuple.
    uint64_t base;
    llvm::SmallVector<int64_t, 2> deltas;
    uint64_t low, high, width;
  };

  LoopWindows(
      ::mlir::Operation *function,
      llvm::function_ref<bool(::mlir::Operation *)> isInputCallArgument)
      : function(function), isInputCallArgument(isInputCallArgument) {}

  /// Whether the loop is known to execute at least once.
  bool enters(::mlir::Operation *op);

  /// `getWindow` finds the offset and width selected at a given counter tuple.
  std::optional<Coverage>
  get(::mlir::Operation *select,
      llvm::function_ref<std::optional<BitWindow>(IndexEvaluator)> getWindow);

private:
  struct Loop {
    ::mlir::StringAttr variable;
    int64_t first, last, step;
    uint64_t steps;
  };

  std::optional<Loop> analyze(ir::SVForLoopStatementOp loop);
  bool isPlainRead(::mlir::Operation *use) const;

  ::mlir::Operation *function;
  llvm::function_ref<bool(::mlir::Operation *)> isInputCallArgument;
  llvm::DenseMap<::mlir::StringAttr, llvm::SmallVector<::mlir::Operation *, 4>>
      declarationsAndWrites;
  llvm::DenseMap<::mlir::Operation *, std::optional<Loop>> loops;
};

} // namespace talos::simlowering
#endif // TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H
