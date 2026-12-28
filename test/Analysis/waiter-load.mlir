// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,test-talos-waiter-load))' -o /dev/null 2>&1 | FileCheck %s

// Bound the work per period of @slow, or three periods of @clock (IEEE
// 1800-2023 9.2.2.1, 9.4.1, 9.4.2). Neither oscillator waits for a clock.
// The declaration initializer runs before the processes start (6.8).
// CHECK: @clock: no bound
// CHECK-NEXT: @slow: no bound
// Two edges, and a delay after each.
// CHECK-NEXT: @both_edges: 12 wakeups, 6 assignments
// One edge and four delays.
// CHECK-NEXT: @counted: 15 wakeups, 12 assignments
// The same count upwards, using the dominating index directly after the wait.
// CHECK-NEXT: @other_counts: 15 wakeups, 12 assignments
// Each edge once.
// CHECK-NEXT: @two_edges: 6 wakeups, 3 assignments
// One rising edge ends only one wait. Charge the longest continuation,
// including its delay, once per rising edge.
// CHECK-NEXT: @one_edge: 6 wakeups, 0 assignments
// The slow clock has just one rising edge per period.
// CHECK-NEXT: @slow_edge: 2 wakeups, 0 assignments
// A loop without a wait counts for what it assigns.
// CHECK-NEXT: @computes: 3 wakeups, 12 assignments
// A delay in a named block, and a disable that may end the block instead.
// CHECK-NEXT: @disabled: 9 wakeups, 6 assignments
// The data decides how often it waits.
// CHECK-NEXT: @unknown_count: no bound
// Nothing tells how often q changes.
// CHECK-NEXT: @unknown_wait: no bound
// It never comes back to the clock.
// CHECK-NEXT: @forever_delay: no bound
// Two outer iterations, each with two inner delays and a trailing delay.
// The outer count crosses the event control as a block argument.
// CHECK-NEXT: @nested: 7 wakeups, 4 assignments
// The fork and the task can do work outside the caller's graph.
// CHECK-NEXT: @forked: no bound
// CHECK-NEXT: @task_caller: no bound
// A path can run forever without reaching even the first clock wait.
// CHECK-NEXT: @before_clock: no bound
// The three blocking stores need not preserve the clock waveform. They
// still belong to one wave per fast edge, plus the slow edge in the list.
// CHECK-NEXT: @pulses: 6 wakeups, 0 assignments
// CHECK-NEXT: @mixed: 7 wakeups, 0 assignments
// A fork child can start a fresh copy each time the parent spawns it.
// CHECK-NEXT: @child_output: no bound

!ref = !simulation.ref<i1>
module {
  simulation.design @loads {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "slow"
    simulation.code_unit.decl 4 in 0 always hierarchy "both_edges"
    simulation.code_unit.decl 5 in 0 always hierarchy "counted"
    simulation.code_unit.decl 6 in 0 always hierarchy "other_counts"
    simulation.code_unit.decl 7 in 0 always hierarchy "two_edges"
    simulation.code_unit.decl 8 in 0 always hierarchy "one_edge"
    simulation.code_unit.decl 9 in 0 always hierarchy "slow_edge"
    simulation.code_unit.decl 10 in 0 always hierarchy "computes"
    simulation.code_unit.decl 11 in 0 always hierarchy "unknown_count"
    simulation.code_unit.decl 12 in 0 always hierarchy "unknown_wait"
    simulation.code_unit.decl 13 in 0 always hierarchy "forever_delay"
    simulation.code_unit.decl 14 in 0 always hierarchy "disabled"
    simulation.code_unit.decl 15 in 0 function hierarchy "initialize"
    simulation.code_unit.decl 16 in 0 always hierarchy "nested"
    simulation.code_unit.decl 17 in 0 always hierarchy "forked"
    simulation.code_unit.decl 18 in 0 fork hierarchy "child"
    simulation.code_unit.decl 19 in 0 always hierarchy "task_caller"
    simulation.code_unit.decl 20 in 0 task hierarchy "task"
    simulation.code_unit.decl 21 in 0 always hierarchy "before_clock"
    simulation.code_unit.decl 22 in 0 always hierarchy "pulses"
    simulation.code_unit.decl 23 in 0 always hierarchy "mixed"
    simulation.code_unit.decl 24 in 0 always hierarchy "child_output"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %p0 = simulation.spawn @clock(%ctx) : !simulation.context -> !simulation.process
      %p1 = simulation.spawn @slow(%ctx) : !simulation.context -> !simulation.process
      %p2 = simulation.spawn @both_edges(%ctx) : !simulation.context -> !simulation.process
      %p3 = simulation.spawn @counted(%ctx) : !simulation.context -> !simulation.process
      %p4 = simulation.spawn @other_counts(%ctx) : !simulation.context -> !simulation.process
      %p5 = simulation.spawn @two_edges(%ctx) : !simulation.context -> !simulation.process
      %p6 = simulation.spawn @one_edge(%ctx) : !simulation.context -> !simulation.process
      %p7 = simulation.spawn @slow_edge(%ctx) : !simulation.context -> !simulation.process
      %p8 = simulation.spawn @computes(%ctx) : !simulation.context -> !simulation.process
      %p9 = simulation.spawn @unknown_count(%ctx) : !simulation.context -> !simulation.process
      %p10 = simulation.spawn @unknown_wait(%ctx) : !simulation.context -> !simulation.process
      %p11 = simulation.spawn @forever_delay(%ctx) : !simulation.context -> !simulation.process
      %p12 = simulation.spawn @disabled(%ctx) : !simulation.context -> !simulation.process
      %p13 = simulation.spawn @nested(%ctx) : !simulation.context -> !simulation.process
      %p14 = simulation.spawn @forked(%ctx) : !simulation.context -> !simulation.process
      %p15 = simulation.spawn @task_caller(%ctx) : !simulation.context -> !simulation.process
      %p16 = simulation.spawn @before_clock(%ctx) : !simulation.context -> !simulation.process
      %p17 = simulation.spawn @pulses(%ctx) : !simulation.context -> !simulation.process
      %p18 = simulation.spawn @mixed(%ctx) : !simulation.context -> !simulation.process
      %p19 = simulation.spawn @child_output(%ctx) : !simulation.context -> !simulation.process
      simulation.call @initialize(%ctx) : (!simulation.context) -> ()
      simulation.return
    }
    simulation.func private @initialize(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 8 : i32, code_unit_id = 15 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %false = arith.constant false
      simulation.ref.store %false to %clk : i1, !ref
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func private @slow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[2] : !ref
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 15
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !ref
      cf.br ^wait
    }
    simulation.func private @both_edges(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %one = simulation.time.constant 1
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.change %clk to ^sleep : !ref
    ^sleep:
      simulation.suspend.delay %one to ^work
    ^work:
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @counted(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %one = simulation.time.constant 1
      %true = arith.constant true
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c4 = arith.constant 4 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^start : !ref
    ^start:
      cf.br ^head(%c4 : i32)
    ^head(%i: i32):
      %more = arith.cmpi sgt, %i, %c0 : i32
      cf.cond_br %more, ^sleep, ^wait
    ^sleep:
      simulation.suspend.delay %one to ^work(%i : i32)
    ^work(%j: i32):
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      %next = arith.subi %j, %c1 : i32
      cf.br ^head(%next : i32)
    }
    simulation.func private @other_counts(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %one = simulation.time.constant 1
      %true = arith.constant true
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c4 = arith.constant 4 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^start : !ref
    ^start:
      cf.br ^head(%c0 : i32)
    ^head(%i: i32):
      %more = arith.cmpi slt, %i, %c4 : i32
      cf.cond_br %more, ^sleep, ^wait
    ^sleep:
      simulation.suspend.delay %one to ^work
    ^work:
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      %next = arith.addi %i, %c1 : i32
      cf.br ^head(%next : i32)
    }
    simulation.func private @two_edges(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^second : !ref
    ^second:
      simulation.suspend.edge negedge %clk to ^work : !ref
    ^work:
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @one_edge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %one = simulation.time.constant 1
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^second : !ref
    ^second:
      simulation.suspend.edge posedge %clk to ^sleep : !ref
    ^sleep:
      simulation.suspend.delay %one to ^third
    ^third:
      simulation.suspend.edge posedge %clk to ^wait : !ref
    }
    simulation.func private @slow_edge(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 9 : i64}> {
      %slow = simulation.context.storage %ctx[2] : !ref
      %one = simulation.time.constant 1
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %slow to ^sleep : !ref
    ^sleep:
      simulation.suspend.delay %one to ^wait
    }
    simulation.func private @computes(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 10 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %true = arith.constant true
      %c0 = arith.constant 0 : i32
      %c1 = arith.constant 1 : i32
      %c4 = arith.constant 4 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^start : !ref
    ^start:
      cf.br ^head(%c4 : i32)
    ^head(%i: i32):
      %more = arith.cmpi sgt, %i, %c0 : i32
      cf.cond_br %more, ^sleep, ^wait
    ^sleep:
      cf.br ^work(%i : i32)
    ^work(%j: i32):
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      %next = arith.subi %j, %c1 : i32
      cf.br ^head(%next : i32)
    }
    simulation.func private @disabled(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 14 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %one = simulation.time.constant 1
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^enter : !ref
    ^enter:
      %block = simulation.control.enter 1
      simulation.control.boundary %block resume ^behind body ^body
    ^behind:
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      cf.br ^wait
    ^body:
      simulation.suspend.delay %one to ^leave(%block : !simulation.control)
    ^leave(%left: !simulation.control):
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      simulation.control.leave %left
      cf.br ^wait
    }
    simulation.func private @unknown_count(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %one = simulation.time.constant 1
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^head : !ref
    ^head:
      %more = simulation.ref.load %q : !ref -> i1
      cf.cond_br %more, ^sleep, ^wait
    ^sleep:
      simulation.suspend.delay %one to ^head
    }
    simulation.func private @unknown_wait(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^second : !ref
    ^second:
      simulation.suspend.change %q to ^wait : !ref
    }
    simulation.func private @forever_delay(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 13 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %one = simulation.time.constant 1
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^sleep : !ref
    ^sleep:
      simulation.suspend.delay %one to ^sleep
    }
    simulation.func private @nested(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 16 : i64}> {
      %clk = simulation.context.storage %ctx[2] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %tick = simulation.time.constant 1
      %true = arith.constant true
      %zero = arith.constant 0 : i32
      %one = arith.constant 1 : i32
      %two = arith.constant 2 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.edge negedge %clk to ^outer(%two : i32) : !ref
    ^outer(%i: i32):
      %more = arith.cmpi sgt, %i, %zero : i32
      cf.cond_br %more, ^inner(%zero : i32), ^wait
    ^inner(%j: i32):
      %again = arith.cmpi slt, %j, %two : i32
      cf.cond_br %again, ^sleep, ^tail
    ^sleep:
      simulation.suspend.delay %tick to ^work
    ^work:
      simulation.nba.enqueue %true to %q : (i1, !ref) -> ()
      %next = arith.addi %j, %one : i32
      cf.br ^inner(%next : i32)
    ^tail:
      %prev = arith.subi %i, %one : i32
      simulation.suspend.delay %tick to ^outer(%prev : i32)
    }
    simulation.func private @forked(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 17 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^fork : !ref
    ^fork:
      %child = simulation.spawn @child(%ctx) : !simulation.context -> !simulation.process
      cf.br ^wait
    }
    simulation.func private @child(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 13 : i32, code_unit_id = 18 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[4] : !ref
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %clk : !ref -> i1
      simulation.ref.store %v to %out : i1, !ref
      simulation.suspend.change %clk to ^copy : !ref
    }
    simulation.func private @task_caller(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 19 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^call : !ref
    ^call:
      simulation.task.call @task(%ctx) arguments 1 to ^wait : !simulation.context
    }
    simulation.func private @task(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 12 : i32, code_unit_id = 20 : i64}> {
      %tick = simulation.time.constant 1
      simulation.suspend.delay %tick to ^done
    ^done:
      simulation.return
    }
    simulation.func private @before_clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 21 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %q = simulation.context.storage %ctx[1] : !ref
      %tick = simulation.time.constant 1
      %choose = simulation.ref.load %q : !ref -> i1
      cf.cond_br %choose, ^sleep, ^wait
    ^sleep:
      simulation.suspend.delay %tick to ^sleep
    ^wait:
      simulation.suspend.edge posedge %clk to ^wait : !ref
    }
    simulation.func private @pulses(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 22 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %out = simulation.context.storage %ctx[3] : !ref
      %one = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge both %clk to ^body : !ref
    ^body:
      %v = simulation.ref.load %clk : !ref -> i1
      %other = arith.xori %v, %one : i1
      simulation.ref.store %v to %out : i1, !ref
      simulation.ref.store %other to %out : i1, !ref
      simulation.ref.store %v to %out : i1, !ref
      cf.br ^wait
    }
    simulation.func private @mixed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 23 : i64}> {
      %clk = simulation.context.storage %ctx[2] : !ref
      %data = simulation.context.storage %ctx[3] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %clk, %data edges [1, 0] to ^wait : !ref, !ref
    }
    simulation.func private @child_output(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 24 : i64}> {
      %out = simulation.context.storage %ctx[4] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %out to ^wait : !ref
    }
  }
}
