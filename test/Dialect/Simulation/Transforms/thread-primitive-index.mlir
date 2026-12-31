// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 4.9.6, 11.5.1-3, 28.4: a primitive gate with input v[i] waits
// only on the selected element and i when it selects exactly once per run;
// otherwise it keeps waiting on the whole variable.

!c = !simulation.context
!r8 = !simulation.ref<i8>
!r32 = !simulation.ref<i32>
!r80 = !simulation.ref<i80>
!l1 = !simulation.logic<1>
!rl1 = !simulation.ref<!l1>
!l100 = !simulation.logic<100>
!vec = !simulation.logic<200>
!rvec = !simulation.ref<!vec>
!lanes = !simulation.packed_array<3 : 0 x i80>
!rlanes = !simulation.ref<!lanes>
!pair = !simulation.packed_struct<[
  #simulation.field<name = "h", type = !l100, ordinal = 0, packedOffset = 100>,
  #simulation.field<name = "l", type = !l100, ordinal = 1, packedOffset = 0>]>
!rpair = !simulation.ref<!pair>
!rec = !simulation.unpacked_struct<[
  #simulation.field<name = "t", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "d", type = !l1, ordinal = 1, packedOffset = 0>]>
!list = !simulation.unpacked_array<0 : 3 x !rec>
!rlist = !simulation.ref<!list>
!pa4 = !simulation.packed_array<3 : 0 x i8>
!choice = !simulation.unpacked_union<fields = [
  #simulation.field<name = "b", type = !pa4, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "w", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
!rchoice = !simulation.ref<!choice>

simulation.design @indices {
  simulation.scope.decl 0
  simulation.storage.decl 0 in 0 : !vec design
  simulation.storage.decl 1 in 0 : i32 design
  simulation.storage.decl 2 in 0 : !lanes design
  simulation.storage.decl 3 in 0 : !pair design
  simulation.storage.decl 4 in 0 : !list design
  simulation.storage.decl 5 in 0 : !choice design
  simulation.storage.decl 6 in 0 : i8 design
  simulation.storage.decl 7 in 0 : !vec design
  simulation.code_unit.decl 1 in 0 continuous hierarchy "v"
  simulation.code_unit.decl 2 in 0 continuous hierarchy "l"
  simulation.code_unit.decl 3 in 0 continuous hierarchy "s"
  simulation.code_unit.decl 4 in 0 continuous hierarchy "m"
  simulation.code_unit.decl 5 in 0 continuous hierarchy "c"
  simulation.code_unit.decl 6 in 0 continuous hierarchy "h"
  simulation.code_unit.decl 7 in 0 continuous hierarchy "o"
  simulation.code_unit.decl 8 in 0 continuous hierarchy "r"
  simulation.code_unit.decl 9 in 0 continuous hierarchy "b"

  // 4-state vector (>128-bit).
  // CHECK-LABEL: simulation.func @vector(
  // CHECK: %[[E:.*]] = simulation.ref.dyn_extract %arg1
  // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
  simulation.func @vector(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rvec {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 1 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %e = simulation.ref.dyn_extract %v from %i : (!rvec, i32) -> !rl1
    %d = simulation.ref.load %e : !rl1 -> !l1
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rvec, !r32
  }
  // 2-state packed array (80-bit elements).
  // CHECK-LABEL: simulation.func @lanes(
  // CHECK: %[[E:.*]] = simulation.ref.array_element %arg1
  // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
  simulation.func @lanes(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rlanes {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %e = simulation.ref.array_element %v[%i] : (!rlanes, i32) -> !r80
    %d = simulation.ref.load %e : !r80 -> i80
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rlanes, !r32
  }
  // Part of a member of a packed struct.
  // CHECK-LABEL: simulation.func @structure(
  // CHECK: %[[E:.*]] = simulation.ref.dyn_extract
  // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
  simulation.func @structure(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rpair {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %lo = simulation.ref.subelement %v[[1]] : !rpair -> !simulation.ref<!l100>
    %e = simulation.ref.dyn_extract %lo from %i : (!simulation.ref<!l100>, i32) -> !rl1
    %d = simulation.ref.load %e : !rl1 -> !l1
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rpair, !r32
  }
  // Fixed member of a selected element of an unpacked array.
  // CHECK-LABEL: simulation.func @member(
  // CHECK: %[[E:.*]] = simulation.ref.subelement
  // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
  simulation.func @member(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rlist {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 4 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %it = simulation.ref.array_element %v[%i] : (!rlist, i32) -> !simulation.ref<!rec>
    %e = simulation.ref.subelement %it[[1]] : !simulation.ref<!rec> -> !rl1
    %d = simulation.ref.load %e : !rl1 -> !l1
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rlist, !r32
  }
  // Element of a member of an unpacked union.
  // CHECK-LABEL: simulation.func @choice(
  // CHECK: %[[E:.*]] = simulation.ref.array_element
  // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
  simulation.func @choice(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rchoice {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 5 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %bits = simulation.ref.subelement %v[[0]] : !rchoice -> !simulation.ref<!pa4>
    %e = simulation.ref.array_element %bits[%i] : (!simulation.ref<!pa4>, i32) -> !r8
    %d = simulation.ref.load %e : !r8 -> i8
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rchoice, !r32
  }
  // Negative: wait does not cover the index.
  // CHECK-LABEL: simulation.func @hidden(
  // CHECK: simulation.suspend.any %arg1, %arg3 edges [0, 0]
  simulation.func @hidden(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rvec {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %k: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64}) <{code_unit_id = 6 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %e = simulation.ref.dyn_extract %v from %i : (!rvec, i32) -> !rl1
    %d = simulation.ref.load %e : !rl1 -> !l1
    simulation.suspend.any %v, %k edges [0, 0] to ^b : !rvec, !r8
  }
  // Negative: selection is outside the wait loop.
  // CHECK-LABEL: simulation.func @once(
  // CHECK: simulation.suspend.any %arg1, %arg2, %{{.*}} edges [0, 0] to
  simulation.func @once(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rvec {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 7 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    %i = simulation.ref.load %idx : !r32 -> i32
    %e = simulation.ref.dyn_extract %v from %i : (!rvec, i32) -> !rl1
    cf.br ^b
  ^b:
    %d = simulation.ref.load %e : !rl1 -> !l1
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rvec, !r32
  }
  // Negative: inner loop selects multiple elements.
  // CHECK-LABEL: simulation.func @repeated(
  // CHECK: simulation.suspend.any %arg2, %arg1 edges [0, 0]
  simulation.func @repeated(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rvec {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 8 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    %one = arith.constant 1 : i32
    cf.br ^b
  ^b:
    %s = simulation.ref.load %idx : !r32 -> i32
    cf.br ^l(%s : i32)
  ^l(%i: i32):
    %e = simulation.ref.dyn_extract %v from %i : (!rvec, i32) -> !rl1
    %d = simulation.ref.load %e : !rl1 -> !l1
    %n = arith.addi %i, %one : i32
    %a = arith.cmpi ult, %n, %one : i32
    cf.cond_br %a, ^l(%n : i32), ^done
  ^done:
    simulation.suspend.any %v, %idx edges [0, 0] to ^b : !rvec, !r32
  }
  // Negative/mixed: branched %v stays whole while unconditional %w narrows.
  // CHECK-LABEL: simulation.func @branch(
  // CHECK: simulation.ref.dyn_extract %arg1
  // CHECK: %[[F:.*]] = simulation.ref.dyn_extract %arg3
  // CHECK: simulation.suspend.any %arg2, %[[F]], %arg1 edges [0, 0, 0]
  simulation.func @branch(%c: !c {simulation.capture_kind = 0 : i32}, %v: !rvec {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %idx: !r32 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %w: !rvec {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64}) <{code_unit_id = 9 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
    cf.br ^b
  ^b:
    %i = simulation.ref.load %idx : !r32 -> i32
    %f = simulation.ref.dyn_extract %w from %i : (!rvec, i32) -> !rl1
    %g = simulation.ref.load %f : !rl1 -> !l1
    %y = simulation.logic.is_true %g : !l1
    cf.cond_br %y, ^t, ^done
  ^t:
    %e = simulation.ref.dyn_extract %v from %i : (!rvec, i32) -> !rl1
    %d = simulation.ref.load %e : !rl1 -> !l1
    cf.br ^done
  ^done:
    simulation.suspend.any %v, %idx, %w edges [0, 0, 0] to ^b : !rvec, !r32, !rvec
  }
}
