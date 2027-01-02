// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(canonicalize,talos-sim-promote-local-views,canonicalize)))' | FileCheck %s
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(canonicalize)))' | FileCheck %s --check-prefix=CANON

// CANON-LABEL: simulation.func @small(
// CANON: simulation.ref.subelement
// CANON-LABEL: simulation.func @packed(
// CANON: simulation.ref.extract

!ctx = !simulation.context
!word = !simulation.logic<32>
!small = !simulation.unpacked_array<0 : 1 x i32>
!four = !simulation.unpacked_array<0 : 1 x !word>
!pair = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !word, ordinal = 1, packedOffset = 0>]>
!array = !simulation.unpacked_array<0 : 2 x !word>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = !simulation.logic<129>, ordinal = 1, packedOffset = 0>]>
!overlay = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>], isTagged = false>
!tagged = !simulation.unpacked_union<fields = [
  #simulation.field<name = "a", type = i32, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "b", type = i16, ordinal = 1, packedOffset = 0>], isTagged = true>
!wide = !simulation.logic<144>

simulation.design @locals {
  simulation.scope.decl 0
  simulation.code_unit.decl 1 in 0 function hierarchy "small"
  simulation.code_unit.decl 2 in 0 function hierarchy "kept"
  simulation.code_unit.decl 3 in 0 function hierarchy "packed"

  // Static selections of unpacked arrays and structs up to one word
  // become value updates in both state domains.
  // CHECK-LABEL: simulation.func @small(
  // CHECK-NOT: simulation.ref.subelement
  // CHECK: simulation.aggregate.insert
  // CHECK: simulation.aggregate.extract
  // CHECK: simulation.aggregate.insert
  // CHECK: simulation.aggregate.extract
  // CHECK: simulation.aggregate.insert
  // CHECK: simulation.aggregate.extract
  simulation.func @small(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                         %v: i32 {simulation.capture_kind = 2 : i32},
                         %w: !word {simulation.capture_kind = 2 : i32}) -> i32
      <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
    %x = simulation.aggregate.default : !small
    %a = simulation.ref.alloc %x : !small -> !simulation.ref<!small>
    %p = simulation.ref.subelement %a[[1]] : !simulation.ref<!small> -> !simulation.ref<i32>
    simulation.ref.store %v to %p : i32, !simulation.ref<i32>
    %one = simulation.ref.load %p : !simulation.ref<i32> -> i32
    %y = simulation.aggregate.default : !four
    %b = simulation.ref.alloc %y : !four -> !simulation.ref<!four>
    %q = simulation.ref.subelement %b[[1]] : !simulation.ref<!four> -> !simulation.ref<!word>
    simulation.ref.store %w to %q : !word, !simulation.ref<!word>
    %two = simulation.ref.load %q : !simulation.ref<!word> -> !word
    %z = simulation.aggregate.default : !pair
    %c = simulation.ref.alloc %z : !pair -> !simulation.ref<!pair>
    %r = simulation.ref.subelement %c[[1]] : !simulation.ref<!pair> -> !simulation.ref<!word>
    simulation.ref.store %two to %r : !word, !simulation.ref<!word>
    %three = simulation.ref.load %r : !simulation.ref<!word> -> !word
    %bits = simulation.logic.to_bits %three : !word -> i32
    %sum = arith.addi %one, %bits : i32
    simulation.return %sum : i32
  }

  // Wider unpacked roots and even small unpacked unions keep their views.
  // CHECK-LABEL: simulation.func @kept(
  // CHECK: simulation.ref.subelement {{.*}} : !simulation.ref<!simulation.unpacked_array
  // CHECK: simulation.ref.subelement {{.*}} : !simulation.ref<!simulation.unpacked_struct
  // CHECK: simulation.ref.subelement {{.*}}isTagged = false
  // CHECK: simulation.ref.subelement {{.*}}isTagged = true
  simulation.func @kept(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                        %v: i32 {simulation.capture_kind = 2 : i32},
                        %w: !word {simulation.capture_kind = 2 : i32})
      <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
    %x = simulation.aggregate.default : !array
    %a = simulation.ref.alloc %x : !array -> !simulation.ref<!array>
    %p = simulation.ref.subelement %a[[2]] : !simulation.ref<!array> -> !simulation.ref<!word>
    simulation.ref.store %w to %p : !word, !simulation.ref<!word>
    %y = simulation.aggregate.default : !record
    %b = simulation.ref.alloc %y : !record -> !simulation.ref<!record>
    %q = simulation.ref.subelement %b[[0]] : !simulation.ref<!record> -> !simulation.ref<i32>
    simulation.ref.store %v to %q : i32, !simulation.ref<i32>
    %z = simulation.aggregate.default : !overlay
    %c = simulation.ref.alloc %z : !overlay -> !simulation.ref<!overlay>
    %r = simulation.ref.subelement %c[[0]] : !simulation.ref<!overlay> -> !simulation.ref<i32>
    simulation.ref.store %v to %r : i32, !simulation.ref<i32>
    %u = simulation.aggregate.default : !tagged
    %d = simulation.ref.alloc %u : !tagged -> !simulation.ref<!tagged>
    %s = simulation.ref.subelement %d[[0]] : !simulation.ref<!tagged> -> !simulation.ref<i32>
    simulation.ref.store %v to %s : i32, !simulation.ref<i32>
    simulation.return
  }

  // Wide packed values still promote both fixed and indexed views.
  // CHECK-LABEL: simulation.func @packed(
  // CHECK-NOT: simulation.ref.extract
  // CHECK-NOT: simulation.ref.dyn_extract
  // CHECK: simulation.bits.dyn_extract
  // CHECK: simulation.logic.dyn_extract
  // CHECK: simulation.return
  simulation.func @packed(%ctx: !ctx {simulation.capture_kind = 0 : i32},
                          %idx: i64 {simulation.capture_kind = 2 : i32},
                          %v: i32 {simulation.capture_kind = 2 : i32},
                          %w: !word {simulation.capture_kind = 2 : i32}) -> i32
      <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
    %x = arith.constant 0 : i144
    %a = simulation.ref.alloc %x : i144 -> !simulation.ref<i144>
    %p = simulation.ref.extract %a from 63 : !simulation.ref<i144> -> !simulation.ref<i32>
    %q = simulation.ref.dyn_extract %a from %idx : (!simulation.ref<i144>, i64) -> !simulation.ref<i32>
    simulation.ref.store %v to %p : i32, !simulation.ref<i32>
    %one = simulation.ref.load %q : !simulation.ref<i32> -> i32
    %y = simulation.logic.constant 0 : i144, 0 : i144 : !wide
    %b = simulation.ref.alloc %y : !wide -> !simulation.ref<!wide>
    %r = simulation.ref.extract %b from 63 : !simulation.ref<!wide> -> !simulation.ref<!word>
    %s = simulation.ref.dyn_extract %b from %idx : (!simulation.ref<!wide>, i64) -> !simulation.ref<!word>
    simulation.ref.store %w to %r : !word, !simulation.ref<!word>
    %two = simulation.ref.load %s : !simulation.ref<!word> -> !word
    %bits = simulation.logic.to_bits %two : !word -> i32
    %sum = arith.addi %one, %bits : i32
    simulation.return %sum : i32
  }
}
