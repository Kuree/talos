// RUN: talos-opt %s --test-talos-clock-inference -o /dev/null 2>&1 | FileCheck %s

// Both nets copy the clock. A bidirectional switch connects the second one with
// a third net, so it takes that net's value as well (IEEE 1800-2023 28.8). No
// process has a reference that shows this: only the declaration names the nets.
// CHECK: clock 0: periodic
// CHECK: net 0: periodic
// CHECK-NEXT: net 1: unknown
module {
  simulation.design @switched {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.net.decl 0 in 0 : !simulation.logic<1> design
    simulation.net.decl 1 in 0 : !simulation.logic<1> design
    simulation.net.decl 2 in 0 : !simulation.logic<1> design
    simulation.driver.decl 0 in 0 drives 0 : !simulation.logic<1> design
    simulation.driver.decl 1 in 0 drives 1 : !simulation.logic<1> design
    simulation.net.pass.decl 0 in 0 1[0] to 2[0] width 1 reversed = false
    // Net 0 is a MOS input. Only its output can have a new writer (28.7).
    simulation.net.pass.decl 1 in 0 2[0] to 0[0] width 1 reversed = false {controlled = true, directed = true}
    simulation.code_unit.decl 1 in 0 always hierarchy "source"
    simulation.code_unit.decl 2 in 0 continuous hierarchy "plain"
    simulation.code_unit.decl 3 in 0 continuous hierarchy "switched"
    simulation.func @source(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 1 : i64, entry_kind = 3 : i32}> attributes {test.clock_storage = 0 : i64, test.clock_half_period = 5 : i64} {
      %clock = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^tick
    ^tick:
      %v = simulation.ref.load %clock : !simulation.ref<i1> -> i1
      %one = arith.constant 1 : i1
      %toggle = arith.xori %v, %one : i1
      simulation.ref.store %toggle to %clock : i1, !simulation.ref<i1>
      cf.br ^wait
    }
    simulation.func @plain(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 2 : i64, entry_kind = 7 : i32}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %out = simulation.context.driver %ctx[0] : !simulation.driver<!simulation.logic<1>>
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %in : !simulation.ref<i1> -> i1
      %l = simulation.logic.from_bits %v : i1 -> !simulation.logic<1>
      simulation.driver.drive %out = %l : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %in to ^copy : !simulation.ref<i1>
    }
    simulation.func @switched_copy(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{code_unit_id = 3 : i64, entry_kind = 7 : i32}> {
      %in = simulation.context.storage %ctx[0] : !simulation.ref<i1>
      %out = simulation.context.driver %ctx[1] : !simulation.driver<!simulation.logic<1>>
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %in : !simulation.ref<i1> -> i1
      %l = simulation.logic.from_bits %v : i1 -> !simulation.logic<1>
      simulation.driver.drive %out = %l : !simulation.driver<!simulation.logic<1>>, !simulation.logic<1>
      simulation.suspend.change %in to ^copy : !simulation.ref<i1>
    }
  }
}
