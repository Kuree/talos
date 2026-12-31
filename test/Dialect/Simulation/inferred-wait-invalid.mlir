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

// -----

// expected-error @+1 {{needs a variable, event or sampled value}}
func.func private @trigger_with_site() attributes {
  simulation.inferred_wait = [#simulation.wait_name<
      root = "top.e", part = #simulation.variable_read<parts = [0, -1]>,
      use = "trigger", source = loc(unknown), site = 1 : i64>]}

// -----

// expected-error @+1 {{needs a variable, event or sampled value}}
func.func private @sample_with_site() attributes {
  simulation.inferred_wait = [#simulation.wait_name<
      root = "top.a", part = #simulation.variable_read<parts = [0, -1]>,
      use = "sample", source = loc(unknown), site = 1 : i64>]}

// -----

// expected-error @+1 {{needs a variable, event or sampled value}}
func.func private @value_with_site() attributes {
  simulation.inferred_wait = [#simulation.wait_name<
      root = "top.a", part = #simulation.variable_read<parts = [0, -1]>,
      use = "value", source = loc(unknown), site = 1 : i64>]}

// -----

// expected-error @+1 {{needs a variable, event or sampled value}}
func.func private @history_without_site() attributes {
  simulation.inferred_wait = [#simulation.wait_name<
      root = "top.a", part = #simulation.variable_read<parts = [0, -1]>,
      use = "history", source = loc(unknown)>]}

// -----

// expected-error @+1 {{needs a variable, event or sampled value}}
func.func private @unknown_use() attributes {
  simulation.inferred_wait = [#simulation.wait_name<
      root = "top.a", part = #simulation.variable_read<parts = [0, -1]>,
      use = "other", source = loc(unknown)>]}
