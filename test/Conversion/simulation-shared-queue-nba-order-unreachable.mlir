// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// An unqueued NBA in an unreachable block cannot execute and must not fail the
// ordered NBA queue check (IEEE 1800-2023 4.6(b), 10.4.2).
// CHECK-LABEL: llvm.func @dead_bypass(
// CHECK-LABEL: llvm.func @whole.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve_records(

!c = !simulation.context
!bit = !simulation.logic<1>
!r1 = !simulation.ref<!bit>
!idx = !simulation.logic<8>
!ri = !simulation.ref<!idx>
!p4 = !simulation.logic<4>
!rp4 = !simulation.ref<!p4>
!s70 = !simulation.logic<70>
!rs70 = !simulation.ref<!s70>
!w96 = !simulation.logic<96>
!rw96 = !simulation.ref<!w96>
!w200 = !simulation.logic<200>
!rw200 = !simulation.ref<!w200>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  llvm.func @talos_rt_v1_static_nba_claim(!llvm.ptr, i32, !llvm.ptr, !llvm.ptr, i64, i64, i64, i64, i64) -> i32
  llvm.func @dead_bypass(%ctx: !llvm.ptr) {
    %f = llvm.mlir.constant(false) : i1
    llvm.cond_br %f, ^dead, ^exit
  ^dead:
    %r = llvm.mlir.constant(1 : i32) : i32
    %b = llvm.mlir.constant(4 : i64) : i64
    %s = llvm.call @talos_rt_v1_static_nba_claim(%ctx, %r, %ctx, %ctx, %b, %b, %b, %b, %b) : (!llvm.ptr, i32, !llvm.ptr, !llvm.ptr, i64, i64, i64, i64, i64) -> i32
    llvm.br ^exit
  ^exit:
    llvm.return
  }
  simulation.design @dead_verifier_bypass {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !idx design
    simulation.storage.decl 3 in 0 : !w200 design
    simulation.storage.decl 4 in 0 : !w96 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "c"
    simulation.code_unit.decl 3 in 0 always hierarchy "p"
    simulation.code_unit.decl 4 in 0 always hierarchy "w"
    simulation.code_unit.decl 6 in 0 initial hierarchy "s"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %clk = simulation.context.storage %c[0] : !r1
      %kick = simulation.context.storage %c[1] : !r1
      %i = simulation.context.storage %c[2] : !ri
      %o = simulation.context.storage %c[3] : !rw200
      %d = simulation.context.storage %c[4] : !rw96
      %a = simulation.spawn @clock(%c, %clk) : !c, !r1 -> !simulation.process
      %b = simulation.spawn @partial(%c, %clk, %kick, %i, %o, %d) : !c, !r1, !r1, !ri, !rw200, !rw96 -> !simulation.process
      %w = simulation.spawn @whole(%c, %kick, %d) : !c, !r1, !rw96 -> !simulation.process
      %e = simulation.spawn @stop(%c, %clk) : !c, !r1 -> !simulation.process
      simulation.return
    }
    simulation.func @stop(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 6 : i64, entry_kind = 1 : i32}> {
      simulation.suspend.edge negedge %clk to ^s <{site = #schedule.continuation<id = 5>}> : !r1
    ^s:
      %k = arith.constant 1 : i32
      simulation.finish %c, %k
      simulation.return
    }
    simulation.func @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^t:
      %o = simulation.ref.load %clk : !r1 -> !bit
      %n = simulation.logic.unary bit_not %o : (!bit) -> !bit
      simulation.ref.store %n to %clk : !bit, !r1
      cf.br ^w
    }
    simulation.func @partial(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %kick: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %i: !ri {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !rw200 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %d: !rw96 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{code_unit_id = 3 : i64, entry_kind = 3 : i32}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^b <{site = #schedule.continuation<id = 2>}> : !r1
    ^b:
      %p = simulation.logic.constant 10 : i4, 0 : i4 : !p4
      %t = simulation.ref.extract %d from 2 : !rw96 -> !rp4
      simulation.nba.enqueue %p to %t : (!p4, !rp4) -> ()
      %s3 = simulation.logic.constant 3 : i70, 0 : i70 : !s70
      %st = simulation.ref.load %i : !ri -> !idx
      %sel = simulation.ref.dyn_extract %o from %st : (!rw200, !idx) -> !rs70
      simulation.nba.enqueue %s3 to %sel : (!s70, !rs70) -> ()
      %ko = simulation.ref.load %kick : !r1 -> !bit
      %kn = simulation.logic.unary bit_not %ko : (!bit) -> !bit
      simulation.ref.store %kn to %kick : !bit, !r1
      cf.br ^w
    }
    simulation.func @whole(%c: !c {simulation.capture_kind = 0 : i32}, %kick: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %d: !rw96 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{code_unit_id = 4 : i64, entry_kind = 3 : i32}> {
      cf.br ^w
    ^w:
      simulation.suspend.change %kick to ^b <{site = #schedule.continuation<id = 3>}> : !r1
    ^b:
      %z = simulation.logic.constant 0 : i96, 0 : i96 : !w96
      simulation.nba.enqueue %z to %d : (!w96, !rw96) -> ()
      cf.br ^w
    }
  }
}

// -----

// A bounded-loop guard proved always true makes the dynamic packed-slice NBA
// branch unreachable; packed lowering drops it instead of failing ordered-queue
// checks (IEEE 1800-2023 4.6(b), 10.4.2, 11.5.1).
// CHECK-LABEL: llvm.func @writer.__talos_eval_body_0.__talos_two_state_0(
// CHECK-NOT: talos_rt_v1_scheduler_packed_slice_nba
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve_records(
// CHECK-NOT: talos_rt_v1_scheduler_packed_slice_nba

!c = !simulation.context
!bit = !simulation.logic<1>
!r1 = !simulation.ref<!bit>
!rb = !simulation.ref<i1>
!vec = !simulation.packed_array<127 : 0 x i1>
!rv = !simulation.ref<!vec>
!one = !simulation.packed_array<0 : 0 x i1>
!ro = !simulation.ref<!one>
!part = !simulation.packed_array<7 : 0 x i1>
!rp = !simulation.ref<!part>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.optimization_level = 0 : i32, schedule.native_scheduler = 3 : i32} {
  simulation.design @folded_dead_slice {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !vec design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 always hierarchy "c"
    simulation.code_unit.decl 3 in 0 always hierarchy "w"
    simulation.code_unit.decl 4 in 0 initial hierarchy "s"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %clk = simulation.context.storage %c[0] : !r1
      %data = simulation.context.storage %c[1] : !rv
      %en = simulation.context.storage %c[2] : !rb
      %a = simulation.spawn @clock(%c, %clk) : !c, !r1 -> !simulation.process
      %b = simulation.spawn @writer(%c, %clk, %data, %en) : !c, !r1, !rv, !rb -> !simulation.process
      %s = simulation.spawn @stop(%c, %clk) : !c, !r1 -> !simulation.process
      simulation.return
    }
    simulation.func @stop(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 4 : i64, entry_kind = 1 : i32}> {
      simulation.suspend.edge negedge %clk to ^d <{site = #schedule.continuation<id = 3>}> : !r1
    ^d:
      %z = arith.constant 0 : i32
      simulation.finish %c, %z
      simulation.return
    }
    simulation.func @clock(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{code_unit_id = 2 : i64, entry_kind = 3 : i32}> {
      cf.br ^w
    ^w:
      %d = simulation.time.constant 5
      simulation.suspend.delay %d to ^t <{site = #schedule.continuation<id = 1>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^t:
      %o = simulation.ref.load %clk : !r1 -> !bit
      %n = simulation.logic.unary bit_not %o : (!bit) -> !bit
      simulation.ref.store %n to %clk : !bit, !r1
      cf.br ^w
    }
    simulation.func @writer(%c: !c {simulation.capture_kind = 0 : i32}, %clk: !r1 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %data: !rv {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %en: !rb {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 3 : i64, entry_kind = 3 : i32}> {
      cf.br ^w
    ^w:
      simulation.suspend.edge posedge %clk to ^b <{site = #schedule.continuation<id = 2>}> : !r1
    ^b:
      %fl = simulation.ref.load %en : !rb -> i1
      %c0 = arith.constant 0 : i32
      cf.cond_br %fl, ^loop(%c0 : i32), ^live
    ^loop(%i: i32):
      %c63 = arith.constant 63 : i32
      %lt = arith.cmpi slt, %i, %c63 : i32
      cf.cond_br %lt, ^chk, ^w {schedule.bounded_loop_header}
    ^chk:
      %ge = arith.cmpi sge, %i, %c0 : i32
      cf.cond_br %ge, ^step, ^dead
    ^dead:
      %f = arith.constant false
      %v1 = simulation.packed.unflatten %f : (i1) -> !one
      %idx = arith.extsi %i : i32 to i66
      %sl = simulation.ref.dyn_extract %data from %idx : (!rv, i66) -> !ro
      simulation.nba.enqueue %v1 to %sl : (!one, !ro) -> ()
      cf.br ^step
    ^step:
      %c1 = arith.constant 1 : i32
      %next = arith.addi %i, %c1 : i32
      cf.br ^loop(%next : i32) {schedule.bounded_loop_latch}
    ^live:
      %z = arith.constant 0 : i128
      %wh = simulation.packed.unflatten %z : (i128) -> !vec
      simulation.nba.enqueue %wh to %data : (!vec, !rv) -> ()
      %k = arith.constant 15 : i8
      %lo = simulation.packed.unflatten %k : (i8) -> !part
      %sub = simulation.ref.extract %data from 0 : !rv -> !rp
      simulation.nba.enqueue %lo to %sub : (!part, !rp) -> ()
      cf.br ^w
    }
  }
}
