// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s
// RUN: talos-opt %s --mlir-disable-threading --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 10.3.2. An assignment runs when an operand changes, and then
// uses the present value of all that it reads. The body of a function that it
// calls can read a variable that is no operand: q = a + f(c) must run when c
// changes, although only the value of a hidden b can make a difference. So a
// wait that does not cover each read keeps all that it watches.
!byte = !simulation.ref<i8>
!word = !simulation.logic<200>
!half = !simulation.logic<100>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "tag", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "data", type = !simulation.logic<70>, ordinal = 1, packedOffset = 0>]>
!list = !simulation.unpacked_array<0 : 3 x i8>
!choice = !simulation.unpacked_union<fields = [
  #simulation.field<name = "low", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "word", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!pair = !simulation.packed_struct<[
  #simulation.field<name = "high", type = i80, ordinal = 0, packedOffset = 80>,
  #simulation.field<name = "low", type = i80, ordinal = 1, packedOffset = 0>]>
!lanes = !simulation.packed_array<3 : 0 x i8>
module {
  simulation.design @reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : i8 design
    simulation.storage.decl 4 in 0 : !word design
    simulation.storage.decl 5 in 0 : i8 design
    simulation.storage.decl 6 in 0 : i8 design
    simulation.storage.decl 7 in 0 : !word design
    simulation.storage.decl 8 in 0 : !word design
    simulation.storage.decl 9 in 0 : i8 design
    simulation.storage.decl 10 in 0 : i8 design
    simulation.storage.decl 11 in 0 : !word design
    simulation.storage.decl 12 in 0 : !record design
    simulation.storage.decl 13 in 0 : i8 design
    simulation.storage.decl 14 in 0 : i8 design
    simulation.storage.decl 15 in 0 : !simulation.logic<70> design
    simulation.storage.decl 16 in 0 : !list design
    simulation.storage.decl 17 in 0 : i8 design
    simulation.storage.decl 18 in 0 : i8 design
    simulation.storage.decl 19 in 0 : i8 design
    simulation.storage.decl 20 in 0 : !list design
    simulation.storage.decl 21 in 0 : i8 design
    simulation.storage.decl 22 in 0 : i8 design
    simulation.storage.decl 23 in 0 : i8 design
    simulation.storage.decl 24 in 0 : !choice design
    simulation.storage.decl 25 in 0 : i8 design
    simulation.storage.decl 26 in 0 : i8 design
    simulation.storage.decl 27 in 0 : i32 design
    simulation.storage.decl 28 in 0 : !pair design
    simulation.storage.decl 29 in 0 : !lanes design
    simulation.storage.decl 30 in 0 : i8 design
    simulation.storage.decl 31 in 0 : i80 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "hidden"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "halves"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "gap"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "member"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "element"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "selected"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "overlay"
    simulation.code_unit.decl 9 in 0 continuous hierarchy "packed"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %ctx[0] : !simulation.ref<i8>
      %s1 = simulation.context.storage %ctx[1] : !simulation.ref<i8>
      %s2 = simulation.context.storage %ctx[2] : !simulation.ref<i8>
      %s3 = simulation.context.storage %ctx[3] : !simulation.ref<i8>
      %s4 = simulation.context.storage %ctx[4] : !simulation.ref<!word>
      %s5 = simulation.context.storage %ctx[5] : !simulation.ref<i8>
      %s6 = simulation.context.storage %ctx[6] : !simulation.ref<i8>
      %s7 = simulation.context.storage %ctx[7] : !simulation.ref<!word>
      %s8 = simulation.context.storage %ctx[8] : !simulation.ref<!word>
      %s9 = simulation.context.storage %ctx[9] : !simulation.ref<i8>
      %s10 = simulation.context.storage %ctx[10] : !simulation.ref<i8>
      %s11 = simulation.context.storage %ctx[11] : !simulation.ref<!word>
      %s12 = simulation.context.storage %ctx[12] : !simulation.ref<!record>
      %s13 = simulation.context.storage %ctx[13] : !simulation.ref<i8>
      %s14 = simulation.context.storage %ctx[14] : !simulation.ref<i8>
      %s15 = simulation.context.storage %ctx[15] : !simulation.ref<!simulation.logic<70>>
      %s16 = simulation.context.storage %ctx[16] : !simulation.ref<!list>
      %s17 = simulation.context.storage %ctx[17] : !simulation.ref<i8>
      %s18 = simulation.context.storage %ctx[18] : !simulation.ref<i8>
      %s19 = simulation.context.storage %ctx[19] : !simulation.ref<i8>
      %s20 = simulation.context.storage %ctx[20] : !simulation.ref<!list>
      %s21 = simulation.context.storage %ctx[21] : !simulation.ref<i8>
      %s22 = simulation.context.storage %ctx[22] : !simulation.ref<i8>
      %s23 = simulation.context.storage %ctx[23] : !simulation.ref<i8>
      %s24 = simulation.context.storage %ctx[24] : !simulation.ref<!choice>
      %s25 = simulation.context.storage %ctx[25] : !simulation.ref<i8>
      %s26 = simulation.context.storage %ctx[26] : !simulation.ref<i8>
      %s27 = simulation.context.storage %ctx[27] : !simulation.ref<i32>
      %s28 = simulation.context.storage %ctx[28] : !simulation.ref<!pair>
      %s29 = simulation.context.storage %ctx[29] : !simulation.ref<!lanes>
      %s30 = simulation.context.storage %ctx[30] : !simulation.ref<i8>
      %s31 = simulation.context.storage %ctx[31] : !simulation.ref<i80>
      %p2 = simulation.spawn @hidden(%ctx, %s0, %s1, %s2, %s3) : !simulation.context, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8> -> !simulation.process
      %p3 = simulation.spawn @halves(%ctx, %s4, %s5, %s6, %s7) : !simulation.context, !simulation.ref<!word>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<!word> -> !simulation.process
      %p4 = simulation.spawn @gap(%ctx, %s8, %s9, %s10, %s11) : !simulation.context, !simulation.ref<!word>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<!word> -> !simulation.process
      %p5 = simulation.spawn @member(%ctx, %s12, %s13, %s14, %s15) : !simulation.context, !simulation.ref<!record>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<!simulation.logic<70>> -> !simulation.process
      %p6 = simulation.spawn @element(%ctx, %s16, %s17, %s18, %s19) : !simulation.context, !simulation.ref<!list>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8> -> !simulation.process
      %p7 = simulation.spawn @selected(%ctx, %s20, %s21, %s22, %s23) : !simulation.context, !simulation.ref<!list>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8> -> !simulation.process
      %p8 = simulation.spawn @overlay(%ctx, %s24, %s25, %s26, %s27) : !simulation.context, !simulation.ref<!choice>, !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i32> -> !simulation.process
      %p9 = simulation.spawn @packed(%ctx, %s28, %s29, %s30, %s31) : !simulation.context, !simulation.ref<!pair>, !simulation.ref<!lanes>, !simulation.ref<i8>, !simulation.ref<i80> -> !simulation.process
      simulation.return
    }

    // The value of b is not what the wait is for.
    // CHECK-LABEL: simulation.func private @hidden(
    // CHECK: simulation.suspend.any %arg1, %arg3 edges [0, 0]
    simulation.func private @hidden(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, 
        %out: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^body
    ^body:
      %x = simulation.ref.load %in0 : !byte -> i8
      %y = simulation.ref.load %in1 : !byte -> i8
      %value = arith.addi %x, %y : i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.any %in0, %c edges [0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>
    }

    // Two watches together cover one read. The wait drops c.
    // CHECK-LABEL: simulation.func private @halves(
    // CHECK: %[[LOW:.*]] = simulation.ref.extract %arg1 from 0
    // CHECK: %[[HIGH:.*]] = simulation.ref.extract %arg1 from 100
    // CHECK: simulation.suspend.any %[[LOW]], %[[HIGH]] edges [0, 0]
    simulation.func private @halves(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}, 
        %out: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^body
    ^body:
      %low = simulation.ref.extract %in0 from 0 : !simulation.ref<!word> -> !simulation.ref<!half>
      %high = simulation.ref.extract %in0 from 100 : !simulation.ref<!word> -> !simulation.ref<!half>
      %value = simulation.ref.load %in0 : !simulation.ref<!word> -> !word
      simulation.ref.store %value to %out : !word, !simulation.ref<!word>
      simulation.suspend.any %low, %high, %c edges [0, 0, 0] to ^body : !simulation.ref<!half>, !simulation.ref<!half>, !simulation.ref<i8>
    }

    // Bit 199 is not covered.
    // CHECK-LABEL: simulation.func private @gap(
    // CHECK: %[[LOW:.*]] = simulation.ref.extract %arg1 from 0
    // CHECK: %[[HIGH:.*]] = simulation.ref.extract %arg1 from 100
    // CHECK: simulation.suspend.any %[[LOW]], %[[HIGH]], %arg3 edges [0, 0, 0]
    simulation.func private @gap(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 8 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 9 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 10 : i64}, 
        %out: !simulation.ref<!word> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^body
    ^body:
      %low = simulation.ref.extract %in0 from 0 : !simulation.ref<!word> -> !simulation.ref<!half>
      %high = simulation.ref.extract %in0 from 100 : !simulation.ref<!word> -> !simulation.ref<!simulation.logic<99>>
      %value = simulation.ref.load %in0 : !simulation.ref<!word> -> !word
      simulation.ref.store %value to %out : !word, !simulation.ref<!word>
      simulation.suspend.any %low, %high, %c edges [0, 0, 0] to ^body : !simulation.ref<!half>, !simulation.ref<!simulation.logic<99>>, !simulation.ref<i8>
    }

    // The wait is for the other member of an unpacked structure.
    // CHECK-LABEL: simulation.func private @member(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg3 edges [0, 0]
    simulation.func private @member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!record> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 12 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 13 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 14 : i64}, 
        %out: !simulation.ref<!simulation.logic<70>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 15 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^body
    ^body:
      %tag = simulation.ref.subelement %in0[[0]] : !simulation.ref<!record> -> !byte
      %data = simulation.ref.subelement %in0[[1]] : !simulation.ref<!record> -> !simulation.ref<!simulation.logic<70>>
      %t = simulation.ref.load %tag : !byte -> i8
      %value = simulation.ref.load %data : !simulation.ref<!simulation.logic<70>> -> !simulation.logic<70>
      simulation.ref.store %value to %out : !simulation.logic<70>, !simulation.ref<!simulation.logic<70>>
      simulation.suspend.any %tag, %c edges [0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>
    }

    // The index can select an element that the wait does not have.
    // CHECK-LABEL: simulation.func private @element(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg2, %arg3 edges [0, 0, 0]
    simulation.func private @element(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!list> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 16 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 17 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 18 : i64}, 
        %out: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 19 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      cf.br ^body
    ^body:
      %first = simulation.ref.subelement %in0[[0]] : !simulation.ref<!list> -> !byte
      %index = simulation.ref.load %in1 : !byte -> i8
      %item = simulation.ref.array_element %in0[%index] : (!simulation.ref<!list>, i8) -> !byte
      %value = simulation.ref.load %item : !byte -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.any %first, %in1, %c edges [0, 0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>
    }

    // A watch on one selection covers only that element.
    // CHECK-LABEL: simulation.func private @selected(
    // CHECK: %[[PART:.*]] = simulation.ref.array_element %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg2, %arg3 edges [0, 0, 0]
    simulation.func private @selected(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!list> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 20 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 21 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 22 : i64}, 
        %out: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 23 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> {
      cf.br ^body
    ^body:
      %index = simulation.ref.load %in1 : !byte -> i8
      %item = simulation.ref.array_element %in0[%index] : (!simulation.ref<!list>, i8) -> !byte
      %value = simulation.ref.load %item : !byte -> i8
      simulation.ref.store %value to %out : i8, !simulation.ref<i8>
      simulation.suspend.any %item, %in1, %c edges [0, 0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.ref<i8>
    }

    // A union member has 8 of the 32 bits.
    // CHECK-LABEL: simulation.func private @overlay(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg3 edges [0, 0]
    simulation.func private @overlay(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!choice> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 24 : i64}, 
        %in1: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 25 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 26 : i64}, 
        %out: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 27 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> {
      cf.br ^body
    ^body:
      %low = simulation.ref.subelement %in0[[0]] : !simulation.ref<!choice> -> !byte
      %word = simulation.ref.subelement %in0[[1]] : !simulation.ref<!choice> -> !simulation.ref<i32>
      %value = simulation.ref.load %word : !simulation.ref<i32> -> i32
      simulation.ref.store %value to %out : i32, !simulation.ref<i32>
      simulation.suspend.any %low, %c edges [0, 0] to ^body : !simulation.ref<i8>, !simulation.ref<i8>
    }

    // A packed structure and a packed array.
    // CHECK-LABEL: simulation.func private @packed(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg3 edges [0, 0]
    simulation.func private @packed(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %in0: !simulation.ref<!pair> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 28 : i64}, 
        %in1: !simulation.ref<!lanes> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 29 : i64}, 
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 30 : i64}, 
        %out: !simulation.ref<i80> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 31 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9 : i64}> {
      cf.br ^body
    ^body:
      %high = simulation.ref.subelement %in0[[0]] : !simulation.ref<!pair> -> !simulation.ref<i80>
      %h = simulation.ref.load %high : !simulation.ref<i80> -> i80
      %lane = simulation.ref.subelement %in1[[3]] : !simulation.ref<!lanes> -> !byte
      %v = simulation.ref.load %lane : !byte -> i8
      %wide = arith.extui %v : i8 to i80
      %value = arith.addi %h, %wide : i80
      simulation.ref.store %value to %out : i80, !simulation.ref<i80>
      simulation.suspend.any %high, %c edges [0, 0] to ^body : !simulation.ref<i80>, !simulation.ref<i8>
    }
  }
}
