// RUN: talos-opt %s --pass-pipeline='builtin.module(test-talos-replicate,simulation.design(talos-sim-build-compute-graph,test-talos-waiter-load))' -o /dev/null 2>&1 | FileCheck %s

// The update is committed after the event control has armed. The process
// can keep waking in the same slot, directly or through another process
// (IEEE 1800-2023 4.5, 9.4.2, 10.4.2).
// CHECK: @direct: no bound
// CHECK: @indirect: no bound
// A second event control in the relay changes the clock that can wake
// the sender. The sender still enables the relay in the first place.
// CHECK: @later: no bound
// Other consumers of the clocked write do not feed it back.
// CHECK: @subscriber: 1 wakeups, 0 assignments
// Many writers of one signal make its rate unknown to every subscriber,
// even if each writer follows just the rising edge of the same clock.
// CHECK: @reader0: no bound
// CHECK: @reader16: no bound

!ref = !simulation.ref<i1>
module {
  simulation.design @feedback {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i1 design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : i1 design
    simulation.code_unit.decl 39 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 1 in 0 always hierarchy "clock"
    simulation.code_unit.decl 2 in 0 always hierarchy "direct"
    simulation.code_unit.decl 3 in 0 always hierarchy "indirect"
    simulation.code_unit.decl 4 in 0 always hierarchy "relay"
    simulation.code_unit.decl 40 in 0 always hierarchy "later"
    simulation.code_unit.decl 41 in 0 always hierarchy "relay_later"
    simulation.code_unit.decl 42 in 0 always hierarchy "subscriber"
    simulation.code_unit.decl 5 in 0 always hierarchy "writer#" {test.replicate = 17 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.code_unit.decl 22 in 0 always hierarchy "reader#" {test.replicate = 17 : i64, test.replicate_stride = {id = 1 : i64}}
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 39 : i64}> {
      simulation.spawn @clock(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @direct(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @indirect(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @relay(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @later(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @relay_later(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @subscriber(%ctx) : !simulation.context -> !simulation.process
      simulation.spawn @"writer#"(%ctx) {test.replicate = 17 : i64} : !simulation.context -> !simulation.process
      simulation.spawn @"reader#"(%ctx) {test.replicate = 17 : i64} : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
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
    simulation.func private @direct(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.context.storage %ctx[1] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^send : !ref
    ^send:
      %old = simulation.ref.load %p : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.nba.enqueue %next to %p : (i1, !ref) -> ()
      simulation.suspend.change %p to ^wait : !ref
    }
    simulation.func private @indirect(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.context.storage %ctx[2] : !ref
      %q = simulation.context.storage %ctx[3] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^send : !ref
    ^send:
      %old = simulation.ref.load %p : !ref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.nba.enqueue %next to %p : (i1, !ref) -> ()
      simulation.suspend.change %q to ^wait : !ref
    }
    simulation.func private @relay(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %p = simulation.context.storage %ctx[2] : !ref
      %q = simulation.context.storage %ctx[3] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.change %p to ^copy : !ref
    ^copy:
      %v = simulation.ref.load %p : !ref -> i1
      simulation.nba.enqueue %v to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @later(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 40 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.context.storage %ctx[2] : !ref
      %q = simulation.context.storage %ctx[5] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^send : !ref
    ^send:
      %v = arith.constant true
      simulation.nba.enqueue %v to %p : (i1, !ref) -> ()
      simulation.suspend.change %q to ^wait : !ref
    }
    simulation.func private @relay_later(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 41 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !ref
      %p = simulation.context.storage %ctx[2] : !ref
      %q = simulation.context.storage %ctx[5] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.change %p to ^edge : !ref
    ^edge:
      simulation.suspend.edge negedge %clk to ^copy : !ref
    ^copy:
      %v = simulation.ref.load %p : !ref -> i1
      simulation.nba.enqueue %v to %q : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @subscriber(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 42 : i64}> {
      %p = simulation.context.storage %ctx[1] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.change %p to ^wait : !ref
    }
    simulation.func private @"writer#"(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> attributes {test.replicate = 17 : i64, test.replicate_stride = {code_unit_id = 1 : i64}} {
      %clk = simulation.context.storage %ctx[0] : !ref
      %data = simulation.context.storage %ctx[4] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^write : !ref
    ^write:
      %v = arith.constant true
      simulation.nba.enqueue %v to %data : (i1, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @"reader#"(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 22 : i64}> attributes {test.replicate = 17 : i64, test.replicate_stride = {code_unit_id = 1 : i64}} {
      %data = simulation.context.storage %ctx[4] : !ref
      cf.br ^wait
    ^wait:
      simulation.suspend.change %data to ^wait : !ref
    }
  }
}
