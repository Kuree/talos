// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s

// Nets and variables have descriptors of their own: net 0 here follows a
// register, although variable 0 is the clock. It changes after the nonblocking
// assignments of its time step, so its history stays a ring and samples the
// value from before them (IEEE 1800-2023 4.4.2.4, 16.5.1). Net 1 follows the
// clock, so its history becomes a register.

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
!net = !simulation.net<i1>
!driver = !simulation.driver<i1>
module {
  simulation.design @histories {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i1 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.storage.decl 3 in 0 : i32 design
    simulation.net.decl 0 in 0 : i1 design
    simulation.net.decl 1 in 0 : i1 design
    simulation.driver.decl 0 in 0 drives 0 : i1 design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.driver.decl 1 in 0 drives 1 : i1 design <{driven_low = 0 : i64, driven_width = 1 : i64}>
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 3 in 0 always hierarchy "divide"
    simulation.code_unit.decl 4 in 0 continuous hierarchy "divided"
    simulation.code_unit.decl 5 in 0 continuous hierarchy "copied"
    simulation.code_unit.decl 6 in 0 always hierarchy "reader"
    simulation.code_unit.decl 10 in 0 always hierarchy "slow" <{internal}>
    simulation.code_unit.decl 11 in 0 always hierarchy "fast" <{internal}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %half = simulation.context.storage %ctx[1] : !bit
      %a = simulation.context.storage %ctx[2] : !ref
      %y = simulation.context.storage %ctx[3] : !ref
      %n0 = simulation.context.net %ctx[0] : !net
      %n1 = simulation.context.net %ctx[1] : !net
      %d0 = simulation.context.driver %ctx[0] : !driver
      %d1 = simulation.context.driver %ctx[1] : !driver
      %p0 = simulation.spawn @divided(%ctx, %half, %d0) : !simulation.context, !bit, !driver -> !simulation.process
      %p1 = simulation.spawn @copied(%ctx, %clk, %d1) : !simulation.context, !bit, !driver -> !simulation.process
      %p2 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p3 = simulation.spawn @divide(%ctx, %clk, %half, %a) : !simulation.context, !bit, !bit, !ref -> !simulation.process
      %p4 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      %h0 = simulation.spawn @slow(%ctx, %n0, %a) : !simulation.context, !net, !ref -> !simulation.process
      %h1 = simulation.spawn @fast(%ctx, %n1, %a) : !simulation.context, !net, !ref -> !simulation.process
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
    simulation.func private @divide(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %half: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 3 : i64}> {
      %true = arith.constant true
      %one = arith.constant 1 : i32
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %old = simulation.ref.load %half : !bit -> i1
      %next = arith.xori %old, %true : i1
      simulation.nba.enqueue %next to %half : (i1, !bit) -> ()
      %v = simulation.ref.load %a : !ref -> i32
      %w = arith.addi %v, %one : i32
      simulation.nba.enqueue %w to %a : (i32, !ref) -> ()
      cf.br ^wait
    }
    simulation.func private @divided(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %from: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}, %to: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 0 : i64}) <{entry_kind = 7 : i32, code_unit_id = 4 : i64}> {
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %from : !bit -> i1
      simulation.driver.drive %to = %v : !driver, i1
      simulation.suspend.change %from to ^copy : !bit
    }
    simulation.func private @copied(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %from: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %to: !driver {simulation.capture_kind = 5 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 7 : i32, code_unit_id = 5 : i64}> {
      cf.br ^copy
    ^copy:
      %v = simulation.ref.load %from : !bit -> i1
      simulation.driver.drive %to = %v : !driver, i1
      simulation.suspend.change %from to ^copy : !bit
    }
    // CHECK-LABEL: simulation.func private @slow
    // CHECK: simulation.assert.clocked_sample_update {{.*}} id 10
    simulation.func private @slow(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 10 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !net
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 10 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    // CHECK-LABEL: simulation.func private @fast
    // CHECK-NOT: simulation.assert.clocked_sample_update
    // CHECK: simulation.nba.enqueue
    simulation.func private @fast(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !net {simulation.capture_kind = 4 : i32, simulation.descriptor_id = 1 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !net
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 11 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 3 : i64}) <{entry_kind = 3 : i32, code_unit_id = 6 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge negedge %clk to ^body : !bit
    ^body:
      %v = simulation.assert.clocked_sample_read %ctx id 10 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      %w = simulation.assert.clocked_sample_read %ctx id 11 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      %sum = arith.addi %v, %w : i32
      simulation.nba.enqueue %sum to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}
