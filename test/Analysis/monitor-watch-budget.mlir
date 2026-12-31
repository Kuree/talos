// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(test-talos-monitor-watch))' -o /dev/null 2>&1 | FileCheck %s

// Either monitor fits in the clock loop. Together their comparisons would
// exceed the design's bound, so the second needs ordinary publications.
// CHECK: @first: watched
// CHECK: @second: subscribed
// CHECK: @read: observer

module {
  simulation.design @d {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i4096 design
    simulation.storage.decl 1 in 0 : i4096 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "first"
    simulation.code_unit.decl 2 in 0 fork hierarchy "second"
    simulation.code_unit.decl 3 in 0 observer hierarchy "read"

    simulation.func private @first(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i4096> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 1 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
      cf.br ^loop
    ^loop:
      %v = simulation.ref.load %a : !simulation.ref<i4096> -> i4096
      %o = simulation.observer.bind @read values(%a, %a : !simulation.ref<i4096>, !simulation.ref<i4096>) captures 1 : !simulation.observer<i4096>
      simulation.suspend.observe %o, %v conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !simulation.observer<i4096>, i4096
    }

    simulation.func private @second(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i4096> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 13 : i32, home_region = 16 : i32}> attributes {simulation.persistent_monitor} {
      cf.br ^loop
    ^loop:
      %v = simulation.ref.load %a : !simulation.ref<i4096> -> i4096
      %o = simulation.observer.bind @read values(%a, %a : !simulation.ref<i4096>, !simulation.ref<i4096>) captures 1 : !simulation.observer<i4096>
      simulation.suspend.observe %o, %v conditions 0 edges [0] indices [-1] to ^loop <{resume_region = 16 : i32}> : !simulation.observer<i4096>, i4096
    }

    simulation.func private @read(%ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %a: !simulation.ref<i4096> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i4096
        <{code_unit_id = 3 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> attributes {schedule.observer_four_state = false, schedule.observer_width = 4096 : i32, simulation.observer_result = 1 : i32} {
      %v = simulation.ref.load %a : !simulation.ref<i4096> -> i4096
      simulation.return %v : i4096
    }
  }
}
