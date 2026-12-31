// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Mixed always_comb / always_latch / always @* ring with whole-container
// snapshot and case-equality recheck (IEEE 1800-2023 4.7, 9.2.2.3, 9.4.2.2).
// CHECK-LABEL: simulation.design @mixed_ring
// CHECK: simulation.func @b
// CHECK: cf.br ^[[REARM:bb[0-9]+]]
// CHECK: simulation.container.clone
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_after = [@c, @a]
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK: simulation.container.equal case
// CHECK: ^[[REARM]]:
// CHECK-NEXT: simulation.suspend.any
// CHECK-NOT: schedule.exchange_countdown
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @mixed_ring {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : !q design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always hierarchy "t.b"
    simulation.code_unit.decl 2 in 0 always_latch hierarchy "t.c"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.a"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @c(%ctx) : !simulation.context -> !simulation.process
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^wait
    ^wait:
      simulation.suspend.any %en, %qa edges [0, 0] to ^body {schedule.top_level_wildcard_wait} : !simulation.ref<i1>, !qref
    ^body:
      %h0 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h0, %c0, %v4 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^wait
    }
    simulation.func @c(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 2 : i64}> {
      %qb = simulation.context.storage %ctx[1] : !qref
      %qc = simulation.context.storage %ctx[2] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v6 = arith.constant 6 : i8
      %v15 = arith.constant 15 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qc : !qref -> !q
      simulation.container.write %h0, %c0, %v6 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qc : !qref -> !q
      simulation.container.write %h1, %c0, %v15 : (!q, i64, i8) -> ()
      cf.br ^wait
    ^wait:
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qc = simulation.context.storage %ctx[2] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^wait
    ^wait:
      %wc = simulation.managed.watch element %qc element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wc, %qc edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Dynamic arrays of f32/f64 with container.size guards and conditional repeated
// writes, plus string-keyed associative arrays with container.clone +
// assoc.set_default and 96-bit four-state elements.
// CHECK-LABEL: simulation.design @da_real_and_assoc_whole
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK-NOT: schedule.exchange_countdown
!da = !simulation.dynamic_array<f32>
!daref = !simulation.ref<!da>
!aa = !simulation.assoc_array<!simulation.string, !simulation.logic<96>, false, false>
!aaref = !simulation.ref<!aa>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @da_real_and_assoc_whole {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !da design
    simulation.storage.decl 1 in 0 : !aa design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %da = simulation.context.storage %ctx[0] : !daref
      %aa = simulation.context.storage %ctx[1] : !aaref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %f1 = arith.constant 1.0 : f32
      %f2 = arith.constant -0.0 : f32
      cf.br ^body
    ^body:
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^do, ^wait
    ^do:
      %h0 = simulation.ref.load %da : !daref -> !da
      %sz = simulation.container.size %h0 : (!da) -> i64
      %ok = arith.cmpi ugt, %sz, %c0 : i64
      cf.cond_br %ok, ^w, ^wait
    ^w:
      simulation.container.write %h0, %c0, %f1 : (!da, i64, f32) -> ()
      simulation.container.write %h0, %c0, %f2 : (!da, i64, f32) -> ()
      cf.br ^wait
    ^wait:
      %wa = simulation.managed.watch element %aa element [1, 0, 96, 107] : !aaref
      simulation.suspend.any %en, %wa, %aa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !aaref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %da = simulation.context.storage %ctx[0] : !daref
      %aa = simulation.context.storage %ctx[1] : !aaref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %v4 = simulation.logic.constant 4 : i96, 0 : i96 : !simulation.logic<96>
      %v0 = simulation.logic.constant 0 : i96, 0 : i96 : !simulation.logic<96>
      %v13 = simulation.logic.constant 13 : i96, 0 : i96 : !simulation.logic<96>
      cf.br ^body
    ^body:
      %k = simulation.string.literal "k"
      %priv = simulation.assoc.create <{alignment = 1 : i64, bit_width = 96 : i64, element_flags = #simulation.element_flags<four_state>, element_kind = #simulation.element_kind<logic>, key_kind = #simulation.assoc_key_kind<string>, key_width = 0 : i64, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 2 : i64, value_size = 12 : i64}> : () -> !aa
      simulation.assoc.write %priv, %k, %v4 : (!aa, !simulation.string, !simulation.logic<96>) -> ()
      simulation.assoc.set_default %priv, %v0 : (!aa, !simulation.logic<96>) -> ()
      %cur = simulation.ref.load %aa : !aaref -> !aa
      %cl = simulation.container.clone %priv, %cur <{owned}> : (!aa, !aa) -> !aa
      simulation.ref.store %cl to %aa : !aa, !aaref
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h = simulation.ref.load %aa : !aaref -> !aa
      simulation.assoc.write %h, %k, %v13 : (!aa, !simulation.string, !simulation.logic<96>) -> ()
      cf.br ^wait
    ^wait:
      %wd = simulation.managed.watch element %da element [0, 0, 32] : !daref
      simulation.suspend.any %en, %wd, %da edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !daref
    }
  }
}

// -----

// Unpacked aggregate queue elements watched through suspend.observe keep
// observer.bind and managed.watch inside the re-arm block after suspend.delay.
// CHECK-LABEL: simulation.design @observe_unpacked_aggregate
// CHECK: simulation.container.clone
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK: simulation.container.equal case
// CHECK: simulation.observer.bind
// CHECK: simulation.suspend.observe
// CHECK-NOT: schedule.exchange_countdown
!u = !simulation.unpacked_union<fields = [#simulation.field<name = "data", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "other", type = !simulation.logic<160>, ordinal = 1, packedOffset = 0>], isTagged = false>
!uq = !simulation.queue<!u, 0>
!uqref = !simulation.ref<!uq>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @observe_unpacked_aggregate {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !uq design
    simulation.storage.decl 1 in 0 : !uq design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.eval_a"
    simulation.code_unit.decl 4 in 0 observer hierarchy "t.eval_b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @eval_a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !uqref {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.ref.load %ref : !uqref -> !uq
      %mw = simulation.managed.watch container_size %q : !uq
      simulation.observer.managed_read %ctx, %mw
      %true = arith.constant true
      simulation.return %true : i1
    }
    simulation.func private @eval_b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !uqref {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> {
      %q = simulation.ref.load %ref : !uqref -> !uq
      %mw = simulation.managed.watch container_size %q : !uq
      simulation.observer.managed_read %ctx, %mw
      %true = arith.constant true
      simulation.return %true : i1
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !uqref
      %qb = simulation.context.storage %ctx[1] : !uqref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %false = arith.constant false
      %v2 = simulation.logic.constant 2 : i160, 0 : i160 : !simulation.logic<160>
      %v11 = simulation.logic.constant 11 : i160, 0 : i160 : !simulation.logic<160>
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qa : !uqref -> !uq
      %e0 = simulation.container.read %h0, %c0 : (!uq, i64) -> !u
      %u0 = simulation.aggregate.insert %v2 into %e0[0] : (!u, !simulation.logic<160>) -> !u
      simulation.container.write %h0, %c0, %u0 : (!uq, i64, !u) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qa : !uqref -> !uq
      %e1 = simulation.container.read %h1, %c0 : (!uq, i64) -> !u
      %u1 = simulation.aggregate.insert %v11 into %e1[0] : (!u, !simulation.logic<160>) -> !u
      simulation.container.write %h1, %c0, %u1 : (!uq, i64, !u) -> ()
      cf.br ^wait
    ^wait:
      %hb = simulation.ref.load %qb : !uqref -> !uq
      %mw = simulation.managed.watch container_size %hb : !uq
      %obs = simulation.observer.bind @eval_a values(%qb, %qb, %mw, %en : !uqref, !uqref, !simulation.managed_watch, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !uqref
      %qb = simulation.context.storage %ctx[1] : !uqref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %false = arith.constant false
      %v4 = simulation.logic.constant 4 : i160, 0 : i160 : !simulation.logic<160>
      %v13 = simulation.logic.constant 13 : i160, 0 : i160 : !simulation.logic<160>
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qb : !uqref -> !uq
      %e0 = simulation.container.read %h0, %c0 : (!uq, i64) -> !u
      %u0 = simulation.aggregate.insert %v4 into %e0[0] : (!u, !simulation.logic<160>) -> !u
      simulation.container.write %h0, %c0, %u0 : (!uq, i64, !u) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qb : !uqref -> !uq
      %e1 = simulation.container.read %h1, %c0 : (!uq, i64) -> !u
      %u1 = simulation.aggregate.insert %v13 into %e1[0] : (!u, !simulation.logic<160>) -> !u
      simulation.container.write %h1, %c0, %u1 : (!uq, i64, !u) -> ()
      cf.br ^wait
    ^wait:
      %ha = simulation.ref.load %qa : !uqref -> !uq
      %mw = simulation.managed.watch container_size %ha : !uq
      %obs = simulation.observer.bind @eval_b values(%qa, %qa, %mw, %en : !uqref, !uqref, !simulation.managed_watch, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
  }
}

// -----

// Packed structs (>128-bit 2-state), packed unions (64-bit 4-state), packed
// arrays (<64-bit 2-state), f64 dynamic arrays, int-keyed associative arrays,
// and an armed always @* (schedule.armed_combinational).
// CHECK-LABEL: simulation.design @packed_aggregates_and_armed_star
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK-NOT: schedule.exchange_countdown
!ps = !simulation.packed_struct<[
  #simulation.field<name = "lo", type = i64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "hi", type = i96, ordinal = 1, packedOffset = 64>
]>
!pu = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = !simulation.logic<64>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !simulation.logic<64>, ordinal = 1, packedOffset = 0>
], isTagged = false>
!pa = !simulation.packed_array<3 : 0 x i1>
!qps = !simulation.queue<!ps, 0>
!qpsref = !simulation.ref<!qps>
!daf64 = !simulation.dynamic_array<f64>
!daf64ref = !simulation.ref<!daf64>
!aapu = !simulation.assoc_array<i32, !pu, true, false>
!aapuref = !simulation.ref<!aapu>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @packed_aggregates_and_armed_star {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !qps design
    simulation.storage.decl 1 in 0 : !daf64 design
    simulation.storage.decl 2 in 0 : !aapu design
    simulation.storage.decl 3 in 0 : !pa design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.b_armed"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b_armed(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qpsref
      %d = simulation.context.storage %ctx[1] : !daf64ref
      %aa = simulation.context.storage %ctx[2] : !aapuref
      %pa = simulation.context.storage %ctx[3] : !simulation.ref<!pa>
      %en = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = arith.constant 1 : i160
      %v2 = arith.constant 2 : i160
      %f1 = arith.constant 1.0 : f64
      %f2 = arith.constant -0.0 : f64
      cf.br ^body
    ^body:
      %p1 = simulation.packed.unflatten %v1 : (i160) -> !ps
      %hq = simulation.ref.load %q : !qpsref -> !qps
      simulation.container.write %hq, %c0, %p1 : (!qps, i64, !ps) -> ()
      %hd = simulation.ref.load %d : !daf64ref -> !daf64
      simulation.container.write %hd, %c0, %f1 : (!daf64, i64, f64) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %p2 = simulation.packed.unflatten %v2 : (i160) -> !ps
      %hq1 = simulation.ref.load %q : !qpsref -> !qps
      simulation.container.write %hq1, %c0, %p2 : (!qps, i64, !ps) -> ()
      %hd1 = simulation.ref.load %d : !daf64ref -> !daf64
      simulation.container.write %hd1, %c0, %f2 : (!daf64, i64, f64) -> ()
      cf.br ^wait
    ^wait:
      %wa = simulation.managed.watch element %aa element [0, 0, 64] : !aapuref
      simulation.suspend.any %en, %pa, %wa, %aa edges [0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.ref<!pa>, !simulation.managed_watch, !aapuref
    }
    simulation.func @b_armed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {schedule.armed_combinational} {
      %q = simulation.context.storage %ctx[0] : !qpsref
      %d = simulation.context.storage %ctx[1] : !daf64ref
      %aa = simulation.context.storage %ctx[2] : !aapuref
      %pa = simulation.context.storage %ctx[3] : !simulation.ref<!pa>
      %en = simulation.context.storage %ctx[4] : !simulation.ref<i1>
      %arm = simulation.context.storage %ctx[5] : !simulation.ref<i1>
      %k0 = arith.constant 0 : i32
      %l1 = simulation.logic.constant 1 : i64, 0 : i64 : !simulation.logic<64>
      %l2 = simulation.logic.constant 2 : i64, 0 : i64 : !simulation.logic<64>
      %pa1 = arith.constant 1 : i4
      %pa2 = arith.constant 2 : i4
      cf.br ^body
    ^wait:
      simulation.suspend.any %en, %q, %d, %arm edges [0, 0, 0, 0] to ^body {schedule.top_level_wildcard_wait} : !simulation.ref<i1>, !qpsref, !daf64ref, !simulation.ref<i1>
    ^body:
      %g = simulation.ref.load %arm {schedule.arming_guard} : !simulation.ref<i1> -> i1
      cf.cond_br %g, ^run, ^wait
    ^run:
      %u1 = simulation.packed.unflatten %l1 : (!simulation.logic<64>) -> !pu
      %ha = simulation.ref.load %aa : !aapuref -> !aapu
      simulation.assoc.write %ha, %k0, %u1 : (!aapu, i32, !pu) -> ()
      %pv1 = simulation.packed.unflatten %pa1 : (i4) -> !pa
      simulation.ref.store %pv1 to %pa : !pa, !simulation.ref<!pa>
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %u2 = simulation.packed.unflatten %l2 : (!simulation.logic<64>) -> !pu
      %ha1 = simulation.ref.load %aa : !aapuref -> !aapu
      simulation.assoc.write %ha1, %k0, %u2 : (!aapu, i32, !pu) -> ()
      %pv2 = simulation.packed.unflatten %pa2 : (i4) -> !pa
      simulation.ref.store %pv2 to %pa : !pa, !simulation.ref<!pa>
      cf.br ^wait
    }
  }
}

// -----

// Unpacked array (>128-bit 2-state) and unpacked struct (64-bit 2-state +
// 65..128-bit 4-state) container elements watched via suspend.observe.
// CHECK-LABEL: simulation.design @observe_unpacked_array_and_struct
// CHECK: simulation.container.clone
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK: simulation.container.equal case
// CHECK: simulation.observer.bind
// CHECK: simulation.suspend.observe
// CHECK-NOT: schedule.exchange_countdown
!ua = !simulation.unpacked_array<0 : 1 x i160>
!us = !simulation.unpacked_struct<[
  #simulation.field<name = "id", type = i64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "val", type = !simulation.logic<96>, ordinal = 1, packedOffset = 0>
]>
!qua = !simulation.queue<!ua, 0>
!quaref = !simulation.ref<!qua>
!qus = !simulation.queue<!us, 0>
!qusref = !simulation.ref<!qus>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @observe_unpacked_array_and_struct {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !qua design
    simulation.storage.decl 1 in 0 : !qus design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.eval_s"
    simulation.code_unit.decl 4 in 0 observer hierarchy "t.eval_a"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @eval_s(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !qusref {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.ref.load %ref : !qusref -> !qus
      %mw = simulation.managed.watch container_size %q : !qus
      simulation.observer.managed_read %ctx, %mw
      %true = arith.constant true
      simulation.return %true : i1
    }
    simulation.func private @eval_a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %ref: !quaref {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> {
      %q = simulation.ref.load %ref : !quaref -> !qua
      %mw = simulation.managed.watch container_size %q : !qua
      simulation.observer.managed_read %ctx, %mw
      %true = arith.constant true
      simulation.return %true : i1
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !quaref
      %qs = simulation.context.storage %ctx[1] : !qusref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %false = arith.constant false
      %v2 = arith.constant 2 : i160
      %v11 = arith.constant 11 : i160
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qa : !quaref -> !qua
      %e0 = simulation.container.read %h0, %c0 : (!qua, i64) -> !ua
      %u0 = simulation.aggregate.insert %v2 into %e0[0] : (!ua, i160) -> !ua
      simulation.container.write %h0, %c0, %u0 : (!qua, i64, !ua) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qa : !quaref -> !qua
      %e1 = simulation.container.read %h1, %c0 : (!qua, i64) -> !ua
      %u1 = simulation.aggregate.insert %v11 into %e1[0] : (!ua, i160) -> !ua
      simulation.container.write %h1, %c0, %u1 : (!qua, i64, !ua) -> ()
      cf.br ^wait
    ^wait:
      %hs = simulation.ref.load %qs : !qusref -> !qus
      %mw = simulation.managed.watch container_size %hs : !qus
      %obs = simulation.observer.bind @eval_s values(%qs, %qs, %mw, %en : !qusref, !qusref, !simulation.managed_watch, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !quaref
      %qs = simulation.context.storage %ctx[1] : !qusref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %false = arith.constant false
      %l4 = simulation.logic.constant 4 : i96, 0 : i96 : !simulation.logic<96>
      %l13 = simulation.logic.constant 13 : i96, 0 : i96 : !simulation.logic<96>
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qs : !qusref -> !qus
      %e0 = simulation.container.read %h0, %c0 : (!qus, i64) -> !us
      %u0 = simulation.aggregate.insert %l4 into %e0[1] : (!us, !simulation.logic<96>) -> !us
      simulation.container.write %h0, %c0, %u0 : (!qus, i64, !us) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^wait
    ^set:
      %h1 = simulation.ref.load %qs : !qusref -> !qus
      %e1 = simulation.container.read %h1, %c0 : (!qus, i64) -> !us
      %u1 = simulation.aggregate.insert %l13 into %e1[1] : (!us, !simulation.logic<96>) -> !us
      simulation.container.write %h1, %c0, %u1 : (!qus, i64, !us) -> ()
      cf.br ^wait
    ^wait:
      %ha = simulation.ref.load %qa : !quaref -> !qua
      %mw = simulation.managed.watch container_size %ha : !qua
      %obs = simulation.observer.bind @eval_a values(%qa, %qa, %mw, %en : !quaref, !quaref, !simulation.managed_watch, !simulation.ref<i1>) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %obs, %false conditions 0 edges [0] indices [-1] to ^body : !simulation.observer<i1>, i1
    }
  }
}
