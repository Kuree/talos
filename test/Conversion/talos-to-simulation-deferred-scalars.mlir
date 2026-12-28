// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.4. All reads precede the enqueue. Both spawns carry
// one struct with the packed values of any width and the real value, and
// the action recovers each value from it.
// CHECK-LABEL: simulation.func private @unit_0.fork.
// CHECK: simulation.aggregate.extract %arg1[0]
// CHECK: simulation.aggregate.extract %arg1[1]
// CHECK: simulation.aggregate.extract %arg1[2]
// CHECK: simulation.aggregate.extract %arg1[3]
// CHECK: simulation.display
// CHECK: simulation.spawn {{.*}} : !simulation.context, !simulation.unpacked_struct<
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[X:.*]] = simulation.ref.load
// CHECK: %[[Y:.*]] = simulation.ref.load
// CHECK: %[[P:.*]] = simulation.ref.load
// CHECK: %[[R:.*]] = simulation.ref.load
// CHECK: simulation.assert.deferred_enqueue
// CHECK: %[[ALL:.*]] = simulation.aggregate.construct {{.*}}%[[X]], %[[Y]], %[[P]], %[[R]]
// CHECK: simulation.spawn {{.*}}(%arg0, %[[ALL]],

!logic = !talos.integral<1, false, true, 0 : 0, logic>
!word = !talos.ranged_packed_array<15 : 0 x !logic>
!int = !talos.integral<32, true, false, 31 : 0, int>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.variable @x <{hierarchical_name = "top.x", lifetime = 1 : i32, name = "x", node_id = 4 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @y <{hierarchical_name = "top.y", lifetime = 1 : i32, name = "y", node_id = 5 : i64, semantic_type = !int}> {}
        talos.sv.symbol.variable @w <{hierarchical_name = "top.w", lifetime = 1 : i32, name = "w", node_id = 6 : i64, semantic_type = !word}> {}
        talos.sv.symbol.variable @r <{hierarchical_name = "top.r", lifetime = 1 : i32, name = "r", node_id = 7 : i64, semantic_type = !talos.real}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 11 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> {}
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.call <{argument_count = 4 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @root::@i::@body}> {
                talos.sv.expression.named_value <{node_id = 15 : i64, referenced_path = "top.x", referenced_symbol = @root::@i::@body::@x, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 16 : i64, referenced_path = "top.y", referenced_symbol = @root::@i::@body::@y, semantic_type = !int}> {}
                talos.sv.expression.named_value <{node_id = 17 : i64, referenced_path = "top.w", referenced_symbol = @root::@i::@body::@w, semantic_type = !word}> {}
                talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.r", referenced_symbol = @root::@i::@body::@r, semantic_type = !talos.real}> {}
              }
            }
          }
        }
      }
    }
  }
}
