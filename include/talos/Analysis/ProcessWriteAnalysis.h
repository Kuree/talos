//===- ProcessWriteAnalysis.h - Which process writes what -------*- C++ -*-===//

#ifndef TALOS_ANALYSIS_PROCESSWRITEANALYSIS_H
#define TALOS_ANALYSIS_PROCESSWRITEANALYSIS_H

#include "talos/Analysis/HandleDataflowAnalysis.h"
#include "talos/Analysis/OverlapIndex.h"
#include "talos/Analysis/RangeSet.h"
#include "talos/Analysis/ReferenceWriteAnalysis.h"
#include "talos/Analysis/StorageWriteAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/SymbolTable.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"

#include <memory>

namespace talos::analysis {

/// Tells the updates that one process of a design makes to a variable from
/// those of everything else.
///
/// A process makes the updates of its own body, of the subroutines that it
/// calls and of the processes that it forks (IEEE 1800-2023 9.3.2, 13.3, 13.4).
/// Code that several processes can run, or whose callers are not known, may run
/// in each process, so its updates count both as own and as others.
///
/// The analysis follows each reference to a variable to all of its uses, so
/// one design with class methods or foreign code still has answers for the
/// variables that do not get there. It leaves out what a VPI application
/// writes.
class ProcessWriteAnalysis {
public:
  /// `handles` belongs to `design`, which must not change afterwards.
  ProcessWriteAnalysis(sim::SimDesignOp design,
                       const HandleDataflowAnalysis &handles);
  ~ProcessWriteAnalysis();

  /// The process that runs all calls of `function`, or null if there can be
  /// several or an unknown one. The root initializer counts as a process.
  sim::SimFuncOp getProcess(sim::SimFuncOp function) const;

  /// The bits of a variable that may change once `process` has started.
  struct Updates {
    /// By `process` itself, or by code that it may run.
    Ranges own;
    /// By anything else. An own operation that is not an assignment, such as a
    /// force or a clocking drive, counts here too, as its effect can go on
    /// without the process.
    Ranges others;
  };
  /// The updates that can reach a bit of [low, low + width).
  Updates getUpdates(uint64_t descriptor, uint64_t low, uint64_t width,
                     sim::SimFuncOp process);

  /// Whether `process` may itself drive or force a net.
  bool mayDriveNet(sim::SimFuncOp process);

private:
  /// Whether code that runs in `process`, or in no one process if it is null,
  /// drives or forces a net.
  bool drivesNet(mlir::Operation *process);

  struct Write {
    mlir::Operation *op;
    sim::SimFuncOp process;
  };
  const OverlapIndex<Write> &getWrites(uint64_t descriptor);
  const HandleFacts &getFacts(sim::SimFuncOp function);
  /// Whether the write is over before `process` runs for the first time.
  bool precedes(const Write &write, sim::SimFuncOp process);

  const HandleDataflowAnalysis &handles;
  mlir::SymbolTable symbols;
  ReferenceWriteAnalysis references;
  sim::SimFuncOp root;
  /// Whether a process can run before the root initializer has ended.
  bool rootWaits = false;
  /// Whether some reference may name any variable.
  bool unknownReference = false;
  llvm::DenseMap<mlir::Operation *, mlir::Operation *> processes;
  /// The functions that run in each process, and under null those that run in
  /// no one process.
  llvm::DenseMap<mlir::Operation *, llvm::SmallVector<sim::SimFuncOp, 1>>
      bodies;
  /// The only spawn of each process that the root initializer starts.
  llvm::DenseMap<mlir::Operation *, sim::SimSpawnOp> spawns;
  llvm::DenseMap<uint64_t, llvm::SmallVector<mlir::Value>> variables;
  /// Variables that are written without a reference to them.
  llvm::DenseSet<uint64_t> opaque;
  llvm::DenseMap<uint64_t, OverlapIndex<Write>> writes;
  llvm::DenseMap<mlir::Operation *, HandleFacts> facts;
  llvm::DenseMap<mlir::Operation *, std::unique_ptr<NoBarrierAnalysis>>
      firstRuns;
  llvm::DenseMap<mlir::Operation *, bool> drivesNets;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_PROCESSWRITEANALYSIS_H
