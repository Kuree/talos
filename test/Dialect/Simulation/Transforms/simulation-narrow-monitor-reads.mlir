// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-narrow-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor displays when the value of an argument
// differs from the one displayed last, so it watches the bits that its arguments
// use. How often it evaluates an argument with an effect can be seen, so a
// monitor that calls, or displays before it compares, keeps what it names, at
// each optimization level.

!ctx = !simulation.context
!two = !simulation.ref<i32>
!four = !simulation.net<!simulation.logic<32>>
!memory = !simulation.ref<!simulation.unpacked_array<0 : 3 x i32>>
!packed = !simulation.packed_array<7 : 0 x !simulation.logic<1>>
!bits = !simulation.ref<!packed>
!run = !simulation.observer<i1>

module {
  simulation.design @narrow {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.net.decl 0 in 0 : !simulation.logic<32> design
    simulation.storage.decl 1 in 0 : !simulation.unpacked_array<0 : 3 x i32> design
    simulation.storage.decl 2 in 0 : !packed design
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 fork hierarchy "calls" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "reads" <{internal}>
    simulation.code_unit.decl 4 in 0 function hierarchy "callee"
    simulation.code_unit.decl 5 in 0 fork hierarchy "packed" <{internal}>
    simulation.code_unit.decl 6 in 0 fork hierarchy "shows" <{internal}>

    // CHECK-LABEL: simulation.func private @monitor
    // CHECK-SAME: %[[TWO:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-SAME: %[[FOUR:[a-z0-9]+]]: !simulation.net
    // CHECK-SAME: %[[MEMORY:[a-z0-9]+]]: !simulation.ref<!simulation.unpacked_array
    // CHECK-SAME: %[[WHOLE:[a-z0-9]+]]: !simulation.ref<i32>
    simulation.func private @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %two: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %four: !four {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64},
        %memory: !memory {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64},
        %whole: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %low = arith.constant 12 : i32
      %d = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      %word = simulation.ref.load %two : !two -> i32
      %shifted = arith.shrui %word, %low : i32
      %bit = arith.trunci %shifted : i32 to i1
      %net = simulation.net.read %four : !four -> !simulation.logic<32>
      %part = simulation.logic.extract %net from 8 : !simulation.logic<32> -> !simulation.logic<4>
      %element = simulation.ref.subelement %memory[[2]] : !memory -> !two
      %third = simulation.ref.load %element : !two -> i32
      %byte = arith.trunci %third : i32 to i8
      %all = simulation.ref.load %whole : !two -> i32
      %changed = simulation.monitor.changed
      simulation.display %ctx to %d(%bit, %part, %byte, %all) newline = true radix = <decimal> flags = [0, 0, 0, 0] : i1, !simulation.logic<4>, i8, i32
      // Nothing reports a managed read, so there is no dynamic dependency.
      // CHECK-NOT: simulation.observer.reads_begin
      simulation.observer.reads_begin %ctx
      %null = simulation.managed.watch.null
      // The views of the wait are its own.
      // CHECK: simulation.managed.watch.null
      // CHECK-DAG: %[[BIT:.*]] = simulation.ref.extract %[[TWO]] from 12 : !simulation.ref<i32> -> !simulation.ref<i1>
      // CHECK-DAG: %[[PART:.*]] = simulation.net.extract %[[FOUR]] from 8 : !simulation.net<!simulation.logic<32>> -> !simulation.net<!simulation.logic<4>>
      // CHECK-DAG: %[[ELEMENT:.*]] = simulation.ref.subelement %[[MEMORY]]{{\[\[2\]\]}}
      // CHECK-DAG: %[[BYTE:.*]] = simulation.ref.extract %[[ELEMENT]] from 0 : !simulation.ref<i32> -> !simulation.ref<i8>
      // CHECK: simulation.observer.bind @reads values(%[[BIT]], %[[PART]], %[[BYTE]], %[[WHOLE]] :
      %a = simulation.observer.bind @reads values(%two, %four, %memory, %whole, %null : !two, !four, !memory, !two, !simulation.managed_watch) captures 0 : !run
      simulation.suspend.observe %a, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    // CHECK-LABEL: simulation.func private @calls
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK: simulation.observer.bind @reads values(%[[X]] :
    simulation.func private @calls(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      cf.br ^wait
    ^wait:
      %word = simulation.ref.load %x : !two -> i32
      %bit = arith.trunci %word : i32 to i1
      %logged = simulation.call @callee(%ctx, %bit) : (!ctx, i1) -> i1
      %a = simulation.observer.bind @reads values(%x : !two) captures 0 : !run
      simulation.suspend.observe %a, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    // CHECK-LABEL: simulation.func private @packed
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<!simulation.packed_array
    // CHECK: %[[PART:.*]] = simulation.ref.extract %[[X]] from 1 : {{.*}} -> !simulation.ref<!simulation.logic<7>>
    // CHECK: simulation.observer.bind @reads values(%[[PART]] :
    simulation.func private @packed(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !bits {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 5 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %d = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      %word = simulation.ref.load %x : !bits -> !packed
      %flat = simulation.packed.flatten %word : (!packed) -> !simulation.logic<8>
      %part = simulation.logic.extract %flat from 1 : !simulation.logic<8> -> !simulation.logic<7>
      %changed = simulation.monitor.changed
      simulation.display %ctx to %d(%part) newline = true radix = <decimal> flags = [0] : !simulation.logic<7>
      %a = simulation.observer.bind @reads values(%x : !bits) captures 0 : !run
      simulation.suspend.observe %a, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    // CHECK-LABEL: simulation.func private @shows
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK: simulation.observer.bind @reads values(%[[X]] :
    simulation.func private @shows(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !two {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 6 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %d = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      %word = simulation.ref.load %x : !two -> i32
      %bit = arith.trunci %word : i32 to i1
      simulation.display %ctx to %d(%bit) newline = true radix = <decimal> flags = [0] : i1
      %changed = simulation.monitor.changed
      %a = simulation.observer.bind @reads values(%x : !two) captures 0 : !run
      simulation.suspend.observe %a, %false conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !run, i1
    }

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_result = 1 : i32} {
      %true = arith.constant true
      simulation.return %true : i1
    }

    simulation.func private @callee(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: i1 {simulation.capture_kind = 1 : i32})
        -> i1 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %d = arith.constant 1 : i32
      simulation.display %ctx to %d(%v) newline = true radix = <decimal> flags = [0] : i1
      simulation.return %v : i1
    }
  }
}
