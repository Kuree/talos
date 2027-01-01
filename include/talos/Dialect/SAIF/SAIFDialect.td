//===- SAIFDialect.td - IEEE 1801 Annex I data ------------*- tablegen -*-===//

#ifndef TALOS_DIALECT_SAIF_SAIFDIALECT_TD
#define TALOS_DIALECT_SAIF_SAIFDIALECT_TD

include "mlir/IR/DialectBase.td"

def SAIFDialect : Dialect {
  let name = "saif";
  let cppNamespace = "::talos::saif";
  let summary = "IEEE 1801-2018 Annex I switching activity interchange";
  let description = [{
    Ordered interchange data for backward SAIF switching activity, library
    forward directives, and RTL forward mappings (IEEE 1801-2018 Annex I).
    `talos-translate --import-saif` parses SAIF text into these operations, and
    the file verifier checks record placement, headers, defaults, and
    constraints.

    `talos-sim-prepare-saif` resolves forward directives and binds observed
    signals before optimization so native and bytecode execution record
    committed residence times (`T0`/`T1`/`TX`/`TZ`), toggles (`TC`), opposing
    drivers (`TB`), rejected pulses (`IG`/`IK`), and estimated glitch counts
    (`TG`). Aggregate member names are flattened with the last nonnegative
    index kept as the SAIF index; ambiguous flattened names are rejected with an
    error.
  }];
  let useDefaultAttributePrinterParser = 1;
  let hasOperationAttrVerify = 1;
  let discardableAttrs = (ins
    "::mlir::StringAttr":$output,
    "::mlir::ArrayAttr":$bindings,
    "::mlir::ArrayAttr":$cells
  );
}

#endif // TALOS_DIALECT_SAIF_SAIFDIALECT_TD
