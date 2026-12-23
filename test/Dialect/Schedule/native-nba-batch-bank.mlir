// RUN: talos-opt %s --pass-pipeline='builtin.module(convert-native-schedule-actions-to-llvm,llvm.func(lower-native-ready-words,lower-native-state-access))' -o %t.lowered
// RUN: FileCheck %s < %t.lowered
// RUN: %llvm_dist/bin/mlir-opt %t.lowered --allow-unregistered-dialect --convert-arith-to-llvm --convert-cf-to-llvm | talos-translate --mlir-to-llvmir | %llc -filetype=obj -relocation-model=pic -o %t.o
// RUN: %llvm_dist/bin/clang -O2 %t.o %S/Inputs/native-nba-batch-bank.c -o %t.exe
// RUN: %t.exe

// A generated barrier commits a whole-value change bank (IEEE 1800-2023
// 4.6(b), 9.4.2, 10.4.2): it stores the captured value and wakes exactly the
// consumers of a changed bit, also of a bit that an overwritten capture
// changed and the last one restored. A capture that changes X/Z bits stays
// pending for the runtime commit. The second function's bank has no X/Z words.

// CHECK-LABEL: llvm.func @four_state
// CHECK: llvm.mlir.addressof @bank_unknown
// CHECK: llvm.intr.vector.reduce.or
// CHECK-LABEL: llvm.func @two_state
// CHECK-NOT: bank_unknown
#batch = #schedule.nba_batch_layout<plan = @plan, value = @value, unknown = @unknown, dirty = @dirty, summary = @summary, ingress = @__talos_aot_model_ingress_v1, bitCount = 216, rootCount = 4, capacity = 70>
#all = #schedule.nba_consumer<low = 0, width = 200, bit = 0>
#one = #schedule.nba_consumer<low = 5, width = 1, bit = 1>
#across = #schedule.nba_consumer<low = 60, width = 12, bit = 65>
#tail = #schedule.nba_consumer<low = 192, width = 8, bit = 3>
#four_bank = #schedule.nba_bank_layout<value = @bank_value, unknown = @bank_unknown, transient = @bank_transient, valid = @bank_valid>
#two_bank = #schedule.nba_bank_layout<value = @bank_value, transient = @bank_transient, valid = @bank_valid>
#four = #schedule.nba_commit_layout<offset = 8, width = 200, slots = [], consumers = [#all, #one, #across, #tail], bank = #four_bank>
#two = #schedule.nba_commit_layout<offset = 8, width = 200, slots = [], consumers = [#all, #one, #across, #tail], bank = #two_bank>
module {
  llvm.mlir.global external @plan() : i8
  llvm.mlir.global external @value() : !llvm.array<40 x i8>
  llvm.mlir.global external @unknown() : !llvm.array<40 x i8>
  llvm.mlir.global external @dirty() : i64
  llvm.mlir.global external @summary() : i64
  llvm.mlir.global external @__talos_aot_model_ingress_v1() : !llvm.array<8 x i64>
  llvm.mlir.global external @bank_value() : !llvm.array<4 x i64>
  llvm.mlir.global external @bank_unknown() : !llvm.array<4 x i64>
  llvm.mlir.global external @bank_transient() : !llvm.array<4 x i64>
  llvm.mlir.global external @bank_valid() : i32
  llvm.func @four_state(%ctx: !llvm.ptr, %region: i32, %changed: !llvm.ptr) {
    %status = schedule.nba.batch %ctx, %region, %changed {
      schedule.nba.commit 2 <{layout = #four}>
      schedule.nba.yield
    } {layout = #batch} : (!llvm.ptr, i32, !llvm.ptr) -> i32
    llvm.return
  }
  llvm.func @two_state(%ctx: !llvm.ptr, %region: i32, %changed: !llvm.ptr) {
    %status = schedule.nba.batch %ctx, %region, %changed {
      schedule.nba.commit 2 <{layout = #two}>
      schedule.nba.yield
    } {layout = #batch} : (!llvm.ptr, i32, !llvm.ptr) -> i32
    llvm.return
  }
}
