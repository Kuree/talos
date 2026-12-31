// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines -o %t.mlir
// RUN: FileCheck %s < %t.mlir
// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines --mlir-disable-threading -o %t.serial
// RUN: diff %t.mlir %t.serial
// RUN: talos-translate --mlir-to-llvmir %t.mlir | opt -passes=verify -disable-output

// IEEE 1800-2023 7.3.1, 9.4.2: a table process watches constant-offset slices
// of captured variables and nets with both raw and converted change edges.
module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @offset_tables {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false> design
    simulation.storage.decl 1 in 0 : i16 design
    simulation.net.decl 0 in 0 : !simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false> design
    simulation.storage.decl 2 in 0 : i16 design
    simulation.code_unit.decl 9000021 in 0 always hierarchy "test.table_var_offset"
    simulation.code_unit.decl 9000022 in 0 always hierarchy "test.table_net_offset"

    simulation.func @table_var_offset(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %u: !simulation.ref<!simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false>>
            {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %y: !simulation.ref<i16>
            {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 9000021 : i64}> {
      %low = simulation.ref.extract %u from 0 : !simulation.ref<!simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false>> -> !simulation.ref<!simulation.logic<1>>
      %high = simulation.ref.extract %u from 1 : !simulation.ref<!simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false>> -> !simulation.ref<!simulation.logic<15>>
      cf.br ^wait
    ^wait:
      simulation.suspend.any %low, %high edges [0, 4] to ^body
          <{site = #schedule.continuation<id = 3>}> {schedule.procedural_event_wait} :
          !simulation.ref<!simulation.logic<1>>, !simulation.ref<!simulation.logic<15>>
    ^body:
      %v = simulation.ref.load %high : !simulation.ref<!simulation.logic<15>> -> !simulation.logic<15>
      %b = simulation.logic.to_bits %v : !simulation.logic<15> -> i15
      %ext = arith.extui %b : i15 to i16
      simulation.ref.store %ext to %y : i16, !simulation.ref<i16>
      cf.br ^wait
    }

    simulation.func @table_net_offset(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %w: !simulation.net<!simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false>>
            {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %y: !simulation.ref<i16>
            {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 9000022 : i64}> {
      %low = simulation.net.extract %w from 0 : !simulation.net<!simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false>> -> !simulation.net<!simulation.logic<1>>
      %high = simulation.net.extract %w from 1 : !simulation.net<!simulation.packed_union<fields = [#simulation.field<name = "b", type = !simulation.packed_array<15 : 0 x i1>, ordinal = 0, packedOffset = 0>, #simulation.field<name = "raw", type = !simulation.packed_array<15 : 0 x !simulation.logic<1>>, ordinal = 1, packedOffset = 0>], isTagged = false>> -> !simulation.net<!simulation.logic<15>>
      cf.br ^wait
    ^wait:
      simulation.suspend.any %low, %high edges [0, 4] to ^body
          <{site = #schedule.continuation<id = 5>}> {schedule.procedural_event_wait} :
          !simulation.net<!simulation.logic<1>>, !simulation.net<!simulation.logic<15>>
    ^body:
      %v = simulation.net.read %high : !simulation.net<!simulation.logic<15>> -> !simulation.logic<15>
      %b = simulation.logic.to_bits %v : !simulation.logic<15> -> i15
      %ext = arith.extui %b : i15 to i16
      simulation.ref.store %ext to %y : i16, !simulation.ref<i16>
      cf.br ^wait
    }
  }
}

// CHECK-DAG: llvm.mlir.global internal constant @table_var_offset.__talos_table.watches_0() {{.*}} : !llvm.array<2 x struct<(i32, i32, i32, i32)>>
// CHECK-DAG: llvm.mlir.global internal constant @table_var_offset.__talos_table.plan()
// CHECK-DAG: llvm.mlir.global internal constant @table_net_offset.__talos_table.watches_0() {{.*}} : !llvm.array<2 x struct<(i32, i32, i32, i32)>>
// CHECK-DAG: llvm.mlir.global internal constant @table_net_offset.__talos_table.plan()
// CHECK-DAG: llvm.func @table_var_offset.__talos_table_body({{.*}}) -> i32
// CHECK-DAG: llvm.func @table_net_offset.__talos_table_body({{.*}}) -> i32
// CHECK-NOT: llvm.intr.coro
// CHECK-NOT: llvm.func @table_var_offset.__talos_native_execute
// CHECK-NOT: llvm.func @table_net_offset.__talos_native_execute
