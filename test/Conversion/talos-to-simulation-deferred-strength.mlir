// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// IEEE 1800-2023 16.4, 20.4.3, 21.2.1.4. The report needs the strength of
// each net, including a bit selected from a two-state vector. One call
// formats the text from the first %v to the last, with the %d between them.
// The report formats %t.
// CHECK-LABEL: simulation.func private @unit_0.fork.
// CHECK-NOT: simulation.string.output_format
// CHECK: simulation.bytes.constant "<%s> %t"
// CHECK: simulation.display {{.*}}!simulation.string
// CHECK-LABEL: simulation.func private @unit_0(
// CHECK: %[[FORMAT:.*]] = simulation.bytes.constant "%v %0d %V"
// CHECK: %[[BIT:.*]] = simulation.net.read %[[NET:arg[0-9]+]]
// CHECK: %[[INDEX:.*]] = simulation.ref.load
// CHECK: simulation.net.extract {{.*}}!simulation.net<i1>
// CHECK: %[[TEXT:.*]] = simulation.string.output_format %arg0(%[[FORMAT]], %[[BIT]], %[[NET]], %[[INDEX]],
// CHECK-NOT: simulation.string.output_format
// CHECK: simulation.assert.deferred_enqueue
// CHECK: simulation.spawn {{.*}}(%arg0, %[[TEXT]],

!int = !talos.integral<32, true, false, 31 : 0, int>
!logic = !talos.integral<1, false, true, 0 : 0, logic>
!bit = !talos.integral<1, false, false, 0 : 0, bit>
!pair = !talos.ranged_packed_array<1 : 0 x !bit>
module attributes {coverage.language_version = 2023 : i32} {
  talos.sv.symbol.definition @top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @root <{hierarchical_name = "$root", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.instance @i <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 2 : i64, referenced_path = "top", referenced_symbol = @top}> {
      talos.sv.symbol.instance_body @body <{hierarchical_name = "top", name = "top", node_id = 3 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64, vpi_scope_kind = 32 : i32} {
        talos.sv.symbol.net @n <{hierarchical_name = "top.n", is_implicit = false, name = "n", net_kind = 8 : i32, node_id = 4 : i64, semantic_type = !logic}> {}
        talos.sv.symbol.net @v <{hierarchical_name = "top.v", is_implicit = false, name = "v", net_kind = 1 : i32, node_id = 5 : i64, semantic_type = !pair}> {}
        talos.sv.symbol.variable @idx <{hierarchical_name = "top.idx", lifetime = 1 : i32, name = "idx", node_id = 6 : i64, semantic_type = !int}> {}
        talos.sv.symbol.procedural_block @p <{hierarchical_name = "top", node_id = 10 : i64, procedure_kind = 0 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.immediate_assertion <{assertion_kind = 0 : i32, has_fail_action = false, has_pass_action = true, is_deferred = true, is_final = false, node_id = 11 : i64}> {
            talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 12 : i64, semantic_type = !int}> {}
            talos.sv.statement.expression_statement <{node_id = 13 : i64}> {
              talos.sv.expression.call <{argument_count = 5 : i64, callee_name = "$display", constraint_restrictions = [], defaulted_arguments = array<i64: 0, 0, 0, 0, 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_super_class = false, is_system_call = true, node_id = 14 : i64, semantic_type = !talos.void, subroutine_kind = 1 : i32, system_scope_path = "top", system_scope_symbol = @root::@i::@body}> {
                talos.sv.expression.string_literal <{constant_value = "<%v %0d %V> %t", node_id = 15 : i64, semantic_type = !talos.ranged_packed_array<111 : 0 x !bit>}> {}
                talos.sv.expression.hierarchical_value <{node_id = 16 : i64, referenced_path = "top.n", referenced_symbol = @root::@i::@body::@n, semantic_type = !logic}> {}
                talos.sv.expression.named_value <{node_id = 20 : i64, referenced_path = "top.idx", referenced_symbol = @root::@i::@body::@idx, semantic_type = !int}> {}
                talos.sv.expression.element_select <{node_id = 17 : i64, semantic_type = !bit}> {
                  talos.sv.expression.named_value <{node_id = 18 : i64, referenced_path = "top.v", referenced_symbol = @root::@i::@body::@v, semantic_type = !pair}> {}
                  talos.sv.expression.named_value <{node_id = 19 : i64, referenced_path = "top.idx", referenced_symbol = @root::@i::@body::@idx, semantic_type = !int}> {}
                }
                talos.sv.expression.named_value <{node_id = 21 : i64, referenced_path = "top.idx", referenced_symbol = @root::@i::@body::@idx, semantic_type = !int}> {}
              }
            }
          }
        }
      }
    }
  }
}
