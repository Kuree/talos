// RUN: talos-opt %s --test-talos-unroll-loops --talos-materialize-native-eval-groups | FileCheck %s

// A note of --debug-check-wakeups reads the signals that its process watches
// from the state (IEEE 1800-2023 9.4.2). So the note of a values body follows
// the stores of whoever calls the body, instead of standing in it.
// CHECK-LABEL: llvm.func internal @writer.__talos_eval_values(
// CHECK-SAME: schedule.eval.value_lanes = array<i64: 0, 0, 2, 1>
// CHECK-NOT: @talos_rt_v1_context_note_generated_sleep
// CHECK-LABEL: llvm.func @writer(
// CHECK: llvm.call @writer.__talos_eval_values
// CHECK: schedule.state.store
// CHECK: llvm.call @talos_rt_v1_context_note_generated_sleep

// Returns with different notes keep the body as it is.
// CHECK-NOT: @mixed.__talos_eval_values
// CHECK-LABEL: llvm.func @mixed(
// CHECK: llvm.call @talos_rt_v1_context_note_generated_sleep
// CHECK: llvm.call @talos_rt_v1_context_note_generated_sleep

// CHECK-LABEL: llvm.func @run(
// CHECK: llvm.call @writer.__talos_eval_values
// CHECK: %[[SLOT:.*]] = llvm.mlir.constant(7 : i32)
// CHECK: %[[CONTINUATION:.*]] = llvm.mlir.constant(3 : i32)
// CHECK: %[[ASLEEP:.*]] = llvm.mlir.constant(1 : i32)
// CHECK: schedule.state.store
// CHECK: llvm.call @talos_rt_v1_context_note_generated_sleep(%{{.*}}, %[[SLOT]], %[[CONTINUATION]], %[[ASLEEP]])
// CHECK: llvm.call @mixed(

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.check_wakeups, schedule.native.max_inline_ops = 256 : i64} {
  llvm.mlir.global @__talos_state_value(dense<[52, 18]> : tensor<2xi8>) : !llvm.array<2 x i8>
  llvm.mlir.global internal @checksum(0 : i16) : i16
  llvm.mlir.global external thread_local @__talos_current_context() : !llvm.ptr
  llvm.func @talos_rt_v1_context_note_generated_sleep(!llvm.ptr, i32, i32, i32)
  llvm.func @writer(%take: i1) attributes {schedule.eval.raw_captures, passthrough = ["noinline"]} {
    %old = schedule.state.load @__talos_state_value[0] <{alignment = 1 : i64}> : i16
    %one = llvm.mlir.constant(1 : i16) : i16
    %c0 = arith.constant 0 : index
    %c1 = arith.constant 1 : index
    %c300 = arith.constant 300 : index
    %work = scf.for %i = %c0 to %c300 step %c1 iter_args(%sum = %old) -> (i16) {
      %next = llvm.add %sum, %one : i16
      scf.yield %next : i16
    }
    %checksum = llvm.mlir.addressof @checksum : !llvm.ptr
    llvm.store %work, %checksum : i16, !llvm.ptr
    %current = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
    %context = llvm.load %current : !llvm.ptr -> !llvm.ptr
    %slot = llvm.mlir.constant(7 : i32) : i32
    %continuation = llvm.mlir.constant(3 : i32) : i32
    %asleep = llvm.mlir.constant(1 : i32) : i32
    llvm.cond_br %take, ^update, ^done
  ^update:
    schedule.state.store %work, @__talos_state_value[0] <{alignment = 1 : i64}> : i16
    llvm.call @talos_rt_v1_context_note_generated_sleep(%context, %slot, %continuation, %asleep) : (!llvm.ptr, i32, i32, i32) -> ()
    llvm.return
  ^done:
    llvm.call @talos_rt_v1_context_note_generated_sleep(%context, %slot, %continuation, %asleep) : (!llvm.ptr, i32, i32, i32) -> ()
    llvm.return
  }
  llvm.func @mixed(%take: i1) attributes {schedule.eval.raw_captures, passthrough = ["noinline"]} {
    %old = schedule.state.load @__talos_state_value[0] <{alignment = 1 : i64}> : i16
    %one = llvm.mlir.constant(1 : i16) : i16
    %c0 = arith.constant 0 : index
    %c1 = arith.constant 1 : index
    %c300 = arith.constant 300 : index
    %work = scf.for %i = %c0 to %c300 step %c1 iter_args(%sum = %old) -> (i16) {
      %next = llvm.add %sum, %one : i16
      scf.yield %next : i16
    }
    %checksum = llvm.mlir.addressof @checksum : !llvm.ptr
    llvm.store %work, %checksum : i16, !llvm.ptr
    %current = llvm.mlir.addressof @__talos_current_context : !llvm.ptr
    %context = llvm.load %current : !llvm.ptr -> !llvm.ptr
    %slot = llvm.mlir.constant(8 : i32) : i32
    %continuation = llvm.mlir.constant(4 : i32) : i32
    %asleep = llvm.mlir.constant(1 : i32) : i32
    %awake = llvm.mlir.constant(0 : i32) : i32
    llvm.cond_br %take, ^waits, ^stands
  ^waits:
    llvm.call @talos_rt_v1_context_note_generated_sleep(%context, %slot, %continuation, %asleep) : (!llvm.ptr, i32, i32, i32) -> ()
    llvm.return
  ^stands:
    llvm.call @talos_rt_v1_context_note_generated_sleep(%context, %slot, %continuation, %awake) : (!llvm.ptr, i32, i32, i32) -> ()
    llvm.return
  }
  llvm.func @run(%take: i1) attributes {schedule.eval.ranked_members = array<i32: 0, 1, 2>} {
    llvm.call @writer(%take) {schedule.eval.group_member = 0 : i32} : (i1) -> ()
    llvm.call @mixed(%take) {schedule.eval.group_member = 1 : i32} : (i1) -> ()
    llvm.call @writer(%take) {schedule.eval.group_member = 2 : i32} : (i1) -> ()
    llvm.return
  }
}
