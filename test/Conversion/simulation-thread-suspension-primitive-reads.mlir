// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 28.4, 28.7: the output of a primitive follows each of its
// inputs. An expression at a terminal can have branches, so its reads are in
// several blocks, and the wait keeps all of them.

!bit = !simulation.logic<1>
!four = !simulation.logic<4>

module {
  simulation.design @primitives {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !four design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.storage.decl 4 in 0 : !bit design
    simulation.net.decl 0 in 0 : !four design
    simulation.net.decl 1 in 0 : !bit design
    simulation.net.decl 2 in 0 : !bit design
    simulation.driver.decl 0 in 0 drives 2 : !bit design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.mos_data"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.nets"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.one_vector"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "top.unread"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "top.dynamic"

    // The value of the data terminal is a conditional. The gate waits for the
    // variable that it reads in an earlier block too.
    // CHECK-LABEL: simulation.func private @mos_data(
    // CHECK: simulation.suspend.any %arg1, %arg2 edges [0, 0]
    simulation.func private @mos_data(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %data: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %en: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %out: !simulation.driver<!bit> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 1 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "nmos"} {
      %z = simulation.logic.constant true, true : !bit
      %zero = simulation.logic.constant false, false : !bit
      cf.br ^evaluate
    ^evaluate:
      %d = simulation.ref.load %data : !simulation.ref<i1> -> i1
      cf.cond_br %d, ^merge(%zero : !bit), ^merge(%z : !bit)
    ^merge(%value: !bit):
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      %on = simulation.logic.from_bits %e : i1 -> !bit
      %result = simulation.logic.mux %on ? %value : %z : (!bit, !bit, !bit) -> !bit
      simulation.driver.drive %out = %result : !simulation.driver<!bit>, !bit
      simulation.suspend.any %data, %en edges [0, 0] to ^evaluate : !simulation.ref<i1>, !simulation.ref<i1>
    }

    // A bit that is selected in one branch only is no value at the wait, which
    // keeps the net.
    // CHECK-LABEL: simulation.func private @nets(
    // CHECK: %[[SELECT:.*]] = simulation.net.extract %arg1 from 2
    // CHECK: simulation.suspend.any %[[SELECT]], %arg1, %arg2 edges [0, 0, 0]
    simulation.func private @nets(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %data: !simulation.net<!four> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %en: !simulation.net<!bit> {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64},
        %out: !simulation.driver<!bit> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "and"} {
      %x = simulation.logic.constant false, true : !bit
      cf.br ^evaluate
    ^evaluate:
      %select = simulation.net.extract %data from 2 : !simulation.net<!four> -> !simulation.net<!bit>
      %d = simulation.net.read %select : !simulation.net<!bit> -> !bit
      %true = simulation.logic.is_true %d : !bit
      cf.cond_br %true, ^then, ^merge(%x : !bit)
    ^then:
      %other = simulation.net.extract %data from 3 : !simulation.net<!four> -> !simulation.net<!bit>
      %o = simulation.net.read %other : !simulation.net<!bit> -> !bit
      cf.br ^merge(%o : !bit)
    ^merge(%value: !bit):
      %e = simulation.net.read %en : !simulation.net<!bit> -> !bit
      %result = simulation.logic.binary and %value, %e : !bit
      simulation.driver.drive %out = %result : !simulation.driver<!bit>, !bit
      simulation.suspend.any %data, %en edges [0, 0] to ^evaluate : !simulation.net<!four>, !simulation.net<!bit>
    }

    // Two bits of one variable, read in two blocks.
    // CHECK-LABEL: simulation.func private @one_vector(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func private @one_vector(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!four> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %out: !simulation.driver<!bit> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "xor"} {
      cf.br ^evaluate
    ^evaluate:
      %select = simulation.ref.extract %v from 0 : !simulation.ref<!four> -> !simulation.ref<!bit>
      %c = simulation.ref.load %select : !simulation.ref<!bit> -> !bit
      %true = simulation.logic.is_true %c : !bit
      cf.cond_br %true, ^merge(%c : !bit), ^merge(%c : !bit)
    ^merge(%value: !bit):
      %data = simulation.ref.extract %v from 1 : !simulation.ref<!four> -> !simulation.ref<!bit>
      %d = simulation.ref.load %data : !simulation.ref<!bit> -> !bit
      %result = simulation.logic.binary xor %value, %d : !bit
      simulation.driver.drive %out = %result : !simulation.driver<!bit>, !bit
      simulation.suspend.change %v to ^evaluate : !simulation.ref<!four>
    }

    // A gate in an array watches only its bit of a vector, and a variable without
    // a visible read stays in the wait.
    // CHECK-LABEL: simulation.func private @unread(
    // CHECK: %[[BIT:.*]] = simulation.ref.extract %arg1 from 1
    // CHECK: simulation.suspend.any %[[BIT]], %arg2 edges [0, 0]
    simulation.func private @unread(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!four> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %w: !simulation.ref<!bit> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 4 : i64},
        %out: !simulation.driver<!bit> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 4 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^evaluate
    ^evaluate:
      %select = simulation.ref.extract %v from 1 : !simulation.ref<!four> -> !simulation.ref<!bit>
      %d = simulation.ref.load %select : !simulation.ref<!bit> -> !bit
      simulation.driver.drive %out = %d : !simulation.driver<!bit>, !bit
      simulation.suspend.any %v, %w edges [0, 0] to ^evaluate : !simulation.ref<!four>, !simulation.ref<!bit>
    }

    // A variable index in one branch.
    // CHECK-LABEL: simulation.func private @dynamic(
    // CHECK: simulation.suspend.any %arg3, %arg2, %arg1 edges [0, 0, 0]
    simulation.func private @dynamic(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!four> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64},
        %i: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64},
        %en: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %out: !simulation.driver<!bit> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 5 : i64, entry_kind = 7 : i32}> attributes {schedule.primitive_name = "buf"} {
      %z = simulation.logic.constant true, true : !bit
      cf.br ^evaluate
    ^evaluate:
      %e = simulation.ref.load %en : !simulation.ref<i1> -> i1
      cf.cond_br %e, ^then, ^merge(%z : !bit)
    ^then:
      %n = simulation.ref.load %i : !simulation.ref<i32> -> i32
      %select = simulation.ref.dyn_extract %v from %n : (!simulation.ref<!four>, i32) -> !simulation.ref<!bit>
      %d = simulation.ref.load %select : !simulation.ref<!bit> -> !bit
      cf.br ^merge(%d : !bit)
    ^merge(%value: !bit):
      simulation.driver.drive %out = %value : !simulation.driver<!bit>, !bit
      simulation.suspend.any %v, %i, %en edges [0, 0, 0] to ^evaluate : !simulation.ref<!four>, !simulation.ref<i32>, !simulation.ref<i1>
    }
  }
}
