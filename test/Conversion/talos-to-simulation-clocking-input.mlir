// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=match={clocking_input_skew_one_step} remove=clocking_input_skew_one_step set={clocking_input_skew_delay = \"0\"}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=ZERO
// RUN: talos-opt %s '--test-talos-edit-attributes=match={clocking_input_skew_one_step} remove=clocking_input_skew_one_step set={clocking_input_skew_delay = \"2\"}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=SKEW
// RUN: talos-opt %s '--test-talos-edit-attributes=match={clocking_input_skew_one_step} remove=clocking_input_skew_one_step set={clocking_input_skew_delay = \"1.5\", clocking_input_skew_delay_is_real = true}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=REAL-SKEW
// RUN: not talos-opt %s '--test-talos-edit-attributes=match={clocking_input_skew_one_step} remove=clocking_input_skew_one_step set={clocking_input_skew_delay = \"-1\"}' '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --check-prefix=BAD-SKEW
// RUN: not talos-opt %s '--test-talos-edit-attributes=match={clocking_access_direction = 0 : i32} has=clocking_event_edge set={clocking_access_direction = 1 : i32}' '--lower-talos-to-sim=opt-level=0' 2>&1 | FileCheck %s --check-prefix=OUTPUT-READ

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s7.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s12.sink_q <{hierarchical_name = "top.sink_q", lifetime = 1 : i32, name = "sink_q", node_id = 18 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s13.sink_r <{hierarchical_name = "top.sink_r", lifetime = 1 : i32, name = "sink_r", node_id = 19 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 8 : i64}> {
          talos.sv.symbol.clock_var @s9.q <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.q", input_edge = 0 : i32, lifetime = 1 : i32, name = "q", node_id = 9 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
          talos.sv.symbol.clock_var @s10.r <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.r", input_edge = 2 : i32, lifetime = 1 : i32, name = "r", node_id = 10 : i64, output_edge = 0 : i32, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 11 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 12 : i64}> {
            talos.sv.statement.list <{node_id = 13 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 14 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 20 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.sink_q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.sink_q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.cb.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s9.q, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.q", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
                }
              }
              talos.sv.statement.expression_statement <{node_id = 16 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 22 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.sink_r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s13.sink_r, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.cb.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s10.r, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_edge = 2 : i32, clocking_input_skew_edge_only, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.r", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s7.r, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// #1step reads the source's Preponed snapshot at each clocking event.
// CHECK: simulation.suspend.edge posedge
// CHECK-SAME: resume_region = 8 : i32
// CHECK: simulation.assert.sampled_read
// CHECK: simulation.assert.clocked_sample_update

// An edge-only input skew retains the value sampled at the most recent
// selected edge, rather than sampling again at the block's event edge.
// CHECK: simulation.suspend.edge negedge
// CHECK-SAME: resume_region = 8 : i32
// CHECK: simulation.ref.load
// CHECK: simulation.assert.clocked_sample_update

// Both source-level reads use their retained sampled values.
// CHECK-COUNT-2: simulation.assert.clocked_sample_read
// CHECK-NOT: talos.sv.

// ZERO: simulation.suspend.edge posedge
// ZERO: simulation.ref.load
// ZERO: simulation.assert.clocked_sample_update
// A positive skew maintains a transport-delayed mirror of the source. Delayed
// changes publish after the event's Observed sampling boundary, so an event
// exactly at source-change-plus-skew still sees the Preponed source value.
// A skew of 2 publishes a change at the end of the time step 1 before the
// clocking events that see it (IEEE 1800-2023 14.13).
// SKEW-LABEL: simulation.func private @unit_0.$clocking_input_delay.{{[0-9]+}}.commit
// SKEW: simulation.time.constant 1{{$|[^0-9]}}
// SKEW: simulation.suspend.delay
// SKEW-SAME: resume_region = 16 : i32
// SKEW: simulation.assert.clocked_sample_update
// SKEW-LABEL: simulation.func private @unit_0.$clocking_input_delay.{{[0-9]+}}(
// SKEW: %[[UNKNOWN:.*]] = simulation.logic.constant false, true
// SKEW: simulation.assert.clocked_sample_update %arg0 from %[[UNKNOWN]]
// SKEW: simulation.ref.load
// SKEW: simulation.spawn @unit_0.$clocking_input_delay.{{[0-9]+}}.commit
// SKEW: simulation.suspend.change
// SKEW-LABEL: simulation.func private @unit_0.$clocking_input.{{[0-9]+}}
// SKEW: simulation.suspend.edge posedge
// SKEW: simulation.assert.clocked_sample_read
// SKEW: simulation.assert.clocked_sample_update
// SKEW-NOT: talos.sv.

// Real skews round to the clocking block's timeprecision: 1.5 is 2, so a
// change is published 1 after it.
// REAL-SKEW-LABEL: simulation.func private @unit_0.$clocking_input_delay.{{[0-9]+}}.commit
// REAL-SKEW: simulation.time.constant 1{{$|[^0-9]}}
// BAD-SKEW: clocking input skew is not a known nonnegative value
// OUTPUT-READ: cannot read an output clocking variable
