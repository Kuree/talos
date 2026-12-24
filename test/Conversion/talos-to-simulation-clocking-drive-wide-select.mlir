// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 11.5.1, 14.16: the width of cb.v[1][i -: 10] <= '1 only has
// to be a positive constant. The drive writes the bits inside of the element
// v[1], which has 8. The index is not moved for a padded copy of the element,
// because the nonblocking update clips the part-select itself.
//
//   module top;
//     bit clk; bit [7:0] v[3]; int i;
//     clocking cb @(posedge clk); output v; endclocking
//     initial cb.v[1][i -: 10] <= '1;
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.$clocking_output.
// CHECK-SAME: %[[ELEMENT:arg1]]: !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
// CHECK-SAME: %[[VALUE:arg3]]: !simulation.packed_array<9 : 0 x i1>
// CHECK-SAME: %[[LOW:arg4]]: i66
// CHECK: %[[PART:.*]] = simulation.ref.dyn_extract %[[ELEMENT]] from %[[LOW]] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i66) -> !simulation.ref<!simulation.packed_array<9 : 0 x i1>>
// CHECK-NEXT: simulation.nba.enqueue %[[VALUE]] to %[[PART]]
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[NINE:.*]] = arith.constant 9 : i66
// CHECK: %[[INDEX:.*]] = arith.subi %{{.*}}, %[[NINE]]
// CHECK-NOT: arith.addi
// CHECK: simulation.spawn @unit_0.$clocking_output.{{[0-9]+}}({{.*}}, %[[INDEX]])

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {}
        talos.sv.symbol.variable @s6.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {}
        talos.sv.symbol.variable @s7.i <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 7 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 8 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.clock_var @s9.v <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.v", input_edge = 0 : i32, lifetime = 1 : i32, name = "v", node_id = 11 : i64, output_edge = 0 : i32, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> {
            talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.v, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<9 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              talos.sv.expression.range_select <{node_id = 16 : i64, selection_kind = 2 : i32, semantic_type = !talos.ranged_packed_array<9 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.cb.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s9.v, semantic_type = !talos.ranged_unpacked_array<0 : 2 x !talos.ranged_packed_array<7 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.v", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s6.v, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 19 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.i", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.i, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                talos.sv.expression.integer_literal <{constant_value = "10", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
              }
              talos.sv.expression.unbased_unsized_integer_literal <{constant_value = "10'b1111111111", node_id = 22 : i64, semantic_type = !talos.ranged_packed_array<9 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false, unbased_literal_spelling = "'1"} {}
            }
          }
        }
      }
    }
  }
}
