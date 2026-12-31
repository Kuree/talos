//===- SimulationVerifiers.h - Shared verifier helpers ---------*- C++ -*-===//
//
// Helpers shared by the simulation dialect's verifier translation units.
// These are implementation details of TalosSimulationIR and are not part of
// the dialect's public interface.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_LIB_DIALECT_SIMULATION_SIMULATIONVERIFIERS_H
#define TALOS_LIB_DIALECT_SIMULATION_SIMULATIONVERIFIERS_H

#include "talos/Dialect/Simulation/SimulationOps.h"

#include <cstdint>
#include <limits>
#include <optional>

namespace talos::sim {

/// Verify declaration-owned interface dispatch contracts across the design.
mlir::LogicalResult verifyVPIInterfaceDispatch(SimDesignOp design);

/// Verifies that a postponed-region function reads state without writing it.
/// `makesElements` admits the stores that make an element for a reference to
/// it: they go to private copies where talos-sim-private-argument-copies can.
mlir::LogicalResult verifyPostponedReadOnly(SimFuncOp root,
                                            bool makesElements = true);

/// Whether every incoming reference is a local allocation.
bool isLocalAllocation(mlir::Value reference);

/// Collect every whole declaration root through CFG argument forwarding.
/// Reject projected views, local allocations, opaque formals and rootless
/// cycles. Declaration lifetimes are checked by the design's bulk verifier.
bool collectWholeStorageRoots(
    mlir::Value reference, llvm::SmallVectorImpl<SimContextStorageOp> &roots);
/// Whole context storage/net handles through CFG forwarding, for persistent
/// snapshot captures. Declaration lifetime is checked by the design verifier.
bool collectSnapshotRoots(mlir::Value reference,
                          llvm::SmallVectorImpl<mlir::Operation *> &roots);
std::optional<bool> integralStorageDomain(mlir::Type root);
bool hasSnapshotMask(SimFuncOp function);

/// Verifies an optional typed source-call identity on an executable call.
mlir::LogicalResult verifyVPICallSite(mlir::Operation *operation,
                                      mlir::SymbolTableCollection &symbols,
                                      bool isTask);

/// True when \p allocation lies on a cycle and no store resets it before its
/// first use, so its initial value must be stored on every reentry (LRM 6.21).
bool needsReentryReset(SimRefAllocOp allocation);

/// True when \p type is a four-state logic type or an aggregate containing one.
bool containsFourStateLeaf(mlir::Type type);

/// True when \p type is one of the normalized value types an executable
/// simulation op may produce.
bool isNormalizedValueType(mlir::Type type);

/// Returns the capture kind recorded on an argument's attribute dictionary.
std::optional<CaptureKind> getCaptureKind(mlir::DictionaryAttr attrs);

/// Returns the 32-bit index attribute used to name aggregate subelements.
mlir::IntegerAttr getSubelementIndexAttr(mlir::MLIRContext *context,
                                         unsigned index);

/// Verifies that \p continuationOperands match the arguments of the block a
/// suspension or task-call op resumes into.
mlir::LogicalResult verifyContinuation(mlir::Operation *op,
                                       mlir::ValueRange continuationOperands,
                                       mlir::Block *continuation);

mlir::LogicalResult verifyNonnegative(mlir::Operation *op,
                                      mlir::IntegerAttr attr,
                                      mlir::StringRef name);
mlir::LogicalResult verifyPositive(mlir::Operation *op, mlir::IntegerAttr attr,
                                   mlir::StringRef name);
mlir::LogicalResult verifyNormalizedIndex(mlir::Operation *op, mlir::Type type);
mlir::LogicalResult verifyMatchingStateDomain(mlir::Operation *op,
                                              mlir::Type input,
                                              mlir::Type result);
mlir::LogicalResult verifyAssocKey(mlir::Operation *op, AssocArrayType array,
                                   mlir::Type key);
mlir::LogicalResult verifyAssocLookupKey(mlir::Operation *op,
                                         AssocArrayType array, mlir::Type key);
mlir::LogicalResult
verifyElementType(llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
                  mlir::Type elementType);

/// Verifies that immutable source-semantic VPI inventory normalizes to the
/// executable declaration type that carries it.
mlir::LogicalResult
verifyVPITypeSemantics(llvm::function_ref<mlir::InFlightDiagnostic()> emitError,
                       mlir::Type executableType,
                       VPITypeSemanticsAttr semantics);

/// The interface dispatch slot: the slot of every virtual method of an
/// interface class, and of no other virtual method; the largest slot of the
/// 32-bit dispatch ABI.
static constexpr uint64_t interfaceDispatchSlot =
    std::numeric_limits<uint32_t>::max();

/// The VPI object kind of `scope`: its declared kind; else an interface for an
/// interface instance, 0 for the root scope and a module for any other scope.
uint32_t effectiveScopeVPIKind(SimScopeDeclOp scope);

/// The VPI properties `operation` carries (its "vpi_properties" attribute), if
/// any.
VPIPropertySetAttr reflectionProperties(mlir::Operation *operation);

/// True when `operation`'s VPI properties give the net type (vpiNetType,
/// IEEE 1800-2023 Annex K) `expected`.
bool hasNetSubtype(mlir::Operation *operation, int64_t expected);

/// The declaration `reference` names from `from` when it can own lexical VPI
/// declarations: a VPI object anchor, a class parameter assignment, or a class
/// specialization or builtin class typespec; else null.
mlir::Operation *
lookupVPILexicalOwner(mlir::Operation *from, mlir::FlatSymbolRefAttr reference,
                      mlir::SymbolTableCollection &symbolTable);

} // namespace talos::sim

#endif // TALOS_LIB_DIALECT_SIMULATION_SIMULATIONVERIFIERS_H
