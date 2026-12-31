// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion))' | FileCheck %s --check-prefix=FUSION
// RUN: talos-opt %s --split-input-file --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// Explicit procedural @(u.two_state) waits (ChangeToBits) need per-root NBA
// ordering so 0 -> X -> 0 cannot be confused with 0 -> 1 -> 0 (6.11.2, 7.3.1,
// 9.4.2), but change waits do not observe cross-root commit order. A clipped
// dynamic slice on %u keeps @writer_wide at the runtime without forcing
// @writer_narrow (which writes unrelated root %v) out of generated eval.
// FUSION-LABEL: simulation.design @explicit_per_root
// FUSION-SAME: schedule.nba.per_root_ordered = array<i64: 2, 3>
// FUSION-NOT: schedule.nba.change_watched
// CHECK-LABEL: llvm.func @writer_wide.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_scheduler_packed_slice_nba(
// CHECK-LABEL: llvm.func @writer_narrow.__talos_eval_body_0(
// CHECK: llvm.call @talos_rt_v1_eval_nba_reserve(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_static_nba(
// CHECK-NOT: llvm.call @talos_rt_v1_scheduler_nba(
// CHECK: llvm.return

!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!index = !simulation.logic<8>
!iref = !simulation.ref<!index>
!word = !simulation.logic<32>
!wref = !simulation.ref<!word>
!slice = !simulation.logic<70>
!sref = !simulation.ref<!slice>
!wide = !simulation.logic<200>
!wideref = !simulation.ref<!wide>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  simulation.design @explicit_per_root {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !index design
    simulation.storage.decl 2 in 0 : !wide design
    simulation.storage.decl 3 in 0 : !word design
    simulation.storage.decl 4 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "explicit_per_root.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "explicit_per_root.clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "explicit_per_root.writer_wide"
    simulation.code_unit.decl 4 in 0 always_ff hierarchy "explicit_per_root.writer_narrow"
    simulation.code_unit.decl 5 in 0 always hierarchy "explicit_per_root.watch_u"
    simulation.code_unit.decl 6 in 0 always hierarchy "explicit_per_root.watch_v"
    simulation.code_unit.decl 7 in 0 initial hierarchy "explicit_per_root.stop"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %idx = simulation.context.storage %ctx[1] : !iref
      %u = simulation.context.storage %ctx[2] : !wideref
      %v = simulation.context.storage %ctx[3] : !wref
      %seen = simulation.context.storage %ctx[4] : !ref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %p1 = simulation.spawn @writer_wide(%ctx, %clk, %idx, %u) : !simulation.context, !ref, !iref, !wideref -> !simulation.process
      %p2 = simulation.spawn @writer_narrow(%ctx, %clk, %v) : !simulation.context, !ref, !wref -> !simulation.process
      %p3 = simulation.spawn @watch_u(%ctx, %u, %seen) : !simulation.context, !wideref, !ref -> !simulation.process
      %p4 = simulation.spawn @watch_v(%ctx, %v, %seen) : !simulation.context, !wref, !ref -> !simulation.process
      %p5 = simulation.spawn @stop(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 1 : i32, code_unit_id = 7 : i64}> {
      simulation.suspend.edge negedge %clk to ^done <{site = #schedule.continuation<id = 6>}> : !ref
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
    simulation.func @writer_wide(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !iref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %u: !wideref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> : !ref
    ^body:
      %zero = simulation.logic.constant 0 : i200, 0 : i200 : !wide
      simulation.nba.enqueue %zero to %u : (!wide, !wideref) -> ()
      %three = simulation.logic.constant 3 : i70, 0 : i70 : !slice
      %start = simulation.ref.load %idx : !iref -> !index
      %sel = simulation.ref.dyn_extract %u from %start : (!wideref, !index) -> !sref
      simulation.nba.enqueue %three to %sel : (!slice, !sref) -> ()
      cf.br ^wait
    }
    simulation.func @writer_narrow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %v: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 5 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 3>}> : !ref
    ^body:
      %one = simulation.logic.constant 1 : i32, 0 : i32 : !word
      %two = simulation.logic.constant 2 : i32, 0 : i32 : !word
      simulation.nba.enqueue %one to %v : (!word, !wref) -> ()
      simulation.nba.enqueue %two to %v : (!word, !wref) -> ()
      cf.br ^wait
    }
    simulation.func @watch_u(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %u: !wideref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.any %u edges [4] to ^body <{site = #schedule.continuation<id = 4>}> : !wideref
    ^body:
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !bit
      simulation.ref.store %one to %seen : !bit, !ref
      cf.br ^wait
    }
    simulation.func @watch_v(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %seen: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.any %v edges [4] to ^body <{site = #schedule.continuation<id = 5>}> : !wref
    ^body:
      %one = simulation.logic.constant 1 : i1, 0 : i1 : !bit
      simulation.ref.store %one to %seen : !bit, !ref
      cf.br ^wait
    }
  }
}

// -----

// When a root's ChangeToBits watchers are only combinational or continuous
// processes (here always_comb), it remains merge-safe with transient tracking
// (site class 1) instead of per-root ordered (site class 2).
// FUSION-LABEL: simulation.design @comb_merge_safe
// FUSION-SAME: schedule.nba.change_watched = array<i64: 1>
// FUSION-SAME: schedule.nba.per_root_ordered = array<i64>
// CHECK: llvm.mlir.global internal constant @__talos_aot_nba_sites_v1({{\[\[}}0, 0 : i32, 1 : i32], [1, 0 : i32, 1 : i32]])

!bit = !simulation.logic<1>
!ref = !simulation.ref<!bit>
!word = !simulation.logic<32>
!wref = !simulation.ref<!word>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", schedule.native_scheduler = 3 : i32} {
  simulation.design @comb_merge_safe {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !bit design
    simulation.storage.decl 1 in 0 : !word design
    simulation.storage.decl 2 in 0 : !bit design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "comb_merge_safe.root"
    simulation.code_unit.decl 2 in 0 always hierarchy "comb_merge_safe.clock"
    simulation.code_unit.decl 3 in 0 always_ff hierarchy "comb_merge_safe.writer"
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "comb_merge_safe.comb_u"
    simulation.code_unit.decl 5 in 0 initial hierarchy "comb_merge_safe.stop"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %u = simulation.context.storage %ctx[1] : !wref
      %out = simulation.context.storage %ctx[2] : !ref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !ref -> !simulation.process
      %p1 = simulation.spawn @writer(%ctx, %clk, %u) : !simulation.context, !ref, !wref -> !simulation.process
      %p2 = simulation.spawn @comb_u(%ctx, %u, %out) : !simulation.context, !wref, !ref -> !simulation.process
      %p3 = simulation.spawn @stop(%ctx, %out) : !simulation.context, !ref -> !simulation.process
      simulation.return
    }
    simulation.func @stop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %out: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 1 : i32, code_unit_id = 5 : i64}> {
      simulation.suspend.edge posedge %out to ^done <{site = #schedule.continuation<id = 4>}> : !ref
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
    simulation.func @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %u: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 5 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body <{site = #schedule.continuation<id = 2>}> : !ref
    ^body:
      %one = simulation.logic.constant 1 : i32, 0 : i32 : !word
      %two = simulation.logic.constant 2 : i32, 0 : i32 : !word
      simulation.nba.enqueue %one to %u : (!word, !wref) -> ()
      simulation.nba.enqueue %two to %u : (!word, !wref) -> ()
      cf.br ^wait
    }
    simulation.func @comb_u(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %u: !wref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %out: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 4 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^wait:
      simulation.suspend.any %u edges [4] to ^body <{site = #schedule.continuation<id = 3>}> : !wref
    ^body:
      %old = simulation.ref.load %out : !ref -> !bit
      %new = simulation.logic.unary bit_not %old : (!bit) -> !bit
      simulation.ref.store %new to %out : !bit, !ref
      cf.br ^wait
    }
  }
}
