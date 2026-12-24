// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-forward-activation-state)' | FileCheck %s

// `wait (1) n += 100;` after `n++;`: the branch never goes to the wait, but the
// process keeps it, and its coroutine enters the continuation from the resume
// too. The value stored before the wait has no slot in the planned frame, so the
// continuation reads the variable again (IEEE 1800-2023 4.7, 9.4.3). Without a
// wait behind the branch the read takes the stored value.
!c = !simulation.context
!r = !simulation.ref<i32>
module attributes {native.optimization_level = 3 : i32} {
  simulation.design @dead_wait <{
    compute_graph = #schedule.graph<version = 1, vpi = off, workers = 1,
      nodes = [], edges = [], regions = [
        #schedule.region<kind = active, groups = []>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>]>}> {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i32 design
    simulation.code_unit.decl 1 in 0 always hierarchy "top.p"
    simulation.code_unit.decl 2 in 0 function hierarchy "top.f"

    // CHECK-LABEL: simulation.func @waits(
    // CHECK: simulation.ref.store
    // CHECK: simulation.suspend.change
    // CHECK: %[[AGAIN:.*]] = simulation.ref.load
    // CHECK: arith.addi %[[AGAIN]]
    simulation.func @waits(
        %ctx: !c {simulation.capture_kind = 0 : i32},
        %n: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %v: i32 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 3 : i32, code_unit_id = 1 : i64}> {
      %true = arith.constant true
      simulation.ref.store %v to %n : i32, !r
      cf.cond_br %true, ^go, ^wait
    ^wait:
      simulation.suspend.change %n to ^go <{site = #schedule.continuation<id = 1>}> : !r
    ^go:
      %again = simulation.ref.load %n : !r -> i32
      %sum = arith.addi %again, %again : i32
      simulation.ref.store %sum to %n : i32, !r
      simulation.return
    }

    // CHECK-LABEL: simulation.func @runs(
    // CHECK-SAME: %[[V:[a-z0-9]+]]: i32
    // CHECK-NOT: simulation.ref.load
    // CHECK: arith.addi %[[V]], %[[V]]
    simulation.func @runs(
        %ctx: !c {simulation.capture_kind = 0 : i32},
        %n: !r {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64},
        %v: i32 {simulation.capture_kind = 2 : i32})
        <{entry_kind = 8 : i32, code_unit_id = 2 : i64}> {
      %true = arith.constant true
      %zero = arith.constant 0 : i32
      simulation.ref.store %v to %n : i32, !r
      cf.cond_br %true, ^go, ^other
    ^other:
      simulation.ref.store %zero to %n : i32, !r
      cf.br ^go
    ^go:
      %again = simulation.ref.load %n : !r -> i32
      %sum = arith.addi %again, %again : i32
      simulation.ref.store %sum to %n : i32, !r
      simulation.return
    }
  }
}
