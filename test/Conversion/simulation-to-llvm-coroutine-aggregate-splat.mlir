// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// Replicated unpacked array patterns wider than 128 bits with byte-aligned
// periods fill a memory buffer using 128-bit vector stores (straight-line up
// to 512 bytes, a 256-byte loop above) instead of wide integer doubling or
// read-and-write memcpy doubling. Patterns up to 128 bits remain in registers.

!pair = !simulation.unpacked_array<0 : 1 x i32>
!arr4 = !simulation.unpacked_array<0 : 3 x i32>
!arr9 = !simulation.unpacked_array<0 : 8 x i32>
!arr64 = !simulation.unpacked_array<0 : 63 x i32>
!arr128 = !simulation.unpacked_array<0 : 127 x i32>
!arr256 = !simulation.unpacked_array<0 : 255 x i32>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @aggregate_splat_vectors {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "small_128"
    simulation.code_unit.decl 2 in 0 function hierarchy "odd_36"
    simulation.code_unit.decl 3 in 0 function hierarchy "straight_256"
    simulation.code_unit.decl 4 in 0 function hierarchy "straight_512"
    simulation.code_unit.decl 5 in 0 function hierarchy "loop_1024"

    // 128 bits stays in scalar registers without a stack buffer.
    // CHECK-LABEL: llvm.func @small_128(
    // CHECK-NOT: llvm.alloca
    // CHECK-NOT: vector<
    // CHECK: llvm.shl
    // CHECK: llvm.or
    // CHECK: llvm.return
    simulation.func @small_128(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: i32 {simulation.capture_kind = 2 : i32},
        %y: i32 {simulation.capture_kind = 2 : i32},
        %idx: i32 {simulation.capture_kind = 2 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %p = simulation.aggregate.construct %x, %y : (i32, i32) -> !pair
      %a = simulation.aggregate.splat %p : (!pair) -> !arr4
      %v = simulation.array.extract_dynamic %a[%idx] : (!arr4, i32) -> i32
      simulation.return %v : i32
    }

    // 36 bytes (9 x i32) uses one 32-byte vector store plus one 4-byte tail.
    // CHECK-LABEL: llvm.func @odd_36(
    // CHECK-NOT: i288
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<4xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i32, !llvm.ptr
    // CHECK-NOT: i288
    // CHECK: llvm.return
    simulation.func @odd_36(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: i32 {simulation.capture_kind = 2 : i32},
        %idx: i32 {simulation.capture_kind = 2 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %a = simulation.aggregate.splat %x : (i32) -> !arr9
      %v = simulation.array.extract_dynamic %a[%idx] : (!arr9, i32) -> i32
      simulation.return %v : i32
    }

    // 256 bytes (64 x i32) emits four straight-line 64-byte vector stores.
    // CHECK-LABEL: llvm.func @straight_256(
    // CHECK-NOT: i2048
    // CHECK-NOT: llvm.mul
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK-NOT: i2048
    // CHECK: llvm.return
    simulation.func @straight_256(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: i32 {simulation.capture_kind = 2 : i32},
        %y: i32 {simulation.capture_kind = 2 : i32},
        %idx: i32 {simulation.capture_kind = 2 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %p = simulation.aggregate.construct %x, %y : (i32, i32) -> !pair
      %a = simulation.aggregate.splat %p : (!pair) -> !arr64
      %v = simulation.array.extract_dynamic %a[%idx] : (!arr64, i32) -> i32
      simulation.return %v : i32
    }

    // 512 bytes (128 x i32) emits eight straight-line 64-byte vector stores.
    // CHECK-LABEL: llvm.func @straight_512(
    // CHECK-NOT: i4096
    // CHECK-NOT: llvm.mul
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK-NOT: i4096
    // CHECK: llvm.return
    simulation.func @straight_512(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: i32 {simulation.capture_kind = 2 : i32},
        %y: i32 {simulation.capture_kind = 2 : i32},
        %idx: i32 {simulation.capture_kind = 2 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %p = simulation.aggregate.construct %x, %y : (i32, i32) -> !pair
      %a = simulation.aggregate.splat %p : (!pair) -> !arr128
      %v = simulation.array.extract_dynamic %a[%idx] : (!arr128, i32) -> i32
      simulation.return %v : i32
    }

    // Above 512 bytes, a 256-byte vector-store loop fills the buffer without
    // memcpy reads.
    // CHECK-LABEL: llvm.func @loop_1024(
    // CHECK-NOT: i8192
    // CHECK-NOT: llvm.intr.memcpy
    // CHECK: %[[STEP:.*]] = llvm.mlir.constant(256 : i64) : i64
    // CHECK: %[[LIMIT:.*]] = llvm.mlir.constant(1024 : i64) : i64
    // CHECK: llvm.br ^[[LOOP:bb[0-9]+]](
    // CHECK: ^[[LOOP]](%[[OFF:.*]]: i64):
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 8 : i64} : vector<8xi64>, !llvm.ptr
    // CHECK: %[[NEXT:.*]] = llvm.add %[[OFF]], %[[STEP]] : i64
    // CHECK: %[[MORE:.*]] = llvm.icmp "ult" %[[NEXT]], %[[LIMIT]] : i64
    // CHECK: llvm.cond_br %[[MORE]], ^[[LOOP]](%[[NEXT]] : i64),
    // CHECK-NOT: llvm.intr.memcpy
    // CHECK: llvm.return
    simulation.func @loop_1024(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %x: i32 {simulation.capture_kind = 2 : i32},
        %y: i32 {simulation.capture_kind = 2 : i32},
        %idx: i32 {simulation.capture_kind = 2 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %p = simulation.aggregate.construct %x, %y : (i32, i32) -> !pair
      %a = simulation.aggregate.splat %p : (!pair) -> !arr256
      %v = simulation.array.extract_dynamic %a[%idx] : (!arr256, i32) -> i32
      simulation.return %v : i32
    }
  }
}
