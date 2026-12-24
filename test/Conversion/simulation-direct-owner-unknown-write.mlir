// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' -o %t.mlir 2>&1 | FileCheck %s --check-prefix=TRACE
// RUN: FileCheck %s < %t.mlir

// Clocked processes that run at the same edge share one test of the state that
// their two-state bodies read. The first one stores 77 / s with a blocking
// assignment, X when s is a known 0 (IEEE 1800-2023 11.4.3). The second reads
// it at that edge, so its pending bit is tested again after the write.
// TRACE: talos direct owner proofs: owners=2 retested=1

// CHECK-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// CHECK: %[[PENDING:.*]] = llvm.mlir.addressof @__talos_eval_promotion_pending_mask_v1
// CHECK: llvm.call @divide.__talos_eval_body_0.__talos_two_state_0(
// CHECK-NOT: call @read.
// CHECK: %[[WORD:.*]] = llvm.load %[[PENDING]]
// CHECK-NEXT: %[[READ:.*]] = llvm.mlir.constant(2 : i64)
// CHECK-NEXT: %[[BIT:.*]] = llvm.and %[[WORD]], %[[READ]]
// CHECK-NEXT: %[[ZERO:.*]] = llvm.mlir.constant(0 : i64)
// CHECK-NEXT: %[[KNOWN:.*]] = llvm.icmp "eq" %[[BIT]], %[[ZERO]]
// CHECK-NEXT: llvm.cond_br %[[KNOWN]], ^[[FAST:.*]], ^[[RETEST:[a-z0-9]+]]
// CHECK: ^[[FAST]]:
// CHECK-NEXT: llvm.call @read.__talos_eval_body_0.__talos_two_state_0(
// CHECK: ^[[RETEST]]:
// CHECK: llvm.call @__talos_eval_kernel_promotion_ready_v1(

!clk = !simulation.ref<!simulation.logic<1>>
!w = !simulation.logic<8>
!r = !simulation.ref<!w>
!ctx = !simulation.context
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32, native.debug_timing} {
  simulation.design @shared_edge {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "top.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.divide"
    simulation.code_unit.decl 4 in 0 always hierarchy "top.read"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !w design
    simulation.storage.decl 2 in 0 : !w design
    simulation.storage.decl 3 in 0 : !w design
    simulation.func @root(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clk
      %s = simulation.context.storage %ctx[1] : !r
      %t = simulation.context.storage %ctx[2] : !r
      %low = simulation.logic.constant 0 : i1, 0 : i1 : !simulation.logic<1>
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !w
      simulation.ref.store %low to %clk : !simulation.logic<1>, !clk
      simulation.ref.store %one to %s : !w, !r
      simulation.ref.store %one to %t : !w, !r
      %clock = simulation.spawn @clock(%ctx, %clk) : !ctx, !clk -> !simulation.process
      %divide = simulation.spawn @divide(%ctx, %clk) : !ctx, !clk -> !simulation.process
      %read = simulation.spawn @read(%ctx, %clk) : !ctx, !clk -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !clk -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %clk : !simulation.logic<1>, !clk
      cf.br ^wait
    }
    simulation.func @divide(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !clk
    ^body:
      %s = simulation.context.storage %ctx[1] : !r
      %t = simulation.context.storage %ctx[2] : !r
      %n = simulation.logic.constant 77 : i8, 0 : i8 : !w
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !w
      %v = simulation.ref.load %s : !r -> !w
      %q = simulation.logic.binary udiv %n, %v : !w
      %next = simulation.logic.binary sub %v, %one : !w
      simulation.ref.store %q to %t : !w, !r
      simulation.nba.enqueue %next to %s : (!w, !r) -> ()
      cf.br ^wait
    }
    simulation.func @read(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %clk: !clk {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !clk
    ^body:
      %t = simulation.context.storage %ctx[2] : !r
      %o = simulation.context.storage %ctx[3] : !r
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !w
      %v = simulation.ref.load %t : !r -> !w
      %next = simulation.logic.binary add %v, %one : !w
      simulation.nba.enqueue %next to %o : (!w, !r) -> ()
      cf.br ^wait
    }
  }
}
