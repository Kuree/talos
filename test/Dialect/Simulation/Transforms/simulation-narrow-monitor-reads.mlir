// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-narrow-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor displays when the value of an argument
// differs from the one displayed last, so it watches the bits that the argument
// uses. The capture stays whole.

!ctx = !simulation.context
!two = !simulation.ref<i32>
!four = !simulation.net<!simulation.logic<32>>
!memory = !simulation.ref<!simulation.unpacked_array<0 : 3 x i32>>
!process = !simulation.process

module {
  simulation.design @narrow {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.net.decl 0 in 0 : !simulation.logic<32> design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 3 x i32> design
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 fork hierarchy "waiter" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "bit" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "part" <{internal}>
    simulation.code_unit.decl 5 in 0 observer hierarchy "element" <{internal}>
    simulation.code_unit.decl 6 in 0 observer hierarchy "whole" <{internal}>
    simulation.code_unit.decl 7 in 0 observer hierarchy "calls" <{internal}>
    simulation.code_unit.decl 8 in 0 function hierarchy "callee"

    // CHECK-LABEL: simulation.func private @monitor
    // CHECK-SAME: %[[TWO:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-SAME: %[[FOUR:[a-z0-9]+]]: !simulation.net
    // CHECK-SAME: %[[MEMORY:[a-z0-9]+]]: !simulation.ref<!simulation.unpacked_array
    simulation.func private @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %two: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %four: !four {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %memory: !memory {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %bit = arith.constant false
      %part = simulation.logic.constant 0 : i4, 0 : i4 : !simulation.logic<4>
      %byte = arith.constant 0 : i8
      %word = arith.constant 0 : i32
      cf.br ^wait
    ^wait:
      // CHECK: %[[BIT:.*]] = simulation.ref.extract %[[TWO]] from 12 : !simulation.ref<i32> -> !simulation.ref<i1>
      // CHECK: simulation.observer.bind @bit values(%[[TWO]], %[[BIT]] :
      %a = simulation.observer.bind @bit values(%two, %two : !two, !two) captures 1 : !simulation.observer<i1>
      // CHECK: %[[PART:.*]] = simulation.net.extract %[[FOUR]] from 8 : !simulation.net<!simulation.logic<32>> -> !simulation.net<!simulation.logic<4>>
      // CHECK: simulation.observer.bind @part values(%[[FOUR]], %[[PART]] :
      %b = simulation.observer.bind @part values(%four, %four : !four, !four) captures 1 : !simulation.observer<!simulation.logic<4>>
      // CHECK: %[[ELEMENT:.*]] = simulation.ref.subelement %[[MEMORY]]{{\[\[2\]\]}}
      // CHECK: %[[BYTE:.*]] = simulation.ref.extract %[[ELEMENT]] from 0 : !simulation.ref<i32> -> !simulation.ref<i8>
      // CHECK: simulation.observer.bind @element values(%[[MEMORY]], %[[BYTE]] :
      %c = simulation.observer.bind @element values(%memory, %memory : !memory, !memory) captures 1 : !simulation.observer<i8>
      // CHECK: simulation.observer.bind @whole values(%[[TWO]], %[[TWO]] :
      %d = simulation.observer.bind @whole values(%two, %two : !two, !two) captures 1 : !simulation.observer<i32>
      // The callee may read the rest of the variable, but nothing
      // reports a managed read. There is no dynamic dependency.
      // CHECK-NOT: simulation.observer.reads_begin
      simulation.observer.reads_begin %ctx
      %null = simulation.managed.watch.null
      // CHECK: simulation.observer.bind @calls values(%[[TWO]], %[[TWO]] :
      %e = simulation.observer.bind @calls values(%two, %two, %null : !two, !two, !simulation.managed_watch) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %a, %b, %c, %d, %e, %bit, %part, %byte, %word, %bit conditions 0 edges [0, 0, 0, 0, 0] indices [-1, -1, -1, -1, -1] to ^wait <{resume_region = 16 : i32}> : !simulation.observer<i1>, !simulation.observer<!simulation.logic<4>>, !simulation.observer<i8>, !simulation.observer<i32>, !simulation.observer<i1>, i1, !simulation.logic<4>, i8, i32, i1
    }

    // Any other wait sees each change of what its expression names (9.4.2).
    // CHECK-LABEL: simulation.func private @waiter
    // CHECK-NOT: simulation.ref.extract
    simulation.func private @waiter(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %two: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 2 : i32, domain = 0 : i32, internal}> {
      %bit = arith.constant false
      %a = simulation.observer.bind @bit values(%two, %two : !two, !two) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %a, %bit conditions 0 edges [0] indices [-1] to ^done <{resume_region = 2 : i32}> : !simulation.observer<i1>, i1
    ^done:
      simulation.return
    }

    // CHECK-LABEL: simulation.func private @bit
    simulation.func private @bit(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %two: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %low = arith.constant 12 : i32
      %value = simulation.ref.load %two : !two -> i32
      %shifted = arith.shrui %value, %low : i32
      %bit = arith.trunci %shifted : i32 to i1
      simulation.return %bit : i1
    }

    simulation.func private @part(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %four: !four {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}) -> !simulation.logic<4>
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %value = simulation.net.read %four : !four -> !simulation.logic<32>
      %part = simulation.logic.extract %value from 8 : !simulation.logic<32> -> !simulation.logic<4>
      simulation.return %part : !simulation.logic<4>
    }

    simulation.func private @element(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %memory: !memory {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) -> i8
        <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %element = simulation.ref.subelement %memory[[2]] : !memory -> !two
      %value = simulation.ref.load %element : !two -> i32
      %byte = arith.trunci %value : i32 to i8
      simulation.return %byte : i8
    }

    simulation.func private @whole(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %two: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i32
        <{entry_kind = 14 : i32, code_unit_id = 6 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %value = simulation.ref.load %two : !two -> i32
      simulation.return %value : i32
    }

    simulation.func private @calls(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %two: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 7 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %value = simulation.ref.load %two : !two -> i32
      %bit = arith.trunci %value : i32 to i1
      %other = simulation.call @callee(%ctx) : (!ctx) -> i1
      %both = arith.xori %bit, %other : i1
      simulation.return %both : i1
    }

    simulation.func private @callee(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 8 : i32, code_unit_id = 8 : i64}> {
      %bit = arith.constant false
      simulation.return %bit : i1
    }
  }
}
