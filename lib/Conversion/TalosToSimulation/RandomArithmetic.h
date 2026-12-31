//===- RandomArithmetic.h - Integral constraint value and unknown planes ===//

#ifndef TALOS_CONVERSION_RANDOMARITHMETIC_H
#define TALOS_CONVERSION_RANDOMARITHMETIC_H

#include "mlir/IR/Operation.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/SmallVector.h"
#include <functional>
#include <memory>
#include <optional>

namespace talos::simlowering {

enum class RandomArithmeticPlane : int32_t {
  Value,
  Unknown,
  FrozenUnknown,
  HighImpedance,
  FrozenHighImpedance,
};

/// The packed elements of a dynamic array, queue or associative array.
struct StateSequenceElement {
  unsigned width;
  bool isSigned;
};
std::optional<StateSequenceElement>
getStateSequenceElement(mlir::Operation *expression);

/// Compiler-only, two-state expression graphs for IEEE integral arithmetic. A
/// null unknown plane means every bit is known. Unknown value bits are
/// canonical zero, so a two-state cast can consume them without a target-side
/// solver.
struct RandomArithmeticPlanes {
  mlir::Operation *value;
  mlir::Operation *unknown;
  // A subset of unknown bits needed by symbol-counting system functions.
  // Arithmetic produces X; casts, shifts and concatenation may preserve Z.
  mlir::Operation *highImpedance = nullptr;
};

class RandomArithmetic {
public:
  using Width = std::function<mlir::FailureOr<unsigned>(mlir::Operation *)>;
  using Candidate = std::function<bool(mlir::Operation *)>;
  using Binding = std::function<mlir::FailureOr<std::optional<unsigned>>(
      mlir::Operation *)>;
  RandomArithmetic(mlir::MLIRContext *context, Width width, Candidate candidate,
                   Binding binding, bool frozenVariables);
  ~RandomArithmetic();

  bool needed(mlir::Operation *expression);
  /// The generated operations are shallow lowering templates. Their region
  /// contains formal operands; the actual graph edges are returned here and
  /// must be bound before calling ordinary semantic expression lowering.
  llvm::SmallVector<mlir::Operation *> operands(mlir::Operation *expression);
  bool isNode(mlir::Operation *expression) const;
  bool isShared(mlir::Operation *expression) const;
  /// Intern immutable expression graphs without rewalking shared subgraphs.
  /// Safe captures can reuse a value across copies of the same expression.
  mlir::Operation *canonical(mlir::Operation *expression);
  /// The same expression for each place in the source that reads the same
  /// state, which does not change during the solve.
  mlir::Operation *stateKey(mlir::Operation *expression);
  mlir::FailureOr<RandomArithmeticPlanes> get(mlir::Operation *expression);
  /// Typed scalar lookups and elementwise IEEE array comparisons. Null means
  /// the source needs no expansion. Shared operands keep their source identity.
  mlir::FailureOr<mlir::Operation *>
  realExpression(mlir::Operation *expression);
  /// Whether the chosen values of the random variables make `expression` free
  /// of errors: an operand that is x, such as a missing element, or the result
  /// of a division by zero. The operators pass an error on as in IEEE
  /// 1800-2023 18.5.12, where a random operand without an error that decides
  /// the result excuses it. Errors of the state are not part of this, since
  /// they fail the call before the solver runs. Null means always.
  mlir::FailureOr<mlir::Operation *> valid(mlir::Operation *expression);
  /// Whether the result has no x or z, with those of the state. Null means
  /// always.
  mlir::FailureOr<mlir::Operation *> resultKnown(mlir::Operation *expression);

private:
  struct Impl;
  std::unique_ptr<Impl> impl;
};

} // namespace talos::simlowering

#endif
