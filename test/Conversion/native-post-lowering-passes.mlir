// RUN: talos-opt %s --split-input-file --add-minimal-native-main | FileCheck %s --check-prefix=MAIN
// RUN: talos-opt %s --split-input-file --prune-native-executable-symbols=exports=keep_me | FileCheck %s --check-prefix=PRUNE
// RUN: talos-opt %s --split-input-file --lower-native-startup-lifecycle=startup-modules=libvpi.so | FileCheck %s --check-prefix=LIFECYCLE

// MAIN-LABEL: module attributes
// MAIN: llvm.func @main() -> i32
// MAIN: %[[ZERO:.*]] = llvm.mlir.constant(0 : i32) : i32
// MAIN: llvm.return %[[ZERO]] : i32
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"} {
  llvm.func @helper() {
    llvm.return
  }
}

// -----

// PRUNE-LABEL: module attributes
// PRUNE-NOT: @dead_helper
// PRUNE: llvm.func @main()
// PRUNE: llvm.func @dpi_exported()
// PRUNE: llvm.func @keep_me()
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"} {
  llvm.func @main() {
    llvm.return
  }
  llvm.func @dpi_exported() attributes {dpi.export} {
    llvm.return
  }
  llvm.func @keep_me() {
    llvm.return
  }
  llvm.func @dead_helper() {
    llvm.return
  }
}

// -----

// LIFECYCLE-LABEL: llvm.func @main() -> i32
// LIFECYCLE-NOT: schedule.lifecycle.start
// LIFECYCLE-NOT: schedule.lifecycle.finish
// LIFECYCLE-NOT: schedule.lifecycle.shutdown
// LIFECYCLE: llvm.call @talos_rt_v1_vpi_startup
// LIFECYCLE: llvm.call @talos_rt_v1_vpi_end_compile
// LIFECYCLE: llvm.call @talos_rt_v1_vpi_start_simulation
// LIFECYCLE: llvm.call @talos_rt_v1_vpi_end_simulation
// LIFECYCLE: llvm.call @talos_rt_v1_vpi_shutdown
// LIFECYCLE: llvm.func @talos_rt_v1_vpi_startup
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  native.startup_vpi,
  runtime.execution_flags = #runtime.execution_flags<two_state>
} {
  llvm.mlir.global internal @__talos_current_context() : !llvm.ptr {
    %0 = llvm.mlir.zero : !llvm.ptr
    llvm.return %0 : !llvm.ptr
  }
  llvm.mlir.global internal @__talos_state_value() : !llvm.array<8 x i8> {
    %0 = llvm.mlir.zero : !llvm.array<8 x i8>
    llvm.return %0 : !llvm.array<8 x i8>
  }
  llvm.func @main() -> i32 {
    %ctx = llvm.mlir.zero : !llvm.ptr
    %status = llvm.mlir.constant(0 : i32) : i32
    schedule.lifecycle.start state_bits 64 vpi
    %done = schedule.lifecycle.finish %ctx, %status : (!llvm.ptr, i32) -> i32
    schedule.lifecycle.shutdown %ctx : (!llvm.ptr) -> ()
    llvm.return %done : i32
  }
}
