// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// One runtime call stores a new event at each event offset of the value plane
// (IEEE 1800-2023 6.17); a four-state value keeps its unknown plane.

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = !simulation.logic<4>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "e", type = !simulation.unpacked_array<0 : 2 x !simulation.event>, ordinal = 1, packedOffset = 0>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @aggregate_create_events {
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
      %default = simulation.aggregate.default : !record
      %created = simulation.aggregate.create_events %default : !record
      %event = simulation.aggregate.extract %created[1] : (!record) -> !simulation.unpacked_array<0 : 2 x !simulation.event>
      %first = simulation.aggregate.extract %event[0] : (!simulation.unpacked_array<0 : 2 x !simulation.event>) -> !simulation.event
      simulation.event.trigger %first nonblocking = false
      simulation.return
    }
  }
}

// The logic member takes bits 0-3, so the events start at bit 4. The unknown
// plane is not passed.
// CHECK-LABEL: llvm.func @create(
// CHECK-DAG: %[[TABLE:.*]] = llvm.alloca %{{.*}} x !llvm.array<3 x i64>
// CHECK-DAG: %[[VALUE:.*]] = llvm.alloca %{{.*}} x i196
// CHECK: %[[OFFSETS:.*]] = llvm.mlir.constant(dense<[4, 68, 132]> : tensor<3xi64>) : !llvm.array<3 x i64>
// CHECK-NEXT: llvm.store %[[OFFSETS]], %[[TABLE]]
// CHECK: llvm.store %{{.*}}, %[[VALUE]] {alignment = 8 : i64} : i196, !llvm.ptr
// CHECK: %[[COUNT:.*]] = llvm.mlir.constant(3 : i64) : i64
// CHECK-NEXT: %{{.*}} = llvm.call @talos_rt_v1_scheduler_events_create_at(%{{.*}}, %[[VALUE]], %[[TABLE]], %[[COUNT]])
// CHECK: llvm.load %[[VALUE]] {alignment = 8 : i64} : !llvm.ptr -> i196
// CHECK-NOT: talos_rt_v1_scheduler_event_create(
// CHECK-LABEL: llvm.func @create.__talos_spawn(
