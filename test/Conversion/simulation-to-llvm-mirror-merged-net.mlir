// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-mark-contribution-mirrors{vpi=off}),convert-talos-sim-processes-to-llvm-coroutines,cse)' | FileCheck %s

// IEEE 1800-2023 23.3.3.7, 6.6.1 Table 6-2: nets 0 and 1 are merged through a
// port, so the lone strong contribution of driver 0 is the value of both. The
// drive stores both nets (bytes 0 and 1) in both planes and skips its slot
// (byte 2).

// CHECK-LABEL: llvm.func @merged(
// CHECK-SAME: %[[CTX:[^:]+]]: !llvm.ptr, %[[VALUE:[^:]+]]: i8, %[[UNKNOWN:[^:]+]]: i8)
// CHECK-NOT: [2]
// CHECK: %[[V0:.*]] = llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: [2]
// CHECK: %[[U0:.*]] = llvm.mlir.addressof @__talos_state_unknown
// CHECK-NOT: [2]
// CHECK: %[[V1:.*]] = llvm.getelementptr %[[V0]][1]
// CHECK-NOT: [2]
// CHECK: %[[U1:.*]] = llvm.getelementptr %[[U0]][1]
// CHECK-NOT: [2]
// CHECK: llvm.store %[[VALUE]], %[[V0]]
// CHECK-NOT: [2]
// CHECK: llvm.store %[[UNKNOWN]], %[[U0]]
// CHECK-NOT: [2]
// CHECK: llvm.store %[[VALUE]], %[[V1]]
// CHECK-NOT: [2]
// CHECK: llvm.store %[[UNKNOWN]], %[[U1]]
// CHECK-NOT: [2]
// CHECK: llvm.return

!c = !simulation.context
!l8 = !simulation.logic<8>
!d8 = !simulation.driver<!l8>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.f"
    simulation.net.decl 0 in 0 : !l8 design
    simulation.net.decl 1 in 0 : !l8 design
    simulation.net.connect.decl 0 in 0 0[0] to 1[0] width 8 reversed = false
    simulation.driver.decl 0 in 0 drives 0 : !l8 design
    simulation.func @merged(%ctx: !c {simulation.capture_kind = 0 : i32},
                            %v: !l8 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %d = simulation.context.driver %ctx[0] : !d8
      simulation.driver.drive %d = %v : !d8, !l8
      simulation.return
    }
  }
}
