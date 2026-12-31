// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph))' -o %t.full 2>&1 | FileCheck %s --check-prefix=TRACE
// RUN: FileCheck %s --check-prefix=LOWER < %t.full
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph),test-talos-simulation-schedule-analysis{preemptions=true})' -o /dev/null 2>&1 | FileCheck %s --check-prefix=CERT
// RUN: talos-opt %s -split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=read},talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph),test-talos-simulation-schedule-analysis{preemptions=true})' -o /dev/null 2>&1 | FileCheck %s --check-prefix=CERT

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
// CERT: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=0 alternatives=1
// CERT-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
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
// CERT: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=2
// CERT-NEXT: talos Active re-arm interleaving realized: source-ordered cut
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

// -----

// The guard is a wand with two drivers. a reads it through the alias, so the
// off/read prefix certificate must order both drivers before a. Full uses the
// whole-body alternative and rechecks the aliased net after the handoff.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// CERT: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=2
// CERT-NEXT: talos Active re-arm interleaving realized: source-ordered cut
// CERT: schedule @net_guard
// CERT: preemption @a ordered=1
// CERT-DAG: preemption input @a after @drive_x ordered=1
// CERT-DAG: preemption input @a after @drive_enable ordered=1
// LOWER-LABEL: simulation.design @net_guard
// LOWER-LABEL: simulation.func @a(
// LOWER: simulation.net.read
// LOWER: simulation.time.constant 0
// LOWER: simulation.net.read
// LOWER: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
// LOWER: simulation.net.read
// LOWER: arith.cmpi ne
// LOWER: simulation.suspend.any
!ref = !simulation.ref<i1>
!net = !simulation.net<i1>
!driver = !simulation.driver<i1>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @net_guard {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design <{resolution_kind = 3 : i32}>
    simulation.net.decl 1 in 0 : i1 design <{resolution_kind = 3 : i32}>
    simulation.net.connect.decl 0 in 0 0[0] to 1[0] width 1 reversed = false
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.driver.decl 1 in 0 drives 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.drive_x"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "top.drive_enable"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %x = simulation.spawn @drive_x(%ctx) : !simulation.context -> !simulation.process
      %enable = simulation.spawn @drive_enable(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %evict = simulation.context.storage %ctx[2] : !ref
      %dirty = simulation.context.storage %ctx[3] : !ref
      %x = simulation.context.net %ctx[1] : !net
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      %v = simulation.ref.load %q : !ref -> i1
      simulation.ref.store %v to %out : i1, !ref
      simulation.ref.store %false to %evict : i1, !ref
      %xv = simulation.net.read %x : !net -> i1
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
      simulation.suspend.any %q, %x, %dirty edges [0, 0, 0] to ^body : !ref, !net, !ref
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
    simulation.func @drive_x(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      %source = simulation.context.storage %ctx[4] : !ref
      %driver = simulation.context.driver %ctx[0] : !driver
      cf.br ^body
    ^body:
      %value = simulation.ref.load %source : !ref -> i1
      simulation.driver.drive %driver = %value : !driver, i1
      simulation.suspend.change %source to ^body : !ref
    }
    simulation.func @drive_enable(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      %driver = simulation.context.driver %ctx[1] : !driver
      %true = arith.constant true
      simulation.driver.drive %driver = %true : !driver, i1
      simulation.return
    }
  }
}

// -----

// A virtual re-arm cannot copy an array that does not fit on the stack.
// Closed-world mode can cut a before the dirty read and keep the original
// event control. Full must leave both processes intact.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=1
// TRACE-NEXT: talos Active re-arm interleaving withdrawn: unsupported recheck; preserved source processes
// TRACE-NOT: talos Active re-arm interleaving realized
// CERT: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=2
// CERT-NEXT: talos Active re-arm interleaving realized: source-ordered cut
// CERT: schedule @cut_only
// CERT: preemption @a ordered=1
// LOWER-LABEL: simulation.design @cut_only
// LOWER-LABEL: simulation.func @a(
// LOWER-NOT: simulation.suspend.delay
// LOWER: simulation.suspend.any {{.*}} edges [0, 0, 0, 0]
// LOWER-LABEL: simulation.func @b(
// LOWER-NOT: simulation.suspend.delay
// LOWER: simulation.suspend.any
!ref = !simulation.ref<i1>
!array = !simulation.unpacked_array<0 : 16384 x i8>
!arrayref = !simulation.ref<!array>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @cut_only {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.storage.decl 6 in 0 : !array design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.storage %ctx[0] : !ref
      %array = simulation.context.storage %ctx[6] : !arrayref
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
      simulation.suspend.any %q, %x, %dirty, %array edges [0, 0, 0, 0] to ^body : !ref, !ref, !ref, !arrayref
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

// -----

// b reads a's publication. The ordered encoding keeps both bodies whole,
// and a hands off only at its original suspension.
// TRACE: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=2
// TRACE-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// CERT: talos Active re-arm interleaving: members=2 handoffs=2 source-ordered=1 alternatives=2
// CERT-NEXT: talos Active re-arm interleaving realized: whole-body re-arm
// LOWER-LABEL: simulation.design @ordered_whole_bodies
// LOWER-LABEL: simulation.func @a(
// LOWER: simulation.suspend.delay {{.*}} {schedule.active_preemption_after = [@b], schedule.active_preemption_rearm}
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @ordered_whole_bodies {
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
