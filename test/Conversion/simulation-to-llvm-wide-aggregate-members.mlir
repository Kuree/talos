// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// The events and string defaults of an aggregate wider than 4096 bits are
// created in its storage, at the places a constant table lists (IEEE
// 1800-2023 6.17, 7.2.2). A list in the function would be one constant to
// materialize per member.

!events = !simulation.unpacked_array<0 : 999 x !simulation.event>
!item = !simulation.unpacked_struct<[
  #simulation.field<name = "s", type = !simulation.string, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = "long default", isSigned = false> : !simulation.string>,
  #simulation.field<name = "k", type = i64, ordinal = 1, packedOffset = 0>
]>
!items = !simulation.unpacked_array<0 : 49 x !item>
!object = !simulation.class_handle<@K>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  // CHECK-DAG: llvm.mlir.global internal constant @[[EVENTS:__talos_aggregate_members_[0-9A-F]+]]("\00\00\00\00\00\00\00\00@{{.*}}) {addr_space = 0 : i32, alignment = 8 : i64}
  // CHECK-DAG: llvm.mlir.global internal constant @[[STRINGS:__talos_aggregate_members_[0-9A-F]+]]("\01{{.*}}long def{{.*}}) {addr_space = 0 : i32, alignment = 8 : i64}
  simulation.design @wide_aggregate_members {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "make_events"
    simulation.code_unit.decl 2 in 0 function hierarchy "make_strings"
    simulation.class.decl @K id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @events of @K at 0 : !events <{is_static = false, is_weak = false}>
    simulation.class.field @items of @K at 1 : !items <{is_static = false, is_weak = false}>

    // The all-ones default, the null event, is replaced in the same buffer.
    // CHECK-LABEL: llvm.func @make_events(
    // CHECK-NOT: i64000
    // CHECK-NOT: llvm.array<1000 x i64>
    // CHECK: %[[BUFFER:.*]] = llvm.alloca %{{.*}} x i8
    // CHECK: "llvm.intr.memset"(%[[BUFFER]],
    // CHECK: %[[TABLE:.*]] = llvm.mlir.addressof @[[EVENTS]]
    // CHECK: llvm.call @talos_rt_v1_scheduler_events_create_at(%{{.*}}, %[[BUFFER]], %[[TABLE]], %{{.*}})
    // CHECK: llvm.call @talos_rt_v1_object_write(%{{.*}}, %{{.*}}, %[[BUFFER]], %{{.*}})
    // CHECK-NOT: i64000
    // CHECK: llvm.return
    simulation.func @make_events(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %default = simulation.aggregate.default : !events
      %value = simulation.aggregate.create_events %default : !events
      %field = simulation.class.field_ref %a[@events] : !object -> !simulation.managed_ref<!events, @K>
      simulation.managed.store %value to %field : !events, !simulation.managed_ref<!events, @K>
      simulation.return
    }

    // CHECK-LABEL: llvm.func @make_strings(
    // CHECK-NOT: i6400
    // CHECK: %[[TABLE:.*]] = llvm.mlir.addressof @[[STRINGS]]
    // CHECK: llvm.call @talos_rt_v1_strings_create_at(%{{.*}}, %[[BUFFER:.*]], %{{.*}}, %[[TABLE]], %{{.*}})
    // CHECK: llvm.call @talos_rt_v1_object_write(%{{.*}}, %{{.*}}, %[[BUFFER]], %{{.*}})
    // CHECK-NOT: i6400
    // CHECK: llvm.return
    simulation.func @make_strings(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %default = simulation.aggregate.default : !items
      %value = simulation.aggregate.create_strings %default : !items
      %field = simulation.class.field_ref %a[@items] : !object -> !simulation.managed_ref<!items, @K>
      simulation.managed.store %value to %field : !items, !simulation.managed_ref<!items, @K>
      simulation.return
    }
  }
}
