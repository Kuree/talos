// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s
// RUN: talos-opt %s --mlir-disable-threading --pass-pipeline='builtin.module(simulation.design(talos-sim-refine-continuous-sensitivity{vpi=off}))' | FileCheck %s

// IEEE 1800-2023 10.3.2: a continuous assignment whose wait does not cover
// every bit/member/element that it reads must keep all watched operands
// (including unused %c); when watches together cover the read (@halves), %c is dropped.
!c = !simulation.context
!p = !simulation.process
!b = !simulation.ref<i8>
!l70 = !simulation.logic<70>
!w = !simulation.logic<200>
!h = !simulation.logic<100>
!rw = !simulation.ref<!w>
!rh = !simulation.ref<!h>
!rec = !simulation.unpacked_struct<[#simulation.field<name = "tag", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "data", type = !l70, ordinal = 1, packedOffset = 0>]>
!lst = !simulation.unpacked_array<0 : 3 x i8>
!ch = !simulation.unpacked_union<fields = [#simulation.field<name = "low", type = i8, ordinal = 0, packedOffset = 0>, #simulation.field<name = "word", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!pr = !simulation.packed_struct<[#simulation.field<name = "high", type = i80, ordinal = 0, packedOffset = 80>, #simulation.field<name = "low", type = i80, ordinal = 1, packedOffset = 0>]>
!ln = !simulation.packed_array<3 : 0 x i8>
module {
  simulation.design @reads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.storage.decl 3 in 0 : !w design
    simulation.storage.decl 4 in 0 : !rec design
    simulation.storage.decl 5 in 0 : !lst design
    simulation.storage.decl 6 in 0 : !ch design
    simulation.storage.decl 7 in 0 : !pr design
    simulation.storage.decl 8 in 0 : !ln design
    simulation.storage.decl 9 in 0 : i8 design
    simulation.storage.decl 10 in 0 : !w design
    simulation.storage.decl 11 in 0 : !w design
    simulation.storage.decl 12 in 0 : !l70 design
    simulation.storage.decl 13 in 0 : i8 design
    simulation.storage.decl 14 in 0 : i8 design
    simulation.storage.decl 15 in 0 : i32 design
    simulation.storage.decl 16 in 0 : i80 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "r"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "a"
    simulation.code_unit.decl 9 in 0 continuous hierarchy "a"
    simulation.func @root(%c: !c {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %s0 = simulation.context.storage %c[0] : !b
      %s1 = simulation.context.storage %c[1] : !b
      %s2 = simulation.context.storage %c[2] : !b
      %s3 = simulation.context.storage %c[3] : !rw
      %s4 = simulation.context.storage %c[4] : !simulation.ref<!rec>
      %s5 = simulation.context.storage %c[5] : !simulation.ref<!lst>
      %s6 = simulation.context.storage %c[6] : !simulation.ref<!ch>
      %s7 = simulation.context.storage %c[7] : !simulation.ref<!pr>
      %s8 = simulation.context.storage %c[8] : !simulation.ref<!ln>
      %o9 = simulation.context.storage %c[9] : !b
      %o10 = simulation.context.storage %c[10] : !rw
      %o11 = simulation.context.storage %c[11] : !rw
      %o12 = simulation.context.storage %c[12] : !simulation.ref<!l70>
      %o13 = simulation.context.storage %c[13] : !b
      %o14 = simulation.context.storage %c[14] : !b
      %o15 = simulation.context.storage %c[15] : !simulation.ref<i32>
      %o16 = simulation.context.storage %c[16] : !simulation.ref<i80>
      %p2 = simulation.spawn @hidden(%c, %s0, %s1, %s2, %o9) : !c, !b, !b, !b, !b -> !p
      %p3 = simulation.spawn @halves(%c, %s3, %s2, %o10) : !c, !rw, !b, !rw -> !p
      %p4 = simulation.spawn @gap(%c, %s3, %s2, %o11) : !c, !rw, !b, !rw -> !p
      %p5 = simulation.spawn @member(%c, %s4, %s2, %o12) : !c, !simulation.ref<!rec>, !b, !simulation.ref<!l70> -> !p
      %p6 = simulation.spawn @element(%c, %s5, %s1, %s2, %o13) : !c, !simulation.ref<!lst>, !b, !b, !b -> !p
      %p7 = simulation.spawn @selected(%c, %s5, %s1, %s2, %o14) : !c, !simulation.ref<!lst>, !b, !b, !b -> !p
      %p8 = simulation.spawn @overlay(%c, %s6, %s2, %o15) : !c, !simulation.ref<!ch>, !b, !simulation.ref<i32> -> !p
      %p9 = simulation.spawn @packed(%c, %s7, %s8, %s2, %o16) : !c, !simulation.ref<!pr>, !simulation.ref<!ln>, !b, !simulation.ref<i80> -> !p
      simulation.return
    }
    // Hidden read (%in1) not in wait: keep %u.
    // CHECK-LABEL: simulation.func private @hidden(
    // CHECK: simulation.suspend.any %arg1, %arg3 edges [0, 0]
    simulation.func private @hidden(%c: !c {simulation.capture_kind = 0 : i32}, %a: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 9 : i64}) <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> {
      cf.br ^b
    ^b:
      %x = simulation.ref.load %a : !b -> i8
      %y = simulation.ref.load %b : !b -> i8
      %v = arith.addi %x, %y : i8
      simulation.ref.store %v to %o : i8, !b
      simulation.suspend.any %a, %u edges [0, 0] to ^b : !b, !b
    }
    // Two watches together cover all 200 bits: drop %u.
    // CHECK-LABEL: simulation.func private @halves(
    // CHECK: %[[LOW:.*]] = simulation.ref.extract %arg1 from 0
    // CHECK: %[[HIGH:.*]] = simulation.ref.extract %arg1 from 100
    // CHECK: simulation.suspend.any %[[LOW]], %[[HIGH]] edges [0, 0]
    simulation.func private @halves(%c: !c {simulation.capture_kind = 0 : i32}, %w: !rw {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !rw {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 10 : i64}) <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> {
      cf.br ^b
    ^b:
      %lo = simulation.ref.extract %w from 0 : !rw -> !rh
      %hi = simulation.ref.extract %w from 100 : !rw -> !rh
      %v = simulation.ref.load %w : !rw -> !w
      simulation.ref.store %v to %o : !w, !rw
      simulation.suspend.any %lo, %hi, %u edges [0, 0, 0] to ^b : !rh, !rh, !b
    }
    // Bit 199 uncovered: keep %u.
    // CHECK-LABEL: simulation.func private @gap(
    // CHECK: %[[LOW:.*]] = simulation.ref.extract %arg1 from 0
    // CHECK: %[[HIGH:.*]] = simulation.ref.extract %arg1 from 100
    // CHECK: simulation.suspend.any %[[LOW]], %[[HIGH]], %arg2 edges [0, 0, 0]
    simulation.func private @gap(%c: !c {simulation.capture_kind = 0 : i32}, %w: !rw {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !rw {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^b
    ^b:
      %lo = simulation.ref.extract %w from 0 : !rw -> !rh
      %hi = simulation.ref.extract %w from 100 : !rw -> !simulation.ref<!simulation.logic<99>>
      %v = simulation.ref.load %w : !rw -> !w
      simulation.ref.store %v to %o : !w, !rw
      simulation.suspend.any %lo, %hi, %u edges [0, 0, 0] to ^b : !rh, !simulation.ref<!simulation.logic<99>>, !b
    }
    // Unpacked struct wait covers only field 0 while body reads field 1.
    // CHECK-LABEL: simulation.func private @member(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg2 edges [0, 0]
    simulation.func private @member(%c: !c {simulation.capture_kind = 0 : i32}, %r: !simulation.ref<!rec> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !simulation.ref<!l70> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 12 : i64}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^b
    ^b:
      %tg = simulation.ref.subelement %r[[0]] : !simulation.ref<!rec> -> !b
      %dt = simulation.ref.subelement %r[[1]] : !simulation.ref<!rec> -> !simulation.ref<!l70>
      %t = simulation.ref.load %tg : !b -> i8
      %v = simulation.ref.load %dt : !simulation.ref<!l70> -> !l70
      simulation.ref.store %v to %o : !l70, !simulation.ref<!l70>
      simulation.suspend.any %tg, %u edges [0, 0] to ^b : !b, !b
    }
    // Dynamic index can select an element other than watched element 0.
    // CHECK-LABEL: simulation.func private @element(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg2, %arg3 edges [0, 0, 0]
    simulation.func private @element(%c: !c {simulation.capture_kind = 0 : i32}, %l: !simulation.ref<!lst> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %i: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 13 : i64}) <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      cf.br ^b
    ^b:
      %f = simulation.ref.subelement %l[[0]] : !simulation.ref<!lst> -> !b
      %iv = simulation.ref.load %i : !b -> i8
      %it = simulation.ref.array_element %l[%iv] : (!simulation.ref<!lst>, i8) -> !b
      %v = simulation.ref.load %it : !b -> i8
      simulation.ref.store %v to %o : i8, !b
      simulation.suspend.any %f, %i, %u edges [0, 0, 0] to ^b : !b, !b, !b
    }
    // Dynamic watch on one selected element does not cover the read across changes.
    // CHECK-LABEL: simulation.func private @selected(
    // CHECK: %[[PART:.*]] = simulation.ref.array_element %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg2, %arg3 edges [0, 0, 0]
    simulation.func private @selected(%c: !c {simulation.capture_kind = 0 : i32}, %l: !simulation.ref<!lst> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %i: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 14 : i64}) <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> {
      cf.br ^b
    ^b:
      %iv = simulation.ref.load %i : !b -> i8
      %it = simulation.ref.array_element %l[%iv] : (!simulation.ref<!lst>, i8) -> !b
      %v = simulation.ref.load %it : !b -> i8
      simulation.ref.store %v to %o : i8, !b
      simulation.suspend.any %it, %i, %u edges [0, 0, 0] to ^b : !b, !b, !b
    }
    // Union member covers only 8 of 32 bits.
    // CHECK-LABEL: simulation.func private @overlay(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg2 edges [0, 0]
    simulation.func private @overlay(%c: !c {simulation.capture_kind = 0 : i32}, %ch: !simulation.ref<!ch> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 15 : i64}) <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> {
      cf.br ^b
    ^b:
      %lo = simulation.ref.subelement %ch[[0]] : !simulation.ref<!ch> -> !b
      %wd = simulation.ref.subelement %ch[[1]] : !simulation.ref<!ch> -> !simulation.ref<i32>
      %v = simulation.ref.load %wd : !simulation.ref<i32> -> i32
      simulation.ref.store %v to %o : i32, !simulation.ref<i32>
      simulation.suspend.any %lo, %u edges [0, 0] to ^b : !b, !b
    }
    // Packed struct wait misses uncovered packed array lane read.
    // CHECK-LABEL: simulation.func private @packed(
    // CHECK: %[[PART:.*]] = simulation.ref.subelement %arg1
    // CHECK: simulation.suspend.any %[[PART]], %arg3 edges [0, 0]
    simulation.func private @packed(%c: !c {simulation.capture_kind = 0 : i32}, %pr: !simulation.ref<!pr> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64}, %ln: !simulation.ref<!ln> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 8 : i64}, %u: !b {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %o: !simulation.ref<i80> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 16 : i64}) <{entry_kind = 7 : i32, code_unit_id = 9 : i64}> {
      cf.br ^b
    ^b:
      %hi = simulation.ref.subelement %pr[[0]] : !simulation.ref<!pr> -> !simulation.ref<i80>
      %h = simulation.ref.load %hi : !simulation.ref<i80> -> i80
      %el = simulation.ref.subelement %ln[[3]] : !simulation.ref<!ln> -> !b
      %v = simulation.ref.load %el : !b -> i8
      %w = arith.extui %v : i8 to i80
      %s = arith.addi %h, %w : i80
      simulation.ref.store %s to %o : i80, !simulation.ref<i80>
      simulation.suspend.any %hi, %u edges [0, 0] to ^b : !simulation.ref<i80>, !b
    }
  }
}
