// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// A design that never queries assertion control must not pay for it: no
// enabled/action_state material is emitted around either assertion.
//
//   module assertion_control_zero_overhead;
//     logic a;
//     initial begin
//       assert (1'b1);
//       labeled: assert #0 (a);
//       #1;
//       $finish;
//     end
//   endmodule

module {
  talos.sv.symbol.definition @s0.assertion_control_zero_overhead <{definition_kind = 0 : i32, hierarchical_name = "assertion_control_zero_overhead", name = "assertion_control_zero_overhead", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> {
    }
    talos.sv.symbol.instance @s3.assertion_control_zero_overhead <{hierarchical_name = "assertion_control_zero_overhead", is_uninstantiated = false, name = "assertion_control_zero_overhead", node_id = 3 : i64, referenced_path = "assertion_control_zero_overhead", referenced_symbol = @s0.assertion_control_zero_overhead}> {
      talos.sv.symbol.instance_body @s4.assertion_control_zero_overhead <{hierarchical_name = "assertion_control_zero_overhead", name = "assertion_control_zero_overhead", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.statement_block @s5.labeled <{block_kind = 0 : i32, hierarchical_name = "assertion_control_zero_overhead.labeled", name = "labeled", node_id = 5 : i64}> {
        }
        talos.sv.symbol.variable @s30.a <{hierarchical_name = "assertion_control_zero_overhead.a", lifetime = 1 : i32, name = "a", node_id = 30 : i64, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "assertion_control_zero_overhead", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.list <{node_id = 8 : i64}> {
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = false, is_final = false, node_id = 9 : i64}> {
                talos.sv.expression.integer_literal <{constant_value = "1'b1", node_id = 10 : i64, semantic_type = !talos.ranged_packed_array<0 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> attributes {is_signed = false} {
                }
                talos.sv.statement.empty <{node_id = 11 : i64}> {
                }
              }
              talos.sv.statement.block <{block_path = "assertion_control_zero_overhead.labeled", block_symbol = @s1.$root::@s3.assertion_control_zero_overhead::@s4.assertion_control_zero_overhead::@s5.labeled, node_id = 12 : i64}> {
                talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 13 : i64}> {
                  talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "assertion_control_zero_overhead.a", referenced_symbol = @s1.$root::@s3.assertion_control_zero_overhead::@s4.assertion_control_zero_overhead::@s30.a, semantic_type = !talos.integral<1, false, true, 0 : 0, logic>}> attributes {is_signed = false} {
                  }
                  talos.sv.statement.empty <{node_id = 15 : i64}> {
                  }
                }
              }
              talos.sv.statement.timed <{node_id = 16 : i64}> {
                talos.sv.timing.delay <{node_id = 17 : i64}> {
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 18 : i64, semantic_type = !talos.integral<32, true, false, 31 : 0, int>}> attributes {is_signed = true} {
                  }
                }
                talos.sv.statement.empty <{node_id = 19 : i64}> {
                }
              }
              talos.sv.statement.expression_statement <{node_id = 20 : i64}> {
                talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$finish", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 21 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_library_cell = "work.assertion_control_zero_overhead", system_scope_path = "assertion_control_zero_overhead", system_scope_symbol = @s1.$root::@s3.assertion_control_zero_overhead::@s4.assertion_control_zero_overhead}> attributes {is_signed = false} {
                }
              }
            }
          }
        }
      }
    }
  }
}

// CHECK-NOT: simulation.assert.enabled
// CHECK-NOT: simulation.assert.action_state
// CHECK: simulation.assert.deferred_enqueue
// CHECK-NOT: simulation.assert.enabled
// CHECK-NOT: simulation.assert.action_state
