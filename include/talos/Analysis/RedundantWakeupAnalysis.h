//===- RedundantWakeupAnalysis.h - Wakeups without effect -------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_REDUNDANTWAKEUPANALYSIS_H
#define TALOS_ANALYSIS_REDUNDANTWAKEUPANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/StorageAccessInventory.h"
#include "talos/Dialect/Simulation/SimulationOps.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringRef.h"
#include <memory>
#include <optional>

namespace talos::analysis {

/// The bits of signals whose value can make a difference to `function`. A
/// process often loads a whole vector and uses a few of its bits. `facts` are
/// those of the function. None if an operation other than a load or a net read
/// may read signals.
std::optional<Ranges> getDemandedReads(sim::SimFuncOp function,
                                       const HandleFacts &facts);

/// The bits that can change the result of a combinational process.
///
/// An always_comb or always_latch procedure waits for everything that its text
/// reads, also in code that never runs, and for the longest static prefix of a
/// select (IEEE 1800-2023 9.2.2.2.1, 11.5.3). A run after a change of other
/// bits computes the same values from the same inputs. This analysis proves for
/// one process that nothing can see whether such a run takes place:
///
///  - The process runs once at time zero and then again after each change. It
///    only reads and writes signals, and calls functions that only compute.
///  - Each bit that it uses before it has written the bit itself is one that
///    it waits for and never writes.
///  - Nobody else writes, forces or releases what it writes. A released
///    variable, for example, keeps its value until the next run (10.6.2).
///  - A bit that one run may write twice can change and change back (9.4.2).
///    Only processes for which the same proof holds may wait for such a bit.
///
/// Anything unknown is a reason to keep the wait. The facts hold for one
/// revision of the design.
class RedundantWakeupAnalysis {
public:
  /// `valuesObserved` tells that something outside of the design, such as a
  /// VPI callback, can see each change of a variable.
  RedundantWakeupAnalysis(sim::SimDesignOp design,
                          const HandleDataflowAnalysis &handles,
                          const StorageAccessInventory &inventory,
                          bool valuesObserved);
  ~RedundantWakeupAnalysis();

  /// Finds the inputs of `processes` that a run may read. Only then are the
  /// answers below available for them.
  void analyze(llvm::ArrayRef<sim::SimFuncOp> processes);

  /// The bits that the process has to wait for, or null if its wait must stay
  /// as it is. Roots are those of ActivationMemoryAnalysis::getRoot().
  const Ranges *getInputs(sim::SimFuncOp process) const;

  /// Why the wait of a process must stay as it is.
  llvm::StringRef getReason(sim::SimFuncOp process) const;

private:
  struct Process {
    /// Why this process itself has no proof; empty if it has one.
    llvm::StringRef failure;
    /// Whether some process that sees its intermediate values has no proof.
    bool exposed = false;
    Ranges inputs, repeated;
  };
  void prove(sim::SimFuncOp function, Process &process) const;
  bool ownsDriver(sim::SimFuncOp function, mlir::Value driver) const;

  sim::SimDesignOp design;
  const HandleDataflowAnalysis &handles;
  const StorageAccessInventory &inventory;
  bool valuesObserved;
  /// Why no process of the design has a proof.
  llvm::StringRef unsupported;
  llvm::DenseMap<uint64_t, sim::SimNetDeclOp> nets;
  /// Nets that share their value with another one (23.3.3.7, 28.8).
  llvm::DenseSet<uint64_t> connectedNets;
  llvm::DenseMap<mlir::Operation *, std::unique_ptr<Process>> processes;
};

} // namespace talos::analysis
#endif // TALOS_ANALYSIS_REDUNDANTWAKEUPANALYSIS_H
