// RUN: talos-opt --split-input-file --verify-diagnostics %s | FileCheck %s

// One operation stores each string that a declared struct member default
// holds into an unpacked aggregate, which a managed handle holds rather than
// the default's bits (IEEE 1800-2023 7.2.2).

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "s", type = !simulation.string, ordinal = 1, packedOffset = 0, initializer = #simulation.frozen_constant<value = "a long string default", isSigned = false> : !simulation.string>
]>

// CHECK-LABEL: func.func @create(
// CHECK: %[[DEFAULT:.*]] = simulation.aggregate.default : ![[RECORD:.*]]
// CHECK-NEXT: %[[CREATED:.*]] = simulation.aggregate.create_strings %[[DEFAULT]] : ![[RECORD]]
// CHECK-NEXT: return %[[CREATED]]
func.func @create() -> !record {
  %default = simulation.aggregate.default : !record
  %created = simulation.aggregate.create_strings %default : !record
  return %created : !record
}

// -----

func.func @scalar(%string: !simulation.string) -> !simulation.string {
  // expected-error @+1 {{result must be an unpacked array, struct or union}}
  %created = simulation.aggregate.create_strings %string : !simulation.string
  return %created : !simulation.string
}
