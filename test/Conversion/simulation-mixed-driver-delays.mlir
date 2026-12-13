// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

!pair = !simulation.packed_struct<[
  #simulation.field<name = "a", type = i1, ordinal = 0, packedOffset = 1>,
  #simulation.field<name = "b", type = !simulation.logic<1>, ordinal = 1, packedOffset = 0>
]>
!driver = !simulation.driver<!pair>
!member = !simulation.driver<i1>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
                   llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @mixed {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.drive"
    simulation.net.decl 0 in 0 : !pair design
    simulation.driver.decl 0 in 0 drives 0 : !pair design
    simulation.func @drive(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %pair = simulation.context.driver %ctx[0] : !driver
      %a = simulation.driver.subelement %pair[[0]] : !driver -> !member
      %one = arith.constant true
      %delay = simulation.time.constant 5
      simulation.driver.drive_inertial %a = %one after[%delay, %delay, %delay]
          site 1 : 0 vector = false : !member, i1
      simulation.driver.drive_inertial_path %a = %one active %one
          masks[%one, %one, %one] after[%delay, %delay, %delay]
          site 1 : 1 group 0 of 1 : !member, i1, i1
      simulation.nba.enqueue %one to %a : (i1, !member) -> ()
      simulation.continuous.update %one to %a after %delay site 1 : 2
          <{defer_resolution = false, raw_drivers = array<i1: false>}>
          : i1 to !member
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @drive(
// CHECK: %[[ZERO:.*]] = llvm.mlir.zero : i1
// CHECK: llvm.store %[[ZERO]], %[[PAYLOAD:[0-9]+]]
// CHECK: %[[X:.*]] = llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.call @talos_rt_v1_scheduler_inertial_driver({{[^,]*}}, {{[^,]*}}, %[[X]], {{.*}}, %[[PAYLOAD]])
// CHECK: %[[PATH_ZERO:.*]] = llvm.mlir.zero : i1
// CHECK: llvm.store %[[PATH_ZERO]], %[[PATH_PAYLOAD:[0-9]+]]
// CHECK: llvm.call @talos_rt_v1_scheduler_inertial_path_driver({{[^,]*}}, {{[^,]*}}, %[[X]], {{.*}}, %[[PATH_PAYLOAD]],
// CHECK: llvm.call @talos_rt_v1_scheduler_driver_nba({{[^,]*}}, {{[^,]*}}, %[[X]],
// CHECK: llvm.call @talos_rt_v1_scheduler_continuous_update({{[^,]*}}, {{[^,]*}}, %[[X]],
