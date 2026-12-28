// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// assert #0 (1) $display((v = 7), $sformatf("%0t", 7));
// Both expressions go in the process. The assignment returns a constant,
// and the format reads $timeformat (IEEE 1800-2023 11.3.6, 16.4, 20.4.3).
// CHECK-LABEL: simulation.func private @unit_0.fork.
// CHECK-NOT: simulation.ref.store
// CHECK-NOT: simulation.string.output_format
// CHECK: simulation.display
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: simulation.ref.store %[[SEVEN:[a-z0-9_]+]] to
// CHECK: %[[TEXT:.*]] = simulation.string.output_format
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.spawn {{.*}}(%arg0, %[[SEVEN]], %[[TEXT]],

!int = !talos.integral<32, true, false, 31 : 0, int>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @v <{hierarchical_name = "top.v", lifetime = 1 : i32, name = "v", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 5 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 6 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 7 : i64, semantic_type = !int}> {}
            talos.sv.statement.expression_statement <{node_id = 8 : i64}> {
              talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 9 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @root::@i::@body}> {
                talos.sv.expression.assignment <{assignment_kind = 0 : i32, node_id = 10 : i64, semantic_type = !int}> {
                  talos.sv.expression.named_value <{node_id = 11 : i64, referenced_path = "top.v", referenced_symbol = @root::@i::@body::@v, semantic_type = !int}> {}
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> {}
                }
                talos.sv.expression.call <{argument_count = 2 : i64, callee_name = "$sformatf", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 13 : i64, semantic_type = !talos.string, subroutine_kind = 0 : i32, system_scope_path = "top", system_scope_symbol = @root::@i::@body}> {
                  talos.sv.expression.string_literal <{constant_value = "%0t", node_id = 14 : i64, semantic_type = !talos.ranged_packed_array<23 : 0 x !talos.integral<1, false, false, 0 : 0, bit>>}> {}
                  talos.sv.expression.integer_literal <{constant_value = "7", is_declared_unsized = true, node_id = 15 : i64, semantic_type = !int}> {}
                }
              }
            }
          }
        }
      }
    }
  }
}
