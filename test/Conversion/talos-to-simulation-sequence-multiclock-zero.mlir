// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

// Exact mixed handoff: a and b must occur in one finalized ##0 cohort, while
// c is the nearest strictly later ##1 occurrence. The source iff is sampled at
// the a publication and represented by one feature-local condition handle.
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s6.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s7.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s8.en <{hierarchical_name = "top.en", lifetime = 1 : i32, name = "en", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s9.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s10.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 10 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.variable @s11.z <{hierarchical_name = "top.z", lifetime = 1 : i32, name = "z", node_id = 11 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
        talos.sv.symbol.procedural_block @s12 <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = false, node_id = 13 : i64}> {
            talos.sv.assertion.clocking <{node_id = 14 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = true, node_id = 15 : i64}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.en", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.en, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
              }
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 18 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 19 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.x, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                }
                talos.sv.assertion.clocking <{node_id = 21 : i64}> {
                  talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 22 : i64}> {
                    talos.sv.expression.named_value <{node_id = 23 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.y, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  }
                }
                talos.sv.assertion.clocking <{node_id = 26 : i64}> {
                  talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 27 : i64}> {
                    talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.c, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 29 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 30 : i64, referenced_path = "top.z", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s11.z, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {}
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

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.multiclock_sequence_coordinator
// CHECK: simulation.suspend.clock_set %arg1, %arg2, %arg3, %arg4{{.*}}conditions 1 edges [1, 1, 2] indices [0, -1, -1] site
// CHECK: simulation.assert.clock_occurrence.consume
// CHECK-COUNT-3: simulation.assert.sampled_read
// CHECK-NOT: simulation.multiclock_sequence_attempt_actor
