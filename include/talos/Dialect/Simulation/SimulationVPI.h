//===- SimulationVPI.h - Simulation VPI classification --------*- C++ -*-===//
//
// Public helpers for mapping simulation dialect declarations and semantic
// types to their IEEE VPI object kinds.
//
//===----------------------------------------------------------------------===//

#ifndef TALOS_DIALECT_SIMULATION_SIMULATIONVPI_H
#define TALOS_DIALECT_SIMULATION_SIMULATIONVPI_H

#include "talos/Dialect/Simulation/SimulationOps.h"
#include "mlir/Support/LogicalResult.h"
#include "llvm/ADT/DenseSet.h"
#include "llvm/ADT/SmallVector.h"
#include <cstdint>
#include <optional>

namespace mlir {
class BlockArgument;
class Operation;
class SymbolTableCollection;
} // namespace mlir

namespace talos::sim {

enum class EntryKind : uint32_t;
class SimCodeUnitDeclOp;
class SimDesignOp;
class SimFuncOp;
class SimScopeDeclOp;
class SimVPIObjectAnchorOp;
class VPITypeSemanticsAttr;
class VPIObjectRefAttr;

/// Prove a shared declaration belongs to the exact instance definition.
mlir::LogicalResult
verifyVPIDefinitionMemberRef(mlir::Operation *use, SimDesignOp design,
                             VPIObjectRefAttr reference,
                             mlir::SymbolTableCollection &symbols);

mlir::LogicalResult verifyVPIExpressionInventory(SimDesignOp design);

/// Original builtin source types with no independently named declaration.
bool isVPIOriginalBuiltinTypeDefault(VPITypeSemanticsAttr type);

bool isVPIVisibleCodeUnit(SimCodeUnitDeclOp codeUnit);
/// The source callable kind may differ from its executable ABI entry kind:
/// imported tasks run through synchronous function thunks.
std::optional<EntryKind> vpiCallableSourceKind(SimCodeUnitDeclOp codeUnit);
uint32_t vpiKindForCodeUnit(SimCodeUnitDeclOp codeUnit);
uint32_t vpiKindForScope(SimScopeDeclOp scope);
uint32_t vpiKindForStorage(VPITypeSemanticsAttr type);

/// The element that a variable select with `indices` indices takes from an
/// array variable of type `array`, or null when there is none. One index
/// selects from any sequential array, and several from a fixed array of arrays
/// (IEEE 1800-2023 37.17, 37.19).
VPITypeSemanticsAttr getVPIVarSelectElement(VPITypeSemanticsAttr array,
                                            size_t indices);
/// An assertion local anchor describes a declaration with per-attempt values.
bool isVPIAssertionLocal(SimVPIObjectAnchorOp anchor);
/// Object anchors, class members, extends clauses and class parameter
/// assignments share one VPI source inventory ID space. Returns the ID of an
/// operation in that space.
std::optional<uint64_t> vpiSourceInventoryID(mlir::Operation *op);
/// The first source inventory ID after every entry of the design.
uint64_t nextVPISourceInventoryID(SimDesignOp design);
uint32_t vpiKindForClassMember(VPITypeSemanticsAttr type);
uint32_t vpiKindForNet(VPITypeSemanticsAttr type);
std::optional<uint32_t> vpiKindForTypespec(VPITypeSemanticsAttr type);
/// Whether an explicit iterator can reference a declaration at several
/// source positions. Every position still has its own ordinal.
bool vpiIteratorHasSharedDeclarationSlots(uint32_t sourceKind,
                                          uint32_t selector,
                                          uint32_t targetKind);
/// The number of elements of a declared range, or none if it is no range.
std::optional<uint64_t> getVPIRangeWidth(mlir::DenseI64ArrayAttr range);
/// The number of bits of a packed type, or none if it is not packed.
std::optional<uint64_t> getVPIPackedWidth(VPITypeSemanticsAttr type);
/// Whether a ref port of one type may name a variable of the other: equal
/// types, but for the typedef spelling layers retained only for VPI traversal,
/// or packed types that are equivalent (IEEE 1800-2023 6.22.2, 23.3.3.2).
bool areEquivalentVPIRefTypes(VPITypeSemanticsAttr left,
                              VPITypeSemanticsAttr right);
/// Remove typedef spelling layers recursively while preserving semantic type
/// identity. Canonical class types use this key; declarations retain aliases.
VPITypeSemanticsAttr stripVPITypedefAliases(VPITypeSemanticsAttr type);

/// A VPI-writable primitive or timing check whose code reads its active
/// delays from --vpi=full delay cells (IEEE 1800-2023 38.32): 2-state i64
/// words of the design's state that the anchor's `vpi_delay_cells` names.
struct VPIDelayCellOwner {
  /// TALOS_RT_VPI_DELAY_CELL_PRIMITIVE or _TIMING_CHECK.
  uint32_t kind = 0;
  /// The key vpi_put_delays resolves for the object: a primitive's actor
  /// code unit, or a timing check's static object ID
  /// (reflection::vpiTimingCheckObjectID).
  uint64_t identity = 0;
  /// The compile-time active delays in design-precision ticks, one per cell.
  llvm::SmallVector<int64_t, 3> delays;
};

/// The delay-cell owner a writable anchor describes, or nullopt when VPI
/// cannot rewrite the anchor's delays.
std::optional<VPIDelayCellOwner>
getVPIDelayCellOwner(SimVPIObjectAnchorOp anchor);

/// The design's delay-cell table: the storage ID of each cell, owner by owner
/// in anchor order, and owner records {kind, identity, first cell, cell
/// count} sorted by kind and identity. talos_rt_v1_vpi_bind_delay_cells takes
/// the records with each cell resolved to its state bit offset. Fails, with
/// a diagnostic, when an anchor's cells do not match its writable delays.
struct VPIDelayCellTable {
  llvm::SmallVector<uint64_t> cells;
  llvm::SmallVector<uint64_t> owners;
};
mlir::FailureOr<VPIDelayCellTable> buildVPIDelayCellTable(SimDesignOp design);

/// The storage IDs of the design's delay cells.
llvm::DenseSet<uint64_t> collectVPIDelayCellStorages(SimDesignOp design);

/// The entry arguments through which a code unit reading delay cells
/// (`vpi_delay_cells`) captures them, in cell order: none for a unit without
/// cells, and failure when a cell is not a captured storage.
mlir::FailureOr<llvm::SmallVector<mlir::BlockArgument, 3>>
getVPIDelayCellArguments(SimFuncOp function);
mlir::FailureOr<llvm::SmallVector<mlir::BlockArgument, 3>>
getDelayCellArguments(SimFuncOp function, mlir::DenseI64ArrayAttr cells);

/// The VPI-writable gates without a delay specification, which have no
/// delay cells (`vpi_delay_site_drivers`): one site per output driver, in
/// anchor order, with the driver's descriptor ID, the gate actor's code unit
/// and the inertial site component the output takes. A site's index is its
/// position: the bytecode stores of its drives carry it, and the generated
/// site table keeps this order. Also each drive marked with a site
/// (`vpi_delay_site`) and each function with such drives, once per site, in
/// walk order. Fails, with a diagnostic, when a marked drive does not resolve
/// to a site driver or a site driver has no marked drive.
struct VPIGateSiteTable {
  struct Site {
    uint64_t driver;
    uint64_t codeUnit;
    uint32_t component;
  };
  llvm::SmallVector<Site> sites;
  llvm::DenseMap<mlir::Operation *, uint32_t> siteOfDrive;
  llvm::SmallVector<std::pair<uint32_t, SimFuncOp>> drives;
};
mlir::FailureOr<VPIGateSiteTable> buildVPIGateSiteTable(SimDesignOp design);

/// Check the delay table, that each cell is its own design-lifetime i64
/// storage starting at its owner's compiled delay, and that each code unit
/// reading cells is the actor or coordinator of the object that owns them.
mlir::LogicalResult verifyVPIDelayCells(SimDesignOp design);

} // namespace talos::sim

#endif // TALOS_DIALECT_SIMULATION_SIMULATIONVPI_H
