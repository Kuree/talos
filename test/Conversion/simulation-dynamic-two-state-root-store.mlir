// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 6.3.1, 11.5.1: a dynamic packed store to a purely two-state
// storage root (<64, 64..128, >128 bits; packed array, unpacked array, struct,
// union) never touches @__talos_state_unknown, while a store into a four-state
// root (including a two-state member of a four-state packed aggregate, or >128
// bits four-state) still updates @__talos_state_unknown.

// CHECK-LABEL: llvm.func @write_narrow_2s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_mid_2s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_wide_2s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_struct_2s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_union_2s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_unpacked_2s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_mixed_4s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

// CHECK-LABEL: llvm.func @write_wide_4s(
// CHECK: llvm.mlir.addressof @__talos_state_value
// CHECK: llvm.mlir.addressof @__talos_state_unknown
// CHECK: llvm.return

!ps2s = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !simulation.packed_array<7 : 0 x i1>, ordinal = 0, packedOffset = 0>]>
!pu2s = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = !simulation.packed_array<7 : 0 x i1>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !simulation.packed_array<7 : 0 x i1>, ordinal = 1, packedOffset = 0>
], isTagged = false>
!ua2s = !simulation.unpacked_array<0 : 1 x !simulation.packed_array<7 : 0 x i1>>
!mixed = !simulation.packed_struct<[
  #simulation.field<name = "flags", type = !simulation.logic<1>, ordinal = 0, packedOffset = 4>,
  #simulation.field<name = "bits", type = !simulation.packed_array<3 : 0 x i1>, ordinal = 1, packedOffset = 0>]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu",
  schedule.native_scheduler = 3 : i32
} {
  simulation.design @dynamic_two_state_root_store {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_array<1 : 0 x i1> design
    simulation.storage.decl 1 in 0 : !simulation.packed_array<79 : 0 x i1> design
    simulation.storage.decl 2 in 0 : !simulation.packed_array<191 : 0 x i1> design
    simulation.storage.decl 3 in 0 : !ps2s design
    simulation.storage.decl 4 in 0 : !pu2s design
    simulation.storage.decl 5 in 0 : !ua2s design
    simulation.storage.decl 6 in 0 : !mixed design
    simulation.storage.decl 7 in 0 : !simulation.packed_array<191 : 0 x !simulation.logic<1>> design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 function hierarchy "write_narrow_2s"
    simulation.code_unit.decl 3 in 0 function hierarchy "write_mid_2s"
    simulation.code_unit.decl 4 in 0 function hierarchy "write_wide_2s"
    simulation.code_unit.decl 5 in 0 function hierarchy "write_struct_2s"
    simulation.code_unit.decl 6 in 0 function hierarchy "write_union_2s"
    simulation.code_unit.decl 7 in 0 function hierarchy "write_unpacked_2s"
    simulation.code_unit.decl 8 in 0 function hierarchy "write_mixed_4s"
    simulation.code_unit.decl 9 in 0 function hierarchy "write_wide_4s"

    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %levels = arith.constant 0 : i64
      %scope = simulation.bytes.constant ""
      simulation.dump.vars %ctx, %levels, %scope :
          (!simulation.context, i64, !simulation.bytes) -> ()
      %idx = arith.constant 0 : i65
      %bit = arith.constant 1 : i1
      %lbit = simulation.logic.constant 1 : i1, 0 : i1 : !simulation.logic<1>
      simulation.call @write_narrow_2s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_mid_2s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_wide_2s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_struct_2s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_union_2s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_unpacked_2s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_mixed_4s(%ctx, %idx, %bit) : (!simulation.context, i65, i1) -> ()
      simulation.call @write_wide_4s(%ctx, %idx, %lbit) : (!simulation.context, i65, !simulation.logic<1>) -> ()
      simulation.return
    }
    simulation.func @write_narrow_2s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %root = simulation.context.storage %ctx[0] : !simulation.ref<!simulation.packed_array<1 : 0 x i1>>
      %elem = simulation.ref.array_element %root[%idx] : (!simulation.ref<!simulation.packed_array<1 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_mid_2s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %root = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.packed_array<79 : 0 x i1>>
      %elem = simulation.ref.array_element %root[%idx] : (!simulation.ref<!simulation.packed_array<79 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_wide_2s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %root = simulation.context.storage %ctx[2] : !simulation.ref<!simulation.packed_array<191 : 0 x i1>>
      %elem = simulation.ref.array_element %root[%idx] : (!simulation.ref<!simulation.packed_array<191 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_struct_2s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %root = simulation.context.storage %ctx[3] : !simulation.ref<!ps2s>
      %bits = simulation.ref.subelement %root[[0]] : !simulation.ref<!ps2s> -> !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
      %elem = simulation.ref.array_element %bits[%idx] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_union_2s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %root = simulation.context.storage %ctx[4] : !simulation.ref<!pu2s>
      %bits = simulation.ref.subelement %root[[0]] : !simulation.ref<!pu2s> -> !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
      %elem = simulation.ref.array_element %bits[%idx] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_unpacked_2s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %root = simulation.context.storage %ctx[5] : !simulation.ref<!ua2s>
      %slot = simulation.ref.subelement %root[[0]] : !simulation.ref<!ua2s> -> !simulation.ref<!simulation.packed_array<7 : 0 x i1>>
      %elem = simulation.ref.array_element %slot[%idx] : (!simulation.ref<!simulation.packed_array<7 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_mixed_4s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %bit: i1 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %root = simulation.context.storage %ctx[6] : !simulation.ref<!mixed>
      %bits = simulation.ref.subelement %root[[1]] : !simulation.ref<!mixed> -> !simulation.ref<!simulation.packed_array<3 : 0 x i1>>
      %elem = simulation.ref.array_element %bits[%idx] : (!simulation.ref<!simulation.packed_array<3 : 0 x i1>>, i65) -> !simulation.ref<i1>
      simulation.ref.store %bit to %elem : i1, !simulation.ref<i1>
      simulation.return
    }
    simulation.func @write_wide_4s(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %idx: i65 {simulation.capture_kind = 2 : i32},
        %lbit: !simulation.logic<1> {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 9 : i64}> {
      %root = simulation.context.storage %ctx[7] : !simulation.ref<!simulation.packed_array<191 : 0 x !simulation.logic<1>>>
      %elem = simulation.ref.array_element %root[%idx] : (!simulation.ref<!simulation.packed_array<191 : 0 x !simulation.logic<1>>>, i65) -> !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %lbit to %elem : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return
    }
  }
}
