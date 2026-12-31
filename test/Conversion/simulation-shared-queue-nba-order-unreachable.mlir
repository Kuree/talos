// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// An unqueued nonblocking assignment in an unreachable block cannot execute
// and must not trigger the ordered NBA queue check (IEEE 1800-2023 4.6(b),
// 10.4.2).
// CHECK-LABEL: llvm.func @dead_bypass(
// CHECK-LABEL: llvm.func @whole.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve_records(

!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!index = !simulation.logic<8>
!iref = !simulation.ref<!index>
!part = !simulation.logic<4>
!pref = !simulation.ref<!part>
!slice = !simulation.logic<70>
!sref = !simulation.ref<!slice>
!wide = !simulation.logic<96>
!wref = !simulation.ref<!wide>
!other = !simulation.logic<200>
!oref = !simulation.ref<!other>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  llvm.func @talos_rt_v1_static_nba_claim(!llvm.ptr, i32, !llvm.ptr, !llvm.ptr, i64, i64, i64, i64, i64) -> i32
  llvm.func @dead_bypass(%context: !llvm.ptr) {
    %false = llvm.mlir.constant(false) : i1
    llvm.cond_br %false, ^dead, ^exit
  ^dead:
    %root = llvm.mlir.constant(1 : i32) : i32
    %bits = llvm.mlir.constant(4 : i64) : i64
    %status = llvm.call @talos_rt_v1_static_nba_claim(%context, %root, %context, %context, %bits, %bits, %bits, %bits, %bits) : (!llvm.ptr, i32, !llvm.ptr, !llvm.ptr, i64, i64, i64, i64, i64) -> i32
    llvm.br ^exit
  ^exit:
    llvm.return
  }
  simulation.design @dead_verifier_bypass {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !index design
    simulation.storage.decl 3 in 0 : !other design
    simulation.storage.decl 4 in 0 : !wide design
    simulation.storage.decl 5 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "dead_verifier_bypass.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "dead_verifier_bypass.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "dead_verifier_bypass.partial"
    simulation.code_unit.decl 4 in 0 always hierarchy "dead_verifier_bypass.whole"
    simulation.code_unit.decl 6 in 0 initial hierarchy "dead_verifier_bypass.stop"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %kick = simulation.context.storage %ctx[1] : !ref
      %index = simulation.context.storage %ctx[2] : !iref
      %other = simulation.context.storage %ctx[3] : !oref
      %data = simulation.context.storage %ctx[4] : !wref
      %seen = simulation.context.storage %ctx[5] : !ref
      %a = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %b = simulation.spawn @partial(%ctx, %clk, %kick, %index, %other, %data) : !simulation.context, !ref, !ref, !iref, !oref, !wref -> !simulation.process
      %c = simulation.spawn @whole(%ctx, %kick, %data) : !simulation.context, !ref, !wref -> !simulation.process
      %e = simulation.spawn @stop(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 6 : i64}> {
      simulation.suspend.edge negedge %clk to ^stop <{site = #schedule.continuation<id = 5>}> : !ref
    ^stop:
      %code = arith.constant 1 : i32
      simulation.finish %ctx, %code
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clk : !bit, !ref
      cf.br ^wait
    }
    simulation.func @partial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %kick: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %index: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %other: !oref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %data: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^write <{site = #schedule.continuation<id = 2>}> : !ref
    ^write:
      %part = simulation.logic.constant 10 : i4, 0 : i4 : !part
      %target = simulation.ref.extract %data from 2 : !wref -> !pref
      simulation.nba.enqueue %part to %target : (!part, !pref) -> ()
      %three = simulation.logic.constant 3 : i70, 0 : i70 : !slice
      %start = simulation.ref.load %index : !iref -> !index
      %selected = simulation.ref.dyn_extract %other from %start : (!oref, !index) -> !sref
      simulation.nba.enqueue %three to %selected : (!slice, !sref) -> ()
      %old = simulation.ref.load %kick : !ref -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %kick : !bit, !ref
      cf.br ^wait
    }
    simulation.func @whole(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %kick: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %data: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %kick to ^write <{site = #schedule.continuation<id = 3>}> : !ref
    ^write:
      %zeros = simulation.logic.constant 0 : i96, 0 : i96 : !wide
      simulation.nba.enqueue %zeros to %data : (!wide, !wref) -> ()
      cf.br ^wait
    }
  }
}

// -----

// A bounded-loop guard that FoldNativeScalarValuesPass proves always true
// leaves the skipped branch with a dynamic packed-slice NBA unreachable before
// packed lowering. Packed lowering drops the dead NBA instead of lowering it
// to talos_rt_v1_scheduler_packed_slice_nba and failing ordered-queue checks
// (IEEE 1800-2023 4.6(b), 10.4.2, 11.5.1).
// CHECK-LABEL: llvm.func @writer.__talos_eval_body_0.__talos_two_state_0(
// CHECK-NOT: talos_rt_v1_scheduler_packed_slice_nba
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve_records(
// CHECK-NOT: talos_rt_v1_scheduler_packed_slice_nba

!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!vec = !simulation.packed_array<127 : 0 x i1>
!vref = !simulation.ref<!vec>
!one = !simulation.packed_array<0 : 0 x i1>
!oref = !simulation.ref<!one>
!part = !simulation.packed_array<7 : 0 x i1>
!pref = !simulation.ref<!part>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.optimization_level = 0 : i32, schedule.native_scheduler = 3 : i32} {
  simulation.design @folded_dead_slice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !vec design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "folded_dead_slice.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "folded_dead_slice.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "folded_dead_slice.writer"
    simulation.code_unit.decl 4 in 0 initial hierarchy "folded_dead_slice.stop"
    simulation.code_unit.decl 5 in 0 initial hierarchy "folded_dead_slice.ticker"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %data = simulation.context.storage %ctx[1] : !vref
      %en = simulation.context.storage %ctx[2] : !simulation.ref<i1>
      %cnt = simulation.context.storage %ctx[3] : !simulation.ref<i32>
      %a = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %b = simulation.spawn @writer(%ctx, %clk, %data, %en) : !simulation.context, !ref, !vref, !simulation.ref<i1> -> !simulation.process
      %c = simulation.spawn @stop(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %d = simulation.spawn @ticker(%ctx, %cnt) : !simulation.context, !simulation.ref<i32> -> !simulation.process
      simulation.return
    }
    simulation.func @ticker(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %cnt: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      cf.br ^loop
    ^loop:
      %v = simulation.ref.load %cnt : !simulation.ref<i32> -> i32
      %c1 = arith.constant 1 : i32
      %next = arith.addi %v, %c1 : i32
      simulation.ref.store %next to %cnt : i32, !simulation.ref<i32>
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^loop <{site = #schedule.continuation<id = 4>, timing = #schedule.timing_site<id = 2, kind = calendar>}>
    }
    simulation.func @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 4 : i64}> {
      simulation.suspend.edge negedge %clk to ^done <{site = #schedule.continuation<id = 3>}> : !ref
    ^done:
      %code = arith.constant 0 : i32
      simulation.finish %ctx, %code
      simulation.return
    }
    simulation.func @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %clk : !bit, !ref
      cf.br ^wait
    }
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %data: !vref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %en: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> : !ref
    ^body:
      %flag = simulation.ref.load %en : !simulation.ref<i1> -> i1
      %c0 = arith.constant 0 : i32
      cf.cond_br %flag, ^loop(%c0 : i32), ^live
    ^loop(%i: i32):
      %c63 = arith.constant 63 : i32
      %lt = arith.cmpi slt, %i, %c63 : i32
      cf.cond_br %lt, ^check, ^wait {schedule.bounded_loop_header}
    ^check:
      %c0_0 = arith.constant 0 : i32
      %ge = arith.cmpi sge, %i, %c0_0 : i32
      cf.cond_br %ge, ^step, ^dead
    ^dead:
      %false = arith.constant false
      %val1 = simulation.packed.unflatten %false : (i1) -> !one
      %idx = arith.extsi %i : i32 to i66
      %slice = simulation.ref.dyn_extract %data from %idx : (!vref, i66) -> !oref
      simulation.nba.enqueue %val1 to %slice : (!one, !oref) -> ()
      cf.br ^step
    ^step:
      %c1 = arith.constant 1 : i32
      %next = arith.addi %i, %c1 : i32
      cf.br ^loop(%next : i32) {schedule.bounded_loop_latch}
    ^live:
      %c0_i128 = arith.constant 0 : i128
      %whole = simulation.packed.unflatten %c0_i128 : (i128) -> !vec
      simulation.nba.enqueue %whole to %data : (!vec, !vref) -> ()
      %c15_i8 = arith.constant 15 : i8
      %low = simulation.packed.unflatten %c15_i8 : (i8) -> !part
      %sub = simulation.ref.extract %data from 0 : !vref -> !pref
      simulation.nba.enqueue %low to %sub : (!part, !pref) -> ()
      cf.br ^wait
    }
  }
}
