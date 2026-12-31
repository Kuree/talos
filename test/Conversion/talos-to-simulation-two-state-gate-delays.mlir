// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s --split-input-file '--lower-talos-to-sim=opt-level=0 vpi=full' | FileCheck %s --check-prefix=VPIFULL

// With --two-state, delayed conditional gates, VPI-delay-writable conditional
// gates, drivers with distinct turn-off delays, and drivers of specify module
// path outputs keep polarity strength banks so delay selection sees the
// 4-state transition (IEEE 1800-2023 10.3.3, 28.16 Table 28-9, 30.5.1, 38.32).
// Undelayed plain gates without VPI delay writes stay single-bank.

// 1. Delayed bufif1/notif1 keep 2 strength banks + inertial strength pair;
// undelayed plain bufif1 stays single-bank without vpi=full and gets 2 banks
// under vpi=full when marked vpi_primitive_enable_delay_writes.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.a" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.a" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.b" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.b" {{.*}}simulation.strength_bank = 1
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.c" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.c" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "top.plain" {{.*}}simulation.strength_bank
// CHECK: simulation.driver.drive_inertial_strength_pair {{.*}}!simulation.logic<1>
// CHECK: simulation.driver.drive_inertial_strength_pair {{.*}}!simulation.logic<1>
// CHECK: simulation.driver.drive_inertial_strength_pair {{.*}}!simulation.logic<1>
// VPIFULL-LABEL: simulation.design
// VPIFULL-DAG: simulation.driver.decl {{.*}} hierarchy "top.plain" {{.*}}simulation.strength_bank = 0
// VPIFULL-DAG: simulation.driver.decl {{.*}} hierarchy "top.plain" {{.*}}simulation.strength_bank = 1

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 5 : i64, semantic_type = !b1}> {}
        talos.sv.symbol.net @a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 7 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @c <{hierarchical_name = "top.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @plain <{hierarchical_name = "top.plain", is_implicit = false, name = "plain", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.primitive_instance @g <{delay_fs = array<i64: 1000000, 2000000, 6000000>, hierarchical_name = "top.g", name = "g", node_id = 10 : i64}> attributes {primitive_name = "bufif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 13 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 14 : i64, semantic_type = !l1}> {}
          talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.primitive_instance @n <{delay_fs = array<i64: 1000000, 2000000, 6000000>, hierarchical_name = "top.n", name = "n", node_id = 16 : i64}> attributes {primitive_name = "notif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 17 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 19 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 20 : i64, semantic_type = !l1}> {}
          talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
        talos.sv.symbol.continuous_assign @ca <{delay_fs = array<i64: 1000000, 2000000, 6000000>, hierarchical_name = "top", node_id = 22 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.c", referenced_symbol = @root::@top::@body::@c, semantic_type = !l1}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 25 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 27 : i64, semantic_type = !l1}> {}
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 28 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
            }
          }
        }
        talos.sv.symbol.primitive_instance @gp <{hierarchical_name = "top.gp", name = "gp", node_id = 30 : i64}> attributes {primitive_name = "bufif1", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_primitive_enable_delay_writes} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.plain", referenced_symbol = @root::@top::@body::@plain, semantic_type = !l1}> {}
            talos.sv.expression.empty_argument <{node_id = 33 : i64, semantic_type = !l1}> {}
          }
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 34 : i64, semantic_type = !l1}> {}
          talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.en", referenced_symbol = @root::@top::@body::@en, semantic_type = !b1}> {}
        }
      }
    }
  }
}

// -----

// 2. Specify module path output keeps exact 2-bank release mask on plain wire,
// and emits no warning on an opaque 4-state driver.
// CHECK-LABEL: simulation.design
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.y" {{.*}}simulation.strength_bank = 0
// CHECK-DAG: simulation.driver.decl {{.*}} hierarchy "top.y" {{.*}}simulation.strength_bank = 1
// CHECK-NOT: hierarchy "top.y_opaque" {{.*}}simulation.strength_bank

!l1 = !talos.integral<1, false, false, 0 : 0, logic>
!b1 = !talos.integral<1, false, false, 0 : 0, bit>
module attributes {native.two_state} {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @cu <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 5 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @e <{hierarchical_name = "top.e", is_implicit = false, name = "e", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !l1}> {
          talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 7 : i64, semantic_type = !l1}> {}
        }
        talos.sv.symbol.net @y <{hierarchical_name = "top.y", is_implicit = false, name = "y", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.net @y_opaque <{hierarchical_name = "top.y_opaque", is_implicit = false, name = "y_opaque", net_kind = 1 : i32, node_id = 9 : i64, semantic_type = !l1}> {}
        talos.sv.symbol.continuous_assign @ca1 <{hierarchical_name = "top", node_id = 10 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 11 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.y", referenced_symbol = @root::@top::@body::@y, semantic_type = !l1}> {}
            talos.sv.expression.conditional_op <{condition_count = 1 : i64, condition_pattern_flags = array<i64: 0>, node_id = 13 : i64, semantic_type = !l1}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.e", referenced_symbol = @root::@top::@body::@e, semantic_type = !l1}> {}
              talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 15 : i64, semantic_type = !l1}> {}
              talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 16 : i64, semantic_type = !l1}> attributes {two_state_pattern = "1'bz"} {}
            }
          }
        }
        talos.sv.symbol.continuous_assign @ca2 <{hierarchical_name = "top", node_id = 17 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 18 : i64, semantic_type = !l1}> {
            talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.y_opaque", referenced_symbol = @root::@top::@body::@y_opaque, semantic_type = !l1}> {}
            talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.v", referenced_symbol = @root::@top::@body::@v, semantic_type = !l1}> {}
          }
        }
        talos.sv.symbol.specify_block @spec <{hierarchical_name = "top", node_id = 21 : i64}> {
          talos.sv.symbol.timing_path @p1 <{hierarchical_name = "top", node_id = 22 : i64}> attributes {talos.simple_timing_path, timing_connection_full = true, timing_delay_fs = array<i64: 2000000, 3000000, 6000000>, timing_input_terminals = [{low = 0 : i64, path = "top.e", root_width = 1 : i64, width = 1 : i64}], timing_output_terminal = {low = 0 : i64, path = "top.y", root_width = 1 : i64, width = 1 : i64}, timing_polarity = 0 : i32} {}
          talos.sv.symbol.timing_path @p2 <{hierarchical_name = "top", node_id = 23 : i64}> attributes {talos.simple_timing_path, timing_connection_full = true, timing_delay_fs = array<i64: 2000000, 3000000, 6000000>, timing_input_terminals = [{low = 0 : i64, path = "top.e", root_width = 1 : i64, width = 1 : i64}], timing_output_terminal = {low = 0 : i64, path = "top.y_opaque", root_width = 1 : i64, width = 1 : i64}, timing_polarity = 0 : i32} {}
        }
      }
    }
  }
}
