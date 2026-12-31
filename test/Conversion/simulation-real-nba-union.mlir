// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-compute-fusion,talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// The scalar arm overlaps the first leaf of the array. Each array needs
// a header and two leaves. The second array duplicates the entire group.
// CHECK: llvm.mlir.global internal constant @__talos_real_spans_
// CHECK-SAME: [2, 128, 2 : i32, 0 : i16, 0 : i16], [0, 0, 1 : i32, 64 : i16, 1 : i16], [64, 0, 1 : i32, 64 : i16, 1 : i16]
// CHECK-SAME: !llvm.array<4 x struct<(i64, i64, i32, i16, i16)>>

!pair = !simulation.unpacked_struct<[
  #simulation.field<name = "x", type = f64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "y", type = f64, ordinal = 1, packedOffset = 0>
]>
!rows = !simulation.unpacked_array<0 : 1 x !pair>
!u = !simulation.unpacked_union<fields = [
  #simulation.field<name = "first", type = f64, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "a", type = !rows, ordinal = 1, packedOffset = 0>,
  #simulation.field<name = "b", type = !rows, ordinal = 2, packedOffset = 0>
], isTagged = false>
!ref = !simulation.ref<!u>
module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", native.closed_executable, schedule.native_scheduler = 3 : i32} {
  simulation.design @top {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !u design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "init"
    simulation.code_unit.decl 2 in 0 always hierarchy "watcher"
    simulation.func @init(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %r = simulation.context.storage %ctx[0] : !ref
      %w = simulation.spawn @watcher(%ctx, %r) : !simulation.context, !ref -> !simulation.process
      %value = simulation.ref.load %r : !ref -> !u
      simulation.nba.enqueue %value to %r : (!u, !ref) -> ()
      simulation.return
    }
    simulation.func private @watcher(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %r: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.change %r to ^wait : !ref
    }
  }
}
