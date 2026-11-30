// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | talos-translate --mlir-to-llvmir | opt -S -passes='verify,coro-early,sroa,instcombine,simplifycfg,coro-split<reuse-storage>,coro-elide,coro-cleanup,sroa,instcombine,simplifycfg,dce,strip-dead-prototypes,verify' | FileCheck %s --check-prefix=SPLIT

// Creating a frame must not run source code or publish a semantic wait. The
// wrapper resumes it immediately within the same activation (LRM 4.3/4.6).
// The source side effect belongs only to the resume function after splitting.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @initial_suspend {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 initial hierarchy "initial_suspend"
    simulation.func @initial_suspend(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.dump.flush %ctx : (!simulation.context) -> ()
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^done
    ^done:
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func internal @__talos_native_coro_execute_v1(
// CHECK-SAME: %[[INSTANCE:.*]]: !llvm.ptr, %[[RAMP:.*]]: !llvm.ptr
// CHECK-SAME: passthrough = ["noinline"]
// CHECK: llvm.call %[[RAMP]](%[[INSTANCE]],
// CHECK: %[[STARTED:[0-9]+]] = llvm.load
// CHECK-NEXT: llvm.br ^[[RESUME:bb[0-9]+]](%[[STARTED]] : !llvm.ptr)
// CHECK: ^[[RESUME]](%[[HANDLE:[0-9]+]]: !llvm.ptr):
// CHECK-NEXT: llvm.intr.coro.resume %[[HANDLE]]
// CHECK-LABEL: llvm.func internal @__talos_native_coro_destroy_v1
// CHECK: %[[NULL:[0-9]+]] = llvm.mlir.zero : !llvm.ptr
// CHECK: llvm.cond_br
// CHECK: llvm.call_intrinsic "llvm.coro.destroy"
// CHECK: llvm.store %[[NULL]]
// CHECK-LABEL: llvm.func @initial_suspend.__talos_native_execute
// CHECK: %[[RAMP_ADDR:[0-9]+]] = llvm.mlir.addressof @initial_suspend.__talos_coro_ramp
// CHECK-NEXT: %[[STATUS:[0-9]+]] = llvm.call tail @__talos_native_coro_execute_v1(%arg0, %[[RAMP_ADDR]])
// CHECK-NEXT: llvm.return %[[STATUS]]

// SPLIT-LABEL: define void @initial_suspend.__talos_coro_ramp(
// SPLIT-NOT: call i32 @talos_rt_v1_dump_flush
// SPLIT-LABEL: define i32 @initial_suspend.__talos_native_requirements(
// SPLIT-LABEL: define internal void @initial_suspend.__talos_coro_ramp.resume(
// SPLIT: call i32 @talos_rt_v1_dump_flush
// SPLIT-LABEL: define internal void @initial_suspend.__talos_coro_ramp.destroy(
// SPLIT-NOT: call i32 @talos_rt_v1_dump_flush
