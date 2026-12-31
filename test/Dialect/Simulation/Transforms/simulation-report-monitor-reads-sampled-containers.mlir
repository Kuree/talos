// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: a $sampled read of a container, an aggregate
// holding a container, or a scalar/packed aggregate (directly, on a branch, or
// in a callee) watches its live source and reports its live container watches
// unconditionally before simulation.monitor.changed.

!ctx = !simulation.context
!map = !simulation.assoc_array<i32, i32, true, false>
!queue = !simulation.queue<i32, 0>
!dyn = !simulation.dynamic_array<i32>
!struct_map = !simulation.unpacked_struct<[
  #simulation.field<name = "m", type = !map, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "k", type = i32, ordinal = 1, packedOffset = 0>
]>
!arr_queue = !simulation.unpacked_array<0 : 1 x !queue>
!tagged_union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "q", type = !queue, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "v", type = i32, ordinal = 1, packedOffset = 0>
], isTagged = true>
!packed_arr = !simulation.packed_array<3 : 0 x !simulation.logic<33>>
!packed_st = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = i64, ordinal = 0, packedOffset = 65>,
  #simulation.field<name = "lo", type = i65, ordinal = 1, packedOffset = 0>
]>
!packed_un = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = !simulation.logic<64>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !simulation.logic<64>, ordinal = 1, packedOffset = 0>
], isTagged = false>
!run = !simulation.observer<i1>

module {
  simulation.design @sampled_containers {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !map design
    simulation.storage.decl 1 in 0 : !queue design
    simulation.storage.decl 2 in 0 : !dyn design
    simulation.storage.decl 3 in 0 : !struct_map design
    simulation.storage.decl 4 in 0 : !arr_queue design
    simulation.storage.decl 5 in 0 : !tagged_union design
    simulation.storage.decl 6 in 0 : i32 design
    simulation.storage.decl 7 in 0 : !simulation.logic<129> design
    simulation.storage.decl 8 in 0 : !packed_arr design
    simulation.storage.decl 9 in 0 : !packed_st design
    simulation.storage.decl 10 in 0 : !packed_un design
    simulation.storage.decl 11 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "mon" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>
    simulation.code_unit.decl 3 in 0 function hierarchy "helper"

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    // CHECK-LABEL: simulation.func private @helper
    // CHECK-NOT: simulation.monitor.read
    simulation.func private @helper(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %mref = simulation.context.storage %ctx[0] : !simulation.ref<!map>
      %qref = simulation.context.storage %ctx[1] : !simulation.ref<!queue>
      %dref = simulation.context.storage %ctx[2] : !simulation.ref<!dyn>
      %sref = simulation.context.storage %ctx[3] : !simulation.ref<!struct_map>
      %aref = simulation.context.storage %ctx[4] : !simulation.ref<!arr_queue>
      %uref = simulation.context.storage %ctx[5] : !simulation.ref<!tagged_union>
      %v6 = simulation.context.storage %ctx[6] : !simulation.ref<i32>
      %v7 = simulation.context.storage %ctx[7] : !simulation.ref<!simulation.logic<129>>
      %v8 = simulation.context.storage %ctx[8] : !simulation.ref<!packed_arr>
      %v9 = simulation.context.storage %ctx[9] : !simulation.ref<!packed_st>
      %v10 = simulation.context.storage %ctx[10] : !simulation.ref<!packed_un>
      %m = simulation.assert.sampled_read %ctx from %mref : (!ctx, !simulation.ref<!map>) -> !map
      %q = simulation.assert.sampled_read %ctx from %qref : (!ctx, !simulation.ref<!queue>) -> !queue
      %d = simulation.assert.sampled_read %ctx from %dref : (!ctx, !simulation.ref<!dyn>) -> !dyn
      %s = simulation.assert.sampled_read %ctx from %sref : (!ctx, !simulation.ref<!struct_map>) -> !struct_map
      %a = simulation.assert.sampled_read %ctx from %aref : (!ctx, !simulation.ref<!arr_queue>) -> !arr_queue
      %u = simulation.assert.sampled_read %ctx from %uref : (!ctx, !simulation.ref<!tagged_union>) -> !tagged_union
      %x6 = simulation.assert.sampled_read %ctx from %v6 : (!ctx, !simulation.ref<i32>) -> i32
      %x7 = simulation.assert.sampled_read %ctx from %v7 : (!ctx, !simulation.ref<!simulation.logic<129>>) -> !simulation.logic<129>
      %x8 = simulation.assert.sampled_read %ctx from %v8 : (!ctx, !simulation.ref<!packed_arr>) -> !packed_arr
      %x9 = simulation.assert.sampled_read %ctx from %v9 : (!ctx, !simulation.ref<!packed_st>) -> !packed_st
      %x10 = simulation.assert.sampled_read %ctx from %v10 : (!ctx, !simulation.ref<!packed_un>) -> !packed_un
      simulation.return %x6 : i32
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
    // CHECK: %[[ZERO:.*]] = arith.constant 0 : i64
    // CHECK-NEXT: simulation.monitor.read sampled %[[ZERO]] : i64
    // CHECK-NEXT: simulation.monitor.changed
    // CHECK: simulation.managed.watch.null
    // CHECK: simulation.observer.bind @reads
    simulation.func private @mon(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %sw: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %c0 = arith.constant 0 : i32
      cf.br ^loop
    ^loop:
      %cur = simulation.monitor.current
      cf.cond_br %cur, ^eval, ^done
    ^eval:
      %cond = simulation.ref.load %sw : !simulation.ref<i1> -> i1
      cf.cond_br %cond, ^then, ^join(%c0 : i32)
    ^then:
      %r = simulation.call @helper(%ctx) : (!ctx) -> i32
      cf.br ^join(%r : i32)
    ^join(%res: i32):
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%sw : !simulation.ref<i1>) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !run, i1
    ^done:
      simulation.return
    }
  }
}
