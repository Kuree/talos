// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(test-talos-monitor-watch))' -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor whose arguments read fixed ranges of static
// storage waits without a subscription, whether or not an argument also reads
// the time. One that reads an object or an event, or waits for any write,
// subscribes.

// CHECK: @fixed: watched
// CHECK: @object: subscribed
// CHECK: @any_write: subscribed
// CHECK: @wide: subscribed
// CHECK: @fixed_argument: argument
// CHECK: @time_argument: argument
// CHECK: @shared_argument: observer
// CHECK: @wide_argument: observer

module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i65536 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "fixed"
    simulation.code_unit.decl 2 in 0 fork hierarchy "object"
    simulation.code_unit.decl 3 in 0 fork hierarchy "any_write"
    simulation.code_unit.decl 4 in 0 fork hierarchy "wide"
    simulation.code_unit.decl 5 in 0 observer hierarchy "fixed_argument"
    simulation.code_unit.decl 6 in 0 observer hierarchy "time_argument"
    simulation.code_unit.decl 7 in 0 observer hierarchy "shared_argument"
    simulation.code_unit.decl 8 in 0 observer hierarchy "wide_argument"

    simulation.func private @fixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 1 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
      cf.br ^loop
    ^loop:
      %v = simulation.ref.load %a : !simulation.ref<i8> -> i8
      %t = simulation.time.now %ctx
      %value = simulation.observer.bind @fixed_argument values(%a, %a : !simulation.ref<i8>, !simulation.ref<i8>) captures 1 : !simulation.observer<i8>
      %time = simulation.observer.bind @time_argument values() captures 0 : !simulation.observer<i64>
      %shared = simulation.observer.bind @shared_argument values(%a, %a : !simulation.ref<i8>, !simulation.ref<i8>) captures 1 : !simulation.observer<i8>
      simulation.suspend.observe %value, %time, %shared, %v, %t, %v conditions 0 edges [0, 0, 0] indices [-1, -1, -1] to ^loop <{resume_region = 16 : i32}> : !simulation.observer<i8>, !simulation.observer<i64>, !simulation.observer<i8>, i8, i64, i8
    }

    simulation.func private @object(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %event: !simulation.event {simulation.capture_kind = 2 : i32})
        <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
      cf.br ^loop
    ^loop:
      %v = simulation.ref.load %a : !simulation.ref<i8> -> i8
      %shared = simulation.observer.bind @shared_argument values(%a, %a, %event : !simulation.ref<i8>, !simulation.ref<i8>, !simulation.event) captures 1 : !simulation.observer<i8>
      simulation.suspend.observe %shared, %v conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !simulation.observer<i8>, i8
    }

    simulation.func private @any_write(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 3 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
      cf.br ^loop
    ^loop:
      simulation.suspend.change %a to ^loop <{resume_region = 16 : i32}> : !simulation.ref<i8>
    }

    // The comparison at the end of a time slot is bounded.
    simulation.func private @wide(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i65536> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 4 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
      cf.br ^loop
    ^loop:
      %v = simulation.ref.load %a : !simulation.ref<i65536> -> i65536
      %value = simulation.observer.bind @wide_argument values(%a, %a : !simulation.ref<i65536>, !simulation.ref<i65536>) captures 1 : !simulation.observer<i65536>
      simulation.suspend.observe %value, %v conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !simulation.observer<i65536>, i65536
    }

    simulation.func private @fixed_argument(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i8
        <{code_unit_id = 5 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 8 : i32, simulation.observer_result = 1 : i32} {
      %v = simulation.ref.load %a : !simulation.ref<i8> -> i8
      simulation.return %v : i8
    }
    simulation.func private @time_argument(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i64
        <{code_unit_id = 6 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 64 : i32, simulation.observer_result = 1 : i32} {
      %t = simulation.time.now %ctx
      simulation.return %t : i64
    }
    simulation.func private @shared_argument(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i8> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i8
        <{code_unit_id = 7 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 8 : i32, simulation.observer_result = 1 : i32} {
      %v = simulation.ref.load %a : !simulation.ref<i8> -> i8
      simulation.return %v : i8
    }
    simulation.func private @wide_argument(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i65536> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i65536
        <{code_unit_id = 8 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 65536 : i32, simulation.observer_result = 1 : i32} {
      %v = simulation.ref.load %a : !simulation.ref<i65536> -> i65536
      simulation.return %v : i65536
    }
  }
}
