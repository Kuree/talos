// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 7.2.1, 6.11.2: a packed structure or union with a 4-state
// member is 4-state as a whole, and reading one of its 2-state members
// converts the member's bits: an X or Z bit reads as 0. A 4-state member keeps
// both planes.

!mixed = !simulation.packed_struct<[
  #simulation.field<name = "a", type = i1, ordinal = 0, packedOffset = 5>,
  #simulation.field<name = "d", type = i4, ordinal = 1, packedOffset = 1>,
  #simulation.field<name = "c", type = !simulation.logic<1>, ordinal = 2, packedOffset = 0>
]>
!overlay = !simulation.packed_union<fields = [
  #simulation.field<name = "l", type = !simulation.logic<4>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i4, ordinal = 1, packedOffset = 0>
], isTagged = false>

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @mixed_member_extract {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "mixed.member"
    simulation.code_unit.decl 2 in 0 function hierarchy "mixed.overlay"
    simulation.code_unit.decl 3 in 0 function hierarchy "mixed.logic"

    simulation.func @member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !mixed {simulation.capture_kind = 2 : i32}) -> i4
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      %d = simulation.aggregate.extract %value[1] : (!mixed) -> i4
      simulation.return %d : i4
    }

    simulation.func @overlay(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !overlay {simulation.capture_kind = 2 : i32}) -> i4
        <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %b = simulation.union.extract %value[1] : (!overlay) -> i4
      simulation.return %b : i4
    }

    simulation.func @logic(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: !mixed {simulation.capture_kind = 2 : i32})
        -> !simulation.logic<1>
        <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %c = simulation.aggregate.extract %value[2] : (!mixed) -> !simulation.logic<1>
      simulation.return %c : !simulation.logic<1>
    }
  }
}

// CHECK-LABEL: llvm.func @member(
// CHECK-SAME: %{{.*}}: !llvm.ptr, %[[MV:.*]]: i6, %[[MU:.*]]: i6) -> i4
// CHECK: %[[V:.*]] = llvm.trunc %{{.*}} : i6 to i4
// CHECK: %[[U:.*]] = llvm.trunc %{{.*}} : i6 to i4
// CHECK: %[[ONES:.*]] = llvm.mlir.constant(-1 : i4) : i4
// CHECK: %[[K:.*]] = llvm.xor %[[U]], %[[ONES]] : i4
// CHECK: %[[R:.*]] = llvm.and %[[V]], %[[K]] : i4
// CHECK: llvm.return %[[R]] : i4

// CHECK-LABEL: llvm.func @overlay(
// CHECK-SAME: %{{.*}}: !llvm.ptr, %[[OV:.*]]: i4, %[[OU:.*]]: i4) -> i4
// CHECK: %[[ONES:.*]] = llvm.mlir.constant(-1 : i4) : i4
// CHECK: %[[K:.*]] = llvm.xor %[[OU]], %[[ONES]] : i4
// CHECK: %[[R:.*]] = llvm.and %[[OV]], %[[K]] : i4
// CHECK: llvm.return %[[R]] : i4

// CHECK-LABEL: llvm.func @logic(
// CHECK-NOT: llvm.xor
// CHECK: llvm.insertvalue
// CHECK: llvm.insertvalue
// CHECK: llvm.return
