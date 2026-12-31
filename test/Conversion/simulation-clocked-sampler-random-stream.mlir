// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(talos-sim-materialize-clocked-samples))' | FileCheck %s

// The compiler makes the sampler of $past; the design has no such process. It
// takes no seed from the module (IEEE 1800-2023 18.14.1), and it starts ahead
// of the initialization stream that seeds the first process, not inside.

// CHECK-LABEL: simulation.func @root
// CHECK: simulation.random.initialization_leave
// CHECK-NOT: simulation.random
// CHECK: simulation.spawn @sampler
// CHECK: %[[STREAM:.*]] = simulation.random.initialization_enter
// CHECK-NEXT: simulation.spawn @flop
// CHECK-NEXT: simulation.random.initialization_leave %{{.*}}, %[[STREAM]]
// CHECK: simulation.func private @sampler({{.*}}schedule.detached_random
!bit = !simulation.ref<i1>
module {
  simulation.design @samplers {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always_ff hierarchy "flop"
    simulation.code_unit.decl 3 in 0 function hierarchy "initial_value"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %v = simulation.context.storage %ctx[1] : !bit
      %init = simulation.random.initialization_enter %ctx <{scope = 1 : i64}> : (!simulation.context) -> i64
      simulation.call @initial_value(%ctx, %v) : (!simulation.context, !bit) -> ()
      simulation.random.initialization_leave %ctx, %init : (!simulation.context, i64) -> ()
      %stream = simulation.random.initialization_enter %ctx <{scope = 1 : i64}> : (!simulation.context) -> i64
      %p = simulation.spawn @flop(%ctx, %clk, %v) : !simulation.context, !bit, !bit -> !simulation.process
      simulation.random.initialization_leave %ctx, %stream : (!simulation.context, i64) -> ()
      simulation.return
    }
    simulation.func private @initial_value(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %random = simulation.random.next %ctx : (!simulation.context) -> i64
      %low = arith.trunci %random : i64 to i1
      simulation.ref.store %low to %v : i1, !bit
      simulation.return
    }
    simulation.func private @flop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %v: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick : !bit
    ^tick:
      %random = simulation.random.next %ctx : (!simulation.context) -> i64
      %low = arith.trunci %random : i64 to i1
      simulation.ref.store %low to %v : i1, !bit
      cf.br ^wait
    }
    simulation.func private @sampler(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %v: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, internal}> attributes {schedule.clocked_sample_plan = #schedule.clocked_sample_plan<key = "a", id = 10 : i64, hierarchy = "a">} {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      %s = simulation.assert.sampled_read %ctx from %v : (!simulation.context, !bit) -> i1
      simulation.assert.clocked_sample_update %ctx from %s gate %true id 10 depth 1 : (!simulation.context, i1, i1) -> ()
      cf.br ^wait
    }
  }
}
