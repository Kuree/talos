// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// Each tick of the assertion clock advances the history of a sampled value
// function, whether or not the tick evaluates the call (IEEE 1800-2023 16.9.3).
// The histories thus come first in the tick: ahead of `disable iff`, of the
// operand that && skips, and that of a call in an operand ahead of the operand.
//
//   assert property (@(posedge clk) disable iff (r) c && $past(a && $past(b)));

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge %arg1 to ^[[TICK:bb[0-9]+]]
// CHECK: ^[[TICK]](
// CHECK-NEXT: %[[B:.+]] = simulation.assert.sampled_read %arg0 from %arg4
// CHECK: %[[PAST_B:.+]] = simulation.assert.sampled_history %arg0 from %[[B]] gate
// CHECK-NEXT: simulation.assert.sampled_read %arg0 from %arg3
// CHECK: cf.cond_br %{{.+}}, ^[[OPERAND:bb[0-9]+]](%{{.+}}), ^[[EVALUATE_B:bb[0-9]+]]
// The property after `disable iff`.
// CHECK: simulation.assert.sampled_read %arg0 from %arg5
// CHECK: cf.cond_br %{{.+}}, ^{{bb[0-9]+}}(%{{.+}}), ^[[EVALUATE_PAST:bb[0-9]+]]
// CHECK: ^[[EVALUATE_PAST]]:
// CHECK-NEXT: simulation.logic.reduction or %[[RESULT:[0-9]+]]
// CHECK: ^[[EVALUATE_B]]:
// CHECK-NEXT: simulation.logic.reduction or %[[PAST_B]]
// CHECK: ^[[OPERAND]](%[[SAMPLE:[0-9]+]]:
// CHECK: %[[PAST:.+]] = simulation.assert.sampled_history %arg0 from %[[SAMPLE]] gate
// CHECK: %[[EXISTS:.+]] = simulation.assert.sampled_history %arg0 from %true
// CHECK: %[[RESULT]] = arith.select %[[EXISTS]], %[[PAST]]
// CHECK-NEXT: %[[R:.+]] = simulation.ref.load %arg2
// CHECK-NEXT: %[[DISABLED:.+]] = simulation.logic.is_true %[[R]]
// CHECK-NEXT: cf.cond_br %[[DISABLED]]
// CHECK-NOT: sampled_history

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s6.r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s7.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 7 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s8.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s9.c <{hierarchical_name = "top.c", lifetime = 1 : i32, name = "c", node_id = 9 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 11 : i64}> {
            talos.sv.assertion.clocking <{node_id = 12 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !logic}> {}
              }
              talos.sv.assertion.disable_iff <{node_id = 15 : i64}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.r", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.r, semantic_type = !logic}> {}
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.binary_op <{node_id = 18 : i64, operator_kind = 19 : i32, semantic_type = !logic}> {
                    talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.c, semantic_type = !logic}> {}
                    talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 20 : i64, semantic_type = !logic, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                      talos.sv.expression.binary_op <{node_id = 21 : i64, operator_kind = 19 : i32, semantic_type = !logic}> {
                        talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.a, semantic_type = !logic}> {}
                        talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$past", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 23 : i64, semantic_type = !logic, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> {
                          talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !logic}> {}
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.empty <{node_id = 25 : i64}> {}
          }
        }
      }
    }
  }
}

