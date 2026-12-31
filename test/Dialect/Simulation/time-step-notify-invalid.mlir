// RUN: talos-opt %s --split-input-file --verify-diagnostics

func.func @not_a_bit(%step: !simulation.ref<i8>) {
  // expected-error @+1 {{requires a reference to one two-state bit}}
  simulation.time_step.notify %step : !simulation.ref<i8>
  return
}

// -----

func.func @not_the_root(%step: !simulation.ref<i1>) {
  // expected-error @+1 {{belongs in the root initializer}}
  simulation.time_step.notify %step : !simulation.ref<i1>
  return
}
