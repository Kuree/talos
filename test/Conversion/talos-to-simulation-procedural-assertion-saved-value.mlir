// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.statement_block @s7.body <{block_kind = 0 : i32, hierarchical_name = "top.$anon", node_id = 7 : i64}> {
          talos.sv.symbol.variable @s8.saved <{hierarchical_name = "top.$anon.saved", name = "saved", node_id = 8 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            talos.sv.expression.named_value <{node_id = 9 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
            }
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 11 : i64}> {
            talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 12 : i64}> {
              talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
              }
            }
            talos.sv.statement.block <{block_path = "top.$anon", block_symbol = @s1.$root::@s3.top::@s4.top::@s7.body, node_id = 14 : i64}> {
              talos.sv.statement.list <{node_id = 15 : i64}> {
                talos.sv.statement.variable_declaration <{node_id = 16 : i64, referenced_path = "top.$anon.saved", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.body::@s8.saved}> {
                }
                talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_contextual_clock = true, has_default_disable = false, has_fail_action = false, has_pass_action = false, is_procedural = true, node_id = 17 : i64, starts_on_current_clock = true}> {
                  talos.sv.timing.signal_event <{edge_kind = 2 : i32, has_iff = false, node_id = 18 : i64}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.$anon.saved", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.body::@s8.saved, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
                talos.sv.statement.expression_statement <{node_id = 22 : i64}> {
                  talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 23 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.$anon.saved", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.body::@s8.saved, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                    talos.sv.expression.integer_literal <{constant_value = "1'b0", node_id = 25 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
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

// CHECK-LABEL: simulation.func private @unit_0.fork.17.0.48(
// CHECK-SAME: %[[SAVED_ARG:[^:]+]]: !simulation.logic<1>
// CHECK-SAME: %[[EPOCH_REF:[^:]+]]: !simulation.ref<i64> {simulation.automatic_reference_capture
// CHECK-SAME: %[[QUEUED_EPOCH:[^:]+]]: i64
// CHECK: %[[LIVE_EPOCH:[^ ]+]] = simulation.ref.load %[[EPOCH_REF]] : !simulation.ref<i64> -> i64
// CHECK: %[[CURRENT:[^ ]+]] = arith.cmpi eq, %[[LIVE_EPOCH]], %[[QUEUED_EPOCH]] : i64
// CHECK: simulation.logic.is_true %[[SAVED_ARG]]
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %{{[^:]+}}: !simulation.context
// CHECK-SAME: %{{[^:]+}}: !simulation.ref<!simulation.logic<1>>
// CHECK-SAME: %[[SOURCE:[^:]+]]: !simulation.ref<!simulation.logic<1>>
// CHECK: %[[SAVED_VALUE:[^ ]+]] = simulation.ref.load %[[SOURCE]] : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
// CHECK: simulation.spawn @unit_0.fork.17.0.48({{.*}}%[[SAVED_VALUE]]
