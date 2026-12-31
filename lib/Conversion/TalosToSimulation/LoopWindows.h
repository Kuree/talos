//===- LoopWindows.h - Selects in loops with constant bounds ----*- C++ -*-===//
#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H

#include "Detail.h"
#include "llvm/ADT/DenseMap.h"

namespace talos::simlowering {

/// Finds a contiguous range covered by a select in a counted for-loop.
class LoopWindows {
public:
  using BitWindow = std::pair<uint64_t, uint64_t>;
  struct Coverage {
    ::mlir::Operation *loop;
    // Offsets in execution order. Branches can count as the same write only
    // if they select the same bits on each iteration.
    uint64_t first, last, width;
  };

  explicit LoopWindows(::mlir::Operation *function) : function(function) {}

  /// `getWindow` finds the offset and width selected at a given counter value.
  std::optional<Coverage>
  get(::mlir::Operation *select,
      llvm::function_ref<std::optional<BitWindow>(IndexEvaluator)> getWindow);

private:
  struct Loop {
    ::mlir::StringAttr variable;
    int64_t first, last;
    uint64_t steps;
  };

  std::optional<Loop> analyze(ir::SVForLoopStatementOp loop);

  ::mlir::Operation *function;
  llvm::DenseMap<::mlir::StringAttr, llvm::SmallVector<::mlir::Operation *, 4>>
      declarationsAndWrites;
  llvm::DenseMap<::mlir::Operation *, std::optional<Loop>> loops;
};

} // namespace talos::simlowering
#endif // TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H
