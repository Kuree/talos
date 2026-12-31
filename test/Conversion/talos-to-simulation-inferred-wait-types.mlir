// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-prepare-unit-lowering,simulation.design(simulation.func(talos-sim-lower-unit)))' | FileCheck %s

// Bind source plans in the waiting function, including parts whose reads
// have been folded away (9.2.2.2.1, 9.4.2.2).
!wide = !simulation.packed_array<129 : 0 x !simulation.logic<1>>
!pair = !simulation.packed_struct<[
  #simulation.field<name = "hi", type = i64, ordinal = 0, packedOffset = 8>,
  #simulation.field<name = "lo", type = i8, ordinal = 1, packedOffset = 0>]>
!choice = !simulation.packed_union<fields = [
  #simulation.field<name = "bits", type = !simulation.packed_array<129 : 0 x i1>, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "raw", type = !wide, ordinal = 1, packedOffset = 0>], isTagged = false>
!record = !simulation.unpacked_struct<[
  #simulation.field<name = "flag", type = i1, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "data", type = !simulation.unpacked_array<0 : 1 x !wide>, ordinal = 1, packedOffset = 0>]>
!overlay = !simulation.unpacked_union<fields = [
  #simulation.field<name = "b", type = i8, ordinal = 0, packedOffset = 0>,
  #simulation.field<name = "p", type = !pair, ordinal = 1, packedOffset = 0>], isTagged = false>
!r = !simulation.queue<f64, 0>
!s = !simulation.dynamic_array<f32>
!d = !simulation.dynamic_array<!wide>
!q = !simulation.queue<!pair, 0>
!m = !simulation.assoc_array<!simulation.string, i8, false, false>
#first = #simulation.argument_binding<path = "a", argument = 1, kind = direct, copyOut = false>
#second = #simulation.argument_binding<path = "b", argument = 2, kind = direct, copyOut = false>
#third = #simulation.argument_binding<path = "c", argument = 3, kind = direct, copyOut = false>

module {
  simulation.design @types {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !d design
    simulation.storage.decl 1 in 0 : !q design
    simulation.storage.decl 2 in 0 : !m design
    simulation.storage.decl 3 in 0 : !record design
    simulation.storage.decl 4 in 0 : !overlay design
    simulation.storage.decl 5 in 0 : !choice design
    simulation.storage.decl 6 in 0 : !r design
    simulation.storage.decl 7 in 0 : !s design
    simulation.code_unit.decl 4 in 0 always_comb hierarchy "top.reals"
    simulation.code_unit.decl 1 in 0 always_comb hierarchy "top.elements"
    simulation.code_unit.decl 2 in 0 always_latch hierarchy "top.fields"
    simulation.code_unit.decl 3 in 0 always hierarchy "top.star"

    // A real uses its entire bit representation, as does a shortreal.
    // CHECK-LABEL: simulation.func @reals(
    // CHECK: simulation.managed.watch element %arg1 element [0, 0, 64, 2, 0, 64]
    // CHECK: simulation.managed.watch element %arg2 element [3, 0, 32]
    // CHECK: simulation.suspend.any
    simulation.func @reals(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!r> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 6 : i64},
        %b: !simulation.ref<!s> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 7 : i64})
        <{code_unit_id = 4 : i64, entry_kind = 4 : i32}> attributes {
      simulation.bindings = [#first, #second],
      simulation.inferred_wait = [
        #simulation.wait_name<root = "a", part = <parts = [0, 64, 0, 9223372036854775807], keys = [0]>, use = "value", source = loc(unknown)>,
        #simulation.wait_name<root = "a", part = <parts = [0, 64, 0, 9223372036854775807], keys = [2]>, use = "value", source = loc(unknown)>,
        #simulation.wait_name<root = "b", part = <parts = [0, 64, 0, 9223372036854775807], keys = [3]>, use = "value", source = loc(unknown)>]
    } {
      talos.sv.statement.empty <{node_id = 6 : i64}> {}
      simulation.return
    }

    // A single watch per variable, even across the word boundaries.
    // CHECK-LABEL: simulation.func @elements(
    // CHECK: simulation.managed.watch element %arg1 element [0, 63, 66, 2, 128, 2]
    // CHECK: simulation.managed.watch element %arg2 element [1, 8, 64]
    // CHECK: simulation.managed.watch element %arg3 element [1, 0, 8, 97]
    // CHECK: simulation.suspend.any
    simulation.func @elements(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!d> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %b: !simulation.ref<!q> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %c: !simulation.ref<!m> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 4 : i32}> attributes {
      simulation.bindings = [#first, #second, #third],
      simulation.inferred_wait = [
        #simulation.wait_name<root = "a", part = <parts = [0, 64, 128, 2], keys = [2]>, use = "value", source = loc(unknown)>,
        #simulation.wait_name<root = "a", part = <parts = [0, 64, 63, 66], keys = [0]>, use = "value", source = loc(unknown)>,
        #simulation.wait_name<root = "b", part = <parts = [0, 64, 8, 64], keys = [1]>, use = "value", source = loc(unknown)>,
        #simulation.wait_name<root = "c", part = <parts = [0, 64, 0, 8], keys = ["a"]>, use = "value", source = loc(unknown)>]
    } {
      talos.sv.statement.empty <{node_id = 1 : i64}> {}
      simulation.return
    }

    // CHECK-LABEL: simulation.func @fields(
    // CHECK: simulation.ref.subelement %arg1{{\[\[}}1, 0]]
    // CHECK: simulation.ref.extract {{.*}} from 64
    // CHECK: simulation.ref.subelement %arg2{{\[\[}}0]]
    // CHECK: simulation.suspend.any
    simulation.func @fields(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!record> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %b: !simulation.ref<!overlay> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 6 : i32}> attributes {
      simulation.bindings = [#first, #second],
      simulation.inferred_wait = [
        #simulation.wait_name<root = "a", part = <parts = [65, 65]>, use = "value", source = loc(unknown)>,
        #simulation.wait_name<root = "b", part = <parts = [0, 8]>, use = "value", source = loc(unknown)>]
    } {
      talos.sv.statement.empty <{node_id = 2 : i64}> {}
      simulation.return
    }

    // The two arms use different comparisons on the same storage (7.3.1).
    // CHECK-LABEL: simulation.func @star(
    // CHECK: %[[RAW:.*]] = simulation.ref.extract %arg1 from 0
    // CHECK: %[[BITS:.*]] = simulation.ref.extract %arg1 from 65
    // CHECK: simulation.suspend.any %[[RAW]], %[[BITS]] edges [0, 4]
    simulation.func @star(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<!choice> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 5 : i64})
        <{code_unit_id = 3 : i64, entry_kind = 3 : i32}> attributes {simulation.bindings = [#first]} {
      talos.sv.statement.timed <{node_id = 3 : i64}> {
        talos.sv.timing.implicit_event <{node_id = 4 : i64}> attributes {
          simulation.inferred_wait = [
            #simulation.wait_name<root = "a", part = <parts = [0, 8]>, use = "value", source = loc(unknown)>,
            #simulation.wait_name<root = "a", part = <parts = [65, -65]>, use = "value", source = loc(unknown)>]
        } {}
        talos.sv.statement.empty <{node_id = 5 : i64}> {}
      }
      simulation.return
    }
  }
}
