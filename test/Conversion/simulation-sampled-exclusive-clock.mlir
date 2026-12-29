// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off prune-native=true},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 16.5.1: %seen takes the value of %count from before the time
// step, which the other process of the edge has changed already. The clock loop
// does not share its calendar with the runtime, but it enters each time step
// that begins with an edge, which keeps the sampled values.
// CHECK-NOT: schedule.eval.runtime_calendar
// CHECK: llvm.call @talos_rt_v2_scheduler_prepare_periodic_aot(
// CHECK: llvm.call @talos_rt_v1_scheduler_enter_sampled_periodic_aot(
// CHECK: llvm.func internal @__talos_sampled_plane_copy_v1(

!bit = !simulation.logic<1>
!clock = !simulation.ref<!bit>
!word = !simulation.logic<32>
!ref = !simulation.ref<!word>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @sampled_edge {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !word design
    simulation.storage.decl 2 in 0 : !word design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "counter"
    simulation.code_unit.decl 4 in 0 always hierarchy "sampler"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clock = simulation.context.storage %ctx[0] : !clock
      %count = simulation.context.storage %ctx[1] : !ref
      %seen = simulation.context.storage %ctx[2] : !ref
      %no = simulation.logic.constant false, false : !bit
      %zero = simulation.logic.constant 0 : i32, 0 : i32 : !word
      simulation.ref.store %no to %clock : !bit, !clock
      simulation.ref.store %zero to %count : !word, !ref
      simulation.ref.store %zero to %seen : !word, !ref
      %a = simulation.spawn @clock(%ctx, %clock) : !simulation.context, !clock -> !simulation.process
      %b = simulation.spawn @counter(%ctx, %clock, %count) : !simulation.context, !clock, !ref -> !simulation.process
      %c = simulation.spawn @sampler(%ctx, %clock, %count, %seen) : !simulation.context, !clock, !ref, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clock: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clock : !clock -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clock : !bit, !clock
      cf.br ^wait
    }
    simulation.func @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clock: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %count: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^count <{site = #schedule.continuation<id = 2>}> : !clock
    ^count:
      %one = simulation.logic.constant 1 : i32, 0 : i32 : !word
      %old = simulation.ref.load %count : !ref -> !word
      %new = simulation.logic.binary add %old, %one : !word
      simulation.ref.store %new to %count : !word, !ref
      cf.br ^wait
    }
    simulation.func @sampler(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clock: !clock {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %count: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clock to ^sample <{site = #schedule.continuation<id = 3>}> : !clock
    ^sample:
      %before = simulation.assert.sampled_read %ctx from %count : (!simulation.context, !ref) -> !word
      simulation.ref.store %before to %seen : !word, !ref
      cf.br ^wait
    }
  }
}
