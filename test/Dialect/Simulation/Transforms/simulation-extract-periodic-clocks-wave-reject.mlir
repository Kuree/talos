// RUN: talos-opt %s --split-input-file --talos-sim-extract-periodic-clocks | FileCheck %s --implicit-check-not=arith.select

// Processes that write opposite levels after unequal waits, but are no clock:
// something outside decides what the bit does (IEEE 1800-2023 9.4.1, 10.6.2,
// 20.2). They keep their statements.

// Another process writes the bit at time 42.
// CHECK-LABEL: simulation.design @second_writer
// CHECK: simulation.func private @clock
// CHECK: simulation.time.constant 4
// CHECK: simulation.time.constant 5
module {
  simulation.design @second_writer {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "writer"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %other = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref, %other) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @writer(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %other: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %a = simulation.time.constant 4
      simulation.suspend.delay %a to ^low
    ^low:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^high
    ^high:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 42
      simulation.suspend.delay %t to ^write
    ^write:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      simulation.return
    }
  }
}

// -----

// Another process forces the bit at time 42.
// CHECK-LABEL: simulation.design @forced
// CHECK: simulation.func private @clock
// CHECK: simulation.time.constant 4
// CHECK: simulation.time.constant 5
module {
  simulation.design @forced {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.code_unit.decl 3 in 0 initial hierarchy "writer"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %other = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref, %other) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      %q = simulation.spawn @writer(%ctx, %ref) : !simulation.context, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %other: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %a = simulation.time.constant 4
      simulation.suspend.delay %a to ^low
    ^low:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^high
    ^high:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func private @writer(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 3 : i64}> {
      %t = simulation.time.constant 42
      simulation.suspend.delay %t to ^write
    ^write:
      %one = arith.constant true
      simulation.override %clock = %one assign false : !simulation.ref<i1>, i1
      simulation.return
    }
  }
}

// -----

// The low level lasts as long as another variable says.
// CHECK-LABEL: simulation.design @changing_delay
// CHECK: simulation.func private @clock
// CHECK: simulation.time.constant 4
// CHECK: simulation.time.constant 5
module {
  simulation.design @changing_delay {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %other = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref, %other) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %other: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %a = simulation.time.constant 4
      simulation.suspend.delay %a to ^low
    ^low:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      %slow = simulation.ref.load %other : !simulation.ref<i1> -> i1
      cf.cond_br %slow, ^slow, ^fast
    ^slow:
      simulation.suspend.delay %b to ^high
    ^fast:
      %c = simulation.time.constant 7
      simulation.suspend.delay %c to ^high
    ^high:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
  }
}

// -----

// Another variable stops the process.
// CHECK-LABEL: simulation.design @stops
// CHECK: simulation.func private @clock
// CHECK: simulation.time.constant 4
// CHECK: simulation.time.constant 5
module {
  simulation.design @stops {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %other = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref, %other) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %other: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %a = simulation.time.constant 4
      simulation.suspend.delay %a to ^low
    ^low:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^high
    ^high:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %stop = simulation.ref.load %other : !simulation.ref<i1> -> i1
      cf.cond_br %stop, ^done, ^wait
    ^done:
      simulation.return
    }
  }
}

// -----

// The process ends the simulation in its first period.
// CHECK-LABEL: simulation.design @finishes
// CHECK: simulation.func private @clock
// CHECK: simulation.time.constant 4
// CHECK: simulation.time.constant 5
module {
  simulation.design @finishes {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 initial hierarchy "clock"
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %ref = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %other = simulation.context.storage %ctx[1] : !simulation.ref<i1>
      %p = simulation.spawn @clock(%ctx, %ref, %other) : !simulation.context, !simulation.ref<i1>, !simulation.ref<i1> -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %clock: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %other: !simulation.ref<i1> {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64})
        <{entry_kind = 1 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %a = simulation.time.constant 4
      simulation.suspend.delay %a to ^low
    ^low:
      %zero = arith.constant false
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      %b = simulation.time.constant 5
      simulation.suspend.delay %b to ^high
    ^high:
      %one = arith.constant true
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      %code = arith.constant 1 : i32
      simulation.finish %ctx, %code
      cf.br ^wait
    }
  }
}

// -----

// The bit has one pulse, which looks like a period of a clock. From then on,
// the process assigns the level that the bit has.
// CHECK-LABEL: simulation.design @single_pulse
// CHECK: simulation.func private @clock
// CHECK-NOT: arith.xori
module {
  simulation.design @single_pulse {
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
      %zero = arith.constant false
      %one = arith.constant true
      %low = simulation.time.constant 4
      %high = simulation.time.constant 5
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %low to ^rise
    ^rise:
      simulation.ref.store %one to %clock : i1, !simulation.ref<i1>
      simulation.suspend.delay %high to ^fall
    ^fall:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    ^wait:
      simulation.suspend.delay %high to ^again
    ^again:
      simulation.ref.store %zero to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
  }
}
