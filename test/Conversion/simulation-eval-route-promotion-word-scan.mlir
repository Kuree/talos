// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// Runtime behavior is checked in
// ../Runtime/simulation-eval-route-promotion-word-scan.test.

// The lane's route covers reset (bit 8), q, r (bits 16-31) and the 520-bit
// table (bits 32-551): too large for a direct scan, so the compact scanner
// checks it with the masked-word scanner kernel and group proofs use. Its one
// route sets the lane's selector.
// CHECK-LABEL: llvm.mlir.global internal constant @__talos_eval_route_promotion_selectors_v1()
// CHECK-NEXT: llvm.mlir.zero : !llvm.array<1 x ptr>
// CHECK-NEXT: %[[SEL:.+]] = llvm.mlir.addressof @__talos_eval_selected_variant_v1_0
// CHECK-NEXT: llvm.insertvalue %[[SEL]], %{{.*}}[0]
// The encoding is exact: bits 9-15 between reset and q, and the bits after the
// table in its last word, are in no mask (IEEE 1800-2023 6.3.1).
// CHECK-DAG: llvm.mlir.global internal constant @__talos_eval_route_promotion_ranges_v1(dense<[-9223372036854775808, -65280, 1, 8, -9223372036854775800, 1099511627775]> : tensor<6xi64>)
// CHECK-DAG: llvm.mlir.global internal constant @__talos_eval_route_promotion_owners_v1(dense<[0, 3]> : tensor<2xi64>)
// CHECK-DAG: llvm.mlir.global internal @__talos_eval_route_promotion_hints_v1(dense<0> : tensor<2xi64>)

// Each pending route stores the check's answer in its selector. The scan
// itself reads no state.
// CHECK-LABEL: llvm.func @__talos_eval_route_promotion_scan_v1()
// CHECK-NOT: @__talos_state_unknown
// CHECK: llvm.call @__talos_eval_route_promotion_check_v1(%{{.*}}) : (i64) -> i1
// CHECK-NEXT: llvm.zext
// CHECK-NEXT: llvm.store
// CHECK-NOT: @__talos_state_unknown
// CHECK: llvm.return

// The check rereads its negative hint, one masked word, before any full
// scan. A route has no latch: its result lives only in the selector.
// CHECK-LABEL: llvm.func @__talos_eval_route_promotion_check_v1(%arg0: i64) -> i1
// CHECK-NOT: latched
// CHECK: llvm.mlir.addressof @__talos_eval_route_promotion_hints_v1
// CHECK: %[[WORD:.+]] = llvm.load
// CHECK-NEXT: %[[MASK:.+]] = llvm.load
// CHECK: %[[BYTE:.+]] = llvm.shl %[[WORD]]
// CHECK-NEXT: %[[PLANE:.+]] = llvm.mlir.addressof @__talos_state_unknown
// CHECK-NEXT: %[[ADDR:.+]] = llvm.getelementptr %[[PLANE]][%[[BYTE]]]
// CHECK-NEXT: %[[BITS:.+]] = llvm.load %[[ADDR]] {alignment = 8 : i64} : !llvm.ptr -> i64
// CHECK-NEXT: llvm.and %[[BITS]], %[[MASK]]
// CHECK-NOT: latched
// CHECK: llvm.func

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32,
  native.closed_executable
} {
  simulation.design @reset_promotion {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "reset.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "reset.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "reset.lane"
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.storage.decl 2 in 0 : !simulation.logic<8> design
    simulation.storage.decl 3 in 0 : !simulation.logic<8> design
    simulation.storage.decl 4 in 0 : !simulation.logic<520> design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.logic<1>>
      %clock = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      %lane = simulation.spawn @lane(%ctx, %clk) : !simulation.context, !simulation.ref<!simulation.logic<1>> -> !simulation.process
      simulation.return
    }
    simulation.func @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %next = simulation.logic.unary bit_not %old : (!simulation.logic<1>) -> !simulation.logic<1>
      simulation.ref.store %next to %clk : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      cf.br ^wait
    }
    simulation.func @lane(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clk: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !simulation.ref<!simulation.logic<1>>
    ^body:
      %reset = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<1>>
      %q = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.logic<8>>
      %r = simulation.context.storage %ctx[3] : !simulation.ref<!simulation.logic<8>>
      %mem = simulation.context.storage %ctx[4] : !simulation.ref<!simulation.logic<520>>
      %asserted = simulation.ref.load %reset : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %take_reset = simulation.logic.is_true %asserted : !simulation.logic<1>
      %table = simulation.ref.load %mem : !simulation.ref<!simulation.logic<520>> -> !simulation.logic<520>
      %hold = simulation.logic.is_true %table : !simulation.logic<520>
      cf.cond_br %take_reset, ^reset, ^check
    ^check:
      cf.cond_br %hold, ^reset, ^step
    ^reset:
      %zero = simulation.logic.constant 0 : i8, 0 : i8 : !simulation.logic<8>
      cf.br ^publish(%zero, %zero : !simulation.logic<8>, !simulation.logic<8>)
    ^step:
      %old_q = simulation.ref.load %q : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      %old_r = simulation.ref.load %r : !simulation.ref<!simulation.logic<8>> -> !simulation.logic<8>
      %one = simulation.logic.constant 1 : i8, 0 : i8 : !simulation.logic<8>
      %next_q = simulation.logic.binary add %old_q, %one : !simulation.logic<8>
      %next_r = simulation.logic.binary add %old_r, %one : !simulation.logic<8>
      cf.br ^publish(%next_q, %next_r : !simulation.logic<8>, !simulation.logic<8>)
    ^publish(%q_value: !simulation.logic<8>, %r_value: !simulation.logic<8>):
      simulation.nba.enqueue %q_value to %q : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      simulation.nba.enqueue %r_value to %r : (!simulation.logic<8>, !simulation.ref<!simulation.logic<8>>) -> ()
      cf.br ^wait
    }
  }
}

