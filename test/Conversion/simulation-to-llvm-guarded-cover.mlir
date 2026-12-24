// RUN: talos-opt %s --pass-pipeline='builtin.module(convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// A read in a two-state copy drops the unknown plane only for state that the
// guard of the copy tested. The guard here tested storage 0 but not storage 1,
// which can hold X (IEEE 1800-2023 6.8), so only the read of storage 0 is free
// of the unknown plane. A copy without a list has no tested state.
!c = !simulation.context
!l8 = !simulation.logic<8>
!r8 = !simulation.ref<!l8>
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @cover {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.listed"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.unlisted"
    simulation.storage.decl 0 in 0 : !l8 design
    simulation.storage.decl 1 in 0 : !l8 design
    // CHECK-LABEL: llvm.func @listed(
    // CHECK: %[[VALUES:.*]] = llvm.mlir.addressof @__talos_state_value
    // CHECK: llvm.call @talos_rt_v1_native_state_load_plane(%{{.*}}, %[[VALUES]],
    // CHECK-NEXT: %[[X:.*]] = llvm.load
    // CHECK-NEXT: llvm.intr.lifetime.end
    // CHECK-NEXT: %[[KNOWN:.*]] = llvm.mlir.constant(0 : i8)
    // CHECK: llvm.call @talos_rt_v1_native_state_load_plane(%{{.*}}, %[[VALUES]],
    // CHECK: %[[UNKNOWNS:.*]] = llvm.mlir.addressof @__talos_state_unknown
    // CHECK: llvm.call @talos_rt_v1_native_state_load_plane(%{{.*}}, %[[UNKNOWNS]],
    // CHECK-NEXT: %[[U:.*]] = llvm.load
    // CHECK: llvm.insertvalue %[[X]], %{{.*}}[0]
    // CHECK-NEXT: llvm.insertvalue %[[KNOWN]], %{{.*}}[1]
    // CHECK: llvm.insertvalue %[[U]], %{{.*}}[3]
    // CHECK: llvm.return
    simulation.func @listed(%ctx: !c {simulation.capture_kind = 0 : i32})
        -> (!l8, !l8) <{entry_kind = 8 : i32, code_unit_id = 1 : i64}>
        attributes {schedule.eval.inductive_two_state, schedule.eval.known_state = array<i64: 1, 0, 0, 8>} {
      %a = simulation.context.storage %ctx[0] : !r8
      %b = simulation.context.storage %ctx[1] : !r8
      %x = simulation.ref.load %a : !r8 -> !l8
      %y = simulation.ref.load %b : !r8 -> !l8
      simulation.return %x, %y : !l8, !l8
    }
    // CHECK-LABEL: llvm.func @unlisted(
    // CHECK: llvm.mlir.addressof @__talos_state_unknown
    // CHECK: llvm.return
    simulation.func @unlisted(%ctx: !c {simulation.capture_kind = 0 : i32})
        -> !l8 <{entry_kind = 8 : i32, code_unit_id = 2 : i64}>
        attributes {schedule.eval.inductive_two_state} {
      %a = simulation.context.storage %ctx[0] : !r8
      %x = simulation.ref.load %a : !r8 -> !l8
      simulation.return %x : !l8
    }
  }
}
