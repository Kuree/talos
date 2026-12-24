// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The process that waits for the abort condition is ready while there are attempts,
// also those whose pass or fail statement was off when they started: the counts for
// the end of the run leave them out, but the abort can still give them the other
// result (IEEE 1800-2023 16.12.14, 20.11).
//
//   module top;
//     bit clk, x, y, b;
//     initial $assertpassoff;
//     assert property (@(posedge clk) reject_on(x) reject_on(y) b[->2]) $display("p"); else $display("f");
//   endmodule

!t0 = !talos.integral<1, false, false, 0 : 0, bit>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s6.x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 6 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s7.y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 7 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.variable @s8.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 8 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.expression_statement <{node_id = 10 : i64}> {
            talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$assertpassoff", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 11 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top"}> {}
          }
        }
        talos.sv.symbol.procedural_block @s10 <{hierarchical_name = "top", node_id = 12 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 13 : i64}> {
            talos.sv.assertion.clocking <{node_id = 14 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 15 : i64}> {
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !t0}> {}
              }
              talos.sv.assertion.abort <{action = 1 : i32, is_synchronous = false, node_id = 17 : i64}> {
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.x, semantic_type = !t0}> {}
                talos.sv.assertion.abort <{action = 1 : i32, is_synchronous = false, node_id = 19 : i64}> {
                  talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.y", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.y, semantic_type = !t0}> {}
                  talos.sv.assertion.simple <{has_repetition = true, is_null = false, node_id = 21 : i64, repetition_is_unbounded = false, repetition_kind = 2 : i32, repetition_max = 2 : i64, repetition_min = 2 : i64}> {
                    talos.sv.expression.named_value <{node_id = 22 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.b, semantic_type = !t0}> {}
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 24 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top"}> {
                talos.sv.expression.string_literal <{constant_value = "p", node_id = 25 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !t0>}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 26 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "$display", constraint_restrictions = [], has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 27 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top"}> {
                talos.sv.expression.string_literal <{constant_value = "f", node_id = 28 : i64, semantic_type = !talos.ranged_packed_array<7 : 0 x !t0>}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_1.$property_abort.
// CHECK: [[FIRST:%.+]] = simulation.ref.load [[A:%.+]] : !simulation.ref<i128>
// CHECK-NEXT: [[SECOND:%.+]] = simulation.ref.load [[B:%.+]] : !simulation.ref<i128>
// CHECK-NEXT: [[BOTH:%.+]] = arith.ori [[FIRST]], [[SECOND]] : i128
// CHECK-NEXT: [[NONE:%.+]] = arith.constant {{.*}} 0 : i128
// CHECK-NEXT: [[LIVE:%.+]] = arith.cmpi ne, [[BOTH]], [[NONE]] : i128
// CHECK-NEXT: cf.cond_br [[LIVE]], [[WATCH:\^bb[0-9]+]], [[IDLE:\^bb[0-9]+]]
// CHECK: [[IDLE]]:
// CHECK-NEXT: simulation.suspend.event
// CHECK: [[WATCH]]:
// CHECK: simulation.suspend.observe
// It gives the attempts of both states their result.
// CHECK: simulation.ref.load [[A]]
// CHECK: simulation.ref.load [[B]]
