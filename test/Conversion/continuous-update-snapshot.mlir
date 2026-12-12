// RUN: talos-opt %s --prepare-upf-snapshot-publications | FileCheck %s

// The scheduler publishes at delivery. Issue must not flush snapshots.
module attributes {simulation.snapshot_publications} {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.drive"
    simulation.func @drive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i8> {simulation.capture_kind = 3 : i32,
                                simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %one = arith.constant 1 : i8
      %delay = simulation.time.constant 5
      simulation.continuous.update %one to %q after %delay site 1 : 0
          <{defer_resolution = false, raw_drivers = array<i1: false>}>
          : i8 to !simulation.ref<i8>
      simulation.return
    }
  }
}
// CHECK: simulation.continuous.update
// CHECK-NEXT: simulation.return
