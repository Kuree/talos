// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-report-monitor-reads))' | FileCheck %s

// IEEE 1800-2023 16.5.1, 21.2.3: $sampled of a dynamic container expression
// reports its sampler site ID unconditionally in the monitor so the sampler's
// notifications wake both this step and the next time step without re-running
// the evaluator or marking the monitor time-dependent. A past value and the
// value of a clocking input report the sample ring of their clocking event, in
// the function that reads it (14.13, 16.9.3).

!ctx = !simulation.context
!q = !simulation.queue<i32, 0>
!qref = !simulation.ref<!q>
!run = !simulation.observer<i1>
!qobs = !simulation.observer<i32>

module {
  simulation.design @sampled_dynamic {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.code_unit.decl 1 in 0 fork hierarchy "sampled_mon"
    simulation.code_unit.decl 2 in 0 fork hierarchy "past_mon"
    simulation.code_unit.decl 3 in 0 observer hierarchy "reads"
    simulation.code_unit.decl 4 in 0 observer hierarchy "eval_q"
    simulation.code_unit.decl 5 in 0 always hierarchy "sampler"
    simulation.code_unit.decl 6 in 0 function hierarchy "get_sampled"
    simulation.code_unit.decl 7 in 0 function hierarchy "clocking_input"

    simulation.func private @reads(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i1
        <{entry_kind = 14 : i32, code_unit_id = 3 : i64}>
        {
      %true = arith.constant true
      simulation.return %true : i1
    }

    simulation.func private @eval_q(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %q: !qref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i32
        <{entry_kind = 14 : i32, code_unit_id = 4 : i64}>
        {
      %v = simulation.ref.load %q : !qref -> !q
      %w = simulation.managed.watch container_size %v : !q
      simulation.observer.managed_read %ctx, %w
      %n = simulation.container.size %v : (!q) -> i64
      %i = arith.trunci %n : i64 to i32
      simulation.return %i : i32
    }

    simulation.func private @sampler(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %q: !qref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 5 : i64}> {
      %true = arith.constant true
      %init = simulation.call @eval_q(%ctx, %q) : (!ctx, !qref) -> i32
      simulation.assert.clocked_sample_update %ctx from %init gate %true id 101 depth 1 : (!ctx, i32, i1) -> ()
      simulation.assert.clocked_sample_update %ctx from %init gate %true id 101 depth 1 : (!ctx, i32, i1) -> ()
      cf.br ^wait
    ^wait:
      simulation.observer.reads_begin %ctx
      %cur = simulation.call @eval_q(%ctx, %q) : (!ctx, !qref) -> i32
      %null = simulation.managed.watch.null
      %obs = simulation.observer.bind @eval_q values(%q, %q, %null : !qref, !qref, !simulation.managed_watch) captures 1 : !qobs
      simulation.suspend.observe %obs, %cur conditions 0 edges [0] indices [-1] to ^update <{resume_region = 16 : i32}> : !qobs, i32
    ^update:
      %next = simulation.call @eval_q(%ctx, %q) : (!ctx, !qref) -> i32
      simulation.assert.clocked_sample_update %ctx from %next gate %true id 101 depth 1 : (!ctx, i32, i1) -> ()
      cf.br ^wait
    }

    // CHECK-LABEL: simulation.func private @get_sampled
    // CHECK-NOT: simulation.call @eval_q
    // CHECK-NOT: simulation.monitor.read
    // CHECK: simulation.assert.clocked_sample_read
    simulation.func private @get_sampled(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 6 : i64}> {
      %v = simulation.assert.clocked_sample_read %ctx id 101 depth 1 age 0 strictly_prior : (!ctx) -> i32
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func private @clocking_input
    // CHECK: %[[INPUT:.*]] = arith.constant 303 : i64
    // CHECK-NEXT: simulation.monitor.read clocked %[[INPUT]] : i64
    // CHECK-NEXT: simulation.assert.clocked_sample_read {{.*}} id 303
    simulation.func private @clocking_input(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 7 : i64}> {
      %v = simulation.assert.clocked_sample_read %ctx id 303 depth 1 age 0 : (!ctx) -> i32
      simulation.return %v : i32
    }

    // CHECK-LABEL: simulation.func private @sampled_mon
    // CHECK-NOT: simulation.monitor.read time
    // CHECK-NOT: simulation.observer.reads_begin
    // CHECK: simulation.call @get_sampled
    // CHECK: %[[SITE:.*]] = arith.constant 101 : i64
    // CHECK-NEXT: simulation.monitor.read sampled %[[SITE]] : i64
    // CHECK-NEXT: simulation.monitor.changed
    // CHECK: simulation.observer.bind @reads values() captures 0
    simulation.func private @sampled_mon(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 1 : i64}>
        attributes {simulation.persistent_monitor} {
      cf.br ^wait
    ^wait:
      %v = simulation.call @get_sampled(%ctx) : (!ctx) -> i32
      %zero = arith.constant 0 : i32
      %eq = arith.cmpi eq, %v, %zero : i32
      %changed = simulation.monitor.changed
      %same = arith.andi %changed, %eq : i1
      %one = simulation.observer.bind @reads values() captures 0 : !run
      simulation.suspend.observe %one, %same conditions 0 edges [0] indices [-1] to ^wait : !run, i1
    }

    // CHECK-LABEL: simulation.func private @past_mon
    // CHECK-NOT: simulation.monitor.read
    // CHECK: %[[RING:.*]] = arith.constant 202 : i64
    // CHECK-NEXT: simulation.monitor.read past %[[RING]] : i64 age 1
    // CHECK-NEXT: simulation.assert.clocked_sample_read {{.*}} id 202
    // CHECK-NEXT: simulation.call @clocking_input
    // CHECK-NOT: simulation.monitor.read
    // CHECK: simulation.monitor.changed
    simulation.func private @past_mon(%ctx: !ctx {simulation.capture_kind = 0 : i32})
        <{entry_kind = 13 : i32, code_unit_id = 2 : i64}>
        attributes {simulation.persistent_monitor} {
      cf.br ^wait
    ^wait:
      %v = simulation.assert.clocked_sample_read %ctx id 202 depth 2 age 1 strictly_prior : (!ctx) -> i32
      %w = simulation.call @clocking_input(%ctx) : (!ctx) -> i32
      %eq = arith.cmpi eq, %v, %w : i32
      %changed = simulation.monitor.changed
      %same = arith.andi %changed, %eq : i1
      %one = simulation.observer.bind @reads values() captures 0 : !run
      simulation.suspend.observe %one, %same conditions 0 edges [0] indices [-1] to ^wait : !run, i1
    }
  }
}
