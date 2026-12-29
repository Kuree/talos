// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// The scope of a clock ends at the parentheses around it, so that the
// consequent has the clock before them (IEEE 1800-2023 16.13.3).
//
//   assert property (@(posedge a) 1 ##1 (1 ##1 @(posedge b) 1) |=> v);

// CHECK: %[[TICKS:.+]] = simulation.assert.clock_occurrence.consume
// CHECK: %[[A_BIT:.+]] = arith.andi %[[TICKS]], %c1_i64{{.*}} : i64
// CHECK: %[[A:.+]] = arith.cmpi ne, %[[A_BIT]],
// CHECK: %[[V:.+]] = simulation.logic.is_true
// CHECK: arith.select %[[A]],
// CHECK: %[[TESTED:.+]] = arith.select %[[A]], %{{.+}}, %{{.+}} : i64
// CHECK: arith.select %[[V]], %[[TESTED]],

!logic = !talos.integral<1, false, true, 0 : 0, logic>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.a <{hierarchical_name = "top.a", lifetime = 1 : i32, name = "a", node_id = 5 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s6.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 6 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.variable @s7.v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 7 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.statement_block @s8.A <{block_kind = 0 : i32, hierarchical_name = "top.A", name = "A", node_id = 8 : i64}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{block_path = "top.A", block_symbol = @s1.$root::@s3.top::@s4.top::@s8.A, node_id = 10 : i64}> {
            talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 11 : i64}> {
              talos.sv.assertion.clocking <{node_id = 12 : i64}> {
                talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 13 : i64}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.a, semantic_type = !logic}> {}
                }
                talos.sv.assertion.binary <{node_id = 15 : i64, operator_kind = 12 : i32, operator_range = !talos.source_range<"n_flow.sv", 3, 65, "n_flow.sv", 3, 68, "">}> {
                  talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 16 : i64}> {
                    talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                      talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                    }
                    talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 19 : i64}> {
                      talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 20 : i64, repetition_is_unbounded = false}> {
                        talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 21 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                      }
                      talos.sv.assertion.clocking <{node_id = 22 : i64}> attributes {clock_ends_at_parenthesis} {
                        talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 23 : i64}> {
                          talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.b, semantic_type = !logic}> {}
                        }
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 25 : i64, repetition_is_unbounded = false}> {
                          talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 26 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {}
                        }
                      }
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 27 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 28 : i64, referenced_path = "top.v", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.v, semantic_type = !logic}> {}
                  }
                }
              }
              talos.sv.statement.empty <{node_id = 29 : i64}> {}
            }
          }
        }
      }
    }
  }
}
