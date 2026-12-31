// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--test-talos-edit-attributes=match={clocking_input_skew_one_step} remove=clocking_input_skew_one_step set={clocking_input_skew_delay = \"0\"}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=ZERO
// RUN: talos-opt %s '--test-talos-edit-attributes=match={clocking_input_skew_one_step} remove=clocking_input_skew_one_step set={clocking_input_skew_delay = \"2\"}' '--lower-talos-to-sim=opt-level=0' | FileCheck %s --check-prefix=SKEW

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.data <{hierarchical_name = "top.data", lifetime = 1 : i32, name = "data", node_id = 6 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {}
        talos.sv.symbol.variable @s7.sink <{hierarchical_name = "top.sink", lifetime = 1 : i32, name = "sink", node_id = 7 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {}
        talos.sv.symbol.clocking_block @s8.cb <{hierarchical_name = "top.cb", is_default = false, is_global = false, name = "cb", node_id = 8 : i64}> {
          talos.sv.symbol.clock_var @s9.data <{direction = 0 : i32, has_input_delay = false, has_output_delay = false, hierarchical_name = "top.cb.data", input_edge = 0 : i32, lifetime = 1 : i32, name = "data", node_id = 9 : i64, output_edge = 0 : i32, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {}
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 11 : i64}> {
            talos.sv.statement.list <{node_id = 12 : i64}> {
              talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 14 : i64, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {
                  talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.sink", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.sink, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> {}
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.cb.data", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.cb::@s9.data, semantic_type = !talos.ranged_unpacked_array<1 : 0 x !talos.ranged_packed_array<1 : 0 x !talos.integral<1, false, true, 0 : 0, logic>>>}> attributes {clocking_access_direction = 0 : i32, clocking_event_edge = 1 : i32, clocking_event_path = "top.clk", clocking_event_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, clocking_input_skew_edge = 0 : i32, clocking_input_skew_one_step, clocking_output_skew_delay = "0", clocking_output_skew_edge = 0 : i32, clocking_source_path = "top.data", clocking_source_symbol = @s1.$root::@s3.top::@s4.top::@s6.data, clocking_time_precision_fs = 1000000 : i64, clocking_time_unit_fs = 1000000 : i64, clocking_variable} {}
                }
              }
            }
          }
        }
      }
    }
  }
}

// One read takes the Preponed value of the whole array. Each fixed unpacked
// element is retained independently at the clocking event.
// CHECK: %[[ARRAY:.+]] = simulation.assert.sampled_read
// CHECK: %[[FIRST:.+]] = simulation.aggregate.extract %[[ARRAY]][0]
// CHECK: simulation.assert.clocked_sample_update %arg0 from %[[FIRST]]
// CHECK: %[[SECOND:.+]] = simulation.aggregate.extract %[[ARRAY]][1]
// CHECK: simulation.assert.clocked_sample_update %arg0 from %[[SECOND]]
// The source-level read reconstructs the declared array. The sampler's
// temporary construction is folded into its two leaf updates.
// CHECK-COUNT-2: simulation.assert.clocked_sample_read
// CHECK: simulation.aggregate.construct
// CHECK-NOT: talos.sv.

// A #0 sample may load the aggregate in Observed, but retention remains one
// independent ring per packed leaf.
// ZERO: simulation.ref.load
// ZERO-COUNT-2: simulation.assert.clocked_sample_update
// ZERO-COUNT-2: simulation.assert.clocked_sample_read
// ZERO: simulation.aggregate.construct
// ZERO-NOT: talos.sv.

// A positive skew likewise decomposes both its delayed mirror and its final
// clocking-input ring, so no aggregate value is aliased across time slots.
// SKEW: simulation.suspend.delay
// SKEW-COUNT-4: simulation.assert.clocked_sample_update
// SKEW-COUNT-4: simulation.assert.clocked_sample_read
// SKEW-NOT: talos.sv.
