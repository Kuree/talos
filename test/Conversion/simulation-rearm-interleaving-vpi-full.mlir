// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph))' -o %t.full 2>&1 | FileCheck %s --check-prefix=TRACE
// RUN: FileCheck %s --check-prefix=LOWER < %t.full
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph))' -o /dev/null 2>&1 | FileCheck %s --check-prefix=READ

// IEEE 1800-2023 4.7, 9.4.2: with --vpi=full too, a pulse cycle of always_comb
// processes runs in a terminating legal Active interleaving. A foreign write
// can land in a handoff window (38.34, 38.36.1), so only virtual re-arms,
// which compare every watched value after the window, are realized.

// Each process writes a default and then conditionally the value that the
// other one watches. buffer runs whole and hands off to tx; its continuation
// compares evict and send with their values before the handoff and either
// runs the body again or encounters the original event control.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=0 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// READ: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=0 alternatives=1
// READ-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// LOWER-LABEL: simulation.design @pulse_pair
// LOWER-LABEL: simulation.func @buffer(
// LOWER: simulation.ref.store %true
// LOWER: simulation.time.constant 0
// LOWER-NEXT: %[[EVICT:[0-9]+]] = simulation.ref.load
// LOWER-NEXT: %[[SEND:[0-9]+]] = simulation.ref.load
// LOWER-NEXT: simulation.suspend.delay %{{.*}} to ^[[RECHECK:bb[0-9]+]]({{.*}}%[[EVICT]], %[[SEND]] : {{.*}}) <{resume_region = 2 : i32, {{.*}}}> {schedule.active_preemption_after = [@tx], schedule.active_preemption_rearm}
// LOWER-NEXT: ^[[RECHECK]](
// LOWER: arith.cmpi ne
// LOWER: arith.cmpi ne
// LOWER: cf.cond_br %{{.*}}, ^bb1({{.*}}), ^[[ARM:bb[0-9]+]](
// LOWER-NEXT: ^[[ARM]](
// LOWER-NEXT: simulation.suspend.any
// LOWER-LABEL: simulation.func @tx(
// LOWER-NOT: simulation.suspend.delay
// LOWER: simulation.suspend.any
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @pulse_pair {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.buffer"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.tx"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @buffer(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @tx(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @buffer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %send = simulation.context.storage %ctx[0] : !ref
      %dirty = simulation.context.storage %ctx[2] : !ref
      %evict = simulation.context.storage %ctx[3] : !ref
      %next = simulation.context.storage %ctx[4] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %dirty : i1, !ref
      %e = simulation.ref.load %evict : !ref -> i1
      %ne = arith.xori %e, %true : i1
      simulation.ref.store %ne to %next : i1, !ref
      %s = simulation.ref.load %send : !ref -> i1
      cf.cond_br %s, ^set, ^join
    ^set:
      simulation.ref.store %true to %dirty : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %evict, %send edges [0, 0] to ^body : !ref, !ref
    }
    simulation.func @tx(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %ret = simulation.context.storage %ctx[1] : !ref
      %dirty = simulation.context.storage %ctx[2] : !ref
      %evict = simulation.context.storage %ctx[3] : !ref
      %next = simulation.context.storage %ctx[5] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %evict : i1, !ref
      %d = simulation.ref.load %dirty : !ref -> i1
      simulation.ref.store %d to %next : i1, !ref
      %r = simulation.ref.load %ret : !ref -> i1
      cf.cond_br %r, ^set, ^join
    ^set:
      simulation.ref.store %true to %evict : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %dirty, %ret edges [0, 0] to ^body : !ref, !ref
    }
  }
}

// -----

// a reads q, then writes evict, which b reads, before it reads dirty, which
// b writes. Under --vpi=read the closed world certifies a cut of a after its
// evict writes; q crosses that cut. Under --vpi=full a put to q while a is
// cut would be lost, so a runs whole and hands off after its complete body.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// READ: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=2
// READ-NEXT: talos Active re-arm interleaving realized: source-ordered cut
// LOWER-LABEL: simulation.design @prefix_input
// LOWER-LABEL: simulation.func @a(
// LOWER-NOT: simulation.suspend.delay
// LOWER: arith.xori
// LOWER-NEXT: simulation.ref.store
// LOWER-NOT: simulation.ref.store
// LOWER: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
// LOWER-LABEL: simulation.func @b(
// LOWER-NOT: simulation.suspend.delay
// LOWER: simulation.suspend.any
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @prefix_input {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %evict = simulation.context.storage %ctx[2] : !ref
      %dirty = simulation.context.storage %ctx[3] : !ref
      %x = simulation.context.storage %ctx[4] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      %v = simulation.ref.load %q : !ref -> i1
      simulation.ref.store %v to %out : i1, !ref
      simulation.ref.store %false to %evict : i1, !ref
      %xv = simulation.ref.load %x : !ref -> i1
      cf.cond_br %xv, ^set, ^check
    ^set:
      simulation.ref.store %true to %evict : i1, !ref
      cf.br ^check
    ^check:
      %d = simulation.ref.load %dirty : !ref -> i1
      cf.cond_br %d, ^flip, ^join
    ^flip:
      %nv = arith.xori %v, %true : i1
      simulation.ref.store %nv to %out : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %q, %x, %dirty edges [0, 0, 0] to ^body : !ref, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %evict = simulation.context.storage %ctx[2] : !ref
      %dirty = simulation.context.storage %ctx[3] : !ref
      %y = simulation.context.storage %ctx[5] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %false to %dirty : i1, !ref
      %e = simulation.ref.load %evict : !ref -> i1
      %yv = simulation.ref.load %y : !ref -> i1
      %both = arith.ori %e, %yv : i1
      cf.cond_br %both, ^set, ^join
    ^set:
      simulation.ref.store %true to %dirty : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.any %evict, %y edges [0, 0] to ^body : !ref, !ref
    }
  }
}
