// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-fuse-observed-processes))' | FileCheck %s --implicit-check-not='simulation.func private @first(' --implicit-check-not='simulation.func private @second(' --implicit-check-not=simulation.suspend.edge

// Both monitors wait on the same whole net. Full VPI can change that net
// through any of its spellings, so both waits observe the same transitions.
// CHECK: simulation.spawn @[[KERNEL:__talos_observed_[0-9_]+]](
// CHECK: simulation.func private @[[KERNEL]](
// CHECK: simulation.suspend.edge posedge

!clock = !simulation.net<!simulation.logic<1>>
module {
  simulation.design @same_root {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "first"
    simulation.code_unit.decl 3 in 0 always hierarchy "second"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.net %ctx[0] : !clock
      %first = simulation.spawn @first(%ctx, %clk) : !simulation.context, !clock -> !simulation.process
      %second = simulation.spawn @second(%ctx, %clk) : !simulation.context, !clock -> !simulation.process
      simulation.return
    }
    simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clock {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !clock
    ^body:
      cf.br ^wait
    }
    simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clock {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, home_region = 8 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{resume_region = 8 : i32}> : !clock
    ^body:
      cf.br ^wait
    }
  }
}
