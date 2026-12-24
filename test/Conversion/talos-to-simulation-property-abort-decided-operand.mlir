// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A reject_on fails an attempt only if the operand can still fail (IEEE 1800-2023
// F.5.3.1): this one holds whatever the letters are, so each attempt passes and
// the condition is not even sampled.
//
//   module top(input bit clk, a, x, output int p, f);
//     assert property (@(posedge clk) sync_reject_on (x) a |-> not strong(a intersect (a ##1 a))) p++; else f++;
//   endmodule

!t0 = !talos.integral<1, false, false, 0 : 0, bit>
!t1 = !talos.integral<32, true, false, 31 : 0, int>

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.port @s5.clk <{direction = 0 : i32, hierarchical_name = "top.clk", name = "clk", node_id = 5 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.net @s6.clk <{hierarchical_name = "top.clk", is_implicit = false, name = "clk", net_kind = 1 : i32, node_id = 6 : i64, semantic_type = !t0}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s7.a <{direction = 0 : i32, hierarchical_name = "top.a", name = "a", node_id = 7 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.net @s8.a <{hierarchical_name = "top.a", is_implicit = false, name = "a", net_kind = 1 : i32, node_id = 8 : i64, semantic_type = !t0}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s9.x <{direction = 0 : i32, hierarchical_name = "top.x", name = "x", node_id = 9 : i64, semantic_type = !t0}> {}
        talos.sv.symbol.net @s10.x <{hierarchical_name = "top.x", is_implicit = false, name = "x", net_kind = 1 : i32, node_id = 10 : i64, semantic_type = !t0}> attributes {inferred_input_net} {}
        talos.sv.symbol.port @s11.p <{direction = 1 : i32, hierarchical_name = "top.p", name = "p", node_id = 11 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.variable @s12.p <{hierarchical_name = "top.p", lifetime = 1 : i32, name = "p", node_id = 12 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.port @s13.f <{direction = 1 : i32, hierarchical_name = "top.f", name = "f", node_id = 13 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.variable @s14.f <{hierarchical_name = "top.f", lifetime = 1 : i32, name = "f", node_id = 14 : i64, semantic_type = !t1}> {}
        talos.sv.symbol.procedural_block @s15 <{hierarchical_name = "top", node_id = 15 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = true, has_pass_action = true, node_id = 16 : i64}> {
            talos.sv.assertion.clocking <{node_id = 17 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 18 : i64}> {
                talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.clk, semantic_type = !t0}> {}
              }
              talos.sv.assertion.abort <{action = 1 : i32, is_synchronous = true, node_id = 20 : i64}> {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.x", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s10.x, semantic_type = !t0}> {}
                talos.sv.assertion.binary <{node_id = 22 : i64, operator_kind = 11 : i32}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 23 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 24 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0}> {}
                  }
                  talos.sv.assertion.unary <{has_range = false, node_id = 25 : i64, operator_kind = 0 : i32, range_is_unbounded = false}> {
                    talos.sv.assertion.strong_weak <{node_id = 26 : i64, strength = 0 : i32}> {
                      talos.sv.assertion.binary <{node_id = 27 : i64, operator_kind = 2 : i32}> {
                        talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 28 : i64, repetition_is_unbounded = false}> {
                          talos.sv.expression.named_value <{node_id = 29 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0}> {}
                        }
                        talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 1 : i64, min = 1 : i64}], node_id = 30 : i64}> {
                          talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 31 : i64, repetition_is_unbounded = false}> {
                            talos.sv.expression.named_value <{node_id = 32 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0}> {}
                          }
                          talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 33 : i64, repetition_is_unbounded = false}> {
                            talos.sv.expression.named_value <{node_id = 34 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.a, semantic_type = !t0}> {}
                          }
                        }
                      }
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 35 : i64}> {
              talos.sv.expression.unary_op <{node_id = 36 : i64, operator_kind = 12 : i32, semantic_type = !t1}> {
                talos.sv.expression.named_value <{node_id = 37 : i64, referenced_path = "top.p", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s12.p, semantic_type = !t1}> {}
              }
            }
            talos.sv.statement.expression_statement <{node_id = 38 : i64}> {
              talos.sv.expression.unary_op <{node_id = 39 : i64, operator_kind = 12 : i32, semantic_type = !t1}> {
                talos.sv.expression.named_value <{node_id = 40 : i64, referenced_path = "top.f", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s14.f, semantic_type = !t1}> {}
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.suspend.edge posedge
// CHECK-NOT: simulation.assert.sampled_read
// CHECK: simulation.spawn @unit_0.fork.16.0.0(
// CHECK-NOT: simulation.spawn
