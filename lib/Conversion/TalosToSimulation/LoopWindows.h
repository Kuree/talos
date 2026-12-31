//===- LoopWindows.h - Selects in loops with constant bounds ----*- C++ -*-===//
#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H

#include "Detail.h"

#include "llvm/ADT/DenseMap.h"

#include <memory>

namespace talos::simlowering {

/// Finds the bits that a select names in each iteration of the loops around it,
/// for `for` and `foreach` loops whose iterations follow from constants alone,
/// as in `for (int i = 0; i < 8; i++) b[i] = a[i];`.
class LoopWindows {
public:
  /// The offset and width of a part of the variable.
  using BitWindow = std::pair<uint64_t, uint64_t>;
  struct Nest {
    /// The loops that count, the innermost first.
    llvm::SmallVector<::mlir::Operation *, 2> loops;
    /// The bits of each iteration, in the order they run.
    llvm::SmallVector<BitWindow> windows;
  };

  /// `mayWrite` tells whether a use of a variable in `function` may change it.
  LoopWindows(::mlir::Operation *function,
              llvm::function_ref<bool(::mlir::Operation *)> mayWrite)
      : function(function), mayWrite(mayWrite) {}

  /// `selects` are nested, the innermost first. `getWindow` finds the offset
  /// and width of what they name with the indices that it gets.
  std::optional<Nest>
  get(llvm::ArrayRef<::mlir::Operation *> selects,
      llvm::function_ref<std::optional<BitWindow>(IndexEvaluator)> getWindow);

private:
  struct Iterator {
    ::mlir::StringAttr variable;
    /// The bounds of a dimension of a `foreach`.
    int64_t left, right;
  };
  struct Loop {
    llvm::SmallVector<Iterator, 1> variables;
    /// Those of a `for`, and null for a `foreach`.
    ::mlir::Operation *initial = nullptr;
    ::mlir::Operation *condition = nullptr;
    ::mlir::Operation *step = nullptr;
  };

  std::optional<int64_t> evaluate(::mlir::Operation *expression);
  std::optional<Loop> analyze(ir::SVForLoopStatementOp loop);
  std::optional<Loop> analyze(ir::SVForeachLoopStatementOp loop);
  const Loop *getLoop(::mlir::Operation *op);
  ::mlir::Operation *getSymbol(::mlir::StringAttr name);
  bool iterate(llvm::ArrayRef<const Loop *> nest,
               llvm::function_ref<bool()> body);

  ::mlir::Operation *function;
  llvm::function_ref<bool(::mlir::Operation *)> mayWrite;
  llvm::DenseMap<::mlir::Operation *, std::unique_ptr<Loop>> loops;
  llvm::DenseMap<::mlir::StringAttr, ::mlir::Operation *> symbols;
  llvm::DenseMap<::mlir::StringAttr, int64_t> values;
  llvm::DenseMap<::mlir::Operation *, std::optional<int64_t>> constants;
  /// The value that `x += 1` assigns to, while its right side is evaluated.
  std::optional<int64_t> assigned;
  /// The iterations that are left, which limits the time for one function.
  unsigned remaining = 8192;
};

} // namespace talos::simlowering
#endif // TALOS_CONVERSION_TALOSTOSIMULATION_LOOPWINDOWS_H
