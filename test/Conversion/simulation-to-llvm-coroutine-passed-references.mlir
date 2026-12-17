// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 9.6.2, 9.7: a task's caller passes on one reference to each
// automatic variable it passes by reference, as a spawner does for each one
// its child captures. Their frames mark those captures with flag 16, so that
// destroying an activation a disable or kill ended before it returned releases
// them. An initial procedure only captures static variables.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @passed_references {
    simulation.scope.decl 0 hierarchy "top" debug "top"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.procedure" debug "procedure"
    simulation.code_unit.decl 2 in 0 fork hierarchy "top.child" debug "child" <{internal}>
    simulation.code_unit.decl 3 in 0 task hierarchy "top.task" debug "task" <{internal}>

    simulation.func @child(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: i64 {simulation.capture_kind = 1 : i32},
        %variable: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64}> {
      simulation.suspend.change %variable to ^resumed : !simulation.ref<i8>
    ^resumed:
      simulation.return
    }

    simulation.func @task(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %variable: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 12 : i32, code_unit_id = 3 : i64}> {
      simulation.suspend.change %variable to ^resumed : !simulation.ref<i8>
    ^resumed:
      simulation.return
    }

    simulation.func @procedure(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %variable: !simulation.ref<i8> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 1 : i64}> {
      simulation.suspend.change %variable to ^resumed : !simulation.ref<i8>
    ^resumed:
      simulation.return
    }
  }
}

// CHECK-DAG: llvm.func @child.__talos_coro_ramp{{.*}}fields = [#native.frame_field<kind = 1, flags = 0, offset = 0, size = 8, alignment = 8, reserved = 0>, #native.frame_field<kind = 1, flags = 16, offset = 8, size = 8, alignment = 8, reserved = 0>,
// CHECK-DAG: llvm.func @task.__talos_coro_ramp{{.*}}fields = [#native.frame_field<kind = 1, flags = 16, offset = 0, size = 8, alignment = 8, reserved = 0>,
// CHECK-DAG: llvm.func @procedure.__talos_coro_ramp{{.*}}fields = [#native.frame_field<kind = 1, flags = 0, offset = 0, size = 8, alignment = 8, reserved = 0>,
