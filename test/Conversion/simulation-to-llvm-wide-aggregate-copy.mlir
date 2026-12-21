// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// An unpacked aggregate wider than 4096 bits stays in memory: copies, defaults
// and repeated elements are block copies and fills, not one wide integer.

!array = !simulation.unpacked_array<0 : 24999 x i64>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i64, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = [5 : i64, 0 : i64], isSigned = true> : i64>,
  #simulation.field<name = "x", type = !simulation.logic<64>, ordinal = 1, packedOffset = 0>
]>
!records = !simulation.unpacked_array<0 : 99 x !record>
!object = !simulation.class_handle<@K>
!field = !simulation.managed_ref<!array, @K>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @wide_aggregate_copy {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "copy"
    simulation.code_unit.decl 2 in 0 function hierarchy "snapshot"
    simulation.code_unit.decl 3 in 0 function hierarchy "variable"
    simulation.code_unit.decl 4 in 0 function hierarchy "defaults"
    simulation.class.decl @K id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @big of @K at 0 : !array <{is_static = false, is_weak = false}>
    simulation.class.field @records of @K at 1 : !records <{is_static = false, is_weak = false}>

    // The copy reads the source property in place. An object with a watch or
    // an override is written by the runtime, from the same bytes.
    // CHECK-LABEL: llvm.func @copy(
    // CHECK-NOT: llvm.alloca
    // CHECK: %[[SOURCE:.*]] = llvm.getelementptr %{{.*}}[%{{.*}}] : (!llvm.ptr, i64) -> !llvm.ptr, i8
    // CHECK-NOT: i1600000
    // CHECK: %[[TO:.*]] = llvm.getelementptr %{{.*}}[%{{.*}}] : (!llvm.ptr, i64) -> !llvm.ptr, i8
    // CHECK: %[[SIZE:.*]] = llvm.mlir.constant(200000 : i64) : i64
    // CHECK-NEXT: "llvm.intr.memcpy"(%[[TO]], %[[SOURCE]], %[[SIZE]])
    // CHECK: llvm.call @talos_rt_v1_object_write(%{{.*}}, %{{.*}}, %[[SOURCE]], %{{.*}})
    // CHECK-NOT: i1600000
    // CHECK: llvm.return
    simulation.func @copy(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %b: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %from = simulation.class.field_ref %a[@big] : !object -> !field
      %value = simulation.managed.load %from : !field -> !array
      %to = simulation.class.field_ref %b[@big] : !object -> !field
      simulation.managed.store %value to %to : !array, !field
      simulation.return
    }

    // The property changes before the last use of the value read from it, so
    // the value is copied first. A buffer too large for the stack is on the
    // heap until its last use.
    // CHECK-LABEL: llvm.func @snapshot(
    // CHECK-NOT: i1600000
    // CHECK-NOT: llvm.alloca
    // CHECK: %[[SNAPSHOT:.*]] = llvm.call @talos_rt_v1_aggregate_buffer_allocate(
    // CHECK: "llvm.intr.memcpy"(%[[SNAPSHOT]],
    // CHECK: %[[THREE:.*]] = llvm.mlir.constant(3 : i64) : i64
    // CHECK: %[[REPEATED:.*]] = llvm.call @talos_rt_v1_aggregate_buffer_allocate(
    // Each block copy doubles the elements stored so far.
    // CHECK: llvm.store %[[THREE]], %[[REPEATED]]
    // CHECK: %[[SECOND:.*]] = llvm.getelementptr %[[REPEATED]][8]
    // CHECK: "llvm.intr.memcpy"(%[[SECOND]], %[[REPEATED]],
    // CHECK: %[[LAST:.*]] = llvm.getelementptr %[[REPEATED]][131072]
    // CHECK-NEXT: %[[REST:.*]] = llvm.mlir.constant(68928 : i64) : i64
    // CHECK-NEXT: "llvm.intr.memcpy"(%[[LAST]], %[[REPEATED]], %[[REST]])
    // CHECK: "llvm.intr.memcpy"(%{{.*}}, %[[REPEATED]],
    // CHECK: llvm.call @talos_rt_v1_aggregate_buffer_release(%[[REPEATED]])
    // CHECK: "llvm.intr.memcpy"(%{{.*}}, %[[SNAPSHOT]],
    // CHECK: llvm.call @talos_rt_v1_aggregate_buffer_release(%[[SNAPSHOT]])
    // CHECK-NOT: i1600000
    // CHECK: llvm.return
    simulation.func @snapshot(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %b: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %from = simulation.class.field_ref %a[@big] : !object -> !field
      %value = simulation.managed.load %from : !field -> !array
      %three = arith.constant 3 : i64
      %repeated = simulation.aggregate.splat %three : (i64) -> !array
      simulation.managed.store %repeated to %from : !array, !field
      %to = simulation.class.field_ref %b[@big] : !object -> !field
      simulation.managed.store %value to %to : !array, !field
      simulation.return
    }

    // A reference that names no storage reads the default value (7.4.5).
    // CHECK-LABEL: llvm.func @variable(
    // CHECK: %[[PROPERTY:.*]] = llvm.getelementptr %{{.*}}[%{{.*}}] : (!llvm.ptr, i64) -> !llvm.ptr, i8
    // CHECK-NOT: i1600000
    // CHECK: llvm.call @talos_rt_v1_native_state_store_plane({{.*}}, %[[PROPERTY]], %{{[^,]*}})
    // CHECK: llvm.call @talos_rt_v1_scheduler_signal_transition(
    // CHECK: %[[READ:.*]] = llvm.call @talos_rt_v1_aggregate_buffer_allocate(
    // CHECK: llvm.call @talos_rt_v1_native_state_load_plane({{.*}}, %[[READ]])
    // CHECK: %[[INVALID:.*]] = llvm.mlir.constant(-1 : i64) : i64
    // CHECK-NEXT: llvm.icmp "eq" %{{.*}}, %[[INVALID]]
    // CHECK: "llvm.intr.memset"(%[[READ]],
    // CHECK: "llvm.intr.memcpy"(%{{.*}}, %[[READ]],
    // CHECK-NOT: i1600000
    // CHECK: llvm.return
    simulation.func @variable(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %m: !simulation.ref<!array> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %field = simulation.class.field_ref %a[@big] : !object -> !field
      %value = simulation.managed.load %field : !field -> !array
      simulation.ref.store %value to %m : !array, !simulation.ref<!array>
      %back = simulation.ref.load %m : !simulation.ref<!array> -> !array
      simulation.managed.store %back to %field : !array, !field
      simulation.return
    }

    // The struct members' initializers are stored once and then repeated.
    // CHECK-LABEL: llvm.func @defaults(
    // CHECK-NOT: i1600000
    // CHECK-NOT: i12800
    // CHECK: "llvm.intr.memset"(%[[ARRAY:.*]], %{{.*}}, %{{.*}})
    // CHECK: "llvm.intr.memcpy"(%{{.*}}, %[[ARRAY]],
    // CHECK: "llvm.intr.memset"(%[[RECORDS:.*]], %{{.*}}, %{{.*}})
    // CHECK: %[[FIVE:.*]] = llvm.mlir.constant(5 : i64) : i64
    // CHECK-NEXT: llvm.store %[[FIVE]],
    // CHECK: %[[NEXT:.*]] = llvm.getelementptr %[[RECORDS]][16]
    // CHECK: "llvm.intr.memcpy"(%[[NEXT]], %[[RECORDS]],
    // CHECK-NOT: i1600000
    // CHECK-NOT: i12800
    // CHECK: llvm.call @talos_rt_v1_object_write_planes(
    // CHECK-NOT: i12800
    // CHECK: llvm.return
    simulation.func @defaults(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %array = simulation.aggregate.default : !array
      %field = simulation.class.field_ref %a[@big] : !object -> !field
      simulation.managed.store %array to %field : !array, !field
      %records = simulation.aggregate.default : !records
      %records_field = simulation.class.field_ref %a[@records] : !object -> !simulation.managed_ref<!records, @K>
      simulation.managed.store %records to %records_field : !records, !simulation.managed_ref<!records, @K>
      simulation.return
    }
  }
}
