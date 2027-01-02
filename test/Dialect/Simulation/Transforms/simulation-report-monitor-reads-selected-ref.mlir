// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.3: selecting between non-local references using a
// condition loaded from a local automatic variable must still report the
// dynamic signal read, not mistake the selected reference for own storage.

!ctx = !simulation.context
!int = !simulation.ref<i32>
!bit = !simulation.ref<i1>
!run = !simulation.observer<i1>

module {
  simulation.design @selected_monitor_read {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>

    // CHECK-LABEL: simulation.func private @monitor
    // CHECK: %[[SEL:.*]] = arith.select
    // CHECK: simulation.monitor.read signal %[[SEL]] : !simulation.ref<i32>
    // CHECK-NEXT: simulation.ref.load %[[SEL]] : !simulation.ref<i32> -> i32
    simulation.func private @monitor(
        %ctx: !ctx {simulation.capture_kind = 0 : i32},
        %dyn: !int {simulation.capture_kind = 1 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %localCond = simulation.ref.alloc %false : i1 -> !bit
      cf.br ^wait
    ^wait:
      %y = simulation.context.storage %ctx[1] : !int
      %cond = simulation.ref.load %localCond : !bit -> i1
      %sel = arith.select %cond, %dyn, %y : !int
      %v = simulation.ref.load %sel : !int -> i32
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%x : !int) captures 0 : !run
      %two = simulation.observer.bind @reads values(%y : !int) captures 0 : !run
      simulation.suspend.observe %one, %two, %false, %false conditions 0 edges [0, 0] indices [-1, -1] to ^wait <{resume_region = 16 : i32}> : !run, !run, i1, i1
    }

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 2 : i64}> {
      %true = arith.constant true
      simulation.return %true : i1
    }
  }
}
