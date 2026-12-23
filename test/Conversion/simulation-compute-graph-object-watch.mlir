// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// A process that waits for a change of a queue, as the one of a queue port, is
// not woken by a store to a variable. It copies the queue to another variable
// and must not look like a process that triggers itself.

module {
  // CHECK: simulation.design @copy <{
  // CHECK-SAME: #schedule.effect<effect = watch, resource = object, target = unknown
  // CHECK-NOT: kind = sensitivity
  // CHECK: simulation.scope.decl 0
  simulation.design @copy {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.queue<i32, 0> design
    simulation.storage.decl 1 in 0 : !simulation.queue<i32, 0> design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.port"

    simulation.func @port(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %from = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.queue<i32, 0>>
      %to = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.queue<i32, 0>>
      cf.br ^run
    ^run:
      %queue = simulation.ref.load %from : !simulation.ref<!simulation.queue<i32, 0>> -> !simulation.queue<i32, 0>
      simulation.ref.store %queue to %to : !simulation.queue<i32, 0>, !simulation.ref<!simulation.queue<i32, 0>>
      %watch = simulation.managed.watch container_size %queue : !simulation.queue<i32, 0>
      simulation.suspend.any %from, %watch edges [0, 0] to ^run : !simulation.ref<!simulation.queue<i32, 0>>, !simulation.managed_watch
    }
  }
}
