// RUN: talos-opt %s --canonicalize | FileCheck %s

// IEEE 1800-2023 6.11.2, 7.3.1: a two-state member of an untagged union shares
// the storage of its four-state members. A load converts their X and Z bits to
// zeros, and a store or a nonblocking update clears them, so each access goes
// through a view that reaches the unknown bits.

!bits = !simulation.logic<64>
!pair = !simulation.unpacked_struct<[#simulation.field<name = "p", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "q", type = i32, ordinal = 1, packedOffset = 0>]>
!words = !simulation.unpacked_array<0 : 1 x i32>
!mixed = !simulation.unpacked_union<fields = [#simulation.field<name = "l", type = !bits, ordinal = 0, packedOffset = 0>, #simulation.field<name = "i", type = !words, ordinal = 1, packedOffset = 0>, #simulation.field<name = "s", type = !pair, ordinal = 2, packedOffset = 0>, #simulation.field<name = "r", type = f64, ordinal = 3, packedOffset = 0>], isTagged = false>
!known = !simulation.unpacked_union<fields = [#simulation.field<name = "l", type = i64, ordinal = 0, packedOffset = 0>, #simulation.field<name = "i", type = !words, ordinal = 1, packedOffset = 0>], isTagged = false>
!record = !simulation.unpacked_struct<[#simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "u", type = !mixed, ordinal = 1, packedOffset = 0>]>

// CHECK-LABEL: func.func @element
// CHECK-SAME: (%[[R:.*]]: !simulation.ref<!simulation.unpacked_union{{.*}}, %[[I:[a-z0-9]+]]: i33, %[[V:[a-z0-9]+]]: i32)
func.func @element(%r: !simulation.ref<!mixed>, %i: i33, %v: i32) -> i32 {
  // CHECK: %[[WORDS:.*]] = simulation.ref.subelement %[[R]]{{\[}}[1]]
  // CHECK: %[[WORD:.*]] = simulation.ref.array_element %[[WORDS]]{{\[}}%[[I]]]
  %words = simulation.ref.subelement %r[[1]] : !simulation.ref<!mixed> -> !simulation.ref<!words>
  %word = simulation.ref.array_element %words[%i] : (!simulation.ref<!words>, i33) -> !simulation.ref<i32>
  // CHECK: %[[VIEW:.*]] = simulation.ref.extract %[[WORD]] from 0 : !simulation.ref<i32> -> !simulation.ref<!simulation.logic<32>>
  // CHECK: %[[BITS:.*]] = simulation.ref.load %[[VIEW]] : !simulation.ref<!simulation.logic<32>>
  // CHECK: %[[OLD:.*]] = simulation.logic.to_bits %[[BITS]]
  %old = simulation.ref.load %word : !simulation.ref<i32> -> i32
  // CHECK: %[[KNOWN:.*]] = simulation.logic.from_bits %[[V]]
  // CHECK: simulation.ref.store %[[KNOWN]] to %{{.*}} : !simulation.logic<32>, !simulation.ref<!simulation.logic<32>>
  simulation.ref.store %v to %word : i32, !simulation.ref<i32>
  // CHECK: return %[[OLD]]
  return %old : i32
}

// CHECK-LABEL: func.func @nonblocking
func.func @nonblocking(%r: !simulation.ref<!record>, %v: i32) {
  %word = simulation.ref.subelement %r[[1, 1, 1]] : !simulation.ref<!record> -> !simulation.ref<i32>
  // CHECK: %[[VIEW:.*]] = simulation.ref.extract %{{.*}} from 0 : !simulation.ref<i32> -> !simulation.ref<!simulation.logic<32>>
  // CHECK: simulation.nba.enqueue %{{.*}} to %[[VIEW]] : (!simulation.logic<32>, !simulation.ref<!simulation.logic<32>>) -> ()
  simulation.nba.enqueue %v to %word : (i32, !simulation.ref<i32>) -> ()
  return
}

// A whole unpacked member and a real use a union of the same size.
// CHECK-LABEL: func.func @whole
func.func @whole(%r: !simulation.ref<!mixed>, %v: !pair) -> f64 {
  %pair = simulation.ref.subelement %r[[2]] : !simulation.ref<!mixed> -> !simulation.ref<!pair>
  // CHECK: %[[PAIR:.*]] = simulation.ref.extract %{{.*}} from 0 : !simulation.ref<!simulation.unpacked_struct{{.*}} -> !simulation.ref<!simulation.unpacked_union<fields = [#simulation.field<name = "bits", type = !simulation.logic<64>
  // CHECK: %[[NEW:.*]] = simulation.union.construct %{{.*}} as 1
  // CHECK: simulation.ref.store %[[NEW]] to %[[PAIR]]
  simulation.ref.store %v to %pair : !pair, !simulation.ref<!pair>
  %real = simulation.ref.subelement %r[[3]] : !simulation.ref<!mixed> -> !simulation.ref<f64>
  // CHECK: %[[LOADED:.*]] = simulation.ref.load %{{.*}} : !simulation.ref<!simulation.unpacked_union
  // CHECK: %[[REAL:.*]] = simulation.union.extract %[[LOADED]][1]
  // CHECK: return %[[REAL]]
  %value = simulation.ref.load %real : !simulation.ref<f64> -> f64
  return %value : f64
}

// Storage without four-state members keeps its two-state accesses.
// CHECK-LABEL: func.func @two_state
// CHECK-NOT: simulation.ref.extract
// CHECK: simulation.ref.load %{{.*}} : !simulation.ref<i32> -> i32
// CHECK-NOT: simulation.ref.extract
// CHECK: simulation.ref.store %{{.*}} : i32, !simulation.ref<i32>
func.func @two_state(%r: !simulation.ref<!known>, %k: !simulation.ref<!record>, %v: i32) -> i32 {
  %word = simulation.ref.subelement %r[[1, 0]] : !simulation.ref<!known> -> !simulation.ref<i32>
  %old = simulation.ref.load %word : !simulation.ref<i32> -> i32
  %count = simulation.ref.subelement %k[[0]] : !simulation.ref<!record> -> !simulation.ref<i32>
  simulation.ref.store %v to %count : i32, !simulation.ref<i32>
  return %old : i32
}

// An argument that names a member through a modport port says so (25.5.4). One
// that names a member of a union without four-state members keeps its accesses.
module {
  simulation.design @port {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !mixed design hierarchy "top.u"
    simulation.storage.decl 1 in 0 : !known design hierarchy "top.k"
    simulation.code_unit.decl 1 in 0 initial hierarchy "top.write"
    // CHECK-LABEL: simulation.func @write
    // CHECK-SAME: %[[P:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-SAME: %[[K:[a-z0-9]+]]: !simulation.ref<i32>
    simulation.func @write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %p: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64, simulation.descriptor_root_type = !mixed, simulation.descriptor_low = 0 : i64, simulation.descriptor_indices = array<i64: 1, 0>, simulation.descriptor_aggregate_type = i32},
        %k: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64, simulation.descriptor_root_type = !known, simulation.descriptor_low = 0 : i64, simulation.descriptor_indices = array<i64: 1, 0>, simulation.descriptor_aggregate_type = i32})
        <{code_unit_id = 1 : i64, entry_kind = 1 : i32}> {
      // CHECK: %[[VIEW:.*]] = simulation.ref.extract %[[P]] from 0 : !simulation.ref<i32> -> !simulation.ref<!simulation.logic<32>>
      // CHECK: simulation.ref.store %{{.*}} to %[[VIEW]]
      // CHECK: simulation.ref.store %{{.*}} to %[[K]] : i32
      %one = arith.constant 1 : i32
      simulation.ref.store %one to %p : i32, !simulation.ref<i32>
      simulation.ref.store %one to %k : i32, !simulation.ref<i32>
      simulation.return
    }
  }
}
