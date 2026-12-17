// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 7.3: an unpacked union starts as its first member, here a
// struct whose int member has the initial value 5 and whose event is new.

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = [5 : i32, 0 : i32], isSigned = true> : i32>,
  #simulation.field<name = "e", type = !simulation.event, ordinal = 1, packedOffset = 0>
]>
!union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "s", type = !record, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "l", type = i128, ordinal = 1, packedOffset = 0>
], isTagged = false>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @union_default {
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
      %default = simulation.aggregate.default : !union
      %created = simulation.aggregate.create_events %default : !union
      %member = simulation.union.extract %created[0] : (!union) -> !record
      %first = simulation.aggregate.extract %member[1] : (!record) -> !simulation.event
      simulation.event.trigger %first nonblocking = false
      simulation.return
    }
  }
}

// The default holds 5 in bits 0-31 and a null event in bits 32-95, which the
// runtime replaces by a new one: 2^96 - 2^32 + 5.
// CHECK-LABEL: llvm.func @create(
// CHECK-DAG: %[[TABLE:.*]] = llvm.alloca %{{.*}} x !llvm.array<1 x i64>
// CHECK-DAG: %[[VALUE:.*]] = llvm.alloca %{{.*}} x i128
// CHECK-DAG: %[[DEFAULT:.*]] = llvm.mlir.constant(79228162514264337589248983045 : i128) : i128
// CHECK: %[[OFFSETS:.*]] = llvm.mlir.constant(dense<32> : tensor<1xi64>) : !llvm.array<1 x i64>
// CHECK-NEXT: llvm.store %[[OFFSETS]], %[[TABLE]]
// CHECK: llvm.store %[[DEFAULT]], %[[VALUE]] {alignment = 8 : i64} : i128, !llvm.ptr
// CHECK: llvm.call @talos_rt_v1_scheduler_events_create_at(%{{.*}}, %[[VALUE]], %[[TABLE]], %{{.*}})
