// RUN: talos-opt --split-input-file --verify-diagnostics %s | FileCheck %s

// One operation gives an unpacked aggregate a new event for each event it
// holds, however many there are (IEEE 1800-2023 6.17).

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "e", type = !simulation.unpacked_array<0 : 255 x !simulation.event>, ordinal = 1, packedOffset = 0>
]>

// CHECK-LABEL: func.func @create(
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default : ![[RECORD:.*]]
// CHECK-NEXT: %[[CREATED:.*]] = simulation.aggregate.create_events %[[DEFAULT]] : ![[RECORD]]
// CHECK-NEXT: return %[[CREATED]]
func.func @create() -> !record {
  %default = simulation.aggregate.default : !record
  %created = simulation.aggregate.create_events %default : !record
  return %created : !record
}

// -----

func.func @scalar(%event: !simulation.event) -> !simulation.event {
  // expected-error @+1 {{result must be an unpacked array, struct or union}}
  %created = simulation.aggregate.create_events %event : !simulation.event
  return %created : !simulation.event
}
