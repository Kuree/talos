// RUN: talos-opt %s --convert-talos-sim-processes-to-llvm-coroutines | FileCheck %s

// IEEE 1800-2023 7.2.2: a struct member that declares a string default holds
// that string wherever the struct's default arises. A string is a managed
// handle, so the default's bits hold the empty string there, and the runtime
// stores the string: into a default made in code, and once into the default
// of a container element, which every element shares.

!record = !simulation.unpacked_struct<[
  #simulation.field<name = "k", type = i32, ordinal = 0, packedOffset = 0, initializer = #simulation.frozen_constant<value = [5 : i32, 0 : i32], isSigned = true> : i32>,
  #simulation.field<name = "s", type = !simulation.string, ordinal = 1, packedOffset = 0, initializer = #simulation.frozen_constant<value = "long default", isSigned = false> : !simulation.string>,
  #simulation.field<name = "t", type = !simulation.string, ordinal = 2, packedOffset = 0, initializer = #simulation.frozen_constant<value = "long default", isSigned = false> : !simulation.string>,
  #simulation.field<name = "e", type = !simulation.string, ordinal = 3, packedOffset = 0, initializer = #simulation.frozen_constant<value = "", isSigned = false> : !simulation.string>
]>

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @string_member_default {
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
        bit_width = 256 : i64,
        element_flags = #simulation.element_flags<none>,
        element_kind = #simulation.element_kind<aggregate>,
        key_kind = #simulation.assoc_key_kind<signed>,
        key_width = 32 : i64,
        trace_kinds = array<i32: 2, 2, 2>,
        trace_offsets = array<i64: 8, 16, 24>,
        type_id = 7 : i64,
        value_size = 32 : i64
      }> : () -> !simulation.assoc_array<i32, !record, true, false>
      %default = simulation.aggregate.default : !record
      %created = simulation.aggregate.create_strings %default : !record
      %string = simulation.aggregate.extract %created[1] : (!record) -> !simulation.string
      %length = simulation.string.length %string :
        (!simulation.string) -> i64
      simulation.return
    }
  }
}

// The element default holds 5 and empty strings. Its string table holds the
// one 12-byte literal, "long def" and "ault" in little-endian words, placed
// at bits 64 and 128; the empty default of `e` needs no placement.
// CHECK: native.element_defaults = [#native.element_default<typeId = 7, image = [5, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0], strings = [1, 12, 7378413654853447532, 1953264993, 2, 64, 0, 128, 0]>]

// The default made in code holds 5, and one call stores the strings into it.
// CHECK-LABEL: llvm.func @create(
// CHECK-DAG: %[[VALUE:.*]] = llvm.alloca %{{.*}} x i256
// CHECK-DAG: %[[TABLE:.*]] = llvm.alloca %{{.*}} x !llvm.array<9 x i64>
// CHECK: %[[STRINGS:.*]] = llvm.mlir.constant(dense<[1, 12, 7378413654853447532, 1953264993, 2, 64, 0, 128, 0]> : tensor<9xi64>) : !llvm.array<9 x i64>
// CHECK-NEXT: llvm.store %[[STRINGS]], %[[TABLE]]
// CHECK: llvm.store %{{.*}}, %[[VALUE]] {alignment = 8 : i64} : i256, !llvm.ptr
// CHECK: %[[SIZE:.*]] = llvm.mlir.constant(32 : i64) : i64
// CHECK-NEXT: %[[WORDS:.*]] = llvm.mlir.constant(9 : i64) : i64
// CHECK-NEXT: llvm.call @talos_rt_v1_strings_create_at(%{{.*}}, %[[VALUE]], %[[SIZE]], %[[TABLE]], %[[WORDS]])
// CHECK: llvm.load %[[VALUE]] {alignment = 8 : i64} : !llvm.ptr -> i256

// Main stores the strings into the element default once, after declaring it.
// CHECK-LABEL: llvm.func @main(
// CHECK: llvm.call @talos_rt_v1_element_type_define_default(
// CHECK: %[[TYPE:.*]] = llvm.mlir.constant(7 : i64) : i64
// CHECK-NEXT: %[[DEFAULTS:.*]] = llvm.mlir.addressof @__talos_element_default_7_strings : !llvm.ptr
// CHECK-NEXT: %[[COUNT:.*]] = llvm.mlir.constant(9 : i64) : i64
// CHECK-NEXT: %[[STATUS:.*]] = llvm.call @talos_rt_v1_element_type_define_string_defaults(%{{.*}}, %[[TYPE]], %[[DEFAULTS]], %[[COUNT]])
// CHECK-NEXT: llvm.call @talos_rt_v1_scheduler_fail(%{{.*}}, %[[STATUS]])
// CHECK: llvm.mlir.global internal constant @__talos_element_default_7_strings(dense<[1, 12, 7378413654853447532, 1953264993, 2, 64, 0, 128, 0]> : tensor<9xi64>)
