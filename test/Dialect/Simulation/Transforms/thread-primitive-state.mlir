// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s

// IEEE 1800-2023 4.9.6, 29.3.4, 29.5. The state of a sequential UDP changes only
// when an input changes. A wait may leave out bits that no input reads only if
// the process is known to follow that rule.
!logic = !simulation.logic<1>
module {
  simulation.design @states {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i4 design
    simulation.storage.decl 1 in 0 : i2 design
    simulation.net.decl 0 in 0 : !logic design
    simulation.driver.decl 0 in 0 drives 0 : !logic design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.counts"
    simulation.net.decl 1 in 0 : !logic design
    simulation.driver.decl 1 in 0 drives 1 : !logic design
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.carried"
    simulation.net.decl 2 in 0 : !logic design
    simulation.driver.decl 2 in 0 drives 2 : !logic design
    simulation.code_unit.decl 3 in 0 continuous hierarchy "top.driver"
    simulation.net.decl 3 in 0 : !logic design
    simulation.driver.decl 3 in 0 drives 3 : !logic design
    simulation.code_unit.decl 4 in 0 continuous hierarchy "top.unmarked"

    // Every change of v is an event, also one of v[1], which is not read: the
    // state then changes (29.5). Nothing says otherwise, so the wait stays.
    // CHECK-LABEL: simulation.func @counts(
    // CHECK: simulation.suspend.change %arg1 to
    simulation.func @counts(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i2> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !simulation.driver<!logic> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "step"} {
      %zero = arith.constant false
      cf.br ^run(%zero : i1)
    ^run(%old: i1):
      %f = simulation.ref.extract %v from 0 : !simulation.ref<i4> -> !simulation.ref<i1>
      %a = simulation.ref.load %f : !simulation.ref<i1> -> i1
      %one = arith.constant true
      %flip = arith.xori %old, %one : i1
      %new = arith.andi %a, %flip : i1
      %value = simulation.logic.from_bits %new : i1 -> !logic
      simulation.driver.drive %y = %value : !simulation.driver<!logic>, !logic
      simulation.suspend.change %v to ^run(%new : i1) : !simulation.ref<i4>
    }

    // This one compares its inputs with those of the last run.
    // CHECK-LABEL: simulation.func @carried(
    // CHECK: %[[E:.*]] = simulation.ref.dyn_extract %arg1
    // CHECK: %[[F:.*]] = simulation.ref.extract %arg1 from 1
    // CHECK: %[[NOW:.*]] = arith.xori
    // CHECK: %[[NEW:.*]] = arith.select
    // CHECK: simulation.suspend.any %arg2, %[[E]], %[[F]], %[[NOW]], %[[NEW]] edges [0, 0, 0]
    simulation.func @carried(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i2> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !simulation.driver<!logic> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "step", simulation.state_follows_inputs} {
      %zero = arith.constant false
      cf.br ^run(%zero, %zero : i1, i1)
    ^run(%last: i1, %old: i1):
      %i = simulation.ref.load %index : !simulation.ref<i2> -> i2
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<i4>, i2) -> !simulation.ref<i1>
      %a = simulation.ref.load %e : !simulation.ref<i1> -> i1
      %f = simulation.ref.extract %v from 1 : !simulation.ref<i4> -> !simulation.ref<i1>
      %b = simulation.ref.load %f : !simulation.ref<i1> -> i1
      %now = arith.xori %a, %b : i1
      %differs = arith.xori %now, %last : i1
      %moved = arith.xori %old, %a : i1
      %new = arith.select %differs, %moved, %old : i1
      %value = simulation.logic.from_bits %new : i1 -> !logic
      simulation.driver.drive %y = %value : !simulation.driver<!logic>, !logic
      simulation.suspend.any %v, %index, %now, %new edges [0, 0] to ^run : !simulation.ref<i4>, !simulation.ref<i2>, i1, i1
    }

    // The driver of an output without a delay holds the state.
    // CHECK-LABEL: simulation.func @driver(
    // CHECK: %[[E:.*]] = simulation.ref.dyn_extract %arg1
    // CHECK: %[[F:.*]] = simulation.ref.extract %arg1 from 1
    // CHECK: simulation.suspend.any %arg2, %[[E]], %[[F]] edges [0, 0, 0]
    simulation.func @driver(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i2> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !simulation.driver<!logic> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 3 : i64}> attributes {schedule.primitive_name = "step", simulation.state_follows_inputs} {
      cf.br ^run
    ^run:
      %i = simulation.ref.load %index : !simulation.ref<i2> -> i2
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<i4>, i2) -> !simulation.ref<i1>
      %a = simulation.ref.load %e : !simulation.ref<i1> -> i1
      %f = simulation.ref.extract %v from 1 : !simulation.ref<i4> -> !simulation.ref<i1>
      %b = simulation.ref.load %f : !simulation.ref<i1> -> i1
      %old = simulation.driver.read %y : !simulation.driver<!logic> -> !logic
      %start = simulation.driver.drive_changed %y = %old : !simulation.driver<!logic>, !logic
      %either = arith.ori %a, %b : i1
      %value = simulation.logic.from_bits %either : i1 -> !logic
      simulation.driver.drive %y = %value : !simulation.driver<!logic>, !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^run : !simulation.ref<i4>, !simulation.ref<i2>
    }

    // The same without a promise about the state.
    // CHECK-LABEL: simulation.func @unmarked(
    // CHECK: simulation.suspend.any %arg1, %arg2 edges [0, 0]
    simulation.func @unmarked(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<i4> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i2> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %y: !simulation.driver<!logic> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> attributes {schedule.primitive_name = "step"} {
      cf.br ^run
    ^run:
      %i = simulation.ref.load %index : !simulation.ref<i2> -> i2
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<i4>, i2) -> !simulation.ref<i1>
      %a = simulation.ref.load %e : !simulation.ref<i1> -> i1
      %f = simulation.ref.extract %v from 1 : !simulation.ref<i4> -> !simulation.ref<i1>
      %b = simulation.ref.load %f : !simulation.ref<i1> -> i1
      %old = simulation.driver.read %y : !simulation.driver<!logic> -> !logic
      %start = simulation.driver.drive_changed %y = %old : !simulation.driver<!logic>, !logic
      %either = arith.ori %a, %b : i1
      %value = simulation.logic.from_bits %either : i1 -> !logic
      simulation.driver.drive %y = %value : !simulation.driver<!logic>, !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^run : !simulation.ref<i4>, !simulation.ref<i2>
    }
  }
}
