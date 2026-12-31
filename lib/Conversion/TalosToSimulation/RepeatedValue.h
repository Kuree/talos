//===- RepeatedValue.h - Expressions that repeat their value ----*- C++ -*-===//
#ifndef TALOS_CONVERSION_TALOSTOSIMULATION_REPEATEDVALUE_H
#define TALOS_CONVERSION_TALOSTOSIMULATION_REPEATEDVALUE_H

#include "Detail.h"
#include "PrepareTopology.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"

namespace talos::simlowering {

/// Decides whether each evaluation of an expression gives the value of the last
/// one while nothing that its process waits for has changed. What it does not
/// know may give another value.
class RepeatedValue {
public:
  /// `waitsForCallees` says whether the process also waits for the variables
  /// that the called functions read.
  RepeatedValue(const llvm::StringMap<::mlir::Operation *> &symbols,
                const llvm::StringMap<DescriptorInfo> &descriptors,
                bool waitsForCallees)
      : symbols(symbols), descriptors(descriptors),
        waitsForCallees(waitsForCallees) {}

  bool holds(::mlir::Operation *root) {
    return finish(visit(root, /*function=*/{}));
  }

  /// Whether the called function gives the same value for the same arguments
  /// and has no other effect.
  bool holdsForArguments(ir::SVCallExpressionOp call) {
    return finish(allowsCall(call));
  }

  /// Whether the value of the call can depend on what an earlier call has left
  /// in a static variable of a function (13.4.2).
  bool readsEarlierState(ir::SVCallExpressionOp call) const;

private:
  bool finish(bool result);
  bool visit(::mlir::Operation *root, ir::SVSubroutineSymbolOp function);
  bool allows(::mlir::Operation *op, ir::SVSubroutineSymbolOp function);
  ::mlir::Operation *getDeclaration(::mlir::Operation *reference) const;
  bool isLocal(::mlir::Operation *reference,
               ir::SVSubroutineSymbolOp function) const;
  bool writesLocals(::mlir::Operation *target,
                    ir::SVSubroutineSymbolOp function) const;
  bool allowsReference(::mlir::Operation *reference,
                       ir::SVSubroutineSymbolOp function) const;
  bool allowsCall(ir::SVCallExpressionOp call);
  /// Whether a call of `function` may read what an earlier call has left in a
  /// static variable (13.4.2). It does not if the first use of each such
  /// variable is an assignment that every call executes.
  bool keepsState(ir::SVSubroutineSymbolOp function) const;
  static bool endsInReturn(ir::SVSubroutineSymbolOp function);
  /// Whether `use` is the target of a plain assignment to the whole variable
  /// that each call of the function executes.
  bool isAlwaysAssigned(::mlir::Operation *use, ::mlir::Operation *variable,
                        ir::SVSubroutineSymbolOp function) const;

  const llvm::StringMap<::mlir::Operation *> &symbols;
  const llvm::StringMap<DescriptorInfo> &descriptors;
  const bool waitsForCallees;
  llvm::DenseMap<::mlir::Operation *, bool> callees;
  // The functions that the current expression has added to `callees`.
  llvm::SmallVector<::mlir::Operation *> visited;
};

} // namespace talos::simlowering
#endif // TALOS_CONVERSION_TALOSTOSIMULATION_REPEATEDVALUE_H
