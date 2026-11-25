//===- DPIDialect.td - SystemVerilog DPI-C boundary --------*- tablegen -*-===//

#ifndef TALOS_DIALECT_DPI_DPIDIALECT_TD
#define TALOS_DIALECT_DPI_DPIDIALECT_TD

include "mlir/IR/DialectBase.td"

def DPIDialect : Dialect {
  let name = "dpi";
  let cppNamespace = "::talos::dpi";
  let summary = "SystemVerilog DPI-C boundary metadata (IEEE 1800 35)";
  let description = [{
    `dpi` describes the C ABI of imported and exported subroutines: one
    `#dpi.abi` entry per logical value, exact C layouts for sized unpacked
    aggregates, concrete actual-shape bindings for open arrays, and identity
    metadata on DPI calls, simulation functions, and native thunks. The
    dialect defines attributes that annotate operations of other dialects.
  }];
  let useDefaultAttributePrinterParser = 1;
  let usePropertiesForAttributes = 0;
  let hasOperationAttrVerify = 1;
  let discardableAttrs = (ins
    // Roles of a code unit or function at the DPI boundary.
    "::mlir::UnitAttr":$import,
    "::mlir::UnitAttr":$export,
    // The capture-free function external C callers enter.
    "::mlir::UnitAttr":$export_bridge,
    // The SystemVerilog body behind an export bridge.
    "::mlir::UnitAttr":$export_body,
    "::mlir::UnitAttr":$task,
    "::mlir::UnitAttr":$pure,
    "::mlir::UnitAttr":$context,
    // Native word-frame entry for this verified import call.
    "::mlir::FlatSymbolRefAttr":$word_adapter,
    // Nonzero 32-bit identities stable across compilations of the design.
    "::mlir::IntegerAttr":$import_id,
    "::mlir::IntegerAttr":$export_id,
    "::mlir::StringAttr":$c_identifier,
    "::mlir::IntegerAttr":$scope_id,
    // Root simulation.scope.decl: lexical scope records follow physical IDs.
    "::mlir::ArrayAttr":$lexical_scopes,
    // `#dpi.abi` entries: logical inputs, then the result, then copy-outs.
    "::mlir::ArrayAttr":$abi_signature,
    // Per signature entry, a `#dpi.aggregate_abi` or a unit placeholder.
    "::mlir::ArrayAttr":$aggregate_layouts,
    "::mlir::IntegerAttr":$logical_inputs,
    // Logical output formals whose unused internal copy-in was removed.
    "::mlir::DenseI64ArrayAttr":$elided_inputs,
    "::mlir::IntegerAttr":$abi_hash,
    "::mlir::StringAttr":$export_bridge_symbol,
    "::mlir::StringAttr":$export_body_symbol,
    // Module: some scope exports a subroutine.
    "::mlir::UnitAttr":$has_exports,
    // Design: every export closure touches only its own locals and
    // arguments. Recorded with the compute graph's effect summaries, which
    // later rewrites may drop.
    "::mlir::BoolAttr":$transparent_exports
  );
}

#endif // TALOS_DIALECT_DPI_DPIDIALECT_TD
