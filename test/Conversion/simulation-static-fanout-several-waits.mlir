// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// An initial procedure that waits for a posedge of %data and then for a negedge
// (IEEE 1800-2023 9.4.2) has two suspensions, and so no generated eval body. The
// runtime keeps the process, as it does `gated`, which waits with an `iff`. The
// static fanout holds the wait of the counter alone, and the generated clock
// loop stays. `mixed` waits once for %clk or %data: preparing the loop takes the
// edges of the clock alone, so that the runtime keeps this process, too.
// CHECK-DAG: @__talos_aot_static_fanout_v1{{.*}} : !llvm.array<1 x
// CHECK-DAG: global internal constant @__talos_aot_schedule_plan_v1

module attributes {llvm.data_layout = "e-m:e-i8:8:32-i16:16:32-i64:64-i128:128-n32:64-S128", native.closed_executable, native.optimization_level = 2 : i32, schedule.native_scheduler = 0 : i32} {
  simulation.design @several_waits {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 10 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 11 in 0 always hierarchy "clock"
    simulation.code_unit.decl 12 in 0 always hierarchy "counter"
    simulation.code_unit.decl 13 in 0 initial hierarchy "pairs"
    simulation.code_unit.decl 14 in 0 initial hierarchy "gated"
    simulation.code_unit.decl 15 in 0 initial hierarchy "mixed"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 10 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %data = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %count = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p1 = simulation.spawn @counter(%ctx, %clk, %data, %count) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1>, !simulation.ref<i32> -> !simulation.process
      %p2 = simulation.spawn @pairs(%ctx, %data) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %p3 = simulation.spawn @gated(%ctx, %clk, %data) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      %p4 = simulation.spawn @mixed(%ctx, %clk, %data) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      cf.br ^wait
    ^wait:
      %five = simulation.time.constant 5
      simulation.suspend.delay %five to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<i1> -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @counter(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %data: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %count: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body {schedule.procedural_event_wait, schedule.repeating_always_wait} : !simulation.ref<i1>
    ^body:
      %old = simulation.ref.load %count : !simulation.ref<i32> -> i32
      %three = arith.constant 3 : i32
      %scaled = arith.muli %old, %three : i32
      %new = arith.addi %scaled, %three : i32
      %shifted = arith.shrui %new, %three : i32
      %mixed = arith.xori %new, %shifted : i32
      %bit = arith.trunci %mixed : i32 to i1
      simulation.ref.store %mixed to %count : i32, !simulation.ref<i32>
      simulation.ref.store %bit to %data : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @pairs(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %data: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 13 : i64}> {
      cf.br ^rise
    ^rise:
      simulation.suspend.edge posedge %data to ^fall {schedule.procedural_event_wait} : !simulation.ref<i1>
    ^fall:
      simulation.suspend.edge negedge %data to ^rise {schedule.procedural_event_wait} : !simulation.ref<i1>
    }
    simulation.func private @gated(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %data: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 14 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge_iff posedge %clk iff %data to ^wait {schedule.procedural_event_wait} : !simulation.ref<i1>, !simulation.ref<i1>
    }
    simulation.func private @mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %data: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 15 : i64}> {
      %one = simulation.time.constant 1
      simulation.suspend.delay %one to ^either
    ^either:
      simulation.suspend.any %clk, %data edges [1, 1] to ^done {schedule.procedural_event_wait} : !simulation.ref<i1>, !simulation.ref<i1>
    ^done:
      simulation.return
    }
  }
}
