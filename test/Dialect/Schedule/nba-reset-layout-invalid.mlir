// RUN: talos-opt %s --split-input-file --verify-diagnostics

// expected-error @+1 {{belongs on a simulation design}}
module attributes {schedule.eval.nba_reset_roots = array<i64: 1, 0, 2>} {}

// -----

// expected-error @+1 {{requires root, binary level and weight triples}}
simulation.design @missing attributes {schedule.eval.nba_reset_roots = array<i64: 2, 1>} {}

// -----

// expected-error @+1 {{requires unique roots, binary levels and weights in [2, 1024]}}
simulation.design @conflict attributes {schedule.eval.nba_reset_roots = array<i64: 3, 0, 4, 3, 1, 4>} {}

// -----

// expected-error @+1 {{requires unique roots, binary levels and weights in [2, 1024]}}
simulation.design @bad_level attributes {schedule.eval.nba_reset_roots = array<i64: 3, -1, 2>} {}

// -----

// expected-error @+1 {{requires unique roots, binary levels and weights in [2, 1024]}}
simulation.design @bad_weight attributes {schedule.eval.nba_reset_roots = array<i64: 3, 1, 0>} {}
