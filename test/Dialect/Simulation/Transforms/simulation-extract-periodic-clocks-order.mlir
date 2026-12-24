// RUN: talos-opt %s --split-input-file --talos-sim-extract-periodic-clocks | FileCheck %s

// A process that already has the form of the generated loop stays as it is. The
// form includes the order of its operations: what the process reads before an
// assignment is the old value (IEEE 1800-2023 4.6(a), 9.4.1).

// The time follows the level after the inversion: 1 lasts 3, and 0 lasts 7.
// CHECK-LABEL: simulation.design @late_level
// CHECK: simulation.func private @clock
// CHECK: arith.xori
// CHECK-NEXT: simulation.ref.store
// CHECK-NEXT: simulation.ref.load
// CHECK-NEXT: arith.select
// CHECK-NEXT: simulation.suspend.delay
module {
  simulation.design @late_level {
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
      %a = simulation.time.constant 3
      %b = simulation.time.constant 7
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      %level = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %t = arith.select %level, %a, %b : !simulation.time
      simulation.suspend.delay %t to ^wait
    }
  }
}

// -----

// The time follows the level before the inversion: 1 lasts 7, and 0 lasts 3.
// CHECK-LABEL: simulation.design @early_level
// CHECK: simulation.func private @clock
// CHECK-COUNT-2: simulation.ref.store
// CHECK: %[[HIGH:.*]] = simulation.time.constant 7
// CHECK-NEXT: %[[LOW:.*]] = simulation.time.constant 3
// CHECK-NEXT: %[[LEVEL:.*]] = simulation.ref.load
// CHECK-NEXT: %[[TIME:.*]] = arith.select %[[LEVEL]], %[[HIGH]], %[[LOW]]
// CHECK-NEXT: simulation.suspend.delay %[[TIME]] to ^[[TOGGLE:bb[0-9]+]]
// CHECK: ^[[TOGGLE]]:
// CHECK-NEXT: simulation.ref.load
// CHECK: arith.xori
// CHECK-NEXT: simulation.ref.store
module {
  simulation.design @early_level {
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
      %a = simulation.time.constant 3
      %b = simulation.time.constant 7
      %true = arith.constant true
      simulation.ref.store %true to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %a to ^wait
    ^wait:
      %level = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %t = arith.select %level, %a, %b : !simulation.time
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %t to ^wait
    }
  }
}

// -----

// The level is read once, in front of the loop: both levels last 3.
// CHECK-LABEL: simulation.design @level_in_front
// CHECK: simulation.func private @clock
// CHECK: simulation.ref.store
// CHECK-NEXT: cf.br ^[[WAIT:bb[0-9]+]]
// CHECK-NEXT: ^[[WAIT]]:
// CHECK-NEXT: %[[TIME:.*]] = simulation.time.constant 3
// CHECK-NEXT: simulation.suspend.delay %[[TIME]] to ^[[TOGGLE:bb[0-9]+]]
// CHECK: ^[[TOGGLE]]:
// CHECK: arith.xori
// CHECK-NEXT: simulation.ref.store
// CHECK-NEXT: cf.br ^[[WAIT]]
module {
  simulation.design @level_in_front {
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
      %a = simulation.time.constant 3
      %b = simulation.time.constant 7
      %true = arith.constant true
      simulation.ref.store %true to %clock : i1, !simulation.ref<i1>
      %level = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %t = arith.select %level, %a, %b : !simulation.time
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %t to ^toggle
    ^toggle:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
  }
}

// -----

// The bit is set and at once inverted at time zero. The first activation runs
// from the source and publishes both changes; the process is the clock.
// CHECK-LABEL: simulation.design @two_changes_at_start
// CHECK: simulation.func private @clock
// CHECK-NOT: simulation.suspend.edge
// CHECK: simulation.suspend.delay
// CHECK-NOT: simulation.suspend.edge
module {
  simulation.design @two_changes_at_start {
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
      %a = simulation.time.constant 3
      %b = simulation.time.constant 7
      %true = arith.constant true
      simulation.ref.store %true to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    ^wait:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %a to ^again
    ^again:
      cf.br ^wait
    }
  }
}

// -----

// The same in a later time slot breaks the proof that the bit changes once
// there, so a private timer drives the process.
// CHECK-LABEL: simulation.design @two_changes_later
// CHECK: simulation.func private @clock
// CHECK: simulation.suspend.edge both
module {
  simulation.design @two_changes_later {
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
      %a = simulation.time.constant 3
      %b = simulation.time.constant 7
      %true = arith.constant true
      simulation.suspend.delay %a to ^set
    ^set:
      simulation.ref.store %true to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    ^wait:
      %old = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %new = arith.xori %old, %true : i1
      simulation.ref.store %new to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %a to ^again
    ^again:
      cf.br ^wait
    }
  }
}

// -----

// Sixty rounds in front of the clock are not copied one by one.
// CHECK-LABEL: simulation.design @long_prefix
// CHECK: simulation.func private @clock
// CHECK-COUNT-3: simulation.suspend.delay
// CHECK-NOT: simulation.suspend.delay
module {
  simulation.design @long_prefix {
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
      %a = simulation.time.constant 3
      %b = simulation.time.constant 7
      %c = simulation.time.constant 8
      %true = arith.constant true
      %false = arith.constant false
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %rounds = arith.constant 60 : i32
      cf.br ^head(%zero : i32)
    ^head(%i: i32):
      %more = arith.cmpi slt, %i, %rounds : i32
      cf.cond_br %more, ^body, ^wait
    ^body:
      simulation.suspend.delay %a to ^next
    ^next:
      %n = arith.addi %i, %one : i32
      cf.br ^head(%n : i32)
    ^wait:
      simulation.suspend.delay %b to ^rise
    ^rise:
      simulation.ref.store %true to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %c to ^fall
    ^fall:
      simulation.ref.store %false to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
  }
}
