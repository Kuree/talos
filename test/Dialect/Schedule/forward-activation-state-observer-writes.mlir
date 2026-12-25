// RUN: talos-opt %s --pass-pipeline='builtin.module(talos-sim-forward-activation-state)' | FileCheck %s

// IEEE 1800-2023 9.4.2, 9.4.3, 13.4: the runtime evaluates the expression of a
// wait while a write or an event trigger is published. The activation reads
// storage 1, which the expression writes, again after it, and keeps the value of
// storage 2, which no expression writes.

!c = !simulation.context
!r8 = !simulation.ref<i8>
module attributes {native.optimization_level = 3 : i32} {
  simulation.design @observed <{
    compute_graph = #schedule.graph<version = 1, vpi = off, workers = 1,
      nodes = [], edges = [], regions = [
        #schedule.region<kind = active, groups = []>,
        #schedule.region<kind = nba, groups = []>,
        #schedule.region<kind = observed, groups = []>,
        #schedule.region<kind = reactive, groups = []>,
        #schedule.region<kind = postponed, groups = []>]>}> {
    simulation.scope.decl 0
    simulation.storage.decl 0 in 0 : i8 design
    simulation.storage.decl 1 in 0 : i8 design
    simulation.storage.decl 2 in 0 : i8 design
    simulation.code_unit.decl 1 in 0 observer hierarchy "writes"
    simulation.code_unit.decl 2 in 0 initial hierarchy "waits"
    simulation.code_unit.decl 3 in 0 function hierarchy "store"
    simulation.code_unit.decl 4 in 0 function hierarchy "trigger"
    simulation.func private @writes(%ctx: !c {simulation.capture_kind = 0 : i32},
        %go: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        -> i1 <{code_unit_id = 1 : i64, domain = 0 : i32, entry_kind = 14 : i32, home_region = 2 : i32}> {
      %seven = arith.constant 7 : i8
      %t = simulation.context.storage %ctx[1] : !r8
      simulation.ref.store %seven to %t : i8, !r8
      %false = arith.constant false
      simulation.return %false : i1
    }
    simulation.func private @waits(%ctx: !c {simulation.capture_kind = 0 : i32},
        %go: !r8 {simulation.capture_kind = 3 : i32, simulation.descriptor_id = 0 : i64})
        <{code_unit_id = 2 : i64, domain = 0 : i32, entry_kind = 1 : i32, home_region = 2 : i32}> {
      %false = arith.constant false
      %writes = simulation.observer.bind @writes values(%go : !r8) captures 1 : !simulation.observer<i1>
      simulation.suspend.observe %writes, %false conditions 0 edges [0] indices [-1] to ^done : !simulation.observer<i1>, i1
    ^done:
      simulation.return
    }
    // CHECK-LABEL: simulation.func @store
    // CHECK: %[[T:.*]] = simulation.context.storage %{{.*}}[1]
    // CHECK: simulation.ref.load %[[T]]
    // CHECK: %[[KEPT:.*]] = simulation.ref.load
    // CHECK: simulation.ref.store
    // CHECK-NEXT: %[[AGAIN:.*]] = simulation.ref.load %[[T]]
    // CHECK-NEXT: arith.addi %[[AGAIN]], %[[KEPT]]
    simulation.func @store(%ctx: !c {simulation.capture_kind = 0 : i32}) -> i8 <{entry_kind = 8 : i32, code_unit_id = 3 : i64}> {
      %go = simulation.context.storage %ctx[0] : !r8
      %t = simulation.context.storage %ctx[1] : !r8
      %other = simulation.context.storage %ctx[2] : !r8
      %before = simulation.ref.load %t : !r8 -> i8
      %first = simulation.ref.load %other : !r8 -> i8
      %sum = arith.addi %before, %first : i8
      simulation.ref.store %sum to %go : i8, !r8
      %after = simulation.ref.load %t : !r8 -> i8
      %same = simulation.ref.load %other : !r8 -> i8
      %result = arith.addi %after, %same : i8
      simulation.return %result : i8
    }
    // CHECK-LABEL: simulation.func @trigger
    // CHECK: %[[T:.*]] = simulation.context.storage %{{.*}}[1]
    // CHECK: %[[BEFORE:.*]] = simulation.ref.load %[[T]]
    // CHECK: simulation.event.trigger
    // CHECK-NEXT: %[[AGAIN:.*]] = simulation.ref.load %[[T]]
    // CHECK-NEXT: arith.addi %[[BEFORE]], %[[AGAIN]]
    simulation.func @trigger(%ctx: !c {simulation.capture_kind = 0 : i32},
        %event: !simulation.event {simulation.capture_kind = 1 : i32}) -> i8 <{entry_kind = 8 : i32, code_unit_id = 4 : i64}> {
      %t = simulation.context.storage %ctx[1] : !r8
      %before = simulation.ref.load %t : !r8 -> i8
      simulation.event.trigger %event nonblocking = false
      %after = simulation.ref.load %t : !r8 -> i8
      %result = arith.addi %before, %after : i8
      simulation.return %result : i8
    }
  }
}
