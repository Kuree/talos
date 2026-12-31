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
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!q = !simulation.queue<i8, 0>
!qr = !simulation.ref<!q>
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
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %b = simulation.spawn @b(%c) : !c -> !p
      %k = simulation.spawn @c(%c) : !c -> !p
      %a = simulation.spawn @a(%c) : !c -> !p
      simulation.return
    }
    simulation.func @b(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %c[0] : !qr
      %qb = simulation.context.storage %c[1] : !qr
      %en = simulation.context.storage %c[3] : !r1
      %z = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^w
    ^w:
      simulation.suspend.any %en, %qa edges [0, 0] to ^b {schedule.top_level_wildcard_wait} : !r1, !qr
    ^b:
      %h = simulation.ref.load %qb : !qr -> !q
      simulation.container.write %h, %z, %v4 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^w
    ^s:
      simulation.container.write %h, %z, %v13 : (!q, i64, i8) -> ()
      cf.br ^w
    }
    simulation.func @c(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 2 : i64}> {
      %qb = simulation.context.storage %c[1] : !qr
      %qc = simulation.context.storage %c[2] : !qr
      %en = simulation.context.storage %c[3] : !r1
      %z = arith.constant 0 : i64
      %v6 = arith.constant 6 : i8
      %v15 = arith.constant 15 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qc : !qr -> !q
      simulation.container.write %h, %z, %v6 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^w
    ^s:
      simulation.container.write %h, %z, %v15 : (!q, i64, i8) -> ()
      cf.br ^w
    ^w:
      simulation.suspend.any %en, %qb edges [0, 0] to ^b : !r1, !qr
    }
    simulation.func @a(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %qa = simulation.context.storage %c[0] : !qr
      %qc = simulation.context.storage %c[2] : !qr
      %en = simulation.context.storage %c[3] : !r1
      %z = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qa : !qr -> !q
      simulation.container.write %h, %z, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^w
    ^s:
      simulation.container.write %h, %z, %v11 : (!q, i64, i8) -> ()
      cf.br ^w
    ^w:
      simulation.suspend.any %en, %qc edges [0, 0] to ^b : !r1, !qr
    }
  }
}

// -----

// Dynamic arrays (f32 with size guard, f64), string-keyed logic<96> assoc
// array (create/set_default/owned clone), int-keyed packed-union<logic<64>>
// assoc array, packed-struct<i64,i96> queue, packed-array<4xi1>, and armed @*.
// CHECK-LABEL: simulation.design @containers_and_armed
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK-NOT: schedule.exchange_countdown
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!w = !simulation.managed_watch
!l64 = !simulation.logic<64>
!l96 = !simulation.logic<96>
!da32 = !simulation.dynamic_array<f32>
!da64 = !simulation.dynamic_array<f64>
!aas = !simulation.assoc_array<!simulation.string, !l96, false, false>
!ps = !simulation.packed_struct<[#simulation.field<name = "lo", type = i64, ordinal = 0, packedOffset = 0>, #simulation.field<name = "hi", type = i96, ordinal = 1, packedOffset = 64>]>
!pu = !simulation.packed_union<fields = [#simulation.field<name = "a", type = !l64, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !l64, ordinal = 1, packedOffset = 0>], isTagged = false>
!pa = !simulation.packed_array<3 : 0 x i1>
!qps = !simulation.queue<!ps, 0>
!aai = !simulation.assoc_array<i32, !pu, true, false>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @containers_and_armed {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !da32 design
    simulation.storage.decl 1 in 0 : !aas design
    simulation.storage.decl 2 in 0 : !qps design
    simulation.storage.decl 3 in 0 : !da64 design
    simulation.storage.decl 4 in 0 : !aai design
    simulation.storage.decl 5 in 0 : !pa design
    simulation.storage.decl 6 in 0 : i1 design
    simulation.storage.decl 7 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.b"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%c) : !c -> !p
      %b = simulation.spawn @b(%c) : !c -> !p
      simulation.return
    }
    simulation.func @a(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %d3 = simulation.context.storage %c[0] : !simulation.ref<!da32>
      %as = simulation.context.storage %c[1] : !simulation.ref<!aas>
      %q = simulation.context.storage %c[2] : !simulation.ref<!qps>
      %d6 = simulation.context.storage %c[3] : !simulation.ref<!da64>
      %ai = simulation.context.storage %c[4] : !simulation.ref<!aai>
      %pa = simulation.context.storage %c[5] : !simulation.ref<!pa>
      %en = simulation.context.storage %c[6] : !r1
      %z = arith.constant 0 : i64
      %f1 = arith.constant 1.0 : f32
      %f2 = arith.constant -0.0 : f32
      %d1 = arith.constant 1.0 : f64
      %d2 = arith.constant -0.0 : f64
      %v1 = arith.constant 1 : i160
      %v2 = arith.constant 2 : i160
      cf.br ^b
    ^b:
      %p1 = simulation.packed.unflatten %v1 : (i160) -> !ps
      %hq = simulation.ref.load %q : !simulation.ref<!qps> -> !qps
      simulation.container.write %hq, %z, %p1 : (!qps, i64, !ps) -> ()
      %hd6 = simulation.ref.load %d6 : !simulation.ref<!da64> -> !da64
      simulation.container.write %hd6, %z, %d1 : (!da64, i64, f64) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^do, ^w
    ^do:
      %p2 = simulation.packed.unflatten %v2 : (i160) -> !ps
      simulation.container.write %hq, %z, %p2 : (!qps, i64, !ps) -> ()
      simulation.container.write %hd6, %z, %d2 : (!da64, i64, f64) -> ()
      %hd3 = simulation.ref.load %d3 : !simulation.ref<!da32> -> !da32
      %sz = simulation.container.size %hd3 : (!da32) -> i64
      %ok = arith.cmpi ugt, %sz, %z : i64
      cf.cond_br %ok, ^wf, ^w
    ^wf:
      simulation.container.write %hd3, %z, %f1 : (!da32, i64, f32) -> ()
      simulation.container.write %hd3, %z, %f2 : (!da32, i64, f32) -> ()
      cf.br ^w
    ^w:
      %ws = simulation.managed.watch element %as element [1, 0, 96, 107] : !simulation.ref<!aas>
      %wi = simulation.managed.watch element %ai element [0, 0, 64] : !simulation.ref<!aai>
      simulation.suspend.any %en, %pa, %ws, %as, %wi, %ai edges [0, 0, 0, 0, 0, 0] to ^b : !r1, !simulation.ref<!pa>, !w, !simulation.ref<!aas>, !w, !simulation.ref<!aai>
    }
    simulation.func @b(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> attributes {schedule.armed_combinational} {
      %d3 = simulation.context.storage %c[0] : !simulation.ref<!da32>
      %as = simulation.context.storage %c[1] : !simulation.ref<!aas>
      %q = simulation.context.storage %c[2] : !simulation.ref<!qps>
      %d6 = simulation.context.storage %c[3] : !simulation.ref<!da64>
      %ai = simulation.context.storage %c[4] : !simulation.ref<!aai>
      %pa = simulation.context.storage %c[5] : !simulation.ref<!pa>
      %en = simulation.context.storage %c[6] : !r1
      %arm = simulation.context.storage %c[7] : !r1
      %k0 = arith.constant 0 : i32
      %v4 = simulation.logic.constant 4 : i96, 0 : i96 : !l96
      %v0 = simulation.logic.constant 0 : i96, 0 : i96 : !l96
      %v13 = simulation.logic.constant 13 : i96, 0 : i96 : !l96
      %l1 = simulation.logic.constant 1 : i64, 0 : i64 : !l64
      %l2 = simulation.logic.constant 2 : i64, 0 : i64 : !l64
      %pa1 = arith.constant 1 : i4
      %pa2 = arith.constant 2 : i4
      cf.br ^b
    ^w:
      %wd = simulation.managed.watch element %d3 element [0, 0, 32] : !simulation.ref<!da32>
      simulation.suspend.any %en, %wd, %d3, %q, %d6, %arm edges [0, 0, 0, 0, 0, 0] to ^b {schedule.top_level_wildcard_wait} : !r1, !w, !simulation.ref<!da32>, !simulation.ref<!qps>, !simulation.ref<!da64>, !r1
    ^b:
      %g = simulation.ref.load %arm {schedule.arming_guard} : !r1 -> i1
      cf.cond_br %g, ^run, ^w
    ^run:
      %k = simulation.string.literal "k"
      %priv = simulation.assoc.create <{alignment = 1 : i64, bit_width = 96 : i64, element_flags = #simulation.element_flags<four_state>, element_kind = #simulation.element_kind<logic>, key_kind = #simulation.assoc_key_kind<string>, key_width = 0 : i64, trace_kinds = array<i32>, trace_offsets = array<i64>, type_id = 2 : i64, value_size = 12 : i64}> : () -> !aas
      simulation.assoc.write %priv, %k, %v4 : (!aas, !simulation.string, !l96) -> ()
      simulation.assoc.set_default %priv, %v0 : (!aas, !l96) -> ()
      %cur = simulation.ref.load %as : !simulation.ref<!aas> -> !aas
      %cl = simulation.container.clone %priv, %cur <{owned}> : (!aas, !aas) -> !aas
      simulation.ref.store %cl to %as : !aas, !simulation.ref<!aas>
      %u1 = simulation.packed.unflatten %l1 : (!l64) -> !pu
      %hai = simulation.ref.load %ai : !simulation.ref<!aai> -> !aai
      simulation.assoc.write %hai, %k0, %u1 : (!aai, i32, !pu) -> ()
      %pv1 = simulation.packed.unflatten %pa1 : (i4) -> !pa
      simulation.ref.store %pv1 to %pa : !pa, !simulation.ref<!pa>
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^w
    ^s:
      simulation.assoc.write %cl, %k, %v13 : (!aas, !simulation.string, !l96) -> ()
      %u2 = simulation.packed.unflatten %l2 : (!l64) -> !pu
      simulation.assoc.write %hai, %k0, %u2 : (!aai, i32, !pu) -> ()
      %pv2 = simulation.packed.unflatten %pa2 : (i4) -> !pa
      simulation.ref.store %pv2 to %pa : !pa, !simulation.ref<!pa>
      cf.br ^w
    }
  }
}

// -----

// Unpacked union (logic<160>), unpacked array (i160), and unpacked struct
// (i64 + logic<96>) queue elements watched through suspend.observe keep
// observer.bind and managed.watch inside the re-arm block after suspend.delay.
// CHECK-LABEL: simulation.design @observe_unpacked
// CHECK: simulation.container.clone
// CHECK: simulation.suspend.delay
// CHECK-SAME: schedule.active_preemption_rearm
// CHECK: simulation.container.equal case
// CHECK: simulation.observer.bind
// CHECK: simulation.suspend.observe
// CHECK-NOT: schedule.exchange_countdown
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!w = !simulation.managed_watch
!l96 = !simulation.logic<96>
!l160 = !simulation.logic<160>
!uu = !simulation.unpacked_union<fields = [#simulation.field<name = "data", type = !l160, ordinal = 0, packedOffset = 0>, #simulation.field<name = "other", type = !l160, ordinal = 1, packedOffset = 0>], isTagged = false>
!ua = !simulation.unpacked_array<0 : 1 x i160>
!us = !simulation.unpacked_struct<[#simulation.field<name = "id", type = i64, ordinal = 0, packedOffset = 0>, #simulation.field<name = "val", type = !l96, ordinal = 1, packedOffset = 0>]>
!quu = !simulation.queue<!uu, 0>
!qua = !simulation.queue<!ua, 0>
!qus = !simulation.queue<!us, 0>
!quur = !simulation.ref<!quu>
!quar = !simulation.ref<!qua>
!qusr = !simulation.ref<!qus>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @observe_unpacked {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !quu design
    simulation.storage.decl 1 in 0 : !qua design
    simulation.storage.decl 2 in 0 : !qus design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.code_unit.decl 3 in 0 observer hierarchy "t.es"
    simulation.code_unit.decl 4 in 0 observer hierarchy "t.ea"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%c) : !c -> !p
      %b = simulation.spawn @b(%c) : !c -> !p
      simulation.return
    }
    simulation.func private @eval_s(%c: !c {simulation.capture_kind = 0 : i32}, %r: !qusr {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.ref.load %r : !qusr -> !qus
      %mw = simulation.managed.watch container_size %q : !qus
      simulation.observer.managed_read %c, %mw
      %t = arith.constant true
      simulation.return %t : i1
    }
    simulation.func private @eval_a(%c: !c {simulation.capture_kind = 0 : i32}, %ru: !quur {simulation.capture_kind = 1 : i32}, %ra: !quar {simulation.capture_kind = 1 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> {
      %qu = simulation.ref.load %ru : !quur -> !quu
      %mwu = simulation.managed.watch container_size %qu : !quu
      simulation.observer.managed_read %c, %mwu
      %qa = simulation.ref.load %ra : !quar -> !qua
      %mwa = simulation.managed.watch container_size %qa : !qua
      simulation.observer.managed_read %c, %mwa
      %t = arith.constant true
      simulation.return %t : i1
    }
    simulation.func @a(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qu = simulation.context.storage %c[0] : !quur
      %qa = simulation.context.storage %c[1] : !quar
      %qs = simulation.context.storage %c[2] : !qusr
      %en = simulation.context.storage %c[3] : !r1
      %z = arith.constant 0 : i64
      %f = arith.constant false
      %u2 = simulation.logic.constant 2 : i160, 0 : i160 : !l160
      %u11 = simulation.logic.constant 11 : i160, 0 : i160 : !l160
      %v2 = arith.constant 2 : i160
      %v11 = arith.constant 11 : i160
      cf.br ^b
    ^b:
      %hu = simulation.ref.load %qu : !quur -> !quu
      %eu = simulation.container.read %hu, %z : (!quu, i64) -> !uu
      %iu = simulation.aggregate.insert %u2 into %eu[0] : (!uu, !l160) -> !uu
      simulation.container.write %hu, %z, %iu : (!quu, i64, !uu) -> ()
      %ha = simulation.ref.load %qa : !quar -> !qua
      %ea = simulation.container.read %ha, %z : (!qua, i64) -> !ua
      %ia = simulation.aggregate.insert %v2 into %ea[0] : (!ua, i160) -> !ua
      simulation.container.write %ha, %z, %ia : (!qua, i64, !ua) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^w
    ^s:
      %iu1 = simulation.aggregate.insert %u11 into %eu[0] : (!uu, !l160) -> !uu
      simulation.container.write %hu, %z, %iu1 : (!quu, i64, !uu) -> ()
      %ia1 = simulation.aggregate.insert %v11 into %ea[0] : (!ua, i160) -> !ua
      simulation.container.write %ha, %z, %ia1 : (!qua, i64, !ua) -> ()
      cf.br ^w
    ^w:
      %hs = simulation.ref.load %qs : !qusr -> !qus
      %mw = simulation.managed.watch container_size %hs : !qus
      %ob = simulation.observer.bind @eval_s values(%qs, %qs, %mw, %en : !qusr, !qusr, !w, !r1) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %ob, %f conditions 0 edges [0] indices [-1] to ^b : !simulation.observer<i1>, i1
    }
    simulation.func @b(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qu = simulation.context.storage %c[0] : !quur
      %qa = simulation.context.storage %c[1] : !quar
      %qs = simulation.context.storage %c[2] : !qusr
      %en = simulation.context.storage %c[3] : !r1
      %z = arith.constant 0 : i64
      %f = arith.constant false
      %l4 = simulation.logic.constant 4 : i96, 0 : i96 : !l96
      %l13 = simulation.logic.constant 13 : i96, 0 : i96 : !l96
      cf.br ^b
    ^b:
      %hs = simulation.ref.load %qs : !qusr -> !qus
      %es = simulation.container.read %hs, %z : (!qus, i64) -> !us
      %is = simulation.aggregate.insert %l4 into %es[1] : (!us, !l96) -> !us
      simulation.container.write %hs, %z, %is : (!qus, i64, !us) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^w
    ^s:
      %is1 = simulation.aggregate.insert %l13 into %es[1] : (!us, !l96) -> !us
      simulation.container.write %hs, %z, %is1 : (!qus, i64, !us) -> ()
      cf.br ^w
    ^w:
      %hu = simulation.ref.load %qu : !quur -> !quu
      %mwu = simulation.managed.watch container_size %hu : !quu
      %ha = simulation.ref.load %qa : !quar -> !qua
      %mwa = simulation.managed.watch container_size %ha : !qua
      %ob = simulation.observer.bind @eval_a values(%qu, %qa, %qu, %qa, %mwu, %mwa, %en : !quur, !quar, !quur, !quar, !w, !w, !r1) captures 2 : !simulation.observer<i1>
      simulation.suspend.observe %ob, %f conditions 0 edges [0] indices [-1] to ^b : !simulation.observer<i1>, i1
    }
  }
}
