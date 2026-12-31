// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: when a monitor evaluates $sampled of a
// container or fixed array indexed by a function call (which runs at
// evaluation and reads live state), the monitor watches the callee's live
// signal without marking it sampled, reports the container's live handle and
// storage as sampled, and reports a nested dynamic view of a fixed array as
// the whole array rather than the transient element subelement.

!ctx = !simulation.context
!queue = !simulation.queue<i32, 0>
!dyn = !simulation.dynamic_array<!simulation.logic<72>>
!map = !simulation.assoc_array<i32, i144, true, false>
!pair = !simulation.unpacked_struct<[
  #simulation.field<name = "f", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "g", type = i32, ordinal = 1, packedOffset = 0>
]>
!arr = !simulation.unpacked_array<0 : 2 x !pair>
!run = !simulation.observer<i1>

module {
  simulation.design @sampled_index_call {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !queue design
    simulation.storage.decl 1 in 0 : !dyn design
    simulation.storage.decl 2 in 0 : !map design
    simulation.storage.decl 3 in 0 : !simulation.string design
    simulation.storage.decl 4 in 0 : !arr design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.storage.decl 6 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "mon" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>
    simulation.code_unit.decl 3 in 0 function hierarchy "idx"
    simulation.code_unit.decl 4 in 0 function hierarchy "helper"

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    // CHECK-LABEL: simulation.func private @idx
    // CHECK-NOT: simulation.monitor.read
    simulation.func private @idx(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %xref = simulation.context.storage %ctx[5] : !simulation.ref<i32>
      %x = simulation.ref.load %xref : !simulation.ref<i32> -> i32
      simulation.return %x : i32
    }

    // CHECK-LABEL: simulation.func private @helper
    // CHECK-NOT: simulation.monitor.read
    simulation.func private @helper(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i144
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %mref = simulation.context.storage %ctx[2] : !simulation.ref<!map>
      %msnap = simulation.assert.sampled_read %ctx from %mref : (!ctx, !simulation.ref<!map>) -> !map
      %i = simulation.call @idx(%ctx) : (!ctx) -> i32
      %v = simulation.assoc.read %msnap, %i : (!map, i32) -> i144
      simulation.return %v : i144
    }

    // CHECK-LABEL: simulation.func private @mon
    // CHECK: simulation.observer.reads_begin
    // CHECK: simulation.monitor.read sampled %arg1 : !simulation.ref<!simulation.queue<i32, 0>>
    // CHECK-NEXT: simulation.assert.sampled_read %arg0 from %arg1
    // CHECK: simulation.monitor.read sampled %arg2 : !simulation.ref<!simulation.dynamic_array<!simulation.logic<72>>>
    // CHECK-NEXT: simulation.assert.sampled_read %arg0 from %arg2
    // CHECK: simulation.monitor.read sampled %arg3 : !simulation.ref<!simulation.string>
    // CHECK-NEXT: simulation.assert.sampled_read %arg0 from %arg3
    // CHECK: simulation.ref.array_element %arg4
    // CHECK-NEXT: simulation.ref.subelement
    // CHECK-NOT: simulation.monitor.read sampled %{{.*}} : !simulation.ref<i32>
    // CHECK-NEXT: simulation.assert.sampled_read %arg0 from
    // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.assoc_array<i32, i144, true, false>>
    // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.unpacked_array<0 : 2 x !simulation.unpacked_struct<
    // CHECK-NOT: simulation.monitor.read sampled %{{.*}} : !simulation.ref<i32>
    // CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.queue<i32, 0>>
    // CHECK-NEXT: simulation.managed.watch container_size
    // CHECK-NEXT: simulation.observer.managed_read
    // CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.dynamic_array<!simulation.logic<72>>>
    // CHECK-NEXT: simulation.managed.watch container_size
    // CHECK-NEXT: simulation.observer.managed_read
    // CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.assoc_array<i32, i144, true, false>>
    // CHECK-NEXT: simulation.managed.watch container_size
    // CHECK-NEXT: simulation.observer.managed_read
    // CHECK: %[[ZERO:.*]] = arith.constant 0 : i64
    // CHECK-NEXT: simulation.monitor.read sampled %[[ZERO]] : i64
    // CHECK-NEXT: simulation.monitor.changed
    // CHECK: %[[XDEP:.*]] = simulation.context.storage %arg0[5] : !simulation.ref<i32>
    // CHECK: %[[NULLW:.*]] = simulation.managed.watch.null
    // CHECK: simulation.observer.bind @reads values({{.*}}%[[XDEP]]{{.*}}%[[NULLW]]
    // CHECK: simulation.suspend.observe {{.*}} {simulation.reports_managed_reads}
    simulation.func private @mon(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %qref: !simulation.ref<!queue> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %dref: !simulation.ref<!dyn> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %sref: !simulation.ref<!simulation.string> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %aref: !simulation.ref<!arr> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
        %sw: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %c0_144 = arith.constant 0 : i144
      cf.br ^loop
    ^loop:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^eval, ^done
    ^eval:
      %qsnap = simulation.assert.sampled_read %ctx from %qref : (!ctx, !simulation.ref<!queue>) -> !queue
      %iq = simulation.call @idx(%ctx) : (!ctx) -> i32
      %iq64 = arith.extsi %iq : i32 to i64
      %qv = simulation.container.read %qsnap, %iq64 : (!queue, i64) -> i32

      %dsnap = simulation.assert.sampled_read %ctx from %dref : (!ctx, !simulation.ref<!dyn>) -> !dyn
      %id = simulation.call @idx(%ctx) : (!ctx) -> i32
      %id64 = arith.extsi %id : i32 to i64
      %dv = simulation.container.read %dsnap, %id64 : (!dyn, i64) -> !simulation.logic<72>

      %ssnap = simulation.assert.sampled_read %ctx from %sref : (!ctx, !simulation.ref<!simulation.string>) -> !simulation.string
      %is = simulation.call @idx(%ctx) : (!ctx) -> i32
      %is64 = arith.extsi %is : i32 to i64
      %sv = simulation.string.getc %ssnap, %is64 : (!simulation.string, i64) -> i8

      %ia = simulation.call @idx(%ctx) : (!ctx) -> i32
      %ia65 = arith.extsi %ia : i32 to i65
      %aelem = simulation.ref.array_element %aref[%ia65] : (!simulation.ref<!arr>, i65) -> !simulation.ref<!pair>
      %afield = simulation.ref.subelement %aelem[[0]] : !simulation.ref<!pair> -> !simulation.ref<i32>
      %av = simulation.assert.sampled_read %ctx from %afield : (!ctx, !simulation.ref<i32>) -> i32

      %cond = simulation.ref.load %sw : !simulation.ref<i1> -> i1
      cf.cond_br %cond, ^then, ^join(%c0_144 : i144)
    ^then:
      %mv = simulation.call @helper(%ctx) : (!ctx) -> i144
      cf.br ^join(%mv : i144)
    ^join(%res: i144):
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%qref, %dref, %sref, %aref, %sw : !simulation.ref<!queue>, !simulation.ref<!dyn>, !simulation.ref<!simulation.string>, !simulation.ref<!arr>, !simulation.ref<i1>) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !run, i1
    ^done:
      simulation.return
    }
  }
}
