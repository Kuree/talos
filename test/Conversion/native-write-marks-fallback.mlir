// RUN: env TALOS_VERIFY_STATE_MARKS=0 talos-opt %s --finalize-native-functions | FileCheck %s --implicit-check-not=__talos_state_marks --implicit-check-not=native_state_bind_marks
// RUN: not talos-opt %s --finalize-native-functions 2>&1 | FileCheck %s --check-prefix=STRICT

// The mailbox stores its success flag through the last argument. An
// untracked write there requires whole imports, even after VPI starts.
// STRICT: cannot track writes through this state plane address
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<32xi8>) : !llvm.array<32 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<2xi8>) : !llvm.array<2 x i8>
  llvm.func @talos_rt_v1_native_state_bind_marks(!llvm.ptr, !llvm.ptr, i64)
  llvm.func @talos_rt_v1_mailbox_try_put(!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
  // CHECK: llvm.mlir.constant(8388608 : i32)
  // CHECK: llvm.or
  llvm.mlir.global internal constant @__talos_aot_schedule_plan_v1() : !llvm.struct<(i32, i64, ptr, i64, i32, i32)> {
    %plan = llvm.mlir.undef : !llvm.struct<(i32, i64, ptr, i64, i32, i32)>
    %flags = llvm.mlir.constant(1 : i32) : i32
    %set = llvm.insertvalue %flags, %plan[5] : !llvm.struct<(i32, i64, ptr, i64, i32, i32)>
    llvm.return %set : !llvm.struct<(i32, i64, ptr, i64, i32, i32)>
  }
  // CHECK-LABEL: llvm.func @start(
  // CHECK: llvm.store
  llvm.func @start(%ctx: !llvm.ptr, %v: i8) {
    %marks = llvm.mlir.addressof @__talos_state_marks : !llvm.ptr
    %size = llvm.mlir.constant(2 : i64) : i64
    llvm.call @talos_rt_v1_native_state_bind_marks(%ctx, %marks, %size) : (!llvm.ptr, !llvm.ptr, i64) -> ()
    schedule.state.store %v, @__talos_state_value[0] <{alignment = 1 : i64}> : i8
    llvm.return
  }
  // CHECK-LABEL: llvm.func @later(
  // CHECK: llvm.call @talos_rt_v1_mailbox_try_put
  llvm.func @later(%lane: !llvm.ptr, %box: !llvm.ptr, %v: !llvm.ptr, %x: !llvm.ptr) {
    %out = schedule.state.window_address @__talos_state_value[8] : !llvm.ptr
    %status = llvm.call @talos_rt_v1_mailbox_try_put(%lane, %box, %v, %x, %out) : (!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
    llvm.return
  }
}
