// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,talos-sim-verify-compute-graph),encode-talos-sim-to-bytecode{vpi=off},convert-talos-sim-processes-to-llvm-coroutines)' | FileCheck %s

// IEEE 1800-2023 7.8, 7.3.2: an associative array of tagged unions stores
// each element with its tag. The native tier writes an element, and sets the
// default, with the size the array was created with -- payload and tag, 9
// bytes here -- not the 8 bytes of the payload alone, which the runtime
// rejects.

module attributes {
  llvm.data_layout = "e-m:e-p:64:64-i64:64-n8:16:32:64-S128",
  llvm.target_triple = "x86_64-unknown-linux-gnu"
} {
  simulation.design @assoc_tagged_union {
    simulation.scope.decl 0 hierarchy "top"
    simulation.code_unit.decl 9920000 in 0 root_initializer hierarchy "top.root"
    simulation.code_unit.decl 9920001 in 0 initial hierarchy "top.initial"

    simulation.func @__talos_root(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 0 : i32, code_unit_id = 9920000 : i64}> {
      %process = simulation.spawn @initial(%ctx) :
          !simulation.context -> !simulation.process
      simulation.return
    }

    simulation.func private @initial(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 9920001 : i64}> {
      %assoc = simulation.assoc.create <{
        type_id = 9920002 : i64, element_kind = #simulation.element_kind<aggregate>,
        element_flags = #simulation.element_flags<none>, value_size = 9 : i64,
        alignment = 1 : i64, bit_width = 72 : i64,
        trace_offsets = array<i64>, trace_kinds = array<i32>,
        key_kind = #simulation.assoc_key_kind<signed>, key_width = 32 : i64
      }> : () -> !simulation.assoc_array<i32, !simulation.unpacked_union<fields = [#simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "j", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>, true, false>
      %key = arith.constant 3 : i32
      %payload = arith.constant 3 : i32
      %value = simulation.union.construct %payload as 0 : (i32) -> !simulation.unpacked_union<fields = [#simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "j", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>
      simulation.assoc.write %assoc, %key, %value :
          (!simulation.assoc_array<i32, !simulation.unpacked_union<fields = [#simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "j", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>, true, false>, i32, !simulation.unpacked_union<fields = [#simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "j", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>) -> ()
      simulation.assoc.set_default %assoc, %value :
          (!simulation.assoc_array<i32, !simulation.unpacked_union<fields = [#simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "j", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>, true, false>, !simulation.unpacked_union<fields = [#simulation.field<name = "i", type = i32, ordinal = 0, packedOffset = 0>, #simulation.field<name = "j", type = i32, ordinal = 1, packedOffset = 0>], isTagged = true>) -> ()
      simulation.return
    }
  }
}

// CHECK: llvm.call @talos_rt_v1_assoc_create_typed
// CHECK: %[[WRITE_SIZE:.+]] = llvm.mlir.constant(9 : i64) : i64
// CHECK: llvm.call @talos_rt_v1_container_write_element({{.*}}, %[[WRITE_SIZE]], {{.*}})
// CHECK: %[[DEFAULT_SIZE:.+]] = llvm.mlir.constant(9 : i64) : i64
// CHECK: llvm.call @talos_rt_v1_assoc_set_default_checked({{.*}}, %[[DEFAULT_SIZE]], {{.*}})
