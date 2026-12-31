// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Declaration-order independence for Active re-arm plans (IEEE 1800-2023 4.7,
// 9.4.2): sibling reads on the same container never disqualify either peer,
// un-recheckable watches steer preemption to a recheckable peer in either
// order, and minimum-handoff search still picks a central hub declared last.

// Both peers read sibling elements on the containers they write; forward order.
// CHECK-LABEL: simulation.design @sibling_forward
// CHECK-NOT: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @a(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
// CHECK-LABEL: simulation.func @b(
// CHECK-NOT: simulation.suspend.delay
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @sibling_forward {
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
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [1, 0, 8] : !qref
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref, !simulation.managed_watch, !qref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h0, %c0, %v4 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qref
      %wb = simulation.managed.watch element %qb element [1, 0, 8] : !qref
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Same sibling-read pair in reverse declaration order: @b precedes @a.
// CHECK-LABEL: simulation.design @sibling_reverse
// CHECK-NOT: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @b(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@a], schedule.active_preemption_rearm}
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: simulation.suspend.delay
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @sibling_reverse {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.b"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.a"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h0, %c0, %v4 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qref
      %wb = simulation.managed.watch element %qb element [1, 0, 8] : !qref
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref, !simulation.managed_watch, !qref
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [1, 0, 8] : !qref
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Asymmetric recheck capability: @unrecheckable watches a raw unpacked array
// (cannot be rechecked), while @recheckable watches a queue element. Even when
// @unrecheckable is declared first, the planner selects @recheckable.
// CHECK-LABEL: simulation.design @asymmetric_unrecheckable_first
// CHECK-LABEL: simulation.func @unrecheckable(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @recheckable(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@unrecheckable], schedule.active_preemption_rearm}
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
!arr = !simulation.unpacked_array<0 : 1 x i8>
!aref = !simulation.ref<!arr>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @asymmetric_unrecheckable_first {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : !arr design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.u"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.r"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %u = simulation.spawn @unrecheckable(%ctx) : !simulation.context -> !simulation.process
      %r = simulation.spawn @recheckable(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @unrecheckable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %arr = simulation.context.storage %ctx[3] : !aref
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qref
      simulation.suspend.any %en, %arr, %wb, %qb edges [0, 0, 0, 0] to ^body : !simulation.ref<i1>, !aref, !simulation.managed_watch, !qref
    }
    simulation.func @recheckable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h0, %c0, %v4 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qb : !qref -> !q
      simulation.container.write %h1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wa, %qa edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Hub declared after its two leaves: minimum-handoff search still picks @hub
// alone (3 handoffs) instead of preempting both leaves (4 handoffs).
// CHECK-LABEL: simulation.design @hub_leaves_first
// CHECK-LABEL: simulation.func @left(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @right(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @hub(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@left, @right], schedule.active_preemption_rearm}
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @hub_leaves_first {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : !q design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.left"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.right"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.hub"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %l = simulation.spawn @left(%ctx) : !simulation.context -> !simulation.process
      %r = simulation.spawn @right(%ctx) : !simulation.context -> !simulation.process
      %h = simulation.spawn @hub(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @left(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qh = simulation.context.storage %ctx[0] : !qref
      %ql = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %ql : !qref -> !q
      simulation.container.write %h0, %c0, %v4 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %ql : !qref -> !q
      simulation.container.write %h1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wh = simulation.managed.watch element %qh element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @right(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qh = simulation.context.storage %ctx[0] : !qref
      %qr = simulation.context.storage %ctx[2] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v6 = arith.constant 6 : i8
      %v15 = arith.constant 15 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qr : !qref -> !q
      simulation.container.write %h0, %c0, %v6 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qr : !qref -> !q
      simulation.container.write %h1, %c0, %v15 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wh = simulation.managed.watch element %qh element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @hub(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %qh = simulation.context.storage %ctx[0] : !qref
      %ql = simulation.context.storage %ctx[1] : !qref
      %qr = simulation.context.storage %ctx[2] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qh : !qref -> !q
      simulation.container.write %h0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qh : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wl = simulation.managed.watch element %ql element [0, 0, 8] : !qref
      %wr = simulation.managed.watch element %qr element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wl, %ql, %wr, %qr edges [0, 0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref, !simulation.managed_watch, !qref
    }
  }
}
