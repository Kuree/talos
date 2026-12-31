// RUN: talos-opt %s --split-input-file --verify-diagnostics

func.func private @missing_part() attributes {
  // expected-error @+1 {{a variable read needs one part more than keys}}
  reads = [#simulation.variable_read<parts = [0, 64], keys = [1]>]}

// -----

func.func private @empty_part() attributes {
  // expected-error @+1 {{a variable read needs an offset and a width}}
  reads = [#simulation.variable_read<parts = [1, 0]>]}

// -----

// expected-error @+1 {{needs a variable, event or sampled value}}
func.func private @bad() attributes {simulation.inferred_wait = ["x"]}
