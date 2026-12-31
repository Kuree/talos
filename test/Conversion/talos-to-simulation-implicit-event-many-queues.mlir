// RUN: talos-opt %s '--lower-talos-to-sim=opt-level=0' | FileCheck %s

// module top; int q[65][$];
//   always @* q[1].delete();
// endmodule
// IEEE 1800-2023 9.4.2.2: the contents of every queue are waited for, however
// many queues the variable holds. In-place container mutations notify the
// owning variable, so @* waits on the whole array in O(1) without a loop.

// CHECK-LABEL: simulation.func private @unit_0(
// CHECK-SAME: %[[Q:[a-z0-9]+]]: !simulation.ref<!simulation.unpacked_array<0 : 64 x !simulation.queue<i32, 0>>>
// CHECK-NOT: simulation.managed.watch container_size
// CHECK-NOT: simulation.suspend.observe
// CHECK: simulation.suspend.change %[[Q]] to ^bb2
// CHECK: %[[EPOCH:.+]] = simulation.container.mutation_serial
// CHECK: simulation.container.delete
// CHECK: simulation.container.notify_owner %{{.+}} since %[[EPOCH]]

!int = !talos.integral<32, true, false, 31 : 0, int>
module {
  talos.sv.symbol.definition @s0.top <{definition_kind = 0 : i32, hierarchical_name = "top", name = "top", node_id = 0 : i64}> {}
  talos.sv.symbol.root @s1.$root <{hierarchical_name = "\\$root ", name = "$root", node_id = 1 : i64}> {
    talos.sv.symbol.compilation_unit @s2 <{hierarchical_name = "$unit", node_id = 2 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {}
    talos.sv.symbol.instance @s3.top <{hierarchical_name = "top", is_uninstantiated = false, name = "top", node_id = 3 : i64, referenced_path = "top", referenced_symbol = @s0.top}> {
      talos.sv.symbol.instance_body @s4.top <{hierarchical_name = "top", name = "top", node_id = 4 : i64}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
        talos.sv.symbol.variable @s5.q <{hierarchical_name = "top.q", lifetime = 1 : i32, name = "q", node_id = 5 : i64, semantic_type = !talos.ranged_unpacked_array<0 : 64 x !talos.queue<!int, 0>>}> {}
        talos.sv.symbol.procedural_block @s6 <{hierarchical_name = "top", node_id = 6 : i64, procedure_kind = 2 : i32}> attributes {time_precision_fs = 1000000 : i64, time_unit_fs = 1000000 : i64} {
          talos.sv.statement.timed <{node_id = 7 : i64}> {
            talos.sv.timing.implicit_event <{node_id = 8 : i64}> {}
            talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
              talos.sv.expression.call <{argument_count = 1 : i64, callee_name = "delete", constraint_restrictions = [], defaulted_arguments = array<i64: 0>, has_inline_constraints = false, has_iterator_expression = false, has_output_arguments = false, has_this_class = false, is_builtin_method, is_super_class = false, is_system_call = true, node_id = 10 : i64, semantic_type = !talos.void, subroutine_kind = 0 : i32, system_library_cell = "work.top", system_scope_path = "top", system_scope_symbol = @s1.$root::@s3.top::@s4.top}> attributes {is_signed = false} {
                talos.sv.expression.element_select <{node_id = 11 : i64, semantic_type = !talos.queue<!int, 0>}> attributes {is_signed = false} {
                  talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.q", referenced_symbol = @s1.$root::@s3.top::@s4.top::@s5.q, semantic_type = !talos.ranged_unpacked_array<0 : 64 x !talos.queue<!int, 0>>}> attributes {is_signed = false} {}
                  talos.sv.expression.integer_literal <{constant_value = "1", is_declared_unsized = true, node_id = 13 : i64, semantic_type = !int}> attributes {is_signed = true} {}
                }
              }
            }
          }
        }
      }
    }
  }
}
