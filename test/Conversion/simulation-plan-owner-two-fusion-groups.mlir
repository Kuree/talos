// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-materialize-compute-fusion{materialize-eval-bodies=true},talos-sim-build-compute-graph,talos-sim-materialize-graph-regions,talos-sim-fuse-compute-fragments,talos-sim-specialize-static-state-nba),test-talos-set-module-attributes{attrs="{schedule.native_scheduler = 0 : i32}"},simulation.design(talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | FileCheck %s

// @late waits for the clock, for which @drive waits too, and after a #0 for the
// element for which @plain waits too. So its waits fuse with neighbors in two
// groups, and the process as a whole belongs to neither. Fusion is no property
// of a wait (IEEE 1800-2023 9.4.2): each of the two waits, continuations 9 and
// 11 of actor 3, keeps its one fixed owner in the static fanout.
// CHECK: @__talos_aot_static_fanout_v1({{\[}}[1 : i32, 2 : i32, 6 : i32,
// CHECK-SAME: [1 : i32, 3 : i32, 9 : i32,
// CHECK-SAME: [2 : i32, 3 : i32, 11 : i32,
// CHECK-SAME: [2 : i32, 4 : i32,
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(

!row = !simulation.packed_array<0 : 0 x !simulation.logic<1>>
!rows = !simulation.unpacked_array<0 : 3 x !row>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32,
  schedule.native_scheduler.auto_requested
} {
  simulation.design @owner_in_two_groups {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "t.boot"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.drive"
    simulation.code_unit.decl 4 in 0 initial hierarchy "t.late"
    simulation.code_unit.decl 5 in 0 initial hierarchy "t.plain"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !rows design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.func @boot(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64, home_region = 2 : i32}> {
      %clk = simulation.context.storage %ctx[0]
          : !simulation.ref<!simulation.logic<1>>
      %rows = simulation.context.storage %ctx[1] : !simulation.ref<!rows>
      %index = simulation.context.storage %ctx[2] : !simulation.ref<i32>
      %0 = simulation.spawn @clock(%ctx, %clk)
          : !simulation.context, !simulation.ref<!simulation.logic<1>>
          -> !simulation.process
      %1 = simulation.spawn @drive(%ctx, %clk, %rows, %index)
          : !simulation.context, !simulation.ref<!simulation.logic<1>>,
            !simulation.ref<!rows>, !simulation.ref<i32>
          -> !simulation.process
      %2 = simulation.spawn @late(%ctx, %clk, %rows)
          : !simulation.context, !simulation.ref<!simulation.logic<1>>,
            !simulation.ref<!rows> -> !simulation.process
      %3 = simulation.spawn @plain(%ctx, %rows)
          : !simulation.context, !simulation.ref<!rows> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64, home_region = 2 : i32}> {
      %delay = simulation.time.constant 5
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %delay to ^resume
    ^resume:
      %old = simulation.ref.load %clk
          : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %new = simulation.logic.unary bit_not %old
          : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %new to %clk
          : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }
    simulation.func @drive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %rows: !simulation.ref<!rows>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %index: !simulation.ref<i32>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64, home_region = 2 : i32}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^resume
          : !simulation.ref<!simulation.logic<1>>
    ^resume:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %row = simulation.ref.array_element %rows[%i]
          : (!simulation.ref<!rows>, i32) -> !simulation.ref<!row>
      %old = simulation.ref.load %row : !simulation.ref<!row> -> !row
      %bits = simulation.packed.flatten %old : (!row) -> !simulation.logic<1>
      %flip = simulation.logic.unary bit_not %bits
          : (!simulation.logic<1>) -> !simulation.logic<1>
      %new = simulation.packed.unflatten %flip : (!simulation.logic<1>) -> !row
      simulation.nba.enqueue %new to %row : (!row, !simulation.ref<!row>) -> ()
      cf.br ^wait
    }
    simulation.func @late(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %rows: !simulation.ref<!rows>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 4 : i64, home_region = 2 : i32}> {
      %zero = simulation.time.constant 0
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^inactive
          : !simulation.ref<!simulation.logic<1>>
    ^inactive:
      simulation.suspend.delay %zero to ^element
    ^element:
      %row = simulation.ref.subelement %rows[[0]]
          : !simulation.ref<!rows> -> !simulation.ref<!row>
      simulation.suspend.change %row to ^resume : !simulation.ref<!row>
    ^resume:
      cf.br ^wait
    }
    simulation.func @plain(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %rows: !simulation.ref<!rows>
          {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 5 : i64, home_region = 2 : i32}> {
      cf.br ^wait
    ^wait:
      %row = simulation.ref.subelement %rows[[0]]
          : !simulation.ref<!rows> -> !simulation.ref<!row>
      simulation.suspend.change %row to ^resume : !simulation.ref<!row>
    ^resume:
      cf.br ^wait
    }
  }
}
