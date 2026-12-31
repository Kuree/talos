// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --implicit-check-not=warning:

// With --two-state, a conducting MOS device passes a directly expressible
// released source on (exact high-z mask merged into the MOS data input as z,
// IEEE 1800-2023 28.7) and emits one warning on active nets when the source is
// an opaque 4-state variable in a design with a z source.

// 1. Design with z source:
// - nmos/pmos/cmos with inline ?: z source get exact bitwise_mux into z, no warning.
// - nmos with opaque 4-state variable u warns once.
// - nmos with 2-state bit b emits no warning.
// CHECK: warning: with --two-state, a z from 'top.u' drives this pulled net to 0
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.t1" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.t1" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.t2" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.t2" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.t3" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.t3" {{.*}}simulation.strength_bank = 1
// CHECK: simulation.logic.bitwise_mux
// CHECK: simulation.logic.bitwise_mux
// CHECK: simulation.logic.bitwise_mux

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.variable @u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @t1 <{hierarchical_name = "top.t1", is_implicit = false, name = "t1", net_kind = 8 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t2 <{hierarchical_name = "top.t2", is_implicit = false, name = "t2", net_kind = 8 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t3 <{hierarchical_name = "top.t3", is_implicit = false, name = "t3", net_kind = 8 : i32, node_id = 10 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @tu <{hierarchical_name = "top.tu", is_implicit = false, name = "tu", net_kind = 8 : i32, node_id = 11 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @tb <{hierarchical_name = "top.tb", is_implicit = false, name = "tb", net_kind = 8 : i32, node_id = 12 : i64, semantic_type = !l1}> {}
        // nmos with direct releasing source.
        talos.sv.symbol.primitive_instance @m1 <{hierarchical_name = "top.m1", name = "m1", node_id = 20 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 21 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.t1", referenced_symbol = @root::@top::@body::@t1, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 23 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 24 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 26 : i64, semantic_type = !l1}> {}
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 27 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 28 : i64, semantic_type = !l1}> {}
        }
        // pmos with direct releasing source.
        talos.sv.symbol.primitive_instance @m2 <{hierarchical_name = "top.m2", name = "m2", node_id = 30 : i64}> attributes {primitive_name = "pmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.t2", referenced_symbol = @root::@top::@body::@t2, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 33 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 34 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 36 : i64, semantic_type = !l1}> {}
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 37 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 38 : i64, semantic_type = !l1}> {}
        }
        // cmos with direct releasing source.
        talos.sv.symbol.primitive_instance @m3 <{hierarchical_name = "top.m3", name = "m3", node_id = 40 : i64}> attributes {primitive_name = "cmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 41 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 42 : i64, referenced_path = "top.t3", referenced_symbol = @root::@top::@body::@t3, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 43 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 44 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 45 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 46 : i64, semantic_type = !l1}> {}
            talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 47 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 48 : i64, semantic_type = !l1}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 49 : i64, semantic_type = !l1}> {}
        }
        // nmos with opaque 4-state variable u -> warns once.
        talos.sv.symbol.primitive_instance @mu <{hierarchical_name = "top.mu", name = "mu", node_id = 50 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 51 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 52 : i64, referenced_path = "top.tu", referenced_symbol = @root::@top::@body::@tu, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 53 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.named_value <{node_id = 54 : i64, referenced_path = "top.u", referenced_symbol = @root::@top::@body::@u, semantic_type = !l1}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 55 : i64, semantic_type = !l1}> {}
        }
        // nmos with 2-state bit b -> zero warnings.
        talos.sv.symbol.primitive_instance @mb <{hierarchical_name = "top.mb", name = "mb", node_id = 60 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 61 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 62 : i64, referenced_path = "top.tb", referenced_symbol = @root::@top::@body::@tb, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 63 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.named_value <{node_id = 64 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !b1}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 65 : i64, semantic_type = !l1}> {}
        }
      }
    }
  }
}

// -----

// 2. Design with NO z source: permanently enabled nmos reading 4-state logic u
// emits ZERO warnings.
// CHECK-LABEL: simulation.design
// CHECK-NOT: warning:

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @u <{hierarchical_name = "top.u", lifetime = 1 : i32, name = "u", node_id = 5 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @t <{hierarchical_name = "top.t", is_implicit = false, name = "t", net_kind = 8 : i32, node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @m <{hierarchical_name = "top.m", name = "m", node_id = 7 : i64}> attributes {primitive_name = "nmos", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 8 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.t", referenced_symbol = @root::@top::@body::@t, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 10 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.u", referenced_symbol = @root::@top::@body::@u, semantic_type = !l1}> {}
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 12 : i64, semantic_type = !l1}> {}
        }
      }
    }
  }
}
