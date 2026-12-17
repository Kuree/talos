// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 13.3, 13.5.2: a task call passes on one reference to each
// automatic variable it passes by reference, and the task releases it. The
// caller keeps its own reference to a variable it uses after the call, without
// taking another one, also when another argument is a four-state value, which is
// two words to the callee.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @task_call_references {
    simulation.scope.decl 0 hierarchy "top" debug "top"
    simulation.code_unit.decl 1 in 0 task hierarchy "top.task" debug "task" <{internal}>
    simulation.code_unit.decl 3 in 0 initial hierarchy "top.four_state" debug "four_state"

    simulation.func @task(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %variable: !simulation.ref<i8> {simulation.capture_kind = 1 : i32},
        %value: !simulation.logic<8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 1 : i64}> {
      simulation.suspend.change %variable to ^resumed : !simulation.ref<i8>
    ^resumed:
      simulation.return
    }

    simulation.func @four_state(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %initial = arith.constant 7 : i8
      %value = simulation.logic.from_bits %initial : i8 -> !simulation.logic<8>
      %variable = simulation.ref.alloc %initial : i8 -> !simulation.ref<i8>
      simulation.task.call @task(%ctx, %variable, %value, %variable) arguments 3
        to ^after <{site = #schedule.continuation<id = 7>}> :
        !simulation.context, !simulation.ref<i8>, !simulation.logic<8>,
        !simulation.ref<i8>
    ^after(%kept: !simulation.ref<i8>):
      simulation.ref.store %initial to %kept : i8, !simulation.ref<i8>
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @four_state.__talos_group_body(
// CHECK: llvm.call @talos_rt_v1_native_state_alloc(
// CHECK: %[[VARIABLE:.*]] = llvm.load %{{.*}} : !llvm.ptr -> i64
// CHECK: llvm.call @talos_rt_v1_native_state_retain(%{{.*}}, %[[VARIABLE]])
// CHECK-NOT: llvm.call @talos_rt_v1_native_state_retain
// CHECK: llvm.call @task.__talos_activate(%{{.*}}, %[[VARIABLE]],
// CHECK-NOT: llvm.call @talos_rt_v1_native_state_retain
// CHECK: llvm.call @talos_rt_v1_native_state_release(
// CHECK-LABEL: llvm.func @four_state.__talos_native_execute(
