// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode,convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir 2> %t.log
// RUN: FileCheck %s --check-prefix=REPORT < %t.log
// RUN: FileCheck %s --check-prefix=IR --implicit-check-not=@__talos_aot_merged_fragments_v1 --implicit-check-not=@__talos_eval_dispatch < %t.mlir

// The runtime can run the rest of a body that has stopped at an Active handoff
// (IEEE 1800-2023 4.7) only with a shared calendar, which the #0 of the stimulus
// rules out (4.4.2.3). The automatic choice gives such a design no generated eval
// plan, and the report names both processes. No owner of a ready bit and no
// dispatcher is left.
// REPORT: {"blocker":"{{.*}}:[[#@LINE+50]]:7","detail":"zero-or-computed-delay","kind":"eval-disabled","loc":"{{.*}}:[[#@LINE+23]]:5","owner":"first","reason":"unshared-active-handoff"}
// IR-NOT: schedule.eval.runtime_calendar
// IR: llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1
// IR: llvm.func @first.__talos_coro_ramp
// IR: llvm.func @peer.__talos_coro_ramp

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 0 : i32, native.fallback_report, native.closed_executable, native.debug_timing} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.delays"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.first"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.peer"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @first(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @peer(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @delays(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @first(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 2 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[1] : !ref
      %now = simulation.time.constant 0
      cf.br ^body
    ^body:
      %value = simulation.ref.load %in : !ref -> i1
      simulation.ref.store %value to %out : i1, !ref
      simulation.suspend.delay %now to ^wait <{resume_region = 2 : i32}> {schedule.active_preemption_after = [@peer]}
    ^wait:
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func @peer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 4 : i32, code_unit_id = 3 : i64}> {
      %in = simulation.context.storage %ctx[1] : !ref
      cf.br ^body
    ^body:
      %value = simulation.ref.load %in : !ref -> i1
      simulation.suspend.change %in to ^body : !ref
    }
    simulation.func @delays(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %in = simulation.context.storage %ctx[0] : !ref
      %one = simulation.time.constant 1000
      %zero = simulation.time.constant 0
      %true = arith.constant true
      simulation.suspend.delay %one to ^next
    ^next:
      simulation.ref.store %true to %in : i1, !ref
      simulation.suspend.delay %zero to ^last
    ^last:
      simulation.return
    }
  }
}
