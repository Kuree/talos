//===- UnitLoweringInputs.h - Parallel lowering inputs -----------*- C++
//-*-===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_UNITLOWERINGINPUTS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_UNITLOWERINGINPUTS_H

#include "ContainerElementDescriptor.h"
#include "SemanticTypeIndex.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"

#include <cstdint>
#include <memory>
#include <optional>

namespace talos::simlowering {

/// Whether the driver executed UPF against this module. executeUPF leaves its
/// declarations at module scope until ElaborateUPF consumes them. Lowering
/// emits power-only proofs only then, so a design without UPF is unaffected.
inline bool hasPowerIntent(mlir::Operation *module) {
  return llvm::any_of(module->getRegion(0).front(), [](mlir::Operation &op) {
    return op.getName().getDialectNamespace() == "upf";
  });
}

/// Shared metadata captured before parallel function lowering. Workers use
/// these snapshots instead of reading sibling symbol names, signatures, and
/// callable flags while those operations are being rewritten.
class UnitLoweringInputs {
public:
  SemanticTypeIndex semanticTypes;
  bool powerIntent = false;
  struct Callable {
    mlir::FunctionType type;
    bool voidFunction;
  };

  struct VPIStatement {
    uint64_t lexicalCodeUnitID;
    bool isScope;
  };
  const VPIStatement *getVPIStatement(sim::SimDesignOp design,
                                      uint64_t id) const;

  struct AggregateMember {
    uint64_t bitOffset;
    const ContainerElementDescriptor *element;
  };
  struct AggregateMembers {
    ContainerElementDescriptor owner;
    llvm::SmallVector<AggregateMember> members;
  };
  const AggregateMembers *getAggregateMembers(mlir::Type type) const;

  explicit UnitLoweringInputs(mlir::Operation *module);

  const Callable *getCallable(sim::SimFuncOp function) const;
  /// Semantic handle paths describe elaborated types and may omit instance
  /// wrappers in the symbol tree. Resolve the complete type identity directly.
  mlir::Operation *getCovergroup(mlir::Type handle) const;
  /// A leaf-name fallback is valid only when that name is unambiguous.
  mlir::Operation *getCovergroup(llvm::StringRef symbolName) const;
  /// Direct children in deterministic semantic declaration order.
  llvm::ArrayRef<mlir::Operation *>
  getDerivedCovergroups(mlir::Type baseHandle) const;
  std::optional<uint64_t>
  getCoverageInstanceID(sim::SimDesignOp design,
                        llvm::StringRef hierarchy) const;

  mlir::Operation *lookupNearestSymbolFrom(mlir::Operation *from,
                                           mlir::SymbolRefAttr symbol) const {
    return lockedSymbols.lookupNearestSymbolFrom(from, symbol);
  }

  template <typename T>
  T lookupNearestSymbolFrom(mlir::Operation *from,
                            mlir::SymbolRefAttr symbol) const {
    return lockedSymbols.lookupNearestSymbolFrom<T>(from, symbol);
  }

  /// The same frozen tables, for helpers that take a collection. Function
  /// workers may share them: every design table was built before they ran.
  /// Symbols a worker creates while lowering are not in them.
  mlir::SymbolTableCollection &getSymbolTables() const { return lockedSymbols; }

private:
  // Call signatures and coverage indexes are frozen once before workers run.
  // Other symbol tables belong to immutable semantic declarations; MLIR's
  // locked collection synchronizes their lazy construction, without rescanning
  // the mutable design block on every lookup.
  llvm::DenseMap<mlir::Type, std::unique_ptr<ContainerElementDescriptor>>
      memberElements;
  llvm::DenseMap<mlir::Type, AggregateMembers> aggregateMembers;
  mutable mlir::SymbolTableCollection symbols;
  mutable mlir::LockedSymbolTableCollection lockedSymbols;
  llvm::DenseMap<mlir::Operation *, Callable> callables;
  llvm::DenseMap<mlir::Operation *, llvm::DenseMap<uint64_t, VPIStatement>>
      vpiStatements;
  llvm::DenseMap<mlir::Type, mlir::Operation *> covergroups;
  llvm::StringMap<mlir::Operation *> covergroupsByName;
  llvm::DenseMap<mlir::Type, llvm::SmallVector<mlir::Operation *>>
      derivedCovergroups;
  llvm::DenseMap<mlir::Operation *, llvm::StringMap<uint64_t>>
      coverageInstances;
};

} // namespace talos::simlowering

#endif
