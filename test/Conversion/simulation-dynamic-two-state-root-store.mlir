// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension),talos-sim-build-compute-graph,talos-sim-verify-compute-graph,talos-sim-materialize-graph-regions,talos-sim-materialize-compute-fusion,talos-sim-specialize-static-state-nba,talos-sim-plan-static-superstep),convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 6.3.1, 11.5.1: dynamic packed stores into purely 2-state
// roots (<64, 64..128, >128 bits; packed array, unpacked array, struct, union)
// never touch @__talos_state_unknown, while 4-state roots (mixed 4-state
// aggregate or >128-bit 4-state) still update @__talos_state_unknown.

// CHECK-LABEL: llvm.func @write_2s(
// CHECK-NOT: llvm.mlir.addressof @__talos_state_unknown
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

!c = !simulation.context
!r1 = !simulation.ref<i1>
!l1 = !simulation.logic<1>
!rl1 = !simulation.ref<!l1>
!p2 = !simulation.packed_array<1 : 0 x i1>
!p4 = !simulation.packed_array<3 : 0 x i1>
!p8 = !simulation.packed_array<7 : 0 x i1>
!p80 = !simulation.packed_array<79 : 0 x i1>
!p192 = !simulation.packed_array<191 : 0 x i1>
!pl192 = !simulation.packed_array<191 : 0 x !l1>
!ps2s = !simulation.packed_struct<[#simulation.field<name = "a", type = !p8, ordinal = 0, packedOffset = 0>]>
!pu2s = !simulation.packed_union<fields = [#simulation.field<name = "a", type = !p8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "b", type = !p8, ordinal = 1, packedOffset = 0>], isTagged = false>
!ua2s = !simulation.unpacked_array<0 : 1 x !p8>
!mixed = !simulation.packed_struct<[#simulation.field<name = "f", type = !l1, ordinal = 0, packedOffset = 4>, #simulation.field<name = "b", type = !p4, ordinal = 1, packedOffset = 0>]>

module attributes {llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128", llvm.target_triple = "x86_64-unknown-linux-gnu", schedule.native_scheduler = 3 : i32} {
  simulation.design @dynamic_two_state_root_store {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !p2 design
    simulation.storage.decl 1 in 0 : !p80 design
    simulation.storage.decl 2 in 0 : !p192 design
    simulation.storage.decl 3 in 0 : !ps2s design
    simulation.storage.decl 4 in 0 : !pu2s design
    simulation.storage.decl 5 in 0 : !ua2s design
    simulation.storage.decl 6 in 0 : !mixed design
    simulation.storage.decl 7 in 0 : !pl192 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 function hierarchy "w2s"
    simulation.code_unit.decl 3 in 0 function hierarchy "wm"
    simulation.code_unit.decl 4 in 0 function hierarchy "ww"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 0 : i32}> {
      %lvl = arith.constant 0 : i64
      %sc = simulation.bytes.constant ""
      simulation.dump.vars %c, %lvl, %sc : (!c, i64, !simulation.bytes) -> ()
      %idx = arith.constant 0 : i65
      %bit = arith.constant 1 : i1
      %lbit = simulation.logic.constant 1 : i1, 0 : i1 : !l1
      simulation.call @write_2s(%c, %idx, %bit) : (!c, i65, i1) -> ()
      simulation.call @write_mixed_4s(%c, %idx, %bit) : (!c, i65, i1) -> ()
      simulation.call @write_wide_4s(%c, %idx, %lbit) : (!c, i65, !l1) -> ()
      simulation.return
    }
    simulation.func @write_2s(%c: !c {simulation.capture_kind = 0 : i32}, %idx: i65 {simulation.capture_kind = 2 : i32}, %bit: i1 {simulation.capture_kind = 2 : i32}) <{code_unit_id = 2 : i64, entry_kind = 8 : i32}> {
      %s0 = simulation.context.storage %c[0] : !simulation.ref<!p2>
      %e0 = simulation.ref.array_element %s0[%idx] : (!simulation.ref<!p2>, i65) -> !r1
      simulation.ref.store %bit to %e0 : i1, !r1
      %s1 = simulation.context.storage %c[1] : !simulation.ref<!p80>
      %e1 = simulation.ref.array_element %s1[%idx] : (!simulation.ref<!p80>, i65) -> !r1
      simulation.ref.store %bit to %e1 : i1, !r1
      %s2 = simulation.context.storage %c[2] : !simulation.ref<!p192>
      %e2 = simulation.ref.array_element %s2[%idx] : (!simulation.ref<!p192>, i65) -> !r1
      simulation.ref.store %bit to %e2 : i1, !r1
      %s3 = simulation.context.storage %c[3] : !simulation.ref<!ps2s>
      %b3 = simulation.ref.subelement %s3[[0]] : !simulation.ref<!ps2s> -> !simulation.ref<!p8>
      %e3 = simulation.ref.array_element %b3[%idx] : (!simulation.ref<!p8>, i65) -> !r1
      simulation.ref.store %bit to %e3 : i1, !r1
      %s4 = simulation.context.storage %c[4] : !simulation.ref<!pu2s>
      %b4 = simulation.ref.subelement %s4[[0]] : !simulation.ref<!pu2s> -> !simulation.ref<!p8>
      %e4 = simulation.ref.array_element %b4[%idx] : (!simulation.ref<!p8>, i65) -> !r1
      simulation.ref.store %bit to %e4 : i1, !r1
      %s5 = simulation.context.storage %c[5] : !simulation.ref<!ua2s>
      %b5 = simulation.ref.subelement %s5[[0]] : !simulation.ref<!ua2s> -> !simulation.ref<!p8>
      %e5 = simulation.ref.array_element %b5[%idx] : (!simulation.ref<!p8>, i65) -> !r1
      simulation.ref.store %bit to %e5 : i1, !r1
      simulation.return
    }
    simulation.func @write_mixed_4s(%c: !c {simulation.capture_kind = 0 : i32}, %idx: i65 {simulation.capture_kind = 2 : i32}, %bit: i1 {simulation.capture_kind = 2 : i32}) <{code_unit_id = 3 : i64, entry_kind = 8 : i32}> {
      %s = simulation.context.storage %c[6] : !simulation.ref<!mixed>
      %b = simulation.ref.subelement %s[[1]] : !simulation.ref<!mixed> -> !simulation.ref<!p4>
      %e = simulation.ref.array_element %b[%idx] : (!simulation.ref<!p4>, i65) -> !r1
      simulation.ref.store %bit to %e : i1, !r1
      simulation.return
    }
    simulation.func @write_wide_4s(%c: !c {simulation.capture_kind = 0 : i32}, %idx: i65 {simulation.capture_kind = 2 : i32}, %lbit: !l1 {simulation.capture_kind = 2 : i32}) <{code_unit_id = 4 : i64, entry_kind = 8 : i32}> {
      %s = simulation.context.storage %c[7] : !simulation.ref<!pl192>
      %e = simulation.ref.array_element %s[%idx] : (!simulation.ref<!pl192>, i65) -> !rl1
      simulation.ref.store %lbit to %e : !l1, !rl1
      simulation.return
    }
  }
}
