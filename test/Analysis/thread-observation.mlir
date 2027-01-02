// RUN: talos-opt %s --test-talos-thread-observation -o /dev/null 2>&1 | FileCheck %s

// CHECK: startup_workers_observed=true
// CHECK: @pure_fn observes=false random_stream=false
// CHECK: @uses_self observes=true random_stream=true
// CHECK: @calls_self observes=true random_stream=true
// CHECK: @uses_rng observes=false random_stream=true

!c = !simulation.context
module {
  simulation.design @thread_obs {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 function hierarchy "pure_fn"
    simulation.code_unit.decl 2 in 0 function hierarchy "uses_self"
    simulation.code_unit.decl 3 in 0 function hierarchy "calls_self"
    simulation.code_unit.decl 4 in 0 function hierarchy "uses_rng"

    simulation.func @pure_fn(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i32 <{entry_kind = 8 : i32, code_unit_id = 1 : i64}> {
      %k = arith.constant 1 : i32
      simulation.return %k : i32
    }

    simulation.func @uses_self(%ctx: !c {simulation.capture_kind = 0 : i32}) -> !simulation.process <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %p = simulation.process.current
      simulation.return %p : !simulation.process
    }

    simulation.func @calls_self(%ctx: !c {simulation.capture_kind = 0 : i32}) -> !simulation.process <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %p = simulation.call @uses_self(%ctx) : (!c) -> !simulation.process
      simulation.return %p : !simulation.process
    }

    simulation.func @uses_rng(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i64 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %r = simulation.random.next %ctx : (!c) -> i64
      simulation.return %r : i64
    }
  }
}
