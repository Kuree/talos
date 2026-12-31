// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false}))' | FileCheck %s

// Disjoint constant element writes, untouched watched indices, disjoint
// string keys, and disjoint element bit ranges must emit zero re-arm
// interleaving or exchange-filter overhead; overlapping slices still re-arm.

// Disjoint writes a[0], a[1] and b[0], b[1]: no repeated element writes.
// CHECK-LABEL: simulation.design @disjoint_writes
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: schedule.active_preemption
// CHECK-NOT: schedule.exchange_countdown
!q = !simulation.queue<i32, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @disjoint_writes {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %in = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %c0 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i64
      cf.br ^body
    ^body:
      %v = simulation.ref.load %in : !simulation.ref<i32> -> i32
      %h = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h, %c0, %v : (!q, i64, i32) -> ()
      simulation.container.write %h, %c1, %v : (!q, i64, i32) -> ()
      %wb = simulation.managed.watch element %qb element [0, 0, 32] : !qref
      simulation.suspend.any %in, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i32>, !simulation.managed_watch, !qref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %in = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %c0 = arith.constant 0 : i64
      %c1 = arith.constant 1 : i64
      cf.br ^body
    ^body:
      %v = simulation.ref.load %in : !simulation.ref<i32> -> i32
      %h = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h, %c0, %v : (!q, i64, i32) -> ()
      simulation.container.write %h, %c1, %v : (!q, i64, i32) -> ()
      %wa = simulation.managed.watch element %qa element [0, 0, 32] : !qref
      simulation.suspend.any %in, %wa, %qa edges [0, 0, 0] to ^body : !simulation.ref<i32>, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Repeated writes to index 0 while each peer watches untouched index 2:
// no pulse edge between processes.
// CHECK-LABEL: simulation.design @noedge_watched_index
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: schedule.active_preemption
// CHECK-NOT: schedule.exchange_countdown
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @noedge_watched_index {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = arith.constant 1 : i8
      %v2 = arith.constant 2 : i8
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h, %c0, %v1 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.container.write %h, %c0, %v2 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wb = simulation.managed.watch element %qb element [2, 0, 8] : !qref
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v3 = arith.constant 3 : i8
      %v4 = arith.constant 4 : i8
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h, %c0, %v3 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.container.write %h, %c0, %v4 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [2, 0, 8] : !qref
      simulation.suspend.any %en, %wa, %qa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Repeated writes to high bits [130:127] while each peer watches low bits
// [62:0] of the same element: no pulse edge.
// CHECK-LABEL: simulation.design @noedge_bit_slice
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: schedule.active_preemption
!ql = !simulation.queue<!simulation.logic<160>, 0>
!qlref = !simulation.ref<!ql>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @noedge_bit_slice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !ql design
    simulation.storage.decl 1 in 0 : !ql design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qlref
      %qb = simulation.context.storage %ctx[1] : !qlref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = simulation.logic.constant 2 : i4, 0 : i4 : !simulation.logic<4>
      %v2 = simulation.logic.constant 11 : i4, 0 : i4 : !simulation.logic<4>
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qa : !qlref -> !ql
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
      %wb = simulation.managed.watch element %qb element [0, 0, 63] : !qlref
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qlref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qlref
      %qb = simulation.context.storage %ctx[1] : !qlref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = simulation.logic.constant 4 : i4, 0 : i4 : !simulation.logic<4>
      %v2 = simulation.logic.constant 13 : i4, 0 : i4 : !simulation.logic<4>
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qb : !qlref -> !ql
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
      %wa = simulation.managed.watch element %qa element [0, 0, 63] : !qlref
      simulation.suspend.any %en, %wa, %qa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qlref
    }
  }
}

// -----

// Repeated writes to string key "k" while peers watch key "z": no pulse edge.
// CHECK-LABEL: simulation.design @noedge_string_key
// CHECK-NOT: simulation.suspend.delay
// CHECK-NOT: schedule.active_preemption
!as = !simulation.assoc_array<!simulation.string, i8, false, false>
!asref = !simulation.ref<!as>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @noedge_string_key {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !as design
    simulation.storage.decl 1 in 0 : !as design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %aa = simulation.context.storage %ctx[0] : !asref
      %ab = simulation.context.storage %ctx[1] : !asref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %kk = simulation.string.literal "k"
      %v1 = arith.constant 1 : i8
      %v2 = arith.constant 2 : i8
      cf.br ^body
    ^body:
      %h = simulation.ref.load %aa : !asref -> !as
      simulation.assoc.write %h, %kk, %v1 : (!as, !simulation.string, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.assoc.write %h, %kk, %v2 : (!as, !simulation.string, i8) -> ()
      cf.br ^join
    ^join:
      %wb = simulation.managed.watch element %ab element [1, 0, 8, 122] : !asref
      simulation.suspend.any %en, %wb, %ab edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !asref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %aa = simulation.context.storage %ctx[0] : !asref
      %ab = simulation.context.storage %ctx[1] : !asref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %kk = simulation.string.literal "k"
      %v3 = arith.constant 3 : i8
      %v4 = arith.constant 4 : i8
      cf.br ^body
    ^body:
      %h = simulation.ref.load %ab : !asref -> !as
      simulation.assoc.write %h, %kk, %v3 : (!as, !simulation.string, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      simulation.assoc.write %h, %kk, %v4 : (!as, !simulation.string, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %aa element [1, 0, 8, 122] : !asref
      simulation.suspend.any %en, %wa, %aa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !asref
    }
  }
}

// -----

// Overlapping watched bit slice [130:127] still realizes a virtual re-arm.
// CHECK-LABEL: simulation.design @overlap_bit_slice
// CHECK-LABEL: simulation.func @a(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
!ql = !simulation.queue<!simulation.logic<160>, 0>
!qlref = !simulation.ref<!ql>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @overlap_bit_slice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !ql design
    simulation.storage.decl 1 in 0 : !ql design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qlref
      %qb = simulation.context.storage %ctx[1] : !qlref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = simulation.logic.constant 2 : i4, 0 : i4 : !simulation.logic<4>
      %v2 = simulation.logic.constant 11 : i4, 0 : i4 : !simulation.logic<4>
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qa : !qlref -> !ql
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
      %wb = simulation.managed.watch element %qb element [0, 63, 4] : !qlref
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qlref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qlref
      %qb = simulation.context.storage %ctx[1] : !qlref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v1 = simulation.logic.constant 4 : i4, 0 : i4 : !simulation.logic<4>
      %v2 = simulation.logic.constant 13 : i4, 0 : i4 : !simulation.logic<4>
      cf.br ^body
    ^body:
      %h = simulation.ref.load %qb : !qlref -> !ql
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
      %wa = simulation.managed.watch element %qa element [0, 127, 4] : !qlref
      simulation.suspend.any %en, %wa, %qa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qlref
    }
  }
}
