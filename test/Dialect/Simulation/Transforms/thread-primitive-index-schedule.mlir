// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension{eval-schedule=true})))' | FileCheck %s --check-prefix=EVAL
// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(simulation.func(talos-sim-thread-suspension)))' | FileCheck %s --check-prefix=OTHER

// IEEE 1800-2023 4.9.6, 11.5.1-3, 28.4. The eval schedule runs a gate
// without a delay itself, so that gate waits for the whole vector: a visit
// costs less than to follow the index. A gate with a delay, and each gate
// without that schedule, waits for the element that it has selected.
!logic = !simulation.logic<1>
!vector = !simulation.logic<200>
module {
  simulation.design @gates {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !vector design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.net.decl 0 in 0 : !logic design
    simulation.driver.decl 0 in 0 drives 0 : !logic design
    simulation.code_unit.decl 1 in 0 continuous hierarchy "top.immediate"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "top.delayed"

    // EVAL-LABEL: simulation.func @immediate(
    // EVAL: simulation.suspend.any %arg2, %arg1 edges [0, 0]
    // OTHER-LABEL: simulation.func @immediate(
    // OTHER: %[[E:.*]] = simulation.ref.dyn_extract %arg1
    // OTHER: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @immediate(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %out: !simulation.driver<!logic> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 1 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      simulation.driver.drive %out = %d : !simulation.driver<!logic>, !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i32>
    }

    // EVAL-LABEL: simulation.func @delayed(
    // EVAL: %[[E:.*]] = simulation.ref.dyn_extract %arg1
    // EVAL: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    // OTHER-LABEL: simulation.func @delayed(
    // OTHER: %[[E:.*]] = simulation.ref.dyn_extract %arg1
    // OTHER: simulation.suspend.any %arg2, %[[E]] edges [0, 0]
    simulation.func @delayed(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %v: !simulation.ref<!vector> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %index: !simulation.ref<i32> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %out: !simulation.driver<!logic> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 7 : i32, code_unit_id = 2 : i64}> attributes {schedule.primitive_name = "buf"} {
      cf.br ^visit
    ^visit:
      %i = simulation.ref.load %index : !simulation.ref<i32> -> i32
      %e = simulation.ref.dyn_extract %v from %i : (!simulation.ref<!vector>, i32) -> !simulation.ref<!logic>
      %d = simulation.ref.load %e : !simulation.ref<!logic> -> !logic
      %delay = simulation.time.constant 1
      simulation.driver.drive_inertial %out = %d after [%delay, %delay, %delay] site 1 : 0 vector = false : !simulation.driver<!logic>, !logic
      simulation.suspend.any %v, %index edges [0, 0] to ^visit : !simulation.ref<!vector>, !simulation.ref<i32>
    }
  }
}
