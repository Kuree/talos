// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.5.1: a concurrent assertion uses the Preponed value of a
// queue element, which survives a later deletion in the same time step. The
// Preponed snapshot holds no container contents, so a root-spawned helper
// re-evaluates the element in Postponed of every time step that changes it,
// and the assertion reads that retained sample.
//
// module top;
//   bit clk;
//   int q[$];
//   assert property (@(posedge clk) q[0] == 7);
// endmodule

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {simulation.vpi_definition_name = "$unit"} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {simulation.vpi_automatic = false, simulation.vpi_cell_instance = false, simulation.vpi_definition_name = "top", simulation.vpi_top = true, time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.variable @s6.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 6 : i64, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> {
        }
        talos.sv.symbol.procedural_block @s7 <{hierarchical_name = "top", node_id = 7 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 8 : i64}> {
            talos.sv.assertion.clocking <{node_id = 9 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 10 : i64}> {
                talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
              }
              talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 12 : i64, repetition_is_unbounded = false}> {
                talos.sv.expression.binary_op <{node_id = 13 : i64, operator_kind = 9 : i32, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                  talos.sv.expression.element_select <{node_id = 14 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.q, semantic_type = !talos.queue<!talos.integral<32, true, false, 31 : 0, int>, 0>}> attributes {is_signed = false} {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 16 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                    }
                  }
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 17 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 18 : i64}> {
            }
          }
        }
      }
    }
  }
}


// CHECK-LABEL: simulation.func @__talos_root(
// CHECK: simulation.spawn @unit_0.$sampled_value.[[SITE:[0-9]+]](
// CHECK: simulation.func private @unit_0.$sampled_value.[[SITE]](
// CHECK: simulation.observer.reads_begin
// CHECK-NEXT: simulation.call @[[EVALUATOR:observer_[0-9_]+]](
// CHECK-NEXT: simulation.assert.clocked_sample_update %arg0 from {{.*}} id [[SITE]] depth 1
// CHECK-NOT: simulation.call @[[EVALUATOR]]
// CHECK: simulation.observer.bind @{{.*}}.$sampled_reads.[[SITE]] values({{.*}}!simulation.ref<!simulation.queue<i32, 0>>, !simulation.managed_watch) captures 0 direct converted 0
// CHECK: simulation.suspend.observe {{.*}}resume_region = 16 : i32
// CHECK: simulation.observer.reads_begin
// CHECK-NEXT: simulation.call @[[EVALUATOR]]
// CHECK: simulation.assert.clocked_sample_update %arg0 from {{.*}} id [[SITE]] depth 1
// CHECK-NOT: simulation.call @[[EVALUATOR]]
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.assert.clocked_sample_read %arg0 id [[SITE]] depth 1 age 0
// CHECK-NOT: simulation.container.read
// CHECK: simulation.func private @[[EVALUATOR]](
// CHECK: simulation.container.read
