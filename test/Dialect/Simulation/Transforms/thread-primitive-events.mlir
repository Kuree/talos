// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.2.1. Only the implicit wait that repeats an
// evaluation can be inferred from its reads. Other events keep their triggers.
!word = !simulation.ref<i8>
!bit = !simulation.ref<i1>
module {
  simulation.design @events {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.edge"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.twice"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.exit"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "top.state"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "top.store"

    // A posedge of v tests bit zero even when the body reads bit one.
    // CHECK-LABEL: simulation.func @edge(
    // CHECK: simulation.suspend.any %arg1, %arg2 edges [1, 0]
    simulation.func @edge(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %w: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "and"} {
      cf.br ^evaluate
    ^evaluate:
      %a = simulation.ref.extract %v from 1 : !word -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      simulation.suspend.any %v, %w edges [1, 0] to ^evaluate : !word, !word
    }

    // The second wait may be a separate event control even if it repeats.
    // CHECK-LABEL: simulation.func @twice(
    // CHECK: simulation.suspend.change %arg1 to
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @twice(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "buf"} {
      simulation.suspend.change %v to ^second : !word
    ^second:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      simulation.suspend.change %v to ^second : !word
    }

    // The next event may end the process without reading the selected bit.
    // CHECK-LABEL: simulation.func @exit(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @exit(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> attributes {schedule.primitive_name = "buf"} {
      %yes = arith.constant true
      cf.br ^evaluate(%yes : i1)
    ^evaluate(%again: i1):
      cf.cond_br %again, ^body, ^exit
    ^body:
      %a = simulation.ref.extract %v from 0 : !word -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      simulation.suspend.change %v to ^evaluate(%d : i1) : !word
    ^exit:
      simulation.return
    }

    // The next evaluation reads a different bit. Preserve the continuation
    // operand after the watch list.
    // CHECK-LABEL: simulation.func @state(
    // CHECK: %[[NEXT:.*]] = arith.xori
    // CHECK: simulation.suspend.any %arg1, %[[NEXT]] edges [0] to
    simulation.func @state(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> attributes {schedule.primitive_name = "my_udp"} {
      %zero = arith.constant 0 : i32
      cf.br ^loop(%zero : i32)
    ^loop(%i: i32):
      %a = simulation.ref.dyn_extract %v from %i : (!word, i32) -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      %one = arith.constant 1 : i32
      %next = arith.xori %i, %one : i32
      simulation.suspend.any %v, %next edges [0] to ^loop : !word, i32
    }

    // The index changes before the wait is armed. Reads on both sides of
    // the store must be covered.
    // CHECK-LABEL: simulation.func @store(
    // CHECK: simulation.suspend.any %arg2, %arg1 edges [0, 0]
    simulation.func @store(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !word {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> attributes {schedule.primitive_name = "xor"} {
      cf.br ^loop
    ^loop:
      %i = simulation.ref.load %index : !word -> i8
      %a = simulation.ref.dyn_extract %v from %i : (!word, i8) -> !bit
      %d = simulation.ref.load %a : !bit -> i1
      %one = arith.constant 1 : i8
      %next = arith.addi %i, %one : i8
      simulation.ref.store %next to %index : i8, !word
      %j = simulation.ref.load %index : !word -> i8
      %b = simulation.ref.dyn_extract %v from %j : (!word, i8) -> !bit
      %e = simulation.ref.load %b : !bit -> i1
      simulation.suspend.any %index, %v edges [0, 0] to ^loop : !word, !word
    }
  }
}
