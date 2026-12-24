// RUN: talos-opt %s --verify-diagnostics --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)'

// The ordered queue takes every update of %data. An update that some body
// stages in the accumulator of that root would lose its place in the
// execution order (IEEE 1800-2023 4.6(b), 10.4.2), so it stops the
// compilation instead of giving a wrong value.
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
  llvm.func @bypass(%context: !llvm.ptr) {
    %root = llvm.mlir.constant(1 : i32) : i32
    %bits = llvm.mlir.constant(4 : i64) : i64
    // expected-error @below {{internal error: this nonblocking assignment bypasses the ordered queue of NBA root 1}}
    %status = llvm.call @talos_rt_v1_static_nba_claim(%context, %root, %context, %context, %bits, %bits, %bits, %bits, %bits) : (!llvm.ptr, i32, !llvm.ptr, !llvm.ptr, i64, i64, i64, i64, i64) -> i32
    llvm.return
  }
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
