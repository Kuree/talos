//===- PrepareObjectWrites.h - Writes of external objects -------*- C++ -*-===//
//
// The resolution function of a user-defined nettype has no side effects (IEEE
// 1800-2023 6.6.7), but it may change an object that it creates. ObjectWrites
// follows class handles through variables, arguments and results to find the
// functions that may change another object.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREOBJECTWRITES_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREOBJECTWRITES_H

#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

namespace talos::simlowering {

/// Records every place where a handle can come from, and answers which units
/// write objects that come from outside (a variable of the design, a static
/// property, or an argument that brings one in). When a handle's origin cannot
/// be told, as through an instance property or local array element, the write
/// is accepted.
class ObjectWrites {
public:
  /// The object for which a callee without a call expression runs.
  enum class Receiver : uint8_t { New, Own, Unknown };

  /// Whether `symbol` is a class handle. A formal can also be the variable that
  /// stands for a formal declared in the body.
  static bool isHandle(mlir::Operation *symbol);

  /// Records a unit, and all of its assignments to handles, writes and calls
  /// with the functions below. A callee that is no unit is not known.
  void addUnit(mlir::Operation *unit) { units[unit]; }
  /// Records an automatic handle, whose assignments all follow.
  void addVariable(mlir::Operation *variable) { sources[variable]; }
  /// Records the declaration statement where an automatic variable runs.
  void addDeclaration(mlir::Operation *variable, mlir::Operation *declaration) {
    declarations[variable] = declaration;
  }
  /// Records that `destination` names `symbol` as the target of a write.
  void addWrittenHandle(mlir::Operation *symbol, mlir::Operation *destination);
  void addSource(mlir::Operation *symbol, mlir::Operation *expression,
                 mlir::Operation *site = nullptr) {
    sources[symbol].push_back({expression, kExpression, site});
  }
  /// Records that the assignments to a formal of the callee of `call` reach
  /// `symbol`. Formal i has the position i + 1.
  void addSource(mlir::Operation *symbol, ir::SVCallExpressionOp call,
                 unsigned position, mlir::Operation *site = nullptr) {
    sources[symbol].push_back({call, position, site});
  }
  void addUnknownSource(mlir::Operation *symbol) { unknown.insert(symbol); }
  /// Records a value that `function` can return, an expression or a variable.
  void addResult(mlir::Operation *function, mlir::Operation *value) {
    results[function].push_back(value);
  }

  void addCall(mlir::Operation *caller, mlir::Operation *target,
               ir::SVCallExpressionOp call) {
    callees[call].push_back(target);
    units[caller].calls.push_back({target, call});
  }
  void addCall(mlir::Operation *caller, mlir::Operation *target,
               Receiver receiver) {
    units[caller].calls.push_back({target, {}, receiver});
  }
  bool hasCall(mlir::Operation *caller, mlir::Operation *target) const;
  /// Records that a call of `overridden` can run `method`.
  void addOverride(mlir::Operation *method, mlir::Operation *overridden) {
    units[overridden].overrides.push_back(method);
  }
  /// Records a write of a property of the object that `handle` names, or of the
  /// own object of `unit` if it is null.
  void addWrite(mlir::Operation *unit, mlir::Operation *handle) {
    units[unit].writes.push_back(handle);
  }

  /// The units that can write an external object, themselves or through what
  /// they call.
  llvm::DenseSet<mlir::Operation *>
  findExternalWriters(const llvm::StringMap<mlir::Operation *> &symbols) const;

private:
  friend class HandleDataflow;
  /// An expression, or what the callee of a call leaves in the formal at a
  /// position. Position zero is the result. `site` is the statement or
  /// expression where the assignment executes.
  struct Source {
    mlir::Operation *op;
    unsigned position = kExpression;
    mlir::Operation *site = nullptr;
  };
  struct Call {
    mlir::Operation *target;
    ir::SVCallExpressionOp call;
    Receiver receiver = Receiver::Unknown;
  };
  struct Unit {
    mlir::SmallVector<Call, 2> calls;
    mlir::SmallVector<mlir::Operation *, 1> writes, overrides;
  };
  static constexpr unsigned kExpression = ~0u;

  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<Source, 1>> sources;
  llvm::DenseMap<mlir::Operation *, mlir::Operation *> declarations;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<mlir::Operation *, 1>>
      results;
  llvm::DenseSet<mlir::Operation *> unknown;
  llvm::DenseMap<mlir::Operation *, mlir::SmallVector<mlir::Operation *, 1>>
      callees;
  llvm::MapVector<mlir::Operation *, Unit> units;
};

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREOBJECTWRITES_H
