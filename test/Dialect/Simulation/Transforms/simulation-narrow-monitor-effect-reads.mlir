// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-narrow-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.3: how often a $monitor evaluates an argument with an
// effect can be seen, and it evaluates all its arguments together. What such a
// monitor watches is therefore the same at each optimization level, also for its
// other arguments. A monitor without such an argument watches less.

!ctx = !simulation.context
!two = !simulation.ref<i32>

module {
  simulation.design @narrow {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 fork hierarchy "reads" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "effect" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "plain" <{internal}>
    simulation.code_unit.decl 5 in 0 function hierarchy "logs"

    // CHECK-LABEL: simulation.func private @monitor
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    simulation.func private @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %bit = arith.constant false
      cf.br ^wait
    ^wait:
      // CHECK: simulation.observer.bind @effect values(%[[X]], %[[X]] :
      // CHECK: simulation.observer.bind @plain values(%[[X]], %[[X]] :
      %a = simulation.observer.bind @effect values(%x, %x : !two, !two) captures 1 : !simulation.observer<i1>
      %b = simulation.observer.bind @plain values(%x, %x : !two, !two) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %a, %b, %bit, %bit conditions 0 edges [0, 0] indices [-1, -1] to ^wait <{resume_region = 16 : i32}> : !simulation.observer<i1>, !simulation.observer<i1>, i1, i1
    }

    // CHECK-LABEL: simulation.func private @reads
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %bit = arith.constant false
      cf.br ^wait
    ^wait:
      // CHECK: %[[BIT:.*]] = simulation.ref.extract %[[X]] from 2 : !simulation.ref<i32> -> !simulation.ref<i1>
      // CHECK: simulation.observer.bind @plain values(%[[X]], %[[BIT]] :
      %a = simulation.observer.bind @plain values(%x, %x : !two, !two) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %a, %bit conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !simulation.observer<i1>, i1
    }

    simulation.func private @effect(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_has_effects, simulation.observer_result = 1 : i32} {
      %part = simulation.ref.extract %x from 2 : !two -> !simulation.ref<i1>
      %bit = simulation.ref.load %part : !simulation.ref<i1> -> i1
      %r = simulation.call @logs(%ctx, %bit) : (!ctx, i1) -> i1
      simulation.return %r : i1
    }

    simulation.func private @plain(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %part = simulation.ref.extract %x from 2 : !two -> !simulation.ref<i1>
      %bit = simulation.ref.load %part : !simulation.ref<i1> -> i1
      simulation.return %bit : i1
    }

    simulation.func private @logs(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: i1 {simulation.capture_kind = 1 : i32})
        -> i1 <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %d = arith.constant 1 : i32
      simulation.display %ctx to %d(%v) newline = true radix = <decimal> flags = [0] : i1
      simulation.return %v : i1
    }
  }
}
