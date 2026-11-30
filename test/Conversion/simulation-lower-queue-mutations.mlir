// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// Source queue mutations are covered at the unit-lowering boundary. Runtime
// tests separately exercise ring ordering and the declared maximum-index
// bound, while backend tests cover native and bytecode op lowering.

!int = !talos.integral<32, true, false, 31 : 0, int>
!queue = !talos.queue<!int, 1>

module {
  simulation.design @queue_mutations {
    simulation.code_unit.decl 9700001 in 0 function
        hierarchy "top.queue_mutations"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 1>
        design hierarchy "top.queue"

    // CHECK-LABEL: simulation.func @mutate
    // push_back appends at the current size.
    // CHECK: %[[BACK_SIZE:.*]] = simulation.container.size
    // CHECK: simulation.container.write {{.*}}, %[[BACK_SIZE]], {{.*}}
    // Bounded push_front drops the last element when the queue is full before
    // inserting at zero. This differs from an explicit insert on a full queue,
    // which remains ignored by the runtime.
    // CHECK: %[[FRONT_VALUE:.*]] = arith.constant 5 : i32
    // CHECK-NEXT: %[[FRONT_SIZE:.*]] = simulation.container.size
    // CHECK-NEXT: %[[CAPACITY:.*]] = arith.constant 2 : i64
    // CHECK-NEXT: %[[FULL:.*]] = arith.cmpi uge, %[[FRONT_SIZE]], %[[CAPACITY]]
    // CHECK-NEXT: cf.cond_br %[[FULL]]
    // CHECK: %[[ONE:.*]] = arith.constant 1 : i64
    // CHECK-NEXT: %[[LAST:.*]] = arith.subi %[[FRONT_SIZE]], %[[ONE]]
    // CHECK-NEXT: simulation.queue.delete {{.*}}[%[[LAST]]]
    // CHECK-NEXT: cf.br
    // CHECK: %[[FRONT_ZERO:.*]] = arith.constant 0 : i64
    // CHECK-NEXT: simulation.queue.insert %[[FRONT_VALUE]] into {{.*}}[%[[FRONT_ZERO]]]
    // insert and indexed delete preserve the explicit source index.
    // CHECK: %[[INSERT_INDEX:.*]] = arith.constant 1 : i32
    // CHECK: %[[INSERT_INDEX64:.*]] = arith.extsi %[[INSERT_INDEX]] : i32 to i64
    // CHECK: simulation.queue.insert {{.*}} into {{.*}}[%[[INSERT_INDEX64]]]
    // CHECK: %[[DELETE_INDEX:.*]] = arith.constant 1 : i32
    // CHECK: %[[DELETE_INDEX64:.*]] = arith.extsi %[[DELETE_INDEX]] : i32 to i64
    // CHECK: simulation.queue.delete {{.*}}[%[[DELETE_INDEX64]]]
    // A no-argument delete clears the whole queue.
    // CHECK: simulation.container.delete
    simulation.func @mutate(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32},
        %queue: !simulation.ref<!simulation.queue<i32, 1>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{
          entry_kind = 8 : i32,
          code_unit_id = 9700001 : i64
        }> attributes {
          simulation.bindings = [
            #simulation.argument_binding<path = "top.queue", argument = 1,
                kind = direct, copyOut = false>
          ],
          simulation.void_function
        } {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.call <{
            argument_count = 2 : i64, callee_name = "push_back",
            constraint_restrictions = [], has_inline_constraints = false,
            has_iterator_expression = false, has_output_arguments = false,
            has_this_class = false, is_super_class = false,
            is_system_call = true, node_id = 2 : i64,
            semantic_type = !talos.void, subroutine_kind = 0 : i32,
            system_library_cell = "work.top",
            system_scope_path = "top"}> {
          talos.sv.expression.named_value <{
              node_id = 3 : i64, referenced_path = "top.queue",
              referenced_symbol = @queue, semantic_type = !queue}> {
          }
          talos.sv.expression.integer_literal <{
              node_id = 4 : i64, constant_value = "4",
              semantic_type = !int}> {
          }
        }
      }
      talos.sv.statement.expression_statement <{node_id = 5 : i64}> {
        talos.sv.expression.call <{
            argument_count = 2 : i64, callee_name = "push_front",
            constraint_restrictions = [], has_inline_constraints = false,
            has_iterator_expression = false, has_output_arguments = false,
            has_this_class = false, is_super_class = false,
            is_system_call = true, node_id = 6 : i64,
            semantic_type = !talos.void, subroutine_kind = 0 : i32,
            system_library_cell = "work.top",
            system_scope_path = "top"}> {
          talos.sv.expression.named_value <{
              node_id = 7 : i64, referenced_path = "top.queue",
              referenced_symbol = @queue, semantic_type = !queue}> {
          }
          talos.sv.expression.integer_literal <{
              node_id = 8 : i64, constant_value = "5",
              semantic_type = !int}> {
          }
        }
      }
      talos.sv.statement.expression_statement <{node_id = 9 : i64}> {
        talos.sv.expression.call <{
            argument_count = 3 : i64, callee_name = "insert",
            constraint_restrictions = [], has_inline_constraints = false,
            has_iterator_expression = false, has_output_arguments = false,
            has_this_class = false, is_super_class = false,
            is_system_call = true, node_id = 10 : i64,
            semantic_type = !talos.void, subroutine_kind = 0 : i32,
            system_library_cell = "work.top",
            system_scope_path = "top"}> {
          talos.sv.expression.named_value <{
              node_id = 11 : i64, referenced_path = "top.queue",
              referenced_symbol = @queue, semantic_type = !queue}> {
          }
          talos.sv.expression.integer_literal <{
              node_id = 12 : i64, constant_value = "1",
              semantic_type = !int}> {
          }
          talos.sv.expression.integer_literal <{
              node_id = 13 : i64, constant_value = "6",
              semantic_type = !int}> {
          }
        }
      }
      talos.sv.statement.expression_statement <{
          node_id = 14 : i64}> {
        talos.sv.expression.call <{
            argument_count = 2 : i64, callee_name = "delete",
            constraint_restrictions = [], has_inline_constraints = false,
            has_iterator_expression = false, has_output_arguments = false,
            has_this_class = false, is_super_class = false,
            is_system_call = true, node_id = 15 : i64,
            semantic_type = !talos.void, subroutine_kind = 0 : i32,
            system_library_cell = "work.top",
            system_scope_path = "top"}> {
          talos.sv.expression.named_value <{
              node_id = 16 : i64, referenced_path = "top.queue",
              referenced_symbol = @queue, semantic_type = !queue}> {
          }
          talos.sv.expression.integer_literal <{
              node_id = 17 : i64, constant_value = "1",
              semantic_type = !int}> {
          }
        }
      }
      talos.sv.statement.expression_statement <{
          node_id = 18 : i64}> {
        talos.sv.expression.call <{
            argument_count = 1 : i64, callee_name = "delete",
            constraint_restrictions = [], has_inline_constraints = false,
            has_iterator_expression = false, has_output_arguments = false,
            has_this_class = false, is_super_class = false,
            is_system_call = true, node_id = 19 : i64,
            semantic_type = !talos.void, subroutine_kind = 0 : i32,
            system_library_cell = "work.top",
            system_scope_path = "top"}> {
          talos.sv.expression.named_value <{
              node_id = 20 : i64, referenced_path = "top.queue",
              referenced_symbol = @queue, semantic_type = !queue}> {
          }
        }
      }
      simulation.return
    }
  }
}
