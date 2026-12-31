// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-find-time-dependent-arguments))' | FileCheck %s

// IEEE 1800-2023 21.2.3: how often an argument with an effect is evaluated can
// be seen. So a monitor that has one displays the values of the comparison,
// which the observers of all its arguments keep. Any other monitor evaluates the
// list again for the display, and its observers keep nothing.

!ctx = !simulation.context
!int = !simulation.ref<i32>

module {
  simulation.design @arguments {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 fork hierarchy "reads" <{internal}>
    simulation.code_unit.decl 2 in 0 fork hierarchy "logs" <{internal}>
    simulation.code_unit.decl 3 in 0 observer hierarchy "plain" <{internal}>
    simulation.code_unit.decl 4 in 0 observer hierarchy "effect" <{internal}>
    simulation.code_unit.decl 5 in 0 observer hierarchy "other" <{internal}>

    // CHECK-LABEL: simulation.func private @reads
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK-NOT: simulation.monitor.sampled
    // CHECK: %[[NEVER:.*]] = arith.constant false
    // CHECK: cf.cond_br %[[NEVER]],
    // CHECK: simulation.observer.bind @plain values(%[[X]], %[[X]] : !simulation.ref<i32>, !simulation.ref<i32>) captures 1 :
    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %zero = arith.constant 0 : i32
      %kept = simulation.ref.alloc %zero : i32 -> !int
      cf.br ^wait
    ^wait:
      %sampled = simulation.monitor.sampled
      cf.cond_br %sampled, ^show, ^evaluate
    ^evaluate:
      %v = simulation.ref.load %x : !int -> i32
      simulation.ref.store %v to %kept : i32, !int
      cf.br ^show
    ^show:
      %a = simulation.observer.bind @plain values(%x, %kept, %x : !int, !int, !int) captures 2 : !simulation.observer<i32>
      simulation.suspend.observe %a, %zero conditions 0 edges [0] indices [-1] to ^wait <{resume_region = 16 : i32}> : !simulation.observer<i32>, i32
    }

    // CHECK-LABEL: simulation.func private @logs
    // CHECK-SAME: %[[X:[a-z0-9]+]]: !simulation.ref<i32>
    // CHECK: %[[KEPT:.*]] = simulation.ref.alloc
    // CHECK: simulation.monitor.sampled
    // CHECK: simulation.observer.bind @effect values(%[[X]], %[[KEPT]], %[[X]] : {{.*}}) captures 2 :
    // CHECK: simulation.observer.bind @other values(%[[X]], %[[KEPT]], %[[X]] : {{.*}}) captures 2 :
    simulation.func private @logs(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64, home_region = 16 : i32, domain = 0 : i32, internal}>
        attributes {simulation.persistent_monitor} {
      %zero = arith.constant 0 : i32
      %kept = simulation.ref.alloc %zero : i32 -> !int
      cf.br ^wait
    ^wait:
      %sampled = simulation.monitor.sampled
      cf.cond_br %sampled, ^show, ^evaluate
    ^evaluate:
      %v = simulation.ref.load %x : !int -> i32
      simulation.ref.store %v to %kept : i32, !int
      cf.br ^show
    ^show:
      %a = simulation.observer.bind @effect values(%x, %kept, %x : !int, !int, !int) captures 2 : !simulation.observer<i32>
      %b = simulation.observer.bind @other values(%x, %kept, %x : !int, !int, !int) captures 2 : !simulation.observer<i32>
      simulation.suspend.observe %a, %b, %zero, %zero conditions 0 edges [0, 0] indices [-1, -1] to ^wait <{resume_region = 16 : i32}> : !simulation.observer<i32>, !simulation.observer<i32>, i32, i32
    }

    // CHECK-LABEL: simulation.func private @plain
    // CHECK-NOT: simulation.ref.store
    // CHECK: simulation.return
    simulation.func private @plain(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %kept: !int {simulation.capture_kind = 1 : i32})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 3 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_keeps_value} {
      %v = simulation.ref.load %x : !int -> i32
      simulation.ref.store %v to %kept : i32, !int
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func private @effect
    // CHECK-SAME: simulation.observer_has_effects
    // CHECK: simulation.ref.store
    simulation.func private @effect(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %kept: !int {simulation.capture_kind = 1 : i32})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 4 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_keeps_value} {
      %v = simulation.ref.load %x : !int -> i32
      %d = arith.constant 1 : i32
      simulation.display %ctx to %d(%v) newline = true radix = <decimal> flags = [0] : i32
      simulation.ref.store %v to %kept : i32, !int
      simulation.return %v : i32
    }

    // Keeping the value is no effect of its own.
    // CHECK-LABEL: simulation.func private @other
    // CHECK-NOT: simulation.observer_has_effects
    // CHECK: simulation.ref.store
    simulation.func private @other(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %x: !int {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %kept: !int {simulation.capture_kind = 1 : i32})
        -> i32 <{entry_kind = 14 : i32, code_unit_id = 5 : i64, home_region = 2 : i32, domain = 0 : i32, internal}>
        attributes {simulation.observer_keeps_value} {
      %v = simulation.ref.load %x : !int -> i32
      simulation.ref.store %v to %kept : i32, !int
      simulation.return %v : i32
    }
  }
}
