// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Disjoint constant element writes, untouched watched indices, disjoint
// element bit ranges, and disjoint string keys must emit zero re-arm
// interleaving or exchange-filter overhead; overlapping slices still re-arm.

// Disjoint writes (q32[0]/[1]), untouched index (q8[0] vs watch [2]), disjoint
// bit slice (ql[0][130:127] vs watch [62:0]), and disjoint string key ("k" vs
// watch "z"): no pulse edge or re-arm.
// CHECK-LABEL: simulation.design @no_rearm
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: schedule.active_preemption
// CHECK-NOT: schedule.exchange_countdown
!q32 = !simulation.queue<i32, 0>
!q32r = !simulation.ref<!q32>
!q8 = !simulation.queue<i8, 0>
!q8r = !simulation.ref<!q8>
!ql = !simulation.queue<!simulation.logic<160>, 0>
!qlr = !simulation.ref<!ql>
!as = !simulation.assoc_array<!simulation.string, i8, false, false>
!asr = !simulation.ref<!as>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @no_rearm {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q32 design
    simulation.storage.decl 1 in 0 : !q32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : !q8 design
    simulation.storage.decl 4 in 0 : !q8 design
    simulation.storage.decl 5 in 0 : !ql design
    simulation.storage.decl 6 in 0 : !ql design
    simulation.storage.decl 7 in 0 : !as design
    simulation.storage.decl 8 in 0 : !as design
    simulation.storage.decl 9 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %0 = simulation.spawn @a(%c) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @b(%c) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %c[0] : !q32r
      %qb = simulation.context.storage %c[1] : !q32r
      %in = simulation.context.storage %c[2] : !simulation.ref<i32>
      %ba = simulation.context.storage %c[3] : !q8r
      %bb = simulation.context.storage %c[4] : !q8r
      %la = simulation.context.storage %c[5] : !qlr
      %lb = simulation.context.storage %c[6] : !qlr
      %aa = simulation.context.storage %c[7] : !asr
      %ab = simulation.context.storage %c[8] : !asr
      %en = simulation.context.storage %c[9] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i64
      %v1 = arith.constant 1 : i8
      %v2 = arith.constant 2 : i8
      %l1 = simulation.logic.constant 2 : i4, 0 : i4 : !simulation.logic<4>
      %l2 = simulation.logic.constant 11 : i4, 0 : i4 : !simulation.logic<4>
      %kk = simulation.string.literal "k"
      cf.br ^body
    ^body:
      %v = simulation.ref.load %in : !simulation.ref<i32> -> i32
      %hq = simulation.ref.load %qa : !q32r -> !q32
      simulation.container.write %hq, %c0, %v : (!q32, i64, i32) -> ()
      simulation.container.write %hq, %c1, %v : (!q32, i64, i32) -> ()
      %hb = simulation.ref.load %ba : !q8r -> !q8
      simulation.container.write %hb, %c0, %v1 : (!q8, i64, i8) -> ()
      %hl = simulation.ref.load %la : !qlr -> !ql
      %r0 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i0 = simulation.logic.insert %l1 into %r0 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %i0 : (!ql, i64, !simulation.logic<160>) -> ()
      %ha = simulation.ref.load %aa : !asr -> !as
      simulation.assoc.write %ha, %kk, %v1 : (!as, !simulation.string, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.container.write %hb, %c0, %v2 : (!q8, i64, i8) -> ()
      %r1 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i1 = simulation.logic.insert %l2 into %r1 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %i1 : (!ql, i64, !simulation.logic<160>) -> ()
      simulation.assoc.write %ha, %kk, %v2 : (!as, !simulation.string, i8) -> ()
      cf.br ^join
    ^join:
      %wq = simulation.managed.watch element %qb element [0, 0, 32] : !q32r
      %wb = simulation.managed.watch element %bb element [2, 0, 8] : !q8r
      %wl = simulation.managed.watch element %lb element [0, 0, 63] : !qlr
      %wa = simulation.managed.watch element %ab element [1, 0, 8, 122] : !asr
      simulation.suspend.any %in, %en, %wq, %qb, %wb, %bb, %wl, %lb, %wa, %ab edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to ^body : !simulation.ref<i32>, !simulation.ref<i1>, !simulation.managed_watch, !q32r, !simulation.managed_watch, !q8r, !simulation.managed_watch, !qlr, !simulation.managed_watch, !asr
    }
    simulation.func @b(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %c[0] : !q32r
      %qb = simulation.context.storage %c[1] : !q32r
      %in = simulation.context.storage %c[2] : !simulation.ref<i32>
      %ba = simulation.context.storage %c[3] : !q8r
      %bb = simulation.context.storage %c[4] : !q8r
      %la = simulation.context.storage %c[5] : !qlr
      %lb = simulation.context.storage %c[6] : !qlr
      %aa = simulation.context.storage %c[7] : !asr
      %ab = simulation.context.storage %c[8] : !asr
      %en = simulation.context.storage %c[9] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i64
      %v3 = arith.constant 3 : i8
      %v4 = arith.constant 4 : i8
      %l1 = simulation.logic.constant 4 : i4, 0 : i4 : !simulation.logic<4>
      %l2 = simulation.logic.constant 13 : i4, 0 : i4 : !simulation.logic<4>
      %kk = simulation.string.literal "k"
      cf.br ^body
    ^body:
      %v = simulation.ref.load %in : !simulation.ref<i32> -> i32
      %hq = simulation.ref.load %qb : !q32r -> !q32
      simulation.container.write %hq, %c0, %v : (!q32, i64, i32) -> ()
      simulation.container.write %hq, %c1, %v : (!q32, i64, i32) -> ()
      %hb = simulation.ref.load %bb : !q8r -> !q8
      simulation.container.write %hb, %c0, %v3 : (!q8, i64, i8) -> ()
      %hl = simulation.ref.load %lb : !qlr -> !ql
      %r0 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i0 = simulation.logic.insert %l1 into %r0 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %i0 : (!ql, i64, !simulation.logic<160>) -> ()
      %ha = simulation.ref.load %ab : !asr -> !as
      simulation.assoc.write %ha, %kk, %v3 : (!as, !simulation.string, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.container.write %hb, %c0, %v4 : (!q8, i64, i8) -> ()
      %r1 = simulation.container.read %hl, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i1 = simulation.logic.insert %l2 into %r1 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %hl, %c0, %i1 : (!ql, i64, !simulation.logic<160>) -> ()
      simulation.assoc.write %ha, %kk, %v4 : (!as, !simulation.string, i8) -> ()
      cf.br ^join
    ^join:
      %wq = simulation.managed.watch element %qa element [0, 0, 32] : !q32r
      %wb = simulation.managed.watch element %ba element [2, 0, 8] : !q8r
      %wl = simulation.managed.watch element %la element [0, 0, 63] : !qlr
      %wa = simulation.managed.watch element %aa element [1, 0, 8, 122] : !asr
      simulation.suspend.any %in, %en, %wq, %qa, %wb, %ba, %wl, %la, %wa, %aa edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to ^body : !simulation.ref<i32>, !simulation.ref<i1>, !simulation.managed_watch, !q32r, !simulation.managed_watch, !q8r, !simulation.managed_watch, !qlr, !simulation.managed_watch, !asr
    }
  }
}

// -----

// Overlapping watched bit slice [130:127] still realizes a virtual re-arm.
// CHECK-LABEL: simulation.design @overlap_bit_slice
// CHECK-LABEL: simulation.func @a(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
!ql = !simulation.queue<!simulation.logic<160>, 0>
!qlr = !simulation.ref<!ql>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @overlap_bit_slice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !ql design
    simulation.storage.decl 1 in 0 : !ql design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %0 = simulation.spawn @a(%c) : !simulation.context -> !simulation.process
      %1 = simulation.spawn @b(%c) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %c[0] : !qlr
      %qb = simulation.context.storage %c[1] : !qlr
      %en = simulation.context.storage %c[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = simulation.logic.constant 2 : i4, 0 : i4 : !simulation.logic<4>
      %v2 = simulation.logic.constant 11 : i4, 0 : i4 : !simulation.logic<4>
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qa : !qlr -> !ql
      %r0 = simulation.container.read %h, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i0 = simulation.logic.insert %v1 into %r0 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %h, %c0, %i0 : (!ql, i64, !simulation.logic<160>) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %r1 = simulation.container.read %h, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i1 = simulation.logic.insert %v2 into %r1 at 127 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %h, %c0, %i1 : (!ql, i64, !simulation.logic<160>) -> ()
      cf.br ^join
    ^join:
      %wb = simulation.managed.watch element %qb element [0, 63, 4] : !qlr
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qlr
    }
    simulation.func @b(%c: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %c[0] : !qlr
      %qb = simulation.context.storage %c[1] : !qlr
      %en = simulation.context.storage %c[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = simulation.logic.constant 4 : i4, 0 : i4 : !simulation.logic<4>
      %v2 = simulation.logic.constant 13 : i4, 0 : i4 : !simulation.logic<4>
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qb : !qlr -> !ql
      %r0 = simulation.container.read %h, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i0 = simulation.logic.insert %v1 into %r0 at 63 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %h, %c0, %i0 : (!ql, i64, !simulation.logic<160>) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %r1 = simulation.container.read %h, %c0 : (!ql, i64) -> !simulation.logic<160>
      %i1 = simulation.logic.insert %v2 into %r1 at 63 : (!simulation.logic<160>, !simulation.logic<4>) -> !simulation.logic<160>
      simulation.container.write %h, %c0, %i1 : (!ql, i64, !simulation.logic<160>) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [0, 127, 4] : !qlr
      simulation.suspend.any %en, %wa, %qa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qlr
    }
  }
}
