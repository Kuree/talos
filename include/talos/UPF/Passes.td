//===- Passes.td - Talos UPF power-intent passes -----------*- tablegen -*-===//

#ifndef TALOS_UPF_PASSES_TD
#define TALOS_UPF_PASSES_TD

include "mlir/Pass/PassBase.td"

def ResolveUPFDomainExtentsPass
    : Pass<"resolve-upf-domains", "mlir::ModuleOp"> {
  let summary = "Resolve IEEE 1801 domain selections into exclusive instance extents";
  let description = [{
    Validates composite power domains and resolves explicit domain element
    inclusions, exclusions, and hard-macro selections into exclusive instance
    ownership extents (IEEE 1801-2018 5.9).
  }];
  let dependentDialects = ["talos::upf::UPFDialect"];
}

def NormalizeUPFSupplyEquivalencesPass
    : Pass<"normalize-upf-equivalences", "mlir::ModuleOp"> {
  let summary = "Validate supply relations and canonicalize declared electrical rails";
  let description = [{
    Checks supply equivalence relations, merges declared electrical rails into
    canonical supply roots, rewrites supply references, and normalizes voltage
    variation and correlation annotations (IEEE 1801-2018 6.45).
  }];
  let dependentDialects = ["talos::upf::UPFDialect"];
}

def PrepareUPFSnapshotPublicationsPass
    : Pass<"prepare-upf-snapshot-publications", "mlir::ModuleOp"> {
  let summary = "Preserve synchronous publications for IEEE 1801 event-time snapshots";
  let description = [{
    Inserts event-time snapshot flush boundaries around synchronous writes that
    power-aware retention and event-time snapshot policies observe
    (IEEE 1801-2018 6.50).
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "talos::upf::UPFDialect"
  ];
}

def ElaborateUPFPass : Pass<"elaborate-upf", "mlir::ModuleOp"> {
  let summary = "Elaborate IEEE 1801 power intent onto simulation IR";
  let description = [{
    Lowers resolved power domains, supply networks, isolation, level shifting,
    retention, and corruption semantics into executable simulation operations
    and removes UPF declarations (IEEE 1801-2018).
  }];
  let dependentDialects = [
    "talos::sim::TalosSimulationDialect",
    "mlir::arith::ArithDialect",
    "mlir::cf::ControlFlowDialect"
  ];
  let options = [
    Option<"preserveVPIStorage", "preserve-vpi-storage", "bool", "true",
           "Retain storage observable through VPI inventory">
  ];
}

#endif // TALOS_UPF_PASSES_TD
