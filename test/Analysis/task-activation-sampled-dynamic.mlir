// RUN: talos-opt %s --test-talos-task-activation -o /dev/null 2>&1 | FileCheck %s

// The samples of a clocking event change when their sampler takes one, not with
// the time: neither a past value nor the last sample follows the time
// (IEEE 1800-2023 14.13, 16.9.3, 21.2.3).

// CHECK-LABEL: @reads_past:{{$}}
// CHECK-NEXT: @reads_last:{{$}}

!ctx = !simulation.context

module {
  simulation.design @sampled_activation {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "reads_past"
    simulation.code_unit.decl 2 in 0 function hierarchy "reads_last"

    simulation.func private @reads_past(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %v = simulation.assert.clocked_sample_read %ctx id 202 depth 1 age 0 strictly_prior : (!ctx) -> i32
      simulation.return %v : i32
    }

    simulation.func private @reads_last(%ctx: !ctx {simulation.capture_kind = 0 : i32}) -> i32
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %v = simulation.assert.clocked_sample_read %ctx id 202 depth 1 age 0 : (!ctx) -> i32
      simulation.return %v : i32
    }
  }
}
