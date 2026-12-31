// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph))' | FileCheck %s
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' -o /dev/null

// 1-bit 2-state scalar exchange whose guard uses an unmodeled external
// comparison: a filter on one wait ends it without an extra suspend
// (IEEE 1800-2023 4.4.2, 4.7, 9.4.2).
// CHECK-LABEL: simulation.design @scalar_cmp
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: simulation.scheduler.cohort
// CHECK: simulation.suspend.any
// CHECK: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @b(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.scheduler.cohort
// CHECK: simulation.suspend.any
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!r32 = !simulation.ref<i32>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @scalar_cmp {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%c) : !c -> !p
      %b = simulation.spawn @b(%c) : !c -> !p
      simulation.return
    }
    simulation.func @a(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %c[0] : !r1
      %y = simulation.context.storage %c[1] : !r1
      %l = simulation.context.storage %c[2] : !r32
      %r = simulation.context.storage %c[3] : !r32
      %z = simulation.context.storage %c[4] : !r1
      %f = arith.constant false
      %t = arith.constant true
      cf.br ^b
    ^b:
      simulation.ref.store %f to %x : i1, !r1
      %lv = simulation.ref.load %l : !r32 -> i32
      %rv = simulation.ref.load %r : !r32 -> i32
      %gt = arith.cmpi sgt, %lv, %rv : i32
      cf.cond_br %gt, ^s, ^j
    ^s:
      simulation.ref.store %t to %x : i1, !r1
      cf.br ^j
    ^j:
      %yv = simulation.ref.load %y : !r1 -> i1
      simulation.ref.store %yv to %z : i1, !r1
      simulation.suspend.any %l, %r, %y edges [0, 0, 0] to ^b : !r32, !r32, !r1
    }
    simulation.func @b(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %c[0] : !r1
      %y = simulation.context.storage %c[1] : !r1
      %f = arith.constant false
      %t = arith.constant true
      cf.br ^b
    ^b:
      simulation.ref.store %f to %y : i1, !r1
      %xv = simulation.ref.load %x : !r1 -> i1
      cf.cond_br %xv, ^s, ^j
    ^s:
      simulation.ref.store %t to %y : i1, !r1
      cf.br ^j
    ^j:
      simulation.suspend.any %x edges [0] to ^b : !r1
    }
  }
}

// -----

// Three disjoint container-element re-arm SCCs (IEEE 1800-2023 4.4.2, 4.7, 9.4.2):
// (1) @bw_b/@bw_a: 4-state queue bit-slice, f64/f32 dynamic arrays, string/i72
//     and i32/logic<160> assoc arrays, wide packed struct/union quiet recheck.
// (2) @ra/@rb/@rc: 3-process i8 queue ring with direct read-guided override.
// (3) @hub/@left/@right: overlapping f64 queue pairs broken by one handoff on @hub.
// CHECK-LABEL: simulation.design @rearm_topologies
// CHECK-NOT: schedule.exchange_countdown
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @bw_b(
// CHECK: simulation.container.read
// CHECK: simulation.logic.extract {{.*}} from 1 : !simulation.logic<8> -> !simulation.logic<3>
// CHECK: simulation.container.read
// CHECK: arith.bitcast {{.*}} : f64 to i64
// CHECK: simulation.container.read
// CHECK: arith.bitcast {{.*}} : f32 to i32
// CHECK: simulation.managed.is_null
// CHECK: simulation.string.literal "k"
// CHECK: simulation.assoc.read {{.*}}<{quiet}>
// CHECK: simulation.managed.is_null
// CHECK: simulation.assoc.read {{.*}}<{quiet}>
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@bw_a], schedule.active_preemption_rearm}
// CHECK: simulation.logic.compare case_ne
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @bw_a(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @ra(
// CHECK: simulation.container.read
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RR:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@rb, @rc], schedule.active_preemption_rearm}
// CHECK-NEXT: ^[[RR]]:
// CHECK: simulation.container.read
// CHECK: arith.cmpi ne
// CHECK: cf.cond_br %{{.*}}, ^bb1, ^[[RA:bb[0-9]+]]
// CHECK-NEXT: ^[[RA]]:
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @rb(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @rc(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @hub(
// CHECK: simulation.suspend.delay %{{.*}} to ^[[HR:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@left, @right], schedule.active_preemption_rearm}
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @left(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @right(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!w = !simulation.managed_watch
!l1 = !simulation.logic<1>
!l8 = !simulation.logic<8>
!l160 = !simulation.logic<160>
!q8 = !simulation.queue<!l8, 0>
!qi8 = !simulation.queue<i8, 0>
!qf64 = !simulation.queue<f64, 0>
!qi8r = !simulation.ref<!qi8>
!qf64r = !simulation.ref<!qf64>
!da = !simulation.dynamic_array<f64>
!daf = !simulation.dynamic_array<f32>
!as = !simulation.assoc_array<!simulation.string, i72, false, false>
!ai = !simulation.assoc_array<i32, !l160, true, false>
!st = !simulation.packed_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i64, ordinal = 1, packedOffset = 8>]>
!un = !simulation.packed_union<fields = [#simulation.field<name = "b", type = i1, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !l1, ordinal = 1, packedOffset = 0>], isTagged = false>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @rearm_topologies {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !st design
    simulation.storage.decl 1 in 0 : !l1 design
    simulation.storage.decl 2 in 0 : !q8 design
    simulation.storage.decl 3 in 0 : !da design
    simulation.storage.decl 4 in 0 : !as design
    simulation.storage.decl 5 in 0 : !ai design
    simulation.storage.decl 6 in 0 : !un design
    simulation.storage.decl 7 in 0 : !q8 design
    simulation.storage.decl 8 in 0 : !daf design
    simulation.storage.decl 9 in 0 : !qi8 design
    simulation.storage.decl 10 in 0 : !qi8 design
    simulation.storage.decl 11 in 0 : !qi8 design
    simulation.storage.decl 12 in 0 : i1 design
    simulation.storage.decl 13 in 0 : !qf64 design
    simulation.storage.decl 14 in 0 : !qf64 design
    simulation.storage.decl 15 in 0 : !qf64 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.bwb"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.bwa"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.ra"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "t.rb"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "t.rc"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "t.h"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "t.l"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "t.r"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %p0 = simulation.spawn @bw_b(%c) : !c -> !p
      %p1 = simulation.spawn @bw_a(%c) : !c -> !p
      %p2 = simulation.spawn @ra(%c) : !c -> !p
      %p3 = simulation.spawn @rb(%c) : !c -> !p
      %p4 = simulation.spawn @rc(%c) : !c -> !p
      %p5 = simulation.spawn @hub(%c) : !c -> !p
      %p6 = simulation.spawn @left(%c) : !c -> !p
      %p7 = simulation.spawn @right(%c) : !c -> !p
      simulation.return
    }
    simulation.func @bw_b(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %c[0] : !simulation.ref<!st>
      %y = simulation.context.storage %c[1] : !simulation.ref<!l1>
      %qb = simulation.context.storage %c[2] : !simulation.ref<!q8>
      %da = simulation.context.storage %c[3] : !simulation.ref<!da>
      %as = simulation.context.storage %c[4] : !simulation.ref<!as>
      %ai = simulation.context.storage %c[5] : !simulation.ref<!ai>
      %un = simulation.context.storage %c[6] : !simulation.ref<!un>
      %df = simulation.context.storage %c[8] : !simulation.ref<!daf>
      %z1 = simulation.logic.constant false, false : !l1
      %o1 = simulation.logic.constant true, false : !l1
      %z72 = arith.constant 0 : i72
      cf.br ^b
    ^b:
      simulation.ref.store %z1 to %y : !l1, !simulation.ref<!l1>
      %xv = simulation.ref.load %x : !simulation.ref<!st> -> !st
      %xf = simulation.packed.flatten %xv : (!st) -> i72
      %nz = arith.cmpi ne, %xf, %z72 : i72
      cf.cond_br %nz, ^s, ^j
    ^s:
      simulation.ref.store %o1 to %y : !l1, !simulation.ref<!l1>
      cf.br ^j
    ^j:
      %wq = simulation.managed.watch element %qb element [0, 1, 3] : !simulation.ref<!q8>
      %wd = simulation.managed.watch element %da element [0, 0, 64] : !simulation.ref<!da>
      %wf = simulation.managed.watch element %df element [0, 0, 32] : !simulation.ref<!daf>
      %ws = simulation.managed.watch element %as element [1, 0, 72, 107] : !simulation.ref<!as>
      %wi = simulation.managed.watch element %ai element [3, 0, 160] : !simulation.ref<!ai>
      simulation.suspend.any %x, %un, %wq, %qb, %wd, %da, %wf, %df, %ws, %as, %wi, %ai edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to ^b : !simulation.ref<!st>, !simulation.ref<!un>, !w, !simulation.ref<!q8>, !w, !simulation.ref<!da>, !w, !simulation.ref<!daf>, !w, !simulation.ref<!as>, !w, !simulation.ref<!ai>
    }
    simulation.func @bw_a(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %c[0] : !simulation.ref<!st>
      %y = simulation.context.storage %c[1] : !simulation.ref<!l1>
      %qa = simulation.context.storage %c[7] : !simulation.ref<!q8>
      %e = simulation.context.storage %c[6] : !simulation.ref<!un>
      %z = arith.constant 0 : i64
      %v0 = arith.constant 2 : i72
      %v1 = arith.constant 11 : i72
      %s0 = simulation.packed.unflatten %v0 : (i72) -> !st
      %s1 = simulation.packed.unflatten %v1 : (i72) -> !st
      cf.br ^b
    ^b:
      simulation.ref.store %s0 to %x : !st, !simulation.ref<!st>
      %qv = simulation.ref.load %qa : !simulation.ref<!q8> -> !q8
      %el = simulation.container.read %qv, %z : (!q8, i64) -> !l8
      %ok = simulation.logic.is_true %el : !l8
      cf.cond_br %ok, ^s, ^j
    ^s:
      simulation.ref.store %s1 to %x : !st, !simulation.ref<!st>
      cf.br ^j
    ^j:
      %wq = simulation.managed.watch element %qa element [0, 0, 8] : !simulation.ref<!q8>
      simulation.suspend.any %y, %wq, %qa, %e edges [0, 0, 0, 4] to ^b : !simulation.ref<!l1>, !w, !simulation.ref<!q8>, !simulation.ref<!un>
    }
    simulation.func @ra(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %qa = simulation.context.storage %c[9] : !qi8r
      %qc = simulation.context.storage %c[11] : !qi8r
      %en = simulation.context.storage %c[12] : !r1
      %z = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qa : !qi8r -> !qi8
      simulation.container.write %h, %z, %v2 : (!qi8, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v11 : (!qi8, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wc = simulation.managed.watch element %qc element [0, 0, 8] : !qi8r
      simulation.suspend.any %en, %wc, %qc edges [0, 0, 0] to ^b : !r1, !w, !qi8r
    }
    simulation.func @rb(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %qa = simulation.context.storage %c[9] : !qi8r
      %qb = simulation.context.storage %c[10] : !qi8r
      %z = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      %z8 = arith.constant 0 : i8
      cf.br ^b
    ^b:
      %hb = simulation.ref.load %qb : !qi8r -> !qi8
      simulation.container.write %hb, %z, %v4 : (!qi8, i64, i8) -> ()
      %ha = simulation.ref.load %qa : !qi8r -> !qi8
      %qv = simulation.container.read %ha, %z : (!qi8, i64) -> i8
      %nz = arith.cmpi ne, %qv, %z8 : i8
      cf.cond_br %nz, ^s, ^j
    ^s:
      simulation.container.write %hb, %z, %v13 : (!qi8, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qi8r
      simulation.suspend.any %wa, %qa edges [0, 0] to ^b : !w, !qi8r
    }
    simulation.func @rc(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %qb = simulation.context.storage %c[10] : !qi8r
      %qc = simulation.context.storage %c[11] : !qi8r
      %en = simulation.context.storage %c[12] : !r1
      %z = arith.constant 0 : i64
      %v6 = arith.constant 6 : i8
      %v15 = arith.constant 15 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qc : !qi8r -> !qi8
      simulation.container.write %h, %z, %v6 : (!qi8, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v15 : (!qi8, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qi8r
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^b : !r1, !w, !qi8r
    }
    simulation.func @hub(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
      %qh = simulation.context.storage %c[13] : !qf64r
      %ql = simulation.context.storage %c[14] : !qf64r
      %qr = simulation.context.storage %c[15] : !qf64r
      %en = simulation.context.storage %c[12] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 1.0 : f64
      %v1 = arith.constant 2.0 : f64
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qh : !qf64r -> !qf64
      simulation.container.write %h, %z, %v0 : (!qf64, i64, f64) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!qf64, i64, f64) -> ()
      cf.br ^j
    ^j:
      %wl = simulation.managed.watch element %ql element [0, 0, 64] : !qf64r
      %wr = simulation.managed.watch element %qr element [0, 0, 64] : !qf64r
      simulation.suspend.any %en, %wl, %ql, %wr, %qr edges [0, 0, 0, 0, 0] to ^b : !r1, !w, !qf64r, !w, !qf64r
    }
    simulation.func @left(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %qh = simulation.context.storage %c[13] : !qf64r
      %ql = simulation.context.storage %c[14] : !qf64r
      %en = simulation.context.storage %c[12] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 3.0 : f64
      %v1 = arith.constant 4.0 : f64
      cf.br ^b
    ^b:
      %h = simulation.ref.load %ql : !qf64r -> !qf64
      simulation.container.write %h, %z, %v0 : (!qf64, i64, f64) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!qf64, i64, f64) -> ()
      cf.br ^j
    ^j:
      %wh = simulation.managed.watch element %qh element [0, 0, 64] : !qf64r
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^b : !r1, !w, !qf64r
    }
    simulation.func @right(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %qh = simulation.context.storage %c[13] : !qf64r
      %qr = simulation.context.storage %c[15] : !qf64r
      %en = simulation.context.storage %c[12] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 5.0 : f64
      %v1 = arith.constant 6.0 : f64
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qr : !qf64r -> !qf64
      simulation.container.write %h, %z, %v0 : (!qf64, i64, f64) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!qf64, i64, f64) -> ()
      cf.br ^j
    ^j:
      %wh = simulation.managed.watch element %qh element [0, 0, 64] : !qf64r
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^b : !r1, !w, !qf64r
    }
  }
}
