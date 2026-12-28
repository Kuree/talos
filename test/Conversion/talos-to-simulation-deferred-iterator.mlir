// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.12.2, 16.4. The selector of q[i] runs at assertion
// evaluation. The iterator in sort() with (item) runs in the action.
// CHECK-LABEL: simulation.func private @unit_0.fork.
// CHECK-NOT: simulation.ref.load {{.*}}!simulation.ref<i32>
// CHECK: simulation.ref.load {{.*}}!simulation.ref<!simulation.queue
// CHECK: simulation.spawn {{.*}} : !simulation.context, i32, !simulation.ref<!simulation.unpacked_array
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[I:.*]] = simulation.ref.load {{.*}}!simulation.ref<i32>
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.spawn {{.*}}(%arg0, %[[I]],

!int = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!int, 0>
!bank = !talos.ranged_unpacked_array<0 : 1 x !q>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 4 : i64, semantic_type = !bank}> {}
        talos.sv.symbol.variable @idx <{hierarchical_name = "top.i", lifetime = 1 : i32, name = "i", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.iterator @item <{array_type = !q, hierarchical_name = "top.item", index_method_name = "index", is_const, name = "item", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 11 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> {}
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "sort", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = true, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, iterator_variable_path = "top.item", iterator_variable_symbol = @root::@i::@body::@item, node_id = 14 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @root::@i::@body}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.item", referenced_symbol = @root::@i::@body::@item, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 16 : i64, semantic_type = !q}> {
                  talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.q", referenced_symbol = @root::@i::@body::@q, semantic_type = !bank}> {}
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.i", referenced_symbol = @root::@i::@body::@idx, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
