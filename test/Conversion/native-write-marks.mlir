// RUN: talos-opt %s --finalize-native-functions | FileCheck %s

// The coordinator and callbacks have no actor footprint. Both planes feed
// the same marks, even for a physical window wider than its written bits.
// Every destination is marked before control can leave (IEEE 1800-2023 4.6).
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<264xi8>) : !llvm.array<264 x i8>
  llvm.mlir.global internal @__talos_state_unknown(dense<0> : tensor<264xi8>) : !llvm.array<264 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<4xi8>) : !llvm.array<4 x i8>
  llvm.func @observe()
  // CHECK-LABEL: llvm.func @commit(
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.lshr
  // CHECK: llvm.store {{.*}} : i8,
  // CHECK: llvm.mlir.constant(9 : i64)
  // CHECK: llvm.lshr
  // CHECK: llvm.store {{.*}} : i8,
  // CHECK: llvm.store {{.*}} : i72,
  // CHECK-NEXT: llvm.call @observe
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.mlir.constant(2 : i64)
  // CHECK: "llvm.intr.memset"
  // CHECK: llvm.store {{.*}} : vector<3xi64>,
  llvm.func @commit(%v: i72, %x: vector<3xi64>, %off: i64) {
    schedule.state.store %v, @__talos_state_value[%off + 1] <{alignment = 1 : i64}> : i72
    llvm.call @observe() : () -> ()
    schedule.state.store %x, @__talos_state_unknown[240] <{alignment = 1 : i64}> : vector<3xi64>
    llvm.return
  }
  // CHECK-LABEL: llvm.func @copy(
  // CHECK-NOT: @__talos_state_marks
  // CHECK: "llvm.intr.memcpy"
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: "llvm.intr.memset"
  // CHECK-NEXT: "llvm.intr.memmove"
  // A length unknown to the compiler requests a whole import (byte zero).
  // CHECK: %[[MAP:.*]] = llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store %{{.*}}, %[[MAP]]
  // CHECK: "llvm.intr.memset"
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: llvm.store
  // CHECK: "llvm.intr.memcpy.inline"
  // CHECK: llvm.mlir.addressof @__talos_state_marks
  // CHECK: "llvm.intr.memset"
  // CHECK-NEXT: "llvm.intr.memset.inline"
  llvm.func @copy(%local: !llvm.ptr, %n: i64, %v: i8) {
    %dst = schedule.state.window_address @__talos_state_unknown[126] : !llvm.ptr
    %size = llvm.mlir.constant(8 : i64) : i64
    "llvm.intr.memcpy"(%local, %dst, %size) <{isVolatile = false}> : (!llvm.ptr, !llvm.ptr, i64) -> ()
    "llvm.intr.memmove"(%dst, %local, %size) <{isVolatile = false}> : (!llvm.ptr, !llvm.ptr, i64) -> ()
    "llvm.intr.memset"(%dst, %v, %n) <{isVolatile = false}> : (!llvm.ptr, i8, i64) -> ()
    "llvm.intr.memcpy.inline"(%dst, %local) <{len = 2 : i64, isVolatile = false}> : (!llvm.ptr, !llvm.ptr) -> ()
    "llvm.intr.memset.inline"(%dst, %v) <{len = 4 : i64, isVolatile = false}> : (!llvm.ptr, i8) -> ()
    llvm.return
  }
}
