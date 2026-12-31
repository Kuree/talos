//===- SourcePurityAnalysis.h - Repeatable source expressions ---*- C++ -*-===//
#ifndef TALOS_ANALYSIS_SOURCEPURITYANALYSIS_H
#define TALOS_ANALYSIS_SOURCEPURITYANALYSIS_H

#include "talos/Dialect/Talos/TalosOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"
#include <functional>

namespace talos::analysis {

/// Summarize effects before simulation functions exist. A caller may reuse a
/// value only if it accounts for every variable the expression depends on.
class SourcePurityAnalysis {
public:
  using SymbolLookup = std::function<mlir::Operation *(mlir::SymbolRefAttr)>;
  using StaticObserver = std::function<bool(mlir::Operation *)>;
  /// Use the same selection layout and loop bounds as output arguments.
  using RetainedQuery = bool (*)(mlir::Operation *,
                                 llvm::ArrayRef<mlir::Operation *>,
                                 mlir::Operation *);
  using CaseProof = std::function<bool(ir::SVCaseStatementOp)>;
  using ExternalReadPredicate =
      llvm::function_ref<bool(mlir::Operation *reference,
                              mlir::Operation *declaration, bool inCallee)>;

  struct Read {
    mlir::Operation *reference;
    mlir::Operation *declaration;
  };
  struct FunctionSummary {
    bool readOnly = false;
    /// Keep the uses so a caller can sample just the elements they select.
    llvm::SmallVector<Read, 4> externalReads;
    /// If not readOnly, the first read of an object or handle outside of the
    /// function.
    mlir::Operation *objectRead = nullptr;
  };

  explicit SourcePurityAnalysis(SymbolLookup lookup, RetainedQuery retained,
                                CaseProof safeCase = {},
                                StaticObserver observer = {})
      : lookup(std::move(lookup)), retained(retained),
        safeCase(std::move(safeCase)), observer(std::move(observer)) {}

  /// Whether a system function computes its result from the values of its
  /// arguments and does nothing else.
  static bool isPureSystemFunction(llvm::StringRef name);
  /// Built-in string and array methods that write their receiver.
  static bool mutatesReceiver(llvm::StringRef name);
  const FunctionSummary &analyzeFunction(ir::SVSubroutineSymbolOp function,
                                         bool valueOnly = false);
  /// Returns null if the call can have effects other than reading its inputs.
  /// Sets `objectRead` if a read of an object or handle is the reason.
  const FunctionSummary *getCallee(ir::SVCallExpressionOp call,
                                   mlir::Operation **objectRead = nullptr);
  bool isPureExpression(mlir::Operation *root,
                        ExternalReadPredicate allowExternalRead = {});
  /// Whether `root` computes a fixed value from constant operands and its
  /// arguments without reading any design variable or any retained static
  /// local, argument, or return value across calls or recursion (IEEE
  /// 1800-2023 11.2.1, 13.4.1, 13.4.2). Observable output and external
  /// inspection of a callee's static variables do not disqualify it.
  bool isConstantIndexExpression(mlir::Operation *root);

private:
  struct DirectSummary : FunctionSummary {
    llvm::SmallVector<ir::SVSubroutineSymbolOp, 4> callees;
  };
  DirectSummary inspect(mlir::Operation *root,
                        ir::SVSubroutineSymbolOp function,
                        bool valueOnly = false);
  bool keepsState(ir::SVSubroutineSymbolOp function,
                  bool checkExternalObservation = true);
  mlir::Operation *resolve(mlir::SymbolRefAttr ref) const {
    return ref ? lookup(ref) : nullptr;
  }

  SymbolLookup lookup;
  RetainedQuery retained;
  CaseProof safeCase;
  StaticObserver observer;
  bool indexedStaticUses = false;
  llvm::DenseSet<mlir::Operation *> observed;
  llvm::DenseMap<mlir::Operation *, DirectSummary> directSummaries;
  llvm::DenseMap<mlir::Operation *, FunctionSummary> summaries;
  llvm::DenseMap<mlir::Operation *, DirectSummary> valueDirectSummaries;
  llvm::DenseMap<mlir::Operation *, FunctionSummary> valueSummaries;
};

} // namespace talos::analysis
#endif // TALOS_ANALYSIS_SOURCEPURITYANALYSIS_H
