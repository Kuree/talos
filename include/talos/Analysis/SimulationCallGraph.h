//===- SimulationCallGraph.h - Simulation call-graph analysis ---*- C++ -*-===//

#ifndef TALOS_ANALYSIS_SIMULATIONCALLGRAPH_H
#define TALOS_ANALYSIS_SIMULATIONCALLGRAPH_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/Operation.h"
#include "mlir/Pass/AnalysisManager.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/STLFunctionalExtras.h"
#include "llvm/ADT/SmallVector.h"

#include <cstdint>
#include <optional>
#include <utility>

namespace talos::analysis {

class ClassDispatchAnalysis;

/// Edge categories tracked by `SimulationCallGraph`.
enum CallEdgeKind : unsigned {
  CallEdgeDirect = 1u << 0,      // simulation.call
  CallEdgeClassDirect = 1u << 1, // simulation.class.direct_call
  CallEdgeTask = 1u << 2,        // simulation.task.call
  CallEdgeSpawn = 1u << 3,       // simulation.spawn
  CallEdgeVirtual = 1u << 4,     // simulation.class.virtual_call
  CallEdgeVirtualTask = 1u
      << 5,              // simulation.class.virtual_task_call / native sync
  CallEdgeDPI = 1u << 6, // context simulation.dpi.call -> DPI exports
  CallEdgeAllCalls = CallEdgeDirect | CallEdgeClassDirect | CallEdgeTask |
      CallEdgeVirtual | CallEdgeVirtualTask | CallEdgeDPI,
};

/// Targets resolved for one call site.
struct ResolvedCallTargets {
  mlir::SmallVector<sim::SimFuncOp, 2> callees;
  bool unresolved = false;
};

/// Whether `function` is a DPI export entry point foreign code can invoke
/// (IEEE 1800-2023 35.5.3).
bool isDPIExportEntry(sim::SimFuncOp function, bool includeBridge = true);

/// Resolve the concrete defined `simulation.func` targets of a virtual call or
/// virtual task call against `dispatch`.
ResolvedCallTargets resolveVirtualDispatchTargets(
    mlir::Value receiver, uint64_t slot, uint64_t signatureId, bool isTask,
    ClassDispatchAnalysis *dispatch,
    llvm::function_ref<sim::SimFuncOp(mlir::Operation *,
                                      mlir::FlatSymbolRefAttr)>
        lookupFunction,
    bool skipNullReceiver = false, bool checkMethodSignature = false,
    bool trackIncomplete = false);

/// Read-only simulation call graph over `simulation.func` operations under a
/// module or design, supporting direct calls, task calls, spawns, virtual
/// dispatch, and context DPI export reentry.
class SimulationCallGraph {
public:
  struct CallSite {
    mlir::Operation *operation = nullptr;
    CallEdgeKind kind = CallEdgeDirect;
    mlir::SmallVector<unsigned, 2> callees;
    bool unresolved = false;
  };

  explicit SimulationCallGraph(mlir::Operation *root);
  SimulationCallGraph(sim::SimDesignOp design, mlir::AnalysisManager &am);

  bool isInvalidated(const mlir::AnalysisManager::PreservedAnalyses &pa) const;

  mlir::ArrayRef<sim::SimFuncOp> getFunctions() const { return functions; }
  std::optional<unsigned> getFunctionIndex(mlir::Operation *function) const;
  mlir::ArrayRef<unsigned> getForeignEntries() const { return foreignEntries; }
  mlir::ArrayRef<CallSite> getCallSites(unsigned functionIndex) const {
    return callSites[functionIndex];
  }
  mlir::ArrayRef<unsigned> getSignatureFamily(sim::SimDesignOp design,
                                              uint64_t signatureId) const;

  /// Call operations invoking `callee` through edges matching `edgeMask`.
  mlir::SmallVector<mlir::Operation *>
  getCallers(mlir::Operation *callee,
             unsigned edgeMask = CallEdgeAllCalls) const;

  /// All call operations reaching `seeds` backwards along `edgeMask` edges.
  mlir::SmallVector<mlir::Operation *> getCallerClosure(
      mlir::ArrayRef<mlir::Operation *> seeds,
      unsigned edgeMask = CallEdgeAllCalls,
      llvm::DenseSet<mlir::Operation *> *visitedFunctions = nullptr) const;

  /// Strongly connected components (in reverse topological order) over
  /// function indices using only edges matching `edgeMask`.
  mlir::SmallVector<mlir::SmallVector<unsigned>>
  computeSCCs(unsigned edgeMask = CallEdgeAllCalls) const;

  /// Whether `caller` and `callee` belong to the same SCC under `edgeMask`.
  bool inSameSCC(mlir::Operation *caller, mlir::Operation *callee,
                 unsigned edgeMask = CallEdgeAllCalls) const;

  /// Whether `function` lies on a call cycle under `edgeMask`.
  bool isRecursive(mlir::Operation *function,
                   unsigned edgeMask = CallEdgeAllCalls) const;

private:
  void build(mlir::Operation *root, ClassDispatchAnalysis *designDispatch);

  mlir::SmallVector<sim::SimFuncOp, 0> functions;
  llvm::DenseMap<mlir::Operation *, unsigned> functionIndices;
  mlir::SmallVector<unsigned> foreignEntries;
  mlir::SmallVector<mlir::SmallVector<CallSite>> callSites;
  llvm::DenseMap<std::pair<mlir::Operation *, uint64_t>,
                 mlir::SmallVector<unsigned>>
      signatureFamilies;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_SIMULATIONCALLGRAPH_H
