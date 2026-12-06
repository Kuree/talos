// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0 vpi=off' | FileCheck %s

// IEEE 1800-2023 16.9.2 (lrm-2023.txt:25983–26004) measures ##64 in
// clock ticks. A still-pending attempt of a weak sequence property succeeds
// at end of simulation (16.12.2, lrm-2023.txt:28847–28862).
// The final coordinator reports every live attempt by decrementing a count.
// CHECK-LABEL: simulation.func private @{{[^ (]*}}$concurrent_eos.{{[0-9]+}}.pass.automaton_pass
// CHECK: %[[PENDING:.*]] = simulation.ref.load {{.*}} : !simulation.ref<i64>
// CHECK: cf.br ^[[LOOP:bb[0-9]+]](%[[PENDING]] : i64)
// CHECK: ^[[LOOP]](%[[REMAINING:.*]]: i64):
// CHECK: arith.cmpi ne, %[[REMAINING]], {{.*}} : i64
// CHECK: simulation.spawn
// CHECK: %[[NEXT:.*]] = arith.subi %[[REMAINING]], {{.*}} : i64
// CHECK: cf.br ^[[LOOP]](%[[NEXT]] : i64)

!bit = !talos.integral<1, false, false, 0 : 0, bit>
!int = !talos.integral<32, true, false, 31 : 0, int>

module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> {
        talos.sv.symbol.variable @s5.clk <{hierarchical_name = "top.clk", lifetime = 1 : i32, name = "clk", node_id = 5 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s6.fire <{hierarchical_name = "top.fire", lifetime = 1 : i32, name = "fire", node_id = 6 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s7.ready <{hierarchical_name = "top.ready", lifetime = 1 : i32, name = "ready", node_id = 7 : i64, semantic_type = !bit}> {}
        talos.sv.symbol.variable @s8.hits <{hierarchical_name = "top.hits", lifetime = 1 : i32, name = "hits", node_id = 8 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @s9 <{hierarchical_name = "top", node_id = 9 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 0 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 10 : i64}> {
            talos.sv.assertion.clocking <{node_id = 11 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 12 : i64}> {
                talos.sv.expression.named_value <{node_id = 13 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !bit}> {}
              }
              talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = false, max = 64 : i64, min = 64 : i64}], node_id = 14 : i64}> {
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.fire", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.fire, semantic_type = !bit}> {}
                }
                talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.ready", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.ready, semantic_type = !bit}> {}
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
              talos.sv.expression.unary_op <{node_id = 20 : i64, operator_kind = 12 : i32, semantic_type = !int}> attributes {is_signed = true} {
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.hits", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s8.hits, semantic_type = !int}> {}
              }
            }
          }
        }
      }
    }
  }
}
