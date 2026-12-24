//===- PropertyAutomaton.h - Deterministic automaton of an SVA property ---===//
//
// The bounded concurrent monitor handles the common property shapes directly.
// A property nesting implications, negations, aborts or recursive instances
// compiles instead to a deterministic automaton over its Boolean atoms. Each
// live attempt is one count in the state it has reached, so attempts in the same
// state advance together, and one tick steps every state once.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PROPERTYAUTOMATON_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PROPERTYAUTOMATON_H

#include "mlir/IR/Operation.h"
#include "mlir/Support/LLVM.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>

namespace talos::simlowering {

// The bounded monitor packs live ages into an i64 and reserves one bit for
// advancing and resolving the last age.
inline constexpr int64_t kMaxBoundedMonitorCycles = 63;

struct PropertyAutomaton {
  /// Outcomes of a step, as a leaf target; a nonnegative target is a state.
  static constexpr int kPass = -1;
  static constexpr int kVacuousPass = -2;
  static constexpr int kFail = -3;

  /// One decision on an atom's sampled truth, or with a negative `atom` a leaf
  /// whose `whenFalse` is the target. Shared between states.
  struct Node {
    int atom;
    int whenFalse;
    int whenTrue;
  };
  struct State {
    int root;
    /// Asynchronous transition over the sample for one simulation time step.
    /// A negative root means there is no active asynchronous condition.
    int abortRoot;
    /// The outcome of an attempt still in this state when the run ends.
    int atEnd;
  };

  llvm::SmallVector<mlir::Operation *> atoms;
  /// Whether an atom is true when its expression is known to be false.
  llvm::SmallVector<bool> negatedAtoms;
  llvm::SmallVector<int> asyncAtoms;
  llvm::SmallVector<Node> nodes;
  /// State 0 is the property about to be evaluated, where an attempt starts.
  llvm::SmallVector<State> states;
};

/// Whether `property` contains an intersection of sequences whose lengths can
/// never agree. A property over it can hold or fail before the bounded monitor,
/// which waits for every operand, would tell (IEEE 1800-2023 F.5.3.2).
bool hasImpossibleSequence(mlir::Operation *property);

/// What an automaton tells of vacuous results (IEEE 1800-2023 16.14.8).
enum class PropertyVacuity {
  /// A vacuous pass is a pass.
  Ignore,
  /// The same, but the operators keep the form that tells vacuity. That can
  /// take fewer states or more.
  KeepOperators,
  /// A vacuous pass is an outcome of its own.
  Classify,
};

/// Compile `property`. Sequences used directly as properties are strong when
/// `strongSequences`, per IEEE 1800-2023 16.12.2. `sameClock` tells whether a
/// nested clocking event is the clock of the assertion.
/// On failure, `tooLarge` tells whether only the size of `property` is in the
/// way.
mlir::FailureOr<PropertyAutomaton> compilePropertyAutomaton(
    mlir::Operation *property, bool strongSequences, PropertyVacuity vacuity,
    llvm::function_ref<bool(mlir::Operation *)> sameClock, bool &tooLarge);

} // namespace talos::simlowering

#endif
