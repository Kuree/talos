//===- SourcePurityAnalysis.h - Pure source expressions ---------*- C++ -*-===//
//
// Decides whether a `talos.sv` expression or function has no side effects,
// keeps no static local state between calls, and reads only allowed external
// declarations (IEEE 1800-2023 10.6.2, 13.4.2, 16.5.1, 16.9.3).
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_ANALYSIS_SOURCEPURITYANALYSIS_H
#define TALOS_ANALYSIS_SOURCEPURITYANALYSIS_H

#include "mlir/IR/Operation.h"
#include "mlir/IR/SymbolTable.h"
#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include <functional>

namespace talos::analysis {

/// Checks whether a `talos.sv` expression or function has no side effects,
/// keeps no static local state, and depends only on its inputs and external
/// reads approved by the caller.
class SourcePurityAnalysis {
public:
  using SymbolLookup = std::function<mlir::Operation *(mlir::SymbolRefAttr)>;

  /// Predicate invoked for each non-local, non-constant reference.
  /// `reference` is the referencing expression, `declaration` is the resolved
  /// declaration (non-null), and `inCallee` is true when the reference occurs
  /// inside a called subroutine rather than directly in the root expression.
  using ExternalReadPredicate =
      llvm::function_ref<bool(mlir::Operation *reference,
                              mlir::Operation *declaration, bool inCallee)>;

  /// Summary of a user-defined function: whether it has no side effects and
  /// keeps no static state, and the non-local, non-constant declarations that
  /// it transitively reads.
  struct FunctionSummary {
    bool readOnly = false;
    llvm::SmallVector<mlir::Operation *, 4> externalReads;
  };

  explicit SourcePurityAnalysis(SymbolLookup lookup)
      : lookup(std::move(lookup)) {}

  /// Whether a SystemVerilog system function has no side effects and depends
  /// only on its arguments.
  static bool isPureSystemFunction(llvm::StringRef name);

  /// Whether a built-in method call has no side effects and depends only on
  /// its receiver and arguments.
  static bool isPureBuiltinMethod(ir::SVCallExpressionOp call);

  /// Summarizes `function` (memoized across queries on this instance).
  const FunctionSummary &analyzeFunction(ir::SVSubroutineSymbolOp function);

  /// Whether `call` invokes a function with no side effects and no retained
  /// static state, and every external read of the callee is accepted by
  /// `allowExternalRead` (if provided). Does not inspect the call's argument
  /// expressions.
  bool isPureCall(ir::SVCallExpressionOp call,
                  ExternalReadPredicate allowExternalRead = {});

  /// Whether `call` invokes a read-only user function (no side effects, no
  /// retained static state), appending the external non-constant declarations
  /// it transitively reads into `externalReads`.
  bool getCallExternalReads(
      ir::SVCallExpressionOp call,
      llvm::SmallVectorImpl<mlir::Operation *> &externalReads);

  /// Whether `root` (including all expressions and functions it calls) has no
  /// side effects, keeps no static state, and makes only external reads
  /// accepted by `allowExternalRead`.
  bool isPureExpression(mlir::Operation *root,
                        ExternalReadPredicate allowExternalRead);

private:
  struct DirectSummary {
    bool locallyReadOnly = false;
    llvm::SmallVector<std::pair<mlir::Operation *, mlir::Operation *>, 4>
        externalReads;
    llvm::SmallVector<ir::SVSubroutineSymbolOp, 4> callees;
  };

  const DirectSummary &analyzeDirect(ir::SVSubroutineSymbolOp function);
  mlir::Operation *resolveSymbol(mlir::SymbolRefAttr symbol) const;
  bool isLocal(mlir::Operation *reference,
               ir::SVSubroutineSymbolOp function) const;
  bool writesOnlyLocals(mlir::Operation *target,
                        ir::SVSubroutineSymbolOp function) const;
  bool keepsState(ir::SVSubroutineSymbolOp function) const;
  bool isAlwaysAssigned(mlir::Operation *use, mlir::Operation *variable,
                        ir::SVSubroutineSymbolOp function) const;
  bool allowsOp(mlir::Operation *op, ir::SVSubroutineSymbolOp function,
                llvm::SmallVectorImpl<std::pair<mlir::Operation *,
                                                mlir::Operation *>> *reads,
                llvm::SmallVectorImpl<ir::SVSubroutineSymbolOp> *callees) const;

  SymbolLookup lookup;
  llvm::DenseMap<mlir::Operation *, DirectSummary> directSummaries;
  llvm::DenseMap<mlir::Operation *, FunctionSummary> summaries;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_SOURCEPURITYANALYSIS_H
