// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode,convert-talos-sim-processes-to-llvm-coroutines)' -o - | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph{vpi=read},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode,convert-talos-sim-processes-to-llvm-coroutines)' -o - | FileCheck %s --check-prefix=READ

// @writer leaves out an assignment of the value that the variable holds, unless
// an earlier one is pending (IEEE 1800-2023 4.6(b), 10.4.2). Its coroutine can
// run in a time step that the runtime has taken over, so it asks for the updates
// in the queue as well. Only the coordinator runs the generated body. Without
// VPI it never does so while the queue has the order of all assignments, and the
// body has no load for that.
// CHECK: @__talos_aot_schedule_plan_v1
// CHECK: %[[FLAGS:[0-9]+]] = llvm.mlir.constant(539774 : i32)
// CHECK-NEXT: llvm.insertvalue %[[FLAGS]], %{{[0-9]+}}[5]
// CHECK: llvm.func @writer.__talos_coro_ramp(
// CHECK: llvm.mlir.addressof @__talos_nba_queued_roots_v1
// CHECK: llvm.func internal @writer.__talos_eval_body_0.__talos_eval_values(
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// CHECK-NOT: @__talos_nba_queued_roots_v1

// A client that watches a variable starts that order while the coordinator goes
// on, so with VPI the body asks for both. A flag of the plan (1048576) tells the
// runtime that such a client can appear at any time.
// READ: @__talos_aot_schedule_plan_v1
// READ: %[[FLAGS:[0-9]+]] = llvm.mlir.constant(1588350 : i32)
// READ-NEXT: llvm.insertvalue %[[FLAGS]], %{{[0-9]+}}[5]
// READ: llvm.func @writer.__talos_eval_body_0(
// READ: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// READ: llvm.mlir.addressof @__talos_nba_queued_roots_v1
// READ: llvm.func @writer.__talos_eval_body_0.__talos_two_state_0(
// READ: llvm.mlir.addressof @__talos_aot_nba_dirty_roots_v1
// READ: llvm.mlir.addressof @__talos_nba_queued_roots_v1

!ctx = !simulation.context
!ref = !simulation.ref<i1>
!count = !simulation.ref<i8>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 0 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i8 design
    simulation.code_unit.decl 5 in 0 always hierarchy "top.clock"
    simulation.code_unit.decl 6 in 0 always hierarchy "top.writer"
    simulation.code_unit.decl 4 in 0 initial hierarchy "top.delays"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always_comb hierarchy "top.first"
    simulation.code_unit.decl 3 in 0 always_comb hierarchy "top.peer"
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.spawn @first(%ctx) : !ctx -> !simulation.process
      %b = simulation.spawn @peer(%ctx) : !ctx -> !simulation.process
      %d = simulation.spawn @delays(%ctx) : !ctx -> !simulation.process
      %e = simulation.spawn @clock(%ctx) : !ctx -> !simulation.process
      %f = simulation.spawn @writer(%ctx) : !ctx -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %clk = simulation.context.storage %ctx[3] : !ref
      %half = simulation.time.constant 5
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %half to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func @writer(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %clk = simulation.context.storage %ctx[3] : !ref
      %count = simulation.context.storage %ctx[4] : !count
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !ref
    ^body:
      // Nobody would see an assignment to a variable without a reader.
      %old = simulation.ref.load %count : !count -> i8
      %new = arith.constant 7 : i8
      simulation.nba.enqueue %new to %count : (i8, !count) -> ()
      cf.br ^wait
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
      %length = simulation.context.storage %ctx[2] : !simulation.ref<i64>
      cf.br ^again
    ^again:
      %ticks = simulation.ref.load %length : !simulation.ref<i64> -> i64
      %delay = simulation.time.constant 7
      simulation.suspend.delay %delay to ^again
    }
  }
}
