// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// Two processes invert one variable at different times (IEEE 1800-2023 6.5).
// Neither is its clock, so the plan of the clock loop has only the process that
// is the one writer of the other variable.
// CHECK: @__talos_periodic_clock_plan_v2(){{.*}} : !llvm.array<1 x struct<
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @two_writers {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "one"
    simulation.code_unit.decl 3 in 0 initial hierarchy "two"
    simulation.code_unit.decl 4 in 0 initial hierarchy "alone"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %shared = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %own = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.spawn @one(%ctx, %shared) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @two(%ctx, %shared) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %r = simulation.spawn @alone(%ctx, %own) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @one(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %bit: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %true = arith.constant true
      %time = simulation.time.constant 4
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %time to ^toggle
    ^toggle:
      %old = simulation.ref.load %bit : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %bit : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @two(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %bit: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %true = arith.constant true
      %time = simulation.time.constant 4
      %first = simulation.time.constant 1
      simulation.suspend.delay %first to ^wait
    ^wait:
      simulation.suspend.delay %time to ^toggle
    ^toggle:
      %old = simulation.ref.load %bit : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %bit : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @alone(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %bit: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      %true = arith.constant true
      %time = simulation.time.constant 5
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %time to ^toggle
    ^toggle:
      %old = simulation.ref.load %bit : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %bit : i1, !simulation.ref<i1>
      cf.br ^wait
    }
  }
}
