// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph))' | FileCheck %s

// The owner watches the primary's dependency and reads the coverpoint at
// the event, even when the binding is in another block (19.3, 19.5).
!ctx = !simulation.context
!cg = !simulation.covergroup_handle<@cg>
!ref = !simulation.ref<i1>
!obs = !simulation.observer<i1>
module {
  simulation.design @sample {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.covergroup.decl @cg schema 1
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 fork hierarchy "owner"
    simulation.code_unit.decl 3 in 0 observer hierarchy "primary"
    simulation.code_unit.decl 4 in 0 observer hierarchy "sample"

    // CHECK: function = @owner, block = 0, {{[^]]*}}effects = []
    // CHECK-SAME: function = @owner, block = 1,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1, {{[^>]*}}trigger = event
    // CHECK-SAME: effect = watch, resource = storage, target = descriptor, descriptor = 0, {{[^>]*}}trigger = change
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %v = arith.constant true
      %g = simulation.covergroup.create %ctx from @cg payloads[%v] argument_count 1 formal_ids [7] expression_ids [] : (i1) -> !cg
      %p = simulation.spawn @owner(%ctx, %g) : !ctx, !cg -> !simulation.process
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @owner(
    // CHECK-SAME: effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0,
    // CHECK-SAME: effect = read, resource = storage, target = descriptor, descriptor = 1,
    // CHECK-SAME: effect = watch, resource = storage, target = descriptor, descriptor = 0,
    simulation.func private @owner(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %g: !cg {simulation.capture_kind = 2 : i32}) <{entry_kind = 13 : i32, code_unit_id = 2 : i64, internal}> attributes {schedule.covergroup_clocking_sampler, schedule.detached_controls, schedule.prime_on_spawn} {
      %clk = simulation.context.storage %ctx[0] : !ref
      %data = simulation.context.storage %ctx[1] : !ref
      %edge = simulation.observer.bind @primary values(%clk, %clk : !ref, !ref) captures 1 : !obs
      %sample = simulation.observer.bind @sample values(%g, %data : !cg, !ref) captures 2 : !obs
      cf.br ^register
    ^register:
      %initial = simulation.ref.load %clk : !ref -> i1
      simulation.covergroup.clock_event.register %ctx, %g events[%edge, %initial, %sample] conditions 0 edges [1] indices [-1] <{strobe = false}> : !cg, !obs, i1, !obs
      simulation.suspend.forever to ^done
    ^done:
      simulation.return
    }

    simulation.func private @primary(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.ref.load %clk : !ref -> i1
      simulation.return %v : i1
    }

    simulation.func private @sample(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %g: !cg {simulation.capture_kind = 2 : i32}, %data: !ref {simulation.capture_kind = 2 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 4 : i64}> attributes {simulation.covergroup_event_sample_evaluator} {
      // A constructor input holds a copy. Only the data is a live read.
      %enable = simulation.covergroup.formal_read %ctx, %g[7] : !ctx, !cg -> i1
      %v = simulation.ref.load %data : !ref -> i1
      %result = arith.andi %enable, %v : i1
      simulation.return %result : i1
    }
  }
}
