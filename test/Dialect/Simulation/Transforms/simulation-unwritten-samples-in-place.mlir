// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s
// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=full' | FileCheck %s --check-prefix=FULL

// IEEE 1800-2023 16.5.1: a static storage that no process ever writes after
// initialization always holds its Preponed value in every region, so even an
// Observed-region assertion can load it directly without a Preponed snapshot.
// Variables written by NBA or at time 0, mutable containers (which can mutate
// in place through a loaded handle), and any variable under --vpi=full keep
// their sampled reads.
// CHECK-LABEL: simulation.func private @observe
// CHECK-DAG: simulation.ref.load %arg2 : !simulation.ref<!simulation.unpacked_array<0 : 3 x i32>>
// CHECK-DAG: simulation.assert.sampled_read %arg0 from %arg3
// CHECK-DAG: simulation.assert.sampled_read %arg0 from %arg4
// CHECK-DAG: simulation.assert.sampled_read %arg0 from %arg5
// CHECK-NOT: simulation.assert.sampled_read %arg0 from %arg2
// FULL-LABEL: simulation.func private @observe
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg2
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg3
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg4
// FULL-DAG: simulation.assert.sampled_read %arg0 from %arg5
!bit = !simulation.ref<i1>
!row = !simulation.unpacked_array<0 : 3 x i32>
!row_ref = !simulation.ref<!row>
!q_row = !simulation.unpacked_array<0 : 1 x !simulation.queue<i32, 0>>
!q_row_ref = !simulation.ref<!q_row>
module {
  simulation.design @unwritten_samples {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !row design
    simulation.storage.decl 2 in 0 : !row design
    simulation.storage.decl 3 in 0 : !row design
    simulation.storage.decl 4 in 0 : !q_row design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "observe"
    simulation.code_unit.decl 3 in 0 initial hierarchy "writer"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %row = simulation.context.storage %ctx[1] : !row_ref
      %nba = simulation.context.storage %ctx[2] : !row_ref
      %t0 = simulation.context.storage %ctx[3] : !row_ref
      %q = simulation.context.storage %ctx[4] : !q_row_ref
      %p0 = simulation.spawn @observe(%ctx, %clk, %row, %nba, %t0, %q) : !simulation.context, !bit, !row_ref, !row_ref, !row_ref, !q_row_ref -> !simulation.process
      %p1 = simulation.spawn @writer(%ctx, %nba, %t0) : !simulation.context, !row_ref, !row_ref -> !simulation.process
      simulation.return
    }
    simulation.func private @observe(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %row: !row_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %nba: !row_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %t0: !row_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %q: !q_row_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64, home_region = 8 : i32}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^check <{resume_region = 8 : i32}> : !bit
    ^check:
      %0 = simulation.assert.sampled_read %ctx from %row : (!simulation.context, !row_ref) -> !row
      %1 = simulation.assert.sampled_read %ctx from %nba : (!simulation.context, !row_ref) -> !row
      %2 = simulation.assert.sampled_read %ctx from %t0 : (!simulation.context, !row_ref) -> !row
      %3 = simulation.assert.sampled_read %ctx from %q : (!simulation.context, !q_row_ref) -> !q_row
      cf.br ^wait
    }
    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %nba: !row_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %t0: !row_ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %one = arith.constant 1 : i32
      %t0_el = simulation.ref.subelement %t0[[0]] : !row_ref -> !simulation.ref<i32>
      simulation.ref.store %one to %t0_el : i32, !simulation.ref<i32>
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^later
    ^later:
      %two = arith.constant 2 : i32
      %nba_el = simulation.ref.subelement %nba[[0]] : !row_ref -> !simulation.ref<i32>
      simulation.nba.enqueue %two to %nba_el : (i32, !simulation.ref<i32>) -> ()
      simulation.return
    }
  }
}
