// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The tick before an expect statement starts is a tick of its clock too, so
// $past reads the history of a process that samples every tick, and not one of
// the ticks that the statement evaluates (IEEE 1800-2023 16.9.3, 16.17).
//
//   initial expect (@(posedge clk) $past(a));

// CHECK-NOT: simulation.assert.sampled_history
// CHECK: simulation.func private @[[EXPECT:unit_0.fork.[0-9.]+]].$clocked_sample.
// CHECK: simulation.suspend.edge posedge %arg2 to ^[[SAMPLE:bb[0-9]+]]
// CHECK: ^[[SAMPLE]]:
// CHECK-NEXT: %[[A:.+]] = simulation.assert.sampled_read %arg0 from %arg1
// CHECK: simulation.assert.clocked_sample_update %arg0 from %[[A]] gate %{{.+}} id [[ID:[0-9]+]] depth 1
// CHECK: simulation.func private @[[EXPECT]](
// CHECK: simulation.assert.clocked_sample_read %arg0 id [[ID]] depth 1 age 0
// CHECK-NOT: simulation.assert.sampled_history

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 5 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, is_procedural = true, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !logic}> {}
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 12 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !logic, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !logic}> {}
                }
              }
            }
            talos.sv.statement.empty <{node_id = 15 : i64}> {}
          }
        }
      }
    }
  }
}

