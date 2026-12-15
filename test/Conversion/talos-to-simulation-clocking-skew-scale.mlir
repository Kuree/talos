// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 14.4: a skew without a time unit is a count of the clocking
// scope's own time units, so `#2` in a 1ns scope is 2ns. Simulation time is
// counted in design-precision ticks, which are 1ps here, so both skews must
// lower to 2000 ticks rather than to their femtosecond count.
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s7.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s8.sink <{hierarchical_name = "top.sink", lifetime = 1 : i32, name = "sink", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.clocking_block @s9.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 9 : i64}> {
          talos.sv.symbol.clock_var @s10.q <{direction = 0 : i32, has_input_delay = true, has_output_delay = false, hierarchical_name = "top.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 10 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.clock_var @s11.r <{direction = 1 : i32, has_input_delay = false, has_output_delay = true, hierarchical_name = "top.cb.r", input_edge = 0 : i32, lifetime = 1 : i32, name = "r", node_id = 11 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 13 : i64}> {
            talos.sv.statement.list <{node_id = 14 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 15 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 16 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.sink", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.sink, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.cb.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb::@s10.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_delay = "2", clocking_input_skew_delay_is_real = false, clocking_input_skew_edge = 0 : i32, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, clocking_time_precision_fs = 1000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.cb.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb::@s11.r, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_output_skew_delay = "2", clocking_output_skew_delay_is_real = false, clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.r", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s7.r, clocking_time_precision_fs = 1000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
                  talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 22 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// The input sample is published at the end of the time step before the
// clocking events that see it (IEEE 1800-2023 14.13), one tick sooner.
// CHECK-LABEL: simulation.func private @unit_0.$clocking_input_delay.{{[0-9]+}}.commit
// CHECK: simulation.time.constant 1999{{$|[^0-9]}}
// CHECK: simulation.suspend.delay

// CHECK-LABEL: simulation.func private @unit_0.$clocking_output.21
// CHECK: simulation.time.constant 2000{{$|[^0-9]}}
// CHECK: simulation.nba.enqueue {{.*}} after
