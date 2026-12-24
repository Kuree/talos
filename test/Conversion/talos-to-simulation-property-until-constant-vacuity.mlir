// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The left operand always holds and is vacuous, but the right one makes the until
// nonvacuous (IEEE 1800-2023 16.14.8 v). The pass action so depends on bit 0 of
// the action state, which is for nonvacuous passes, not on bit 1.
//
//   module top(input bit clk, a, b, output int p);
//     initial $assertvacuousoff;
//     assert property (@(posedge clk) (strong(a intersect (a ##1 a)) implies 1) until b) p++;
//   endmodule

!t0 = !talos.integral<1, false, false, 0 : 0, bit>
!t1 = !talos.integral<32, true, false, 31 : 0, int>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, source_range = !talos.source_range<"unc.sv", 1, 1, "unc.sv", 4, 10, "">}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, source_range = !talos.source_range<"unc.sv", 1, 1, "unc.sv", 5, 1, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top, source_range = !talos.source_range<"unc.sv", 1, 8, "unc.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, source_range = !talos.source_range<"unc.sv", 1, 1, "unc.sv", 4, 10, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.clk <{direction = 0 : i32, hierarchical_name = "top.clk", name = "clk", node_id = 5 : i64, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 1, 22, "unc.sv", 1, 25, "">}> {}
        talos.sv.symbol.net @s6.clk <{hierarchical_name = "top.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 1, 22, "unc.sv", 1, 25, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s7.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 7 : i64, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 1, 27, "unc.sv", 1, 28, "">}> {}
        talos.sv.symbol.net @s8.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 1, 27, "unc.sv", 1, 28, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s9.b <{direction = 0 : i32, hierarchical_name = "top.b", name = "b", node_id = 9 : i64, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 1, 30, "unc.sv", 1, 31, "">}> {}
        talos.sv.symbol.net @s10.b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 1, 30, "unc.sv", 1, 31, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s11.p <{direction = 1 : i32, hierarchical_name = "top.p", name = "p", node_id = 11 : i64, semantic_type = !t1, source_range = !talos.source_range<"unc.sv", 1, 44, "unc.sv", 1, 45, "">}> {}
        talos.sv.symbol.variable @s12.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 12 : i64, semantic_type = !t1, source_range = !talos.source_range<"unc.sv", 1, 44, "unc.sv", 1, 45, "">}> {}
        talos.sv.symbol.procedural_block @s13 <{hierarchical_name = "top", node_id = 13 : i64, procedure_kind = 0 : i32, source_range = !talos.source_range<"unc.sv", 2, 3, "unc.sv", 2, 29, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 14 : i64, source_range = !talos.source_range<"unc.sv", 2, 11, "unc.sv", 2, 29, "">}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$assertvacuousoff", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 15 : i64, semantic_type = !talos.void, source_range = !talos.source_range<"unc.sv", 2, 11, "unc.sv", 2, 28, "">, subroutine_kind = 1 : i32}> {}
          }
        }
        talos.sv.symbol.procedural_block @s14 <{hierarchical_name = "top", node_id = 16 : i64, procedure_kind = 2 : i32, source_range = !talos.source_range<"unc.sv", 3, 3, "unc.sv", 3, 90, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 17 : i64, source_range = !talos.source_range<"unc.sv", 3, 3, "unc.sv", 3, 90, "">}> {
            talos.sv.assertion.clocking <{node_id = 18 : i64, source_range = !talos.source_range<"unc.sv", 3, 20, "unc.sv", 3, 84, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 19 : i64, source_range = !talos.source_range<"unc.sv", 3, 22, "unc.sv", 3, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 3, 30, "unc.sv", 3, 33, "">}> {}
              }
              talos.sv.assertion.binary <{node_id = 21 : i64, operator_kind = 6 : i32, source_range = !talos.source_range<"unc.sv", 3, 35, "unc.sv", 3, 84, "">}> {
                talos.sv.assertion.binary <{node_id = 22 : i64, operator_kind = 10 : i32, source_range = !talos.source_range<"unc.sv", 3, 35, "unc.sv", 3, 76, "">}> {
                  talos.sv.assertion.strong_weak <{node_id = 23 : i64, source_range = !talos.source_range<"unc.sv", 3, 36, "unc.sv", 3, 65, "">, strength = 0 : i32}> {
                    talos.sv.assertion.binary <{node_id = 24 : i64, operator_kind = 2 : i32, source_range = !talos.source_range<"unc.sv", 3, 43, "unc.sv", 3, 64, "">}> {
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 25 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unc.sv", 3, 43, "unc.sv", 3, 44, "">}> {
                        talos.sv.expression.named_value <{node_id = 26 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 3, 43, "unc.sv", 3, 44, "">}> {}
                      }
                      talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64, source_range = !talos.source_range<"unc.sv", 3, 60, "unc.sv", 3, 61, "">}], node_id = 27 : i64, source_range = !talos.source_range<"unc.sv", 3, 55, "unc.sv", 3, 64, "">}> {
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 28 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unc.sv", 3, 56, "unc.sv", 3, 57, "">}> {
                          talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 3, 56, "unc.sv", 3, 57, "">}> {}
                        }
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 30 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unc.sv", 3, 62, "unc.sv", 3, 63, "">}> {
                          talos.sv.expression.named_value <{node_id = 31 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 3, 62, "unc.sv", 3, 63, "">}> {}
                        }
                      }
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 32 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unc.sv", 3, 74, "unc.sv", 3, 75, "">}> {
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 33 : i64, semantic_type = !t1, source_range = !talos.source_range<"unc.sv", 3, 74, "unc.sv", 3, 75, "">}> {}
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 34 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unc.sv", 3, 83, "unc.sv", 3, 84, "">}> {
                  talos.sv.expression.named_value <{node_id = 35 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !t0, source_range = !talos.source_range<"unc.sv", 3, 83, "unc.sv", 3, 84, "">}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 36 : i64, source_range = !talos.source_range<"unc.sv", 3, 86, "unc.sv", 3, 90, "">}> {
              talos.sv.expression.unary_op <{node_id = 37 : i64, operator_kind = 12 : i32, semantic_type = !t1, source_range = !talos.source_range<"unc.sv", 3, 86, "unc.sv", 3, 89, "">}> {
                talos.sv.expression.named_value <{node_id = 38 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.p, semantic_type = !t1, source_range = !talos.source_range<"unc.sv", 3, 86, "unc.sv", 3, 87, "">}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: [[STATE:%[0-9]+]] = simulation.assert.action_state
// CHECK: [[MASKED:%[0-9]+]] = arith.andi [[STATE]], %c7_i32{{.*}} : i32
// CHECK: [[WIDE:%[0-9]+]] = arith.extui [[MASKED]] : i32 to i64
// CHECK-NOT: arith.shrui
// CHECK: [[BIT:%[0-9]+]] = arith.andi [[WIDE]], %c1_i64
// CHECK: [[ON:%[0-9]+]] = arith.cmpi ne, [[BIT]], %c0_i64
// CHECK-NEXT: cf.cond_br [[ON]], ^bb3
// CHECK: ^bb3
// CHECK: simulation.spawn @unit_1.fork.17.0.0(
