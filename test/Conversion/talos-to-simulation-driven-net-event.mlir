// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 9.4.2 makes an event control wait on a value change of the
// expression it names, and 14.16 gives a clocking-block output its own driver
// onto the net. A process that both drives `w` through `cb.w` and waits for
// `@(posedge w)` therefore resolves `w` two ways: the driver it writes and the
// net whose resolved value the edge is detected on. The wait has to watch the
// net -- a driver handle carries only this process's contribution, which no
// edge can be read from.

module {
  talos.sv.symbol.definition @s0.t <{definition_kind = 0 : i32, hierarchical_name = "t", name = "t", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.t <{hierarchical_name = "t", is_uninstantiated = false, name = "t", node_id = 3 : i64, referenced_path = "t", referenced_symbol = @s0.t}> {
      talos.sv.symbol.instance_body @s4.t <{hierarchical_name = "t", name = "t", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.net @s5.w <{hierarchical_name = "t.w", is_implicit = false, name = "w", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.clk <{hierarchical_name = "t.clk", lifetime = 1 : i32, name = "clk", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.clocking_block @s7.cb <{hierarchical_name = "t.cb", is_default = false, is_global = false, name = "cb", node_id = 7 : i64}> {
          talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 8 : i64}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "t.clk", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s6.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
          talos.sv.symbol.clock_var @s8.w <{direction = 2 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "t.cb.w", input_edge = 0 : i32, lifetime = 1 : i32, name = "w", node_id = 10 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "t.w", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.w, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
            }
          }
        }
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "t", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 13 : i64}> {
            talos.sv.statement.list <{node_id = 14 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "t.cb.w", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s7.cb::@s8.w, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 2 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "t.clk", clocking_event_symbol = @s1.$root::@s3.t::@s4.t::@s6.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "t.w", clocking_source_symbol = @s1.$root::@s3.t::@s4.t::@s5.w, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {
                  }
                  talos.sv.expression.conversion <{node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {folded_constant = "1'b1", is_signed = false} {
                    talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 19 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                    }
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 20 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 21 : i64}> {
                  talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "t.w", referenced_symbol = @s1.$root::@s3.t::@s4.t::@s5.w, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                }
                talos.sv.statement.empty <{node_id = 23 : i64}> {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK: simulation.func private @unit_0(
// CHECK-DAG: %[[NET:[^:]*]]: !simulation.net<!simulation.logic<1>>
// CHECK-DAG: !simulation.driver<!simulation.logic<1>>
// CHECK: simulation.suspend.edge posedge %[[NET]]
