// RUN: talos-opt %s --verify-native-write-footprints --finalize-native-functions | FileCheck %s

// Both buffers of a wide array value may borrow state in place. Copying
// them into a container or a property does not write the source (7.6).
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<264xi8>) : !llvm.array<264 x i8>
  llvm.mlir.global internal @__talos_state_unknown(dense<0> : tensor<264xi8>) : !llvm.array<264 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<4xi8>) : !llvm.array<4 x i8>
  llvm.func @talos_rt_v1_container_import_fixed(!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, i64, i64, i32, i64, i64) -> i32
  llvm.func @talos_rt_v1_container_write(!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, !llvm.ptr) -> i32
  llvm.func @talos_rt_v1_mailbox_try_put(!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
  llvm.func @talos_rt_v1_assoc_write_checked(!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64) -> i32
  llvm.func @talos_rt_v1_assoc_set_default_checked(!llvm.ptr, !llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64) -> i32
  llvm.func @talos_rt_v1_scheduler_managed_nba(!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, !llvm.ptr, i64, i64) -> i32
  llvm.func @talos_rt_v1_object_write_planes(!llvm.ptr, i64, !llvm.ptr, !llvm.ptr, i64) -> i32
  llvm.func @talos_rt_v1_native_state_alloc(!llvm.ptr, i64, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
  // CHECK: llvm.mlir.global internal @__talos_state_marks
  // CHECK-LABEL: llvm.func @copy(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: llvm.return
  llvm.func @copy(%lane: !llvm.ptr, %dst: !llvm.ptr, %out: !llvm.ptr, %i: i64, %flag: i32) {
    %v = schedule.state.window_address @__talos_state_value[8] : !llvm.ptr
    %x = schedule.state.window_address @__talos_state_unknown[8] : !llvm.ptr
    %a = llvm.call @talos_rt_v1_container_import_fixed(%lane, %dst, %v, %x, %i, %i, %flag, %i, %i) : (!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, i64, i64, i32, i64, i64) -> i32
    %b = llvm.call @talos_rt_v1_container_write(%lane, %dst, %i, %v, %x) : (!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, !llvm.ptr) -> i32
    %c = llvm.call @talos_rt_v1_mailbox_try_put(%lane, %dst, %v, %x, %out) : (!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
    %d = llvm.call @talos_rt_v1_assoc_write_checked(%lane, %dst, %out, %v, %i, %x, %i) : (!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64) -> i32
    %e = llvm.call @talos_rt_v1_assoc_set_default_checked(%lane, %dst, %v, %i, %x, %i) : (!llvm.ptr, !llvm.ptr, !llvm.ptr, i64, !llvm.ptr, i64) -> i32
    %f = llvm.call @talos_rt_v1_scheduler_managed_nba(%lane, %dst, %i, %v, %x, %i, %i) : (!llvm.ptr, !llvm.ptr, i64, !llvm.ptr, !llvm.ptr, i64, i64) -> i32
    %g = llvm.call @talos_rt_v1_object_write_planes(%dst, %i, %v, %x, %i) : (!llvm.ptr, i64, !llvm.ptr, !llvm.ptr, i64) -> i32
    %h = llvm.call @talos_rt_v1_native_state_alloc(%lane, %i, %v, %x, %out) : (!llvm.ptr, i64, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
    llvm.return
  }
}
