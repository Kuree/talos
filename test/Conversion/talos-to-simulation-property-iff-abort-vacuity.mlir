// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// An iff is nonvacuous only when an operand is, and one whose abort condition holds
// is not (IEEE 1800-2023 16.14.8 aa, ab to ae). While the left operand can still be
// aborted, an attempt with a nonvacuous result of the right one is no more
// nonvacuous than one with a vacuous result. If its left operand is aborted as well,
// it is counted as vacuous.
//
//   module top;
//     bit clk, a, b, d, x;
//     initial $assertvacuousoff;
//     assert property (@(posedge clk) (sync_reject_on(x) not (a ##1 a)) iff (sync_reject_on(d) (b |-> 1))) $display("p"); else;
//   endmodule

!t0 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s6.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 6 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s8.d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 8 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s9.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 9 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$assertvacuousoff", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top"}> {}
          }
        }
        talos.sv.symbol.procedural_block @s11 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 14 : i64}> {
            talos.sv.assertion.clocking <{node_id = 15 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 16 : i64}> {
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !t0}> {}
              }
              talos.sv.assertion.binary <{node_id = 18 : i64, operator_kind = 5 : i32}> {
                talos.sv.assertion.abort <{action = 1 : i32, is_synchronous = true, node_id = 19 : i64}> {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s9.x, semantic_type = !t0}> {}
                  talos.sv.assertion.unary <{has_range = false, node_id = 21 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                    talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 22 : i64}> {
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 23 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !t0}> {}
                      }
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 25 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !t0}> {}
                      }
                    }
                  }
                }
                talos.sv.assertion.abort <{action = 1 : i32, is_synchronous = true, node_id = 27 : i64}> {
                  talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.d", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.d, semantic_type = !t0}> {}
                  talos.sv.assertion.binary <{node_id = 29 : i64, operator_kind = 11 : i32}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 30 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !t0}> {}
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 32 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.integer_literal <{constant_value = "1", node_id = 33 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> {}
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 34 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 35 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top"}> {
                talos.sv.expression.string_literal <{constant_value = "p", node_id = 36 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !t0>}> {}
              }
            }
            talos.sv.statement.empty <{node_id = 37 : i64}> {}
          }
        }
      }
    }
  }
}

// The attempts in the four states are counted in one word, 6 bits each.
// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: ^bb2({{.*}}, [[COUNTS:%.+]]: i64):
// CHECK: [[X:%.+]] = simulation.assert.sampled_read %arg0 from
// CHECK: [[SHIFT:%.+]] = arith.constant {{.*}} 18 : i64
// CHECK-NEXT: [[OPEN:%.+]] = arith.shrui [[COUNTS]], [[SHIFT]] : i64
// CHECK-NEXT: [[NONE:%.+]] = arith.constant {{.*}} 0 : i64
// CHECK-NEXT: arith.select {{%.+}}, [[OPEN]], [[NONE]] : i64
