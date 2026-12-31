// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-find-time-dependent-arguments))' | FileCheck %s

// IEEE 1800-2023 21.2.3: a monitor displays when the value of an argument
// changes. That of an argument that uses the time or a sampled value (16.5.1),
// itself or through a function, can change in a time step that writes nothing.
// The time in a display alone changes no value.
//
// How often an argument with an effect is evaluated can be seen, so the monitor
// compares what the argument reads first.

!ctx = !simulation.context
!int = !simulation.ref<i32>

module {
  simulation.design @arguments {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "monitor" <{internal}>
    simulation.code_unit.decl 2 in 0 observer hierarchy "sampled" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "calls" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "plain" <{internal}>
    simulation.code_unit.decl 5 in 0 function hierarchy "now"
    simulation.code_unit.decl 6 in 0 function hierarchy "logs"
    simulation.code_unit.decl 7 in 0 observer hierarchy "other" <{internal}>

    simulation.func private @monitor(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %zero = arith.constant 0 : i32
      cf.br ^wait
    ^wait:
      %a = simulation.observer.bind @sampled values(%x, %x : !int, !int) captures 1 : !simulation.observer<i32>
      %b = simulation.observer.bind @calls values(%x, %x : !int, !int) captures 1 : !simulation.observer<i32>
      %c = simulation.observer.bind @plain values(%x, %x : !int, !int) captures 1 : !simulation.observer<i32>
      simulation.suspend.observe %a, %b, %c, %zero, %zero, %zero conditions 0 edges [0, 0, 0] indices [-1, -1, -1] to ^wait <{resume_region = 16 : i32}> : !simulation.observer<i32>, !simulation.observer<i32>, !simulation.observer<i32>, i32, i32, i32
    }

    // CHECK-LABEL: simulation.func private @sampled
    // CHECK-SAME: simulation.observer_follows_time
    // CHECK-NOT: simulation.observer_has_effects
    simulation.func private @sampled(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 2 : i64, home_region = 2 : i32, domain = 0 : i32, internal}> {
      %v = simulation.assert.sampled_read %ctx from %x : (!ctx, !int) -> i32
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func private @calls
    // CHECK-SAME: simulation.observer_follows_time
    simulation.func private @calls(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}> {
      %t = simulation.call @now(%ctx) : (!ctx) -> i32
      %v = simulation.ref.load %x : !int -> i32
      %s = arith.addi %t, %v : i32
      simulation.return %s : i32
    }

    // CHECK-LABEL: simulation.func private @plain
    // CHECK-NOT: simulation.observer_follows_time
    // CHECK-SAME: simulation.observer_has_effects
    simulation.func private @plain(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, domain = 0 : i32, internal}> {
      %v = simulation.ref.load %x : !int -> i32
      %r = simulation.call @logs(%ctx, %v) : (!ctx, i32) -> i32
      simulation.return %r : i32
    }

    simulation.func private @now(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %t = simulation.time.now %ctx
      %i = arith.trunci %t : i64 to i32
      simulation.return %i : i32
    }

    simulation.func private @logs(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %v: i32 {simulation.capture_kind = 1 : i32})
        -> i32 <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %t = simulation.time.now %ctx
      %d = arith.constant 1 : i32
      simulation.display %ctx to %d(%t) newline = true radix = <decimal> flags = [0] : i64
      simulation.return %v : i32
    }

    // The observer of no monitor.
    simulation.func private @other(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 7 : i64, home_region = 2 : i32, domain = 0 : i32, internal}> {
      %v = simulation.assert.sampled_read %ctx from %x : (!ctx, !int) -> i32
      simulation.return %v : i32
    }
  }
}
