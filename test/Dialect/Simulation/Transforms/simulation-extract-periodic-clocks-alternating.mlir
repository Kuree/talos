// RUN: talos-opt %s --split-input-file --talos-sim-extract-periodic-clocks | FileCheck %s

// A clock that writes 1 and 0 alternately becomes a toggle when nothing else
// writes it after the first level. The other initial process here ends at time
// zero, before that level at time 5 (IEEE 1800-2023, lrm-2023.txt:14011-14013).
// CHECK-LABEL: simulation.design @startup_writer
// CHECK-NOT: __talos_periodic_tick_
// CHECK: simulation.func private @clock
// CHECK: simulation.suspend.delay
// CHECK: simulation.ref.store
// CHECK: simulation.suspend.delay
// CHECK: simulation.ref.load
// CHECK-NEXT: arith.constant true
// CHECK-NEXT: arith.xori
// CHECK-NOT: __talos_periodic_tick_
module {
  simulation.design @startup_writer {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}

// -----

// Here the other process writes at time 12 and can change the phase. The clock
// keeps its constants and waits for a private timer instead.
// CHECK-LABEL: simulation.design @later_writer
// CHECK: simulation.spawn @__talos_periodic_tick_
// CHECK: simulation.func private @clock
// CHECK-NOT: simulation.suspend.delay
// CHECK: simulation.suspend.edge
// CHECK: simulation.ref.store
// CHECK: simulation.suspend.edge
// CHECK: simulation.func private @other
module {
  simulation.design @later_writer {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "other"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @other(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^low
    ^low:
      %a = simulation.time.constant 5
      simulation.suspend.delay %a to ^rise
    ^rise:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^fall
    ^fall:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @other(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 12
      simulation.suspend.delay %t to ^write
    ^write:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}
