// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s

// A history that a monitor reads becomes registers of the clock loop, also if
// an always block shares it. The monitor reports the register of each age that
// it reads, not the others (IEEE 1800-2023 16.9.3, 21.2.3).

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
!run = !simulation.observer<i1>
module {
  simulation.design @histories {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "reader"
    simulation.code_unit.decl 4 in 0 fork hierarchy "monitor"
    simulation.code_unit.decl 5 in 0 observer hierarchy "reads"
    simulation.code_unit.decl 10 in 0 always hierarchy "registers" <{internal}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      %p2 = simulation.spawn @monitor(%ctx) : !simulation.context -> !simulation.process
      %h0 = simulation.spawn @registers(%ctx, %clk, %a) : !simulation.context, !bit, !ref -> !simulation.process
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
    simulation.func private @registers(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 10 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 10 depth 3 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    // CHECK-NOT: simulation.assert.clocked_sample
    // CHECK-LABEL: simulation.func private @reader
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 10 depth 3 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
    // CHECK-LABEL: simulation.func private @monitor
    // CHECK-SAME: %[[MIDDLE:[a-z0-9]+]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = 4 : i64}
    // CHECK-SAME: %[[LAST:[a-z0-9]+]]: !simulation.ref<i32> {{{[^}]*}}simulation.descriptor_id = 5 : i64}
    // CHECK-NOT: simulation.monitor.read
    // CHECK-DAG: simulation.monitor.read delayed %[[MIDDLE]] : !simulation.ref<i32>
    // CHECK-DAG: simulation.monitor.read delayed %[[LAST]] : !simulation.ref<i32>
    // CHECK-NOT: simulation.monitor.read
    // CHECK: simulation.assert.sampled_read %arg0 from %[[MIDDLE]]
    // CHECK: simulation.assert.sampled_read %arg0 from %[[LAST]]
    // CHECK-NOT: simulation.assert.clocked_sample
    simulation.func private @monitor(%ctx: !simulation.context {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 4 : i64}>
        attributes {simulation.persistent_monitor} {
      %false = arith.constant false
      %ring = arith.constant 10 : i64
      cf.br ^wait
    ^wait:
      simulation.monitor.read past %ring : i64 age 1
      simulation.monitor.read past %ring : i64 age 2
      %v = simulation.assert.clocked_sample_read %ctx id 10 depth 3 age 1 strictly_prior : (!simulation.context) -> i32
      %w = simulation.assert.clocked_sample_read %ctx id 10 depth 3 age 2 strictly_prior : (!simulation.context) -> i32
      %changed = simulation.monitor.changed
      %one = simulation.observer.bind @reads values() captures 0 : !run
      simulation.suspend.observe %one, %false conditions 0 edges [0] indices [-1] to ^wait : !run, i1
    }
    simulation.func private @reads(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) -> i1 <{entry_kind = 14 : i32, code_unit_id = 5 : i64}> {
      %true = arith.constant true
      simulation.return %true : i1
    }
  }
}
