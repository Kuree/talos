// RUN: talos-opt %s --test-talos-task-activation -o /dev/null 2>&1 | FileCheck %s

// IEEE 1800-2023 16.5.1, 16.9.3, 21.2.3: a Preponed dynamic $sampled read
// follows its source rather than time, while a clocked $past history still
// follows time.

// CHECK-LABEL: @reads_sampled:{{$}}
// CHECK-NEXT: @reads_past: follows-time{{$}}

!ctx = !simulation.context
!q = !simulation.queue<i32, 0>
!qref = !simulation.ref<!q>
!qobs = !simulation.observer<i32>

module {
  simulation.design @sampled_activation {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : !q design
    simulation.code_unit.decl 1 in 0 observer hierarchy "eval_q" <{internal}>
    simulation.code_unit.decl 2 in 0 always hierarchy "sampler" <{internal}>
    simulation.code_unit.decl 3 in 0 function hierarchy "reads_sampled"
    simulation.code_unit.decl 4 in 0 function hierarchy "reads_past"

    simulation.func private @eval_q(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %q: !qref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64}) -> i32
        <{entry_kind = 14 : i32, code_unit_id = 1 : i64, home_region = 2 : i32, domain = 0 : i32}>
        attributes {simulation.observer_result = 1 : i32} {
      %v = simulation.ref.load %q : !qref -> !q
      %n = simulation.container.size %v : (!q) -> i64
      %i = arith.trunci %n : i64 to i32
      simulation.return %i : i32
    }

    simulation.func private @sampler(%ctx: !ctx {simulation.capture_kind = 0 : i32},
        %q: !qref {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{entry_kind = 3 : i32, code_unit_id = 2 : i64, home_region = 2 : i32, domain = 0 : i32, internal}> {
      %true = arith.constant true
      %init = simulation.call @eval_q(%ctx, %q) : (!ctx, !qref) -> i32
      simulation.assert.clocked_sample_update %ctx from %init gate %true id 101 depth 1 : (!ctx, i32, i1) -> ()
      simulation.assert.clocked_sample_update %ctx from %init gate %true id 101 depth 1 : (!ctx, i32, i1) -> ()
      cf.br ^wait
    ^wait:
      %cur = simulation.call @eval_q(%ctx, %q) : (!ctx, !qref) -> i32
      %obs = simulation.observer.bind @eval_q values(%q, %q : !qref, !qref) captures 1 : !qobs
      simulation.suspend.observe %obs, %cur conditions 0 edges [0] indices [-1] to ^update <{resume_region = 16 : i32}> : !qobs, i32
    ^update:
      %next = simulation.call @eval_q(%ctx, %q) : (!ctx, !qref) -> i32
      simulation.assert.clocked_sample_update %ctx from %next gate %true id 101 depth 1 : (!ctx, i32, i1) -> ()
      cf.br ^wait
    }

    simulation.func private @reads_sampled(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %v = simulation.assert.clocked_sample_read %ctx id 101 depth 1 age 0 strictly_prior : (!ctx) -> i32
      simulation.return %v : i32
    }

    simulation.func private @reads_past(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %v = simulation.assert.clocked_sample_read %ctx id 202 depth 1 age 0 strictly_prior : (!ctx) -> i32
      simulation.return %v : i32
    }
  }
}
