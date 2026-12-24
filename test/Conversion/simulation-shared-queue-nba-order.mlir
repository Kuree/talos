// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --implicit-check-not='call @talos_rt_v1_static_nba_claim' --implicit-check-not='call @talos_rt_v1_static_nba_stage_wide' --implicit-check-not='call @talos_rt_v1_scheduler_nba('
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s --check-prefix=SITES

// Process @partial stages four bits of %data and then toggles %kick, whose
// waiter @whole stages all of %data in the same time step. The clipped slice
// of %other keeps @partial at the runtime, while @whole runs as a generated
// body that appends to the ordered queue. The barrier drains that queue
// before it commits anything else, so @partial must reach the queue too, by
// its static site: from its accumulator or from the runtime's generic queue
// the four bits would overwrite the later whole value (IEEE 1800-2023 4.6(b),
// 10.4.2).
// CHECK-LABEL: llvm.func @partial.__talos_table_body(
// CHECK: llvm.call @talos_rt_v1_scheduler_static_nba(
// CHECK: llvm.call @talos_rt_v1_scheduler_packed_slice_nba(
// CHECK-LABEL: llvm.func @partial.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_scheduler_static_nba(
// CHECK: llvm.call @talos_rt_v1_scheduler_packed_slice_nba(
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
  simulation.design @unobserved {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !index design
    simulation.storage.decl 3 in 0 : !other design
    simulation.storage.decl 4 in 0 : !wide design
    simulation.storage.decl 5 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "unobserved.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "unobserved.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "unobserved.partial"
    simulation.code_unit.decl 4 in 0 always hierarchy "unobserved.whole"
    simulation.code_unit.decl 6 in 0 initial hierarchy "unobserved.stop"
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

// A process observes every change of %data here (9.4.2), so its updates may
// not merge in an accumulator. They keep their static sites all the same.
// A process that runs as bytecode stages by site, so where no ordered queue
// takes the update, the site table has to forbid the merge (class 2); the
// slice of the unobserved %other may merge (class 1).
// SITES: constant @__talos_aot_nba_sites_v1({{\[\[}}0, 1 : i32, 1 : i32], [1, 0 : i32, 1 : i32], [2, 1 : i32, 1 : i32]])
// SITES: constant @__talos_aot_nba_sites_v1({{\[\[}}0, 1 : i32, 2 : i32], [1, 0 : i32, 1 : i32], [2, 1 : i32, 2 : i32]])
// CHECK-LABEL: llvm.func @partial.__talos_table_body(
// CHECK: llvm.call @talos_rt_v1_scheduler_static_nba(
// CHECK: llvm.call @talos_rt_v1_scheduler_packed_slice_nba(
// CHECK-LABEL: llvm.func @partial.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_scheduler_static_nba(
// CHECK: llvm.call @talos_rt_v1_scheduler_packed_slice_nba(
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
  simulation.design @observed {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !bit design
    simulation.storage.decl 2 in 0 : !index design
    simulation.storage.decl 3 in 0 : !other design
    simulation.storage.decl 4 in 0 : !wide design
    simulation.storage.decl 5 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "observed.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "observed.clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "observed.partial"
    simulation.code_unit.decl 4 in 0 always hierarchy "observed.whole"
    simulation.code_unit.decl 6 in 0 initial hierarchy "observed.stop"
    simulation.code_unit.decl 5 in 0 always hierarchy "observed.observer"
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
      %d = simulation.spawn @observer(%ctx, %data, %seen) : !simulation.context, !wref, !ref -> !simulation.process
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
    simulation.func @observer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %data: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %data to ^changed <{site = #schedule.continuation<id = 4>}> : !wref
    ^changed:
      %old = simulation.ref.load %seen : !ref -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %seen : !bit, !ref
      cf.br ^wait
    }
  }
}
