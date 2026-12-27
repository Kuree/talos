// RUN: talos-opt %s --finalize-native-functions | FileCheck %s

// A token cannot travel through a branch operand. A contribution plane's
// binding address must go directly to the runtime call.
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<256xi8>) : !llvm.array<256 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<3xi8>) : !llvm.array<3 x i8>
  llvm.mlir.global external @__talos_continuous_value() : !llvm.ptr
  llvm.func @talos_rt_v1_native_state_bind_continuous(!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32

  // CHECK-LABEL: llvm.func @ramp(
  // CHECK: %[[NONE:.*]] = llvm.mlir.none : token
  // CHECK: llvm.cond_br
  // CHECK-NOT: llvm.cond_br
  // CHECK: llvm.intr.coro.end {{.*}}, %[[NONE]]
  llvm.func @ramp(%frame: !llvm.ptr, %n: i64) attributes {passthrough = ["presplitcoroutine"]} {
    %a = llvm.mlir.constant(8 : i32) : i32
    %p = llvm.mlir.zero : !llvm.ptr
    %id = llvm.intr.coro.id %a, %p, %p, %p : (i32, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> token
    %h = llvm.intr.coro.begin %id, %frame : (token, !llvm.ptr) -> !llvm.ptr
    %z = llvm.mlir.constant(0 : i64) : i64
    %one = llvm.mlir.constant(1 : i64) : i64
    llvm.br ^loop(%z : i64)
  ^loop(%i: i64):
    %none = llvm.mlir.none : token
    schedule.state.store %i, @__talos_state_value[0] <{alignment = 1 : i64}> : i64
    %next = llvm.add %i, %one : i64
    %more = llvm.icmp "ult" %next, %n : i64
    llvm.cond_br %more, ^loop(%next : i64), ^done
  ^done:
    %f = llvm.mlir.constant(false) : i1
    %end = llvm.intr.coro.end %h, %f, %none : (!llvm.ptr, i1, token) -> i1
    llvm.return
  }

  // CHECK-LABEL: llvm.func @setup(
  // CHECK: %[[BIND:.*]] = llvm.mlir.addressof @__talos_continuous_value
  // CHECK: llvm.cond_br
  // CHECK-NOT: llvm.cond_br
  // CHECK: llvm.call @talos_rt_v1_native_state_bind_continuous({{.*}}, %[[BIND]],
  llvm.func @setup(%ctx: !llvm.ptr, %x: !llvm.ptr, %m: !llvm.ptr, %n: i64) -> i32 {
    %z = llvm.mlir.constant(0 : i64) : i64
    %one = llvm.mlir.constant(1 : i64) : i64
    llvm.br ^loop(%z : i64)
  ^loop(%i: i64):
    %v = llvm.mlir.addressof @__talos_continuous_value : !llvm.ptr
    schedule.state.store %i, @__talos_state_value[0] <{alignment = 1 : i64}> : i64
    %next = llvm.add %i, %one : i64
    %more = llvm.icmp "ult" %next, %n : i64
    llvm.cond_br %more, ^loop(%next : i64), ^done
  ^done:
    %s = llvm.call @talos_rt_v1_native_state_bind_continuous(%ctx, %v, %x, %m) : (!llvm.ptr, !llvm.ptr, !llvm.ptr, !llvm.ptr) -> i32
    llvm.return %s : i32
  }
}
