// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.reset_n <{hierarchical_name = "top.reset_n", lifetime = 1 : i32, name = "reset_n", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s7.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s8.sink <{hierarchical_name = "top.sink", lifetime = 1 : i32, name = "sink", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.clocking_block @s9.cb <{hierarchical_name = "top.cb", is_default = true, is_global = false, name = "cb", node_id = 9 : i64}> attributes {clocking_event_list} {
          talos.sv.timing.event_list <{event_count = 2 : i64, node_id = 10 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 11 : i64}> {
              talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
            }
            talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 13 : i64}> {
              talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.reset_n", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.reset_n, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
            }
          }
          talos.sv.symbol.clock_var @s10.q <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 15 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
          }
          talos.sv.symbol.clock_var @s11.sink <{direction = 1 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.sink", input_edge = 0 : i32, lifetime = 1 : i32, name = "sink", node_id = 17 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.sink", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.sink, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
          }
        }
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 19 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 20 : i64}> {
            talos.sv.statement.list <{node_id = 21 : i64}> {
              talos.sv.statement.timed <{node_id = 22 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 0 : i32, has_iff = false, node_id = 23 : i64}> {
                  talos.sv.expression.arbitrary_symbol <{node_id = 24 : i64, referenced_path = "top.cb", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb, semantic_type = !talos.void}> attributes {clocking_block_event, clocking_event_edge = 0 : i32, clocking_event_list, clocking_event_path = "top.cb", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb, is_signed = false} {}
                }
                talos.sv.statement.empty <{node_id = 25 : i64}> {}
              }
              talos.sv.statement.timed <{node_id = 26 : i64}> {
                talos.sv.timing.cycle_delay <{node_id = 27 : i64}> attributes {clocking_event_edge = 0 : i32, clocking_event_list, clocking_event_path = "top.cb", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb} {
                  talos.sv.expression.integer_literal <{constant_value = "2", is_declared_unsized = true, node_id = 28 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                }
                talos.sv.statement.empty <{node_id = 29 : i64}> {}
              }
              talos.sv.statement.expression_statement <{node_id = 30 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 31 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.sink", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.sink, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.cb.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb::@s10.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 0 : i32, clocking_event_list, clocking_event_path = "top.cb", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 1 : i32, node_id = 35 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.cb.sink", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb::@s11.sink, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 1 : i32, clocking_event_edge = 0 : i32, clocking_event_list, clocking_event_path = "top.cb", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s9.cb, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.sink", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s8.sink, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable, is_signed = false} {}
                  talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// One shared event-list monitor owns the mixed clocking event and publishes a
// single event descriptor to every clocking consumer.
// CHECK: %[[EVENT:.*]] = simulation.context.event %{{.*}}[0]
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: [[MON_EVENT:%arg[0-9]+]]: !simulation.event
// CHECK-SAME: simulation.clocking_event_monitor_path = "top.cb"
// CHECK: simulation.suspend.any %{{.*}}, %{{.*}} edges [1, 2]
// CHECK: simulation.event.trigger [[MON_EVENT]] nonblocking = false

// Inputs sample the published occurrence in Observed. Procedural @(cb) and ##
// consume the same event after Observed.
// CHECK-LABEL: simulation.func private @{{.*}}$clocking_input.{{.*}}(
// CHECK: simulation.suspend.event %{{[^ ]+}} {{.*}}resume_region = 8 : i32

// The drive follows a clocking-event continuation, so zero skew uses the
// current occurrence and enqueues directly in NBA instead of waiting again.
// CHECK-LABEL: simulation.func private @unit_1.$clocking_output.36(
// CHECK-NOT: simulation.suspend
// CHECK: simulation.nba.enqueue
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-COUNT-2: simulation.suspend.event %{{[^ ]+}} {{.*}}resume_region = 9 : i32
// CHECK-NOT: talos.sv.
