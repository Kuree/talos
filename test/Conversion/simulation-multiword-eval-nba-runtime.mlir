// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-replicate,simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' -o %t.llvm.mlir
// RUN: FileCheck %s --check-prefix=PLAN < %t.llvm.mlir
// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-replicate,simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=full},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=full},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=FULL

// test-talos-replicate expands the writer marked test.replicate into the
// 65 single-bit writers (writer0 ... writer64) that span two ready words.

// LRM 4.5 / 4.6: generated Active work must drain across ALL owner words before
// NBA publication. Independent writers exercise the clock prefix, promotion,
// and a second activation after emptiness. The exact owners coexist with a
// complete clock-group owner; they must not invalidate its NBA proof.
// PLAN: llvm.mlir.global internal @__talos_aot_model_ingress_v1()
// PLAN-SAME: !llvm.array<3 x i64>
// PLAN: llvm.mlir.global internal @__talos_eval_promotion_pending_mask_v1()
// PLAN-SAME: !llvm.array<2 x i64>
// PLAN-LABEL: llvm.func @__talos_aot_schedule_run_v1(
// PLAN: llvm.call @talos_rt_v1_scheduler_prepare_periodic_aot
// Two leaves and one dirty word; the word sweep reaches the second word.
// PLAN-LABEL: llvm.func @__talos_eval_dispatch_v1(
// PLAN: llvm.switch
// PLAN-NEXT: 0: ^
// PLAN-NEXT: 1: ^
// PLAN: llvm.call @__talos_eval_dispatch_v1.word_1(
// PLAN-LABEL: llvm.func @__talos_eval_dispatch_v1.word_1(
// PLAN: llvm.mlir.addressof @__talos_aot_model_ingress_v1
// PLAN-NEXT: llvm.getelementptr %{{.*}}[8]

// Full VPI sweeps every owner too, so the coordinator's owner switch and its
// quiet and mixed forms are unreachable and erased. Each word keeps a quiet
// form and a mixed form, chosen by the word's mixed bit; only the mixed form
// tests an owner's revoked bit (owner 64 is bit 0 of word 1).
// FULL: llvm.mlir.global internal @__talos_eval_revoked_owners_v1()
// FULL-SAME: !llvm.array<2 x i64>
// FULL: llvm.mlir.global internal @__talos_eval_mixed_units_v1()
// FULL-LABEL: llvm.func @__talos_eval_dispatch_v1(
// FULL: llvm.mlir.addressof @__talos_eval_mixed_units_v1
// FULL: llvm.call @__talos_eval_dispatch_v1.word_0(
// FULL: llvm.call @__talos_eval_dispatch_v1.word_0.mixed(
// FULL: llvm.mlir.addressof @__talos_eval_mixed_units_v1
// FULL: llvm.call @__talos_eval_dispatch_v1.word_1(
// FULL: llvm.call @__talos_eval_dispatch_v1.word_1.mixed(
// FULL-LABEL: llvm.func @__talos_eval_dispatch_v1.word_1(
// FULL-NOT: __talos_eval_revoked_owners_v1
// FULL-LABEL: llvm.func @__talos_eval_dispatch_v1.word_1.mixed(
// FULL: %[[REVOKED:.*]] = llvm.mlir.addressof @__talos_eval_revoked_owners_v1
// FULL-NEXT: llvm.getelementptr %[[REVOKED]][8]
// FULL: llvm.call @talos_rt_v1_scheduler_execute_aot_actor

!bit = !simulation.logic<1>
!clockref = !simulation.ref<!bit>
!data = !simulation.logic<65>
!dataref = !simulation.ref<!data>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @multiword {
    simulation.scope.decl 0 hierarchy "multiword"
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !data design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "multiword.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "multiword.clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "multiword.check"
    simulation.code_unit.decl 4 in 0 always hierarchy "multiword.writer#" {test.replicate = 65 : i64, test.replicate_stride = {id = 1 : i64}}

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !clockref
      %data = simulation.context.storage %ctx[1] : !dataref
      %zero = simulation.logic.constant false, false : !bit
      %zeros = simulation.logic.constant 0 : i65, 0 : i65 : !data
      simulation.ref.store %zero to %clk : !bit, !clockref
      simulation.ref.store %zeros to %data : !data, !dataref
      %clock = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !clockref -> !simulation.process
      %writer = simulation.spawn @"writer#"(%ctx, %clk, %data) {test.replicate = 65 : i64} : !simulation.context, !clockref, !dataref -> !simulation.process
      %check = simulation.spawn @check(%ctx, %data) : !simulation.context, !dataref -> !simulation.process
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clockref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 2
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !clockref -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clk : !bit, !clockref
      cf.br ^wait
    }
    simulation.func @"writer#"(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !clockref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %data: !dataref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> attributes {test.replicate = 65 : i64, test.replicate_stride = {code_unit_id = 1 : i64}} {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^update : !clockref
    ^update:
      %clock_value = simulation.ref.load %clk : !clockref -> !bit
      %target = simulation.ref.extract %data from 0 {test.replicate_stride = {low_bit = 1 : i64}} : !dataref -> !clockref
      // Give each owner a real input in addition to the shared clock. A
      // write-only NBA destination is not an input (LRM 4.9.4, 10.4.2).
      %old = simulation.ref.load %target : !clockref -> !bit
      %value = simulation.logic.binary xor %clock_value, %old : !bit
      simulation.nba.enqueue %value to %target : (!bit, !clockref) -> ()
      cf.br ^wait
    }
    simulation.func @check(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %data: !dataref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %format = simulation.bytes.constant "%017h"
      %stdout = arith.constant 1 : i32
      %one = simulation.time.constant 1
      %two = simulation.time.constant 2
      simulation.suspend.delay %one to ^before <{site = #schedule.continuation<id = 67>, timing = #schedule.timing_site<id = 1, kind = calendar>}>
    ^before:
      %before = simulation.ref.load %data : !dataref -> !data
      simulation.display %ctx to %stdout(%format, %before) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !data
      simulation.suspend.delay %two to ^after <{site = #schedule.continuation<id = 68>, timing = #schedule.timing_site<id = 2, kind = calendar>}>
    ^after:
      %after = simulation.ref.load %data : !dataref -> !data
      simulation.display %ctx to %stdout(%format, %after) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !data
      simulation.suspend.delay %two to ^again <{site = #schedule.continuation<id = 69>, timing = #schedule.timing_site<id = 3, kind = calendar>}>
    ^again:
      %again = simulation.ref.load %data : !dataref -> !data
      simulation.display %ctx to %stdout(%format, %again) newline = true radix = <decimal> flags = [0, 0] : !simulation.bytes, !data
      %status = arith.constant 0 : i32
      simulation.finish %ctx, %status
      simulation.return
    }
  }
}
