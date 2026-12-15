// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A 2-state member of a packed structure that has a 4-state member lives in
// the structure's 4-state bits, and a write to it stores known bits there
// (IEEE 1800-2023 7.2.1). A clocking output drive runs in its own process and
// sees only the reference it is given, so it gets a view of those 4-state bits
// and the known value, not a 2-state view of the member that would leave X and
// Z in the bits:
//
//   module top;
//     typedef struct packed {bit [1:0] a; logic d;} t;
//     t v; bit clk;
//     clocking cb @(posedge clk); output a = v.a; endclocking
//     initial cb.a <= 2'b01;
//   endmodule

// CHECK-LABEL: simulation.func private @unit_0.$clocking_output.17.1(
// CHECK-SAME: %arg1: !simulation.ref<!simulation.logic<2>>
// CHECK: %[[KNOWN:.*]] = simulation.logic.constant 1 : i2, 0 : i2 {simulation.rematerialized} : !simulation.logic<2>
// CHECK: simulation.nba.enqueue %[[KNOWN]] to %arg1 <{clocking_output = {{.*}}}> : (!simulation.logic<2>, !simulation.ref<!simulation.logic<2>>) -> ()
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[BITS:.*]] = simulation.ref.extract %arg1 from 1 : !simulation.ref<!simulation.packed_struct<{{.*}}>> -> !simulation.ref<!simulation.logic<2>>
// CHECK: simulation.spawn @unit_0.$clocking_output.17.1(%arg0, %[[BITS]], %arg2)

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, original_source_range = !talos.source_range<"jt.sv", 1, 1, "jt.sv", 6, 10, "">, source_end_column = 10 : i64, source_end_line = 6 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 1, 1, "jt.sv", 6, 10, "">}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, original_source_range = !talos.source_range<"jt.sv", 1, 1, "jt.sv", 7, 1, "">, source_end_column = 1 : i64, source_end_line = 7 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 1, 1, "jt.sv", 7, 1, "">}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, original_source_range = !talos.source_range<"jt.sv", 1, 8, "jt.sv", 1, 8, "">, referenced_path = "top", referenced_symbol = @s0.top, source_end_column = 8 : i64, source_end_line = 1 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 1, 8, "jt.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, original_source_range = !talos.source_range<"jt.sv", 1, 1, "jt.sv", 6, 10, "">, source_end_column = 10 : i64, source_end_line = 6 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 1, 1, "jt.sv", 6, 10, "">}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.type.type_alias @s5.t <{hierarchical_name = "top.t", name = "t", node_id = 5 : i64, original_source_range = !talos.source_range<"jt.sv", 2, 3, "jt.sv", 2, 51, "">, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>, source_end_column = 51 : i64, source_end_line = 2 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 2, 3, "jt.sv", 2, 51, "">}> attributes {vpi_source_type_identity = 0 : i64, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s6.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 6 : i64, original_source_range = !talos.source_range<"jt.sv", 3, 5, "jt.sv", 3, 6, "">, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>, source_end_column = 6 : i64, source_end_line = 3 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 3, 5, "jt.sv", 3, 6, "">}> attributes {vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.t], path = array<i64>}]} {
        }
        talos.sv.symbol.variable @s7.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 7 : i64, original_source_range = !talos.source_range<"jt.sv", 3, 12, "jt.sv", 3, 15, "">, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 15 : i64, source_end_line = 3 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 3, 12, "jt.sv", 3, 15, "">}> {
        }
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 8 : i64, original_source_range = !talos.source_range<"jt.sv", 4, 3, "jt.sv", 4, 58, "">, source_end_column = 58 : i64, source_end_line = 4 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 4, 3, "jt.sv", 4, 58, "">}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 9 : i64, original_source_range = !talos.source_range<"jt.sv", 4, 17, "jt.sv", 4, 28, "">, source_end_column = 28 : i64, source_end_line = 4 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 4, 17, "jt.sv", 4, 28, "">}> {
            talos.sv.expression.named_value <{node_id = 10 : i64, original_source_range = !talos.source_range<"jt.sv", 4, 25, "jt.sv", 4, 28, "">, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, source_end_column = 28 : i64, source_end_line = 4 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 4, 25, "jt.sv", 4, 28, "">}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s9.a <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.a", input_edge = 0 : i32, lifetime = 1 : i32, name = "a", node_id = 11 : i64, original_source_range = !talos.source_range<"jt.sv", 4, 38, "jt.sv", 4, 45, "">, output_edge = 0 : i32, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 45 : i64, source_end_line = 4 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 4, 38, "jt.sv", 4, 45, "">}> {
            talos.sv.expression.member_access <{node_id = 12 : i64, original_source_range = !talos.source_range<"jt.sv", 4, 42, "jt.sv", 4, 45, "">, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11::@s12.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 45 : i64, source_end_line = 4 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 4, 42, "jt.sv", 4, 45, "">}> attributes {field_ordinal = 0 : i64, is_signed = false, member_name = "a", packed_offset = 1 : i64} {
              talos.sv.expression.named_value <{node_id = 13 : i64, original_source_range = !talos.source_range<"jt.sv", 4, 42, "jt.sv", 4, 43, "">, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.v, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>, source_end_column = 43 : i64, source_end_line = 4 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 4, 42, "jt.sv", 4, 43, "">}> attributes {is_signed = false, vpi_typedef_layers = [{aliases = [@s1.$root::@s4.top::@s5.t], path = array<i64>}]} {
              }
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 14 : i64, original_source_range = !talos.source_range<"jt.sv", 5, 3, "jt.sv", 5, 25, "">, procedure_kind = 0 : i32, source_end_column = 25 : i64, source_end_line = 5 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 5, 3, "jt.sv", 5, 25, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 15 : i64, original_source_range = !talos.source_range<"jt.sv", 5, 11, "jt.sv", 5, 25, "">, source_end_column = 25 : i64, source_end_line = 5 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 5, 11, "jt.sv", 5, 25, "">}> {
            talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 16 : i64, original_source_range = !talos.source_range<"jt.sv", 5, 11, "jt.sv", 5, 24, "">, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 24 : i64, source_end_line = 5 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 5, 11, "jt.sv", 5, 24, "">}> attributes {is_signed = false} {
              talos.sv.expression.named_value <{node_id = 17 : i64, original_source_range = !talos.source_range<"jt.sv", 5, 11, "jt.sv", 5, 15, "">, referenced_path = "top.cb.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s9.a, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 15 : i64, source_end_line = 5 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 5, 11, "jt.sv", 5, 15, "">}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s7.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
              }
              talos.sv.expression.integer_literal <{constant_value = "2'b1", node_id = 18 : i64, original_source_range = !talos.source_range<"jt.sv", 5, 19, "jt.sv", 5, 24, "">, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 24 : i64, source_end_line = 5 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 5, 19, "jt.sv", 5, 24, "">}> attributes {is_signed = false} {
              }
            }
          }
        }
        talos.sv.type.packed_struct_type @s11 <{hierarchical_name = "top", node_id = 19 : i64, original_source_range = !talos.source_range<"jt.sv", 2, 11, "jt.sv", 2, 48, "">, semantic_type = !talos.source_aggregate<"top", true, false, false, false, true, false, 3, 3, 3, 0, [{name = "a", ordinal = 0 : i32, packed_offset = 1 : i64, rand_mode = 0 : i32, type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}, {name = "d", ordinal = 1 : i32, packed_offset = 0 : i64, rand_mode = 0 : i32, type = !talos.integral<1, false, true, 0 : 0, logic>}]>, source_end_column = 48 : i64, source_end_line = 2 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 2, 11, "jt.sv", 2, 48, "">}> {
          talos.sv.symbol.field @s12.a <{bit_offset = 1 : i64, field_index = 0 : i64, hierarchical_name = "top.a", name = "a", node_id = 20 : i64, original_source_range = !talos.source_range<"jt.sv", 2, 36, "jt.sv", 2, 37, "">, semantic_type = !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>, source_end_column = 37 : i64, source_end_line = 2 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 2, 36, "jt.sv", 2, 37, "">}> {
          }
          talos.sv.symbol.field @s13.d <{bit_offset = 0 : i64, field_index = 1 : i64, hierarchical_name = "top.d", name = "d", node_id = 21 : i64, original_source_range = !talos.source_range<"jt.sv", 2, 45, "jt.sv", 2, 46, "">, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>, source_end_column = 46 : i64, source_end_line = 2 : i64, source_file = "jt.sv", source_range = !talos.source_range<"jt.sv", 2, 45, "jt.sv", 2, 46, "">}> {
          }
        }
      }
    }
  }
}

