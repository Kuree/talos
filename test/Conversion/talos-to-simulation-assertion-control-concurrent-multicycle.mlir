// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2017 20.12: an action-control change does not affect an assertion
// attempt that is already executing. A ##1 consequent therefore carries the
// pass/fail action mask captured when its antecedent starts.
//
//   module top(input logic clk, a, b);
//     initial $assertpassoff(0, target);
//     target: assert property (@(posedge clk) a |-> ##1 b) ;
//   endmodule

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
            talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$assertpassoff", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
              talos.sv.expression.integer_literal <{constant_value = "0", is_declared_unsized = true, node_id = 11 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
              }
              talos.sv.expression.arbitrary_symbol <{node_id = 12 : i64, referenced_path = "top.target", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.target, semantic_type = !talos.void}> attributes {is_signed = false} {
              }
            }
          }
        }
        talos.sv.symbol.statement_block @s9.target <{block_kind = 0 : i32, hierarchical_name = "top.target", name = "target", node_id = 13 : i64}> {
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 14 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.target", block_symbol = @s1.$root::@s3.top::@s4.top::@s9.target, node_id = 15 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 16 : i64}> {
              talos.sv.assertion.clocking <{node_id = 17 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 18 : i64}> {
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                  }
                }
                talos.sv.assertion.binary <{node_id = 20 : i64, operator_kind = 11 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 21 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 23 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 24 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                      }
                    }
                  }
                }
              }
              talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
                talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 27 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top.target", system_scope_symbol = @s1.$root::@s3.top::@s4.top::@s9.target}> attributes {is_signed = false} {
                  talos.sv.expression.string_literal <{constant_value = "pass", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<31 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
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

// CHECK-LABEL: simulation.func private @unit_1.$concurrent_eos.
// CHECK: simulation.ref.load {{.*}} {simulation.concurrent_attempt_action_state_load}
// CHECK: arith.andi {{.*}} {simulation.concurrent_action_control}
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK-SAME: simulation.assertion_target_id = [[ID:[0-9]+]] : i64
// CHECK: simulation.assert.action_state {{.*}} assertion [[ID]] {simulation.concurrent_attempt_action_state}
// CHECK: arith.select {{.*}} {simulation.concurrent_attempt_action_state_next = 0 : i64}
// CHECK: arith.select {{.*}} {simulation.concurrent_attempt_action_state_next = 2 : i64}
// CHECK-NOT: simulation.concurrent_attempt_action_state_next = 1 : i64
