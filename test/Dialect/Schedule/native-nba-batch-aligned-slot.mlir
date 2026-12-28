// RUN: talos-opt %s --convert-native-schedule-actions-to-llvm | FileCheck %s

// A nonblocking assignment to bits 8 to 23 of a root commits whole bytes of
// each plane (IEEE 1800-2023 10.4.2). Nothing of the old bytes stays, so that
// the barrier stores the staged bits as they are, without shift or merge.
// CHECK-LABEL: llvm.func @aligned
// CHECK-DAG: %[[VBASE:.*]] = llvm.mlir.addressof @value : !llvm.ptr
// CHECK-DAG: %[[UBASE:.*]] = llvm.mlir.addressof @unknown : !llvm.ptr
// CHECK: %[[ALL:.*]] = llvm.mlir.constant(65535 : i64)
// CHECK: %[[VALUE:.*]] = llvm.mlir.addressof @staged_value
// CHECK-NEXT: %[[V:.*]] = llvm.load %[[VALUE]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: %[[UNKNOWN:.*]] = llvm.mlir.addressof @staged_unknown
// CHECK-NEXT: %[[U:.*]] = llvm.load %[[UNKNOWN]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NOT: arith.shrui
// CHECK-DAG: %[[VBITS:.*]] = arith.andi %[[V]], %[[ALL]] : i64
// CHECK-DAG: %[[UBITS:.*]] = arith.andi %[[U]], %[[ALL]] : i64
// CHECK-NOT: {{arith.shrui|arith.shli}}
// CHECK: %[[VBYTES:.*]] = llvm.trunc %[[VBITS]] : i64 to i16
// CHECK-NOT: {{arith.shli|arith.ori}}
// CHECK: %[[VOFF:.*]] = llvm.mlir.constant(2 : i64)
// CHECK: %[[VPTR:.*]] = llvm.getelementptr %[[VBASE]][%[[VOFF]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// CHECK: llvm.store %[[VBYTES]], %[[VPTR]] {alignment = 1 : i64} : i16, !llvm.ptr
// CHECK-NOT: {{arith.shrui|arith.shli}}
// CHECK: %[[UBYTES:.*]] = llvm.trunc %[[UBITS]] : i64 to i16
// CHECK-NOT: {{arith.shli|arith.ori}}
// CHECK: %[[UOFF:.*]] = llvm.mlir.constant(2 : i64)
// CHECK: %[[UPTR:.*]] = llvm.getelementptr %[[UBASE]][%[[UOFF]]] : (!llvm.ptr, i64) -> !llvm.ptr, i8
// CHECK: llvm.store %[[UBYTES]], %[[UPTR]] {alignment = 1 : i64} : i16, !llvm.ptr
// CHECK-NOT: arith.shli
// CHECK-LABEL: llvm.func @unaligned
// CHECK: arith.shrui
// CHECK: arith.shli
// CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i24, !llvm.ptr
#batch = #schedule.nba_batch_layout<plan = @plan, value = @value, unknown = @unknown, dirty = @dirty, summary = @summary, ingress = @__talos_aot_model_ingress_v1, bitCount = 256, rootCount = 66, capacity = 130>
#slot = #schedule.nba_slot_layout<offset = @offset, value = @staged_value, unknown = @staged_unknown, valid = @valid, width = 16, constantOffset = 8 : i64>
#aligned = #schedule.nba_commit_layout<offset = 8, width = 32, slots = [#slot], consumers = []>
#unaligned = #schedule.nba_commit_layout<offset = 9, width = 32, slots = [#slot], consumers = []>
module {
  llvm.mlir.global external @plan() : i8
  llvm.mlir.global external @value() : !llvm.array<40 x i8>
  llvm.mlir.global external @unknown() : !llvm.array<40 x i8>
  llvm.mlir.global external @dirty() : !llvm.array<2 x i64>
  llvm.mlir.global external @summary() : i64
  llvm.mlir.global external @__talos_aot_model_ingress_v1() : !llvm.array<8 x i64>
  llvm.mlir.global external @offset() : i64
  llvm.mlir.global external @staged_value() : i64
  llvm.mlir.global external @staged_unknown() : i64
  llvm.mlir.global external @valid() : i32
  llvm.func @aligned(%ctx: !llvm.ptr, %region: i32, %changed: !llvm.ptr) {
    %status = schedule.nba.batch %ctx, %region, %changed {
      schedule.nba.commit 1 <{layout = #aligned}>
      schedule.nba.yield
    } {layout = #batch} : (!llvm.ptr, i32, !llvm.ptr) -> i32
    llvm.return
  }
  llvm.func @unaligned(%ctx: !llvm.ptr, %region: i32, %changed: !llvm.ptr) {
    %status = schedule.nba.batch %ctx, %region, %changed {
      schedule.nba.commit 1 <{layout = #unaligned}>
      schedule.nba.yield
    } {layout = #batch} : (!llvm.ptr, i32, !llvm.ptr) -> i32
    llvm.return
  }
}
