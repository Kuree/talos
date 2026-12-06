// RUN: talos-opt %s --test-talos-vpi-gate-exposure -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 38.36.1 (lrm-2023.txt:74046): a value change callback runs
// after the change; the runtime calls it at the publication, while the
// publishing code still runs. The exposed state of a function is what it may
// publish while a VPI delay site drive may still run before the activation
// suspends or returns: a callback on it may give that site's gate delays
// (38.32) before the drive.

// A fused chain publishes mid (net 0) before the second gate's site drive.
// CHECK: @chain: net 0[0,1)
// A lone gate publishes only through its site drive, last in the activation.
// CHECK: @single: none
// Of two outputs, the first drive publishes before the second site drive.
// CHECK: @outputs: net 1[0,1)
// A zero-time loop runs the site drive again, after its own publication and
// the store, through the back edge; the store after the loop reaches only
// the suspension.
// CHECK: @loop: net 1[0,1) storage 0[0,1)
// A suspension ends the activation: the site drive runs in a later one.
// CHECK: @suspended: none
// A called function that writes design state may publish anything.
// CHECK: @calls: unknown
// The low polarity bank of a conditional gate's output leaves the net
// unresolved; the high bank's drive publishes both (28.6).
// CHECK: @banks: none
module {
  simulation.design @design {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !simulation.logic<1> design
    simulation.storage.decl 1 in 0 : !simulation.logic<1> design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.net.decl 2 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 2 in 0 drives 2 : !simulation.logic<1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 3 in 0 drives 2 : !simulation.logic<1> design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.code_unit.decl 1 in 0 continuous hierarchy "chain"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "single"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "outputs"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "loop"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "suspended"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "calls"
    simulation.code_unit.decl 7 in 0 function hierarchy "writer"
    simulation.code_unit.decl 8 in 0 continuous hierarchy "banks"

    simulation.func private @chain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %mid: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 1 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c0 = simulation.driver.drive_changed %mid = %v : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %c1 = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb1 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    }

    simulation.func private @single(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb1 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    }

    simulation.func private @outputs(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y1: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}, %y2: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c1 = simulation.driver.drive_changed %y1 = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %c2 = simulation.driver.drive_changed %y2 = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb1 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    }

    simulation.func private @loop(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %b: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 4 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c = simulation.driver.drive_changed %y = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.ref.store %v to %a : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %w = simulation.ref.load %b : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %again = simulation.logic.compare case_eq %v, %w : (!simulation.logic<1>, !simulation.logic<1>) -> i1
      %t = arith.constant true
      cf.cond_br %again, ^bb1(%t, %v : i1, !simulation.logic<1>), ^bb2
    ^bb2:
      simulation.ref.store %v to %b : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb1 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    }

    simulation.func private @suspended(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %mid: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 5 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c0 = simulation.driver.drive_changed %mid = %v : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb2 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    ^bb2(%f2: i1, %s2: !simulation.logic<1>):
      %w = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %c1 = simulation.driver.drive_changed %y = %w {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.return
    }

    simulation.func private @calls(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{code_unit_id = 6 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      %r = simulation.call @writer(%ctx, %v) : (!simulation.context, !simulation.logic<1>) -> !simulation.logic<1>
      %c = simulation.driver.drive_changed %y = %r {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb1 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    }

    simulation.func private @banks(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !simulation.ref<!simulation.logic<1>> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %low: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 2 : i64}, %high: !simulation.driver<!simulation.logic<1>> {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 3 : i64}) <{code_unit_id = 8 : i64, entry_kind = 7 : i32}> {
      %init = arith.constant true
      %x = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      cf.br ^bb1(%init, %x : i1, !simulation.logic<1>)
    ^bb1(%first: i1, %seen: !simulation.logic<1>):
      %v = simulation.ref.load %a : !simulation.ref<!simulation.logic<1>> -> !simulation.logic<1>
      simulation.driver.drive %low = %v {schedule.defer_net_resolution, simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.driver.drive %high = %v {simulation.vpi_delay_site = #simulation.vpi_delay_site<>} : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      %false = arith.constant false
      simulation.suspend.any %a, %false, %v edges [0] to ^bb1 : !simulation.ref<!simulation.logic<1>>, i1, !simulation.logic<1>
    }

    simulation.func private @writer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %v: !simulation.logic<1> {simulation.capture_kind = 1 : i32}) -> !simulation.logic<1> <{code_unit_id = 7 : i64, entry_kind = 8 : i32, effect_summary = [#schedule.effect<effect = write, resource = storage, target = descriptor, descriptor = 1, formal = 0, low = 0, width = 1, dynamic = false, deferred = false, trigger = none>]}> {
      %b = simulation.context.storage %ctx[1] : !simulation.ref<!simulation.logic<1>>
      simulation.ref.store %v to %b : !simulation.logic<1>, !simulation.ref<!simulation.logic<1>>
      simulation.return %v : !simulation.logic<1>
    }
  }
}
