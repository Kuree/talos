// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// An implies that holds by its right operand can still become vacuous or not by
// its left one (IEEE 1800-2023 16.14.8 z). While the until_with around it goes on,
// such an attempt keeps a state of its own, so there are seven here, not three.
//
//   module top(input bit clk, a, b, c, output int p);
//     initial $assertvacuousoff;
//     assert property (@(posedge clk) ((a |=> b) implies 1) s_until_with c) p++;
//   endmodule

!t0 = !talos.integral<1, false, false, 0 : 0, bit>
!t1 = !talos.integral<32, true, false, 31 : 0, int>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64, source_range = !talos.source_range<"unv.sv", 1, 1, "unv.sv", 4, 10, "">}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64, source_range = !talos.source_range<"unv.sv", 1, 1, "unv.sv", 5, 1, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top, source_range = !talos.source_range<"unv.sv", 1, 8, "unv.sv", 1, 8, "">}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64, source_range = !talos.source_range<"unv.sv", 1, 1, "unv.sv", 4, 10, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.clk <{direction = 0 : i32, hierarchical_name = "top.clk", name = "clk", node_id = 5 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 22, "unv.sv", 1, 25, "">}> {}
        talos.sv.symbol.net @s6.clk <{hierarchical_name = "top.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 22, "unv.sv", 1, 25, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s7.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 7 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 27, "unv.sv", 1, 28, "">}> {}
        talos.sv.symbol.net @s8.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 27, "unv.sv", 1, 28, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s9.b <{direction = 0 : i32, hierarchical_name = "top.b", name = "b", node_id = 9 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 30, "unv.sv", 1, 31, "">}> {}
        talos.sv.symbol.net @s10.b <{hierarchical_name = "top.b", is_implicit = false, name = "b", net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 30, "unv.sv", 1, 31, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s11.c <{direction = 0 : i32, hierarchical_name = "top.c", name = "c", node_id = 11 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 33, "unv.sv", 1, 34, "">}> {}
        talos.sv.symbol.net @s12.c <{hierarchical_name = "top.c", is_implicit = false, name = "c", net_kind = 1 : i32, node_id = 12 : i64, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 1, 33, "unv.sv", 1, 34, "">}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s13.p <{direction = 1 : i32, hierarchical_name = "top.p", name = "p", node_id = 13 : i64, semantic_type = !t1, source_range = !talos.source_range<"unv.sv", 1, 47, "unv.sv", 1, 48, "">}> {}
        talos.sv.symbol.variable @s14.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 14 : i64, semantic_type = !t1, source_range = !talos.source_range<"unv.sv", 1, 47, "unv.sv", 1, 48, "">}> {}
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 0 : i32, source_range = !talos.source_range<"unv.sv", 2, 3, "unv.sv", 2, 29, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 16 : i64, source_range = !talos.source_range<"unv.sv", 2, 11, "unv.sv", 2, 29, "">}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$assertvacuousoff", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 17 : i64, semantic_type = !talos.void, source_range = !talos.source_range<"unv.sv", 2, 11, "unv.sv", 2, 28, "">, subroutine_kind = 1 : i32}> {}
          }
        }
        talos.sv.symbol.procedural_block @s16 <{hierarchical_name = "top", node_id = 18 : i64, procedure_kind = 2 : i32, source_range = !talos.source_range<"unv.sv", 3, 3, "unv.sv", 3, 77, "">}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 19 : i64, source_range = !talos.source_range<"unv.sv", 3, 3, "unv.sv", 3, 77, "">}> {
            talos.sv.assertion.clocking <{node_id = 20 : i64, source_range = !talos.source_range<"unv.sv", 3, 20, "unv.sv", 3, 71, "">}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 21 : i64, source_range = !talos.source_range<"unv.sv", 3, 22, "unv.sv", 3, 33, "">}> {
                talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 3, 30, "unv.sv", 3, 33, "">}> {}
              }
              talos.sv.assertion.binary <{node_id = 23 : i64, operator_kind = 9 : i32, source_range = !talos.source_range<"unv.sv", 3, 35, "unv.sv", 3, 71, "">}> {
                talos.sv.assertion.binary <{node_id = 24 : i64, operator_kind = 10 : i32, source_range = !talos.source_range<"unv.sv", 3, 35, "unv.sv", 3, 56, "">}> {
                  talos.sv.assertion.binary <{node_id = 25 : i64, operator_kind = 12 : i32, source_range = !talos.source_range<"unv.sv", 3, 36, "unv.sv", 3, 45, "">}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 26 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unv.sv", 3, 37, "unv.sv", 3, 38, "">}> {
                      talos.sv.expression.named_value <{node_id = 27 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 3, 37, "unv.sv", 3, 38, "">}> {}
                    }
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 28 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unv.sv", 3, 43, "unv.sv", 3, 44, "">}> {
                      talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.b, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 3, 43, "unv.sv", 3, 44, "">}> {}
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 30 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unv.sv", 3, 54, "unv.sv", 3, 55, "">}> {
                    talos.sv.expression.integer_literal <{constant_value = "1", node_id = 31 : i64, semantic_type = !t1, source_range = !talos.source_range<"unv.sv", 3, 54, "unv.sv", 3, 55, "">}> {}
                  }
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 32 : i64, repetition_is_unbounded = false, source_range = !talos.source_range<"unv.sv", 3, 70, "unv.sv", 3, 71, "">}> {
                  talos.sv.expression.named_value <{node_id = 33 : i64, referenced_path = "top.c", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.c, semantic_type = !t0, source_range = !talos.source_range<"unv.sv", 3, 70, "unv.sv", 3, 71, "">}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 34 : i64, source_range = !talos.source_range<"unv.sv", 3, 73, "unv.sv", 3, 77, "">}> {
              talos.sv.expression.unary_op <{node_id = 35 : i64, operator_kind = 12 : i32, semantic_type = !t1, source_range = !talos.source_range<"unv.sv", 3, 73, "unv.sv", 3, 76, "">}> {
                talos.sv.expression.named_value <{node_id = 36 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.p, semantic_type = !t1, source_range = !talos.source_range<"unv.sv", 3, 73, "unv.sv", 3, 74, "">}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_1(
// CHECK: ^bb1({{%.+}}: i128, {{%.+}}: i128, {{%.+}}: i128, {{%.+}}: i128, {{%.+}}: i128, {{%.+}}: i128, {{%.+}}: i128, {{%[0-9]+}}: !simulation.ref<i64>
// CHECK: simulation.assert.action_state
