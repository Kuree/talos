// RUN: talos-opt %s --canonicalize | FileCheck %s

// The first report goes to the wait that the spawn arms, the second to
// the caller's wait (4.9.2). Only the third repeats a report.
// CHECK: simulation.observer.managed_read
// CHECK: simulation.spawn
// CHECK: simulation.observer.managed_read
// CHECK-NOT: simulation.observer.managed_read
// CHECK: simulation.suspend.change
!ctx = !simulation.context

module {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.start"
    simulation.code_unit.decl 2 in 0 fork hierarchy "top.inner"
    simulation.func @start(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                           %q: !simulation.queue<i32, 0> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.observer.reads_begin %ctx
      simulation.observer.reads_begin %ctx
      %w = simulation.managed.watch container_size %q : !simulation.queue<i32, 0>
      simulation.observer.managed_read %ctx, %w
      %p = simulation.spawn @inner(%ctx) : !ctx -> !simulation.process
      simulation.observer.managed_read %ctx, %w
      simulation.observer.managed_read %ctx, %w
      %empty = simulation.managed.watch.null
      simulation.suspend.change %empty to ^end {simulation.reports_managed_reads} : !simulation.managed_watch
    ^end:
      simulation.return
    }
    simulation.func private @inner(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, internal}>
        attributes {schedule.prime_on_spawn} {
      %empty = simulation.managed.watch.null
      simulation.suspend.change %empty to ^end {simulation.reports_managed_reads} : !simulation.managed_watch
    ^end:
      simulation.return
    }
  }
}
