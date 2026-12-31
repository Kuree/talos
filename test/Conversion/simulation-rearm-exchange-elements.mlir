// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph))' | FileCheck %s
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' -o /dev/null

// 1-bit 2-state scalar exchange whose guard uses an unmodeled external
// comparison uses the general Active re-arm plan with value recheck
// (IEEE 1800-2023 4.4.2, 4.7, 9.4.2).
// CHECK-LABEL: simulation.design @scalar_cmp
// CHECK-NOT: schedule.exchange_countdown
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: schedule.eval.body
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
// CHECK-NEXT: ^[[RECHECK]]:
// CHECK: arith.cmpi ne
// CHECK: cf.cond_br %{{.*}}, ^bb1, ^[[REARM:bb[0-9]+]]
// CHECK-NEXT: ^[[REARM]]:
// CHECK-NEXT: simulation.suspend.any
// CHECK-LABEL: simulation.func @b(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
!ref1 = !simulation.ref<i1>
!ref32 = !simulation.ref<i32>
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
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref1
      %y = simulation.context.storage %ctx[1] : !ref1
      %lhs = simulation.context.storage %ctx[2] : !ref32
      %rhs = simulation.context.storage %ctx[3] : !ref32
      %z = simulation.context.storage %ctx[4] : !ref1
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %x : i1, !ref1
      %lv = simulation.ref.load %lhs : !ref32 -> i32
      %rv = simulation.ref.load %rhs : !ref32 -> i32
      %gt = arith.cmpi sgt, %lv, %rv : i32
      cf.cond_br %gt, ^set, ^join
    ^set:
      simulation.ref.store %true to %x : i1, !ref1
      cf.br ^join
    ^join:
      %yv = simulation.ref.load %y : !ref1 -> i1
      simulation.ref.store %yv to %z : i1, !ref1
      simulation.suspend.any %lhs, %rhs, %y edges [0, 0, 0] to ^body : !ref32, !ref32, !ref1
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref1
      %y = simulation.context.storage %ctx[1] : !ref1
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %y : i1, !ref1
      %xv = simulation.ref.load %x : !ref1 -> i1
      cf.cond_br %xv, ^set, ^join
    ^set:
      simulation.ref.store %true to %y : i1, !ref1
      cf.br ^join
    ^join:
      simulation.suspend.any %x edges [0] to ^body : !ref1
    }
  }
}

// -----

// Both peers watch container elements (4-state queue bit-slice, real/shortreal
// dynamic arrays, string/int associative arrays) alongside wide (>64, >128)
// packed struct/union values. The general re-arm snapshots and rechecks every
// watched element quietly and rebuilds managed watches after the delay.
// CHECK-LABEL: simulation.design @both_element_watches
// CHECK-NOT: schedule.exchange_countdown
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @b(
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
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@a], schedule.active_preemption_rearm}
// CHECK: simulation.logic.compare case_ne
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @a(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
!l1 = !simulation.logic<1>
!l8 = !simulation.logic<8>
!l160 = !simulation.logic<160>
!q8 = !simulation.queue<!l8, 0>
!da = !simulation.dynamic_array<f64>
!daf = !simulation.dynamic_array<f32>
!as = !simulation.assoc_array<!simulation.string, i72, false, false>
!ai = !simulation.assoc_array<i32, !l160, true, false>
!st = !simulation.packed_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = i64, ordinal = 1, packedOffset = 8>]>
!un = !simulation.packed_union<fields = [#simulation.field<name = "b", type = i1, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !l1, ordinal = 1, packedOffset = 0>], isTagged = false>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @both_element_watches {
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
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.b"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.a"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<!st>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<!l1>
      %qb = simulation.context.storage %ctx[2] : !simulation.ref<!q8>
      %da = simulation.context.storage %ctx[3] : !simulation.ref<!da>
      %as = simulation.context.storage %ctx[4] : !simulation.ref<!as>
      %ai = simulation.context.storage %ctx[5] : !simulation.ref<!ai>
      %un = simulation.context.storage %ctx[6] : !simulation.ref<!un>
      %daf = simulation.context.storage %ctx[8] : !simulation.ref<!daf>
      %zero = simulation.logic.constant false, false : !l1
      %one = simulation.logic.constant true, false : !l1
      cf.br ^body
    ^body:
      simulation.ref.store %zero to %y : !l1, !simulation.ref<!l1>
      %xv = simulation.ref.load %x : !simulation.ref<!st> -> !st
      %xf = simulation.packed.flatten %xv : (!st) -> i72
      %z72 = arith.constant 0 : i72
      %nz = arith.cmpi ne, %xf, %z72 : i72
      cf.cond_br %nz, ^set, ^join
    ^set:
      simulation.ref.store %one to %y : !l1, !simulation.ref<!l1>
      cf.br ^join
    ^join:
      %wq = simulation.managed.watch element %qb element [0, 1, 3] : !simulation.ref<!q8>
      %wd = simulation.managed.watch element %da element [0, 0, 64] : !simulation.ref<!da>
      %wf = simulation.managed.watch element %daf element [0, 0, 32] : !simulation.ref<!daf>
      %ws = simulation.managed.watch element %as element [1, 0, 72, 107] : !simulation.ref<!as>
      %wi = simulation.managed.watch element %ai element [3, 0, 160] : !simulation.ref<!ai>
      simulation.suspend.any %x, %un, %wq, %qb, %wd, %da, %wf, %daf, %ws, %as, %wi, %ai edges [0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0] to ^body : !simulation.ref<!st>, !simulation.ref<!un>, !simulation.managed_watch, !simulation.ref<!q8>, !simulation.managed_watch, !simulation.ref<!da>, !simulation.managed_watch, !simulation.ref<!daf>, !simulation.managed_watch, !simulation.ref<!as>, !simulation.managed_watch, !simulation.ref<!ai>
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !simulation.ref<!st>
      %y = simulation.context.storage %ctx[1] : !simulation.ref<!l1>
      %qa = simulation.context.storage %ctx[7] : !simulation.ref<!q8>
      %e = simulation.context.storage %ctx[6] : !simulation.ref<!un>
      %c0 = arith.constant 0 : i64
      %v0 = arith.constant 2 : i72
      %v1 = arith.constant 11 : i72
      %s0 = simulation.packed.unflatten %v0 : (i72) -> !st
      %s1 = simulation.packed.unflatten %v1 : (i72) -> !st
      cf.br ^body
    ^body:
      simulation.ref.store %s0 to %x : !st, !simulation.ref<!st>
      %qv = simulation.ref.load %qa : !simulation.ref<!q8> -> !q8
      %el = simulation.container.read %qv, %c0 : (!q8, i64) -> !l8
      %ok = simulation.logic.is_true %el : !l8
      cf.cond_br %ok, ^set, ^join
    ^set:
      simulation.ref.store %s1 to %x : !st, !simulation.ref<!st>
      cf.br ^join
    ^join:
      %w = simulation.managed.watch element %qa element [0, 0, 8] : !simulation.ref<!q8>
      simulation.suspend.any %y, %w, %qa, %e edges [0, 0, 0, 4] to ^body : !simulation.ref<!l1>, !simulation.managed_watch, !simulation.ref<!q8>, !simulation.ref<!un>
    }
  }
}

// -----

// Direct queue-to-queue default-and-override exchange (4.4.2, 4.7, 9.2.2.2.1).
// CHECK-LABEL: simulation.design @queue_to_queue
// CHECK-NOT: schedule.exchange_countdown
// CHECK-NOT: simulation.scheduler.cohort
// CHECK-LABEL: simulation.func @a(
// CHECK: simulation.container.read
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
// CHECK-NEXT: ^[[RECHECK]]:
// CHECK: simulation.container.read
// CHECK: arith.cmpi ne
// CHECK: cf.cond_br %{{.*}}, ^bb1, ^[[REARM:bb[0-9]+]]
// CHECK-NEXT: ^[[REARM]]:
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @b(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @queue_to_queue {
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
      %q = simulation.context.storage %ctx[0] : !qref
      %r = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      %qh0 = simulation.ref.load %q : !qref -> !q
      simulation.container.write %qh0, %c0, %v2 : (!q, i64, i8) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %qh1 = simulation.ref.load %q : !qref -> !q
      simulation.container.write %qh1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wr = simulation.managed.watch element %r element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wr, %r edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %q = simulation.context.storage %ctx[0] : !qref
      %r = simulation.context.storage %ctx[1] : !qref
      %c0 = arith.constant 0 : i64
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      %z8 = arith.constant 0 : i8
      cf.br ^body
    ^body:
      %rh0 = simulation.ref.load %r : !qref -> !q
      simulation.container.write %rh0, %c0, %v4 : (!q, i64, i8) -> ()
      %qh = simulation.ref.load %q : !qref -> !q
      %qv = simulation.container.read %qh, %c0 : (!q, i64) -> i8
      %nz = arith.cmpi ne, %qv, %z8 : i8
      cf.cond_br %nz, ^set, ^join
    ^set:
      %rh1 = simulation.ref.load %r : !qref -> !q
      simulation.container.write %rh1, %c0, %v13 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wq = simulation.managed.watch element %q element [0, 0, 8] : !qref
      simulation.suspend.any %wq, %q edges [0, 0] to ^body : !simulation.managed_watch, !qref
    }
  }
}

// -----

// Three-process ring of queues: @a waits to re-arm after @b and @c complete
// (IEEE 1800-2023 4.4.2, 4.7, 9.4.2).
// CHECK-LABEL: simulation.design @ring_three
// CHECK-NOT: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @a(
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@b, @c], schedule.active_preemption_rearm}
// CHECK-NEXT: ^[[RECHECK]]:
// CHECK: simulation.container.read
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @b(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @c(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
!q = !simulation.queue<i8, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @ring_three {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : !q design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.c"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @c(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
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
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qa : !qref -> !q
      simulation.container.write %h1, %c0, %v11 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wc = simulation.managed.watch element %qc element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wc, %qc edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qa = simulation.context.storage %ctx[0] : !qref
      %qb = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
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
    simulation.func @c(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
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
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qc : !qref -> !q
      simulation.container.write %h1, %c0, %v15 : (!q, i64, i8) -> ()
      cf.br ^join
    ^join:
      %wb = simulation.managed.watch element %qb element [0, 0, 8] : !qref
      simulation.suspend.any %en, %wb, %qb edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
  }
}

// -----

// Overlapping pairs sharing a central hub process (@hub <-> @left, @hub <-> @right)
// form one three-process SCC broken by a single re-arm handoff on @hub.
// CHECK-LABEL: simulation.design @hub_overlapping
// CHECK-NOT: schedule.exchange_countdown
// CHECK-LABEL: simulation.func @hub(
// CHECK: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]] <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@left, @right], schedule.active_preemption_rearm}
// CHECK: simulation.managed.watch element
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @left(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
// CHECK-LABEL: simulation.func @right(
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.any
!q = !simulation.queue<f64, 0>
!qref = !simulation.ref<!q>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @hub_overlapping {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : !q design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.hub"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.left"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "t.right"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %h = simulation.spawn @hub(%ctx) : !simulation.context -> !simulation.process
      %l = simulation.spawn @left(%ctx) : !simulation.context -> !simulation.process
      %r = simulation.spawn @right(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @hub(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %qh = simulation.context.storage %ctx[0] : !qref
      %ql = simulation.context.storage %ctx[1] : !qref
      %qr = simulation.context.storage %ctx[2] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v0 = arith.constant 1.0 : f64
      %v1 = arith.constant 2.0 : f64
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qh : !qref -> !q
      simulation.container.write %h0, %c0, %v0 : (!q, i64, f64) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qh : !qref -> !q
      simulation.container.write %h1, %c0, %v1 : (!q, i64, f64) -> ()
      cf.br ^join
    ^join:
      %wl = simulation.managed.watch element %ql element [0, 0, 64] : !qref
      %wr = simulation.managed.watch element %qr element [0, 0, 64] : !qref
      simulation.suspend.any %en, %wl, %ql, %wr, %qr edges [0, 0, 0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref, !simulation.managed_watch, !qref
    }
    simulation.func @left(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %qh = simulation.context.storage %ctx[0] : !qref
      %ql = simulation.context.storage %ctx[1] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v0 = arith.constant 3.0 : f64
      %v1 = arith.constant 4.0 : f64
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %ql : !qref -> !q
      simulation.container.write %h0, %c0, %v0 : (!q, i64, f64) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %ql : !qref -> !q
      simulation.container.write %h1, %c0, %v1 : (!q, i64, f64) -> ()
      cf.br ^join
    ^join:
      %wh = simulation.managed.watch element %qh element [0, 0, 64] : !qref
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
    simulation.func @right(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %qh = simulation.context.storage %ctx[0] : !qref
      %qr = simulation.context.storage %ctx[2] : !qref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v0 = arith.constant 5.0 : f64
      %v1 = arith.constant 6.0 : f64
      cf.br ^body
    ^body:
      %h0 = simulation.ref.load %qr : !qref -> !q
      simulation.container.write %h0, %c0, %v0 : (!q, i64, f64) -> ()
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^set, ^join
    ^set:
      %h1 = simulation.ref.load %qr : !qref -> !q
      simulation.container.write %h1, %c0, %v1 : (!q, i64, f64) -> ()
      cf.br ^join
    ^join:
      %wh = simulation.managed.watch element %qh element [0, 0, 64] : !qref
      simulation.suspend.any %en, %wh, %qh edges [0, 0, 0] to ^body : !simulation.ref<i1>, !simulation.managed_watch, !qref
    }
  }
}
