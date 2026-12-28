// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 7.7, 13.5.1, 16.4. The call takes the report's own queue.
// The same holds for a dynamic array passed to an imported function
// through an open array handle (35.5.6.1, H.8.6).
// CHECK-LABEL: simulation.func private @unit_2.fork.
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.call @unit_0(%arg0, %arg1)
// CHECK-NOT: simulation.container.clone
// CHECK: simulation.dpi.call "g" {{.*}}!simulation.context(%arg1)
// CHECK-NOT: simulation.container.clone
// CHECK-LABEL: simulation.func private @unit_2(
// CHECK: %[[Q:.*]] = simulation.container.clone
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.spawn {{.*}}(%arg0, %[[Q]],
// CHECK: %[[D:.*]] = simulation.container.clone
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.spawn {{.*}}(%arg0, %[[D]],

!int = !talos.integral<32, true, false, 31 : 0, int>
!q = !talos.queue<!int, 0>
!dyn = !talos.dynarray<!int>
!open = !talos.open_array<!int, false>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 4 : i64, semantic_type = !q}> {}
        talos.sv.symbol.subroutine @f <{hierarchical_name = "top.f", name = "f", node_id = 5 : i64, semantic_type = !talos.subroutine<(!q) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.empty <{node_id = 6 : i64}> {}
          talos.sv.symbol.formal_argument @a <{direction = 0 : i32, hierarchical_name = "top.f.a", name = "a", node_id = 7 : i64, semantic_type = !q}> {}
        }
        talos.sv.symbol.variable @d <{hierarchical_name = "top.d", lifetime = 1 : i32, name = "d", node_id = 16 : i64, semantic_type = !dyn}> {}
        talos.sv.symbol.subroutine @g <{dpi_c_identifier = "g", hierarchical_name = "top.g", is_dpi_import, name = "g", node_id = 17 : i64, semantic_type = !talos.subroutine<(!open) -> !talos.void, false>, subroutine_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.list <{node_id = 18 : i64}> {}
          talos.sv.symbol.formal_argument @b <{direction = 0 : i32, hierarchical_name = "top.g.b", name = "b", node_id = 19 : i64, semantic_type = !open}> {}
        }
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 11 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> {}
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "f", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 14 : i64, referenced_path = "top.f", referenced_symbol = @root::@i::@body::@f, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.q", referenced_symbol = @root::@i::@body::@q, semantic_type = !q}> {}
              }
            }
          }
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 21 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 22 : i64, semantic_type = !int}> {}
            talos.sv.statement.expression_statement <{node_id = 23 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "g", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = false, node_id = 24 : i64, referenced_path = "top.g", referenced_symbol = @root::@i::@body::@g, semantic_type = !talos.void, subroutine_kind = 0 : i32}> {
                talos.sv.expression.named_value <{node_id = 25 : i64, referenced_path = "top.d", referenced_symbol = @root::@i::@body::@d, semantic_type = !dyn}> {}
              }
            }
          }
        }
      }
    }
  }
}
