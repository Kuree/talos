// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' | FileCheck %s
// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=3' '--encode-talos-sim-to-bytecode=vpi=off' -o /dev/null

// Direct first_match changes cover-sequence endpoint multiplicity: every
// source attempt is consumed on its earliest eligible terminal match.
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
        talos.sv.symbol.variable @s7.b <{hierarchical_name = "top.b", lifetime = 1 : i32, name = "b", node_id = 7 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s8 <{hierarchical_name = "top", node_id = 8 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.concurrent_assertion <{assertion_kind = 3 : i32, has_default_disable = false, has_fail_action = false, has_pass_action = true, node_id = 9 : i64}> {
            talos.sv.assertion.clocking <{node_id = 10 : i64}> {
              talos.sv.timing.signal_event <{edge_kind = 1 : i32, has_iff = false, node_id = 11 : i64}> {
                talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.clk", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.clk, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                }
              }
              talos.sv.assertion.first_match <{match_item_count = 0 : i64, node_id = 13 : i64}> {
                talos.sv.assertion.sequence_concat <{delays = [{is_unbounded = false, max = 0 : i64, min = 0 : i64}, {is_unbounded = true, min = 1 : i64}], node_id = 14 : i64}> {
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 15 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.a", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s6.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                  talos.sv.assertion.simple <{has_repetition = false, is_null = false, node_id = 17 : i64, repetition_is_unbounded = false}> {
                    talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.b", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s7.b, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
                    }
                  }
                }
              }
            }
            talos.sv.statement.expression_statement <{node_id = 19 : i64}> {
              talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 20 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
              }
            }
          }
        }
      }
    }
  }
}

// The direct wrapper selects the aggregate monitor but deliberately omits the
// plain-cover all-endpoints mode. Terminal success is both reported and used
// to clear the eligible count, so a later true terminal cannot report the
// same source attempt again.
// CHECK-NOT: @unit_0.$concurrent_eos
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: simulation.first_match_monitor
// CHECK-SAME: simulation.persistent_delay_aggregate_tokens
// CHECK-SAME: simulation.persistent_delay_minimum = 1 : i64
// CHECK-SAME: simulation.persistent_delay_prefix_horizon = 1 : i64
// CHECK-SAME: simulation.persistent_first_match_equivalence
// CHECK-NOT: simulation.persistent_delay_all_matches
// CHECK-NOT: simulation.ref.alloc
// CHECK: simulation.assert.sampled_read
// CHECK: simulation.logic.is_true
// CHECK: simulation.assert.sampled_read
// CHECK-NEXT: %[[TERMINAL:[[:alnum:]_]+]] = simulation.logic.is_true
// CHECK-NOT: simulation.assert.sampled_read
// CHECK-NEXT: %[[SUCCESS_ZERO:[[:alnum:]_]+]] = arith.constant {{.*}}0 : i64
// CHECK-NEXT: %[[SUCCESS:[[:alnum:]_]+]] = arith.select %[[TERMINAL]], %[[ELIGIBLE:[[:alnum:]_]+]], %[[SUCCESS_ZERO]] : i64
// CHECK-NEXT: %[[NEXT_ZERO:[[:alnum:]_]+]] = arith.constant {{.*}}0 : i64
// CHECK-NEXT: %[[NEXT:[[:alnum:]_]+]] = arith.select %[[TERMINAL]], %[[NEXT_ZERO]], %[[ELIGIBLE]] : i64
// CHECK: cf.br ^{{.*}}(%[[SUCCESS]] : i64)
// CHECK: cf.cond_br %{{.*}}, ^{{.*}}, ^{{.*}}(%{{.*}}, %[[NEXT]] : i64, i64)
// CHECK-COUNT-1: simulation.spawn @unit_0.fork.9.0.0
// CHECK-NOT: simulation.spawn @unit_0.fork.9.0.0
// CHECK-NOT: simulation.first_match_priority
// CHECK-NOT: talos.sv.assertion
