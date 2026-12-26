// RUN: talos-opt %s --split-input-file --verify-diagnostics

// Like clocking_output.current, the queries name the clocks the root
// initializer tracks from time zero.
func.func @no_descriptor(%clock: !simulation.ref<!simulation.logic<1>>) {
  // expected-error @+1 {{requires at least one tracked clock descriptor}}
  %pending = simulation.clocking_block_event.pending posedge %clock width 1
      descriptors [] : !simulation.ref<!simulation.logic<1>>
  return
}

// -----

func.func @negative_descriptor(%clock: !simulation.ref<!simulation.logic<1>>) {
  // expected-error @+1 {{clock descriptors must be non-negative}}
  %pending = simulation.clocking_block_event.pending negedge %clock width 1
      descriptors [-1] : !simulation.ref<!simulation.logic<1>>
  return
}

// -----

func.func @valid(%clock: !simulation.ref<!simulation.logic<1>>) -> i1 {
  %pending = simulation.clocking_block_event.pending posedge %clock width 1
      descriptors [3] : !simulation.ref<!simulation.logic<1>>
  return %pending : i1
}

// -----

func.func @occurred_no_descriptor(%clock: !simulation.ref<!simulation.logic<1>>) {
  // expected-error @+1 {{requires at least one tracked clock descriptor}}
  %occurred = simulation.clocking_block_event.occurred posedge %clock width 1
      descriptors [] : !simulation.ref<!simulation.logic<1>>
  return
}

// -----

func.func @occurred_valid(%clock: !simulation.ref<!simulation.logic<1>>) -> i1 {
  %occurred = simulation.clocking_block_event.occurred posedge %clock width 1
      descriptors [3] : !simulation.ref<!simulation.logic<1>>
  return %occurred : i1
}
