// RUN: talos-opt %s | talos-opt | FileCheck %s

// An element that holds a container of four-state values holds its handle,
// which is two-state, so it has no unknown plane of its own.

!words = !simulation.dynamic_array<!simulation.logic<8>>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "words", type = !words, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "n", type = i32, ordinal = 1, packedOffset = 0>
]>

// CHECK-LABEL: func.func @create(
// CHECK: simulation.container.create
// CHECK-SAME: element_flags = #simulation.element_flags<none>
func.func @create(%size: i64) -> !simulation.queue<!record, 0> {
  %queue = simulation.container.create %size <{
    alignment = 1 : i64,
    bit_width = 128 : i64,
    bound = -1 : i64,
    container_kind = #simulation.container_kind<queue>,
    element_flags = #simulation.element_flags<none>,
    element_kind = #simulation.element_kind<aggregate>,
    trace_kinds = array<i32: 3>,
    trace_offsets = array<i64: 0>,
    type_id = 9 : i64,
    value_size = 16 : i64
  }> : (i64) -> !simulation.queue<!record, 0>
  return %queue : !simulation.queue<!record, 0>
}
