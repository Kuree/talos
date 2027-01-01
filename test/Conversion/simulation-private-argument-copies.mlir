// RUN: talos-opt %s --talos-sim-private-argument-copies --split-input-file --verify-diagnostics | FileCheck %s

// Postponed calls ($strobe, final deferred task, $monitor) use private copies
// of static subroutine arguments/outputs/containers without touching design
// state, while Active calls and read-only ref aliases keep semantics
// (IEEE 1800-2023 4.4.2.9, 6.21, 7.10, 13.3.2, 13.4.2, 13.5.2, 16.4, 21.2.3).

!c = !simulation.context
!r1 = !simulation.ref<i1>
!r8 = !simulation.ref<i8>
!r32 = !simulation.ref<i32>
!q = !simulation.queue<i32, 0>
!rq = !simulation.ref<!q>
!ar32 = !simulation.argument_ref<i32>

simulation.design @strobe {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i8 static hierarchy "f.b" {simulation.subroutine_storage}
  simulation.storage.decl 1 in 0 : i8 static hierarchy "f.c" {simulation.subroutine_storage}
  simulation.storage.decl 2 in 0 : !q static hierarchy "f.q" {simulation.subroutine_storage}
  simulation.storage.decl 3 in 0 : i1 design hierarchy "s"
  simulation.storage.decl 4 in 0 : i32 static hierarchy "t.a" {simulation.subroutine_storage}
  simulation.storage.decl 5 in 0 : i32 static hierarchy "k.v" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 function hierarchy "f"
  simulation.code_unit.decl 2 in 0 function hierarchy "g"
  simulation.code_unit.decl 3 in 0 function hierarchy "h"
  simulation.code_unit.decl 4 in 0 function hierarchy "out"
  simulation.code_unit.decl 5 in 0 task hierarchy "t"
  simulation.code_unit.decl 6 in 0 function hierarchy "inc"
  simulation.code_unit.decl 7 in 0 function hierarchy "ins"
  simulation.code_unit.decl 8 in 0 function hierarchy "rd"
  simulation.code_unit.decl 9 in 0 initial hierarchy "s"
  simulation.code_unit.decl 10 in 0 initial hierarchy "i"
  simulation.code_unit.decl 11 in 0 observer hierarchy "o"
  simulation.code_unit.decl 12 in 0 fork hierarchy "m1"
  simulation.code_unit.decl 13 in 0 fork hierarchy "m2"
  // Indirect call (@g -> @f), unused captured descriptor (@h -> @f), active @init.
  // CHECK-LABEL: simulation.func private @f.__private(
  // CHECK-SAME: %[[B:[^ :]+]]: i8
  // CHECK-SAME: %[[PRIV:[^ :]+]]: !simulation.ref<i8>
  // CHECK-NOT: simulation.context.storage
  // CHECK: simulation.ref.store %[[B]] to %[[PRIV]]
  // CHECK-NEXT: %[[V:.+]] = simulation.ref.load %[[PRIV]]
  // CHECK-NEXT: %[[SUM:.+]] = arith.addi %[[V]], %[[V]]
  // CHECK-NEXT: simulation.return %[[SUM]]
  simulation.func private @f(%c: !c {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 0>} {
    %v = simulation.context.storage %c[0] : !r8
    simulation.ref.store %b to %v : i8, !r8
    %x = simulation.ref.load %v : !r8 -> i8
    %s = arith.addi %x, %x : i8
    simulation.return %s : i8
  }
  // CHECK-LABEL: simulation.func private @g.__private(
  // CHECK: simulation.call @f.__private(
  simulation.func private @g(%c: !c {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
    %r = simulation.call @f(%c, %b) : (!c, i8) -> i8
    simulation.return %r : i8
  }
  // CHECK-LABEL: simulation.func private @h.__private(
  // CHECK: simulation.call @f.__private(
  simulation.func private @h(%c: !c {simulation.capture_kind = 0 : i32}, %u: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i8 <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %k = arith.constant 1 : i8
    %r = simulation.call @f(%c, %k) : (!c, i8) -> i8
    simulation.return %r : i8
  }
  // Conditionally written static output (i8) and queue clone across two calls.
  // CHECK-LABEL: simulation.func private @out.__private(
  // CHECK-SAME: %[[OC:[^ :]+]]: !simulation.ref<i8>
  // CHECK-SAME: %[[OQ:[^ :]+]]: !simulation.ref<!simulation.queue<i32, 0>>
  // CHECK-NOT: simulation.context.storage
  // CHECK: simulation.ref.store %{{.+}} to %[[OC]]
  // CHECK: simulation.ref.store %{{.+}} to %[[OQ]]
  simulation.func private @out(%c: !c {simulation.capture_kind = 0 : i32}, %s: i1 {simulation.capture_kind = 1 : i32}, %in: !q {simulation.capture_kind = 1 : i32}) -> (i8, !q) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 1, 2>} {
    %oc = simulation.context.storage %c[1] : !r8
    %oq = simulation.context.storage %c[2] : !rq
    cf.cond_br %s, ^a, ^e
  ^a:
    %k = arith.constant 1 : i8
    simulation.ref.store %k to %oc : i8, !r8
    simulation.ref.store %in to %oq : !q, !rq
    cf.br ^e
  ^e:
    %v1 = simulation.ref.load %oc : !r8 -> i8
    %v2 = simulation.ref.load %oq : !rq -> !q
    simulation.return %v1, %v2 : i8, !q
  }
  // Static task in Postponed (final deferred assertion) vs Active (13.3.2, 16.4).
  // CHECK-LABEL: simulation.func private @t.__private(
  // CHECK-SAME: %[[TP:[^ :]+]]: !simulation.ref<i32>
  // CHECK-NOT: simulation.context.storage
  // CHECK: simulation.ref.store %{{.+}} to %[[TP]]
  simulation.func private @t(%c: !c {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 5 : i64, entry_kind = 12 : i32}> attributes {simulation.static_arguments = array<i64: 4>} {
    %p = simulation.context.storage %c[4] : !r32
    simulation.ref.store %a to %p : i32, !r32
    simulation.return
  }
  // Non-owner forwarding privatized static variable to read-only ref callee (13.5.2)
  // and persistent $monitor (21.2.3).
  simulation.func private @inc(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 6 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 2, 5>} {
    %k = arith.constant 1 : i32
    %v = simulation.context.storage %c[5] : !r32
    %x = simulation.ref.load %v : !r32 -> i32
    %n = arith.addi %x, %k : i32
    simulation.ref.store %n to %v : i32, !r32
    %q = simulation.context.storage %c[2] : !rq
    %qv = simulation.ref.load %q : !rq -> !q
    simulation.ref.store %qv to %q : !q, !rq
    simulation.return %n : i32
  }
  simulation.func private @inspect(%c: !c {simulation.capture_kind = 0 : i32}, %v: !ar32 {simulation.capture_kind = 1 : i32}) -> i32 <{code_unit_id = 7 : i64, entry_kind = 8 : i32}> {
    %r = simulation.argument_ref.load %v : !ar32 -> i32
    simulation.return %r : i32
  }
  // CHECK-LABEL: simulation.func private @read.__private(
  // CHECK-SAME: %[[RQ:[^ :]+]]: !simulation.ref<!simulation.queue<i32, 0>>
  // CHECK-SAME: %[[RP:[^ :]+]]: !simulation.ref<i32>
  // CHECK-NOT: simulation.context.storage
  // CHECK: simulation.call @inc.__private(%{{.+}}, %[[RQ]], %[[RP]])
  // CHECK: %[[REF:.+]] = simulation.argument_ref.from_ref %[[RP]]
  // CHECK: simulation.call @inspect(%{{.+}}, %[[REF]])
  simulation.func private @read(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 8 : i64, entry_kind = 8 : i32}> {
    %p = simulation.context.storage %c[5] : !r32
    %u = simulation.call @inc(%c) : (!c) -> i32
    %ref = simulation.argument_ref.from_ref %p : !r32 -> !ar32
    %r = simulation.call @inspect(%c, %ref) : (!c, !ar32) -> i32
    simulation.return %r : i32
  }
  // CHECK-LABEL: simulation.func @strobe(
  // CHECK: %[[A0:.+]] = simulation.ref.alloc
  // CHECK: %[[A1:.+]] = simulation.ref.alloc
  // CHECK: %[[CL:.+]] = simulation.container.clone
  // CHECK: %[[A2:.+]] = simulation.ref.alloc %[[CL]]
  // CHECK: %[[A4:.+]] = simulation.ref.alloc
  // CHECK: %[[A5:.+]] = simulation.ref.alloc
  // CHECK: simulation.call @g.__private(%{{.+}}, %{{.+}}, %[[A0]])
  // CHECK: simulation.call @h.__private(%{{.+}}, %[[A0]], %[[A0]])
  // CHECK: simulation.call @out.__private(%{{.+}}, %{{.+}}, %{{.+}}, %[[A1]], %[[A2]])
  // CHECK: simulation.call @out.__private(%{{.+}}, %{{.+}}, %{{.+}}, %[[A1]], %[[A2]])
  // CHECK: simulation.call @read.__private(%{{.+}}, %[[A2]], %[[A5]])
  // CHECK: simulation.task.call @t.__private(%{{.+}}, %{{.+}}, %[[A4]]) arguments 3 to ^bb1
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}, %s: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %in: !q {simulation.capture_kind = 1 : i32}) <{code_unit_id = 9 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %k8 = arith.constant 1 : i8
    %k32 = arith.constant 1 : i32
    %w = simulation.ref.load %s : !r1 -> i1
    %b0 = simulation.context.storage %c[0] : !r8
    %r0 = simulation.call @g(%c, %k8) : (!c, i8) -> i8
    %r1 = simulation.call @h(%c, %b0) : (!c, !r8) -> i8
    %o1, %q1 = simulation.call @out(%c, %w, %in) : (!c, i1, !q) -> (i8, !q)
    %o2, %q2 = simulation.call @out(%c, %w, %in) : (!c, i1, !q) -> (i8, !q)
    %rk = simulation.call @read(%c) : (!c) -> i32
    simulation.task.call @t(%c, %k32) arguments 2 to ^d : !c, i32
  ^d:
    simulation.return
  }
  // CHECK-LABEL: simulation.func @init(
  // CHECK: simulation.call @g(
  // CHECK: simulation.task.call @t(
  simulation.func @init(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 10 : i64, entry_kind = 1 : i32}> {
    %k8 = arith.constant 1 : i8
    %k32 = arith.constant 1 : i32
    %r = simulation.call @g(%c, %k8) : (!c, i8) -> i8
    simulation.task.call @t(%c, %k32) arguments 2 to ^d : !c, i32
  ^d:
    simulation.return
  }
  simulation.func private @obs(%c: !c {simulation.capture_kind = 0 : i32}) -> i1 <{code_unit_id = 11 : i64, entry_kind = 14 : i32}> {
    %t = arith.constant true
    simulation.return %t : i1
  }
  // CHECK-LABEL: simulation.func @m_loop(
  // CHECK: simulation.monitor.current
  // CHECK: ^bb2:
  // CHECK: %[[MQ:.+]] = simulation.ref.alloc
  // CHECK: %[[MV:.+]] = simulation.ref.alloc
  // CHECK: simulation.call @inc.__private(%{{.+}}, %[[MQ]], %[[MV]])
  // CHECK: simulation.call @inc.__private(%{{.+}}, %[[MQ]], %[[MV]])
  simulation.func @m_loop(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 12 : i64, entry_kind = 13 : i32, home_region = 16 : i32}> {
    cf.br ^d
  ^d:
    %cur = simulation.monitor.current
    cf.cond_br %cur, ^b, ^e
  ^b:
    %a = simulation.call @inc(%c) : (!c) -> i32
    %b = simulation.call @inc(%c) : (!c) -> i32
    simulation.suspend.forever to ^d <{resume_region = 16 : i32}>
  ^e:
    simulation.return
  }
  // CHECK-LABEL: simulation.func @m_obs(
  // CHECK: simulation.observer.reads_begin
  // CHECK: %[[OQ:.+]] = simulation.context.storage %{{.+}}[2]
  // CHECK: %[[OQV:.+]] = simulation.ref.load %[[OQ]]
  // CHECK: %[[OW:.+]] = simulation.managed.watch container_size %[[OQV]]
  // CHECK: simulation.observer.managed_read %{{.+}}, %[[OW]]
  // CHECK: simulation.container.clone %[[OQV]]
  simulation.func @m_obs(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 13 : i64, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
    cf.br ^d
  ^d:
    %cur = simulation.monitor.current
    cf.cond_br %cur, ^b, ^e
  ^b:
    simulation.observer.reads_begin %c
    %v = simulation.call @inc(%c) : (!c) -> i32
    %f = arith.constant false
    %null = simulation.managed.watch.null
    %o = simulation.observer.bind @obs values(%null : !simulation.managed_watch) captures 0 : !simulation.observer<i1>
    simulation.suspend.observe %o, %f conditions 0 edges [0] indices [-1] to ^d <{resume_region = 16 : i32}> : !simulation.observer<i1>, i1
  ^e:
    simulation.return
  }
}

// -----

// A static function or task calling a helper that reads its static argument
// shares the evaluation's single private copy (4.4.2.9, 13.3.2, 13.4.2).
!c = !simulation.context
!r8 = !simulation.ref<i8>
!r32 = !simulation.ref<i32>

simulation.design @callee_reads {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i8 static hierarchy "f.b" {simulation.subroutine_storage}
  simulation.storage.decl 1 in 0 : i32 static hierarchy "t.a" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 function hierarchy "p"
  simulation.code_unit.decl 2 in 0 function hierarchy "f"
  simulation.code_unit.decl 3 in 0 function hierarchy "pt"
  simulation.code_unit.decl 4 in 0 task hierarchy "t"
  simulation.code_unit.decl 5 in 0 initial hierarchy "s"
  // CHECK-LABEL: simulation.func private @peek.__private(
  // CHECK-SAME: %[[PP:[^ :]+]]: !simulation.ref<i8>
  // CHECK-NOT: simulation.context.storage
  // CHECK: %[[PV:.+]] = simulation.ref.load %[[PP]]
  simulation.func private @peek(%c: !c {simulation.capture_kind = 0 : i32}) -> i8 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %v = simulation.context.storage %c[0] : !r8
    %x = simulation.ref.load %v : !r8 -> i8
    simulation.return %x : i8
  }
  // CHECK-LABEL: simulation.func private @f.__private(
  // CHECK-SAME: %[[FB:[^ :]+]]: i8
  // CHECK-SAME: %[[FP:[^ :]+]]: !simulation.ref<i8>
  // CHECK: simulation.ref.store %[[FB]] to %[[FP]]
  // CHECK-NEXT: simulation.call @peek.__private(%{{.+}}, %[[FP]])
  simulation.func private @f(%c: !c {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 0>} {
    %v = simulation.context.storage %c[0] : !r8
    simulation.ref.store %b to %v : i8, !r8
    %r = simulation.call @peek(%c) : (!c) -> i8
    simulation.return %r : i8
  }
  // CHECK-LABEL: simulation.func private @peekt.__private(
  // CHECK-SAME: %[[TPP:[^ :]+]]: !simulation.ref<i32>
  // CHECK-NOT: simulation.context.storage
  // CHECK: simulation.ref.load %[[TPP]]
  simulation.func private @peekt(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %v = simulation.context.storage %c[1] : !r32
    %x = simulation.ref.load %v : !r32 -> i32
    simulation.return %x : i32
  }
  // CHECK-LABEL: simulation.func private @t.__private(
  // CHECK-SAME: %[[TTP:[^ :]+]]: !simulation.ref<i32>
  // CHECK: simulation.call @peekt.__private(%{{.+}}, %[[TTP]])
  simulation.func private @t(%c: !c {simulation.capture_kind = 0 : i32}, %a: i32 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 4 : i64, entry_kind = 12 : i32}> attributes {simulation.static_arguments = array<i64: 1>} {
    %v = simulation.context.storage %c[1] : !r32
    simulation.ref.store %a to %v : i32, !r32
    %r = simulation.call @peekt(%c) : (!c) -> i32
    simulation.return
  }
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %k8 = arith.constant 1 : i8
    %k32 = arith.constant 1 : i32
    %r = simulation.call @f(%c, %k8) : (!c, i8) -> i8
    simulation.task.call @t(%c, %k32) arguments 2 to ^d : !c, i32
  ^d:
    simulation.return
  }
}

// -----

// Virtual method call in postponed evaluation dispatches through guarded
// concrete-class checks while preserving null-handle failure (4.4.2.9, 8.4, 8.20).
!c = !simulation.context
!r32 = !simulation.ref<i32>
!B = !simulation.class_handle<@B>
!D = !simulation.class_handle<@D>

simulation.design @virtual_dispatch {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 static hierarchy "s.k" {simulation.subroutine_storage}
  simulation.storage.decl 1 in 0 : !B design hierarchy "obj"
  simulation.class.decl @B id 1 <{is_abstract = false, is_final = false, is_interface = false}>
  simulation.class.decl @D id 2 extends @B <{is_abstract = false, is_final = false, is_interface = false}>
  simulation.code_unit.decl 1 in 0 function hierarchy "st"
  simulation.code_unit.decl 2 in 0 function hierarchy "b"
  simulation.code_unit.decl 3 in 0 function hierarchy "d"
  simulation.code_unit.decl 4 in 0 initial hierarchy "s"
  simulation.class.method @B_get of @B slot 0 signature_id 11 implemented_by @b_get : (!c, !B) -> i32 <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
  simulation.class.method @D_get of @D slot 0 signature_id 11 implemented_by @d_get : (!c, !D) -> i32 <{is_final = false, is_pure = false, is_static = false, is_task = false, is_virtual = true}>
  // CHECK-LABEL: simulation.func private @step.__private(
  // CHECK-SAME: %[[SP:[^ :]+]]: !simulation.ref<i32>
  // CHECK-NOT: simulation.context.storage
  // CHECK: simulation.ref.store %{{.+}} to %[[SP]]
  simulation.func private @step(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 0>} {
    %k1 = arith.constant 1 : i32
    %k = simulation.context.storage %c[0] : !r32
    simulation.ref.store %k1 to %k : i32, !r32
    simulation.return %k1 : i32
  }
  simulation.func private @b_get(%c: !c {simulation.capture_kind = 0 : i32}, %this: !B {simulation.capture_kind = 1 : i32}) -> i32 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
    %k = arith.constant 10 : i32
    simulation.return %k : i32
  }
  // CHECK-LABEL: simulation.func private @d_get.__private(
  // CHECK-SAME: %[[DP:[^ :]+]]: !simulation.ref<i32>
  // CHECK: simulation.call @step.__private(%{{.+}}, %[[DP]])
  simulation.func private @d_get(%c: !c {simulation.capture_kind = 0 : i32}, %this: !D {simulation.capture_kind = 1 : i32}) -> i32 <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %v = simulation.call @step(%c) : (!c) -> i32
    simulation.return %v : i32
  }
  // CHECK-LABEL: simulation.func @strobe(
  // CHECK: %[[VA:.+]] = simulation.ref.alloc
  // CHECK: %[[OBJ:.+]] = simulation.ref.load
  // CHECK: %[[ISN:.+]] = simulation.managed.is_null %[[OBJ]]
  // CHECK: cf.cond_br %[[ISN]]
  // CHECK: %[[NULL:.+]] = simulation.class.null : !simulation.class_handle<@B>
  // CHECK: simulation.class.virtual_call %[[NULL]][@B_get]
  // CHECK: %[[CAST:.+]] = simulation.class.cast %[[OBJ]] : !simulation.class_handle<@B> to !simulation.class_handle<@D>
  // CHECK: simulation.class.direct_call @d_get.__private %[[CAST]](%[[VA]])
  // CHECK: simulation.class.direct_call @b_get %[[OBJ]]()
  // CHECK: simulation.class.is_instance %[[OBJ]] is @D
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %slot = simulation.context.storage %c[1] : !simulation.ref<!B>
    %obj = simulation.ref.load %slot : !simulation.ref<!B> -> !B
    %v = simulation.class.virtual_call %obj[@B_get] slot 0 signature_id 11() : (!B) -> i32
    simulation.return
  }
}

// -----

// Making an associative array entry for a reference (7.8.7, 13.5.2) writes a
// private copy via assoc.write during $strobe (direct storage and ref arg),
// while Active calls keep argument_ref.store (4.4.2.9).
!c = !simulation.context
!a = !simulation.assoc_array<i32, i32, true, false>
!ra = !simulation.ref<!a>
!ara = !simulation.argument_ref<!a>
!ar32 = !simulation.argument_ref<i32>
!rp32 = !simulation.reference_path<i32>

simulation.design @made_entry {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !a design hierarchy "m0"
  simulation.storage.decl 1 in 0 : !a design hierarchy "m1"
  simulation.code_unit.decl 1 in 0 function hierarchy "g"
  simulation.code_unit.decl 2 in 0 function hierarchy "ga"
  simulation.code_unit.decl 3 in 0 initial hierarchy "s"
  simulation.code_unit.decl 4 in 0 initial hierarchy "i"
  // CHECK-LABEL: simulation.func private @get(
  // CHECK: simulation.argument_ref.store
  // CHECK-NOT: makes_referenced_element
  // CHECK-LABEL: simulation.func private @get.__private(
  // CHECK-SAME: %[[M0:[^ :]+]]: !simulation.ref<!simulation.assoc_array
  // CHECK: %[[A0:.+]] = simulation.ref.load %[[M0]]
  // CHECK-NOT: simulation.argument_ref.store
  // CHECK: simulation.assoc.write %[[A0]]
  // CHECK-NOT: simulation.argument_ref.store
  simulation.func private @get(%c: !c {simulation.capture_kind = 0 : i32}, %k: i32 {simulation.capture_kind = 1 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
    %z = arith.constant 0 : i32
    %m = simulation.context.storage %c[0] : !ra
    %arr = simulation.ref.load %m : !ra -> !a
    %own = simulation.argument_ref.from_ref %m : !ra -> !ara
    %p = simulation.reference_path.assoc %c, %arr[%k] watching %own : (!c, !a, i32, !ara) -> !rp32
    %e = simulation.argument_ref.from_path %p : !rp32 -> !ar32
    simulation.argument_ref.store %z to %e {simulation.makes_referenced_element} : i32, !ar32
    %v = simulation.argument_ref.load %e : !ar32 -> i32
    simulation.return %v : i32
  }
  // CHECK-LABEL: simulation.func private @get_arg(
  simulation.func private @get_arg(%c: !c {simulation.capture_kind = 0 : i32}, %own: !ara {simulation.capture_kind = 1 : i32}, %k: i32 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
    %z = arith.constant 0 : i32
    %arr = simulation.argument_ref.load %own : !ara -> !a
    %p = simulation.reference_path.assoc %c, %arr[%k] watching %own : (!c, !a, i32, !ara) -> !rp32
    %e = simulation.argument_ref.from_path %p : !rp32 -> !ar32
    simulation.argument_ref.store %z to %e {simulation.makes_referenced_element} : i32, !ar32
    simulation.return
  }
  // CHECK-LABEL: simulation.func @strobe(
  // CHECK: %[[C0:.+]] = simulation.ref.alloc
  // CHECK: %[[M1:.+]] = simulation.context.storage %{{.+}}[1]
  // CHECK: %[[V1:.+]] = simulation.ref.load %[[M1]]
  // CHECK: %[[CL1:.+]] = simulation.container.clone %[[V1]]
  // CHECK: %[[C1:.+]] = simulation.ref.alloc %[[CL1]]
  // CHECK: simulation.call @get.__private(%{{.+}}, %{{.+}}, %[[C0]])
  // CHECK: %[[OWN1:.+]] = simulation.argument_ref.from_ref %[[C1]]
  // CHECK: simulation.call @get_arg.__private(%{{.+}}, %[[OWN1]], %{{.+}})
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %k = arith.constant 3 : i32
    %v = simulation.call @get(%c, %k) : (!c, i32) -> i32
    %m1 = simulation.context.storage %c[1] : !ra
    %own1 = simulation.argument_ref.from_ref %m1 : !ra -> !ara
    simulation.call @get_arg(%c, %own1, %k) : (!c, !ara, i32) -> ()
    simulation.return
  }
  // CHECK-LABEL: simulation.func @init(
  // CHECK: simulation.call @get(
  simulation.func @init(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
    %k = arith.constant 3 : i32
    %v = simulation.call @get(%c, %k) : (!c, i32) -> i32
    simulation.return
  }
}

// -----

// A net delay evaluator writes real static variables (13.4.1, 13.4.2, 28.16).
!c = !simulation.context
!r32 = !simulation.ref<i32>
!n1 = !simulation.net<!simulation.logic<1>>

simulation.design @net_delay_writes_real {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i32 static hierarchy "l.l" {simulation.subroutine_storage}
  simulation.net.decl 0 in 0 : !simulation.logic<1> design hierarchy "y"
  simulation.code_unit.decl 1 in 0 function hierarchy "l"
  simulation.code_unit.decl 2 in 0 observer hierarchy "e"
  simulation.code_unit.decl 3 in 0 observer hierarchy "b"
  simulation.code_unit.decl 4 in 0 root_initializer hierarchy "r"
  // CHECK-LABEL: simulation.design @net_delay_writes_real
  // CHECK-NOT: @lat.__private
  // CHECK-NOT: @eval.__private
  // CHECK-LABEL: simulation.func private @bind(
  // CHECK-NOT: simulation.ref.alloc
  // CHECK: simulation.call @eval(
  simulation.func private @lat(%c: !c {simulation.capture_kind = 0 : i32}, %x: i32 {simulation.capture_kind = 1 : i32}) -> i32 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 0>} {
    %p = simulation.context.storage %c[0] : !r32
    simulation.ref.store %x to %p : i32, !r32
    %v = simulation.ref.load %p : !r32 -> i32
    simulation.return %v : i32
  }
  simulation.func private @eval(%c: !c {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 2 : i64, entry_kind = 14 : i32}> {
    %k = arith.constant 2 : i32
    %v = simulation.call @lat(%c, %k) : (!c, i32) -> i32
    %t = arith.extui %v : i32 to i192
    simulation.return %t : i192
  }
  simulation.func private @bind(%c: !c {simulation.capture_kind = 0 : i32}) -> i192 <{code_unit_id = 3 : i64, entry_kind = 14 : i32}> {
    %v = simulation.call @eval(%c) : (!c) -> i192
    simulation.return %v : i192
  }
  simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 0 : i32}> {
    %net = simulation.context.net %c[0] : !n1
    simulation.net.attach_delay_evaluator %c, %net using @bind id 3 : !n1
    simulation.return
  }
}

// -----

// Negative cases: forced static arg (10.6.2), write to design variable, and
// mutating ref alias to another function's static variable are rejected (4.4.2.9).
!c = !simulation.context
!r8 = !simulation.ref<i8>
!r32 = !simulation.ref<i32>
!ar32 = !simulation.argument_ref<i32>

simulation.design @forced {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i8 static hierarchy "f.b" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 function hierarchy "f"
  simulation.code_unit.decl 2 in 0 initial hierarchy "i"
  simulation.code_unit.decl 3 in 0 initial hierarchy "s"
  simulation.func @init(%c: !c {simulation.capture_kind = 0 : i32}, %b: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
    %k = arith.constant 1 : i8
    // expected-note @below {{the variable is overridden here}}
    simulation.override %b = %k assign false : !r8, i8
    simulation.return
  }
  simulation.func private @f(%c: !c {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) -> i8 <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 0>} {
    %v = simulation.context.storage %c[0] : !r8
    simulation.ref.store %b to %v : i8, !r8
    %x = simulation.ref.load %v : !r8 -> i8
    simulation.return %x : i8
  }
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %k = arith.constant 1 : i8
    // expected-error @below {{the static function 'f' cannot be called where nothing may be written, because a force or a procedural continuous assignment holds its argument 'f.b'}}
    %r = simulation.call @f(%c, %k) : (!c, i8) -> i8
    simulation.return
  }
}

simulation.design @bad_writes {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : i8 static hierarchy "f.b" {simulation.subroutine_storage}
  simulation.storage.decl 1 in 0 : i8 design hierarchy "v"
  simulation.storage.decl 2 in 0 : i32 static hierarchy "g.k" {simulation.subroutine_storage}
  simulation.code_unit.decl 1 in 0 function hierarchy "f"
  simulation.code_unit.decl 2 in 0 function hierarchy "g"
  simulation.code_unit.decl 3 in 0 function hierarchy "m"
  simulation.code_unit.decl 4 in 0 function hierarchy "b"
  simulation.code_unit.decl 5 in 0 initial hierarchy "s"
  simulation.func private @f(%c: !c {simulation.capture_kind = 0 : i32}, %b: i8 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 0>} {
    %a = simulation.context.storage %c[0] : !r8
    simulation.ref.store %b to %a : i8, !r8
    %v = simulation.context.storage %c[1] : !r8
    // expected-error @below {{changes 'v' during $strobe}}
    simulation.ref.store %b to %v : i8, !r8
    simulation.return
  }
  simulation.func private @g(%c: !c {simulation.capture_kind = 0 : i32}) -> i32 <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> attributes {simulation.static_arguments = array<i64: 2>} {
    %k2 = arith.constant 2 : i32
    %k = simulation.context.storage %c[2] : !r32
    simulation.ref.store %k2 to %k : i32, !r32
    simulation.return %k2 : i32
  }
  simulation.func private @mut(%c: !c {simulation.capture_kind = 0 : i32}, %v: !ar32 {simulation.capture_kind = 1 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
    %k9 = arith.constant 9 : i32
    // expected-error @below {{changes 'g.k' during $strobe}}
    simulation.argument_ref.store %k9 to %v : i32, !ar32
    simulation.return
  }
  simulation.func private @bad(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
    %k = simulation.context.storage %c[2] : !r32
    %u = simulation.call @g(%c) : (!c) -> i32
    %ref = simulation.argument_ref.from_ref %k : !r32 -> !ar32
    simulation.call @mut(%c, %ref) : (!c, !ar32) -> ()
    simulation.return
  }
  simulation.func @strobe(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 5 : i64, entry_kind = 1 : i32, home_region = 16 : i32}> {
    %k = arith.constant 1 : i8
    simulation.call @f(%c, %k) : (!c, i8) -> ()
    simulation.call @bad(%c) : (!c) -> ()
    simulation.return
  }
}
