// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{materialize-eval-bodies=false interleave-rearms=true},simulation.func(talos-sim-thread-suspension{active-preemptions-only=true}),talos-sim-build-compute-graph,talos-sim-verify-compute-graph),test-talos-simulation-schedule-analysis{preemptions=true})' -o %t 2>&1 | FileCheck %s --check-prefix=RANK
// RUN: FileCheck %s < %t

// Run the writer of g through its store, then give both combinational
// processes their turns before the writer waits again (IEEE 1800-2023 4.7).
// RANK-DAG: preemption @a ordered=1
// RANK-DAG: preemption @writer ordered=1
// CHECK-LABEL: simulation.func @writer(
// CHECK: cf.br ^[[ARM:bb[0-9]+]]
// CHECK: ^[[PAUSE:bb[0-9]+]](
// CHECK: simulation.suspend.delay {{.*}} to ^[[ARM]]
// CHECK-SAME: schedule.active_preemption_runs = [@writer, @a, @b, @a, @writer]
// CHECK: ^[[ARM]](
// CHECK: simulation.suspend.edge posedge
// CHECK: simulation.ref.store
// CHECK: cf.br ^[[PAUSE]]
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-i64:64"} {
  simulation.design @answer {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.a"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.b"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32}> {
      %a = simulation.spawn @a(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @b(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @writer(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func @a(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 1 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %g = simulation.context.storage %ctx[2] : !ref
      %s = simulation.context.storage %ctx[3] : !ref
      %out = simulation.context.storage %ctx[4] : !ref
      %off = arith.constant false
      %on = arith.constant true
      cf.br ^body
    ^body:
      %early = simulation.ref.load %g : !ref -> i1
      simulation.ref.store %off to %x : i1, !ref
      %start = simulation.ref.load %s : !ref -> i1
      cf.cond_br %start, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %x : i1, !ref
      cf.br ^join
    ^join:
      %feedback = simulation.ref.load %y : !ref -> i1
      %result = arith.xori %feedback, %early : i1
      simulation.ref.store %result to %out : i1, !ref
      simulation.suspend.any %s, %g, %y edges [0, 0, 0] to ^body : !ref, !ref, !ref
    }
    simulation.func @b(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %y = simulation.context.storage %ctx[1] : !ref
      %off = arith.constant false
      %on = arith.constant true
      cf.br ^body
    ^body:
      simulation.ref.store %off to %y : i1, !ref
      %v = simulation.ref.load %x : !ref -> i1
      cf.cond_br %v, ^pulse, ^join
    ^pulse:
      simulation.ref.store %on to %y : i1, !ref
      cf.br ^join
    ^join:
      simulation.suspend.change %x to ^body : !ref
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %x = simulation.context.storage %ctx[0] : !ref
      %g = simulation.context.storage %ctx[2] : !ref
      %on = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %x to ^body {schedule.repeating_always_wait} : !ref
    ^body:
      %old = simulation.ref.load %g : !ref -> i1
      %new = arith.xori %old, %on : i1
      simulation.ref.store %new to %g : i1, !ref
      cf.br ^wait
    }
  }
}
