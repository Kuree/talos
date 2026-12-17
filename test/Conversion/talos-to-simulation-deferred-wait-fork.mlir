// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

//   initial begin
//     assert #0 (ok) else $info;
//     wait fork;
//   end
//
// IEEE 1800-2023 9.6.1, 16.4.2: a wait fork flushes the pending deferred
// reports only if it suspends the process, which depends on its children. The
// runtime decides that and flushes its own queue; the lowering does not advance
// the process's epoch after the wait.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.suspend.children to ^[[RESUMED:bb[0-9]+]]
// CHECK-NEXT: ^[[RESUMED]]:
// CHECK-NEXT: simulation.return

module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {
  }
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
    }
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.ok <{hierarchical_name = "top.ok", lifetime = 1 : i32, name = "ok", node_id = 5 : i64, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> {
        }
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.block <{node_id = 7 : i64}> {
            talos.sv.statement.list <{node_id = 8 : i64}> {
              talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = true, has_pass_action = false, is_deferred = true, is_final = false, node_id = 9 : i64}> {
                talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.ok", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.ok, semantic_type = !talos.integral<1, false, false, 0 : 0, bit>}> attributes {is_signed = false} {
                }
                talos.sv.statement.expression_statement <{node_id = 11 : i64}> {
                  talos.sv.expression.call <{argument_count = 0 : i64, callee_name = "$info", constraint_restrictions = [], defaulted_arguments = array<i64>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 12 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                  }
                }
              }
              talos.sv.statement.wait_fork <{node_id = 13 : i64}> {
              }
            }
          }
        }
      }
    }
  }
}
