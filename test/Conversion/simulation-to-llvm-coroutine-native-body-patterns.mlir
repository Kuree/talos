// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

module attributes {
  llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @native_body_patterns {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "native_body_patterns.identity"
    simulation.code_unit.decl 2 in 0 initial hierarchy "native_body_patterns.child"
    simulation.code_unit.decl 3 in 0 initial hierarchy "native_body_patterns.caller"

    simulation.func private @identity(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32},
        %value: i8 {simulation.capture_kind = 2 : i32}) -> i8
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> {
      simulation.return %value : i8
    }

    simulation.func @child(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      simulation.return
    }

    simulation.func @caller(
        %ctx: !simulation.context
            {simulation.capture_kind = 0 : i32},
        %value: i8 {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 3 : i64, entry_kind = 1 : i32}> {
      %result = simulation.call @identity(%ctx, %value) :
          (!simulation.context, i8) -> i8
      %spawned = simulation.spawn @child(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }
  }
}

// CHECK-LABEL: llvm.func @identity(
// CHECK: llvm.return %{{.*}} : i8
// CHECK-LABEL: llvm.func @child(
// CHECK: llvm.return %{{.*}} : i32
// CHECK-LABEL: llvm.func @caller(
// CHECK: llvm.call @identity
// CHECK: llvm.call @child.__talos_spawn
// CHECK: llvm.return %{{.*}} : i32
// CHECK-NOT: simulation.call
// CHECK-NOT: simulation.spawn
// CHECK-NOT: simulation.return
