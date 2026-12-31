// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 14.3, 14.16, 25.5.4: a clocking output that names the bits
// [5:2] of a concatenation, such as a modport expression {a, b}, drives a[1:0]
// and b[3:2] with their bits of the value.
//
//   clocking cb @(posedge clk); output s = x.p[5:2]; endclocking
//   initial cb.s <= 4'b1101;

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-DAG: %[[HIGH:.*]] = simulation.logic.constant -1 : i2, 0 : i2
// CHECK-DAG: %[[LOW:.*]] = simulation.logic.constant 1 : i2, 0 : i2
// CHECK-DAG: %[[A:.*]] = simulation.ref.extract %arg2 from 0 : {{.*}} -> !simulation.ref<!simulation.logic<2>>
// CHECK-DAG: %[[B:.*]] = simulation.ref.extract %arg3 from 2 : {{.*}} -> !simulation.ref<!simulation.logic<2>>
// CHECK: simulation.spawn @unit_0.$clocking_output.{{[0-9.]+}}(%arg0, %[[A]], %arg1, %[[HIGH]])
// CHECK: simulation.spawn @unit_0.$clocking_output.{{[0-9.]+}}(%arg0, %[[B]], %arg1, %[[LOW]])

!bit = !talos.integral<1, false, true, 0 : 0, logic>
!idx = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @Top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @Top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {}
        talos.sv.symbol.variable @b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {}
        talos.sv.symbol.clocking_block @cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 8 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.clk", referenced_symbol = @root::@top::@body::@clk, semantic_type = !bit}> {}
          }
          talos.sv.symbol.clock_var @s <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.s", input_edge = 0 : i32, lifetime = 1 : i32, name = "s", node_id = 11 : i64, output_edge = 0 : i32, semantic_type = !talos.ranged_packed_array<5 : 2 x !bit>}> {
            talos.sv.expression.range_select <{node_id = 100 : i64, selection_kind = 0 : i32, semantic_type = !talos.ranged_packed_array<5 : 2 x !bit>}> {
              talos.sv.expression.concatenation <{node_id = 12 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !bit>}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.a", referenced_symbol = @root::@top::@body::@a, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {}
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.b", referenced_symbol = @root::@top::@body::@b, semantic_type = !talos.ranged_packed_array<3 : 0 x !bit>}> {}
              }
              talos.sv.expression.integer_literal <{constant_value = "5", node_id = 101 : i64, semantic_type = !idx}> attributes {is_signed = true} {}
              talos.sv.expression.integer_literal <{constant_value = "2", node_id = 102 : i64, semantic_type = !idx}> attributes {is_signed = true} {}
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<5 : 2 x !bit>}> {
              talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.cb.s", referenced_symbol = @root::@top::@body::@cb::@s, semantic_type = !talos.ranged_packed_array<5 : 2 x !bit>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @root::@top::@body::@clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
              talos.sv.expression.conversion <{node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<5 : 2 x !bit>}> attributes {folded_constant = "4'b1101", is_implicit = true} {
                talos.sv.expression.integer_literal <{constant_value = "4'b1101", node_id = 20 : i64, semantic_type = !talos.ranged_packed_array<3 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
              }
            }
          }
        }
      }
    }
  }
}
