//===- UnitLoweringInputs.h - Parallel lowering inputs -----------*- C++
//-*-===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_UNITLOWERINGINPUTS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_UNITLOWERINGINPUTS_H

#include "ContainerElementDescriptor.h"
#include "SemanticTypeIndex.h"
#include "talos/Dialect/Simulation/SimulationOps.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/SymbolTable.h"

#include "llvm/ADT/ArrayRef.h"
#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/STLExtras.h"
#include "llvm/ADT/SmallVector.h"
#include "llvm/ADT/StringMap.h"
#include "llvm/ADT/StringSet.h"

#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>

namespace mlir {
class OpPassManager;
class Pass;
} // namespace mlir

namespace talos::simlowering {

mlir::ArrayAttr analyzeIsolatedWait(sim::SimFuncOp function);

/// Run the normal per-function cleanup before staging a completed body.
std::unique_ptr<mlir::Pass> createLowerUnitPass(mlir::OpPassManager cleanup);

/// Whether the driver executed UPF against this module. executeUPF leaves its
/// declarations at module scope until ElaborateUPF consumes them. Lowering
/// emits power-only proofs only then, so a design without UPF is unaffected.
inline bool hasPowerIntent(mlir::Operation *module) {
  return llvm::any_of(module->getRegion(0).front(), [](mlir::Operation &op) {
    return op.getName().getDialectNamespace() == "upf";
  });
}

/// The constraints of a randomize() call, or of the function that solves it for
/// several calls, contradict each other in every mode (IEEE 1800-2023 18.6.1),
/// provided that those of each function in `helpers` do.
struct UnsatisfiableRandomize {
  mlir::Location location;
  llvm::SmallVector<mlir::StringAttr, 2> helpers;
  /// The function that solves the call for others, or null for a call that
  /// gets a warning.
  mlir::StringAttr helper;
  /// False for a call that no proof was found for. One source line can stand
  /// for calls with different parameters or classes.
  bool proven = true;
};

/// Warns that a call of randomize() returns 0 in every mode.
void warnUnsatisfiableRandomize(mlir::Location location);

/// Detached operations for a single function. Appending before and prepending
/// after reproduce successive insertions at the same anchor. No allocation is
/// needed for units that do not outline.
struct UnitOutlines {
  std::unique_ptr<mlir::Block> before, after;
  /// What only the lowering of other functions decides.
  llvm::SmallVector<UnsatisfiableRandomize, 0> unsatisfiable;

  bool hasOperations() const { return before || after; }
  mlir::OpBuilder builder(mlir::MLIRContext *context, bool insertAfter = false);
  /// Puts the operations of `this` around `anchor`, which is an operation of
  /// `owner`, and hands the rest to `owner`.
  void publish(sim::SimFuncOp anchor, UnitOutlines *owner = nullptr);
};

/// Shared metadata captured before parallel function lowering. Workers use
/// these snapshots instead of reading sibling symbol names, signatures, and
/// callable flags while those operations are being rewritten.
class UnitLoweringInputs {
public:
  SemanticTypeIndex semanticTypes;
  bool powerIntent = false;
  bool hasImplicitEvent = false;
  // Side-effect-free subscripts for handles accessed by an assign or force
  // may be in a different function, lowered by another worker.
  mlir::Block indexExpressions;
  llvm::DenseMap<mlir::IntegerAttr, mlir::Operation *> receiverIndices;
  // Reservation by source call site. A copy of a fork may use a site
  // already lowered in its owner. The resulting rings live in the design.
  struct HistorySite {
    struct Ring {
      uint64_t id, depth, age;
      mlir::Type type;
    };
    std::mutex mutex;
    llvm::SmallVector<Ring, 1> rings;
  };
  llvm::DenseMap<mlir::IntegerAttr, std::unique_ptr<HistorySite>> histories;
  /// Whether the source names a member of an untagged union with members of
  /// both state domains. The storage of its 2-state bits can hold X and Z bits
  /// (IEEE 1800-2023 6.11.2, 7.3).
  bool unionsShareUnknownBits = false;
  /// The names of the ref arguments and modport ports that can refer to such
  /// 2-state bits.
  llvm::StringSet<> unknownBitReferences;
  bool waitsThroughArgument = false;
  llvm::DenseSet<uint64_t> implicitEventStorage;
  /// Whether the source calls a method named suspend, so that a process may be
  /// suspended (IEEE 1800-2023 9.7) while it waits.
  bool suspendsProcesses = false;
  /// Whether the source calls $monitoroff (21.2.3).
  bool turnsMonitorOff = false;
  struct Callable {
    mlir::FunctionType type;
    bool voidFunction;
    mlir::IntegerAttr dpiScope;
    unsigned ordinal;
    /// The parameters' attributes, such as the descriptor a capture binds.
    mlir::ArrayAttr argAttrs;
  };

  struct CodeUnit {
    uint64_t scopeID;
    llvm::StringRef hierarchy;
  };

  struct Scope {
    uint64_t id;
    bool root;
    mlir::IntegerAttr unit, precision;
  };

  struct Design {
    explicit Design(sim::SimDesignOp design);

    sim::DisplayPathResolver displayPaths;
    // Static once IDs for diagnostics, shared by copies of one constraint.
    llvm::DenseMap<mlir::Location, uint64_t> constraintSites;
    llvm::DenseMap<uint64_t, CodeUnit> codeUnits;
    llvm::DenseMap<mlir::StringAttr, Scope> scopes;
    llvm::DenseMap<uint64_t, mlir::Type> storageTypes;
    llvm::DenseMap<uint64_t, mlir::StringAttr> scopeHierarchies;
    llvm::DenseMap<mlir::StringAttr, uint64_t> storagesByHierarchy;
    llvm::DenseMap<mlir::StringAttr, uint64_t> staticFieldStorages;
    // A detached copy keeps typed declaration accessors (including constraint
    // template regions) usable without reading any sibling operation.
    mlir::Block declarations;
    llvm::SmallVector<mlir::Operation *> interfaceMembers;
    llvm::DenseSet<uint64_t> interfaceStorage;
    llvm::DenseMap<mlir::StringAttr, mlir::Operation *> symbols;
    llvm::SmallVector<sim::SimClassFieldDeclOp> fields;
    llvm::DenseMap<std::pair<mlir::StringAttr, uint64_t>,
                   sim::SimClassFieldDeclOp>
        classFieldsByOrdinal;
    llvm::DenseMap<mlir::StringAttr, Callable> callables;
    const Callable *getCallable(mlir::FlatSymbolRefAttr symbol) const;
    /// Storage descriptor IDs targeted by a procedural specify path.
    llvm::DenseSet<uint64_t> proceduralTimingPathStorages;
    bool unknownPathDestination = false;
    bool hasVariablePaths() const {
      return unknownPathDestination || !proceduralTimingPathStorages.empty();
    }
    /// Variable and static-property initializer helpers invoked directly by
    /// the root initializer (never delayed by procedural specify paths).
    llvm::DenseSet<mlir::StringAttr> rootInitializerCallees;

    // Fixed before dispatch. Only the worker at this ordinal writes its
    // slot. The design pass consumes the slots in original function order.
    llvm::SmallVector<sim::SimFuncOp> functions;
    struct Result {
      mlir::Region body;
      mlir::StringAttr visibility;
      UnitOutlines outlines;
    };
    llvm::SmallVector<std::unique_ptr<Result>> outputs;
#ifndef NDEBUG
    llvm::SmallVector<mlir::Operation *> originalOrder;
#endif
  };

  const Design &getDesign(sim::SimDesignOp design) const {
    return *designs.find(design)->second;
  }
  void mergeOutlines(sim::SimDesignOp design);
  void saveOutlines(sim::SimFuncOp function, UnitOutlines outlines);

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

  /// Used by the binding verifier before running the function pipeline.
  mlir::SymbolTableCollection &getSymbolTables() const { return lockedSymbols; }

private:
  llvm::DenseMap<mlir::Operation *, std::unique_ptr<Design>> designs;
  // Call signatures and coverage indexes are frozen once before workers run.
  // Other symbol tables belong to immutable semantic declarations; MLIR's
  // locked collection synchronizes their lazy construction, without rescanning
  // the mutable design block on every lookup.
  llvm::DenseMap<mlir::Type, std::unique_ptr<ContainerElementDescriptor>>
      memberElements;
  llvm::DenseMap<mlir::Type, AggregateMembers> aggregateMembers;
  mutable mlir::SymbolTableCollection symbols;
  mutable mlir::LockedSymbolTableCollection lockedSymbols;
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
