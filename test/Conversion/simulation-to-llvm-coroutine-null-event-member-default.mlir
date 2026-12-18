// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 7.2.2: a struct member that declares `event a = null` starts
// as a null event wherever the struct's default arises; only an event
// without a declared default is a new one (6.17). Both a default made in
// code and the default of a container element leave `a` out of the events
// the runtime creates.

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = [5 : i32, 0 : i32], isSigned = true> : i32>,
  #simulation.field<name = "a", type = !simulation.event, ordinal = 1, packedOffset = 0, initializer = #simulation.frozen_constant<value = unit, isSigned = false> : !simulation.event>,
  #simulation.field<name = "b", type = !simulation.event, ordinal = 2, packedOffset = 0>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @null_event_member_default {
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
      %default = simulation.aggregate.default : !record
      %created = simulation.aggregate.create_events %default : !record
      %event = simulation.aggregate.extract %created[2] : (!record) -> !simulation.event
      simulation.event.trigger %event nonblocking = false
      simulation.return
    }
  }
}

// The element default holds 5 and two null events; the runtime replaces only
// the one at bit 96.
// CHECK: native.element_defaults = [#native.element_default<typeId = 7, image = [5, 0, 0, 0, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1, -1], events = [96]>]

// The default made in code is 2^160 - 2^32 + 5, which prints as a signed
// i160.
// CHECK-LABEL: llvm.func @create(
// CHECK-DAG: %[[TABLE:.*]] = llvm.alloca %{{.*}} x !llvm.array<1 x i64>
// CHECK-DAG: %[[VALUE:.*]] = llvm.alloca %{{.*}} x i160
// CHECK-DAG: %[[DEFAULT:.*]] = llvm.mlir.constant(-4294967291 : i160) : i160
// CHECK: %[[OFFSETS:.*]] = llvm.mlir.constant(dense<96> : tensor<1xi64>) : !llvm.array<1 x i64>
// CHECK-NEXT: llvm.store %[[OFFSETS]], %[[TABLE]]
// CHECK: llvm.store %[[DEFAULT]], %[[VALUE]] {alignment = 8 : i64} : i160, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_scheduler_events_create_at(%{{.*}}, %[[VALUE]], %[[TABLE]], %{{.*}})
