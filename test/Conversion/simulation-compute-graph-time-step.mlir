// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The bit changes when a time step begins, after the process that asks for it
// has run (IEEE 1800-2023 4.4.2.2). No other signal of the design changes.
!ctx = !simulation.context
!ref = !simulation.ref<i1>
module {
  simulation.design @steps {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "waiter"

    // CHECK: function = @root, block = 0
    // CHECK-NOT: resource = unknown
    // CHECK-SAME: effects = [#schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}deferred = true, {{[^>]*}}>]>
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %step = simulation.context.storage %ctx[0] : !ref
      simulation.time_step.notify %step : !ref
      %p = simulation.spawn @waiter(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @waiter(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %step = simulation.context.storage %ctx[0] : !ref
      %x = simulation.context.storage %ctx[1] : !ref
      simulation.suspend.change %step to ^done : !ref
    ^done:
      %one = arith.constant true
      simulation.ref.store %one to %x : i1, !ref
      simulation.return
    }
  }
}
