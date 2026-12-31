// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --implicit-check-not=warning:

// With --two-state:
// - Plain shared nets (wire, tri0, wor) resolve by OR without masks, strength
//   banks, or warnings even when driven by a 4-state variable in a design with z.
// - Pulled nets (tri1) and multi-driver wand nets get exact masks/banks from
//   driver form, no warning for 2-state drivers, and one warning for every
//   other 4-state driver iff the design contains any z source.
//
// CHECK: warning: with --two-state, a z from 'top.zv' drives this pulled net to 0
// CHECK: warning: with --two-state, a z from 'top.zv' drives this wired-and net to 0
//
// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "top.plain"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 1 {{.*}} hierarchy "top.plain"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 2 {{.*}} hierarchy "top.t0"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 3 {{.*}} hierarchy "top.clean_up"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 4 {{.*}} hierarchy "top.exact_up" {{.*}}strength1 = 0 : i32{{.*}}simulation.strength_bank = 0 : i32, simulation.strength_group = 4
// CHECK: simulation.driver.decl 5 {{.*}} hierarchy "top.exact_up" {{.*}}strength0 = 0 : i32{{.*}}simulation.strength_bank = 1 : i32, simulation.strength_group = 4
// CHECK: simulation.driver.decl 6 {{.*}} hierarchy "top.warn_up"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 7 {{.*}} hierarchy "top.wa"
// CHECK-NOT: strength_bank
// CHECK: simulation.driver.decl 8 {{.*}} hierarchy "top.wa" {{.*}}strength1 = 0 : i32{{.*}}simulation.strength_bank = 0 : i32, simulation.strength_group = 8
// CHECK: simulation.driver.decl 9 {{.*}} hierarchy "top.wa" {{.*}}strength0 = 0 : i32{{.*}}simulation.strength_bank = 1 : i32, simulation.strength_group = 8

!bit = !talos.integral<1, false, false, 0 : 0, logic>
!b2 = !talos.integral<1, false, false, 0 : 0, bit>
!vec = !talos.ranged_packed_array<3 : 0 x !bit>
!vec2 = !talos.ranged_packed_array<3 : 0 x !b2>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @plain <{hierarchical_name = "top.plain", is_implicit = false, name = "plain", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.net @t0 <{hierarchical_name = "top.t0", is_implicit = false, name = "t0", net_kind = 7 : i32, node_id = 6 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.net @clean_up <{hierarchical_name = "top.clean_up", is_implicit = false, name = "clean_up", net_kind = 8 : i32, node_id = 7 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.net @exact_up <{hierarchical_name = "top.exact_up", is_implicit = false, name = "exact_up", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.net @warn_up <{hierarchical_name = "top.warn_up", is_implicit = false, name = "warn_up", net_kind = 8 : i32, node_id = 9 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.net @wa <{hierarchical_name = "top.wa", is_implicit = false, name = "wa", net_kind = 2 : i32, node_id = 10 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.variable @e <{hierarchical_name = "top.e", lifetime = 1 : i32, name = "e", node_id = 11 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @clean <{hierarchical_name = "top.clean", lifetime = 1 : i32, name = "clean", node_id = 12 : i64, semantic_type = !vec2}> {}
        talos.sv.symbol.variable @zv <{hierarchical_name = "top.zv", lifetime = 1 : i32, name = "zv", node_id = 13 : i64, semantic_type = !vec}> {
          talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 14 : i64, semantic_type = !vec}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
        }
        // Plain wire driven by z-variable and by ?: literal: no banks, no warning.
        talos.sv.symbol.continuous_assign @ca1 <{hierarchical_name = "top", node_id = 20 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.plain", referenced_symbol = @root::@top::@body::@plain, semantic_type = !vec}> {}
            talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
          }
        }
        talos.sv.symbol.continuous_assign @ca2 <{hierarchical_name = "top", node_id = 24 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 25 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.plain", referenced_symbol = @root::@top::@body::@plain, semantic_type = !vec}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 27 : i64, semantic_type = !vec}> {
              talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 30 : i64, semantic_type = !vec}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
        // Plain tri0 driven by z-variable: no banks, no warning.
        talos.sv.symbol.continuous_assign @ca3 <{hierarchical_name = "top", node_id = 31 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 32 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.t0", referenced_symbol = @root::@top::@body::@t0, semantic_type = !vec}> {}
            talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
          }
        }
        // tri1 driven by 2-state variable: NoZ -> no banks, no warning.
        talos.sv.symbol.continuous_assign @ca4 <{hierarchical_name = "top", node_id = 35 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 36 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.clean_up", referenced_symbol = @root::@top::@body::@clean_up, semantic_type = !vec}> {}
            talos.sv.expression.conversion <{node_id = 38 : i64, semantic_type = !vec}> {
              talos.sv.expression.named_value <{node_id = 61 : i64, referenced_path = "top.clean", referenced_symbol = @root::@top::@body::@clean, semantic_type = !vec2}> {}
            }
          }
        }
        // tri1 driven by ?: with 4-state var and 'z: Exact -> 2 banks, no warning.
        talos.sv.symbol.continuous_assign @ca5 <{hierarchical_name = "top", node_id = 39 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 40 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 41 : i64, referenced_path = "top.exact_up", referenced_symbol = @root::@top::@body::@exact_up, semantic_type = !vec}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 42 : i64, semantic_type = !vec}> {
              talos.sv.expression.named_value <{node_id = 43 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 44 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 45 : i64, semantic_type = !vec}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
        // tri1 driven by 4-state variable in design with z: Unknown -> 1 warning, no banks.
        talos.sv.symbol.continuous_assign @ca6 <{hierarchical_name = "top", node_id = 46 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 47 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 48 : i64, referenced_path = "top.warn_up", referenced_symbol = @root::@top::@body::@warn_up, semantic_type = !vec}> {}
            talos.sv.expression.named_value <{node_id = 49 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
          }
        }
        // Multi-driver wand: driver 1 reads zv (1 warning, no banks), driver 2
        // has exact ?: mask (2 banks).
        talos.sv.symbol.continuous_assign @ca7 <{hierarchical_name = "top", node_id = 50 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.wa", referenced_symbol = @root::@top::@body::@wa, semantic_type = !vec}> {}
            talos.sv.expression.named_value <{node_id = 53 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
          }
        }
        talos.sv.symbol.continuous_assign @ca8 <{hierarchical_name = "top", node_id = 54 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 55 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 56 : i64, referenced_path = "top.wa", referenced_symbol = @root::@top::@body::@wa, semantic_type = !vec}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 57 : i64, semantic_type = !vec}> {
              talos.sv.expression.named_value <{node_id = 58 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !bit}> {}
              talos.sv.expression.named_value <{node_id = 59 : i64, referenced_path = "top.zv", referenced_symbol = @root::@top::@body::@zv, semantic_type = !vec}> {}
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "4'b0", node_id = 60 : i64, semantic_type = !vec}> attributes {two_state_pattern = "4'bzzzz", unbased_literal_spelling = "'z"} {}
            }
          }
        }
      }
    }
  }
}

// -----

// Design with NO z source: 4-state variable driving tri1 gets zero warnings.
// CHECK-LABEL: simulation.design
// CHECK: simulation.driver.decl 0 {{.*}} hierarchy "top.up"
// CHECK-NOT: strength_bank

!bit = !talos.integral<1, false, false, 0 : 0, logic>
!vec = !talos.ranged_packed_array<3 : 0 x !bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @up <{hierarchical_name = "top.up", is_implicit = false, name = "up", net_kind = 8 : i32, node_id = 5 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, semantic_type = !vec}> {}
        talos.sv.symbol.continuous_assign @ca <{hierarchical_name = "top", node_id = 7 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !vec}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.up", referenced_symbol = @root::@top::@body::@up, semantic_type = !vec}> {}
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !vec}> {}
          }
        }
      }
    }
  }
}
