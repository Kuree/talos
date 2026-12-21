// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A value of an unpacked aggregate wider than 4096 bits stays in memory when
// parts of it are replaced, selected or joined, when a union member of it is
// read, and when it is passed to a runtime call.

!array = !simulation.unpacked_array<0 : 24999 x i32>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "a", type = !array, ordinal = 1, packedOffset = 0>
]>
!union = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = !array, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !array, ordinal = 1, packedOffset = 0>
], isTagged = false>
!object = !simulation.class_handle<@K>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @wide_aggregate_parts {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "replace_two"
    simulation.code_unit.decl 2 in 0 function hierarchy "select_two"
    simulation.code_unit.decl 3 in 0 function hierarchy "join"
    simulation.code_unit.decl 4 in 0 function hierarchy "union_member"
    simulation.code_unit.decl 5 in 0 function hierarchy "enqueue"
    simulation.code_unit.decl 6 in 0 function hierarchy "queue"
    simulation.class.decl @K id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @record of @K at 0 : !record <{is_static = false, is_weak = false}>
    simulation.class.field @array of @K at 1 : !array <{is_static = false, is_weak = false}>
    simulation.class.field @union of @K at 2 : !union <{is_static = false, is_weak = false}>

    // Two parts change in one copy of the property, which is stored once, so
    // that a watch does not see one without the other.
    // CHECK-LABEL: llvm.func @replace_two(
    // CHECK-NOT: i800032
    // CHECK: "llvm.intr.memcpy"(%[[COPY:[^,]*]],
    // CHECK-NOT: "llvm.intr.memcpy"
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i32, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i32, !llvm.ptr
    // CHECK: "llvm.intr.memcpy"(%{{.*}}, %[[COPY]],
    // CHECK-NOT: i800032
    // CHECK: llvm.return
    simulation.func @replace_two(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %i: i32 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %field = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      %all = simulation.managed.load %field : !simulation.managed_ref<!array, @K> -> !array
      %one = simulation.aggregate.insert %i into %all[3] : (!array, i32) -> !array
      %two = simulation.array.insert_dynamic %i into %one[%i] : (!array, i32, i32) -> !array
      simulation.managed.store %two to %field : !array, !simulation.managed_ref<!array, @K>
      simulation.return
    }

    // Several reads of one property check its object once.
    // CHECK-LABEL: llvm.func @select_two(
    // CHECK-NOT: i800032
    // CHECK: llvm.icmp "eq" %{{.*}}, %{{.*}} : !llvm.ptr
    // CHECK-NOT: llvm.icmp "eq" %{{.*}}, %{{.*}} : !llvm.ptr
    // CHECK: llvm.load %{{.*}} {alignment = 1 : i64} : !llvm.ptr -> i32
    // CHECK-NOT: llvm.icmp "eq" %{{.*}}, %{{.*}} : !llvm.ptr
    // CHECK: llvm.load %{{.*}} {alignment = 1 : i64} : !llvm.ptr -> i32
    // CHECK-NOT: i800032
    // CHECK: llvm.return
    simulation.func @select_two(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %field = simulation.class.field_ref %a[@record] : !object -> !simulation.managed_ref<!record, @K>
      %all = simulation.managed.load %field : !simulation.managed_ref<!record, @K> -> !record
      %array = simulation.aggregate.extract %all[1] : (!record) -> !array
      %x = simulation.aggregate.extract %array[3] : (!array) -> i32
      %y = simulation.aggregate.extract %array[9] : (!array) -> i32
      %sum = arith.addi %x, %y : i32
      simulation.ref.store %sum to %out : i32, !simulation.ref<i32>
      simulation.return
    }

    // CHECK-LABEL: llvm.func @join(
    // CHECK-NOT: i800032
    // CHECK: llvm.store %{{.*}}, %[[NEW:[^ ]*]] {alignment = 1 : i64} : i32, !llvm.ptr
    // CHECK: "llvm.intr.memcpy"
    // CHECK-NOT: i800032
    // CHECK: llvm.return
    simulation.func @join(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %k: i32 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %from = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      %array = simulation.managed.load %from : !simulation.managed_ref<!array, @K> -> !array
      %record = simulation.aggregate.construct %k, %array : (i32, !array) -> !record
      %to = simulation.class.field_ref %a[@record] : !object -> !simulation.managed_ref<!record, @K>
      simulation.managed.store %record to %to : !record, !simulation.managed_ref<!record, @K>
      simulation.return
    }

    // CHECK-LABEL: llvm.func @union_member(
    // CHECK-NOT: i800000
    // CHECK: "llvm.intr.memcpy"
    // CHECK-NOT: i800000
    // CHECK: llvm.return
    simulation.func @union_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %from = simulation.class.field_ref %a[@union] : !object -> !simulation.managed_ref<!union, @K>
      %union = simulation.managed.load %from : !simulation.managed_ref<!union, @K> -> !union
      %b = simulation.union.extract %union[1] : (!union) -> !array
      %to = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      simulation.managed.store %b to %to : !array, !simulation.managed_ref<!array, @K>
      simulation.return
    }

    // The runtime copies the value of a nonblocking assignment.
    // CHECK-LABEL: llvm.func @enqueue(
    // CHECK-NOT: i800000
    // CHECK: llvm.call @talos_rt_v1_scheduler_managed_nba(
    // CHECK-NOT: i800000
    // CHECK: llvm.return
    simulation.func @enqueue(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %b: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %from = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      %array = simulation.managed.load %from : !simulation.managed_ref<!array, @K> -> !array
      %to = simulation.class.field_ref %b[@array] : !object -> !simulation.managed_ref<!array, @K>
      simulation.managed.nba.enqueue %array to %to : (!array, !simulation.managed_ref<!array, @K>) -> ()
      simulation.return
    }

    // CHECK-LABEL: llvm.func @queue(
    // CHECK-NOT: i800000
    // CHECK: llvm.call @talos_rt_v1_container_read_checked(
    // CHECK: "llvm.intr.memcpy"
    // CHECK-NOT: i800000
    // CHECK: llvm.return
    simulation.func @queue(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %q: !simulation.queue<!array, 0> {simulation.capture_kind = 1 : i32},
        %i: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %array = simulation.container.read %q, %i : (!simulation.queue<!array, 0>, i64) -> !array
      %to = simulation.class.field_ref %a[@array] : !object -> !simulation.managed_ref<!array, @K>
      simulation.managed.store %array to %to : !array, !simulation.managed_ref<!array, @K>
      simulation.return
    }
  }
}
