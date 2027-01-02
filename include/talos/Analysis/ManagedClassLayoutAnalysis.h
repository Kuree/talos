//===- ManagedClassLayoutAnalysis.h - Shared managed class layout -*- C++
//-*-===//

#ifndef TALOS_ANALYSIS_MANAGEDCLASSLAYOUTANALYSIS_H
#define TALOS_ANALYSIS_MANAGEDCLASSLAYOUTANALYSIS_H

#include "talos/Analysis/SimulationStorageAnalysis.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/BuiltinOps.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/StringMap.h"

#include <cstdint>
#include <optional>

namespace llvm {
class DataLayout;
} // namespace llvm

namespace talos::analysis {

/// Target-dependent managed class layouts shared by native and bytecode
/// lowering. The analysis is read-only; consumers may materialize its field
/// offsets as IR attributes when required by later conversion patterns.
struct ManagedClassLayoutAnalysis {
  struct Field {
    sim::SimClassFieldDeclOp declaration;
    uint64_t offset;
    SimulationStorageProperties storage;
  };

  struct Class {
    sim::SimClassDeclOp declaration;
    uint64_t size;
    uint32_t alignment;
    std::optional<uint64_t> weakReferentOffset;
    mlir::SmallVector<Field> fields;
    std::optional<uint64_t> builtinBaseOffset;
  };

  static mlir::FailureOr<ManagedClassLayoutAnalysis>
  compute(sim::SimDesignOp design, const llvm::DataLayout &dataLayout);

  const Class *lookup(llvm::StringRef name) const;
  const Class *lookup(uint64_t id) const;

  /// Source-declared instance fields of `layout` in the exact base-to-derived
  /// order used by object bit-stream serialization. Static and compiler-owned
  /// fields are absent because only marked physical instance fields enter the
  /// result.
  mlir::FailureOr<mlir::SmallVector<const Field *>>
  getBitstreamFields(const Class &layout) const;

  // Deterministic dependency order: each base precedes its derived classes.
  mlir::SmallVector<Class> classes;

private:
  llvm::StringMap<unsigned> indices;
  llvm::DenseMap<uint64_t, unsigned> idIndices;
};

} // namespace talos::analysis

#endif // TALOS_ANALYSIS_MANAGEDCLASSLAYOUTANALYSIS_H
