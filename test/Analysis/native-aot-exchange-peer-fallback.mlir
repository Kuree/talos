// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph),test-talos-native-aot-analysis)' -o /dev/null 2>&1 | FileCheck %s
// RUN: not talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{interleave-rearms=true materialize-eval-bodies=false},talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors)' 2>&1 | FileCheck %s --check-prefix=ERR

// The general Active re-arm plan inserts a virtual re-arm on @a after @b, so
// NativeAOTAnalysis keeps both @a and @b as active-preemption runtime
// checkpoints without a separate exchange-peer rejection rule (4.4.2, 4.7).
// CHECK: checkpoint @a cause=active-preemption
// CHECK: checkpoint @b cause=active-preemption
// ERR-NOT: exchange peer is runtime-owned
// ERR: design is ineligible for native AOT scheduling:
!q1 = !simulation.queue<i1, 0>
!q1ref = !simulation.ref<!q1>
!r8 = !simulation.ref<i8>
module attributes {native.closed_executable, schedule.native_scheduler = 3 : i32, llvm.data_layout = "e-i64:64"} {
  simulation.design @native_runtime_peer {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : !q1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "t.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "t.b"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r8
      %y = simulation.context.storage %ctx[1] : !r8
      %q = simulation.context.storage %ctx[2] : !q1ref
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %c0 = arith.constant 0 : i64
      %v2 = arith.constant 2 : i8
      %v11 = arith.constant 11 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %v2 to %x : i8, !r8
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      %qh = simulation.ref.load %q : !q1ref -> !q1
      %qv = simulation.container.read %qh, %c0 : (!q1, i64) -> i1
      %both = arith.ori %e, %qv : i1
      cf.cond_br %both, ^set, ^join
    ^set:
      simulation.ref.store %v11 to %x : i8, !r8
      cf.br ^join
    ^join:
      %wq = simulation.managed.watch element %q element [0, 0, 1] : !q1ref
      simulation.suspend.any %y, %wq, %q, %en edges [0, 0, 0, 0] to ^body : !r8, !simulation.managed_watch, !q1ref, !simulation.ref<i1>
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !r8
      %y = simulation.context.storage %ctx[1] : !r8
      %en = simulation.context.storage %ctx[3] : !simulation.ref<i1>
      %v4 = arith.constant 4 : i8
      %v13 = arith.constant 13 : i8
      %z8 = arith.constant 0 : i8
      cf.br ^body
    ^body:
      simulation.ref.store %v4 to %y : i8, !r8
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      %xv = simulation.ref.load %x : !r8 -> i8
      %nz = arith.cmpi ne, %xv, %z8 : i8
      %ok = arith.andi %e, %nz : i1
      cf.cond_br %ok, ^set, ^join
    ^set:
      simulation.ref.store %v13 to %y : i8, !r8
      cf.br ^join
    ^join:
      simulation.suspend.any %en, %x edges [0, 0] to ^body : !simulation.ref<i1>, !r8
    }
  }
}
