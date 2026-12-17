// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 9.7, 13.5.2: a caller passes on one reference to each
// automatic variable it passes by reference, and the callable releases it when
// it returns. A callable that kills the process it runs in returns the
// PROCESS_KILLED_CURRENT status (23) instead and releases it as well.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 0 : i32
} {
  simulation.design @callable_kill_references {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.die"

    simulation.func private @die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32},
        %variable: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      simulation.process.control kill %target to ^after
    ^after:
      simulation.return
    }
  }
}

// The normal return comes first in the function.
// CHECK-LABEL: llvm.func @die(
// CHECK-SAME: %{{.*}}: !llvm.ptr, %{{.*}}: i64, %[[VARIABLE:.*]]: i64)
// CHECK: llvm.call @talos_rt_v1_native_state_release(%{{.*}}, %[[VARIABLE]],
// CHECK: llvm.return
// CHECK: llvm.call @talos_rt_v1_process_control(
// CHECK: llvm.switch %{{.*}} : i32, ^{{.*}} [
// CHECK-NEXT: 0: ^{{.*}},
// CHECK-NEXT: 2: ^[[KILLED:bb[0-9]+]]
// CHECK: ^[[KILLED]]:
// CHECK: llvm.call @talos_rt_v1_native_state_release(%{{.*}}, %[[VARIABLE]],
// CHECK: %[[STATUS:.*]] = llvm.mlir.constant(23 : i32)
// CHECK-NEXT: llvm.return %[[STATUS]]
