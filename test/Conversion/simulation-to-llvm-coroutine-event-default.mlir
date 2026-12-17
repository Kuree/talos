// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 Table 7-1, 6.17: the value an array element that does not
// exist gives its events is the null event, which all ones encode. All zeros
// name the first event of the design.

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "e", type = !simulation.event, ordinal = 1, packedOffset = 0>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @event_default {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "top.default_event"

    simulation.func @default_event(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        -> !simulation.event
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %default = simulation.aggregate.default : !record
      %event = simulation.aggregate.extract %default[1] :
          (!record) -> !simulation.event
      simulation.return %event : !simulation.event
    }
  }
}

// CHECK-LABEL: llvm.func @default_event(
// CHECK: %[[EVENT:.*]] = llvm.mlir.constant(18446744073709551615 : i96)
// CHECK: %[[NULL:.*]] = llvm.trunc %[[EVENT]] : i96 to i64
// CHECK: llvm.return %[[NULL]] : i64
