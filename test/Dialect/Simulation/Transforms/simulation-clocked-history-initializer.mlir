// RUN: talos-opt %s --talos-sim-extract-periodic-clocks='vpi=off' | FileCheck %s

// A history on a periodic clock becomes a register of the clock loop. What only
// the static initializer writes with a blocking assignment has its sampled
// value at each edge, so the register takes it from the variable itself (IEEE
// 1800-2023 6.8, 16.5.1, 16.9.3).
// CHECK-LABEL: simulation.func private @history
// CHECK-NOT: simulation.assert.sampled_read
// CHECK: simulation.suspend.edge posedge %arg1
// CHECK: %[[V:.+]] = simulation.ref.load %arg2
// CHECK: simulation.nba.enqueue %[[V]]
// CHECK-NOT: simulation.assert.clocked_sample_update

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
module {
  simulation.design @history {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "history" <{internal}>
    simulation.code_unit.decl 4 in 0 always hierarchy "reader"
    simulation.code_unit.decl 5 in 0 function hierarchy "init"
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      simulation.call @init(%ctx, %a) : (!simulation.context, !ref) -> ()
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @history(%ctx, %clk, %a) : !simulation.context, !bit, !ref -> !simulation.process
      %p2 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      simulation.return
    }
    simulation.func private @init(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 8 : i32, code_unit_id = 5 : i64}> {
      %three = arith.constant 3 : i32
      simulation.ref.store %three to %a : i32, !ref
      simulation.return
    }
    simulation.func private @clock(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 3 : i32, code_unit_id = 2 : i64}> {
      cf.br ^wait
    ^wait:
      %delay = simulation.time.constant 5
      simulation.suspend.delay %delay to ^toggle
    ^toggle:
      %true = arith.constant true
      %old = simulation.ref.load %clk : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.ref.store %next to %clk : i1, !bit
      cf.br ^wait
    }
    simulation.func private @history(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64, internal}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      %true = arith.constant true
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 7 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 7 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}
