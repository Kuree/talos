// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph),prepare-native-schedule-inputs,schedule-plan-native-state,prepare-native-process-frames,schedule-plan-native-actors,schedule-specialize-native-captures)' | FileCheck %s

// Specializing @first removes the last metadata use of @second. Both helpers
// lose an argument referring to @pinned, but @first still names it in its
// function attributes, preserving @pinned's ABI.
// CHECK-LABEL: simulation.func @root(
// CHECK-SAME: %[[CTX:[a-zA-Z0-9_]+]]:
// CHECK: %[[REF:[a-zA-Z0-9_]+]] = simulation.context.storage
// CHECK: simulation.call @first(%[[CTX]])
// CHECK: simulation.call @second(%[[CTX]])
// CHECK: simulation.call @pinned(%[[CTX]], %[[REF]])

!c = !simulation.context
!r = !simulation.ref<i32>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i16:16-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @test {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "test.root"
    simulation.code_unit.decl 2 in 0 function hierarchy "test.first"
    simulation.code_unit.decl 3 in 0 function hierarchy "test.second"
    simulation.code_unit.decl 4 in 0 function hierarchy "test.pinned"
    simulation.func @root(%ctx: !c {simulation.capture_kind = 0 : i32}) attributes {entry_kind = 0 : i32, code_unit_id = 1 : i64} {
      %r = simulation.context.storage %ctx[0] : !r
      simulation.call @first(%ctx, %r) : (!c, !r) -> ()
      simulation.call @second(%ctx, %r) : (!c, !r) -> ()
      simulation.call @pinned(%ctx, %r) : (!c, !r) -> ()
      simulation.return
    }
    simulation.func private @first(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, test.refs = [@second, @pinned]}) attributes {entry_kind = 8 : i32, code_unit_id = 2 : i64, test.refs = [@pinned]} {
      simulation.return
    }
    simulation.func private @second(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, test.refs = [@pinned]}) attributes {entry_kind = 8 : i32, code_unit_id = 3 : i64} {
      simulation.return
    }
    simulation.func private @pinned(%ctx: !c {simulation.capture_kind = 0 : i32}, %r: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) attributes {entry_kind = 8 : i32, code_unit_id = 4 : i64} {
      simulation.return
    }
  }
}
