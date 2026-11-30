// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s
//
// Nine roots span a full group and a partial final group. Skipping the first
// group must still visit the ninth root; per-root selection remains intact.
// CHECK-LABEL: llvm.func internal @__talos_aot_static_nba_commit_two_state_fast_v1
// CHECK: llvm.mlir.constant(255 : i64)
// CHECK: llvm.and
// CHECK: llvm.icmp "eq"
// CHECK: llvm.cond_br {{.*}}, ^[[TAIL:bb[0-9]+]], ^[[FIRST:bb[0-9]+]]
// CHECK: ^[[FIRST]]:
// CHECK: llvm.lshr
// CHECK: llvm.cond_br
// CHECK: ^[[TAIL]]:
// CHECK: llvm.mlir.constant(256 : i64)
// CHECK: llvm.and
// CHECK: llvm.cond_br

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @groups {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "groups.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "groups.writer"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<8> design
    simulation.storage.decl 2 in 0 : !simulation.logic<8> design
    simulation.storage.decl 3 in 0 : !simulation.logic<8> design
    simulation.storage.decl 4 in 0 : !simulation.logic<8> design
    simulation.storage.decl 5 in 0 : !simulation.logic<8> design
    simulation.storage.decl 6 in 0 : !simulation.logic<8> design
    simulation.storage.decl 7 in 0 : !simulation.logic<8> design
    simulation.storage.decl 8 in 0 : !simulation.logic<8> design
    simulation.storage.decl 9 in 0 : !simulation.logic<8> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %p = simulation.spawn @writer(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }
    simulation.func @writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^write <{site = #schedule.continuation<id = 1>}> : !simulation.ref<!simulation.logic<1>>
    ^write:
      %value = simulation.logic.constant 42 : i8, 0 : i8 : !simulation.logic<8>
      %r1 = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r1 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r2 = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r2 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r3 = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r3 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r4 = simulation.context.storage %ctx[4] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r4 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r5 = simulation.context.storage %ctx[5] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r5 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r6 = simulation.context.storage %ctx[6] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r6 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r7 = simulation.context.storage %ctx[7] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r7 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r8 = simulation.context.storage %ctx[8] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r8 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      %r9 = simulation.context.storage %ctx[9] : !simulation.ref<!simulation.logic<8>>
      simulation.nba.enqueue %value to %r9 : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      cf.br ^wait
    }
  }
}
