// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-process-cfg),talos-sim-build-compute-graph{vpi=off},talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' \
// RUN:   | FileCheck %s

// A nonblocking write to a packed slice of a view that crossed a delay names
// an argument of the resumed block. Converting that block's argument types
// detaches the old block, so no function owns the argument and the view has no
// known offset in its variable: the write takes the ordinary staged path
// instead of the direct one, where it crashed:
//
//   int i; t9 n;
//   initial begin #1 n.f1[i+:4] <= 4'b1011; end

// CHECK: llvm.mlir.global internal constant @__talos_aot_nba_sites_v1
// CHECK: llvm.func @__talos_aot_static_nba_commit_v1(

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "aarch64-unknown-linux-gnu"} {
  simulation.design @design {
    simulation.scope.decl 0 hierarchy "top"
    simulation.storage.decl 0 in 0 : i32 design hierarchy "top.i" <{observability = 0 : i32}>
    simulation.storage.decl 1 in 0 : !simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]> design hierarchy "top.g" <{observability = 0 : i32}>
    simulation.storage.decl 2 in 0 : !simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]> design hierarchy "top.n" <{observability = 0 : i32}>
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.initial"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, domain = 0 : i32, effect_summary = [], entry_kind = 0 : i32, home_region = 2 : i32}> {
      %i = simulation.context.storage %ctx[0] : !simulation.ref<i32>
      %g = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>>
      %n = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>>
      %p = simulation.spawn @initial(%ctx, %i, %g, %n) : !simulation.context, !simulation.ref<i32>, !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>>, !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>> -> !simulation.process
      simulation.return
    }
    simulation.func private @initial(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %i: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %g: !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %n: !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 2 : i64, domain = 0 : i32, effect_summary = [#schedule.effect<effect = read, resource = storage, target = descriptor, descriptor = 0, formal = 0, low = 0, width = 32, dynamic = false, deferred = false, trigger = none>, #schedule.effect<effect = nba, resource = storage, target = descriptor, descriptor = 2, formal = 0, low = 0, width = 40, dynamic = true, deferred = false, trigger = none>], entry_kind = 1 : i32, home_region = 2 : i32}> {
      %delay = simulation.time.constant 1
      %nf = simulation.ref.subelement %n[[1]] : !simulation.ref<!simulation.packed_struct<[#simulation.field<name = "f0", type = !simulation.packed_array<3 : 0 x !simulation.logic<1>>, ordinal = 0, packedOffset = 40>, #simulation.field<name = "f1", type = !simulation.packed_array<39 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>]>> -> !simulation.ref<!simulation.packed_array<39 : 0 x !simulation.logic<1>>>
      simulation.suspend.delay %delay to ^bb1(%nf : !simulation.ref<!simulation.packed_array<39 : 0 x !simulation.logic<1>>>) <{site = #schedule.continuation<id = 2>, timing = #schedule.timing_site<id = 0, kind = calendar>}>
    ^bb1(%view: !simulation.ref<!simulation.packed_array<39 : 0 x !simulation.logic<1>>>):
      %bits = simulation.logic.constant -5 : i4, 0 : i4 : !simulation.logic<4>
      %value = simulation.packed.unflatten %bits : (!simulation.logic<4>) -> !simulation.packed_array<3 : 0 x !simulation.logic<1>>
      %low = simulation.ref.load %i : !simulation.ref<i32> -> i32
      %low66 = arith.extsi %low : i32 to i66
      %slice = simulation.ref.dyn_extract %view from %low66 : (!simulation.ref<!simulation.packed_array<39 : 0 x !simulation.logic<1>>>, i66) -> !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>
      simulation.nba.enqueue %value to %slice <{site = #schedule.nba_site<id = 1, commit = 5, storage = fixed_slot>}> : (!simulation.packed_array<3 : 0 x !simulation.logic<1>>, !simulation.ref<!simulation.packed_array<3 : 0 x !simulation.logic<1>>>) -> ()
      simulation.return
    }
  }
}
