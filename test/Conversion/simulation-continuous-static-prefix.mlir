// RUN: talos-opt %s --talos-sim-build-compute-graph | FileCheck %s

// The dynamic bit stays in the high field (LRM 5228-5230, 19217-19225).
module {
  simulation.design @fields {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i16 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.drive"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.write"
    simulation.func @drive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i16> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> {
      %v = arith.constant 1 : i8
      %lo = simulation.ref.extract %q from 0 : !simulation.ref<i16> -> !simulation.ref<i8>
      %delay = simulation.time.constant 4
      simulation.continuous.update %v to %lo after %delay site 1 : 0
          <{defer_resolution = false, raw_drivers = array<i1: false>}>
          : i8 to !simulation.ref<i8>
      simulation.return
    }
    simulation.func @write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %q: !simulation.ref<i16> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %v = arith.constant true
      %k = simulation.time.now %ctx
      %hi = simulation.ref.extract %q from 8 : !simulation.ref<i16> -> !simulation.ref<i8>
      %bit = simulation.ref.dyn_extract %hi from %k : (!simulation.ref<i8>, i64) -> !simulation.ref<i1>
      simulation.ref.store %v to %bit : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}
// CHECK: low = 0, width = 8, dynamic = false, deferred = true
// CHECK-SAME: low = 8, width = 8, dynamic = true
