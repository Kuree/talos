// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A monitor waits for the variables that its list reads. The variable, the gate
// and the clock that $past names are read by the sampler of that clock, and the
// monitor reports the samples that it reads instead
// (IEEE 1800-2023 16.9.3, 21.2.3).
//
//   module m;
//     bit clk, en, w;
//     int v = 3;
//     initial $monitor("%b %0d", w, $past(v, 1, en, @(posedge clk iff en)));
//   endmodule

// CHECK: simulation.func private @[[MONITOR:unit_1.fork[^$(]*]](
// CHECK-SAME: %[[W:arg[0-9]+]]: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}
// CHECK: simulation.monitor.read past
// CHECK: simulation.observer.bind @[[MONITOR]].$monitor values(%[[W]] : !simulation.ref<i1>) captures 0

module {
  talos.sv.symbol.definition @s0.m <{definition_kind = 0 : i32, hierarchical_name = "m", name = "m", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.m <{hierarchical_name = "m", is_uninstantiated = false, name = "m", node_id = 3 : i64, referenced_path = "m", referenced_symbol = @s0.m}> {
      talos.sv.symbol.instance_body @s4.m <{hierarchical_name = "m", name = "m", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "m.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.en <{hierarchical_name = "m.en", lifetime = 1 : i32, name = "en", node_id = 6 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s7.w <{hierarchical_name = "m.w", lifetime = 1 : i32, name = "w", node_id = 7 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s8.v <{hierarchical_name = "m.v", lifetime = 1 : i32, name = "v", node_id = 8 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {
          talos.sv.expression.integer_literal <{constant_value = "3", is_declared_unsized = true, node_id = 9 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "m", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.call <{argument_count = 3 : i64, callee_name = "$monitor", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = false} {
              talos.sv.expression.string_literal <{constant_value = "%b %0d", node_id = 13 : i64, semantic_type = !talos.ranged_packed_array<47 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
              }
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "m.w", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s7.w, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
              }
              talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>, subroutine_kind = 0 : i32, system_library_cell = "work.m", system_scope_path = "m", system_scope_symbol = @s1.$root::@s3.m::@s4.m}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "m.v", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s8.v, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                }
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "m.en", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.en, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
                talos.sv.expression.clocking_event <{node_id = 19 : i64, semantic_type = !talos.void}> attributes {is_signed = false} {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 20 : i64}> {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "m.clk", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "m.en", referenced_symbol = @s1.$root::@s3.m::@s4.m::@s6.en, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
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
