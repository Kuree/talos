// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(\
// RUN:   talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' \
// RUN:   | FileCheck %s

// The source and the wait share a capture just before the reservation.
// Move the copies after the capture and before the wait's seed. A copy
// after the wait cannot redirect it (15.5.5.1, 18.14.1).
!ctx = !simulation.context
!ref = !simulation.ref<!simulation.event>
!proc = !simulation.process
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.event design
    simulation.storage.decl 1 in 0 : !simulation.event design
    simulation.storage.decl 2 in 0 : !simulation.event design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 port_output hierarchy "sink"
    simulation.code_unit.decl 3 in 0 port_input hierarchy "source"
    simulation.code_unit.decl 4 in 0 initial hierarchy "wait"

    // CHECK-LABEL: simulation.func @root
    // CHECK: %[[X:.*]] = simulation.context.storage
    // CHECK-NEXT: %[[S:.*]] = simulation.context.storage
    // CHECK-NEXT: simulation.spawn @source({{.*}}, %[[X]], %[[S]])
    // CHECK-NEXT: simulation.spawn @sink
    // CHECK-NEXT: simulation.random.reserve_source
    // CHECK-NEXT: simulation.spawn @wait({{.*}}, %[[X]])
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @sink(%ctx) : !ctx -> !proc
      %x = simulation.context.storage %ctx[1] : !ref
      simulation.random.reserve_source %ctx <{source = 4 : i64}>
          : (!ctx) -> ()
      %c = simulation.spawn @wait(%ctx, %x) : !ctx, !ref -> !proc
      %src = simulation.context.storage %ctx[0] : !ref
      %b = simulation.spawn @source(%ctx, %x, %src)
          : !ctx, !ref, !ref -> !proc
      simulation.return
    }
    simulation.func @sink(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 10 : i32, code_unit_id = 2 : i64}> {
      %src = simulation.context.storage %ctx[1] : !ref
      %dst = simulation.context.storage %ctx[2] : !ref
      %e = simulation.ref.load %src : !ref -> !simulation.event
      simulation.ref.store %e to %dst : !simulation.event, !ref
      simulation.return
    }
    simulation.func @source(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %dst: !ref {simulation.capture_kind = 1 : i32},
        %src: !ref {simulation.capture_kind = 1 : i32})
        <{entry_kind = 9 : i32, code_unit_id = 3 : i64}> {
      %e = simulation.ref.load %src : !ref -> !simulation.event
      simulation.ref.store %e to %dst : !simulation.event, !ref
      simulation.return
    }
    simulation.func @wait(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !ref {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %dst = simulation.context.storage %ctx[2] : !ref
      %e = simulation.ref.load %dst : !ref -> !simulation.event
      simulation.suspend.event %e to ^done
    ^done:
      simulation.return
    }
  }
}
