// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s
// RUN: talos-opt %s --encode-talos-sim-to-bytecode='vpi=off' \
// RUN:   --test-talos-print-bytecode=metadata=true -o /dev/null 2>&1 \
// RUN:   | FileCheck %s --check-prefix=BYTECODE

// A store through a ref argument (13.5.2) says where it assigns reals, as a NaN
// assigned again is a change (IEEE 1800-2023 6.12, 9.4.2, 11.4.5). With `part`
// only the reals of the part that it selects count.

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "a", type = f64, ordinal = 1, packedOffset = 0>,
  #simulation.field<name = "b", type = f64, ordinal = 2, packedOffset = 0>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @argument_ref_store_reals {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "top.write"

    simulation.func private @write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %r: !simulation.argument_ref<!record>
          {simulation.capture_kind = 1 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %value = simulation.argument_ref.load %r
          : !simulation.argument_ref<!record> -> !record
      simulation.argument_ref.store %value to %r
          : !record, !simulation.argument_ref<!record>
      simulation.argument_ref.store %value to %r <{part = array<i64: 2>}>
          : !record, !simulation.argument_ref<!record>
      simulation.argument_ref.store %value to %r <{part = array<i64: 0>}>
          : !record, !simulation.argument_ref<!record>
      simulation.return
    }
  }
}

// CHECK-DAG: llvm.mlir.global internal constant @[[ALL:__talos_real_spans_[0-9]+]]({{\[}}[64, 0, 1 : i32, 64 : i16, 0 : i16], [128, 0, 1 : i32, 64 : i16, 0 : i16]])
// CHECK-DAG: llvm.mlir.global internal constant @[[ONE:__talos_real_spans_[0-9]+]]({{\[}}[128, 0, 1 : i32, 64 : i16, 0 : i16]])
// CHECK-LABEL: llvm.func @write(
// CHECK: llvm.mlir.addressof @[[ALL]]
// CHECK: llvm.call @talos_rt_v1_argument_ref_store_reals(
// CHECK: llvm.mlir.addressof @[[ONE]]
// CHECK: llvm.call @talos_rt_v1_argument_ref_store_reals(
// CHECK-NOT: __talos_real_spans
// CHECK: llvm.call @talos_rt_v1_argument_ref_store(

// In bytecode each span is three more inputs after the five of a plain store.
// BYTECODE: intrinsic 1: id={{.*}} inputs=11 outputs=0
// BYTECODE-NEXT: intrinsic 2: id={{.*}} inputs=8 outputs=0
// BYTECODE-NEXT: intrinsic 3: id={{.*}} inputs=5 outputs=0
