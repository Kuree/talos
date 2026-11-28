// RUN: talos-opt %s --pass-pipeline='builtin.module(simulation.design(talos-sim-inline{opt-level=3 tiny-cost=1000 specialization-cost=1000}))' | FileCheck %s

// A wait expression may call a function that kills a process (IEEE 1800-2023
// 9.7). The runtime evaluates the expression through an observer entry, which
// may not hold process control: the call stays, and the callable lowering of
// the function asks the runtime. A function without process control is still
// inlined into the observer.

// CHECK-LABEL: simulation.func @condition(
// CHECK: simulation.call @die(
// CHECK-NOT: simulation.process.control
// CHECK-NOT: simulation.call @pure(
// CHECK: simulation.return
// CHECK-LABEL: simulation.func private @die(
// CHECK: simulation.process.control kill
module {
  simulation.design @observer_process_control {
    simulation.scope.decl 0
    simulation.code_unit.decl 1 in 0 observer hierarchy "top.condition"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.die"
    simulation.code_unit.decl 3 in 0 function hierarchy "top.pure"

    simulation.func @condition(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        -> i1 attributes {entry_kind = 14 : i32, code_unit_id = 1 : i64} {
      %killed = simulation.call @die(%ctx, %target) : (!simulation.context, !simulation.process) -> i1
      %same = simulation.call @pure(%ctx, %killed) : (!simulation.context, i1) -> i1
      simulation.return %same : i1
    }

    simulation.func private @die(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %target: !simulation.process {simulation.capture_kind = 1 : i32})
        -> i1 attributes {entry_kind = 8 : i32, code_unit_id = 2 : i64} {
      simulation.process.control kill %target to ^after
    ^after:
      %true = arith.constant true
      simulation.return %true : i1
    }

    simulation.func private @pure(
        %ctx: !simulation.context {simulation.capture_kind = 0 : i32},
        %value: i1 {simulation.capture_kind = 1 : i32})
        -> i1 attributes {entry_kind = 8 : i32, code_unit_id = 3 : i64} {
      simulation.return %value : i1
    }
  }
}
