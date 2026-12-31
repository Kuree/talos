// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 11.5.1-2, 28.4, 28.7, 29.4. The last iteration's
// selection cannot stand for both reads of a primitive input.
!bit = !simulation.logic<1>
!vector = !simulation.logic<4>
!flag = !simulation.packed_union<fields = [
  #simulation.field<name = "a", type = i1, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i1, ordinal = 1, packedOffset = 0>
], isTagged = false>
!pair = !simulation.packed_struct<[
  #simulation.field<name = "a", type = !flag, ordinal = 0, packedOffset = 64>,
  #simulation.field<name = "b", type = i64, ordinal = 1, packedOffset = 0>
]>
!packed = !simulation.packed_array<1 : 0 x !pair>
!choice = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = !bit, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i1, ordinal = 1, packedOffset = 0>
], isTagged = false>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "data", type = !choice, ordinal = 0, packedOffset = 0>
]>
!array = !simulation.unpacked_array<0 : 1 x !record>

module {
  simulation.design @loops {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !vector design
    simulation.storage.decl 1 in 0 : i96 design
    simulation.storage.decl 2 in 0 : !packed design
    simulation.storage.decl 3 in 0 : !array design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.parity"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.switch"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.udp"

    // CHECK-LABEL: simulation.func @parity(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @parity(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "xor"} {
      cf.br ^start
    ^start:
      %zero = arith.constant 0 : i32
      cf.br ^loop(%zero : i32)
    ^loop(%i: i32):
      %bit = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!bit>
      %data = simulation.ref.load %bit : !simulation.ref<!bit> -> !bit
      %one = arith.constant 1 : i32
      %again = arith.cmpi ult, %i, %one : i32
      cf.cond_br %again, ^loop(%one : i32), ^done
    ^done:
      simulation.suspend.change %v to ^start : !simulation.ref<!vector>
    }

    // A constant member still depends on which array element it belongs to.
    // CHECK-LABEL: simulation.func @switch(
    // CHECK: simulation.suspend.any %arg1, %arg2 edges [0, 0]
    simulation.func @switch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<i96> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %a: !simulation.ref<!packed> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "nmos"} {
      cf.br ^start
    ^start:
      %zero = arith.constant 0 : i32
      cf.br ^loop(%zero : i32)
    ^loop(%i: i32):
      %part = simulation.ref.dyn_extract %v from %i : (!simulation.ref<i96>, i32) -> !simulation.ref<i8>
      %d = simulation.ref.load %part : !simulation.ref<i8> -> i8
      %element = simulation.ref.array_element %a[%i] : (!simulation.ref<!packed>, i32) -> !simulation.ref<!pair>
      %field = simulation.ref.subelement %element[[0, 0]] : !simulation.ref<!pair> -> !simulation.ref<i1>
      %e = simulation.ref.load %field : !simulation.ref<i1> -> i1
      %one = arith.constant 1 : i32
      %again = arith.cmpi ult, %i, %one : i32
      cf.cond_br %again, ^loop(%one : i32), ^done
    ^done:
      simulation.suspend.any %v, %a edges [0, 0] to ^start : !simulation.ref<i96>, !simulation.ref<!packed>
    }

    // CHECK-LABEL: simulation.func @udp(
    // The other input always reads element zero.
    // CHECK: %[[FIXED:.*]] = simulation.ref.array_element %arg2
    // CHECK: simulation.suspend.any %arg1, %[[FIXED]] edges [0, 0]
    simulation.func @udp(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!array> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %b: !simulation.ref<!packed> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> attributes {schedule.primitive_name = "my_udp"} {
      cf.br ^start
    ^start:
      %zero = arith.constant 0 : i32
      cf.br ^loop(%zero : i32)
    ^loop(%i: i32):
      %index = simulation.logic.from_bits %i : i32 -> !simulation.logic<32>
      %element = simulation.ref.array_element %a[%index] : (!simulation.ref<!array>, !simulation.logic<32>) -> !simulation.ref<!record>
      %field = simulation.ref.subelement %element[[0, 0]] : !simulation.ref<!record> -> !simulation.ref<!bit>
      %v = simulation.ref.load %field : !simulation.ref<!bit> -> !bit
      %fixed = simulation.ref.array_element %b[%zero] : (!simulation.ref<!packed>, i32) -> !simulation.ref<!pair>
      %w = simulation.ref.load %fixed : !simulation.ref<!pair> -> !pair
      %one = arith.constant 1 : i32
      %again = arith.cmpi ult, %i, %one : i32
      cf.cond_br %again, ^loop(%one : i32), ^done
    ^done:
      simulation.suspend.any %a, %b edges [0, 0] to ^start : !simulation.ref<!array>, !simulation.ref<!packed>
    }
  }
}
