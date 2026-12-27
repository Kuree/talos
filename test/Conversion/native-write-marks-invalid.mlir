// RUN: talos-opt %s --split-input-file --verify-native-write-footprints --verify-diagnostics

// A callee outside the state protocol can write and reenter repeatedly.
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<32xi8>) : !llvm.array<32 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<2xi8>) : !llvm.array<2 x i8>
  llvm.func @unknown(!llvm.ptr)
  llvm.func @callback() {
    %p = schedule.state.address @__talos_state_value : !llvm.ptr
    // expected-error@+1 {{cannot track writes through this state plane address}}
    llvm.call @unknown(%p) : (!llvm.ptr) -> ()
    llvm.return
  }
}

// -----

// A load takes a plane as its source. Its output buffer is a write and
// cannot be a second, unmarked plane.
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<32xi8>) : !llvm.array<32 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<2xi8>) : !llvm.array<2 x i8>
  llvm.func @talos_rt_v1_native_state_load_plane(!llvm.ptr, !llvm.ptr, i64, i64, i64, i32, i32, !llvm.ptr) -> i32
  llvm.func @alias(%ctx: !llvm.ptr, %bits: i64, %h: i64, %width: i64, %zero: i32) {
    %base = schedule.state.address @__talos_state_value : !llvm.ptr
    %dst = schedule.state.window_address @__talos_state_value[8] : !llvm.ptr
    // expected-error@+1 {{cannot track writes through this state plane address}}
    %status = llvm.call @talos_rt_v1_native_state_load_plane(%ctx, %base, %bits, %h, %width, %zero, %zero, %dst) : (!llvm.ptr, !llvm.ptr, i64, i64, i64, i32, i32, !llvm.ptr) -> i32
    llvm.return
  }
}

// -----

// A pointer may not escape through a constant global.
module {
  llvm.mlir.global internal @__talos_state_value(dense<0> : tensor<32xi8>) : !llvm.array<32 x i8>
  llvm.mlir.global internal @__talos_state_marks(dense<0> : tensor<2xi8>) : !llvm.array<2 x i8>
  llvm.mlir.global internal constant @hidden() : !llvm.ptr {
    // expected-error@+1 {{cannot track a raw state plane address}}
    %p = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
    llvm.return %p : !llvm.ptr
  }
}
