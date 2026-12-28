// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode,convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir 2> %t.log
// RUN: FileCheck %s --check-prefix=PLAN < %t.log
// RUN: FileCheck %s --check-prefix=IR < %t.mlir

// Only the coordinator can run the rest of a generated body that has stopped at
// an Active handoff (IEEE 1800-2023 4.7). The runtime can call it at any point
// of a time step only with a shared calendar, so a design with such a body has
// one, also where all of its processes are native. The rest of the body, which
// goes on at continuation 2, is an owner of its own that the dispatcher runs.
// PLAN: inactive-delay=0 {{.*}} eligible=1
// IR: module attributes {{.*}}schedule.eval.runtime_calendar
// IR: llvm.mlir.global internal constant @__talos_aot_merged_fragments_v1() {{.*}} : !llvm.array<3 x struct<(i32, i32, i32, i32, i32, i32, ptr)>>
// IR: llvm.mlir.addressof @__talos_direct_fragment_1_1.__talos_execute
// IR: llvm.mlir.addressof @__talos_direct_fragment_2_4.__talos_execute
// IR: llvm.mlir.addressof @__talos_direct_fragment_1_2.__talos_execute
// IR: llvm.func @__talos_eval_dispatch_v1(
// IR: llvm.call @__talos_direct_fragment_1_2.__talos_execute.two_state(

!ctx = !simulation.context
!ref = !simulation.ref<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 0 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.first"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.peer"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @first(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @peer(%ctx) : !ctx -> !simulation.process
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
  }
}
