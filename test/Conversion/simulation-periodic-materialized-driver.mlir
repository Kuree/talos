// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// The actor and its early eval copy have a current compute graph. No
// three-tier schedule is needed to identify the gated clock as a write.
// CHECK-LABEL: llvm.mlir.global internal constant @__talos_aot_static_actor_roots_v1(
// CHECK-SAME: [2 : i32, 3 : i32, 2 : i32, 0 : i32, 0, 1]

!bit = !simulation.ref<i1>
!driver = !simulation.driver<i1>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @gated {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "gate"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %en = simulation.context.storage %ctx[1] : !bit
      %d = simulation.context.driver %ctx[0] : !driver
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %g = simulation.spawn @gate(%ctx, %clk, %en, %d) : !simulation.context, !bit, !bit, !driver -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %t = simulation.time.constant 5
      simulation.suspend.delay %t to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !bit -> i1
      %one = arith.constant true
      %new = arith.xori %old, %one : i1
      simulation.ref.store %new to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func @gate(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %en: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %d: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^drive
    ^drive:
      %c = simulation.ref.load %clk : !bit -> i1
      %e = simulation.ref.load %en : !bit -> i1
      %g = arith.andi %c, %e : i1
      simulation.driver.drive %d = %g : !driver, i1
      simulation.suspend.any %clk, %en edges [0, 0] to ^drive <{site = #schedule.continuation<id = 2>}> : !bit, !bit
    }
  }
}
