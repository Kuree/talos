// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.3, 25.9: virtual-interface target exclusions belong to
// the wait that selects them. Another monitor that reads one of those signals
// through a function still names it in its own observer.

!ctx = !simulation.context
!int = !simulation.ref<i32>
!run = !simulation.observer<i1>

module {
  simulation.design @per_wait {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "first" <{internal}>
    simulation.code_unit.decl 2 in 0 fork hierarchy "second" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "reads" <{internal}>
    simulation.code_unit.decl 4 in 0 function hierarchy "read_y"
    simulation.code_unit.decl 5 in 0 function hierarchy "shared"

    // CHECK-LABEL: simulation.func private @first
    // CHECK: simulation.monitor.read signal
    // CHECK: simulation.observer.bind @reads values(%{{.*}} : !simulation.ref<i32>) captures 0
    // CHECK: simulation.observer.bind @reads values(%{{.*}}, %{{.*}} : !simulation.ref<i32>, !simulation.ref<i32>) captures 0
    simulation.func private @first(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      %y = simulation.context.storage %ctx[1] : !int
      %z = simulation.context.storage %ctx[2] : !int
      %v = simulation.ref.load %y : !int -> i32
      %s = simulation.call @shared(%ctx) : (!ctx) -> i32
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%x : !int) captures 0 : !run
      %two = simulation.observer.bind @reads values(%y, %z : !int, !int) captures 0 : !run
      simulation.suspend.observe %one, %two, %false, %false conditions 0 edges [0, 0] indices [-1, -1] to ^wait <{resume_region = 16 : i32}> : !run, !run, i1, i1
    }

    // CHECK-LABEL: simulation.func private @second
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.monitor.read
    // CHECK-DAG: %[[Y:.*]] = simulation.context.storage %{{.*}}[1]
    // CHECK-DAG: %[[Z:.*]] = simulation.context.storage %{{.*}}[2]
    // CHECK: simulation.observer.bind @reads values(%[[X]], %[[Y]], %[[Z]] : !simulation.ref<i32>, !simulation.ref<i32>, !simulation.ref<i32>) captures 0
    simulation.func private @second(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      %a = simulation.ref.load %x : !int -> i32
      %b = simulation.call @read_y(%ctx) : (!ctx) -> i32
      %c = simulation.call @shared(%ctx) : (!ctx) -> i32
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%x : !int) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    // CHECK-LABEL: simulation.func private @read_y
    // CHECK-NOT: simulation.monitor.read
    simulation.func private @read_y(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %y = simulation.context.storage %ctx[1] : !int
      %b = simulation.ref.load %y : !int -> i32
      simulation.return %b : i32
    }

    // CHECK-LABEL: simulation.func private @shared
    // CHECK: simulation.monitor.read signal
    // CHECK-NEXT: simulation.ref.load
    simulation.func private @shared(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %z = simulation.context.storage %ctx[2] : !int
      %b = simulation.ref.load %z : !int -> i32
      simulation.return %b : i32
    }
  }
}
