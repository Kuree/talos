// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// The runtime learns where the elements of a container hold events, as each
// event of an element that a write creates is a new one, while the default
// image holds null events (IEEE 1800-2023 6.17, 7.8.7).

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "e", type = !simulation.unpacked_array<0 : 1 x !simulation.event>, ordinal = 1, packedOffset = 0>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @element_default_events {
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
        bit_width = 160 : i64,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<aggregate>,
        key_kind = #simulation.assoc_key_kind<signed>,
        key_width = 32 : i64,
        trace_kinds = array<i32>,
        trace_offsets = array<i64>,
        type_id = 7 : i64,
        value_size = 20 : i64
      }> : () -> !simulation.assoc_array<i32, !record, true, false>
      simulation.return
    }
  }
}

// CHECK: native.element_defaults = [#native.element_default<typeId = 7, image = [0, 0, 0, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1], events = [32, 96]>]
// CHECK-LABEL: llvm.func @main(
// CHECK: %[[EVENTS:.*]] = llvm.mlir.addressof @__talos_element_default_7_events
// CHECK: %[[COUNT:.*]] = llvm.mlir.constant(2 : i64) : i64
// CHECK-NEXT: llvm.call @talos_rt_v1_element_type_define_default(%{{.*}}, %{{.*}}, %{{.*}}, %{{.*}}, %[[EVENTS]], %[[COUNT]])
// CHECK: llvm.mlir.global internal constant @__talos_element_default_7_events(dense<[32, 96]> : tensor<2xi64>)
