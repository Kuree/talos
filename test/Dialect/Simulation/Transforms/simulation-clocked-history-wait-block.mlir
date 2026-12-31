// RUN: talos-opt %s --talos-sim-extract-periodic-clocks | FileCheck %s

// A history becomes registers of the clock loop only if the block of its wait
// holds nothing but the wait: a read or a write there runs in the Active region,
// not in the Postponed region of the sample (IEEE 1800-2023 4.4.2.2, 4.4.2.9).

!bit = !simulation.ref<i1>
!ref = !simulation.ref<i32>
module {
  simulation.design @histories {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i1 design
    simulation.storage.decl 1 in 0 : i32 design
    simulation.storage.decl 2 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 root_initializer hierarchy "root"
    simulation.code_unit.decl 2 in 0 always hierarchy "clock"
    simulation.code_unit.decl 4 in 0 always hierarchy "reader"
    simulation.code_unit.decl 10 in 0 always hierarchy "load" <{internal}>
    simulation.code_unit.decl 11 in 0 always hierarchy "store" <{internal}>
    simulation.code_unit.decl 12 in 0 always hierarchy "passed" <{internal}>
    simulation.code_unit.decl 13 in 0 always hierarchy "update" <{internal}>
    simulation.func @root(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}) <{entry_kind = 0 : i32, code_unit_id = 1 : i64}> {
      %clk = simulation.context.storage %ctx[0] : !bit
      %a = simulation.context.storage %ctx[1] : !ref
      %y = simulation.context.storage %ctx[2] : !ref
      %p0 = simulation.spawn @clock(%ctx, %clk) : !simulation.context, !bit -> !simulation.process
      %p1 = simulation.spawn @reader(%ctx, %clk, %y) : !simulation.context, !bit, !ref -> !simulation.process
      %h0 = simulation.spawn @load(%ctx, %clk, %a) : !simulation.context, !bit, !ref -> !simulation.process
      %h1 = simulation.spawn @store(%ctx, %clk, %a) : !simulation.context, !bit, !ref -> !simulation.process
      %h2 = simulation.spawn @passed(%ctx, %clk, %a) : !simulation.context, !bit, !ref -> !simulation.process
      %h3 = simulation.spawn @update(%ctx, %clk, %a) : !simulation.context, !bit, !ref -> !simulation.process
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
    // A read in the block of the wait happens before the edge.
    // CHECK-LABEL: simulation.func private @load
    // CHECK: simulation.assert.clocked_sample_update
    simulation.func private @load(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 10 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %v = simulation.ref.load %a : !ref -> i32
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 10 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    // So does a write.
    // CHECK-LABEL: simulation.func private @store
    // CHECK: simulation.assert.clocked_sample_update
    simulation.func private @store(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 11 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %zero = arith.constant 0 : i32
      simulation.ref.store %zero to %a : i32, !ref
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      %v = simulation.assert.sampled_read %ctx from %a : (!simulation.context, !ref) -> i32
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 11 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    // The wait passes a value on.
    // CHECK-LABEL: simulation.func private @passed
    // CHECK: simulation.assert.clocked_sample_update
    simulation.func private @passed(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 12 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %zero = arith.constant 0 : i32
      simulation.suspend.edge posedge %clk to ^tick(%zero : i32) <{resume_region = 16 : i32}> : !bit
    ^tick(%v: i32):
      simulation.assert.clocked_sample_update %ctx from %v gate %true id 12 depth 1 : (!simulation.context, i32, i1) -> ()
      cf.br ^wait
    }
    // The block of the wait takes a sample.
    // CHECK-LABEL: simulation.func private @update
    // CHECK: simulation.assert.clocked_sample_update
    simulation.func private @update(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %a: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 1 : i64}) <{entry_kind = 3 : i32, code_unit_id = 13 : i64, internal}> {
      %true = arith.constant true
      cf.br ^wait
    ^wait:
      %zero = arith.constant 0 : i32
      simulation.assert.clocked_sample_update %ctx from %zero gate %true id 13 depth 1 : (!simulation.context, i32, i1) -> ()
      simulation.suspend.edge posedge %clk to ^tick <{resume_region = 16 : i32}> : !bit
    ^tick:
      cf.br ^wait
    }
    simulation.func private @reader(%ctx: !simulation.context {simulation.capture_kind = 0 : i32}, %clk: !bit {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}, %y: !ref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 2 : i64}) <{entry_kind = 3 : i32, code_unit_id = 4 : i64}> {
      cf.br ^wait
    ^wait:
      simulation.suspend.edge posedge %clk to ^body : !bit
    ^body:
      %v0 = simulation.assert.clocked_sample_read %ctx id 10 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v0 to %y : (i32, !ref) -> ()
      %v1 = simulation.assert.clocked_sample_read %ctx id 11 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v1 to %y : (i32, !ref) -> ()
      %v2 = simulation.assert.clocked_sample_read %ctx id 12 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v2 to %y : (i32, !ref) -> ()
      %v3 = simulation.assert.clocked_sample_read %ctx id 13 depth 1 age 0 strictly_prior : (!simulation.context) -> i32
      simulation.nba.enqueue %v3 to %y : (i32, !ref) -> ()
      cf.br ^wait
    }
  }
}
