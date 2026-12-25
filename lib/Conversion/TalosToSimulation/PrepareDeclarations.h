//===- PrepareDeclarations.h - Executable declaration planning -*- C++ -*-===//
//
// Private declaration materialization interface for the semantic preparation
// pass.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREDECLARATIONS_H
#define TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREDECLARATIONS_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "talos/Dialect/Talos/TalosOps.h"

#include "mlir/IR/Builders.h"
#include "mlir/IR/BuiltinOps.h"
#include "mlir/Support/LLVM.h"

#include "llvm/ADT/DenseMap.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/StringMap.h"

namespace talos::simlowering {

struct PreparedClassDeclarations {
  mlir::SmallVector<ir::SVClassTypeOp> sources;
  llvm::DenseMap<mlir::Operation *, sim::SimClassDeclOp> declarations;
  llvm::DenseMap<mlir::Operation *, mlir::StringAttr> symbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr> fieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::Type> covergroupFieldStorageTypes;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      randcKeyFieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      randcPositionFieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      randcDomainFieldSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr> methodSymbols;
  llvm::DenseMap<mlir::Operation *, mlir::FlatSymbolRefAttr>
      implicitConstructorSymbols;
  llvm::DenseMap<mlir::Operation *, uint64_t> virtualMethodSlots;
  llvm::DenseMap<mlir::Operation *, uint64_t> virtualMethodSignatures;
  llvm::DenseMap<mlir::Operation *, uint64_t> interfaceMethodOrdinals;
  llvm::StringMap<ir::SVClassTypeOp> semanticClasses;
};

struct PreparedScopeDeclarations {
  llvm::DenseMap<mlir::Operation *, uint64_t> ids;
  llvm::DenseMap<mlir::Operation *, uint64_t> dpiIds;
  llvm::DenseMap<mlir::Operation *, uint64_t> initializationRandomIds;
  mlir::SmallVector<sim::SimScopeDeclOp> declarations;

  uint64_t lookup(mlir::Operation *operation) const;
  uint64_t lookupDPIScope(mlir::Operation *operation) const;
  uint64_t lookupInitializationRandomScope(mlir::Operation *operation) const;
};

/// The innermost class that encloses `member`, or null.
ir::SVClassTypeOp getOwningClass(mlir::Operation *member);

/// Return the executable method behind either a direct method or prototype.
ir::SVSubroutineSymbolOp getClassMethod(mlir::Operation *member);

/// The constructor that `classType` itself declares (a direct method or a
/// prototype), or null.
ir::SVSubroutineSymbolOp constructorSourceFor(ir::SVClassTypeOp classType);

/// IEEE 1800-2023 8.17: make each constructor whose argument list uses
/// `default` forward the expanded arguments through an explicit super.new,
/// including the implicit constructor of `extends Base(default)`.
mlir::LogicalResult normalizeDefaultedConstructors(mlir::ModuleOp module);

/// Leaves the default of an argument only where it is evaluated (IEEE 1800-2023
/// 13.5.3): in the calls that omit the argument, which have a copy of it, and
/// not in the declaration of the subroutine, whose code doesn't evaluate it.
/// The call of a base constructor that the source leaves out gets its place, as
/// if `extends` had the arguments (8.7, 8.17).
mlir::LogicalResult normalizeArgumentDefaults(mlir::ModuleOp module);

/// IEEE 1800-2023 15.2: semaphore and mailbox are built-in classes that can
/// be base classes. Their objects are runtime handles rather than class
/// objects, so rewrite each class derived from one to hold its built-in base
/// object in a private `$base` property: super.new creates it (an implicit
/// super.new() is the property initializer). Builtin base conversions retain
/// the outer identity; the runtime resolves the payload for builtin methods.
mlir::LogicalResult rewriteBuiltinBaseClasses(mlir::ModuleOp module);

/// Materialize each inherited embedded covergroup's effective semantic plan.
mlir::LogicalResult
materializeInheritedCovergroupPlans(ir::SVRootSymbolOp semanticRoot,
                                    mlir::OpBuilder &builder);

/// Initialize each implicit static type_option struct from LRM defaults and
/// its effective constant definitions before any simulation process starts.
mlir::LogicalResult materializeCovergroupTypeOptionInitializers(
    ir::SVRootSymbolOp semanticRoot, mlir::OpBuilder &builder,
    const llvm::DenseSet<mlir::Type> &unusedEmbeddedCovergroupTypes);

/// Materialize deterministic covergroup declarations into `design`.
mlir::LogicalResult
materializeCovergroupDeclarations(ir::SVRootSymbolOp semanticRoot,
                                  mlir::OpBuilder &builder);

/// Materialize the complete executable class inventory into `design`.
mlir::FailureOr<PreparedClassDeclarations> materializeClassDeclarations(
    mlir::ModuleOp module, sim::SimDesignOp design,
    ir::SVRootSymbolOp semanticRoot, mlir::OpBuilder &builder,
    const llvm::StringMap<mlir::Operation *> &semanticSymbols);

/// Materialize hierarchical scopes and their DPI time-scale metadata.
mlir::FailureOr<PreparedScopeDeclarations> materializeScopeDeclarations(
    ir::SVRootSymbolOp semanticRoot, mlir::ArrayRef<mlir::Operation *> units,
    uint64_t designPrecisionFemtoseconds, mlir::OpBuilder &builder,
    const llvm::StringMap<mlir::Operation *> &semanticSymbols);

} // namespace talos::simlowering

#endif // TALOS_LIB_CONVERSION_TALOSTOSIMULATION_PREPAREDECLARATIONS_H
