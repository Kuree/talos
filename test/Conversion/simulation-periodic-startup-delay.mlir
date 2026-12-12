// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// The clock has both a compiled Active consumer and an Observed waiter.
// The only variable delay starts during initialization. The periodic loop
// must share the calendar so the runtime can resume the waiter on every edge.
// CHECK: module attributes {{.*}}schedule.eval.runtime_calendar
// CHECK: llvm.call @talos_rt_v1_scheduler_drain_periodic_aot(

!bit = !simulation.ref<i1>
!word = !simulation.ref<i64>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable, native.debug_timing} {
  simulation.design @mixed {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "watch"
    simulation.code_unit.decl 5 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %q = simulation.context.storage %ctx[1] : !word
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %k = simulation.spawn @counter(%ctx, %clk, %q) : !simulation.context, !bit, !word -> !simulation.process
      %w = simulation.spawn @watch(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %s = simulation.spawn @stop(%ctx, %q) : !simulation.context, !word -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> {schedule.procedural_event_wait, schedule.repeating_always_wait} : !bit
    ^body:
      %old = simulation.ref.load %q : !word -> i64
      %one = arith.constant 1 : i64
      %new = arith.addi %old, %one : i64
      simulation.ref.store %new to %q : i64, !word
      cf.br ^wait
    }
    simulation.func @watch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64, home_region = 8 : i32}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^resume <{site = #schedule.continuation<id = 3>, resume_region = 8 : i32}> : !bit
    ^resume:
      cf.br ^wait
    }
    simulation.func @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %q: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      %n = simulation.ref.load %q : !word -> i64
      %delay = simulation.time.scale %n by 1 signed = false : i64
      simulation.suspend.delay %delay to ^done <{site = #schedule.continuation<id = 4>, timing = #schedule.timing_site<id = 1, kind = deadline_slot>}>
    ^done:
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}
