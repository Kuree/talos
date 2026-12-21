// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// A read or write of one element or member of a class property wider than 4096
// bits reads or writes only its own bits, not the property.

!logic = !simulation.packed_array<31 : 0 x !simulation.logic<1>>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "x", type = !logic, ordinal = 1, packedOffset = 0>
]>
!records = !simulation.unpacked_array<0 : 24999 x !record>
!nibble = !simulation.packed_array<3 : 0 x !simulation.logic<1>>
!nibbles = !simulation.unpacked_array<0 : 9999 x !nibble>
!strings = !simulation.unpacked_array<0 : 999 x !simulation.string>
!huge = !simulation.unpacked_array<0 : 299999 x i64>
!object = !simulation.class_handle<@K>
!field = !simulation.managed_ref<!records, @K>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "aarch64-unknown-linux-gnu"
} {
  simulation.design @wide_property_element {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 1 in 0 function hierarchy "write_member"
    simulation.code_unit.decl 2 in 0 function hierarchy "read_member"
    simulation.code_unit.decl 3 in 0 function hierarchy "read_before_write"
    simulation.code_unit.decl 4 in 0 function hierarchy "write_nibble"
    simulation.code_unit.decl 5 in 0 function hierarchy "write_string"
    simulation.code_unit.decl 6 in 0 function hierarchy "write_huge"
    simulation.class.decl @K id 1 <{is_abstract = false, is_final = false, is_interface = false}>
    simulation.class.field @records of @K at 0 : !records <{is_static = false, is_weak = false}>
    simulation.class.field @nibbles of @K at 1 : !nibbles <{is_static = false, is_weak = false}>
    simulation.class.field @strings of @K at 2 : !strings <{is_static = false, is_weak = false}>
    simulation.class.field @huge of @K at 3 : !huge <{is_static = false, is_weak = false}>
    // CHECK-NOT: i1600000

    // An index that names no element writes nothing (IEEE 1800-2023 7.4.5). An
    // object with a watch or an override is written by the runtime, which gets
    // the property and the bits that change.
    // CHECK-LABEL: llvm.func @write_member(
    // CHECK-NOT: i1600000
    // CHECK-DAG: llvm.mlir.constant(64 : i64) : i64
    // CHECK: llvm.cond_br %{{.*}}, ^[[VALID:.*]], ^[[DONE:bb[0-9]+]]
    // CHECK: llvm.icmp "ne" %{{.*}}, %{{.*}} : i32
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i32, !llvm.ptr
    // CHECK: llvm.store %{{.*}}, %{{.*}} {alignment = 1 : i64} : i32, !llvm.ptr
    // CHECK: llvm.call @talos_rt_v1_object_write_slice(
    // CHECK-NOT: i1600000
    // CHECK: llvm.return
    simulation.func @write_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %i: i32 {simulation.capture_kind = 2 : i32},
        %v: !logic {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %field = simulation.class.field_ref %a[@records] : !object -> !field
      %all = simulation.managed.load %field : !field -> !records
      %record = simulation.array.extract_dynamic %all[%i] : (!records, i32) -> !record
      %changed = simulation.aggregate.insert %v into %record[1] : (!record, !logic) -> !record
      %updated = simulation.array.insert_dynamic %changed into %all[%i] : (!records, !record, i32) -> !records
      simulation.managed.store %updated to %field : !records, !field
      simulation.return
    }

    // The two-state member of a four-state property reads x and z as 0.
    // CHECK-LABEL: llvm.func @read_member(
    // CHECK-NOT: i1600000
    // CHECK: %[[VALUE:.*]] = llvm.load %{{.*}} {alignment = 1 : i64} : !llvm.ptr -> i32
    // CHECK: %[[UNKNOWN:.*]] = llvm.load %{{.*}} {alignment = 1 : i64} : !llvm.ptr -> i32
    // CHECK: %[[KNOWN:.*]] = llvm.xor %[[UNKNOWN]], %{{.*}} : i32
    // CHECK: llvm.and %[[VALUE]], %[[KNOWN]] : i32
    // CHECK-NOT: i1600000
    // CHECK: llvm.return
    simulation.func @read_member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %field = simulation.class.field_ref %a[@records] : !object -> !field
      %all = simulation.managed.load %field : !field -> !records
      %record = simulation.aggregate.extract %all[7] : (!records) -> !record
      %k = simulation.aggregate.extract %record[0] : (!record) -> i32
      simulation.ref.store %k to %out : i32, !simulation.ref<i32>
      simulation.return
    }

    // The element is read before the write that follows the load.
    // CHECK-LABEL: llvm.func @read_before_write(
    // CHECK-NOT: i1600000
    // CHECK: llvm.load %{{.*}} {alignment = 1 : i64} : !llvm.ptr -> i32
    // CHECK: llvm.call @talos_rt_v1_object_write_slice(
    // CHECK-NOT: i1600000
    // CHECK: llvm.return
    simulation.func @read_before_write(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %out: !simulation.ref<i32> {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %nine = arith.constant 9 : i32
      %field = simulation.class.field_ref %a[@records] : !object -> !field
      %all = simulation.managed.load %field : !field -> !records
      %record = simulation.aggregate.extract %all[7] : (!records) -> !record
      %changed = simulation.aggregate.insert %nine into %record[0] : (!record, i32) -> !record
      %updated = simulation.aggregate.insert %changed into %all[7] : (!records, !record) -> !records
      simulation.managed.store %updated to %field : !records, !field
      %k = simulation.aggregate.extract %record[0] : (!record) -> i32
      simulation.ref.store %k to %out : i32, !simulation.ref<i32>
      simulation.return
    }

    // Elements of 4 bits share bytes, so a write keeps the bits around its own.
    // CHECK-LABEL: llvm.func @write_nibble(
    // CHECK-NOT: i40000
    // CHECK: %[[OLD:.*]] = llvm.load %[[PLACE:.*]] {alignment = 1 : i64} : !llvm.ptr -> i16
    // CHECK: %[[KEPT:.*]] = llvm.and %[[OLD]], %{{.*}} : i16
    // CHECK: %[[NEW:.*]] = llvm.or %[[KEPT]], %{{.*}} : i16
    // CHECK: llvm.store %[[NEW]], %[[PLACE]] {alignment = 1 : i64} : i16, !llvm.ptr
    // CHECK-NOT: i40000
    // CHECK: llvm.return
    simulation.func @write_nibble(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %i: i32 {simulation.capture_kind = 2 : i32},
        %v: !nibble {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %field = simulation.class.field_ref %a[@nibbles] : !object -> !simulation.managed_ref<!nibbles, @K>
      %all = simulation.managed.load %field : !simulation.managed_ref<!nibbles, @K> -> !nibbles
      %updated = simulation.array.insert_dynamic %v into %all[%i] : (!nibbles, !nibble, i32) -> !nibbles
      simulation.managed.store %updated to %field : !nibbles, !simulation.managed_ref<!nibbles, @K>
      simulation.return
    }

    // The runtime validates a stored handle.
    // CHECK-LABEL: llvm.func @write_string(
    // CHECK-NOT: i64000
    // CHECK: llvm.call @talos_rt_v1_object_write_slice(
    // CHECK-NOT: i64000
    // CHECK: llvm.return
    simulation.func @write_string(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %v: !simulation.string {simulation.capture_kind = 1 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %field = simulation.class.field_ref %a[@strings] : !object -> !simulation.managed_ref<!strings, @K>
      %all = simulation.managed.load %field : !simulation.managed_ref<!strings, @K> -> !strings
      %updated = simulation.aggregate.insert %v into %all[3] : (!strings, !simulation.string) -> !strings
      simulation.managed.store %updated to %field : !strings, !simulation.managed_ref<!strings, @K>
      simulation.return
    }

    // A property can have more bits than an LLVM integer.
    // CHECK-LABEL: llvm.func @write_huge(
    // CHECK: llvm.mlir.constant(2400000 : i64) : i64
    // CHECK: llvm.call @talos_rt_v1_object_write_slice(
    // CHECK: llvm.return
    simulation.func @write_huge(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !object {simulation.capture_kind = 1 : i32},
        %v: i64 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %field = simulation.class.field_ref %a[@huge] : !object -> !simulation.managed_ref<!huge, @K>
      %all = simulation.managed.load %field : !simulation.managed_ref<!huge, @K> -> !huge
      %updated = simulation.aggregate.insert %v into %all[299999] : (!huge, i64) -> !huge
      simulation.managed.store %updated to %field : !huge, !simulation.managed_ref<!huge, @K>
      simulation.return
    }
  }
}
