// RUN: talos-opt %s --materialize-native-eval-routes | FileCheck %s

// The queue of ordered assignments has one drain (IEEE 1800-2023 4.6(b),
// 10.4.2), which the four-state barrier and the canonical two-state one call.
// The fast barrier runs in every cycle of the steady state and has the code of
// the drain in place of the call. A queued record can hold X/Z bits in a
// two-state step too, so that code keeps the record's unknown plane, while the
// barrier itself reads the accumulator's as zero.
// CHECK-LABEL: llvm.func @__talos_aot_static_nba_commit_v1(
// CHECK: llvm.call @__talos_aot_ordered_nba_drain_v1(
// CHECK: [unknown]
// CHECK: llvm.return
// CHECK-LABEL: llvm.func internal @__talos_aot_static_nba_commit_two_state_v1(
// CHECK: llvm.call @__talos_aot_ordered_nba_drain_v1(
// CHECK-NOT: [unknown]
// CHECK: llvm.return
// The stack slot of the drain moves to the frame of the barrier, and a failed
// record's status returns through the branch that the call had.
// CHECK-LABEL: llvm.func internal @__talos_aot_static_nba_commit_two_state_fast_v1(
// CHECK: %[[SLOT:.*]] = llvm.alloca
// CHECK-NOT: llvm.call
// CHECK: cf.br ^[[DRAIN:bb[0-9]+]](
// CHECK: ^[[DRAIN]](
// CHECK: llvm.store %{{.*}}, %[[SLOT]]
// CHECK: %[[QUEUED:.*]] = llvm.load %{{.*}} {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: schedule.state.store %[[QUEUED]], @__talos_state_unknown[0]
// CHECK: cf.br ^[[AFTER:bb[0-9]+]](%{{.*}} : i32)
// CHECK: cf.br ^[[AFTER]](%{{.*}} : i32)
// CHECK: ^[[AFTER]](%[[STATUS:.*]]: i32):
// CHECK: llvm.icmp "eq" %[[STATUS]],
// CHECK-NOT: [unknown]
// CHECK: llvm.return
// CHECK-LABEL: llvm.func @dispatch(
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"} {
  llvm.mlir.global internal @acc(dense<0> : tensor<136xi8>) : !llvm.array<136 x i8>
  llvm.mlir.global internal @__talos_state_unknown(dense<0> : tensor<8xi8>) : !llvm.array<8 x i8>
  llvm.func @__talos_aot_static_nba_commit_v1(%ctx: !llvm.ptr, %frame: !llvm.ptr, %region: i32, %out: !llvm.ptr) -> i32 {
    %status = llvm.call @__talos_aot_ordered_nba_drain_v1(%ctx, %out) : (!llvm.ptr, !llvm.ptr) -> i32
    %ok = llvm.mlir.constant(0 : i32) : i32
    %done = llvm.icmp "eq" %status, %ok : i32
    llvm.cond_br %done, ^commit, ^fail
  ^commit:
    %r = schedule.nba.acc.address @acc : !llvm.ptr
    %staged = schedule.nba.acc.load %r[unknown] <{alignment = 8 : i64}> : i64
    llvm.store %staged, %out {alignment = 8 : i64} : i64, !llvm.ptr
    llvm.return %ok : i32
  ^fail:
    llvm.return %status : i32
  }
  llvm.func internal @__talos_aot_ordered_nba_drain_v1(%ctx: !llvm.ptr, %record: !llvm.ptr) -> i32 {
    %one = llvm.mlir.constant(1 : i64) : i64
    %slot = llvm.alloca %one x i64 {alignment = 8 : i64} : (i64) -> !llvm.ptr
    llvm.store %one, %slot {alignment = 8 : i64} : i64, !llvm.ptr
    %unknown = llvm.load %record {alignment = 8 : i64} : !llvm.ptr -> i64
    schedule.state.store %unknown, @__talos_state_unknown[0] <{alignment = 1 : i64}> : i64
    %bad = llvm.icmp "eq" %unknown, %one : i64
    llvm.cond_br %bad, ^fail, ^done
  ^fail:
    %two = llvm.mlir.constant(2 : i32) : i32
    llvm.return %two : i32
  ^done:
    %zero = llvm.mlir.constant(0 : i32) : i32
    llvm.return %zero : i32
  }
  llvm.func @__talos_aot_static_nba_commit_two_state_fast_v1(!llvm.ptr, !llvm.ptr, i32, !llvm.ptr) -> i32
  llvm.func @__talos_aot_static_nba_commit_two_state_v1(!llvm.ptr, !llvm.ptr, i32, !llvm.ptr) -> i32
  llvm.func @dispatch(%ctx: !llvm.ptr, %frame: !llvm.ptr, %out: !llvm.ptr) -> i32 {
    %region = llvm.mlir.constant(2 : i32) : i32
    %r = llvm.call @__talos_aot_static_nba_commit_two_state_fast_v1(%ctx, %frame, %region, %out) : (!llvm.ptr, !llvm.ptr, i32, !llvm.ptr) -> i32
    %c = llvm.call @__talos_aot_static_nba_commit_two_state_v1(%ctx, %frame, %region, %out) : (!llvm.ptr, !llvm.ptr, i32, !llvm.ptr) -> i32
    %s = llvm.add %r, %c : i32
    llvm.return %s : i32
  }
}
