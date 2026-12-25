// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The condition of an explicit sampling clock can be a real, which is true if it
// is not zero (IEEE 1800-2023 9.4.2.3, 12.4, 16.9.3).
//
//   module m;
//     bit clk, data;
//     real r;
//     initial $display("%b", $past(data, 1, , @(posedge clk iff r)));
//   endmodule

// CHECK-NOT: simulation.suspend.edge_iff
// CHECK: simulation.suspend.observe
// CHECK: arith.cmpf une

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> attributes {simulation.vpi_def_net_type = 1 : i32, simulation.vpi_unconn_drive = 1 : i32} {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit", time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "m", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "m.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.data <{hierarchical_name = "m.data", lifetime = 1 : i32, name = "data", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.r <{hierarchical_name = "m.r", lifetime = 1 : i32, name = "r", node_id = 7 : i64, semantic_type = !talos.real}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "m", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "%b", node_id = 11 : i64, semantic_type = !talos.ranged_packed_array<15 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>, subroutine_kind = 0 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = false} {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "m.data", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.data, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.empty_argument <{node_id = 15 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                }
                talos.sv.expression.clocking_event <{node_id = 16 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 17 : i64}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "m.clk", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "m.r", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.r, semantic_type = !talos.real}> attributes {is_signed = false} {
                    }
                  }
                }
              }
            }
          }
        }
      }
    }
  }
}

