// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off require-bytecode=true' --test-talos-print-bytecode -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 6.21: automatic storage lasts only as long as its call. A
// bytecode frame gives up its owner reference to an automatic allocation
// where the lifetime instrumentation releases it, through the runtime's
// owner-release intrinsic. A reference to the storage held through an
// argument reference holds it for the frame until the frame releases it
// (13.5.2), so the storage outlives the owner release.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-i32:32-i16:16-i8:8-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @design {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.hold" debug "hold"
    simulation.func @hold(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      %value = arith.constant 42 : i32
      %ref = simulation.ref.alloc %value : i32 -> !simulation.ref<i32>
      %read = simulation.ref.load %ref : !simulation.ref<i32> -> i32
      %arg = simulation.argument_ref.from_ref %ref : !simulation.ref<i32> -> !simulation.argument_ref<i32>
      simulation.argument_ref.frame_retain %arg : !simulation.argument_ref<i32>
      simulation.ref.release_owner %ref : !simulation.ref<i32>
      simulation.argument_ref.frame_release %arg : !simulation.argument_ref<i32>
      simulation.return
    }
  }
}

// CHECK: intrinsic {{.*}}id=0x00010203 inputs=1 outputs=1 flags=0
// CHECK: intrinsic {{.*}}id=0x00010261 inputs=1 outputs=0 flags=0
// CHECK-NEXT: intrinsic {{.*}}id=0x00010260 inputs=1 outputs=0 flags=0
// CHECK-NEXT: intrinsic {{.*}}id=0x00010262 inputs=1 outputs=0 flags=0
