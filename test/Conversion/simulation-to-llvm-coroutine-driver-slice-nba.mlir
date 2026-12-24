// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 11.5.1, 14.16: a synchronous drive of a part-select of a net
// writes the bits inside of the element it selects from. The element's bounds
// reach the scheduler, as for a variable; a stable handle does not carry them.

// CHECK-LABEL: llvm.func @clipped(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_clocking_driver_nba
// CHECK: %[[OUTPUT:.*]] = llvm.mlir.constant(3 : i64) : i64
// CHECK: llvm.mlir.constant(8 : i64) : i64
// CHECK-NEXT: %[[BASE:.*]] = llvm.mlir.constant(8 : i64) : i64
// CHECK-NEXT: %[[WIDTH:.*]] = llvm.mlir.constant(4 : i64) : i64
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_driver_packed_slice_nba({{.*}}, %arg1, %[[BASE]], %arg2, {{[^,]*}}, %[[WIDTH]], {{[^,]*, [^,]*}}, %[[OUTPUT]],
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_clocking_driver_nba

// An index of two bits never leaves the element: nothing is clipped.
// CHECK-LABEL: llvm.func @contained(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_driver_packed_slice_nba
// CHECK: llvm.call @talos_rt_v1_scheduler_clocking_driver_nba
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_driver_packed_slice_nba

// A part-select wider than the element always reaches outside of it.
// CHECK-LABEL: llvm.func @wider(
// CHECK: llvm.mlir.constant(8 : i64) : i64
// CHECK-NEXT: %[[ELEMENT:.*]] = llvm.mlir.constant(8 : i64) : i64
// CHECK-NEXT: %[[SOURCE:.*]] = llvm.mlir.constant(12 : i64) : i64
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_driver_packed_slice_nba({{.*}}, %arg1, %[[ELEMENT]], %{{[^,]*}}, {{[^,]*}}, %[[SOURCE]],

// A driver starts at z. A two-state value, here of the member "bit [7:0] a" of
// a four-state net, clears the unknown bits: both planes reach the runtime.
// CHECK-LABEL: llvm.func @known(
// CHECK: %[[ZERO:.*]] = llvm.mlir.zero : i4
// CHECK: llvm.store %[[ZERO]], %[[UNKNOWN:[^ ]*]]
// CHECK: %[[PLANE:.*]] = llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.call @talos_rt_v1_scheduler_driver_packed_slice_nba(%{{[^,]*}}, %{{[^,]*}}, %[[PLANE]], {{.*}}, %[[UNKNOWN]]) :
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @driver_slices {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "clipped"
    simulation.code_unit.decl 2 in 0 function hierarchy "contained"
    simulation.code_unit.decl 3 in 0 function hierarchy "wider"
    simulation.code_unit.decl 4 in 0 function hierarchy "known"

    simulation.func @clipped(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %element: !simulation.driver<!simulation.logic<8>>
            {simulation.capture_kind = 1 : i32},
        %low: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %value = simulation.logic.constant 10 : i4, 0 : i4 : !simulation.logic<4>
      %view = simulation.driver.dyn_extract %element from %low :
          (!simulation.driver<!simulation.logic<8>>, i64) ->
          !simulation.driver<!simulation.logic<4>>
      simulation.nba.enqueue %value to %view {clocking_output = 3 : i64} :
          (!simulation.logic<4>, !simulation.driver<!simulation.logic<4>>) -> ()
      simulation.return
    }

    simulation.func @contained(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %element: !simulation.driver<!simulation.logic<8>>
            {simulation.capture_kind = 1 : i32},
        %index: i2 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %value = simulation.logic.constant 10 : i4, 0 : i4 : !simulation.logic<4>
      %low = arith.extui %index : i2 to i64
      %view = simulation.driver.dyn_extract %element from %low :
          (!simulation.driver<!simulation.logic<8>>, i64) ->
          !simulation.driver<!simulation.logic<4>>
      simulation.nba.enqueue %value to %view {clocking_output = 3 : i64} :
          (!simulation.logic<4>, !simulation.driver<!simulation.logic<4>>) -> ()
      simulation.return
    }

    simulation.func @wider(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %element: !simulation.driver<!simulation.logic<8>>
            {simulation.capture_kind = 1 : i32},
        %index: i2 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %value = simulation.logic.constant 10 : i12, 0 : i12 : !simulation.logic<12>
      %low = arith.extui %index : i2 to i64
      %view = simulation.driver.dyn_extract %element from %low :
          (!simulation.driver<!simulation.logic<8>>, i64) ->
          !simulation.driver<!simulation.logic<12>>
      simulation.nba.enqueue %value to %view {clocking_output = 3 : i64} :
          (!simulation.logic<12>, !simulation.driver<!simulation.logic<12>>) -> ()
      simulation.return
    }

    simulation.func @known(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %element: !simulation.driver<i8> {simulation.capture_kind = 1 : i32},
        %low: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %value = arith.constant 10 : i4
      %view = simulation.driver.dyn_extract %element from %low :
          (!simulation.driver<i8>, i64) -> !simulation.driver<i4>
      simulation.nba.enqueue %value to %view {clocking_output = 3 : i64} :
          (i4, !simulation.driver<i4>) -> ()
      simulation.return
    }
  }
}
