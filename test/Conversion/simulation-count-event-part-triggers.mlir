// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-materialize-triggered-states{closed-events=true}))' | FileCheck %s

// A ref port can name a part of a variable (IEEE 1800-2023 23.3.3.2). @block
// reads x.triggered and y[1].triggered, where x is s.b and y is s.r, member 2 of
// s. It waits for the triggers of s.b and s.r[1], but not for those of s.r[0].
// Nothing assigns the events, so the pass declares them: s.b is event 0, s.r[1]
// event 1 and s.r[0] event 2.

// CHECK-LABEL: simulation.design @part
// CHECK: simulation.storage.decl [[#ID_R1:]] in 0 : i32 design {{.*}}"__talos_event_count.1"
// CHECK: simulation.storage.decl [[#ID_B:]] in 0 : i32 design {{.*}}"__talos_event_count.0"
// CHECK-LABEL: simulation.func @root(
// CHECK: %[[REF_B:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}1]]
// CHECK-NEXT: %[[EVENT_B:.*]] = simulation.context.event %{{.*}}[0]
// CHECK-NEXT: simulation.ref.store %[[EVENT_B]] to %[[REF_B]]
// CHECK-NEXT: %[[REF_R0:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}2, 0]]
// CHECK-NEXT: %[[EVENT_R0:.*]] = simulation.context.event %{{.*}}[2]
// CHECK-NEXT: simulation.ref.store %[[EVENT_R0]] to %[[REF_R0]]
// CHECK-NEXT: %[[REF_R1:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}2, 1]]
// CHECK-NEXT: %[[EVENT_R1:.*]] = simulation.context.event %{{.*}}[1]
// CHECK-NEXT: simulation.ref.store %[[EVENT_R1]] to %[[REF_R1]]
// CHECK-LABEL: simulation.func @block(
// CHECK-SAME: %[[COUNT_B:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#ID_B]]
// CHECK-SAME: %[[COUNT_R1:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#ID_R1]]
// CHECK-NOT: simulation.managed.watch
// CHECK: simulation.suspend.any %{{[^,]*}}, %[[COUNT_B]], %[[COUNT_R1]] edges
// CHECK-LABEL: simulation.func @trigger(
// CHECK-SAME: %[[R1:[^ ]*]]: !simulation.event {{{[^}]*}}simulation.descriptor_id = 1 : i64}
// CHECK-SAME: %[[B:[^ ]*]]: !simulation.event {{{[^}]*}}simulation.descriptor_id = 0 : i64}
// CHECK-SAME: %[[R0:[^ ]*]]: !simulation.event {{{[^}]*}}simulation.descriptor_id = 2 : i64}
// CHECK-SAME: %[[ADD_R1:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#ID_R1]]
// CHECK-SAME: %[[ADD_B:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#ID_B]]
// CHECK: simulation.event.trigger %[[R1]]
// CHECK: simulation.ref.store %{{.*}} to %[[ADD_R1]]
// CHECK: simulation.event.trigger %[[B]]
// CHECK: simulation.ref.store %{{.*}} to %[[ADD_B]]
// CHECK: simulation.event.trigger %[[R0]]
// CHECK-NEXT: simulation.return
!c = !simulation.context
!e = !simulation.event
!w = !simulation.managed_watch
!row = !simulation.unpacked_array<0 : 1 x !e>
!struct = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !e, ordinal = 1, packedOffset = 0>,
  #simulation.field<name = "r", type = !row, ordinal = 2, packedOffset = 0>]>
!q = !simulation.ref<i1>
!h = !simulation.ref<!e>
!r = !simulation.ref<!row>
!s = !simulation.ref<!struct>
module {
  simulation.design @part {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !struct design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 initial hierarchy "t.trigger"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %q = simulation.context.storage %ctx[0] : !q
      %s = simulation.context.storage %ctx[1] : !s
      %b = simulation.ref.subelement %s[[1]] : !s -> !h
      %e0 = simulation.event.create
      simulation.ref.store %e0 to %b : !e, !h
      %r0 = simulation.ref.subelement %s[[2, 0]] : !s -> !h
      %e1 = simulation.event.create
      simulation.ref.store %e1 to %r0 : !e, !h
      %r1 = simulation.ref.subelement %s[[2, 1]] : !s -> !h
      %e2 = simulation.event.create
      simulation.ref.store %e2 to %r1 : !e, !h
      %r = simulation.ref.subelement %s[[2]] : !s -> !r
      %p0 = simulation.spawn @block(%ctx, %q, %b, %r) : !c, !q, !h, !r -> !simulation.process
      %p1 = simulation.spawn @trigger(%ctx, %s) : !c, !s -> !simulation.process
      simulation.return
    }
    simulation.func @block(%ctx: !c {simulation.capture_kind = 0 : i32}, %q: !q {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %x: !h {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64, simulation.descriptor_root_type = !struct, simulation.descriptor_indices = array<i64: 1>, simulation.descriptor_aggregate_type = !e, simulation.descriptor_low = 32 : i64}, %y: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64, simulation.descriptor_root_type = !struct, simulation.descriptor_indices = array<i64: 2>, simulation.descriptor_aggregate_type = !row, simulation.descriptor_low = 96 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %e0 = simulation.ref.load %x : !h -> !e
      %w0 = simulation.managed.watch event %e0 : !e
      %y1 = simulation.ref.subelement %y[[1]] : !r -> !h
      %e1 = simulation.ref.load %y1 : !h -> !e
      %w1 = simulation.managed.watch event %e1 : !e
      %o = simulation.observer.bind @resume values(%q, %x, %w0, %y1, %w1 : !q, !h, !w, !h, !w) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @trigger(%ctx: !c {simulation.capture_kind = 0 : i32}, %s: !s {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %r1 = simulation.ref.subelement %s[[2, 1]] : !s -> !h
      %e2 = simulation.ref.load %r1 : !h -> !e
      simulation.event.trigger %e2 nonblocking = false
      %b = simulation.ref.subelement %s[[1]] : !s -> !h
      %e0 = simulation.ref.load %b : !h -> !e
      simulation.event.trigger %e0 nonblocking = false
      %r0 = simulation.ref.subelement %s[[2, 0]] : !s -> !h
      %e1 = simulation.ref.load %r0 : !h -> !e
      simulation.event.trigger %e1 nonblocking = false
      simulation.return
    }
    simulation.func @resume(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}

// -----

// A process assigns s.a, and u.k shares its bits with the event u.e, so the
// block waits for both handles too, and a trigger is compared with what they
// refer to at that time.
// CHECK-LABEL: simulation.design @member
// CHECK: simulation.storage.decl [[#U:]] in 0 : i32 design {{.*}}"__talos_event_count.storage.1.0.0"
// CHECK: simulation.storage.decl [[#S:]] in 0 : i32 design {{.*}}"__talos_event_count.storage.0.0"
// CHECK-LABEL: simulation.func @block(
// CHECK-SAME: %[[A:[^ ]*]]: !simulation.ref<!simulation.event>
// CHECK-SAME: %[[E:[^ ]*]]: !simulation.ref<!simulation.event>
// CHECK-SAME: %[[COUNT_S:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#S]]
// CHECK-SAME: %[[COUNT_U:[^ ]*]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = [[#U]]
// CHECK: simulation.suspend.any %[[A]], %[[E]], %[[COUNT_S]], %[[COUNT_U]] edges
// CHECK-LABEL: simulation.func @trigger(
// CHECK: simulation.event.trigger %[[EVENT:.*]] nonblocking
// CHECK: %[[REF_A:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}0]]
// CHECK-NEXT: %[[NOW_A:.*]] = simulation.ref.load %[[REF_A]]
// CHECK-NEXT: simulation.event.equal %[[EVENT]], %[[NOW_A]]
// CHECK: %[[REF_E:.*]] = simulation.ref.subelement %{{.*}}{{\[\[}}0, 0]]
// CHECK-NEXT: %[[NOW_E:.*]] = simulation.ref.load %[[REF_E]]
// CHECK-NEXT: simulation.event.equal %[[EVENT]], %[[NOW_E]]
!c = !simulation.context
!e = !simulation.event
!w = !simulation.managed_watch
!struct = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = !e, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !e, ordinal = 1, packedOffset = 0>]>
!union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "e", type = !e, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "k", type = i64, ordinal = 1, packedOffset = 0>], isTagged = false>
!outer = !simulation.unpacked_struct<[
  #simulation.field<name = "u", type = !union, ordinal = 0, packedOffset = 0>]>
!h = !simulation.ref<!e>
!s = !simulation.ref<!struct>
!u = !simulation.ref<!outer>
module {
  simulation.design @member {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !struct design
    simulation.storage.decl 1 in 0 : !outer design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.block"
    simulation.code_unit.decl 2 in 0 initial hierarchy "t.trigger"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.block.resume"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %s = simulation.context.storage %ctx[0] : !s
      %a = simulation.ref.subelement %s[[0]] : !s -> !h
      %e0 = simulation.event.create
      simulation.ref.store %e0 to %a : !e, !h
      %u = simulation.context.storage %ctx[1] : !u
      %e = simulation.ref.subelement %u[[0, 0]] : !u -> !h
      %e1 = simulation.event.create
      simulation.ref.store %e1 to %e : !e, !h
      %p0 = simulation.spawn @block(%ctx, %a, %e) : !c, !h, !h -> !simulation.process
      %p1 = simulation.spawn @trigger(%ctx, %s, %u) : !c, !s, !u -> !simulation.process
      simulation.return
    }
    simulation.func @block(%ctx: !c {simulation.capture_kind = 0 : i32}, %a: !h {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, simulation.descriptor_root_type = !struct, simulation.descriptor_indices = array<i64: 0>, simulation.descriptor_aggregate_type = !e, simulation.descriptor_low = 0 : i64}, %e: !h {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64, simulation.descriptor_root_type = !outer, simulation.descriptor_indices = array<i64: 0, 0>, simulation.descriptor_aggregate_type = !e, simulation.descriptor_low = 0 : i64}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      cf.br ^body
    ^body:
      %e0 = simulation.ref.load %a : !h -> !e
      %w0 = simulation.managed.watch event %e0 : !e
      %e1 = simulation.ref.load %e : !h -> !e
      %w1 = simulation.managed.watch event %e1 : !e
      %o = simulation.observer.bind @resume values(%a, %w0, %e, %w1 : !h, !w, !h, !w) captures 0 direct converted 0 : !simulation.observer<i1>
      %no = arith.constant false
      simulation.suspend.observe %o, %no conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @trigger(%ctx: !c {simulation.capture_kind = 0 : i32}, %s: !s {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %u: !u {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %b = simulation.ref.subelement %s[[1]] : !s -> !h
      %eb = simulation.ref.load %b : !h -> !e
      %a = simulation.ref.subelement %s[[0]] : !s -> !h
      simulation.ref.store %eb to %a : !e, !h
      %k = simulation.ref.subelement %u[[0, 1]] : !u -> !simulation.ref<i64>
      %zero = arith.constant 0 : i64
      simulation.ref.store %zero to %k : i64, !simulation.ref<i64>
      simulation.event.trigger %eb nonblocking = false
      simulation.return
    }
    simulation.func @resume(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %yes = arith.constant true
      simulation.return %yes : i1
    }
  }
}
