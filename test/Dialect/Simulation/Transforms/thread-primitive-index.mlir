// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 4.9.6, 11.5.1-3, 28.4. A gate with an input v[i] waits for the
// element that it has selected and for i, not for all of v, if it selects
// exactly once in each run. Otherwise the wait has the whole variable.
!logic = !simulation.logic<1>
!vector = !simulation.logic<200>
!lanes = !simulation.packed_array<3 : 0 x i80>
!pair = !simulation.packed_struct<[
  #simulation.field<name = "high", type = !simulation.logic<100>, ordinal = 0, packedOffset = 100>,
  #simulation.field<name = "low", type = !simulation.logic<100>, ordinal = 1, packedOffset = 0>]>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "tag", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "data", type = !logic, ordinal = 1, packedOffset = 0>]>
!list = !simulation.unpacked_array<0 : 3 x !record>
!choice = !simulation.unpacked_union<fields = [
  #simulation.field<name = "bits", type = !simulation.packed_array<3 : 0 x i8>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "word", type = i32, ordinal = 1, packedOffset = 0>], isTagged = false>
module {
  simulation.design @indices {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !vector design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : !lanes design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : !pair design
    simulation.storage.decl 5 in 0 : i32 design
    simulation.storage.decl 6 in 0 : !list design
    simulation.storage.decl 7 in 0 : i32 design
    simulation.storage.decl 8 in 0 : !choice design
    simulation.storage.decl 9 in 0 : i32 design
    simulation.storage.decl 10 in 0 : !vector design
    simulation.storage.decl 11 in 0 : i32 design
    simulation.storage.decl 12 in 0 : i8 design
    simulation.storage.decl 13 in 0 : !vector design
    simulation.storage.decl 14 in 0 : i32 design
    simulation.storage.decl 15 in 0 : !vector design
    simulation.storage.decl 16 in 0 : i32 design
    simulation.storage.decl 17 in 0 : !vector design
    simulation.storage.decl 18 in 0 : i32 design
    simulation.storage.decl 19 in 0 : !vector design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.vector"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.lanes"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.structure"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "top.member"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "top.choice"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "top.hidden"
    simulation.code_unit.decl 7 in 0 continuous hierarchy "top.once"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "top.repeated"
    simulation.code_unit.decl 9 in 0 continuous hierarchy "top.branch"

    // A four-state vector.
    // CHECK-LABEL: simulation.func @vector(
    // CHECK: %[[E:.*]] = simulation.ref.dyn_extract %arg1
    // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @vector(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i32>
    }

    // A two-state packed array.
    // CHECK-LABEL: simulation.func @lanes(
    // CHECK: %[[E:.*]] = simulation.ref.array_element %arg1
    // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @lanes(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!lanes> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %e = simulation.ref.array_element %v[%i] : (!simulation.ref<!lanes>, i32) -> !simulation.ref<i80>
      %d = simulation.ref.load %e : !simulation.ref<i80> -> i80
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!lanes>, !simulation.ref<i32>
    }

    // A part of a member of a packed structure.
    // CHECK-LABEL: simulation.func @structure(
    // CHECK: %[[E:.*]] = simulation.ref.dyn_extract
    // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @structure(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!pair> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %low = simulation.ref.subelement %v[[1]] : !simulation.ref<!pair> -> !simulation.ref<!simulation.logic<100>>
      %e = simulation.ref.dyn_extract %low from %i : (!simulation.ref<!simulation.logic<100>>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!pair>, !simulation.ref<i32>
    }

    // A fixed member of a selected element of an unpacked array.
    // CHECK-LABEL: simulation.func @member(
    // CHECK: %[[E:.*]] = simulation.ref.subelement
    // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @member(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!list> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %item = simulation.ref.array_element %v[%i] : (!simulation.ref<!list>, i32) -> !simulation.ref<!record>
      %e = simulation.ref.subelement %item[[1]] : !simulation.ref<!record> -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!list>, !simulation.ref<i32>
    }

    // An element of a member of an unpacked union.
    // CHECK-LABEL: simulation.func @choice(
    // CHECK: %[[E:.*]] = simulation.ref.array_element
    // CHECK: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @choice(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!choice> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 8 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 9 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %bits = simulation.ref.subelement %v[[0]] : !simulation.ref<!choice> -> !simulation.ref<!simulation.packed_array<3 : 0 x i8>>
      %e = simulation.ref.array_element %bits[%i] : (!simulation.ref<!simulation.packed_array<3 : 0 x i8>>, i32) -> !simulation.ref<i8>
      %d = simulation.ref.load %e : !simulation.ref<i8> -> i8
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!choice>, !simulation.ref<i32>
    }

    // The wait does not cover the index: it stays as it is.
    // CHECK-LABEL: simulation.func @hidden(
    // CHECK: simulation.suspend.any %arg1, %arg3 edges [0, 0]
    simulation.func @hidden(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 10 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 11 : i64},
        %c: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 12 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      simulation.suspend.any %v, %c edges [0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i8>
    }

    // The process does not select again after a change of the index.
    // CHECK-LABEL: simulation.func @once(
    // CHECK: simulation.suspend.any %arg1, %arg2, %{{.*}} edges [0, 0] to
    simulation.func @once(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 13 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 14 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 7 : i64}> attributes {schedule.primitive_name = "and"} {
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      cf.br ^visit
    ^visit:
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i32>
    }

    // The loop leaves with the last of several selections.
    // CHECK-LABEL: simulation.func @repeated(
    // CHECK: simulation.suspend.any %arg2, %arg1 edges [0, 0]
    simulation.func @repeated(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 15 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 16 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 8 : i64}> attributes {schedule.primitive_name = "and"} {
      %one = arith.constant 1 : i32
      cf.br ^visit
    ^visit:
      %start = simulation.ref.load %index : !simulation.ref<i32> -> i32
      cf.br ^loop(%start : i32)
    ^loop(%i: i32):
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      %next = arith.addi %i, %one : i32
      %again = arith.cmpi ult, %next, %one : i32
      cf.cond_br %again, ^loop(%next : i32), ^done
    ^done:
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i32>
    }

    // The selection in the branch does not exist at the wait, so the wait has
    // all of v. The other selection is a part of v.
    // CHECK-LABEL: simulation.func @branch(
    // CHECK: simulation.ref.dyn_extract %arg1
    // CHECK: %[[F:.*]] = simulation.ref.dyn_extract %arg3
    // CHECK: simulation.suspend.any %arg2, %[[F]], %arg1 edges [0, 0, 0]
    simulation.func @branch(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 17 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 18 : i64},
        %w: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 19 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 9 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %f = simulation.ref.dyn_extract %w from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %g = simulation.ref.load %f : !simulation.ref<!logic> -> !logic
      %yes = simulation.logic.is_true %g : !logic
      cf.cond_br %yes, ^then, ^done
    ^then:
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      cf.br ^done
    ^done:
      simulation.suspend.any %v, %index, %w edges [0, 0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i32>, !simulation.ref<!vector>
    }
  }
}
