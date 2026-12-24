// RUN: talos-opt %s --split-input-file --talos-sim-extract-periodic-clocks | FileCheck %s

// A clock in a named block, as in initial begin : gen ... end, is a clock like
// any other if no statement disables the block (IEEE 1800-2023 9.6.2).
// CHECK-LABEL: simulation.design @undisturbed
// CHECK: simulation.func private @clock
// CHECK-NOT: simulation.control.enter
// CHECK: arith.select
// CHECK-NEXT: simulation.suspend.delay
module {
  simulation.design @undisturbed {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %rise = simulation.time.constant 4
      %fall = simulation.time.constant 5
      %one = arith.constant true
      %zero = arith.constant false
      %block = simulation.control.enter 7
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    ^low:
      simulation.suspend.delay %rise to ^set
    ^set:
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %fall to ^clear
    ^clear:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
  }
}

// -----

// Another process disables the block at time 42, and the clock stops.
// CHECK-LABEL: simulation.design @disabled
// CHECK: simulation.func private @clock
// CHECK: simulation.control.enter 7
// CHECK-NOT: arith.select
// CHECK: simulation.func private @stop
module {
  simulation.design @disabled {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "stop"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      %s = simulation.spawn @stop(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      %rise = simulation.time.constant 4
      %fall = simulation.time.constant 5
      %one = arith.constant true
      %zero = arith.constant false
      %block = simulation.control.enter 7
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    ^low:
      simulation.suspend.delay %rise to ^set
    ^set:
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %fall to ^clear
    ^clear:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^low
    }
    simulation.func private @stop(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %time = simulation.time.constant 42
      simulation.suspend.delay %time to ^now
    ^now:
      simulation.control.disable 7 <{hierarchical = true}>
      simulation.return
    }
  }
}
