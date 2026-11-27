// RUN: talos-opt %s --split-input-file --verify-diagnostics

// A query must name the storage it may read, so the root initializer can
// track each one from time zero.
func.func @no_descriptor(%clock: !simulation.ref<!simulation.logic<1>>) {
  // expected-error @+1 {{requires at least one tracked clock descriptor}}
  %current = simulation.clocking_output.current posedge %clock width 1
      descriptors [] : !simulation.ref<!simulation.logic<1>>
  return
}

// -----

func.func @negative_descriptor(%clock: !simulation.ref<!simulation.logic<1>>) {
  // expected-error @+1 {{clock descriptors must be non-negative}}
  %current = simulation.clocking_output.current posedge %clock width 1
      descriptors [2, -1] : !simulation.ref<!simulation.logic<1>>
  return
}

// -----

// One descriptor per instance a virtual interface can select.
func.func @candidates(%clock: !simulation.ref<!simulation.logic<1>>) -> i1 {
  %current = simulation.clocking_output.current posedge %clock width 1
      descriptors [2, 4] : !simulation.ref<!simulation.logic<1>>
  return %current : i1
}
