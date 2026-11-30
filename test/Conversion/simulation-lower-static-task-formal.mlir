// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// A static task formal has both a value argument for each invocation and a
// descriptor-backed shared location.  After copy-in, semantic reads and writes
// must consistently use the descriptor rather than the temporary local.

!int = !talos.integral<32, true, false, 31 : 0, int>

module {
  simulation.design @static_task_formal {
    simulation.code_unit.decl 9400001 in 0 task
        hierarchy "top.mutate"
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 static
        hierarchy "top.mutate.value"

    // CHECK-LABEL: simulation.func @mutate
    // CHECK: %[[LOCAL:.*]] = simulation.ref.alloc %arg1
    // CHECK: %[[COPY_IN:.*]] = simulation.ref.load %[[LOCAL]]
    // CHECK: simulation.ref.store %[[COPY_IN]] to %arg2
    // CHECK: %[[NINE:.*]] = arith.constant 9 : i32
    // CHECK: simulation.ref.store %[[NINE]] to %arg2
    // CHECK-NOT: simulation.ref.store %[[NINE]] to %[[LOCAL]]
    // CHECK: simulation.return
    simulation.func @mutate(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32},
        %input: i32
            {simulation.capture_kind = 1 : i32},
        %shared: !simulation.ref<i32>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64})
        <{
          entry_kind = 12 : i32,
          code_unit_id = 9400001 : i64
        }> attributes {
          simulation.bindings = [
            #simulation.argument_binding<path = "top.mutate.value",
                argument = 1, kind = formal_local, copyOut = false>,
            #simulation.argument_binding<path = "top.mutate.value",
                argument = 2, kind = direct, copyOut = false>
          ]
        } {
      talos.sv.statement.expression_statement <{node_id = 1 : i64}> {
        talos.sv.expression.assignment <{
            node_id = 2 : i64, assignment_kind = 0 : i32,
            semantic_type = !int}> {
          talos.sv.expression.named_value <{
              node_id = 3 : i64, referenced_path = "top.mutate.value",
              referenced_symbol = @value, semantic_type = !int}> {
          }
          talos.sv.expression.integer_literal <{
              node_id = 4 : i64, constant_value = "9",
              semantic_type = !int}> {
          }
        }
      }
      simulation.return
    }
  }
}
