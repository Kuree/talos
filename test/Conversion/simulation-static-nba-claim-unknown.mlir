// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-specialize-static-state-nba),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// With writable VPI the runtime can own the slot of a nonblocking assignment.
// The claim then passes both planes of the state: without the unknown plane
// the runtime stored 0 for X and Z (IEEE 1800-2023 6.3.1, 10.4.2).
// CHECK-LABEL: llvm.func @writer.__talos_coro_ramp(
// CHECK: llvm.mlir.addressof @__talos_aot_nba_dirty_summary_v1
// CHECK: %[[VALUE:.*]] = llvm.mlir.addressof @__talos_state_value : !llvm.ptr
// CHECK-NEXT: %[[UNKNOWN:.*]] = llvm.mlir.addressof @__talos_state_unknown : !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_static_nba_claim(%{{[^,]*}}, %{{[^,]*}}, %[[VALUE]], %[[UNKNOWN]],
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 2 : i32
} {
  simulation.design @claim {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "claim.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "claim.writer"
    simulation.storage.decl 0 in 0 : !simulation.logic<4> design
    simulation.storage.decl 1 in 0 : !simulation.logic<4> design

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %source = simulation.context.storage %ctx[0] :
          !simulation.ref<!simulation.logic<4>>
      %target = simulation.context.storage %ctx[1] :
          !simulation.ref<!simulation.logic<4>>
      %writer = simulation.spawn @writer(%ctx, %source, %target) :
          !simulation.context, !simulation.ref<!simulation.logic<4>>,
          !simulation.ref<!simulation.logic<4>> -> !simulation.process
      simulation.return
    }

    simulation.func @writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %source: !simulation.ref<!simulation.logic<4>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 0 : i64},
        %target: !simulation.ref<!simulation.logic<4>>
            {simulation.capture_kind = 3 : i32,
             simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^resume
          <{site = #schedule.continuation<id = 1>,
           timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^resume:
      %value = simulation.ref.load %source :
          !simulation.ref<!simulation.logic<4>> -> !simulation.logic<4>
      simulation.nba.enqueue %value to %target :
          (!simulation.logic<4>, !simulation.ref<!simulation.logic<4>>) -> ()
      simulation.return
    }
  }
}
