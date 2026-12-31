// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// Declaration-order independence for Active re-arm plans across four disjoint
// SCCs (IEEE 1800-2023 4.7, 9.4.2): sibling reads in forward/reverse order
// (@fa/@fb, @rb/@ra), unrecheckable peer first (@unrec/@rec), and hub declared
// after its leaves (@left/@right/@hub).
// CHECK-LABEL: simulation.design @order_independence
// CHECK-NOT: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @fa(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@fb], schedule.active_preemption_rearm}
// CHECK-LABEL: simulation.func @fb(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @rb(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@ra], schedule.active_preemption_rearm}
// CHECK-LABEL: simulation.func @ra(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @unrec(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @rec(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@unrec], schedule.active_preemption_rearm}
// CHECK-LABEL: simulation.func @left(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @right(
// CHECK-NOT: simulation.suspend.delay
// CHECK-LABEL: simulation.func @hub(
// CHECK: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@left, @right], schedule.active_preemption_rearm}

!c = !simulation.context
!p = !simulation.process
!r1 = !simulation.ref<i1>
!w = !simulation.managed_watch
!q = !simulation.queue<i8, 0>
!qr = !simulation.ref<!q>
!arr = !simulation.unpacked_array<0 : 1 x i8>
!ar = !simulation.ref<!arr>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @order_independence {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : !q design
    simulation.storage.decl 4 in 0 : !q design
    simulation.storage.decl 5 in 0 : !q design
    simulation.storage.decl 6 in 0 : !q design
    simulation.storage.decl 7 in 0 : !arr design
    simulation.storage.decl 8 in 0 : !q design
    simulation.storage.decl 9 in 0 : !q design
    simulation.storage.decl 10 in 0 : !q design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.fa"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.fb"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.rb"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "t.ra"
    simulation.code_unit.decl 5 in 0 always_comb hierarchy "t.u"
    simulation.code_unit.decl 6 in 0 always_comb hierarchy "t.r"
    simulation.code_unit.decl 7 in 0 always_comb hierarchy "t.l"
    simulation.code_unit.decl 8 in 0 always_comb hierarchy "t.ri"
    simulation.code_unit.decl 9 in 0 always_comb hierarchy "t.h"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %p0 = simulation.spawn @fa(%c) : !c -> !p
      %p1 = simulation.spawn @fb(%c) : !c -> !p
      %p2 = simulation.spawn @rb(%c) : !c -> !p
      %p3 = simulation.spawn @ra(%c) : !c -> !p
      %p4 = simulation.spawn @unrec(%c) : !c -> !p
      %p5 = simulation.spawn @rec(%c) : !c -> !p
      %p6 = simulation.spawn @left(%c) : !c -> !p
      %p7 = simulation.spawn @right(%c) : !c -> !p
      %p8 = simulation.spawn @hub(%c) : !c -> !p
      simulation.return
    }
    simulation.func @fa(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qa = simulation.context.storage %c[0] : !qr
      %qb = simulation.context.storage %c[1] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 2 : i8
      %v1 = arith.constant 11 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qa : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wa = simulation.managed.watch element %qa element [1, 0, 8] : !qr
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qr
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^b : !r1, !w, !qr, !w, !qr
    }
    simulation.func @fb(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %c[0] : !qr
      %qb = simulation.context.storage %c[1] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 4 : i8
      %v1 = arith.constant 13 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qb : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qr
      %wb = simulation.managed.watch element %qb element [1, 0, 8] : !qr
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^b : !r1, !w, !qr, !w, !qr
    }
    simulation.func @rb(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %qa = simulation.context.storage %c[3] : !qr
      %qb = simulation.context.storage %c[4] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 4 : i8
      %v1 = arith.constant 13 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qb : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qr
      %wb = simulation.managed.watch element %qb element [1, 0, 8] : !qr
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^b : !r1, !w, !qr, !w, !qr
    }
    simulation.func @ra(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      %qa = simulation.context.storage %c[3] : !qr
      %qb = simulation.context.storage %c[4] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 2 : i8
      %v1 = arith.constant 11 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qa : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wa = simulation.managed.watch element %qa element [1, 0, 8] : !qr
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qr
      simulation.suspend.any %en, %wa, %qa, %wb, %qb edges [0, 0, 0, 0, 0] to ^b : !r1, !w, !qr, !w, !qr
    }
    simulation.func @unrec(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 5 : i64}> {
      %qa = simulation.context.storage %c[5] : !qr
      %qb = simulation.context.storage %c[6] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %ar = simulation.context.storage %c[7] : !ar
      %z = arith.constant 0 : i64
      %v0 = arith.constant 2 : i8
      %v1 = arith.constant 11 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qa : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qr
      simulation.suspend.any %en, %ar, %wb, %qb edges [0, 0, 0, 0] to ^b : !r1, !ar, !w, !qr
    }
    simulation.func @rec(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 6 : i64}> {
      %qa = simulation.context.storage %c[5] : !qr
      %qb = simulation.context.storage %c[6] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 4 : i8
      %v1 = arith.constant 13 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qb : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wa = simulation.managed.watch element %qa element [0, 0, 8] : !qr
      simulation.suspend.any %en, %wa, %qa edges [0, 0, 0] to ^b : !r1, !w, !qr
    }
    simulation.func @left(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 7 : i64}> {
      %qh = simulation.context.storage %c[8] : !qr
      %ql = simulation.context.storage %c[9] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 4 : i8
      %v1 = arith.constant 13 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %ql : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wh = simulation.managed.watch element %qh element [0, 0, 8] : !qr
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^b : !r1, !w, !qr
    }
    simulation.func @right(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 8 : i64}> {
      %qh = simulation.context.storage %c[8] : !qr
      %qr = simulation.context.storage %c[10] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 6 : i8
      %v1 = arith.constant 15 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qr : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wh = simulation.managed.watch element %qh element [0, 0, 8] : !qr
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^b : !r1, !w, !qr
    }
    simulation.func @hub(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 9 : i64}> {
      %qh = simulation.context.storage %c[8] : !qr
      %ql = simulation.context.storage %c[9] : !qr
      %qr = simulation.context.storage %c[10] : !qr
      %en = simulation.context.storage %c[2] : !r1
      %z = arith.constant 0 : i64
      %v0 = arith.constant 2 : i8
      %v1 = arith.constant 11 : i8
      cf.br ^b
    ^b:
      %h = simulation.ref.load %qh : !qr -> !q
      simulation.container.write %h, %z, %v0 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !r1 -> i1
      cf.cond_br %e, ^s, ^j
    ^s:
      simulation.container.write %h, %z, %v1 : (!q, i64, i8) -> ()
      cf.br ^j
    ^j:
      %wl = simulation.managed.watch element %ql element [0, 0, 8] : !qr
      %wr = simulation.managed.watch element %qr element [0, 0, 8] : !qr
      simulation.suspend.any %en, %wl, %ql, %wr, %qr edges [0, 0, 0, 0, 0] to ^b : !r1, !w, !qr, !w, !qr
    }
  }
}
