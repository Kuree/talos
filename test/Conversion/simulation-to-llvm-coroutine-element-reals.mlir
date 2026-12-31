// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// The executable tells the runtime where the elements of a struct type hold
// reals before any process runs, so a NaN assigned again with a whole element
// is a change. A write of a part of an element says whether that part is a NaN
// (IEEE 1800-2023 6.12, 9.4.2, 11.4.5).

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "r", type = f64, ordinal = 1, packedOffset = 0>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @element_reals {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "top.create"

    simulation.func @root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %process = simulation.spawn @create(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @create(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{code_unit_id = 2 : i64, entry_kind = 1 : i32}> {
      %array = simulation.assoc.create <{
        alignment = 1 : i64,
        bit_width = 128 : i64,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<aggregate>,
        key_kind = #simulation.assoc_key_kind<signed>,
        key_width = 32 : i64,
        trace_kinds = array<i32>,
        trace_offsets = array<i64>,
        type_id = 7 : i64,
        value_size = 16 : i64
      }> : () -> !simulation.assoc_array<i32, !record, true, false>
      %key = arith.constant 3 : i32
      %value = simulation.aggregate.default : !record
      %nan = arith.constant true
      simulation.assoc.write %array, %key, %value, %nan :
        (!simulation.assoc_array<i32, !record, true, false>, i32, !record, i1) -> ()
      simulation.assoc.write %array, %key, %value :
        (!simulation.assoc_array<i32, !record, true, false>, i32, !record) -> ()
      simulation.return
    }
  }
}

// The real is at bit 64: one span of 64 bits.
// CHECK: #native.element_reals<typeId = 7, spans = [64, 0, 1, 64, 0]>
// CHECK-LABEL: llvm.func @create(
// CHECK: %[[PART_FLAGS:.+]] = llvm.or {{.*}}, {{.*}} : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[PART_FLAGS]])
// CHECK: %[[WHOLE_FLAGS:.+]] = llvm.mlir.constant(8 : i32) : i32
// CHECK-NEXT: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[WHOLE_FLAGS]])
// CHECK-LABEL: llvm.func @main(
// CHECK: llvm.call @talos_rt_v1_element_type_define_reals(
// CHECK: llvm.call @talos_rt_v1_scheduler_run
