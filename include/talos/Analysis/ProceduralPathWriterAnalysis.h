//===- ProceduralPathWriterAnalysis.h - Specify path writers ----*- C++ -*-===//

#ifndef TALOS_ANALYSIS_PROCEDURALPATHWRITERANALYSIS_H
#define TALOS_ANALYSIS_PROCEDURALPATHWRITERANALYSIS_H

#include "llvm/ADT/DenseSet.h"

namespace mlir {
class Operation;
}
namespace talos::sim {
class SimDesignOp;
class SimFuncOp;
}

namespace talos::analysis {

/// Whether an activation can write a procedural specify path output, directly
/// or through a subroutine, observer or child process.
class ProceduralPathWriterAnalysis {
public:
  explicit ProceduralPathWriterAnalysis(sim::SimDesignOp design);
  bool mayWrite(sim::SimFuncOp function) const;

private:
  llvm::DenseSet<mlir::Operation *> nonWriters;
};

} // namespace talos::analysis
#endif
