// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir
// RUN: FileCheck %s < %t.mlir

// An always_comb procedural store has no simulation.continuous_store (IEEE
// 1800-2023 10.6.2), yet still writes clean direct state planes before its
// transition check rather than taking a change-first branch around the store.

// CHECK-LABEL: llvm.func @comb.__talos_eval_body_0(
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK: llvm.mlir.addressof @__talos_state_unknown
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.store %{{[0-9]+}}, %{{[0-9]+}} {alignment = 1 : i64} : i8, !llvm.ptr
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.store %{{[0-9]+}}, %{{[0-9]+}} {alignment = 1 : i64} : i8, !llvm.ptr
// CHECK: llvm.icmp "eq"
// CHECK-NEXT: llvm.cond_br

// CHECK-LABEL: llvm.func @driver.__talos_eval_body_0.__talos_two_state_0(
// CHECK-NOT: llvm.store
// CHECK: llvm.icmp "eq"
// CHECK-NEXT: llvm.cond_br
// CHECK: llvm.store %{{[0-9]+}}, %{{[0-9]+}} {alignment = 1 : i64} : i8, !llvm.ptr

// CHECK-LABEL: llvm.func @comb.__talos_eval_body_0.__talos_two_state_0(
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.cond_br
// CHECK: llvm.store %{{[0-9]+}}, %{{[0-9]+}} {alignment = 1 : i64} : i8, !llvm.ptr
// CHECK-NOT: @__talos_state_unknown
// CHECK: llvm.icmp "eq"
// CHECK-NEXT: llvm.cond_br

!clk = !simulation.ref<i1>
!byte = !simulation.ref<!simulation.logic<8>>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.closed_executable} {
  simulation.design @comb_unconditional_store {
    simulation.scope.decl 0 hierarchy "t"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "t.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "t.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "t.driver"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "t.comb"
    simulation.code_unit.decl 5 in 0 always hierarchy "t.reader"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : !simulation.logic<8> design
    simulation.storage.decl 2 in 0 : !simulation.logic<8> design
    simulation.storage.decl 3 in 0 : !simulation.logic<8> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clk
      %s = simulation.context.storage %ctx[1] : !byte
      %d = simulation.context.storage %ctx[2] : !byte
      %n = simulation.context.storage %ctx[3] : !byte
      %false = arith.constant false
      simulation.ref.store %false to %clk : i1, !clk
      %c = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !clk -> !simulation.process
      %w = simulation.spawn @driver(%ctx, %clk, %s) : !simulation.context, !clk, !byte -> !simulation.process
      %k = simulation.spawn @comb(%ctx, %s, %d) : !simulation.context, !byte, !byte -> !simulation.process
      %r = simulation.spawn @reader(%ctx, %d, %n) : !simulation.context, !byte, !byte -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !clk -> i1
      %true = arith.constant true
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clk : i1, !clk
      cf.br ^wait
    }
    simulation.func @driver(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %s: !byte {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> {schedule.procedural_event_wait, schedule.repeating_always_wait} : !clk
    ^body:
      %x = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      simulation.ref.store %x to %s {schedule.eval.nba_equivalent_store} : !simulation.logic<8>, !byte
      cf.br ^wait
    }
    simulation.func @comb(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %s: !byte {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %d: !byte {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^body:
      %v = simulation.ref.load %s : !byte -> !simulation.logic<8>
      simulation.ref.store %v to %d : !simulation.logic<8>, !byte
      simulation.suspend.change %s to ^body <{site = #schedule.continuation<id = 3>}> : !byte
    }
    simulation.func @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %d: !byte {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %n: !byte {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %d to ^body <{site = #schedule.continuation<id = 4>}> : !byte
    ^body:
      %v = simulation.ref.load %d : !byte -> !simulation.logic<8>
      simulation.ref.store %v to %n : !simulation.logic<8>, !byte
      cf.br ^wait
    }
  }
}
