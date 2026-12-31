//===- TaskActivationAnalysis.h - What a subroutine may do ---*- C++ -*-===//

#ifndef TALOS_ANALYSIS_TASKACTIVATIONANALYSIS_H
#define TALOS_ANALYSIS_TASKACTIVATIONANALYSIS_H

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLFunctionalExtras.h"

#include <cstdint>

namespace mlir {
class Operation;
} // namespace mlir

namespace talos::sim {
class SimDPICallOp;
class SimFuncOp;
} // namespace talos::sim

namespace talos::analysis {

/// What running each subroutine of a symbol table (a design) may do to the
/// activation that called it, closed over the subroutines it calls. A
/// DataFlowSolver joins each subroutine's own facts with those of its callees:
/// through a task enable for the facts of a task activation, and through an
/// ordinary call, a dynamic dispatch or a DPI reentry for the status a callee
/// returns. A recursive task enable is conservatively suspending, so a task
/// that never suspends runs to completion in a finite chain of activations.
class TaskActivationAnalysis {
public:
  enum Fact : uint16_t {
    /// May suspend or leave its caller's activation (IEEE 1800-2023 13.3):
    /// a time control, a spawn, dynamic dispatch, process or named-block
    /// control, a DPI call that may reenter the design, a recursive or
    /// unresolved task enable, or an enable of such a task.
    Suspends = 1 << 0,
    /// Enables a task itself.
    EnablesTask = 1 << 1,
    /// Has to keep a task activation of its own when it is enabled: it may
    /// end its program (24.7); exits a named block outside it (9.6.2)
    /// through the caller's frame, itself or through a function it calls;
    /// formats %m without a frozen scope (21.2.1.5); is a class method, which
    /// has synchronous native bodies of its own; or enables such a task.
    KeepsActivation = 1 << 2,
    /// May end the simulation, whose rest its caller must not run (20.2,
    /// 20.10; $stop under the batch policy): requests termination itself,
    /// tests whether termination was requested, as after a call that may
    /// request it, or enables a task that does.
    LatchesTermination = 1 << 3,
    /// May kill the process that called it, or an ancestor of it (9.7),
    /// itself or through a function it calls or a status it checks.
    KillsCaller = 1 << 4,
    /// May control a process (9.6, 9.7, 24.7): call a process method such as
    /// kill() or suspend(), disable a block or task outside its own
    /// activation, disable fork or end its program with $exit, itself or
    /// through a subroutine it calls or enables or a status it checks.
    ControlsProcesses = 1 << 5,
    /// May exit a named block that encloses the call of it (9.6.2), itself or
    /// through a function it calls. The task that runs that call keeps an
    /// activation, whose frame the exit leaves.
    ExitsCaller = 1 << 6,
    /// May write anything that outlives the call, a static local or a
    /// referenced
    /// argument included: stores, scheduler, heap, random number, I/O or
    /// coverage effects, a DPI call that is not pure, or an effect or callee
    /// that is not known, itself or through a subroutine it calls.
    Writes = 1 << 7,
    /// May give another result in a later time step although nothing that it
    /// reads has changed: it uses the time, a past value (IEEE
    /// 1800-2023 16.9.3) or the status of a process (9.7), itself or through a
    /// subroutine it calls, for more than a display.
    FollowsTime = 1 << 8,
  };
  static constexpr uint16_t allFacts = UINT16_MAX;

  /// `dpiMayReenter` tells whether a DPI call may reenter the design (35.5.3)
  /// and so suspend the activation that makes it.
  TaskActivationAnalysis(
      mlir::Operation *symbolTable,
      llvm::function_ref<bool(sim::SimDPICallOp)> dpiMayReenter);

  /// The facts of `subroutine`; every fact for one with no body.
  uint16_t getFacts(mlir::Operation *subroutine) const;
  /// The facts of every class method body a dynamic dispatch may run (IEEE
  /// 1800-2023 8.20, 8.26); every fact without a symbol table.
  uint16_t getDispatchFacts() const { return dispatchFacts; }
  /// The facts of every exported subroutine a DPI call that may reenter the
  /// design may run (35.5.3); every fact without a symbol table.
  uint16_t getDPIReentryFacts() const { return reentryFacts; }
  bool has(mlir::Operation *subroutine, Fact fact) const {
    return getFacts(subroutine) & fact;
  }
  /// IEEE 1800-2023 13.3: `task` has no time control and runs to completion
  /// inside its caller's activation. Without `taskEnables` it also enables
  /// no task.
  bool isNonSuspending(sim::SimFuncOp task, bool taskEnables = true) const;

private:
  llvm::DenseMap<mlir::Operation *, uint16_t> facts;
  uint16_t dispatchFacts = allFacts, reentryFacts = allFacts;
};

/// Whether `operation` itself may write what outlives the activation. Calls
/// pass on what their callees do.
bool mayWriteState(mlir::Operation *operation);

/// IEEE 1800-2023 9.7, 24.7: whether `operation` kills a process, which may
/// be the one running it: a kill, or a $exit.
bool isProcessKill(mlir::Operation *operation);

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_TASKACTIVATIONANALYSIS_H
