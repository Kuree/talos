// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-edit-attributes{op=simulation.context.net set={id = 3 : i64}},simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=UNKNOWN
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-edit-attributes{op=simulation.override erase=true},simulation.design(talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// A force masks every contribution to the collapsed net until release
// (IEEE 1800-2023 10.6.2, 23.3.3.7). Driver 0 belongs to the separate
// group, even though net 0 is forced. The second run supplies net 3 in
// place of capture 0, so the binding is unproved. A release alone also
// needs the group on the runtime path.
!ctx = !simulation.context
!word = !simulation.logic<4>
!net = !simulation.net<!word>
!driver = !simulation.driver<!word>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128"} {
  simulation.design @groups {
    simulation.scope.decl 0
    simulation.net.decl 0 in 0 : !word design
    simulation.net.decl 1 in 0 : !word design
    simulation.net.decl 2 in 0 : !word design
    simulation.net.decl 3 in 0 : !word design
    simulation.net.connect.decl 0 in 0 0[0] to 1[3] width 4 reversed = true
    simulation.net.connect.decl 1 in 0 1[0] to 2[0] width 4 reversed = false
    simulation.driver.decl 0 in 0 drives 3 : !word design
    simulation.driver.decl 1 in 0 drives 2 : !word design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "held"
    simulation.code_unit.decl 3 in 0 function hierarchy "unrelated"
    simulation.code_unit.decl 4 in 0 function hierarchy "claim"

    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %n = simulation.context.net %ctx[0] : !net
      simulation.call @claim(%ctx, %n) : (!ctx, !net) -> ()
      simulation.return
    }
    simulation.func private @claim(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %n: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %bit = simulation.net.extract %n from 1 : !net -> !simulation.net<!simulation.logic<1>>
      %one = simulation.logic.constant true, false : !simulation.logic<1>
      simulation.override %bit = %one assign false : !simulation.net<!simulation.logic<1>>, !simulation.logic<1>
      simulation.release_override %bit assign false : !simulation.net<!simulation.logic<1>>
      simulation.return
    }

    // CHECK-LABEL: llvm.func @held(
    // CHECK: llvm.call @talos_rt_v1_native_state_load_plane
    // CHECK: llvm.call @talos_rt_v1_native_state_store_plane
    // CHECK: llvm.return
    simulation.func @held(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> !word <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %n = simulation.context.net %ctx[2] : !net
      %d = simulation.context.driver %ctx[1] : !driver
      %v = simulation.net.read %n : !net -> !word
      simulation.driver.drive %d = %v : !driver, !word
      simulation.return %v : !word
    }

    // CHECK-LABEL: llvm.func @unrelated(
    // CHECK-NOT: native_state_load_plane
    // CHECK-NOT: native_state_store_plane
    // CHECK: llvm.return
    // UNKNOWN-LABEL: llvm.func @unrelated(
    // UNKNOWN: llvm.call @talos_rt_v1_native_state_load_plane
    // UNKNOWN: llvm.call @talos_rt_v1_native_state_store_plane
    simulation.func @unrelated(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> !word <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %n = simulation.context.net %ctx[3] : !net
      %d = simulation.context.driver %ctx[0] : !driver
      %v = simulation.net.read %n : !net -> !word
      simulation.driver.drive %d = %v : !driver, !word
      simulation.return %v : !word
    }
  }
}
