//===- DPIEffectAnalysis.h - Design state reachable from DPI calls -*- C++
//-*-===//

#ifndef TALOS_ANALYSIS_DPIEFFECTANALYSIS_H
#define TALOS_ANALYSIS_DPIEFFECTANALYSIS_H

#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include <cstdint>

namespace mlir {
class ArrayAttr;
class ModuleOp;
class Operation;
}

namespace talos::runtime {
enum class ExecutionFlags : uint32_t;
}

namespace talos::sim {
class SimDesignOp;
class SimDPICallOp;
class SimFuncOp;
} // namespace talos::sim

namespace talos::analysis {

/// A VPI user task or a DPI import. Pass contextOnly when the hazard requires
/// access beyond the import's C arguments and results.
bool mayRunForeignDesignCode(mlir::Operation *operation,
                             bool contextOnly = false);

/// Classifies DPI imports that can affect design state beyond their operands.
/// Non-context imports are local to their value arguments. With VPI off, a
/// context import is transparent only when every export closure touches locals
/// and arguments and has no suspension, process control, scheduler, heap, RNG,
/// or coverage effects. Output and foreign-private effects are allowed.
///
/// `record` freezes the compute graph's export-transparency result on the
/// design so later rewrites can discard summaries without changing the answer.
/// Before those summaries exist, pure computations on plain value operands
/// and results establish the same contract without a memory inventory.
class DPIEffectAnalysis {
public:
  explicit DPIEffectAnalysis(sim::SimDesignOp design);

  /// Whether no foreign caller can enter this executable's exports.
  static bool exportsAreUnreachable(mlir::ModuleOp module,
                                    runtime::ExecutionFlags flags);

  /// The exported instances a context import can enter through C.
  static llvm::SmallVector<sim::SimFuncOp, 0>
  getReachableExports(sim::SimDesignOp design);

  /// Design writes in the reachable export summaries. A null array denotes
  /// a write whose target cannot be bounded.
  static mlir::ArrayAttr
  getExportWrites(sim::SimDesignOp design,
                  llvm::ArrayRef<sim::SimFuncOp> reachableExports);

  /// Like transparency, but allows reads of design storage and nets, and
  /// writes to variables of subroutines that no process waits for.
  /// Such an export needs no writer of its own for VPI subscriptions.
  static bool exportsAreReadOnly(sim::SimDesignOp design);

  /// Collects the storage and net descriptors written by reachable exports
  /// whose changes cannot be published to VPI value-change callbacks. Returns
  /// false if any reachable export has unbounded writes, suspends, calls
  /// foreign code or class methods, or mutates non-local heap state.
  static bool
  getExportUnwatchableWrites(sim::SimDesignOp design,
                             llvm::DenseSet<uint64_t> &storageIds,
                             llvm::DenseSet<uint64_t> &netIds);

  /// Record export transparency on `design`, and the variables of
  /// subroutines that a process waits for, from its current summaries.
  static void record(sim::SimDesignOp design);

  /// Whether `operation` may access or control design state through foreign
  /// code.
  bool mayAccessDesign(mlir::Operation *operation) const;
  /// Whether `call` may do so through an export, ignoring VPI.
  bool mayReachDesignThroughExports(sim::SimDPICallOp call) const;
  /// Whether some foreign call of the design may access design state.
  bool anyCallMayAccessDesign() const { return opaqueCalls; }
  /// Whether every export closure is transparent in the sense above.
  bool exportsAreTransparent() const { return transparentExports; }

private:
  bool transparentExports = false;
  bool transparentContext = false;
  bool opaqueCalls = false;
};

} // namespace talos::analysis

#endif
