// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// Clear both owners when a wider deassign runs (10.6.1).
!pa = !simulation.packed_array<2 : 0 x i32>
!ps = !simulation.packed_struct<[
  #simulation.field<name = "x", type = !simulation.logic<160>, ordinal = 0, packedOffset = 0>]>
!pu = !simulation.packed_union<fields = [
  #simulation.field<name = "x", type = i8, ordinal = 0, packedOffset = 0>], isTagged = false>
!ua = !simulation.unpacked_array<-1 : -2 x !simulation.logic<8>>
!us = !simulation.unpacked_struct<[
  #simulation.field<name = "x", type = i160, ordinal = 0, packedOffset = 0>]>
!uu = !simulation.unpacked_union<fields = [
  #simulation.field<name = "x", type = !simulation.logic<96>, ordinal = 0, packedOffset = 0>], isTagged = false>
module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.clear"
    simulation.storage.decl 0 in 0 : i64 design
    simulation.storage.decl 1 in 0 : i64 design
    simulation.storage.decl 2 in 0 : i64 design
    simulation.storage.decl 3 in 0 : !pa design
    simulation.storage.decl 4 in 0 : !ps design
    simulation.storage.decl 5 in 0 : !pu design
    simulation.storage.decl 6 in 0 : !ua design
    simulation.storage.decl 7 in 0 : !us design
    simulation.storage.decl 8 in 0 : !uu design
    simulation.storage.decl 9 in 0 : i64 design
    simulation.func @clear(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 1 : i64, entry_kind = 8 : i32}> attributes {
          simulation.bindings = [
            #simulation.descriptor_binding<path = "top.a", descriptor = 3, type = !simulation.ref<!pa>>,
            #simulation.descriptor_binding<path = "top.b", descriptor = 4, type = !simulation.ref<!ps>>,
            #simulation.descriptor_binding<path = "top.c", descriptor = 5, type = !simulation.ref<!pu>>,
            #simulation.descriptor_binding<path = "top.d", descriptor = 6, type = !simulation.ref<!ua>>,
            #simulation.descriptor_binding<path = "top.e", descriptor = 7, type = !simulation.ref<!us>>,
            #simulation.descriptor_binding<path = "top.f", descriptor = 8, type = !simulation.ref<!uu>>],
          simulation.void_function} {
      talos.sv.statement.procedural_deassign <{is_release = false, node_id = 1 : i64}> {
        talos.sv.expression.named_value <{node_id = 2 : i64, referenced_path = "top.a", referenced_symbol = @a, semantic_type = !pa}> attributes {simulation.released_parts = array<i64: 0, 32, 0, 1, 1, 32, 64, 0, 2, 1>} {}
      }
      talos.sv.statement.procedural_deassign <{is_release = false, node_id = 3 : i64}> {
        talos.sv.expression.named_value <{node_id = 4 : i64, referenced_path = "top.b", referenced_symbol = @b, semantic_type = !ps}> attributes {simulation.released_parts = array<i64: 0, 80, 0, 1, 1, 80, 80, 0, 2, 1>} {}
      }
      talos.sv.statement.procedural_deassign <{is_release = false, node_id = 5 : i64}> {
        talos.sv.expression.named_value <{node_id = 6 : i64, referenced_path = "top.c", referenced_symbol = @c, semantic_type = !pu}> attributes {simulation.released_parts = array<i64: 0, 4, 0, 1, 1, 4, 4, 0, 2, 1>} {}
      }
      talos.sv.statement.procedural_deassign <{is_release = false, node_id = 7 : i64}> {
        talos.sv.expression.named_value <{node_id = 8 : i64, referenced_path = "top.d", referenced_symbol = @d, semantic_type = !ua}> attributes {simulation.released_parts = array<i64: 0, 8, 0, 1, 1, 8, 8, 0, 2, 1>} {}
      }
      talos.sv.statement.procedural_deassign <{is_release = false, node_id = 9 : i64}> {
        talos.sv.expression.named_value <{node_id = 10 : i64, referenced_path = "top.e", referenced_symbol = @e, semantic_type = !us}> attributes {simulation.released_parts = array<i64: 0, 80, 0, 1, 1, 80, 80, 0, 2, 1>} {}
      }
      talos.sv.statement.procedural_deassign <{is_release = false, node_id = 11 : i64}> {
        talos.sv.expression.named_value <{node_id = 12 : i64, referenced_path = "top.f", referenced_symbol = @f, semantic_type = !uu}> attributes {simulation.released_parts = array<i64: 0, 32, 0, 1, 1, 32, 64, 0, 2, 1>} {}
      }
      // A driver with two parts runs once if it still owns either part.
      talos.sv.statement.procedural_deassign <{is_release = true, node_id = 13 : i64}> {
        talos.sv.expression.named_value <{node_id = 14 : i64, referenced_path = "top.d", referenced_symbol = @d, semantic_type = !ua}> attributes {simulation.released_parts = array<i64: 0, 8, 9, 1, 1, 8, 8, 9, 2, 1>} {}
      }
      simulation.return
    }
  }
}
// CHECK-LABEL: simulation.func @clear
// CHECK-COUNT-2: simulation.ref.store
// CHECK: simulation.release_override {{.*}} assign true : !simulation.ref<!simulation.packed_array
// CHECK-COUNT-2: simulation.ref.store
// CHECK: simulation.release_override {{.*}} assign true : !simulation.ref<!simulation.packed_struct
// CHECK-COUNT-2: simulation.ref.store
// CHECK: simulation.release_override {{.*}} assign true : !simulation.ref<!simulation.packed_union
// CHECK-COUNT-2: simulation.ref.store
// CHECK: simulation.release_override {{.*}} assign true : !simulation.ref<!simulation.unpacked_array
// CHECK-COUNT-2: simulation.ref.store
// CHECK: simulation.release_override {{.*}} assign true : !simulation.ref<!simulation.unpacked_struct
// CHECK-COUNT-2: simulation.ref.store
// CHECK: simulation.release_override {{.*}} assign true : !simulation.ref<!simulation.unpacked_union
// CHECK: simulation.release_override {{.*}} assign false
// CHECK-COUNT-2: arith.cmpi eq
// CHECK: arith.ori
// CHECK: simulation.ref.store
// CHECK-NOT: simulation.ref.store
