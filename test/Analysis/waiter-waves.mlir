// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-build-compute-graph,test-talos-waiter-load))' -o /dev/null 2>&1 | FileCheck %s

// The register, its output port, the clock and its complement share an edge.
// The falling data edge also follows the rising clock. Count the longer
// continuation once on each of three fast edges (IEEE 1800-2023 9.4.2.1).
// Both waits on the same port share its one driver. The clock copy
// publishes twice and the register once on each fast cycle.
// CHECK: @sample: 6 wakeups, 3 assignments, net publications=3, variable publications=9
// The second register has a different clock. Its edge adds one wave.
// One port driver and two drivers of another net publish on each fast
// edge, even though the process only wakes once.
// CHECK: @both: 4 wakeups, 0 assignments, net publications=9, variable publications=1
// A timer on one input of an event control spoils the whole estimate.
// CHECK: @unknown: no bound

!bitref = !simulation.ref<i1>
!word = !simulation.logic<8>
!ref = !simulation.ref<!word>
!net = !simulation.net<!word>
module {
  simulation.design @waves {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : !word design
    simulation.storage.decl 3 in 0 : i1 design
    simulation.storage.decl 4 in 0 : i1 design
    simulation.storage.decl 5 in 0 : !word design
    simulation.storage.decl 6 in 0 : i1 design
    simulation.net.decl 0 in 0 : !word design
    simulation.net.decl 1 in 0 : !word design
    simulation.net.decl 2 in 0 : !word design
    simulation.driver.decl 0 in 0 drives 0 : !word design
    simulation.driver.decl 1 in 0 drives 2 : !word design
    simulation.driver.decl 2 in 0 drives 2 : !word design
    simulation.net.connect.decl 0 in 0 0[0] to 1[0] width 8 reversed = false
    simulation.code_unit.decl 9 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 1 in 0 always hierarchy "fast"
    simulation.code_unit.decl 2 in 0 always hierarchy "slow"
    simulation.code_unit.decl 3 in 0 always hierarchy "sample"
    simulation.code_unit.decl 4 in 0 always hierarchy "both"
    simulation.code_unit.decl 5 in 0 always hierarchy "unknown"
    simulation.code_unit.decl 6 in 0 continuous hierarchy "drive"
    simulation.code_unit.decl 7 in 0 always hierarchy "registers"
    simulation.code_unit.decl 8 in 0 always hierarchy "timer"
    simulation.code_unit.decl 10 in 0 continuous hierarchy "invert"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 9 : i64}> {
      %a = simulation.spawn @fast(%ctx) : !simulation.context -> !simulation.process
      %b = simulation.spawn @slow(%ctx) : !simulation.context -> !simulation.process
      %c = simulation.spawn @sample(%ctx) : !simulation.context -> !simulation.process
      %d = simulation.spawn @both(%ctx) : !simulation.context -> !simulation.process
      %e = simulation.spawn @unknown(%ctx) : !simulation.context -> !simulation.process
      %f = simulation.spawn @drive(%ctx) : !simulation.context -> !simulation.process
      %g = simulation.spawn @registers(%ctx) : !simulation.context -> !simulation.process
      %h = simulation.spawn @timer(%ctx) : !simulation.context -> !simulation.process
      %i = simulation.spawn @invert(%ctx) : !simulation.context -> !simulation.process
      simulation.return
    }
    simulation.func private @fast(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bitref
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bitref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !bitref
      cf.br ^wait
    }
    simulation.func private @slow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      %clk = simulation.context.storage %ctx[1] : !bitref
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 15
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %old = simulation.ref.load %clk : !bitref -> i1
      %one = arith.constant true
      %next = arith.xori %old, %one : i1
      simulation.ref.store %next to %clk : i1, !bitref
      cf.br ^wait
    }
    simulation.func private @sample(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bitref
      %data = simulation.context.storage %ctx[2] : !ref
      %out = simulation.context.net %ctx[1] : !net
      %bar = simulation.context.storage %ctx[6] : !bitref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %clk, %data, %out, %bar edges [1, 0, 0, 2] to ^again : !bitref, !ref, !net, !bitref
    ^again:
      simulation.suspend.edge negedge %out to ^sleep : !net
    ^sleep:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^work
    ^work:
      %value = simulation.net.read %out : !net -> !word
      %dest = simulation.context.storage %ctx[5] : !ref
      simulation.nba.enqueue %value to %dest : (!word, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @both(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      %out = simulation.context.net %ctx[1] : !net
      %other = simulation.context.storage %ctx[3] : !bitref
      %shared = simulation.context.net %ctx[2] : !net
      cf.br ^wait
    ^wait:
      simulation.suspend.any %out, %other, %shared edges [0, 0, 0] to ^wait : !net, !bitref, !net
    }
    simulation.func private @unknown(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %data = simulation.context.storage %ctx[2] : !ref
      %tick = simulation.context.storage %ctx[4] : !bitref
      cf.br ^wait
    ^wait:
      simulation.suspend.any %data, %tick edges [0, 0] to ^wait : !ref, !bitref
    }
    simulation.func private @drive(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 6 : i64}> {
      %data = simulation.context.storage %ctx[2] : !ref
      %driver = simulation.context.driver %ctx[0] : !simulation.driver<!word>
      cf.br ^body
    ^body:
      %value = simulation.ref.load %data : !ref -> !word
      simulation.driver.drive %driver = %value : !simulation.driver<!word>, !word
      %a = simulation.context.driver %ctx[1] : !simulation.driver<!word>
      %b = simulation.context.driver %ctx[2] : !simulation.driver<!word>
      simulation.driver.drive %a = %value : !simulation.driver<!word>, !word
      simulation.driver.drive %b = %value : !simulation.driver<!word>, !word
      simulation.suspend.change %data to ^body : !ref
    }
    simulation.func private @registers(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 7 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bitref
      %slow = simulation.context.storage %ctx[1] : !bitref
      %data = simulation.context.storage %ctx[2] : !ref
      %other = simulation.context.storage %ctx[3] : !bitref
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^first : !bitref
    ^first:
      %v = simulation.logic.constant 1 : i8, 0 : i8 : !word
      simulation.nba.enqueue %v to %data : (!word, !ref) -> ()
      simulation.suspend.edge negedge %slow to ^second : !bitref
    ^second:
      %one = arith.constant true
      simulation.nba.enqueue %one to %other : (i1, !bitref) -> ()
      cf.br ^wait
    }
    simulation.func private @timer(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 3 : i32, code_unit_id = 8 : i64}> {
      %tick = simulation.context.storage %ctx[4] : !bitref
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 1
      simulation.suspend.delay %delay to ^body
    ^body:
      %v = arith.constant true
      simulation.ref.store %v to %tick : i1, !bitref
      cf.br ^wait
    }
    simulation.func private @invert(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 7 : i32, code_unit_id = 10 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bitref
      %bar = simulation.context.storage %ctx[6] : !bitref
      cf.br ^body
    ^body:
      %v = simulation.ref.load %clk : !bitref -> i1
      %one = arith.constant true
      %not = arith.xori %v, %one : i1
      simulation.ref.store %not to %bar : i1, !bitref
      simulation.suspend.change %clk to ^body : !bitref
    }
  }
}
