// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-simulation-schedule-analysis{preemptions=true})' -o /dev/null 2>&1 | FileCheck %s

// Force and release can change q (IEEE 1800-2023 10.6.2, lines 16495–16497).
// a reads q before the cut, so its certificate must order both independent
// producers before the prefix.
// CHECK: talos Active re-arm interleaving realized: source-ordered cut
// CHECK: schedule @override_prefix
// CHECK: preemption @a ordered=1
// CHECK-DAG: preemption input @a after @force_q ordered=1
// CHECK-DAG: preemption input @a after @release_q ordered=1
!ref = !simulation.ref<i1>
!net = !simulation.net<i1>
module attributes {llvm.data_layout = "e-i64:64", native.debug_timing} {
  simulation.design @override_prefix {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : i1 design
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.force_q"
    simulation.code_unit.decl 4 in 0 always_latch hierarchy "top.release_q"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %force = simulation.spawn @force_q(%ctx) : !simulation.context -> !simulation.process
      %release = simulation.spawn @release_q(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %q = simulation.context.net %ctx[0] : !net
      %out = simulation.context.storage %ctx[0] : !ref
      %evict = simulation.context.storage %ctx[1] : !ref
      %dirty = simulation.context.storage %ctx[2] : !ref
      %x = simulation.context.storage %ctx[3] : !ref
      %false = arith.constant false
      %true = arith.constant true
      cf.br ^body
    ^body:
      %v = simulation.net.read %q : !net -> i1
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
      simulation.suspend.any %q, %x, %dirty edges [0, 0, 0] to ^body : !net, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %evict = simulation.context.storage %ctx[1] : !ref
      %dirty = simulation.context.storage %ctx[2] : !ref
      %y = simulation.context.storage %ctx[4] : !ref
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
    simulation.func @force_q(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %q = simulation.context.net %ctx[0] : !net
      %enable = simulation.context.storage %ctx[3] : !ref
      %true = arith.constant true
      cf.br ^body
    ^body:
      %enabled = simulation.ref.load %enable : !ref -> i1
      cf.cond_br %enabled, ^force, ^wait
    ^force:
      simulation.override %q = %true assign false : !net, i1
      cf.br ^wait
    ^wait:
      simulation.suspend.change %enable to ^body : !ref
    }
    simulation.func @release_q(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 6 : i32, code_unit_id = 4 : i64}> {
      %q = simulation.context.net %ctx[0] : !net
      %enable = simulation.context.storage %ctx[4] : !ref
      cf.br ^body
    ^body:
      %enabled = simulation.ref.load %enable : !ref -> i1
      cf.cond_br %enabled, ^release, ^wait
    ^release:
      simulation.release_override %q assign false : !net
      cf.br ^wait
    ^wait:
      simulation.suspend.change %enable to ^body : !ref
    }
  }
}
