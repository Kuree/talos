// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// A monitor reports each process whose random state it reads, in the function
// that reads it. The state is no value that follows the time: another time step
// is no reason to evaluate the list again (IEEE 1800-2023 18.13.4, 21.2.3).

!ctx = !simulation.context
!proc = !simulation.process
!run = !simulation.observer<i1>

module {
  simulation.design @random {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.process design
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "reads" <{internal}>
    simulation.code_unit.decl 3 in 0 function hierarchy "state"

    // CHECK-LABEL: simulation.func private @monitor
    // CHECK-NOT: simulation.monitor.read time
    // CHECK: %[[P:.*]] = simulation.ref.load
    // CHECK-NEXT: simulation.monitor.read random %[[P]] : !simulation.process
    // CHECK-NEXT: simulation.process.random_state %[[P]]
    // CHECK-NOT: simulation.monitor.read
    // CHECK: simulation.monitor.changed
    simulation.func private @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %p: !simulation.ref<!proc> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      %process = simulation.ref.load %p : !simulation.ref<!proc> -> !proc
      %state, %increment = simulation.process.random_state %process
      %other = simulation.call @state(%ctx, %process) : (!ctx, !proc) -> i64
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values(%p : !simulation.ref<!proc>) captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 2 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    // CHECK-LABEL: simulation.func private @state
    // CHECK-SAME: %[[Q:[a-z0-9]+]]: !simulation.process
    // CHECK: simulation.monitor.read random %[[Q]] : !simulation.process
    // CHECK-NEXT: simulation.process.random_state %[[Q]]
    simulation.func private @state(%ctx: !ctx {simulation.capture_kind = 0 : i32}, %p: !proc {simulation.capture_kind = 1 : i32})
        -> i64 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %state, %increment = simulation.process.random_state %p
      simulation.return %state : i64
    }
  }
}
