// RUN: talos-opt %s --encode-talos-sim-to-bytecode | FileCheck %s

// The initial evaluation compares every reported sampled signal with its
// Preponed value, including the rest of an array when a branch reads just
// one element. A live read and a history site require no snapshot (21.2.3).
!pa = !simulation.packed_array<129 : 0 x !simulation.logic<1>>
!ua = !simulation.unpacked_array<0 : 2 x i32>
!ps = !simulation.packed_struct<[#simulation.field<name = "a", type = i8, ordinal = 0, packedOffset = 0>]>
!us = !simulation.unpacked_struct<[#simulation.field<name = "a", type = !simulation.logic<72>, ordinal = 0, packedOffset = 0>]>
!pu = !simulation.packed_union<fields = [#simulation.field<name = "a", type = i16, ordinal = 0, packedOffset = 0>], isTagged = false>
!uu = !simulation.unpacked_union<fields = [#simulation.field<name = "b", type = i32, ordinal = 0, packedOffset = 0>], isTagged = false>
!wire = !simulation.logic<8>
module attributes {llvm.data_layout = "e-p:64:64-i64:64-i32:32-i8:8", llvm.target_triple = "x86_64-unknown-linux-gnu"} {
  simulation.design @reported {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !pa design
    simulation.storage.decl 1 in 0 : !ua design
    simulation.storage.decl 2 in 0 : !ps design
    simulation.storage.decl 3 in 0 : !us design
    simulation.storage.decl 4 in 0 : !pu design
    simulation.storage.decl 5 in 0 : !uu design
    simulation.storage.decl 6 in 0 : i64 design
    simulation.net.decl 0 in 0 : !wire design
    simulation.code_unit.decl 1 in 0 function hierarchy "watch"
    simulation.func @watch(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %a = simulation.context.storage %ctx[0] : !simulation.ref<!pa>
      %b = simulation.context.storage %ctx[1] : !simulation.ref<!ua>
      %c = simulation.context.storage %ctx[2] : !simulation.ref<!ps>
      %d = simulation.context.storage %ctx[3] : !simulation.ref<!us>
      %e = simulation.context.storage %ctx[4] : !simulation.ref<!pu>
      %f = simulation.context.storage %ctx[5] : !simulation.ref<!uu>
      %g = simulation.context.storage %ctx[6] : !simulation.ref<i64>
      %n = simulation.context.net %ctx[0] : !simulation.net<!wire>
      %site = arith.constant 42 : i64
      %elt = simulation.ref.subelement %b[[0]] : !simulation.ref<!ua> -> !simulation.ref<i32>
      %v = simulation.assert.sampled_read %ctx from %elt : (!simulation.context, !simulation.ref<i32>) -> i32
      simulation.monitor.read sampled %a : !simulation.ref<!pa>
      simulation.monitor.read sampled %b : !simulation.ref<!ua>
      simulation.monitor.read sampled %c : !simulation.ref<!ps>
      simulation.monitor.read sampled %d : !simulation.ref<!us>
      simulation.monitor.read sampled %e : !simulation.ref<!pu>
      simulation.monitor.read sampled %f : !simulation.ref<!uu>
      simulation.monitor.read sampled %n : !simulation.net<!wire>
      simulation.monitor.read sampled %site : i64
      simulation.monitor.read signal %g : !simulation.ref<i64>
      simulation.return %v : i32
    }
  }
}
// CHECK: runtime.sampled_ranges = array<i64: 0, 130, 136, 176, 320, 16, 352, 32, 448, 8>
