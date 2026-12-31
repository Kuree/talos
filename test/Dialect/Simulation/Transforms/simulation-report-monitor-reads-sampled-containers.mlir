// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: a $sampled read of a container, aggregate
// holding a container, or scalar/packed aggregate (directly, on a branch, or
// in a callee) watches its live source and reports live container watches
// unconditionally before simulation.monitor.changed.

!c = !simulation.context
!m = !simulation.assoc_array<i32, i32, true, false>
!q = !simulation.queue<i32, 0>
!d = !simulation.dynamic_array<i32>
!sm = !simulation.unpacked_struct<[#simulation.field<name = "m", type = !m, ordinal = 0, packedOffset = 0>, #simulation.field<name = "k", type = i32, ordinal = 1, packedOffset = 0>]>
!aq = !simulation.unpacked_array<0 : 1 x !q>
!tu = !simulation.unpacked_union<fields = [#simulation.field<name = "q", type = !q, ordinal = 0, packedOffset = 0>, #simulation.field<name = "v", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>
!l129 = !simulation.logic<129>
!pa = !simulation.packed_array<3 : 0 x !simulation.logic<33>>
!ps = !simulation.packed_struct<[#simulation.field<name = "hi", type = i64, ordinal = 0, packedOffset = 65>, #simulation.field<name = "lo", type = i65, ordinal = 1, packedOffset = 0>]>
!pu = !simulation.packed_union<fields = [#simulation.field<name = "a", type = !simulation.logic<64>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !simulation.logic<64>, ordinal = 1, packedOffset = 0>], isTagged = false>
!run = !simulation.observer<i1>

simulation.design @sampled_containers {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !m design
  simulation.storage.decl 1 in 0 : !q design
  simulation.storage.decl 2 in 0 : !d design
  simulation.storage.decl 3 in 0 : !sm design
  simulation.storage.decl 4 in 0 : !aq design
  simulation.storage.decl 5 in 0 : !tu design
  simulation.storage.decl 6 in 0 : i32 design
  simulation.storage.decl 7 in 0 : !l129 design
  simulation.storage.decl 8 in 0 : !pa design
  simulation.storage.decl 9 in 0 : !ps design
  simulation.storage.decl 10 in 0 : !pu design
  simulation.storage.decl 11 in 0 : i1 design
  simulation.code_unit.decl 1 in 0 fork hierarchy "mon" <{internal}>
  simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>
  simulation.code_unit.decl 3 in 0 function hierarchy "helper"

  simulation.func private @reads(%c: !c {simulation.capture_kind = 0 : i32}) -> i1 <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 16 : i32, internal}> attributes {simulation.observer_result = 1 : i32} {
    %t = arith.constant true
    simulation.return %t : i1
  }
  // CHECK-LABEL: simulation.func private @helper
  // CHECK-NOT: simulation.monitor.read
  simulation.func private @helper(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %r0 = simulation.context.storage %c[0] : !simulation.ref<!m>
    %r1 = simulation.context.storage %c[1] : !simulation.ref<!q>
    %r2 = simulation.context.storage %c[2] : !simulation.ref<!d>
    %r3 = simulation.context.storage %c[3] : !simulation.ref<!sm>
    %r4 = simulation.context.storage %c[4] : !simulation.ref<!aq>
    %r5 = simulation.context.storage %c[5] : !simulation.ref<!tu>
    %r6 = simulation.context.storage %c[6] : !simulation.ref<i32>
    %r7 = simulation.context.storage %c[7] : !simulation.ref<!l129>
    %r8 = simulation.context.storage %c[8] : !simulation.ref<!pa>
    %r9 = simulation.context.storage %c[9] : !simulation.ref<!ps>
    %r10 = simulation.context.storage %c[10] : !simulation.ref<!pu>
    %v0 = simulation.assert.sampled_read %c from %r0 : (!c, !simulation.ref<!m>) -> !m
    %v1 = simulation.assert.sampled_read %c from %r1 : (!c, !simulation.ref<!q>) -> !q
    %v2 = simulation.assert.sampled_read %c from %r2 : (!c, !simulation.ref<!d>) -> !d
    %v3 = simulation.assert.sampled_read %c from %r3 : (!c, !simulation.ref<!sm>) -> !sm
    %v4 = simulation.assert.sampled_read %c from %r4 : (!c, !simulation.ref<!aq>) -> !aq
    %v5 = simulation.assert.sampled_read %c from %r5 : (!c, !simulation.ref<!tu>) -> !tu
    %v6 = simulation.assert.sampled_read %c from %r6 : (!c, !simulation.ref<i32>) -> i32
    %v7 = simulation.assert.sampled_read %c from %r7 : (!c, !simulation.ref<!l129>) -> !l129
    %v8 = simulation.assert.sampled_read %c from %r8 : (!c, !simulation.ref<!pa>) -> !pa
    %v9 = simulation.assert.sampled_read %c from %r9 : (!c, !simulation.ref<!ps>) -> !ps
    %v10 = simulation.assert.sampled_read %c from %r10 : (!c, !simulation.ref<!pu>) -> !pu
    simulation.return %v6 : i32
  }
  // CHECK-LABEL: simulation.func private @mon
  // CHECK: ^bb{{[0-9]+}}:
  // CHECK: simulation.observer.reads_begin
  // CHECK: ^bb{{[0-9]+}}(%{{.*}}: i32):
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.assoc_array<i32, i32, true, false>>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.queue<i32, 0>>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.dynamic_array<i32>>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.unpacked_struct<
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.queue<i32, 0>>>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.unpacked_union<
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<i32>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.logic<129>>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<33>>>
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.packed_struct<
  // CHECK: simulation.monitor.read sampled %{{.*}} : !simulation.ref<!simulation.packed_union<
  // CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.assoc_array<i32, i32, true, false>>
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.queue<i32, 0>>
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: simulation.ref.load %{{.*}} : !simulation.ref<!simulation.dynamic_array<i32>>
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: simulation.ref.subelement %{{.*}}{{\[\[0\]\]}} : !simulation.ref<!simulation.unpacked_struct<
  // CHECK-NEXT: simulation.ref.load
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: simulation.ref.subelement %{{.*}}{{\[\[0\]\]}} : !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.queue<i32, 0>>>
  // CHECK-NEXT: simulation.ref.load
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: simulation.ref.subelement %{{.*}}{{\[\[1\]\]}} : !simulation.ref<!simulation.unpacked_array<0 : 1 x !simulation.queue<i32, 0>>>
  // CHECK-NEXT: simulation.ref.load
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: simulation.ref.subelement %{{.*}}{{\[\[0\]\]}} : !simulation.ref<!simulation.unpacked_union<
  // CHECK-NEXT: simulation.ref.load
  // CHECK-NEXT: simulation.managed.watch container_size
  // CHECK-NEXT: simulation.observer.managed_read
  // CHECK: %[[Z:.*]] = arith.constant 0 : i64
  // CHECK-NEXT: simulation.monitor.read sampled %[[Z]] : i64
  // CHECK-NEXT: simulation.monitor.changed
  // CHECK: simulation.managed.watch.null
  // CHECK: simulation.observer.bind @reads
  simulation.func private @mon(%c: !c {simulation.capture_kind = 0 : i32}, %sw: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64}) <{code_unit_id = 1 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32, internal}> attributes {simulation.persistent_monitor} {
    %f = arith.constant false
    %z = arith.constant 0 : i32
    cf.br ^l
  ^l:
    %cur = simulation.monitor.current
    cf.cond_br %cur, ^e, ^d
  ^e:
    %cond = simulation.ref.load %sw : !simulation.ref<i1> -> i1
    cf.cond_br %cond, ^t, ^j(%z : i32)
  ^t:
    %r = simulation.call @helper(%c) : (!c) -> i32
    cf.br ^j(%r : i32)
  ^j(%res: i32):
    %ch = simulation.monitor.changed
    %o = simulation.observer.bind @reads values(%sw : !simulation.ref<i1>) captures 0 : !run
    simulation.suspend.observe %o, %f conditions 0 edges [0] indices [-1] to ^l <{resume_region = 16 : i32}> : !run, i1
  ^d:
    simulation.return
  }
}
