//===- EvaluationStorageAnalysis.h - What an evaluation owns ----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_EVALUATIONSTORAGEANALYSIS_H
#define TALOS_ANALYSIS_EVALUATIONSTORAGEANALYSIS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/Value.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <memory>
#include <optional>

namespace talos::analysis {

/// The variable, allocation, property or argument of a function that
/// `reference` refers to, as a whole or in part.
mlir::Value getReferenceRoot(mlir::Value reference);

/// The calls, variables and object handles of a whole design. It is built when
/// the first question needs it and serves all evaluations of the design.
class DesignOrigins {
public:
  explicit DesignOrigins(sim::SimDesignOp design);
  ~DesignOrigins();

private:
  friend class EvaluationStorageAnalysis;
  struct Index;
  Index &getIndex();
  sim::SimDesignOp design;
  std::unique_ptr<Index> index;
};

/// What belongs to one evaluation of a function: the subroutines that it can
/// call, its own variables, and the class objects that it makes itself.
///
/// The answers follow a value back to all places that it can come from: through
/// branches, arguments, results, local variables, arrays, and properties of
/// objects. The order of statements does not count, except where a value has no
/// variable. A place that is not known counts as one of the design.
class EvaluationStorageAnalysis {
public:
  EvaluationStorageAnalysis(sim::SimFuncOp root, DesignOrigins &design);

  /// Each function that the evaluation can run, with the calls that lead to it.
  /// The evaluated function comes first. The first call of any other one is in
  /// a function before it.
  using Callers =
      llvm::MapVector<mlir::Operation *, llvm::SmallVector<mlir::Operation *>>;
  const Callers &getCallers() const { return callers; }

  /// Whether `operation` is a call that can run a subroutine without a body.
  bool callsUnknown(mlir::Operation *operation) const {
    auto found = targets.find(operation);
    return found != targets.end() && found->second.incomplete;
  }

  /// The operand of `call` that the callee gets as argument `index`.
  static mlir::Value getActual(mlir::Operation *call, unsigned index);

  /// Whether `reference` refers only to a variable of the evaluation or to a
  /// property of an object that it made, at every call.
  bool isPrivate(mlir::Value reference);

  /// Whether every object that `handle` can name is made by this evaluation.
  bool isPrivateObject(mlir::Value handle);

private:
  friend class DesignOrigins;
  struct Targets {
    llvm::SmallVector<sim::SimFuncOp, 2> functions;
    bool incomplete = false;
  };
  struct Walk;

  Targets resolve(mlir::Operation *call, bool narrow);
  void findCallees(bool narrow);
  /// The classes of the objects that `handle` can hold, or nothing if they are
  /// not known.
  std::optional<llvm::SmallVector<sim::SimClassDeclOp>>
  getClasses(mlir::Value handle);

  sim::SimFuncOp root;
  DesignOrigins &design;
  Callers callers;
  llvm::DenseMap<mlir::Operation *, Targets> targets;
  llvm::DenseMap<mlir::Value, bool> knownPrivate;
  /// The property references and the operations that put values into arrays, in
  /// the functions of the evaluation.
  struct Accesses;
  std::shared_ptr<Accesses> accesses;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_EVALUATIONSTORAGEANALYSIS_H
